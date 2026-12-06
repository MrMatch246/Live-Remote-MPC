/* miditools.c: Live Remote's built-in MIDI Tools, an extension like any other (extensions/lrx.h): transformations
 * and generators that work as Live 12's MIDI Tools do, as Live's manual describes them. lrmpc links it in
 * (LRX_BUILTIN: the entry is lrx_builtin_miditools); built alone (extensions/build.sh) it is an ordinary extension
 * with the entry lrx_entry.
 *
 * Every tool is a pure function of its parameters, the seed and the input notes (lrx.h). Times are beats in the clip;
 * "the grid" is the piano roll's grid the host passes (ctx->grid). Pitch parameters work in scale degrees when Live's
 * Scale Mode is on (ctx->scale_mode), else in semitones, as Live's tools do. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../lrx.h"

/* ---- helpers ---- */
#define XMT_EPS 1e-6
#define XMT_CHORD 0.02   /* beats: notes starting closer than this sound as one chord (Live's strum and arpeggiator) */

typedef struct { uint32_t s; } xmt_rng;
static void xmt_seed(xmt_rng *r, uint32_t seed, uint32_t salt) { r->s = seed * 2654435761u ^ (salt * 0x9E3779B9u) ^ 0xA511E9B3u; if (!r->s) r->s = 1; }
static uint32_t xmt_next(xmt_rng *r) { uint32_t x = r->s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return r->s = x; }
static double xmt_unit(xmt_rng *r) { return (xmt_next(r) >> 8) / 16777216.0; }   /* [0, 1) */
static int xmt_below(xmt_rng *r, int n) { return n > 0 ? (int)(xmt_unit(r) * n) : 0; }

static double xmt_v(const lrx_context *c, int i) { return i < c->nvalues ? c->values[i] : 0; }
static int xmt_vi(const lrx_context *c, int i) { return (int)lround(xmt_v(c, i)); }
static int xmt_clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static double xmt_clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static int xmt_cmp_time(const void *a, const void *b) {   /* by start, then pitch */
    const lrx_note *x = a, *y = b;
    if (x->start < y->start - XMT_EPS) return -1;
    if (x->start > y->start + XMT_EPS) return 1;
    return x->pitch - y->pitch;
}
static void xmt_sort(lrx_note *n, int k) { qsort(n, (size_t)k, sizeof *n, xmt_cmp_time); }

/* a new note with Live's defaults for what the tool does not set */
static lrx_note xmt_note(int pitch, double start, double dur, int vel) {
    lrx_note n; memset(&n, 0, sizeof n);
    n.pitch = xmt_clampi(pitch, 0, 127); n.start = start; n.dur = dur > 1.0 / 256 ? dur : 1.0 / 256;
    n.vel = xmt_clampi(vel, 1, 127); n.prob = 1; n.rel_vel = 64; n.src = -1;
    return n;
}

/* the Set's scale as a pitch set; with Scale Mode off (or no scale), chromatic */
typedef struct { int on, root, n, iv[12]; } xmt_scale;
static xmt_scale xmt_scale_of(const lrx_context *c) {
    xmt_scale s; memset(&s, 0, sizeof s);
    s.root = ((c->root % 12) + 12) % 12;
    if (c->scale_mode && c->nscale > 0 && c->nscale <= 12) { s.on = 1; s.n = c->nscale; for (int i = 0; i < s.n; i++) s.iv[i] = ((c->scale[i] % 12) + 12) % 12; }
    else { s.n = 12; for (int i = 0; i < 12; i++) s.iv[i] = i; }
    return s;
}
static int xmt_in_scale(const xmt_scale *s, int p) {
    int d = ((p - s->root) % 12 + 12) % 12;
    for (int i = 0; i < s->n; i++) if (s->iv[i] == d) return 1;
    return 0;
}
static int xmt_snap_scale(const xmt_scale *s, int p) {   /* the nearest scale pitch (down first on a tie) */
    for (int k = 0; k < 12; k++) { if (xmt_in_scale(s, p - k)) return p - k; if (xmt_in_scale(s, p + k)) return p + k; }
    return p;
}
static int xmt_step(const xmt_scale *s, int p, int steps) {   /* steps scale degrees (or semitones) up / down */
    if (!s->on) return p + steps;
    p = xmt_snap_scale(s, p);
    int dir = steps > 0 ? 1 : -1;
    for (int k = steps > 0 ? steps : -steps; k > 0; k--) { do p += dir; while (p > -24 && p < 151 && !xmt_in_scale(s, p)); }
    return p;
}
static int xmt_degree_pitch(const xmt_scale *s, int base_octave_pitch, int degree) {   /* degree 0 = root at that octave */
    int oct = (int)floor((double)degree / s->n), d = degree - oct * s->n;
    return base_octave_pitch + oct * 12 + s->iv[d];
}

