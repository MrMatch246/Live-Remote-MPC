/* lrh_rt.c: Live's device image in the real-time client file, sent to the MPC as 'V' packets of RGB565 runs (see the
 * protocol in lrh_main.c). The file's layout (boost.interprocess managed memory, named objects RTC_<kind>_<uuid>) is
 * the same on every platform; only its sync (plat_rt_*) differs. */
#include "lrh.h"
#include <string.h>
#include <stdio.h>

#define MAX_PAYLOAD 1380
#define MAX_PIX (1024 * 128)
#define BG_R 0x1E
#define BG_G 0x1E
#define BG_B 0x1E

static uint16_t cur[MAX_PIX], last[MAX_PIX];
static int last_w, last_h; static uint32_t last_hash;
static uint16_t frame_no;
static long img_off = -1; static char img_name[96];

static uint32_t fnv(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
static void put16(uint8_t *p, unsigned v) { p[0] = v & 255; p[1] = v >> 8 & 255; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v & 255; p[1] = v >> 8 & 255; p[2] = v >> 16 & 255; p[3] = v >> 24; }

void lrh_rt_reset(void) { img_off = -1; last_w = 0; }

/* the image object: its data starts at the 8-aligned end of the previous object's name; width and height at +40,
 * RGBA at +48 (as capture_devices.py reads it) */
int lrh_rt_find_image(const uint8_t *map, size_t len, const char *name) {
    if (img_off >= 0 && !strcmp(img_name, name)) return 1;
    img_off = -1; snprintf(img_name, sizeof img_name, "%s", name);
    if (!name[0] || !map) return 0;
    size_t nl = strlen(name);
    long prev_end = -1;
    for (size_t i = 0; i + 40 < len; i++) {   /* names in order: RTC_<kind>_<uuid> */
        if (map[i] != 'R' || memcmp(map + i, "RTC_", 4)) continue;
        if (!memcmp(map + i, "RTC_Image_", 10) || !memcmp(map + i, "RTC_CountIn_", 12)) {
            if (!memcmp(map + i, name, nl)) {
                if (prev_end < 0) return 0;
                img_off = (prev_end + 7) & ~7L;
                if (lrh_verbose) lrh_log("image %s at %ld", name, img_off);
                return 1;
            }
            size_t e = i; while (e < len && map[e]) e++;
            prev_end = (long)e;
            i = e;
        }
    }
    return 0;
}

/* Live's image is opaque on black: screened over Push's background (black = background); what the screen adds
 * above the background, so empty areas are exactly the background */
void lrh_rt_to565(const uint8_t *px, long n, uint16_t *out) {
    for (long i = 0; i < n; i++) {
        unsigned a = px[i * 4 + 3], r0 = px[i * 4] * a / 255, g0 = px[i * 4 + 1] * a / 255, b0 = px[i * 4 + 2] * a / 255;
        unsigned r = r0 * (255 - BG_R) / 255, g = g0 * (255 - BG_G) / 255, b = b0 * (255 - BG_B) / 255;
        out[i] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
    }
}
/* runs of pixels a .. b-1 (rgb565 u16, count u8) into out, at most cap bytes; *next: the first pixel not encoded */
size_t lrh_rt_runs(const uint16_t *px, long a, long b, uint8_t *out, size_t cap, long *next) {
    size_t n = 0; long i = a;
    while (i < b && n + 3 <= cap) {
        long j = i; while (j < b && px[j] == px[i] && j - i < 255) j++;
        put16(out + n, px[i]); out[n + 2] = (uint8_t)(j - i); n += 3; i = j;
    }
    *next = i;
    return n;
}
static void send_span(uint32_t hash, int w, int h, long a, long b) {   /* pixels a .. b-1, as packets */
    uint8_t pkt[1500];
    long i = a;
    while (i < b) {
        long start = i;
        size_t n = lrh_rt_runs(cur, i, b, pkt + 20, MAX_PAYLOAD, &i);
        pkt[0] = 'V'; pkt[1] = 1; put32(pkt + 2, hash); put16(pkt + 6, frame_no); put16(pkt + 8, (unsigned)w); put16(pkt + 10, (unsigned)h);
        put32(pkt + 12, (uint32_t)start); put32(pkt + 16, (uint32_t)(i - start));
        lrh_net_send_state(pkt, 20 + n);
    }
}
int lrh_rt_grab_and_send(const uint8_t *map, size_t len, int full) {   /* 1 when something was sent */
    if (img_off < 0 || img_off + 48 > (long)len) return 0;
    int32_t w, h; memcpy(&w, map + img_off + 40, 4); memcpy(&h, map + img_off + 44, 4);
    if (w <= 0 || h <= 0 || (long)w * h > MAX_PIX || img_off + 48 + (long)w * h * 4 > (long)len) return 0;
    long n = (long)w * h;
    lrh_rt_to565(map + img_off + 48, n, cur);
    uint32_t hash = fnv(img_name);
    long a = 0, b = n;
    if (!full && w == last_w && h == last_h && hash == last_hash) {
        while (a < n && cur[a] == last[a]) a++;
        if (a == n) return 0;
        while (b > a && cur[b - 1] == last[b - 1]) b--;
    }
    frame_no++;
    send_span(hash, w, h, a, b);
    memcpy(last, cur, (size_t)n * 2); last_w = w; last_h = h; last_hash = hash;
    return 1;
}
