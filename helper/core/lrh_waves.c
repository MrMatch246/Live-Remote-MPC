/* lrh_waves.c: waveform peaks of the audio files the script names, over all channels, for the MPC.
 *   "wave <id> <path>"          block 0: one byte per 1/100 s, the loudest sample (|x| 0..255): the clip views
 *   "wave <id> <frames> <path>" two signed bytes per block of that many frames, the lowest and the highest sample
 *                               (x * 127, -127..127): Simpler's waveform
 * The request comes with the file already opened by Live (the file channel, macOS) or as a path. Peaks go to the
 * MPC's LR_PORT_MIDI as 'P' packets: id u32, total u32, offset u32, LR_PEAK_CHUNK bytes. Each request runs on its own
 * thread: a slow file never stalls the port. The list of peaks only grows (entries stay put once added). A packet the
 * Wi-Fi loses is asked for again by the MPC (LR_WAVE_WANT: lrh_waves_want sends that wave again). */
#include "lrh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WAVE_RATE 100
#define MAX_WAVES 256
#define MAX_PEAK_BYTES 4000000   /* the MPC's limit */

static struct wave { uint32_t id, n; uint8_t *peaks; int sending; } waves[MAX_WAVES];
static int nwaves;
static plat_lock *lk;
static uint32_t busy[8]; static int nbusy;
static long n_by_fd, n_by_path, n_failed, n_asked, n_resent;   /* for the status */

static uint8_t s8(float v) { v = v < -1 ? -1 : v > 1 ? 1 : v; return (uint8_t)(int8_t)lrintf(v * 127); }