/* the chords of a note list (sorted by time): groups of notes starting within XMT_CHORD of the first */
static int xmt_chord_end(const lrx_note *n, int k, int i) { int j = i + 1; while (j < k && n[j].start - n[i].start < XMT_CHORD) j++; return j; }

static int xmt_fmt_pct(char *b, int cap, double v) { return snprintf(b, (size_t)cap, "%s%d %%", v > 0.05 ? "+" : "", (int)lround(v)); }

/* ======================================================================== Strum
 * Chords (notes that start together) are spread in time from the lowest to the highest note. Strum Low is the
 * lowest note's offset, Strum High the highest's (100 %: one grid step later, -100 %: one earlier); the notes between
 * are placed on a curve between the two: Tension 0 spaces them evenly, positive makes the first gaps the largest
 * (shrinking), negative the smallest (growing). Each note keeps its end. Single notes stay. */
enum { STRUM_LOW, STRUM_HIGH, STRUM_TENSION };
static const lrx_param strum_params[] = {
    {"low", "Strum Low", LRX_RANGE, -100, 100, 0, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Strum"},
    {"high", "Strum High", LRX_RANGE, -100, 100, 50, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Strum"},
    {"tension", "Tension", LRX_RANGE, -100, 100, 0, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Strum"},
};
static double strum_curve(double u, double tension) {   /* 0..1 -> 0..1 */
    double k = tension / 100.0 * 6.0;
    if (fabs(k) < 1e-6) return u;
    return (1 - exp(-k * u)) / (1 - exp(-k));
}
static int32_t strum_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    memcpy(out, in, sizeof *in * (size_t)nin);
    xmt_sort(out, nin);
    double g = c->grid > 0 ? c->grid : 0.25;
    double lo = xmt_v(c, STRUM_LOW) / 100.0 * g, hi = xmt_v(c, STRUM_HIGH) / 100.0 * g, ten = xmt_v(c, STRUM_TENSION);
    for (int i = 0; i < nin;) {
        int j = xmt_chord_end(out, nin, i), n = j - i;
        if (n > 1) {
            /* by pitch, low to high (the chord's notes are sorted by pitch already) */
            for (int k = 0; k < n; k++) {
                double u = (double)k / (n - 1), off;
                if (hi >= lo) off = lo + (hi - lo) * strum_curve(u, ten);        /* the lowest plays first */
                else off = hi + (lo - hi) * strum_curve(1 - u, ten);            /* the highest plays first */
                lrx_note *o = &out[i + k];
                double end = o->start + o->dur;
                o->start += off;
                o->dur = end - o->start;
                if (o->dur < 1.0 / 64) o->dur = 1.0 / 64;
            }
        }
        i = j;
    }
    return nin;
}

/* ======================================================================== the manifest */
static const lrx_tool xmt_tools[] = {
    {sizeof(lrx_tool), "strum", "Strum", "Spread chords in time, low to high", LRX_TRANSFORM, LRX_T_NEEDS_NOTES,
     strum_params, 3, NULL, NULL, strum_run, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL},
};
static const lrx_extension xmt_ext = {
    LRX_ABI, sizeof(lrx_extension), "org.liveremote.miditools", "MIDI Tools", "1.0", "Live Remote",
    xmt_tools, (int32_t)(sizeof xmt_tools / sizeof xmt_tools[0]), NULL,
};
#ifdef LRX_BUILTIN
const lrx_extension *lrx_builtin_miditools(const lrx_host *host) { (void)host; return &xmt_ext; }
#else
__attribute__((visibility("default"))) const lrx_extension *lrx_entry(const lrx_host *host) { (void)host; return &xmt_ext; }
#endif
