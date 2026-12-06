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


/* ---- note values: the lists of rates and grids ---- */
static const char *const xmt_rate_items[] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4T", "1/4", "1/2", "1 bar"};
static const double xmt_rate_beats[] = {0.125, 1.0 / 6, 0.25, 1.0 / 3, 0.5, 2.0 / 3, 1, 2, 4};
#define XMT_NRATE 9
static double xmt_rate(const lrx_context *c, int i) {
    int k = xmt_clampi(xmt_vi(c, i), 0, XMT_NRATE - 1);
    double r = xmt_rate_beats[k];
    if (k == XMT_NRATE - 1 && c->sig_den > 0) r = c->sig_num * 4.0 / c->sig_den;   /* a bar of this signature */
    return r;
}
static double xmt_grid(const lrx_context *c) { return c->grid > 0 ? c->grid : 0.25; }
static double xmt_span(const lrx_context *c) { double s = c->range_end - c->range_start; return s > XMT_EPS ? s : 4; }

/* ======================================================================== Arpeggiate
 * The notes held at each moment (notes overlapping in time) are played one after another at Rate, in the order of
 * Style, as Live's Arpeggiator does; Steps repeats the pattern Steps more times, each transposed by Distance (scale
 * degrees with Scale Mode on, else semitones). Gate is each note's length in % of the rate. A new set of held notes
 * starts the pattern again. Velocity, chance and the rest come from the held note each step plays. */
enum { ARP_STYLE, ARP_RATE, ARP_GATE, ARP_STEPS, ARP_DIST };
static const char *const arp_styles[] = {"Up", "Down", "UpDown", "DownUp", "Up & Down", "Down & Up", "Converge", "Diverge",
                                         "Con & Diverge", "Pinky Up", "Pinky UpDown", "Thumb Up", "Thumb UpDown",
                                         "Play Order", "Chord Trigger", "Random", "Random Other", "Random Once"};
enum { AS_UP, AS_DOWN, AS_UPDOWN, AS_DOWNUP, AS_UP_AND_DOWN, AS_DOWN_AND_UP, AS_CONVERGE, AS_DIVERGE, AS_CONDIV, AS_PINKY_UP,
       AS_PINKY_UPDOWN, AS_THUMB_UP, AS_THUMB_UPDOWN, AS_PLAY_ORDER, AS_CHORD, AS_RANDOM, AS_RANDOM_OTHER, AS_RANDOM_ONCE, AS_N };
static const lrx_param arp_params[] = {
    {"style", "Style", LRX_LIST, 0, AS_N - 1, AS_UP, 0, NULL, arp_styles, AS_N, 0, "Arpeggiate"},
    {"rate", "Rate", LRX_LIST, 0, XMT_NRATE - 1, 2, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Arpeggiate"},
    {"gate", "Gate", LRX_RANGE, 1, 200, 100, 1, "%", NULL, 0, 0, "Arpeggiate"},
    {"steps", "Steps", LRX_RANGE, 0, 8, 0, 1, NULL, NULL, 0, 0, "Arpeggiate"},
    {"distance", "Distance", LRX_RANGE, -12, 12, 12, 1, "st", NULL, 0, LRX_P_BIPOLAR, "Transpose"},
};
/* the order of one cycle over n held notes (0 = lowest; Play Order: as they started), its length */
static int arp_order(int style, int n, int *o, xmt_rng *r) {
    int k = 0;
    if (n <= 0) return 0;
    if (n == 1) { o[0] = 0; return 1; }
    switch (style) {
    case AS_UP: case AS_PLAY_ORDER: for (int i = 0; i < n; i++) o[k++] = i; break;
    case AS_DOWN: for (int i = n - 1; i >= 0; i--) o[k++] = i; break;
    case AS_UPDOWN: for (int i = 0; i < n; i++) o[k++] = i; for (int i = n - 2; i >= 1; i--) o[k++] = i; break;
    case AS_DOWNUP: for (int i = n - 1; i >= 0; i--) o[k++] = i; for (int i = 1; i <= n - 2; i++) o[k++] = i; break;
    case AS_UP_AND_DOWN: for (int i = 0; i < n; i++) o[k++] = i; for (int i = n - 1; i >= 0; i--) o[k++] = i; break;
    case AS_DOWN_AND_UP: for (int i = n - 1; i >= 0; i--) o[k++] = i; for (int i = 0; i < n; i++) o[k++] = i; break;
    case AS_CONVERGE: for (int lo = 0, hi = n - 1; lo <= hi; lo++, hi--) { o[k++] = lo; if (hi != lo) o[k++] = hi; } break;
    case AS_DIVERGE: { int c[256], m = arp_order(AS_CONVERGE, n, c, r); for (int i = m - 1; i >= 0; i--) o[k++] = c[i]; break; }
    case AS_CONDIV: { int c[256], m = arp_order(AS_CONVERGE, n, c, r);
        for (int i = 0; i < m; i++) o[k++] = c[i];
        for (int i = m - 2; i >= 1; i--) o[k++] = c[i];
        break; }
    case AS_PINKY_UP: for (int i = 0; i < n - 1; i++) { o[k++] = i; o[k++] = n - 1; } break;
    case AS_PINKY_UPDOWN: for (int i = 0; i < n - 1; i++) { o[k++] = i; o[k++] = n - 1; }
        for (int i = n - 3; i >= 1; i--) { o[k++] = i; o[k++] = n - 1; } break;
    case AS_THUMB_UP: for (int i = 1; i < n; i++) { o[k++] = 0; o[k++] = i; } break;
    case AS_THUMB_UPDOWN: for (int i = 1; i < n; i++) { o[k++] = 0; o[k++] = i; }
        for (int i = n - 2; i >= 2; i--) { o[k++] = 0; o[k++] = i; } break;
    case AS_RANDOM_OTHER: case AS_RANDOM_ONCE: {   /* a permutation */
        for (int i = 0; i < n; i++) o[i] = i;
        for (int i = n - 1; i > 0; i--) { int j = xmt_below(r, i + 1), t = o[i]; o[i] = o[j]; o[j] = t; }
        k = n; break; }
    default: o[k++] = 0; break;
    }
    return k;
}
static int32_t arp_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin <= 0) return 0;
    int style = xmt_clampi(xmt_vi(c, ARP_STYLE), 0, AS_N - 1), steps = xmt_clampi(xmt_vi(c, ARP_STEPS), 0, 8);
    int dist = xmt_vi(c, ARP_DIST);
    double rate = xmt_rate(c, ARP_RATE), gate = xmt_clampd(xmt_v(c, ARP_GATE) / 100.0, 0.01, 2.0);
    xmt_scale sc = xmt_scale_of(c);
    xmt_rng rng; xmt_seed(&rng, c->seed, 1);
    double a = 1e18, b = -1e18;
    for (int i = 0; i < nin; i++) { if (in[i].start < a) a = in[i].start; if (in[i].start + in[i].dur > b) b = in[i].start + in[i].dur; }
    int n = 0, held[256], nheld = 0, prev[256], nprev = -1, order[1024], norder = 0, idx = 0;
    for (double t = a; t < b - XMT_EPS && n < max; t += rate) {
        nheld = 0;   /* held now: by pitch (Play Order: by when they started) */
        for (int i = 0; i < nin && nheld < 256; i++) if (in[i].start <= t + XMT_EPS && in[i].start + in[i].dur > t + XMT_EPS) held[nheld++] = i;
        if (!nheld) { nprev = -1; continue; }
        for (int i = 1; i < nheld; i++) for (int j = i; j > 0; j--) {
            const lrx_note *x = &in[held[j - 1]], *y = &in[held[j]];
            int swap = style == AS_PLAY_ORDER ? (x->start > y->start + XMT_EPS || (fabs(x->start - y->start) <= XMT_EPS && x->pitch > y->pitch)) : x->pitch > y->pitch;
            if (swap) { int tmp = held[j]; held[j] = held[j - 1]; held[j - 1] = tmp; } else break;
        }
        int same = nheld == nprev; for (int i = 0; same && i < nheld; i++) same = held[i] == prev[i];
        if (!same) {   /* a new chord: the pattern starts again (Random Once keeps one order for it) */
            memcpy(prev, held, sizeof held[0] * (size_t)nheld); nprev = nheld; idx = 0;
            int tot = nheld * (steps + 1); if (tot > 256) tot = 256;
            norder = arp_order(style, tot, order, &rng);
        }
        double dur = rate * gate; if (dur < 1.0 / 256) dur = 1.0 / 256;
        int tot = nheld * (steps + 1); if (tot > 256) tot = 256;
        if (style == AS_CHORD) {   /* every held note, each step */
            for (int i = 0; i < nheld && n < max; i++) {
                lrx_note o = in[held[i]]; o.start = t; o.dur = dur; o.src = held[i]; out[n++] = o;
            }
            continue;
        }
        int pick;
        if (style == AS_RANDOM) pick = xmt_below(&rng, tot);
        else {
            if (style == AS_RANDOM_OTHER && idx > 0 && idx % norder == 0) norder = arp_order(style, tot, order, &rng);
            pick = order[idx % (norder ? norder : 1)];
        }
        idx++;
        int base = held[pick % nheld], oct = pick / nheld;
        lrx_note o = in[base];
        o.pitch = xmt_clampi(oct ? xmt_step(&sc, o.pitch, oct * dist) : o.pitch, 0, 127);
        o.start = t; o.dur = dur; o.src = base;
        out[n++] = o;
    }
    return n;
}

