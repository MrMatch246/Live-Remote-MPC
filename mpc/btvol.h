/* btvol.h: the Bluetooth headphones' volume, shared by lrbt (applies it), lrmpc (shows and steps it) and the tests.
 * The value is AVRCP's: 0..127. Headphones with AVRCP absolute volume ('a') apply it on their own curve, so it is
 * shown in percent and stepped in 16 steps, as phones do. For headphones without it ('s'), lrlink scales the audio by
 * (v / 127)^3 before the encoder: a 60 dB range shown in dB and stepped in 1.5 dB. */
#ifndef BTVOL_H
#define BTVOL_H
#include <math.h>
#include <stdio.h>

#define BTVOL_MAX 127
#define BTVOL_DB_STEP 1.5
#define BTVOL_DB_FLOOR (-60.0)

static inline double btvol_gain(int v) { double x = v <= 0 ? 0 : v >= BTVOL_MAX ? 1 : v / (double)BTVOL_MAX; return x * x * x; }
static inline double btvol_db(int v) { return v <= 0 ? -INFINITY : 60.0 * log10(v >= BTVOL_MAX ? 1.0 : v / (double)BTVOL_MAX); }
/* the grid a step moves on: AVRCP 16 steps of 127 / 16; software 0 (off), then -60 .. 0 dB in 1.5 dB steps */
static inline int btvol_grid(int k, char mode) {
    if (mode == 'a') return (int)lround(k * BTVOL_MAX / 16.0);
    if (k <= 0) return 0;
    return (int)lround(BTVOL_MAX * pow(10.0, (BTVOL_DB_FLOOR + BTVOL_DB_STEP * (k - 1)) / 60.0));
}
static inline int btvol_grid_n(char mode) { return mode == 'a' ? 17 : (int)(-BTVOL_DB_FLOOR / BTVOL_DB_STEP) + 2; }
/* d steps up or down from v: to the next grid value above / below it (a value off the grid snaps onto it) */
static inline int btvol_step(int v, int d, char mode) {
    int n = btvol_grid_n(mode);
    for (; d > 0; d--) { int k = 0; while (k < n && btvol_grid(k, mode) <= v) k++; if (k < n) v = btvol_grid(k, mode); }
    for (; d < 0; d++) { int k = n - 1; while (k >= 0 && btvol_grid(k, mode) >= v) k--; if (k >= 0) v = btvol_grid(k, mode); }
    return v;
}
static inline void btvol_text(int v, char mode, char *b, size_t n) {
    if (v < 0) snprintf(b, n, "-");
    else if (mode == 'a') snprintf(b, n, "%d %%", (int)lround(v * 100.0 / BTVOL_MAX));
    else if (v <= 0) snprintf(b, n, "Off");
    else if (v >= BTVOL_MAX) snprintf(b, n, "0.0 dB");
    else {   /* a value on the grid shows the grid's step (64 is -17.9 dB, shown as the -18.0 dB step it stands for) */
        double db = btvol_db(v);
        for (int k = 1; k < btvol_grid_n('s'); k++)
            if (btvol_grid(k, 's') == v) { db = BTVOL_DB_FLOOR + BTVOL_DB_STEP * (k - 1); break; }
        snprintf(b, n, "%.1f dB", db);
    }
}
#endif
