/* lrplay: audio from Live on the MPC's own sound card (feasibility test, run while the MPC app is stopped).
 *   lrplay info                 what the card accepts
 *   lrplay tone [seconds]       a 440 Hz test tone
 *   lrplay net [buffer_ms]      PCM from lr_tap over UDP 47810 (packets: seq u32, frames u16, pad u16, s16 stereo),
 *                               through a jitter buffer; once a second: packets, losses, underruns, buffer level
 * Talks to ALSA with the kernel's ioctls directly (no libasound on the MPC). */
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DEV "/dev/snd/pcmC1D0p"
#define RATE 44100
#define CH 2
#define PERIOD 220      /* 5 ms at 44.1 kHz (the card runs at 44.1 kHz only) */
#define PERIODS 4

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static struct snd_interval *iv(struct snd_pcm_hw_params *p, int n) { return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; }
static struct snd_mask *mk(struct snd_pcm_hw_params *p, int n) { return &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK]; }
static void any(struct snd_pcm_hw_params *p) {
    memset(p, 0, sizeof *p);
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++) memset(mk(p, n), 0xff, sizeof(struct snd_mask));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) { iv(p, n)->min = 0; iv(p, n)->max = UINT_MAX; }
    p->rmask = ~0u; p->info = ~0u;
}
static void set_mask(struct snd_pcm_hw_params *p, int n, unsigned v) { struct snd_mask *m = mk(p, n); memset(m, 0, sizeof *m); m->bits[v / 32] = 1u << (v % 32); }
static void set_iv(struct snd_pcm_hw_params *p, int n, unsigned v) { iv(p, n)->min = iv(p, n)->max = v; iv(p, n)->integer = 1; }

static int fd = -1;
static int open_pcm(void) {
    fd = open(DEV, O_RDWR);
    if (fd < 0) { perror(DEV); return -1; }
    struct snd_pcm_hw_params p; any(&p);
    set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    set_iv(&p, SNDRV_PCM_HW_PARAM_CHANNELS, CH);
    set_iv(&p, SNDRV_PCM_HW_PARAM_RATE, RATE);
    set_iv(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
    set_iv(&p, SNDRV_PCM_HW_PARAM_PERIODS, PERIODS);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) { perror("hw_params"); return -1; }
    struct snd_pcm_sw_params sw; memset(&sw, 0, sizeof sw);
    sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE; sw.period_step = 1; sw.avail_min = PERIOD;
    sw.start_threshold = PERIOD * 2; sw.stop_threshold = PERIOD * PERIODS; sw.boundary = PERIOD * PERIODS;
    while (sw.boundary * 2 <= INT_MAX - PERIOD * PERIODS) sw.boundary *= 2;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) { perror("sw_params"); return -1; }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) { perror("prepare"); return -1; }
    return 0;
}
static long underruns;
static void write_frames(const int16_t *buf, int frames) {   /* blocking; an underrun is counted and recovered */
    while (frames > 0) {
        struct snd_xferi x = {0, (void *)buf, (snd_pcm_uframes_t)frames};
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
            underruns++; ioctl(fd, SNDRV_PCM_IOCTL_PREPARE); continue;
        }
        buf += x.result * CH; frames -= (int)x.result;
    }
}

static int info(void) {
    fd = open(DEV, O_RDWR);
    if (fd < 0) { perror(DEV); return 1; }
    struct snd_pcm_hw_params p; any(&p);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &p) < 0) { perror("hw_refine"); return 1; }
    printf("formats:"); for (int f = 0; f < 64; f++) if (mk(&p, SNDRV_PCM_HW_PARAM_FORMAT)->bits[f / 32] & (1u << (f % 32))) printf(" %d", f); printf("  (2 = S16_LE, 10 = S32_LE)\n");
    const char *nm[] = {"sample bits", "frame bits", "channels", "rate", "period us", "period frames", "period bytes", "periods", "buffer us", "buffer frames", "buffer bytes", "tick"};
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++)
        printf("%-14s %u .. %u\n", nm[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], iv(&p, n)->min, iv(&p, n)->max);
    return 0;
}