/* ======================================================================== Chop
 * Every note is cut into Parts equal pieces. Gaps leaves some out as a pattern: a positive value N leaves a gap after
 * every N pieces, a negative value -N leaves N gaps after each piece (the pattern repeats every 16 pieces). Variation
 * moves the pieces' starts and ends at random by up to that much of a piece. */
enum { CHOP_PARTS, CHOP_GAPS, CHOP_VAR };
static const lrx_param chop_params[] = {
    {"parts", "Parts", LRX_RANGE, 2, 64, 4, 1, NULL, NULL, 0, 0, "Chop"},
    {"gaps", "Gaps", LRX_RANGE, -8, 8, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, "Chop"},
    {"variation", "Variation", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, LRX_P_RESEED, "Chop"},
};
static int chop_gap(int i, int gaps) {   /* piece i (within its 16) is a gap */
    if (gaps > 0) return (i + 1) % (gaps + 1) == 0;
    if (gaps < 0) return i % (1 - gaps) != 0;
    return 0;
}
static int32_t chop_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    int parts = xmt_clampi(xmt_vi(c, CHOP_PARTS), 2, 64), gaps = xmt_vi(c, CHOP_GAPS);
    double var = xmt_v(c, CHOP_VAR) / 100.0;
    xmt_rng rng; xmt_seed(&rng, c->seed, 2);
    int n = 0;
    for (int i = 0; i < nin; i++) {
        double p = in[i].dur / parts;
        for (int k = 0; k < parts && n < max; k++) {
            if (chop_gap(k % 16, gaps)) continue;
            lrx_note o = in[i];
            double s = in[i].start + k * p, e = s + p;
            if (var > 0) {
                s += (xmt_unit(&rng) - 0.5) * var * p;
                e += (xmt_unit(&rng) - 0.5) * var * p;
                if (e - s < p * 0.1) e = s + p * 0.1;
            }
            o.start = s; o.dur = e - s; o.src = i;
            out[n++] = o;
        }
    }
    return n;
}

/* ======================================================================== Connect
 * New notes fill the gaps between consecutive notes (the top note of a chord), at Rate, their pitches on the line from
 * one note to the next, moved at random by up to Spread (scale degrees with Scale Mode on, else semitones). Density is
 * the chance that a place in a gap gets a note; Tie the chance that a new note lasts until the next original note.
 * The originals stay. */
enum { CON_RATE, CON_SPREAD, CON_DENSITY, CON_TIE };
static const lrx_param connect_params[] = {
    {"rate", "Rate", LRX_LIST, 0, XMT_NRATE - 1, 2, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Connect"},
    {"spread", "Spread", LRX_RANGE, 0, 12, 2, 1, "st", NULL, 0, LRX_P_RESEED, "Connect"},
    {"density", "Density", LRX_RANGE, 0, 100, 100, 1, "%", NULL, 0, LRX_P_RESEED, "Connect"},
    {"tie", "Tie", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, LRX_P_RESEED, "Connect"},
};
static int32_t connect_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    memcpy(out, in, sizeof *in * (size_t)nin);
    int n = nin;
    double rate = xmt_rate(c, CON_RATE), dens = xmt_v(c, CON_DENSITY) / 100.0, tie = xmt_v(c, CON_TIE) / 100.0;
    int spread = xmt_vi(c, CON_SPREAD);
    xmt_scale sc = xmt_scale_of(c);
    xmt_rng rng; xmt_seed(&rng, c->seed, 3);
    /* the line: the top note at each start, in time */
    static lrx_note line[8192]; int nl = 0;
    lrx_note *srt = out;   /* sorted copy in out's first nin */
    xmt_sort(srt, nin);
    for (int i = 0; i < nin && nl < 8192;) {
        int j = xmt_chord_end(srt, nin, i), top = j - 1;
        line[nl++] = srt[top];
        i = j;
    }
    for (int i = 0; i + 1 < nl; i++) {
        const lrx_note *a = &line[i], *b = &line[i + 1];
        double from = a->start + a->dur, to = b->start;
        if (to - from < rate - XMT_EPS) continue;
        int slots = (int)floor((to - from) / rate + XMT_EPS);
        for (int k = 0; k < slots && n < max; k++) {
            if (xmt_unit(&rng) >= dens) continue;
            double t = from + k * rate, u = (t + rate * 0.5 - a->start) / (b->start - a->start);
            int p = (int)lround(a->pitch + (b->pitch - a->pitch) * u);
            if (spread) p = xmt_step(&sc, p, xmt_below(&rng, 2 * spread + 1) - spread);
            if (sc.on) p = xmt_snap_scale(&sc, p);
            int v = (int)lround(a->vel + (b->vel - a->vel) * u);
            double d = xmt_unit(&rng) < tie ? to - t : rate;
            out[n++] = xmt_note(p, t, d, v);
        }
    }
    return n;
}

/* ======================================================================== Ornament
 * Before each note: a flam (one note of the same pitch) and / or grace notes (Amount notes of equal length).
 * Position is a share of one grid step: positive replaces the note's beginning (the note starts later, its end stays),
 * negative puts them before it. Grace Notes' Pitch: Same, or every other one a step higher (High) or lower (Low);
 * Velocity is a share of the note's; Chance a share of the note's chance. */
