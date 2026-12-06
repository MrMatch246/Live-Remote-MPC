/* lrh_maxpanel.c: Max for Live device panels for the MPC.
 *
 * The LiveRemote script (maxpanel.py) writes a device's display list to <cache>/maxpanel/<key>/panel.txt and asks
 * here (localhost 47830, the waveform port):
 *   mxbuild <key> <dir>             build <dir>/panel.lrp: the display list and every picture it names, decoded and
 *                                   scaled for the MPC (plat_image_render), once per key
 *   mxsend <key> <offset> <path>    send that package to the MPC from offset on, as 'P' packets with id = key (the
 *                                   waveform path: 'P' id u32, total u32, offset u32, bytes)
 * panel.lrp (little endian):
 *   "LRP1" | total u32 | crc32 u32 of the bytes after it | text length u32 | text | image count u32 |
 *   per image: w u32 | h u32 | scale f32 (pixels per device px) | ox f32 | oy f32 (device px, from the widget's
 *   box) | w * h RGBA, premultiplied (an image that could not be read: w = h = 0)
 * img lines of panel.txt: img <n> <mode> <box w> <box h> <scale> <offset> <length> <path>; mode: fill (stretched
 * to the box), fit (aspect kept, from the top left), none (natural size, cut to the box), strip (natural size: a
 * pictctrl's frames). Length 0: the whole file. Pictures are never scaled up (the MPC does that when it must).
 * The script copies the pictures into <dir> first, so the helper reads only its own cache. */
#include "lrh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MXP_MAX_TEXT (1 << 20)
#define MXP_MAX_IMG_BYTES (6 << 20)   /* one picture's pixels at most (a long pictctrl strip is scaled down to it) */
#define MXP_MAX_TOTAL (24 << 20)

static uint32_t crc_table[256];
static uint32_t crc32(const uint8_t *p, size_t n) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crc_table[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

struct buf { uint8_t *b; size_t n, cap; };
static int put(struct buf *o, const void *p, size_t n) {
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 65536;
        while (cap < o->n + n) cap *= 2;
        uint8_t *b = realloc(o->b, cap); if (!b) return -1;
        o->b = b; o->cap = cap;
    }
    memcpy(o->b + o->n, p, n); o->n += n;
    return 0;
}
static int u32(struct buf *o, uint32_t v) { return put(o, &v, 4); }
static int f32(struct buf *o, float v) { return put(o, &v, 4); }

static int image(struct buf *o, const char *mode, double bw, double bh, double scale, long off, long len, const char *path) {
    uint32_t w, h; float s; uint8_t *px = NULL;
    if (plat_image_render(path, off, len, mode, bw, bh, scale, MXP_MAX_IMG_BYTES, &w, &h, &s, &px)) {
        if (lrh_verbose) lrh_log("maxpanel: cannot read %s @%ld", path, off);
        u32(o, 0); u32(o, 0); f32(o, 1); f32(o, 0); f32(o, 0); return 0;
    }
    int r = u32(o, w) | u32(o, h) | f32(o, s) | f32(o, 0) | f32(o, 0) | put(o, px, (size_t)w * h * 4);
    free(px);
    return r;
}