static int tone(double secs) {
    if (open_pcm()) return 1;
    int16_t buf[PERIOD * CH]; double ph = 0;
    for (long done = 0; done < (long)(secs * RATE); done += PERIOD) {
        for (int i = 0; i < PERIOD; i++) { int16_t v = (int16_t)(sin(ph) * 6000); buf[2 * i] = buf[2 * i + 1] = v; ph += 2 * M_PI * 440 / RATE; }
        write_frames(buf, PERIOD);
    }
    printf("tone done, underruns %ld\n", underruns);
    return 0;
}

/* jitter buffer: a ring of frames; playback starts when it holds the target, silence fills a gap */
#define RING (RATE * 2)
static int16_t ring[RING * CH]; static long rd, wr;   /* frame counters */
static int net(int target_ms) {
    if (open_pcm()) return 1;
    int s = socket(AF_INET, SOCK_DGRAM, 0), rb = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons(47810); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { perror("bind"); return 1; }
    fcntl(s, F_SETFL, O_NONBLOCK);
    long target = (long)target_ms * RATE / 1000, pk = 0, lost = 0, late = 0; uint32_t last_seq = 0; int started = 0, have_seq = 0;
    double t0 = now_s(); long minfill = 1 << 30, maxfill = 0;
    uint8_t pkt[2048];
    for (;;) {
        for (;;) {   /* everything that arrived */
            ssize_t n = recv(s, pkt, sizeof pkt, 0);
            if (n < 8) break;
            uint32_t seq; uint16_t fr; memcpy(&seq, pkt, 4); memcpy(&fr, pkt + 4, 2);
            if ((ssize_t)(8 + fr * CH * 2) > n) continue;
            if (have_seq && seq != last_seq + 1) { if ((int32_t)(seq - last_seq) <= 0) { late++; continue; } lost += seq - last_seq - 1; }
            last_seq = seq; have_seq = 1; pk++;
            if (wr - rd + fr > RING) rd = wr + fr - RING;   /* overflow: drop the oldest */
            for (int i = 0; i < fr * CH; i++) { int16_t v; memcpy(&v, pkt + 8 + 2 * i, 2); ring[((wr * CH) + i) % (RING * CH)] = v; }
            wr += fr;
        }
        long fill = wr - rd;
        if (!started) { if (fill >= target) started = 1; else { usleep(1000); continue; } }
        if (fill < minfill) minfill = fill;
        if (fill > maxfill) maxfill = fill;
        int16_t out[PERIOD * CH];
        if (fill >= PERIOD) { for (int i = 0; i < PERIOD * CH; i++) out[i] = ring[((rd * CH) + i) % (RING * CH)]; rd += PERIOD; }
        else { memset(out, 0, sizeof out); started = 0; underruns++; }   /* gap: silence, then refill to the target */
        if (fill > target * 3) rd = wr - target;   /* drifted far behind: catch up */
        write_frames(out, PERIOD);
        double t = now_s();
        if (t - t0 >= 1) {
            printf("pkt %ld lost %ld late %ld underruns %ld buffer %ld..%ld ms\n", pk, lost, late, underruns,
                   minfill * 1000 / RATE, maxfill * 1000 / RATE);
            fflush(stdout); pk = lost = late = 0; minfill = 1 << 30; maxfill = 0; t0 = t;
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 2 || !strcmp(argv[1], "info")) return info();
    if (!strcmp(argv[1], "tone")) return tone(argc > 2 ? atof(argv[2]) : 3);
    if (!strcmp(argv[1], "net")) return net(argc > 2 ? atoi(argv[2]) : 40);
    fprintf(stderr, "usage: lrplay info | tone [s] | net [buffer ms]\n");
    return 1;
}