enum { ORN_FLAM, ORN_FPOS, ORN_FVEL, ORN_GRACE, ORN_GPITCH, ORN_GPOS, ORN_GVEL, ORN_GCHANCE, ORN_GAMOUNT };
static const char *const orn_pitch_items[] = {"High", "Low", "Same"};
static const lrx_param ornament_params[] = {
    {"flam", "Flam", LRX_TOGGLE, 0, 1, 1, 1, NULL, NULL, 0, 0, "Flam"},
    {"flam_pos", "Position", LRX_RANGE, -100, 100, -50, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Flam"},
    {"flam_vel", "Velocity", LRX_RANGE, 0, 100, 60, 1, "%", NULL, 0, 0, "Flam"},
    {"grace", "Grace Notes", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Grace Notes"},
    {"grace_pitch", "Pitch", LRX_LIST, 0, 2, 0, 0, NULL, orn_pitch_items, 3, 0, "Grace Notes"},
    {"grace_pos", "Position", LRX_RANGE, -100, 100, -100, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Grace Notes"},
    {"grace_vel", "Velocity", LRX_RANGE, 0, 100, 70, 1, "%", NULL, 0, 0, "Grace Notes"},
    {"grace_chance", "Chance", LRX_RANGE, 0, 100, 100, 1, "%", NULL, 0, 0, "Grace Amount"},
    {"grace_amount", "Amount", LRX_RANGE, 1, 8, 2, 1, NULL, NULL, 0, 0, "Grace Amount"},
};
static int32_t ornament_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    double g = xmt_grid(c);
    int flam = xmt_vi(c, ORN_FLAM), grace = xmt_vi(c, ORN_GRACE), gp = xmt_vi(c, ORN_GPITCH), amount = xmt_clampi(xmt_vi(c, ORN_GAMOUNT), 1, 8);
    double fpos = xmt_v(c, ORN_FPOS) / 100.0 * g, fvel = xmt_v(c, ORN_FVEL) / 100.0;
    double gpos = xmt_v(c, ORN_GPOS) / 100.0 * g, gvel = xmt_v(c, ORN_GVEL) / 100.0, gch = xmt_v(c, ORN_GCHANCE) / 100.0;
    xmt_scale sc = xmt_scale_of(c);
    int n = 0;
    for (int i = 0; i < nin; i++) {
        lrx_note o = in[i]; o.src = i;
        double end = o.start + o.dur;
        if (grace && fabs(gpos) > XMT_EPS) {
            double span = fabs(gpos), d = span / amount, s0 = gpos < 0 ? o.start - span : o.start;
            if (gpos > 0 && span > o.dur * 0.9) { span = o.dur * 0.9; d = span / amount; }
            for (int k = 0; k < amount && n < max; k++) {
                lrx_note gn = o;
                int up = (amount - k) % 2 == 0;   /* alternating, the one before the note at its pitch */
                if (gp == 0 && up) gn.pitch = xmt_clampi(xmt_step(&sc, o.pitch, 1), 0, 127);
                else if (gp == 1 && up) gn.pitch = xmt_clampi(xmt_step(&sc, o.pitch, -1), 0, 127);
                gn.start = s0 + k * d; gn.dur = d; gn.vel = xmt_clampi((int)lround(o.vel * gvel), 1, 127); gn.prob = o.prob * (float)gch;
                gn.src = i;
                out[n++] = gn;
            }
            if (gpos > 0) { o.start += span; o.dur = end - o.start; }
        }
        if (flam && fabs(fpos) > XMT_EPS && n < max) {
            double span = fabs(fpos);
            lrx_note f = o;
            f.vel = xmt_clampi((int)lround(o.vel * fvel), 1, 127); f.src = i;
            if (fpos < 0) { f.start = o.start - span; f.dur = span; }
            else { if (span > o.dur * 0.9) span = o.dur * 0.9; f.dur = span; o.start += span; o.dur = end - o.start; }
            out[n++] = f;
        }
        if (n < max) out[n++] = o;
    }
    return n;
}

/* ======================================================================== Quantize
 * Starts and / or ends moved towards the grid (Live's quantize): To is the grid (Grid: the piano roll's), Amount how
 * far (100 %: onto it). The start alone moves the note; a quantized end lengthens or shortens it; a note never becomes
 * shorter than 1/64 of a bar. */
enum { QZ_TO, QZ_AMOUNT, QZ_START, QZ_END };
static const char *const qz_items[] = {"Grid", "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const double qz_beats[] = {0, 1, 0.5, 1.0 / 3, 0.25, 1.0 / 6, 0.125};
static const lrx_param quantize_params[] = {
    {"to", "Quantize To", LRX_LIST, 0, 6, 0, 0, NULL, qz_items, 7, 0, "Quantize"},
    {"amount", "Amount", LRX_RANGE, 0, 100, 100, 1, "%", NULL, 0, 0, "Quantize"},
    {"start", "Start", LRX_TOGGLE, 0, 1, 1, 1, NULL, NULL, 0, 0, "Quantize"},
    {"end", "End", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Quantize"},
};
static int32_t quantize_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    int to = xmt_clampi(xmt_vi(c, QZ_TO), 0, 6);
    double q = to ? qz_beats[to] : xmt_grid(c), amt = xmt_v(c, QZ_AMOUNT) / 100.0;
    int qs = xmt_vi(c, QZ_START), qe = xmt_vi(c, QZ_END);
    double minlen = (c->sig_den > 0 ? c->sig_num * 4.0 / c->sig_den : 4) / 64;
    for (int i = 0; i < nin; i++) {
        lrx_note o = in[i]; o.src = i;
        double s = o.start, e = o.start + o.dur;
        if (qs) s += (round(s / q) * q - s) * amt;
        if (qe) e += (round(e / q) * q - e) * amt;
        else e = s + o.dur;   /* the start alone: the note moves, its length stays */
        if (e - s < minlen) e = s + minlen;
        o.start = s; o.dur = e - s;
        out[i] = o;
    }
    return nin;
}

/* ======================================================================== Recombine
 * One property (Dimension) is passed around among the notes, which stay where they are otherwise: in time order,
 * Shuffle permutes the values at random, Mirror reverses them, Rotate moves them Rotation places on (in this order).
 * Rotate on Grid (Position only) moves the positions by grid steps within the span instead, wrapping round. */
enum { RC_DIM, RC_SHUFFLE, RC_MIRROR, RC_ROTATE, RC_ONGRID };
static const char *const rc_dims[] = {"Position", "Pitch", "Duration", "Velocity"};
static const lrx_param recombine_params[] = {
    {"dimension", "Dimension", LRX_LIST, 0, 3, 1, 0, NULL, rc_dims, 4, 0, "Recombine"},
    {"shuffle", "Shuffle", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, LRX_P_RESEED, "Recombine"},
    {"mirror", "Mirror", LRX_TOGGLE, 0, 1, 1, 1, NULL, NULL, 0, 0, "Recombine"},
    {"rotate", "Rotation", LRX_RANGE, -32, 32, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, "Recombine"},
    {"ongrid", "Rotate on Grid", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Options"},
};
static int32_t recombine_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    if (nin > 4096) nin = 4096;
    for (int i = 0; i < nin; i++) { out[i] = in[i]; out[i].src = i; }
    xmt_sort(out, nin);
    int dim = xmt_clampi(xmt_vi(c, RC_DIM), 0, 3), rot = xmt_vi(c, RC_ROTATE);
    xmt_rng rng; xmt_seed(&rng, c->seed, 5);
    if (dim == 0 && xmt_vi(c, RC_ONGRID)) {   /* positions by grid steps, wrapping in the span */
        double g = xmt_grid(c), a = c->range_start, span = xmt_span(c);
        for (int i = 0; i < nin; i++) { double t = out[i].start - a + rot * g; t = fmod(t, span); if (t < 0) t += span; out[i].start = a + t; }
    }
    static double v[4096];
    for (int i = 0; i < nin; i++) v[i] = dim == 0 ? out[i].start : dim == 1 ? out[i].pitch : dim == 2 ? out[i].dur : out[i].vel;
    if (xmt_vi(c, RC_SHUFFLE)) for (int i = nin - 1; i > 0; i--) { int j = xmt_below(&rng, i + 1); double t = v[i]; v[i] = v[j]; v[j] = t; }
    if (xmt_vi(c, RC_MIRROR)) for (int i = 0; i < nin / 2; i++) { double t = v[i]; v[i] = v[nin - 1 - i]; v[nin - 1 - i] = t; }
    if (rot && !(dim == 0 && xmt_vi(c, RC_ONGRID)) && nin > 1) {
        static double w[4096]; int r = ((rot % nin) + nin) % nin;
        for (int i = 0; i < nin; i++) w[(i + r) % nin] = v[i];
        memcpy(v, w, sizeof v[0] * (size_t)nin);
    }
    for (int i = 0; i < nin; i++) {
        if (dim == 0) out[i].start = v[i];
        else if (dim == 1) out[i].pitch = (int)v[i];
        else if (dim == 2) out[i].dur = v[i];
        else out[i].vel = (int)v[i];
    }
    return nin;
}

/* ======================================================================== Span
 * The notes' lengths by articulation: Legato lasts until the next note starts (the last until the span's end), Tenuto
 * keeps the length, Staccato is half the smallest distance between two starts. Offset then adds up to a grid step
 * (negative: shortens); Variation changes each length at random by up to that much (positive: shorter, negative:
 * longer). */
enum { SPAN_ART, SPAN_OFFSET, SPAN_VAR };
static const char *const span_items[] = {"Legato", "Tenuto", "Staccato"};
static const lrx_param span_params[] = {
    {"articulation", "Articulation", LRX_LIST, 0, 2, 0, 0, NULL, span_items, 3, 0, "Span"},
    {"offset", "Offset", LRX_RANGE, -100, 100, 0, 1, "%", NULL, 0, LRX_P_BIPOLAR, "Span"},
    {"variation", "Variation", LRX_RANGE, -100, 100, 0, 1, "%", NULL, 0, LRX_P_BIPOLAR | LRX_P_RESEED, "Span"},
};
static int32_t span_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    for (int i = 0; i < nin; i++) { out[i] = in[i]; out[i].src = i; }
    xmt_sort(out, nin);
    int art = xmt_clampi(xmt_vi(c, SPAN_ART), 0, 2);
    double g = xmt_grid(c), off = xmt_v(c, SPAN_OFFSET) / 100.0 * g, var = xmt_v(c, SPAN_VAR) / 100.0;
    xmt_rng rng; xmt_seed(&rng, c->seed, 6);
    double mind = 1e9;
    for (int i = 0; i + 1 < nin; i++) { double d = out[i + 1].start - out[i].start; if (d > XMT_EPS && d < mind) mind = d; }
    if (mind > 1e8) mind = g * 2;
    for (int i = 0; i < nin; i++) {
        double d = out[i].dur;
        if (art == 0) {   /* until the next start that is later */
            int j = i + 1; while (j < nin && out[j].start <= out[i].start + XMT_EPS) j++;
            d = (j < nin ? out[j].start : (c->range_end > out[i].start ? c->range_end : out[i].start + out[i].dur)) - out[i].start;
        } else if (art == 2) d = mind / 2;
        d += off;
        if (var) d *= 1 - var * xmt_unit(&rng);
        out[i].dur = d < 1.0 / 128 ? 1.0 / 128 : d;
    }
    return nin;
}

/* ======================================================================== Time Warp
 * The notes' times are stretched along a speed curve over the span: speed 2 plays that stretch twice as fast (notes
 * closer), 0.5 half as fast. The curve runs from Start Speed to End Speed through up to three breakpoints (Time: where
 * in the span, Speed: the speed there), joined in straight lines. Preserve Time Range scales the result back onto the
 * span; Include Note End warps the ends too (else each note keeps its length); Quantize snaps the new starts to the
 * grid. */
enum { TW_S0, TW_S1, TW_QUANT, TW_PRESERVE, TW_B1, TW_T1, TW_V1, TW_B2, TW_T2, TW_V2, TW_B3, TW_T3, TW_V3, TW_ENDS };
static const lrx_param timewarp_params[] = {
    {"speed_start", "Start Speed", LRX_RANGE, 0.25, 4, 1, 0.01, "x", NULL, 0, LRX_P_EXP, "Curve"},
    {"speed_end", "End Speed", LRX_RANGE, 0.25, 4, 2, 0.01, "x", NULL, 0, LRX_P_EXP, "Curve"},
    {"quantize", "Quantize", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Curve"},
    {"preserve", "Preserve Range", LRX_TOGGLE, 0, 1, 1, 1, NULL, NULL, 0, 0, "Curve"},
    {"bp1", "Breakpoint 1", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Breakpoint 1"},
    {"bp1_time", "Time 1", LRX_RANGE, 0, 100, 50, 1, "%", NULL, 0, 0, "Breakpoint 1"},
    {"bp1_speed", "Speed 1", LRX_RANGE, 0.25, 4, 1, 0.01, "x", NULL, 0, LRX_P_EXP, "Breakpoint 1"},
    {"bp2", "Breakpoint 2", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Breakpoint 2"},
    {"bp2_time", "Time 2", LRX_RANGE, 0, 100, 66, 1, "%", NULL, 0, 0, "Breakpoint 2"},
    {"bp2_speed", "Speed 2", LRX_RANGE, 0.25, 4, 1, 0.01, "x", NULL, 0, LRX_P_EXP, "Breakpoint 2"},
    {"bp3", "Breakpoint 3", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Breakpoint 3"},
    {"bp3_time", "Time 3", LRX_RANGE, 0, 100, 83, 1, "%", NULL, 0, 0, "Breakpoint 3"},
    {"bp3_speed", "Speed 3", LRX_RANGE, 0.25, 4, 1, 0.01, "x", NULL, 0, LRX_P_EXP, "Breakpoint 3"},
    {"ends", "Include Note End", LRX_TOGGLE, 0, 1, 0, 1, NULL, NULL, 0, 0, "Breakpoint 3"},
};
static int32_t timewarp_visible(void *inst, int32_t p, const double *v) {
    (void)inst;
    if (p == TW_T1 || p == TW_V1) return v[TW_B1] >= 0.5;
    if (p == TW_T2 || p == TW_V2) return v[TW_B2] >= 0.5;
    if (p == TW_T3 || p == TW_V3) return v[TW_B3] >= 0.5;
    return 1;
}
typedef struct { int n; double u[5], s[5]; } tw_curve;
static double tw_speed(const tw_curve *cv, double u) {
    for (int i = 0; i + 1 < cv->n; i++)
        if (u <= cv->u[i + 1]) { double w = cv->u[i + 1] - cv->u[i]; return w > 0 ? cv->s[i] + (cv->s[i + 1] - cv->s[i]) * (u - cv->u[i]) / w : cv->s[i + 1]; }
    return cv->s[cv->n - 1];
}
static double tw_map(const tw_curve *cv, double u) {   /* the warped position of u (0..1): the integral of 1 / speed */
    if (u <= 0) return u / cv->s[0];
    int steps = 256; double h = (u > 1 ? 1 : u) / steps, acc = 0;
    for (int k = 0; k < steps; k++) acc += h / tw_speed(cv, (k + 0.5) * h);
    if (u > 1) acc += (u - 1) / cv->s[cv->n - 1];
    return acc;
}
static int32_t timewarp_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    tw_curve cv; cv.n = 0;
    cv.u[cv.n] = 0; cv.s[cv.n++] = xmt_v(c, TW_S0);
    struct { double u, s; } bp[3]; int nb = 0;
    for (int k = 0; k < 3; k++) if (xmt_vi(c, TW_B1 + 3 * k)) { bp[nb].u = xmt_v(c, TW_T1 + 3 * k) / 100.0; bp[nb].s = xmt_v(c, TW_V1 + 3 * k); nb++; }
    for (int i = 1; i < nb; i++) for (int j = i; j > 0 && bp[j - 1].u > bp[j].u; j--) { double tu = bp[j].u, ts = bp[j].s; bp[j] = bp[j - 1]; bp[j - 1].u = tu; bp[j - 1].s = ts; }
    for (int k = 0; k < nb; k++) { cv.u[cv.n] = bp[k].u; cv.s[cv.n++] = bp[k].s; }
    cv.u[cv.n] = 1; cv.s[cv.n++] = xmt_v(c, TW_S1);
    for (int i = 0; i < cv.n; i++) if (cv.s[i] < 0.01) cv.s[i] = 0.01;
    double a = c->range_start, span = xmt_span(c), total = tw_map(&cv, 1.0);
    double scale = xmt_vi(c, TW_PRESERVE) && total > 0 ? 1.0 / total : 1.0, g = xmt_grid(c);
    for (int i = 0; i < nin; i++) {
        lrx_note o = in[i]; o.src = i;
        double u0 = (o.start - a) / span, u1 = (o.start + o.dur - a) / span;
        double s = a + tw_map(&cv, u0) * scale * span;
        double e = xmt_vi(c, TW_ENDS) ? a + tw_map(&cv, u1) * scale * span : s + o.dur;
        if (xmt_vi(c, TW_QUANT)) { double q = round(s / g) * g; e += q - s; s = q; }
        o.start = s; o.dur = e - s > 1.0 / 128 ? e - s : 1.0 / 128;
        out[i] = o;
    }
    return nin;
}

/* ======================================================================== Velocity Shaper
 * The velocities follow an envelope over the span, from Minimum to Maximum: Shape is one of the drawn shapes or
 * Custom (four levels, joined in straight lines). Loop repeats the envelope that many times over the span; Rotate moves
 * it by Division steps. */
enum { VS_SHAPE, VS_MIN, VS_MAX, VS_LOOP, VS_ROTATE, VS_DIV, VS_P1, VS_P2, VS_P3, VS_P4 };
static const char *const vs_shapes[] = {"Ramp Up", "Ramp Down", "Triangle", "Sine", "Square", "Saw Steps", "Random", "Custom"};
static const char *const vs_divs[] = {"Grid", "1/32", "1/16", "1/8", "1/4", "1/2", "1 bar"};
static const double vs_div_beats[] = {0, 0.125, 0.25, 0.5, 1, 2, 4};
static const lrx_param velshape_params[] = {
    {"shape", "Shape", LRX_LIST, 0, 7, 1, 0, NULL, vs_shapes, 8, LRX_P_RESEED, "Shape"},
    {"min", "Minimum", LRX_RANGE, 1, 127, 40, 1, NULL, NULL, 0, 0, "Shape"},
    {"max", "Maximum", LRX_RANGE, 1, 127, 127, 1, NULL, NULL, 0, 0, "Shape"},
    {"loop", "Loop", LRX_RANGE, 1, 16, 1, 1, NULL, NULL, 0, 0, "Shape"},
    {"rotate", "Rotate", LRX_RANGE, -16, 16, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, "Rotate"},
    {"division", "Division", LRX_LIST, 0, 6, 0, 0, NULL, vs_divs, 7, 0, "Rotate"},
    {"p1", "Level 1", LRX_RANGE, 0, 100, 100, 1, "%", NULL, 0, 0, "Custom"},
    {"p2", "Level 2", LRX_RANGE, 0, 100, 30, 1, "%", NULL, 0, 0, "Custom"},
    {"p3", "Level 3", LRX_RANGE, 0, 100, 70, 1, "%", NULL, 0, 0, "Custom"},
    {"p4", "Level 4", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, 0, "Custom"},
};
static int32_t velshape_visible(void *inst, int32_t p, const double *v) { (void)inst; return p < VS_P1 || (int)lround(v[VS_SHAPE]) == 7; }
static double vs_env(const lrx_context *c, int shape, double u, int idx, uint32_t seed) {   /* 0..1 at u in 0..1 */
    switch (shape) {
    case 0: return u;
    case 1: return 1 - u;
    case 2: return u < 0.5 ? u * 2 : 2 - u * 2;
    case 3: return 0.5 + 0.5 * sin(u * 2 * M_PI);
    case 4: return u < 0.5 ? 1 : 0;
    case 5: return floor(u * 4) / 3.0 > 1 ? 1 : floor(u * 4) / 3.0;
    case 6: { xmt_rng r; xmt_seed(&r, seed, 7 + (uint32_t)idx * 31); return xmt_unit(&r); }
    default: {
        double l[4] = {xmt_v(c, VS_P1) / 100, xmt_v(c, VS_P2) / 100, xmt_v(c, VS_P3) / 100, xmt_v(c, VS_P4) / 100};
        double x = u * 3; int k = (int)floor(x); if (k >= 3) return l[3];
        return l[k] + (l[k + 1] - l[k]) * (x - k);
    }
    }
}
static int32_t velshape_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst;
    if (nin > max) nin = max;
    int shape = xmt_clampi(xmt_vi(c, VS_SHAPE), 0, 7), loops = xmt_clampi(xmt_vi(c, VS_LOOP), 1, 16), rot = xmt_vi(c, VS_ROTATE);
    int lo = xmt_clampi(xmt_vi(c, VS_MIN), 1, 127), hi = xmt_clampi(xmt_vi(c, VS_MAX), 1, 127);
    int dv = xmt_clampi(xmt_vi(c, VS_DIV), 0, 6);
    double div = dv ? vs_div_beats[dv] : xmt_grid(c), span = xmt_span(c), seg = span / loops;
    for (int i = 0; i < nin; i++) {
        lrx_note o = in[i]; o.src = i;
        double t = o.start - c->range_start - rot * div;
        double u = fmod(t, seg) / seg; if (u < 0) u += 1;
        int idx = (int)floor(t / (div > 0 ? div : 0.25));
        o.vel = xmt_clampi((int)lround(lo + (hi - lo) * vs_env(c, shape, u, idx, c->seed)), 1, 127);
        out[i] = o;
    }
    return nin;
}

/* the pattern of `hits` in `steps` places spread as evenly as possible (Bjorklund's algorithm, as Euclidean rhythms) */
static void xmt_euclid(int steps, int hits, int *on) {
    for (int i = 0; i < steps; i++) on[i] = 0;
    if (hits <= 0 || steps <= 0) return;
    if (hits >= steps) { for (int i = 0; i < steps; i++) on[i] = 1; return; }
    for (int i = 0; i < steps; i++) on[i] = ((i * hits) % steps) < hits;   /* the evenly spread, first place on */
}

/* ======================================================================== Rhythm
 * A rhythm for one pitch (a Drum Rack pad on a drum track), repeated over the span: Steps places of Step Duration,
 * Density of them played; Pattern picks one of the ways to place them (1: as evenly as possible), Shift moves the
 * pattern by steps. Split is the chance that a played step is played as two halves. Every Accent Frequency-th note
 * (moved by Accent Offset) has the Accent velocity, the others Velocity. */
enum { RH_PITCH, RH_STEPS, RH_PATTERN, RH_DENSITY, RH_DUR, RH_SPLIT, RH_SHIFT, RH_VEL, RH_ACCENT, RH_AFREQ, RH_AOFF };
static const lrx_param rhythm_params[] = {
    {"pitch", "Pitch", LRX_RANGE, 0, 127, 36, 1, NULL, NULL, 0, LRX_P_NOTE, "Rhythm"},
    {"steps", "Steps", LRX_RANGE, 1, 16, 16, 1, NULL, NULL, 0, 0, "Rhythm"},
    {"pattern", "Pattern", LRX_RANGE, 1, 16, 1, 1, NULL, NULL, 0, 0, "Rhythm"},
    {"density", "Density", LRX_RANGE, 0, 16, 4, 1, NULL, NULL, 0, 0, "Rhythm"},
    {"duration", "Step Duration", LRX_LIST, 0, XMT_NRATE - 1, 2, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Timing"},
    {"split", "Split", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, LRX_P_RESEED, "Timing"},
    {"shift", "Shift", LRX_RANGE, -15, 15, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, "Timing"},
    {"velocity", "Velocity", LRX_RANGE, 1, 127, 90, 1, NULL, NULL, 0, 0, "Velocity"},
    {"accent", "Accent", LRX_RANGE, 1, 127, 120, 1, NULL, NULL, 0, 0, "Velocity"},
    {"accent_freq", "Accent Freq", LRX_RANGE, 0, 16, 0, 1, NULL, NULL, 0, 0, "Velocity"},
    {"accent_off", "Accent Offset", LRX_RANGE, -15, 15, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, "Velocity"},
};
static void rhythm_pattern(int steps, int hits, int variant, int *on) {
    xmt_euclid(steps, hits, on);
    if (variant <= 1 || hits <= 0 || hits >= steps) return;
    /* the other patterns: the hits on places of their own, the first one always on the first step, the same for the
     * same Steps, Density and Pattern */
    xmt_rng r; xmt_seed(&r, (uint32_t)(steps * 977 + hits * 131 + variant), 9);
    int place[16], k = 0;
    for (int i = 1; i < steps; i++) place[k++] = i;
    for (int i = k - 1; i > 0; i--) { int j = xmt_below(&r, i + 1), t = place[i]; place[i] = place[j]; place[j] = t; }
    for (int i = 0; i < steps; i++) on[i] = 0;
    on[0] = 1;
    for (int i = 0; i < hits - 1; i++) on[place[i]] = 1;
}
static int32_t rhythm_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst; (void)in; (void)nin;
    int steps = xmt_clampi(xmt_vi(c, RH_STEPS), 1, 16), hits = xmt_clampi(xmt_vi(c, RH_DENSITY), 0, steps);
    int shift = xmt_vi(c, RH_SHIFT), afreq = xmt_vi(c, RH_AFREQ), aoff = xmt_vi(c, RH_AOFF), pitch = xmt_clampi(xmt_vi(c, RH_PITCH), 0, 127);
    double dur = xmt_rate(c, RH_DUR), split = xmt_v(c, RH_SPLIT) / 100.0;
    int on[16]; rhythm_pattern(steps, hits, xmt_vi(c, RH_PATTERN), on);
    xmt_rng rng; xmt_seed(&rng, c->seed, 10);
    int n = 0, hit = 0;
    double a = c->range_start, b = c->range_end > a ? c->range_end : a + 4;
    for (int k = 0; a + k * dur < b - XMT_EPS && n < max; k++) {
        int s = (((k - shift) % steps) + steps) % steps;
        if (!on[s]) continue;
        int acc = afreq > 0 && (((hit - aoff) % afreq) + afreq) % afreq == 0;
        int vel = xmt_vi(c, acc ? RH_ACCENT : RH_VEL);
        hit++;
        double t = a + k * dur;
        if (xmt_unit(&rng) < split) {
            if (n < max) out[n++] = xmt_note(pitch, t, dur / 2, vel);
            if (n < max) out[n++] = xmt_note(pitch, t + dur / 2, dur / 2, vel);
        } else out[n++] = xmt_note(pitch, t, dur, vel);
    }
    return n;
}

/* ======================================================================== Seed
 * Random notes inside ranges: pitch (in the scale with Scale Mode on), duration and velocity. Density is how many
 * notes: that share of the pitches in the range, over the span. Voices is the most notes sounding at once. */
enum { SD_PMIN, SD_PMAX, SD_DMIN, SD_DMAX, SD_VMIN, SD_VMAX, SD_VOICES, SD_DENSITY };
static const lrx_param seed_params[] = {
    {"pitch_min", "Min Pitch", LRX_RANGE, 0, 127, 48, 1, NULL, NULL, 0, LRX_P_NOTE, "Pitch"},
    {"pitch_max", "Max Pitch", LRX_RANGE, 0, 127, 72, 1, NULL, NULL, 0, LRX_P_NOTE, "Pitch"},
    {"dur_min", "Min Duration", LRX_LIST, 0, XMT_NRATE - 1, 2, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Pitch"},
    {"dur_max", "Max Duration", LRX_LIST, 0, XMT_NRATE - 1, 6, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Pitch"},
    {"vel_min", "Min Velocity", LRX_RANGE, 1, 127, 60, 1, NULL, NULL, 0, 0, "Velocity"},
    {"vel_max", "Max Velocity", LRX_RANGE, 1, 127, 110, 1, NULL, NULL, 0, 0, "Velocity"},
    {"voices", "Voices", LRX_RANGE, 1, 8, 1, 1, NULL, NULL, 0, 0, "Velocity"},
    {"density", "Density", LRX_RANGE, 1, 200, 50, 1, "%", NULL, 0, 0, "Velocity"},
};
static int32_t seed_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst; (void)in; (void)nin;
    xmt_scale sc = xmt_scale_of(c);
    int lo = xmt_vi(c, SD_PMIN), hi = xmt_vi(c, SD_PMAX);
    if (hi < lo) { int t = lo; lo = hi; hi = t; }
    int pitches[128], np = 0;
    for (int p = lo; p <= hi; p++) if (!sc.on || xmt_in_scale(&sc, p)) pitches[np++] = p;
    if (!np) pitches[np++] = lo;
    double dlo = xmt_rate(c, SD_DMIN), dhi = xmt_rate(c, SD_DMAX); if (dhi < dlo) { double t = dlo; dlo = dhi; dhi = t; }
    int vlo = xmt_vi(c, SD_VMIN), vhi = xmt_vi(c, SD_VMAX); if (vhi < vlo) { int t = vlo; vlo = vhi; vhi = t; }
    int voices = xmt_clampi(xmt_vi(c, SD_VOICES), 1, 8);
    double span = xmt_span(c), g = xmt_grid(c);
    int count = (int)lround(np * xmt_v(c, SD_DENSITY) / 100.0 * span / 4);   /* per bar of 4 beats */
    if (count < 1) count = 1;
    xmt_rng rng; xmt_seed(&rng, c->seed, 11);
    int n = 0, slots = (int)floor(span / g + XMT_EPS); if (slots < 1) slots = 1;
    for (int k = 0; k < count * 4 && n < count && n < max; k++) {
        double t = c->range_start + xmt_below(&rng, slots) * g;
        double d = dlo + (dhi - dlo) * xmt_unit(&rng); d = round(d / g) * g; if (d < g) d = g < dlo ? dlo : g;
        if (t + d > c->range_start + span) d = c->range_start + span - t;
        if (d <= XMT_EPS) continue;
        int sounding = 0, p = pitches[xmt_below(&rng, np)], clash = 0;
        for (int i = 0; i < n; i++) if (out[i].start < t + d - XMT_EPS && out[i].start + out[i].dur > t + XMT_EPS) { sounding++; if (out[i].pitch == p) clash = 1; }
        if (sounding >= voices || clash) continue;
        out[n++] = xmt_note(p, t, d, vlo + xmt_below(&rng, vhi - vlo + 1));
    }
    return n;
}

/* ======================================================================== Shape
 * Notes follow a shape between Minimum and Maximum pitch (in the scale with Scale Mode on): one note per Rate step
 * where the shape gives its pitch; Density is the share of steps played, Jitter moves pitches at random (within the
 * range), Tie the chance that a note lasts until the next. */
enum { SH_SHAPE, SH_MIN, SH_MAX, SH_RATE, SH_DENSITY, SH_JITTER, SH_TIE, SH_CYCLES };
static const char *const sh_shapes[] = {"Rise", "Fall", "Arch", "Valley", "Sine", "Saw", "Square", "Zigzag"};
static const lrx_param shape_params[] = {
    {"shape", "Shape", LRX_LIST, 0, 7, 2, 0, NULL, sh_shapes, 8, 0, "Shape"},
    {"min", "Min Pitch", LRX_RANGE, 0, 127, 55, 1, NULL, NULL, 0, LRX_P_NOTE, "Shape"},
    {"max", "Max Pitch", LRX_RANGE, 0, 127, 79, 1, NULL, NULL, 0, LRX_P_NOTE, "Shape"},
    {"rate", "Rate", LRX_LIST, 0, XMT_NRATE - 1, 2, 0, NULL, xmt_rate_items, XMT_NRATE, 0, "Shape"},
    {"density", "Density", LRX_RANGE, 0, 100, 80, 1, "%", NULL, 0, LRX_P_RESEED, "Feel"},
    {"jitter", "Jitter", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, LRX_P_RESEED, "Feel"},
    {"tie", "Tie", LRX_RANGE, 0, 100, 0, 1, "%", NULL, 0, LRX_P_RESEED, "Feel"},
    {"cycles", "Cycles", LRX_RANGE, 1, 8, 1, 1, NULL, NULL, 0, 0, "Feel"},
};
static double sh_level(int shape, double u) {
    u -= floor(u);
    switch (shape) {
    case 0: return u;
    case 1: return 1 - u;
    case 2: return sin(u * M_PI);
    case 3: return 1 - sin(u * M_PI);
    case 4: return 0.5 + 0.5 * sin(u * 2 * M_PI);
    case 5: return fmod(u * 2, 1.0);
    case 6: return u < 0.5 ? 1 : 0;
    default: return fabs(fmod(u * 4, 2.0) - 1);
    }
}
static int32_t shape_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst; (void)in; (void)nin;
    xmt_scale sc = xmt_scale_of(c);
    int lo = xmt_vi(c, SH_MIN), hi = xmt_vi(c, SH_MAX); if (hi < lo) { int t = lo; lo = hi; hi = t; }
    int shape = xmt_clampi(xmt_vi(c, SH_SHAPE), 0, 7), cycles = xmt_clampi(xmt_vi(c, SH_CYCLES), 1, 8);
    double rate = xmt_rate(c, SH_RATE), dens = xmt_v(c, SH_DENSITY) / 100.0, jit = xmt_v(c, SH_JITTER) / 100.0, tie = xmt_v(c, SH_TIE) / 100.0;
    double span = xmt_span(c);
    xmt_rng rng; xmt_seed(&rng, c->seed, 12);
    int n = 0;
    for (int k = 0; c->range_start + k * rate < c->range_start + span - XMT_EPS && n < max; k++) {
        double t = c->range_start + k * rate, u = (t - c->range_start + rate / 2) / span * cycles;
        int played = xmt_unit(&rng) < dens;
        double lev = sh_level(shape, u) + (xmt_unit(&rng) - 0.5) * 2 * jit * 0.5;
        if (!played) continue;
        lev = xmt_clampd(lev, 0, 1);
        int p = (int)lround(lo + (hi - lo) * lev);
        if (sc.on) { p = xmt_snap_scale(&sc, p); if (p > hi) p = xmt_step(&sc, p, -1); if (p < lo) p = xmt_step(&sc, p, 1); }
        out[n++] = xmt_note(xmt_clampi(p, 0, 127), t, rate, 100);
    }
    for (int i = 0; i < n; i++) if (xmt_unit(&rng) < tie) {   /* tied: until the next note */
        double next = i + 1 < n ? out[i + 1].start : c->range_start + span;
        out[i].dur = next - out[i].start;
    }
    return n;
}

/* ======================================================================== Stacks
 * Chords from the Set's scale (major on the Set's root without one): Chords of them in a row over the span, each on a
 * scale degree, stacked in thirds of the scale (Type: Triad, Seventh, Ninth, Sus2, Sus4, Power), turned by Inversion
 * (positive: the lowest notes up an octave, negative: the highest down), Voicing spreads them (Open: the middle note
 * an octave up; Drop 2: the second highest an octave down). */
enum { ST_COUNT, ST_OCTAVE, ST_VOICING, ST_VEL, ST_C0 };
#define ST_PER 3
static const char *const st_degrees[] = {"I", "II", "III", "IV", "V", "VI", "VII"};
static const char *const st_types[] = {"Triad", "Seventh", "Ninth", "Sus2", "Sus4", "Power"};
static const char *const st_voicings[] = {"Close", "Open", "Drop 2"};
#define ST_CHORD(i, deg, nm, bank) \
    {"degree" #i, nm, LRX_LIST, 0, 6, deg, 0, NULL, st_degrees, 7, 0, bank}, \
    {"type" #i, "Type", LRX_LIST, 0, 5, 0, 0, NULL, st_types, 6, 0, bank}, \
    {"inversion" #i, "Inversion", LRX_RANGE, -3, 3, 0, 1, NULL, NULL, 0, LRX_P_BIPOLAR, bank}
static const lrx_param stacks_params[] = {
    {"chords", "Chords", LRX_RANGE, 1, 8, 4, 1, NULL, NULL, 0, 0, "Stacks"},
    {"octave", "Octave", LRX_RANGE, 1, 6, 3, 1, NULL, NULL, 0, 0, "Stacks"},
    {"voicing", "Voicing", LRX_LIST, 0, 2, 0, 0, NULL, st_voicings, 3, 0, "Stacks"},
    {"velocity", "Velocity", LRX_RANGE, 1, 127, 100, 1, NULL, NULL, 0, 0, "Stacks"},
    ST_CHORD(1, 0, "Chord 1", "Chord 1"), ST_CHORD(2, 5, "Chord 2", "Chord 2"), ST_CHORD(3, 3, "Chord 3", "Chord 3"),
    ST_CHORD(4, 4, "Chord 4", "Chord 4"), ST_CHORD(5, 0, "Chord 5", "Chord 5"), ST_CHORD(6, 5, "Chord 6", "Chord 6"),
    ST_CHORD(7, 3, "Chord 7", "Chord 7"), ST_CHORD(8, 4, "Chord 8", "Chord 8"),
};
static int32_t stacks_visible(void *inst, int32_t p, const double *v) { (void)inst; return p < ST_C0 || (p - ST_C0) / ST_PER < (int)lround(v[ST_COUNT]); }
static xmt_scale stacks_scale(const lrx_context *c) {
    xmt_scale s = xmt_scale_of(c);
    if (!s.on) { static const int major[7] = {0, 2, 4, 5, 7, 9, 11}; s.n = 7; memcpy(s.iv, major, sizeof major); }
    return s;
}
static int stacks_chord(const lrx_context *c, int degree, int type, int inv, int voicing, int octave, int *p) {
    xmt_scale s = stacks_scale(c);
    static const int thirds[6][5] = {{0, 2, 4, -1}, {0, 2, 4, 6, -1}, {0, 2, 4, 6, 8}, {0, 1, 4, -1}, {0, 3, 4, -1}, {0, 4, 7, -1}};
    int base = 12 * (octave + 2) + s.root, n = 0;   /* Octave 3: from C3 (60), as Live names it */
    for (int k = 0; k < 5 && thirds[type][k] >= 0; k++) {
        if (type == 5 && k == 2) { p[n++] = p[0] + 12; continue; }   /* power: root, fifth, octave */
        p[n++] = xmt_degree_pitch(&s, base, degree + thirds[type][k]);
    }
    for (int k = 0; k < inv && n; k++) {   /* the lowest up an octave */
        int lo = 0; for (int i = 1; i < n; i++) if (p[i] < p[lo]) lo = i;
        p[lo] += 12;
    }
    for (int k = 0; k < -inv && n; k++) {   /* the highest down an octave */
        int hi = 0; for (int i = 1; i < n; i++) if (p[i] > p[hi]) hi = i;
        p[hi] -= 12;
    }
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && p[j - 1] > p[j]; j--) { int t = p[j]; p[j] = p[j - 1]; p[j - 1] = t; }
    if (voicing == 1 && n >= 3) p[1] += 12;
    if (voicing == 2 && n >= 3) p[n - 2] -= 12;
    for (int i = 0; i < n; i++) p[i] = xmt_clampi(p[i], 0, 127);
    return n;
}
static int32_t stacks_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst; (void)in; (void)nin;
    int count = xmt_clampi(xmt_vi(c, ST_COUNT), 1, 8), oct = xmt_vi(c, ST_OCTAVE), voicing = xmt_vi(c, ST_VOICING), vel = xmt_vi(c, ST_VEL);
    double span = xmt_span(c), len = span / count;
    int n = 0;
    for (int k = 0; k < count; k++) {
        int p[8], m = stacks_chord(c, xmt_vi(c, ST_C0 + k * ST_PER), xmt_vi(c, ST_C0 + k * ST_PER + 1), xmt_vi(c, ST_C0 + k * ST_PER + 2), voicing, oct, p);
        for (int i = 0; i < m && n < max; i++) out[n++] = xmt_note(p[i], c->range_start + k * len, len, vel);
    }
    return n;
}
static int32_t stacks_status(void *inst, const double *v, char *b, int32_t cap) {   /* the progression in numerals */
    (void)inst;
    int count = (int)lround(v[ST_COUNT]), k = 0;
    b[0] = 0;
    for (int i = 0; i < count && i < 8 && k < cap - 8; i++) {
        int d = (int)lround(v[ST_C0 + i * ST_PER]), t = (int)lround(v[ST_C0 + i * ST_PER + 1]);
        k += snprintf(b + k, (size_t)(cap - k), "%s%s%s", i ? " " : "", st_degrees[d < 0 ? 0 : d > 6 ? 6 : d], t == 1 ? "7" : t == 2 ? "9" : t == 3 ? "sus2" : t == 4 ? "sus4" : t == 5 ? "5" : "");
    }
    return k;
}

/* ======================================================================== Euclidean
 * Up to four voices, each a Euclidean rhythm: Pulses spread as evenly as possible over Steps (repeated over the span),
 * turned by Rotation, on its own pitch (a Drum Rack pad on a drum track) and velocity. Division is one step's length. */
enum { EU_DIV, EU_V0 };
#define EU_PER 6
enum { EU_ON, EU_PITCH, EU_STEPS, EU_PULSES, EU_ROT, EU_VEL };
static const char *const eu_divs[] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4"};
static const double eu_div_beats[] = {0.125, 1.0 / 6, 0.25, 1.0 / 3, 0.5, 1};
#define EU_VOICE(i, on, pitch, steps, pulses, rot, nm) \
    {"on" #i, nm, LRX_TOGGLE, 0, 1, on, 1, NULL, NULL, 0, 0, nm}, \
    {"pitch" #i, "Pitch", LRX_RANGE, 0, 127, pitch, 1, NULL, NULL, 0, LRX_P_NOTE, nm}, \
    {"steps" #i, "Steps", LRX_RANGE, 1, 32, steps, 1, NULL, NULL, 0, 0, nm}, \
    {"pulses" #i, "Pulses", LRX_RANGE, 0, 32, pulses, 1, NULL, NULL, 0, 0, nm}, \
    {"rotation" #i, "Rotation", LRX_RANGE, -31, 31, rot, 1, NULL, NULL, 0, LRX_P_BIPOLAR, nm}, \
    {"velocity" #i, "Velocity", LRX_RANGE, 1, 127, 100, 1, NULL, NULL, 0, 0, nm}
static const lrx_param euclid_params[] = {
    {"division", "Division", LRX_LIST, 0, 5, 2, 0, NULL, eu_divs, 6, 0, "Division"},
    EU_VOICE(1, 1, 36, 16, 4, 0, "Voice 1"), EU_VOICE(2, 1, 38, 16, 2, 4, "Voice 2"),
    EU_VOICE(3, 1, 42, 16, 7, 0, "Voice 3"), EU_VOICE(4, 0, 46, 16, 3, 2, "Voice 4"),
};
static int32_t euclid_visible(void *inst, int32_t p, const double *v) {
    (void)inst;
    if (p < EU_V0) return 1;
    int k = (p - EU_V0) % EU_PER, voice = (p - EU_V0) / EU_PER;
    return k == EU_ON || v[EU_V0 + voice * EU_PER + EU_ON] >= 0.5;
}
static int32_t euclid_run(void *inst, const lrx_context *c, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max) {
    (void)inst; (void)in; (void)nin;
    double d = eu_div_beats[xmt_clampi(xmt_vi(c, EU_DIV), 0, 5)], span = xmt_span(c);
    int n = 0;
    for (int v = 0; v < 4; v++) {
        int b = EU_V0 + v * EU_PER;
        if (!xmt_vi(c, b + EU_ON)) continue;
        int steps = xmt_clampi(xmt_vi(c, b + EU_STEPS), 1, 32), pulses = xmt_clampi(xmt_vi(c, b + EU_PULSES), 0, steps), rot = xmt_vi(c, b + EU_ROT);
        int on[32]; xmt_euclid(steps, pulses, on);
        for (int k = 0; c->range_start + k * d < c->range_start + span - XMT_EPS && n < max; k++) {
            int s = (((k - rot) % steps) + steps) % steps;
            if (on[s]) out[n++] = xmt_note(xmt_vi(c, b + EU_PITCH), c->range_start + k * d, d, xmt_vi(c, b + EU_VEL));
        }
    }
    xmt_sort(out, n);
    return n;
}
static int32_t rhythm_format(void *inst, int32_t p, double v, char *b, int32_t cap) {   /* Pattern 1: "Even" */
    (void)inst;
    if (p == RH_PATTERN && (int)lround(v) == 1) return snprintf(b, (size_t)cap, "Even");
    if (p == RH_AFREQ && (int)lround(v) == 0) return snprintf(b, (size_t)cap, "Off");
    return 0;
}
static int32_t timewarp_format(void *inst, int32_t p, double v, char *b, int32_t cap) {
    (void)inst;
    if (p == TW_S0 || p == TW_S1 || p == TW_V1 || p == TW_V2 || p == TW_V3) return snprintf(b, (size_t)cap, "%.2fx", v);
    return 0;
}

/* ======================================================================== the manifest */
#define XMT_TOOL(id, name, info, point, flags, params, run, fmt, vis, status) \
    {sizeof(lrx_tool), id, name, info, point, flags, params, (int32_t)(sizeof params / sizeof params[0]), NULL, NULL, run, fmt, NULL, vis, NULL, status, NULL, NULL, NULL}
static const lrx_tool mt_tools_all[] = {
    XMT_TOOL("arpeggiate", "Arpeggiate", "Held notes one after another", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, arp_params, arp_run, NULL, NULL, NULL),
    XMT_TOOL("chop", "Chop", "Cut notes into parts, with gaps", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, chop_params, chop_run, NULL, NULL, NULL),
    XMT_TOOL("connect", "Connect", "New notes between the notes", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, connect_params, connect_run, NULL, NULL, NULL),
    XMT_TOOL("ornament", "Ornament", "Flams and grace notes", LRX_TRANSFORM, LRX_T_NEEDS_NOTES, ornament_params, ornament_run, NULL, NULL, NULL),
    XMT_TOOL("quantize", "Quantize", "Starts and ends to the grid", LRX_TRANSFORM, LRX_T_NEEDS_NOTES, quantize_params, quantize_run, NULL, NULL, NULL),
    XMT_TOOL("recombine", "Recombine", "Pass a property among the notes", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, recombine_params, recombine_run, NULL, NULL, NULL),
    XMT_TOOL("span", "Span", "Lengths: legato, tenuto, staccato", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, span_params, span_run, NULL, NULL, NULL),
    XMT_TOOL("strum", "Strum", "Spread chords in time, low to high", LRX_TRANSFORM, LRX_T_NEEDS_NOTES, strum_params, strum_run, NULL, NULL, NULL),
    XMT_TOOL("timewarp", "Time Warp", "Stretch time along a speed curve", LRX_TRANSFORM, LRX_T_NEEDS_NOTES, timewarp_params, timewarp_run, timewarp_format, timewarp_visible, NULL),
    XMT_TOOL("velocityshaper", "Velocity Shaper", "Velocities along an envelope", LRX_TRANSFORM, LRX_T_NEEDS_NOTES | LRX_T_RANDOM, velshape_params, velshape_run, NULL, velshape_visible, NULL),
    XMT_TOOL("rhythm", "Rhythm", "A rhythm on one pitch", LRX_GENERATE, LRX_T_RANDOM, rhythm_params, rhythm_run, rhythm_format, NULL, NULL),
    XMT_TOOL("seed", "Seed", "Random notes in ranges", LRX_GENERATE, LRX_T_RANDOM, seed_params, seed_run, NULL, NULL, NULL),
    XMT_TOOL("shape", "Shape", "Notes along a pitch shape", LRX_GENERATE, LRX_T_RANDOM, shape_params, shape_run, NULL, NULL, NULL),
    XMT_TOOL("stacks", "Stacks", "Chords from the scale", LRX_GENERATE, 0, stacks_params, stacks_run, NULL, stacks_visible, stacks_status),
    XMT_TOOL("euclidean", "Euclidean", "Up to four Euclidean rhythms", LRX_GENERATE, 0, euclid_params, euclid_run, NULL, euclid_visible, NULL),
};
static const lrx_extension mt_ext = {
    LRX_ABI, sizeof(lrx_extension), "org.liveremote.miditools", "MIDI Tools", "1.0", "Live Remote",
    mt_tools_all, (int32_t)(sizeof mt_tools_all / sizeof mt_tools_all[0]), NULL,
};
#ifdef LRX_BUILTIN
const lrx_extension *lrx_builtin_miditools(const lrx_host *host) { (void)host; return &mt_ext; }
#else
__attribute__((visibility("default"))) const lrx_extension *lrx_entry(const lrx_host *host) { (void)host; return &mt_ext; }
#endif
