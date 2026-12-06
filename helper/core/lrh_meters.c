/* lrh_meters.c: the track meters the MPC shows, read from Live's real-time client file every frame and sent to the MPC
 * as one small 'M' packet (protocol: lrh_main.c). The script attaches the tracks' mixer devices as meters
 * (live/LiveRemote/meters.py) and names them in rt_state ("meter <track> <RTC_Meter_uuid>").
 *
 * A meter object holds four float32 just before its name, 8-aligned at name - 42 (Live 12.4.16):
 * left peak, left RMS, right peak,
 * right RMS, linear (1.0 = 0 dBFS). The peak is the frame's own (no release): the MPC does the ballistics. */
#include "lrh.h"
#include <string.h>
#include <stdio.h>

#define MAX_M 16
#define VALUE_BACK 42   /* the four floats start this far before the object's name */

static struct lrh_meter { int track; char name[64]; long off; uint16_t last[4]; } mt[MAX_M];
static int n_mt;
static const uint8_t *scanned_base; static size_t scanned_len;
static double scan_t, sent_t;
static uint16_t seq;

static void put16(uint8_t *p, unsigned v) { p[0] = v & 255; p[1] = v >> 8 & 255; }

int lrh_meters_set(const char *spec) {   /* "track name;track name;...": 1 when it changed */
    struct lrh_meter nm[MAX_M]; int n = 0;
    const char *p = spec;
    while (*p && n < MAX_M) {
        int tr, used = 0; char name[64];
        if (sscanf(p, "%d %63[^;]%n", &tr, name, &used) < 2) break;
        p += used; if (*p == ';') p++;
        nm[n].track = tr; snprintf(nm[n].name, sizeof nm[n].name, "%s", name); nm[n].off = -1;
        memset(nm[n].last, 0xff, sizeof nm[n].last);
        for (int k = 0; k < n_mt; k++)   /* still attached: keep where it is */
            if (!strcmp(mt[k].name, name)) { nm[n].off = mt[k].off; break; }
        n++;
    }
    int changed = n != n_mt;
    for (int k = 0; !changed && k < n; k++) changed = nm[k].track != mt[k].track || strcmp(nm[k].name, mt[k].name);
    memcpy(mt, nm, sizeof nm[0] * (size_t)n); n_mt = n;
    if (changed) sent_t = 0;   /* the new set goes out at once */
    return changed;
}
int lrh_meters_count(void) { return n_mt; }

/* the meter objects' names lie together near the end of the file: found once per mapping (and again, at most once a
 * second, while one named is missing) */
static void find_offsets(const uint8_t *map, size_t len) {
    if (map != scanned_base || len != scanned_len) { for (int k = 0; k < n_mt; k++) mt[k].off = -1; scanned_base = map; scanned_len = len; scan_t = 0; }
    int missing = 0;
    for (int k = 0; k < n_mt; k++) if (mt[k].off < 0) missing = 1;
    if (!missing || plat_now() - scan_t < 1.0) return;
    scan_t = plat_now();
    static const char tag[] = "RTC_Meter_";
    const uint8_t *p = map, *end = map + len;
    while (p < end && (p = memchr(p, 'R', (size_t)(end - p))) != NULL) {
        if ((size_t)(end - p) > 64 && !memcmp(p, tag, sizeof tag - 1)) {
            for (int k = 0; k < n_mt; k++)
                if (mt[k].off < 0 && !strncmp((const char *)p, mt[k].name, sizeof mt[k].name) && p - map >= VALUE_BACK) {
                    long o = (long)(p - map) - VALUE_BACK;
                    if ((o & 7) == 0) mt[k].off = o;   /* the layout as verified, or nothing */
                    else if (lrh_verbose) lrh_log("meter %s: unexpected alignment", mt[k].name);
                }
            p += sizeof tag - 1;
        } else p++;
    }
}

static unsigned q16(float v) {   /* linear 0..2 (+6 dBFS) -> u16 */
    if (!(v > 0)) return 0;
    float x = v * 32768.0f;
    return x >= 65535.0f ? 65535u : (unsigned)(x + 0.5f);
}

/* after each frame Live rendered: the attached meters, sent when one changed (and every 0.25 s, so the MPC knows they
 * are live) */
int lrh_meters_send(const uint8_t *map, size_t len) {
    if (!n_mt || !map) return 0;
    find_offsets(map, len);
    uint8_t pkt[8 + MAX_M * 10];
    int n = 0, changed = 0;
    for (int k = 0; k < n_mt; k++) {
        if (mt[k].off < 0 || mt[k].off + 16 > (long)len) continue;
        float f[4]; memcpy(f, map + mt[k].off, sizeof f);
        uint8_t *e = pkt + 6 + n * 10;
        put16(e, (unsigned)mt[k].track);
        for (int c = 0; c < 4; c++) {
            unsigned q = q16(f[c]);
            if (q != mt[k].last[c]) changed = 1;
            mt[k].last[c] = (uint16_t)q;
            put16(e + 2 + c * 2, q);
        }
        n++;
    }
    double t = plat_now();
    if (!n || (!changed && t - sent_t < 0.25)) return 0;
    pkt[0] = 'M'; pkt[1] = 1; put16(pkt + 2, seq++); pkt[4] = (uint8_t)n; pkt[5] = 0;
    lrh_net_send_state(pkt, 6 + (size_t)n * 10);
    sent_t = t;
    return 1;
}