int lrh_peaks(const char *path, int fd, uint32_t block_frames, uint8_t **out, uint32_t *n_out) {
    plat_audio_info in = {0};
    plat_audio *a = plat_audio_open(path, fd, &in);
    if (!a) return -1;
    int ch = in.channels > 0 ? in.channels : 1, minmax = block_frames > 0;
    uint32_t block = minmax ? block_frames : (uint32_t)(in.rate / WAVE_RATE); if (!block) block = 1;
    uint32_t n = (uint32_t)(in.frames / block) + 1, per = minmax ? 2 : 1;
    if (in.frames < 0 || (uint64_t)n * per > MAX_PEAK_BYTES) { plat_audio_close(a); return -1; }
    uint8_t *peaks = calloc((size_t)n * per, 1);
    const uint32_t chunk = 4096;
    float *fb = malloc((size_t)chunk * (size_t)ch * sizeof(float));
    if (!peaks || !fb) { free(peaks); free(fb); plat_audio_close(a); return -1; }
    uint32_t idx = 0, in_block = 0; float peak = 0, lo = 1, hi = -1;
    for (;;) {
        long got = plat_audio_read(a, fb, chunk);
        if (got <= 0) break;
        for (long i = 0; i < got; i++) {
            for (int k = 0; k < ch; k++) {
                float v = fb[i * ch + k];
                if (fabsf(v) > peak) peak = fabsf(v);
                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
            if (++in_block == block) {
                if (idx < n) {
                    if (minmax) { peaks[2 * idx] = s8(lo); peaks[2 * idx + 1] = s8(hi); }
                    else peaks[idx] = (uint8_t)(peak > 1 ? 255 : peak * 255);
                    idx++;
                }
                peak = 0; lo = 1; hi = -1; in_block = 0;
            }
        }
    }
    if (idx < n && in_block) {
        if (minmax) { peaks[2 * idx] = s8(lo); peaks[2 * idx + 1] = s8(hi); }
        else peaks[idx] = (uint8_t)(peak > 1 ? 255 : peak * 255);
        idx++;
    }
    free(fb); plat_audio_close(a);
    *out = peaks; *n_out = idx * per;
    return 0;
}

/* 'P' id u32, total u32, offset u32, bytes: to the MPC's MIDI port. One sender per wave at a time (sending); the
 * entry's fields never change once added, so it is read without the lock. */
static void send_wave(struct wave *w) {
    plat_lock_take(lk);
    int busy_now = w->sending; w->sending = 1;
    plat_lock_give(lk);
    if (busy_now) return;
    for (uint32_t off = 0; off < w->n; off += LR_PEAK_CHUNK) {
        uint8_t pkt[LR_PEAK_CHUNK + 13]; uint32_t len = w->n - off > LR_PEAK_CHUNK ? LR_PEAK_CHUNK : w->n - off;
        pkt[0] = 'P'; memcpy(pkt + 1, &w->id, 4); memcpy(pkt + 5, &w->n, 4); memcpy(pkt + 9, &off, 4);
        memcpy(pkt + 13, w->peaks + off, len);
        lrh_net_to_mpc_bulk(LR_PORT_MIDI, pkt, 13 + len);   /* lost anyway: the MPC asks again */
        plat_sleep_us(400);   /* pace: never flood the Wi-Fi */
    }
    plat_lock_take(lk); w->sending = 0; plat_lock_give(lk);
}
static void done(uint32_t id, const struct wave *w) {   /* the job for id ended (w: its peaks, NULL: none) */
    plat_lock_take(lk);
    for (int i = 0; i < nbusy; i++) if (busy[i] == id) { busy[i] = busy[--nbusy]; break; }
    int k = -1;
    if (w && nwaves < MAX_WAVES) { k = nwaves; waves[k] = *w; waves[k].sending = 0; nwaves++; }
    plat_lock_give(lk);
    if (k >= 0) send_wave(&waves[k]);
}
struct job { uint32_t id, block; int fd; char path[4000]; };
static void *job_thread(void *arg) {
    struct job *j = arg;
    uint8_t *peaks; uint32_t n;
    int by_fd = j->fd >= 0;
    if (lrh_peaks(j->path, j->fd, j->block, &peaks, &n) == 0) { if (by_fd) n_by_fd++; else n_by_path++; struct wave w = {j->id, n, peaks}; done(j->id, &w); }
    else { n_failed++; done(j->id, NULL); if (lrh_verbose) lrh_log("wave %08x: cannot read %s", j->id, j->path); }
    free(j);
    return NULL;
}
void lrh_waves_init(void) { lk = plat_lock_new(); }
void lrh_waves_request(const char *buf, int fd) {
    unsigned id, block = 0; char path[4000] = "";
    /* "wave <id> <frames> <path>" or "wave <id> <path>" (a path never starts with a digit: it is absolute) */
    if (!(sscanf(buf, "wave %x %u %3999[^\n]", &id, &block, path) == 3 || (block = 0, sscanf(buf, "wave %x %3999[^\n]", &id, path) == 2))) {
        if (fd >= 0) plat_fd_close(fd);
        return;
    }
    int known = 0;
    plat_lock_take(lk);
    for (int i = 0; i < nwaves; i++) if (waves[i].id == id) known = 1;
    for (int i = 0; i < nbusy; i++) if (busy[i] == id) known = 1;
    struct job *j = !known && nwaves + nbusy < MAX_WAVES && nbusy < 8 ? malloc(sizeof *j) : NULL;
    if (j) { j->id = id; j->block = block; j->fd = fd; snprintf(j->path, sizeof j->path, "%s", path); busy[nbusy++] = id; }
    plat_lock_give(lk);
    if (!j) { if (fd >= 0) plat_fd_close(fd); return; }
    if (plat_thread(job_thread, j)) { if (fd >= 0) plat_fd_close(fd); done(id, NULL); free(j); }
}
void lrh_waves_resend_all(void) {   /* a new MPC */
    if (!lk) return;
    plat_lock_take(lk); int n = nwaves; plat_lock_give(lk);
    for (int i = 0; i < n; i++) send_wave(&waves[i]);
}
static volatile int nresend;   /* resend threads running (bounded: the MPC asks again for what is dropped here) */
static void *resend_thread(void *arg) { send_wave(arg); plat_lock_take(lk); nresend--; plat_lock_give(lk); return NULL; }
void lrh_waves_want(uint32_t id) {
    if (!lk) return;
    struct wave *w = NULL;
    plat_lock_take(lk);
    for (int i = 0; i < nwaves; i++) if (waves[i].id == id) w = &waves[i];
    n_asked++;
    int unknown = !w;
    for (int i = 0; i < nbusy; i++) if (busy[i] == id) unknown = 0;   /* being read: sent when done */
    if (w && (w->sending || nresend >= 2)) w = NULL;
    if (w) { nresend++; n_resent++; }
    plat_lock_give(lk);
    if (unknown) {   /* not read since this helper started: the script names the file again (it opens it in Live) */
        char cmd[32]; int n = snprintf(cmd, sizeof cmd, "wave_need %08x", id);
        lrh_net_to_script(cmd, (size_t)n);
        return;
    }
    if (w && plat_thread(resend_thread, w)) { plat_lock_take(lk); nresend--; plat_lock_give(lk); }
}
void lrh_waves_status(long *by_fd, long *by_path, long *failed, long *asked, long *resent) {
    *by_fd = n_by_fd; *by_path = n_by_path; *failed = n_failed; *asked = n_asked; *resent = n_resent;
}