static plat_lock *build_lk, *send_lk;
int lrh_mxp_init(void) { build_lk = plat_lock_new(); send_lk = plat_lock_new(); return 0; }
static int build(const char *key, const char *dir) {
    char path[4200], out[4200];
    snprintf(path, sizeof path, "%s/panel.txt", dir); snprintf(out, sizeof out, "%s/panel.lrp", dir);
    FILE *f = fopen(out, "rb");
    if (f) { fclose(f); return 0; }
    f = fopen(path, "rb");
    if (!f) return -1;
    char *text = malloc(MXP_MAX_TEXT + 1);
    size_t tn = text ? fread(text, 1, MXP_MAX_TEXT, f) : 0;
    fclose(f);
    if (!text || !tn) { free(text); return -1; }
    text[tn] = 0;
    struct buf o = {0};
    int bad = put(&o, "LRP1", 4) | u32(&o, 0) | u32(&o, 0) | u32(&o, (uint32_t)tn) | put(&o, text, tn);
    uint32_t nimg = 0;
    for (char *l = text; l && *l; ) {   /* count, then add in order */
        if (!strncmp(l, "img\t", 4)) nimg++;
        l = strchr(l, '\n'); if (l) l++;
    }
    bad |= u32(&o, nimg);
    for (char *l = text; l && *l && !bad; ) {
        char *e = strchr(l, '\n');
        if (!strncmp(l, "img\t", 4)) {
            char line[4400]; size_t n = e ? (size_t)(e - l) : strlen(l); if (n >= sizeof line) n = sizeof line - 1;
            memcpy(line, l, n); line[n] = 0;
            char *fld[9]; int k = 0;
            for (char *s = line; k < 9; ) { fld[k++] = s; char *t = strchr(s, '\t'); if (!t || k == 9) break; *t = 0; s = t + 1; }
            if (k == 9) bad |= image(&o, fld[2], atof(fld[3]), atof(fld[4]), atof(fld[5]), atol(fld[6]), atol(fld[7]), fld[8]) < 0;
            else { u32(&o, 0); u32(&o, 0); f32(&o, 1); f32(&o, 0); f32(&o, 0); }
            if (o.n > MXP_MAX_TOTAL) bad = 1;
        }
        l = e ? e + 1 : NULL;
    }
    free(text);
    if (bad) { free(o.b); lrh_log("maxpanel %s: build failed", key); return -1; }
    uint32_t total = (uint32_t)o.n, crc = crc32(o.b + 12, o.n - 12);
    memcpy(o.b + 4, &total, 4); memcpy(o.b + 8, &crc, 4);
    char tmp[4300]; snprintf(tmp, sizeof tmp, "%s.tmp", out);
    f = fopen(tmp, "wb");
    int ok = f && fwrite(o.b, 1, o.n, f) == o.n;
    if (f) ok &= fclose(f) == 0;
    free(o.b);
    if (!ok || rename(tmp, out)) { remove(tmp); return -1; }
    if (lrh_verbose) lrh_log("maxpanel %s: %u images, %u bytes", key, nimg, total);
    return 0;
}
static void send(uint32_t id, uint32_t from, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 && n <= MXP_MAX_TOTAL ? malloc((size_t)n) : NULL;
    int ok = b && fread(b, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) { free(b); return; }
    uint32_t total = (uint32_t)n;
    for (uint32_t off = from - from % LR_PEAK_CHUNK; off < total; off += LR_PEAK_CHUNK) {   /* the MPC's chunks */
        uint8_t pkt[LR_PEAK_CHUNK + 13]; uint32_t len = total - off > LR_PEAK_CHUNK ? LR_PEAK_CHUNK : total - off;
        pkt[0] = 'P'; memcpy(pkt + 1, &id, 4); memcpy(pkt + 5, &total, 4); memcpy(pkt + 9, &off, 4);
        memcpy(pkt + 13, b + off, len);
        lrh_net_to_mpc_bulk(LR_PORT_MIDI, pkt, 13 + len);
        plat_sleep_us(400);   /* pace: never flood the Wi-Fi */
    }
    free(b);
}
struct job { char op; char key[16]; uint32_t off; char path[4000]; };
static void *job_thread(void *arg) {
    struct job *j = arg;
    if (j->op == 'b') { plat_lock_take(build_lk); build(j->key, j->path); plat_lock_give(build_lk); }
    else { plat_lock_take(send_lk); send((uint32_t)strtoul(j->key, NULL, 16), j->off, j->path); plat_lock_give(send_lk); }
    free(j);
    return NULL;
}
int lrh_mxp_request(const char *buf) {   /* 1 when it was one of ours */
    struct job j; memset(&j, 0, sizeof j);
    if (sscanf(buf, "mxbuild %8[0-9a-f] %3999[^\n]", j.key, j.path) == 2) j.op = 'b';
    else if (sscanf(buf, "mxsend %8[0-9a-f] %u %3999[^\n]", j.key, &j.off, j.path) == 3) j.op = 's';
    else return 0;
    struct job *h = malloc(sizeof *h);
    if (!h) return 1;
    *h = j;
    if (plat_thread(job_thread, h)) free(h);
    return 1;
}
