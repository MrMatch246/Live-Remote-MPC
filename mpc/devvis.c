/* devvis.c: the devices' own graphics on the device page (included by lrmpc.c after devview.c).
 *
 * Live renders a device's graphic for Push at a fixed size (953 x 78, the Compressor 476 x 78); lrhelper forwards
 * that image and the page shows it scaled (the "image" path at the end of this file). For the devices below the
 * graphic is instead drawn here from the device's parameters (XA lines), as vectors, so it stays sharp at the MPC's
 * size. Every renderer works in the 953 x 78 frame of Live's image (x 0..953, y 0..78) through vx() / vy(): the same
 * code draws the large graphic on the page and a frame-sized one (the host's visshot) that can be put
 * next to a screenshot of Live's graphic for the same parameter state. A renderer that does not model a state exactly
 * declines it (its "can" function), and the page shows Live's image instead. */

#include "font_light10.h"
static struct { double x, y, sx, sy, lw; } vr;   /* the 953 x 78 frame mapped onto the drawing rectangle */
static double vx(double x) { return vr.x + x * vr.sx; }
static double vy(double y) { return vr.y + y * vr.sy; }

/* ---- drawing primitives (frame coordinates) ---- */

/* a polyline of thickness lw (frame units, scaled), anti-aliased */
static void vpoly(const double *px, const double *py, int n, double lw, uint32_t c) {
    double w = lw * (vr.sx < vr.sy ? vr.sx : vr.sy);
    if (w < 1.2) w = 1.2;
    for (int i = 0; i + 1 < n; i++) {
        double x0 = vx(px[i]), y0 = vy(py[i]), x1 = vx(px[i + 1]), y1 = vy(py[i + 1]);
        int bx0 = (int)(fmin(x0, x1) - w - 1), bx1 = (int)(fmax(x0, x1) + w + 2), by0 = (int)(fmin(y0, y1) - w - 1), by1 = (int)(fmax(y0, y1) + w + 2);
        double dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
        for (int y = by0; y < by1; y++) {
            if (y < cly0 || y >= cly1) continue;
            for (int x = bx0; x < bx1; x++) {
                if (x < clx0 || x >= clx1) continue;
                double qx = x + 0.5 - x0, qy = y + 0.5 - y0, t = l2 > 0 ? (qx * dx + qy * dy) / l2 : 0;
                if (t < 0) t = 0; if (t > 1) t = 1;
                double ex = qx - t * dx, ey = qy - t * dy, d = sqrt(ex * ex + ey * ey);
                double a = w / 2 + 0.5 - d;
                if (a <= 0) continue;
                if (a > 1) a = 1;
                uint32_t old = canvas[y][x];
                uint32_t nw = blend(old, c, (int)(a * 255));
                /* keep the brighter of overlapping segment ends (no dark seams at the joints) */
                if (((nw >> 16 & 255) + (nw >> 8 & 255) + (nw & 255)) > ((old >> 16 & 255) + (old >> 8 & 255) + (old & 255))) canvas[y][x] = nw;
            }
        }
        mark(bx0, by0, bx1, by1);
    }
}
/* a filled disc, anti-aliased (its radius scales with the smaller axis) */
static void vdisc(double x, double y, double r, uint32_t c) {
    double cx = vx(x), cy = vy(y), rr = r * (vr.sx < vr.sy ? vr.sx : vr.sy);
    int x0 = (int)floor(cx - rr - 1), x1 = (int)ceil(cx + rr + 1), y0 = (int)floor(cy - rr - 1), y1 = (int)ceil(cy + rr + 1);
    for (int py = y0; py < y1; py++) {
        if (py < cly0 || py >= cly1) continue;
        for (int px = x0; px < x1; px++) {
            if (px < clx0 || px >= clx1) continue;
            double d = hypot(px + 0.5 - cx, py + 0.5 - cy), a = rr + 0.5 - d;
            if (a <= 0) continue;
            canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
    }
    mark(x0, y0, x1, y1);
}
static uint32_t vfade(uint32_t c, double a) {   /* a colour at opacity a over the page */
    return a >= 1 ? c : blend(PG_BG, c, (int)(a * 255));
}
/* a ring, anti-aliased: r to the middle of its line, lw its width (scaled like vdisc) */
static void vring(double x, double y, double r, double lw, uint32_t c) {
    double sc = vr.sx < vr.sy ? vr.sx : vr.sy, cx = vx(x), cy = vy(y), rr = r * sc, w = lw * sc < 1.2 ? 1.2 : lw * sc;
    int x0 = (int)floor(cx - rr - w - 1), x1 = (int)ceil(cx + rr + w + 1), y0 = (int)floor(cy - rr - w - 1), y1 = (int)ceil(cy + rr + w + 1);
    for (int py = y0; py < y1; py++) {
        if (py < cly0 || py >= cly1) continue;
        for (int px = x0; px < x1; px++) {
            if (px < clx0 || px >= clx1) continue;
            double a = w / 2 + 0.5 - fabs(hypot(px + 0.5 - cx, py + 0.5 - cy) - rr);
            if (a <= 0) continue;
            canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
    }
    mark(x0, y0, x1, y1);
}
/* a rectangle, its edges anti-aliased */
static void vfill(double x0, double y0, double x1, double y1, uint32_t c) {
    double X0 = vx(x0), X1 = vx(x1), Y0 = vy(y0), Y1 = vy(y1);
    for (int py = (int)floor(Y0); py < (int)ceil(Y1); py++) {
        if (py < cly0 || py >= cly1) continue;
        double ay = fmin(py + 1, Y1) - fmax(py, Y0);
        for (int px = (int)floor(X0); px < (int)ceil(X1); px++) {
            if (px < clx0 || px >= clx1) continue;
            double a = ay * (fmin(px + 1, X1) - fmax(px, X0));
            if (a > 0) canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
    }
    mark((int)floor(X0), (int)floor(Y0), (int)ceil(X1), (int)ceil(Y1));
}
/* a closed path filled, anti-aliased (4 rows per pixel, exact across), at opacity alpha */
static void vfill_path(const double *lx, const double *ly, int n, uint32_t c, double alpha) {
    enum { NMAX = 256, XMAX = 2048 };
    static double sx[NMAX], sy[NMAX], xs[NMAX];
    static float cov[XMAX];
    if (n > NMAX) n = NMAX;
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (int i = 0; i < n; i++) {
        sx[i] = vx(lx[i]); sy[i] = vy(ly[i]);
        x0 = fmin(x0, sx[i]); x1 = fmax(x1, sx[i]); y0 = fmin(y0, sy[i]); y1 = fmax(y1, sy[i]);
    }
    int px0 = (int)floor(x0), px1 = (int)ceil(x1), py0 = (int)floor(y0), py1 = (int)ceil(y1);
    if (px0 < clx0) px0 = clx0;
    if (px1 > clx1) px1 = clx1;
    if (py0 < cly0) py0 = cly0;
    if (py1 > cly1) py1 = cly1;
    if (px1 <= px0 || py1 <= py0 || px1 - px0 > XMAX) return;
    for (int py = py0; py < py1; py++) {
        memset(cov, 0, sizeof(float) * (size_t)(px1 - px0));
        int any = 0;
        for (int sub = 0; sub < 4; sub++) {
            double yy = py + (sub + 0.5) / 4;
            int k = 0;
            for (int i = 0, j = n - 1; i < n; j = i++)
                if ((sy[i] > yy) != (sy[j] > yy)) {
                    double x = sx[j] + (yy - sy[j]) * (sx[i] - sx[j]) / (sy[i] - sy[j]);
                    int m = k++;
                    while (m > 0 && xs[m - 1] > x) { xs[m] = xs[m - 1]; m--; }
                    xs[m] = x;
                }
            for (int q = 0; q + 1 < k; q += 2) {
                double a = fmax(xs[q], px0), b = fmin(xs[q + 1], px1);
                for (int px = (int)floor(a); px < b && px < px1; px++) {
                    double o = fmin(b, px + 1) - fmax(a, px);
                    if (o > 0) { cov[px - px0] += (float)(o / 4); any = 1; }
                }
            }
        }
        if (!any) continue;
        for (int px = px0; px < px1; px++) {
            double a = cov[px - px0] * alpha;
            if (a <= 0) continue;
            canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
        mark(px0, py, px1, py + 1);
    }
}

/* labels inside a graphic: ~10 px at the frame's own scale, larger with the page */
static const struct font *vfont(void) { return vr.sx < 1.15 ? &font_light10 : vr.sx < 1.6 ? &font_light13 : &font_light19; }

/* ---- the device's parameters ---- */
static int vpar_i(const char *name) { for (int i = 0; i < xnall; i++) if (!strcmp(xall[i].name, name)) return i; return -1; }
static double vpar(const char *name, double dflt) { int i = vpar_i(name); return i >= 0 ? xall[i].value : dflt; }
static const char *vdisp(const char *name) { int i = vpar_i(name); return i >= 0 ? xall[i].disp : ""; }
static int pg_dev_state(const char *key, int dflt);   /* device properties that are not parameters (XE): devview.c */
static const char *pg_bank_name(void) { return xbank.index >= 0 && xbank.index < 24 ? xbank.names[xbank.index] : ""; }
/* a parameter's value as Live displays it: "-7.4 dB" -7.4, "1.50 kHz" 1500, "300 ms" 300 */
static double vdisp_num(const char *name) {
    const char *d = vdisp(name);
    double v = atof(d);
    return strchr(d, 'k') ? v * 1000 : v;
}
/* a rate in Hz: the displayed value when Live sends one, else the parameter's log law lo .. hi over 0 .. 1 */
static double vpar_hz(const char *name, double lo, double hi, double dflt) {
    const char *d = vdisp(name);
    if ((d[0] >= '0' && d[0] <= '9') || d[0] == '.') return vdisp_num(name);
    return lo * pow(hi / lo, vpar(name, dflt));
}
static double lfo_secs(const char *d) { double v = atof(d); return strstr(d, "ms") ? v / 1000 : v; }   /* "300 ms", "1.20 s" */
static double lfo_note_beats(const char *d) {   /* a note value in beats: "1/8" 0.5, "2" (bars) 8 */
    const char *sl = strchr(d, '/');
    double v = sl ? atof(d) / fmax(atof(sl + 1), 1) : atof(d);
    return v > 0 && v < 1e4 ? 4 * v : 4;   /* a bar where the text is no note value */
}
static double song_tempo(void) { return tp.tempo > 20 ? tp.tempo : 120; }

/* ---- complex numbers and biquads ---- */
typedef struct { double re, im; } cpx;
static cpx cmul(cpx a, cpx b) { return (cpx){a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
static cpx cdiv(cpx a, cpx b) { double d = b.re * b.re + b.im * b.im; return (cpx){(a.re * b.re + a.im * b.im) / d, (a.im * b.re - a.re * b.im) / d}; }
static double cmag(cpx a) { return sqrt(a.re * a.re + a.im * a.im); }

#define VIS_FS 48000.0   /* the sample rate the filter pictures assume (Live's API does not tell the session's rate) */
struct biquad { double b[3], a[3]; };   /* b0 + b1 z^-1 + b2 z^-2 over 1 + a1 z^-1 + a2 z^-2 (a[0] = 1) */
enum { BQ_LP, BQ_HP, BQ_BP, BQ_NOTCH, BQ_PEAK, BQ_LSHELF, BQ_HSHELF, BQ_AP };
static struct biquad bq_make(double b0, double b1, double b2, double a0, double a1, double a2) {
    return (struct biquad){{b0 / a0, b1 / a0, b2 / a0}, {1, a1 / a0, a2 / a0}};
}
/* the Audio EQ Cookbook's biquads (R. Bristow-Johnson): bilinear, prewarped at f0; the band pass with unity peak */
static struct biquad bq_design(int kind, double f0, double q, double gain_db, double fs) {
    double A = pow(10, gain_db / 40), w0 = 2 * M_PI * fmin(f0, fs * 0.4999) / fs, cw = cos(w0), sw = sin(w0), al = sw / (2 * q);
    double sA = 2 * sqrt(A) * al;
    switch (kind) {
    case BQ_LP: return bq_make((1 - cw) / 2, 1 - cw, (1 - cw) / 2, 1 + al, -2 * cw, 1 - al);
    case BQ_HP: return bq_make((1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + al, -2 * cw, 1 - al);
    case BQ_BP: return bq_make(al, 0, -al, 1 + al, -2 * cw, 1 - al);
    case BQ_NOTCH: return bq_make(1, -2 * cw, 1, 1 + al, -2 * cw, 1 - al);
    case BQ_PEAK: return bq_make(1 + al * A, -2 * cw, 1 - al * A, 1 + al / A, -2 * cw, 1 - al / A);
    case BQ_LSHELF: return bq_make(A * ((A + 1) - (A - 1) * cw + sA), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - sA),
                                   (A + 1) + (A - 1) * cw + sA, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - sA);
    case BQ_HSHELF: return bq_make(A * ((A + 1) + (A - 1) * cw + sA), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - sA),
                                   (A + 1) - (A - 1) * cw + sA, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - sA);
    default: return bq_make(1 - al, -2 * cw, 1 + al, 1 + al, -2 * cw, 1 - al);   /* all pass */
    }
}
/* a first-order low or high pass (bilinear, prewarped) */
static struct biquad bq_onepole(int hp, double f0, double fs) {
    double k = tan(M_PI * fmin(f0, fs * 0.4999) / fs);
    return hp ? bq_make(1, -1, 0, 1 + k, k - 1, 0) : bq_make(k, k, 0, 1 + k, k - 1, 0);
}
/* a resonant two-pole section from its analog form (n2 s^2 + n1 s + n0) / (s^2 + s / q + 1), s normalised to f0,
 * through the bilinear transform prewarped at f0 */
static struct biquad bq_analog(double n2, double n1, double n0, double q, double f0, double fs) {
    double K = tan(M_PI * fmin(f0, fs * 0.4999) / fs), K2 = K * K, d = K / q;
    return bq_make(n2 + n1 * K + n0 * K2, 2 * (n0 * K2 - n2), n2 - n1 * K + n0 * K2, 1 + d + K2, 2 * (K2 - 1), 1 - d + K2);
}
/* |H| of n cascaded sections at f */
static double bq_mag(const struct biquad *F, int n, double f, double fs) {
    double w = 2 * M_PI * fmin(f, fs * 0.4999) / fs;
    cpx z = {cos(w), -sin(w)}, z2 = cmul(z, z);
    double m = 1;
    for (int k = 0; k < n; k++)
        m *= cmag(cdiv((cpx){F[k].b[0] + F[k].b[1] * z.re + F[k].b[2] * z2.re, F[k].b[1] * z.im + F[k].b[2] * z2.im},
                       (cpx){F[k].a[0] + F[k].a[1] * z.re + F[k].a[2] * z2.re, F[k].a[1] * z.im + F[k].a[2] * z2.im}));
    return m;
}
/* a Butterworth high or low pass of order n (1 .. 16) as sections: n / 2 two-pole ones, a first-order one when n is odd */
static int bq_butterworth(struct biquad *F, int hp, int n, double f0, double fs) {
    int k = 0;
    for (; k < n / 2; k++) F[k] = bq_design(hp ? BQ_HP : BQ_LP, f0, 1 / (2 * sin((2 * k + 1) * M_PI / (2 * n))), 0, fs);
    if (n & 1) F[k++] = bq_onepole(hp, f0, fs);
    return k;
}

/* ---- a filter's curve across the frame: one point per pixel column on a log frequency axis lo .. hi, the magnitude
 * linear or in dB between v0 (bottom) and v1 (top) of the height h. Peaks and notches narrower than a column are
 * not lost: where a column is a local extremum, its point moves to the true one between its neighbours. ---- */
struct fplot { double x0, lo, hi, fs, v0, v1; int w, db; double h; };
static double fplot_y(const struct fplot *P, double m) {
    double v = P->db ? (m > 0 ? 20 * log10(m) : -140) : m;
    return P->h * (P->v1 - v) / (P->v1 - P->v0) + 0.5;   /* on the pixel rows' centres */
}
static double fplot_f(const struct fplot *P, double col) { return P->lo * pow(P->hi / P->lo, col / P->w); }
static int fplot_pts(const struct fplot *P, const struct biquad *F, int nf, double *px, double *py) {
    double m[1024];
    int n = 0;
    while (n < P->w && n < 1024 && fplot_f(P, n + 0.5) < P->fs / 2) n++;
    for (int i = 0; i < n; i++) { m[i] = bq_mag(F, nf, fplot_f(P, i + 0.5), P->fs); px[i] = P->x0 + i + 0.5; py[i] = fplot_y(P, m[i]); }
    for (int i = 1; i + 1 < n; i++) {
        int peak = m[i] > m[i - 1] && m[i] > m[i + 1], dip = m[i] < m[i - 1] && m[i] < m[i + 1];
        if (!peak && !dip) continue;
        double a = i - 0.5, b = i + 1.5;   /* golden-section search on the column position */
        for (int it = 0; it < 40; it++) {
            double c = b - (b - a) * 0.618034, d = a + (b - a) * 0.618034;
            double mc = bq_mag(F, nf, fplot_f(P, c), P->fs), md = bq_mag(F, nf, fplot_f(P, d), P->fs);
            if (peak ? mc > md : mc < md) b = d; else a = c;
        }
        double c = (a + b) / 2;
        px[i] = P->x0 + c; py[i] = fplot_y(P, bq_mag(F, nf, fplot_f(P, c), P->fs));
    }
    return n;
}

/* the same for a magnitude given as a function of the frequency (in dB or linear as P says), one point per column */
static int fplot_fn(const struct fplot *P, double (*mag)(double f, const void *ctx), const void *ctx, double *px, double *py) {
    int n = 0;
    for (; n < P->w && n < 1024; n++) { px[n] = P->x0 + n + 0.5; py[n] = fplot_y(P, mag(fplot_f(P, n + 0.5), ctx)); }
    return n;
}

/* ---- LFO helpers ---- */
/* the cycles an LFO picture shows: Live's LFO pictures widen their time window as the rate falls, from one cycle at
 * the rate range's bottom lo to most at its top hi, evenly on a log scale of the rate */
static double lfo_cycles(double hz, double lo, double hi, double most) {
    return pow(most, (log(fmin(fmax(hz, lo / 100), hi * 100)) - log(lo)) / (log(hi) - log(lo)));
}
/* the classic shapes over a phase p in 0 .. 1 (sine, triangle and saw up start at 0 and rise) */
static double wave_tri(double p) { p -= floor(p); return p < 0.25 ? 4 * p : p < 0.75 ? 2 - 4 * p : 4 * p - 4; }
static double wave_sine(double p) { return sin(2 * M_PI * p); }
static double wave_saw(double p) { p -= floor(p); return p < 0.5 ? 2 * p : 2 * p - 2; }
static double wave_square(double p) { p -= floor(p); return p < 0.5 ? 1 : -1; }
/* a triangle from -1 at 0 to 1 at k, back to -1 at 1 */
static double wave_skewtri(double p, double k) {
    p -= floor(p); k = fmin(fmax(k, 1e-6), 1 - 1e-6);
    return p < k ? -1 + 2 * p / k : 1 - 2 * (p - k) / (1 - k);
}
/* a phase bent towards its end (m > 0) or its start (m < 0), m in -1 .. 1, through a power of up to 1 + most */
static double phase_bend(double p, double m, double most) {
    if (fabs(m) < 1e-9) return p;
    double k = 1 + most * fabs(m);
    return m > 0 ? 1 - pow(1 - p, k) : pow(p, k);
}
/* a soft limiter that keeps -1, 0 and 1 in place: x as it is at k 0, nearly a square at large k */
static double soft_sat(double x, double k) { return k < 1e-4 ? x : tanh(k * x) / tanh(k); }
/* random values for the random waves: a fixed series (the same picture for the same settings), -1 .. 1 */
static double rnd_value(uint32_t stream, uint32_t k) {
    uint32_t h = k * 0x9E3779B9u ^ stream * 0x85EBCA6Bu;   /* MurmurHash3's finaliser */
    h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h / 2147483648.0 - 1;
}
/* a random LFO at sample u (cycles from the drawing's start): kind 0 hold (a new value each cycle), 1 glide (a straight
 * line to the next value over the cycle), 2 smooth (an S-curve to it) */
static double lfo_random(int kind, uint32_t stream, double cyc) {
    double c = floor(cyc), f = cyc - c;
    double v0 = rnd_value(stream, (uint32_t)(int32_t)c), v1 = rnd_value(stream, (uint32_t)(int32_t)c + 1);
    if (kind == 0) return v0;
    if (kind == 1) return v0 + (v1 - v0) * f;
    return v0 + (v1 - v0) * f * f * (3 - 2 * f);
}

/* ---- EQ Eight: the summed response of the 8 bands across 10 Hz .. 22 kHz (log), each band's number at a height
 * given by its gain, the selected band a disc. The bands are the cookbook's biquads at 48 kHz, +/- 15 dB over the
 * height. ---- */
#define EQ8_Y0 39.0      /* the curve: y = Y0 - K * dB (the gains times the device's Scale) */
#define EQ8_K 2.6
#define EQ8_MY0 39.0     /* the bands' numbers and the disc: y = MY0 - MK * gain (the gain parameter itself, for every */
#define EQ8_MK 2.0       /* filter type and not times Scale), kept inside the frame */
#define EQ8_DISC_R 10.0
#define EQ8_X0 10.0      /* the bands' marks: x = X0 + XW * the Frequency parameter, so the discs at both ends stay */
#define EQ8_XW 933.0     /* inside; the curve itself spans the full width (10 Hz .. 22 kHz, log) */
static double bq_db1(int kind, double f0, double q, double g, double f) {   /* one section's |H| at f */
    struct biquad F = bq_design(kind, f0, q, g, VIS_FS);
    return bq_mag(&F, 1, f, VIS_FS);
}
static double eq8_band_gain(int b, double f) {   /* response of band b (1..8) at f in dB, 0 when off */
    char n[32];
    snprintf(n, sizeof n, "%d Filter On A", b); if (vpar(n, 0) < 0.5) return 0;
    snprintf(n, sizeof n, "%d Filter Type A", b); int type = (int)lround(vpar(n, 3));
    snprintf(n, sizeof n, "%d Frequency A", b); double f0 = 10 * pow(2200, vpar(n, 0.5));
    snprintf(n, sizeof n, "%d Gain A", b); double g = vpar(n, 0) * vpar("Scale", 1);
    snprintf(n, sizeof n, "%d Q A", b); double q = 0.1 * pow(180, vpar(n, 0.3767));
    double m;
    switch (type) {
    case 0: case 7: {   /* 48 dB: an 8th-order Butterworth whose four section Qs scale together with Q (as they are at Q 0.71) */
        double c = q / M_SQRT1_2;
        m = 1;
        for (int k = 0; k < 4; k++) m *= bq_db1(type == 0 ? BQ_HP : BQ_LP, f0, c / (2 * sin((2 * k + 1) * M_PI / 16)), 0, f);
        break;
    }
    case 1: case 6: m = bq_db1(type == 1 ? BQ_HP : BQ_LP, f0, q, 0, f); break;      /* 12 dB: Q as it is */
    case 2: case 5: m = bq_db1(type == 2 ? BQ_LSHELF : BQ_HSHELF, f0, q, g, f); break;   /* shelves */
    case 3: m = bq_db1(BQ_PEAK, f0, vpar("Adaptive Q", 1) >= 0.5 ? q * pow(10, fabs(g) / 20) / 2 : q, g, f); break;   /* bell: with
                                                             Adaptive Q (the default) its Q grows with the gain, by half the linear gain */
    default: m = bq_db1(BQ_NOTCH, f0, q, 0, f); break;
    }
    return m > 1e-9 ? 20 * log10(m) : -200;
}
static double eq8_marker_y(int b) {
    char n[32]; snprintf(n, sizeof n, "%d Gain A", b);
    double y = EQ8_MY0 - EQ8_MK * vpar(n, 0);
    y = y < EQ8_DISC_R ? EQ8_DISC_R : y > 78 - EQ8_DISC_R ? 78 - EQ8_DISC_R : y;
    return floor(y) + 1.0;   /* on a pixel's middle */
}
static void vis_eq8(uint32_t col) {
    enum { N = 477 };   /* a point every 2 frame pixels */
    int sel = pg_dev_state("selected_band", 0) + 1, on[9] = {0};
    double mx[9];
    for (int b = 1; b <= 8; b++) {
        char n[32]; snprintf(n, sizeof n, "%d Filter On A", b); on[b] = vpar(n, 0) >= 0.5;
        snprintf(n, sizeof n, "%d Frequency A", b); mx[b] = EQ8_X0 + EQ8_XW * vpar(n, 0.5);
    }
    /* the curve, broken where an unselected band's number stands */
    double px[N], py[N]; int k = 0;
    for (int i = 0; i < N; i++) {
        double x = i * 953.0 / (N - 1), db = 0;
        int gap = 0;
        for (int b = 1; b <= 8; b++) if (on[b] && b != sel && fabs(x - mx[b]) < 6.5) gap = 1;
        if (gap) { if (k > 1) vpoly(px, py, k, 1.5, col); k = 0; continue; }
        for (int b = 1; b <= 8; b++) db += eq8_band_gain(b, 10 * pow(2200, (x - 0.5) / 953));
        double y = EQ8_Y0 - EQ8_K * db;
        px[k] = x; py[k] = y < -2 ? -2 : y > 80 ? 80 : y; k++;
    }
    if (k > 1) vpoly(px, py, k, 1.5, col);
    const struct font *fn = vfont();
    for (int b = 1; b <= 8; b++) {
        if (!on[b]) continue;   /* a band that is off has no mark, selected or not */
        char t[4]; snprintf(t, sizeof t, "%d", b);
        int tw = text_width(fn, t);
        double y = eq8_marker_y(b);
        if (b == sel) {
            vdisc(mx[b], y, EQ8_DISC_R, col);
            text(fn, (int)lround(vx(mx[b])) - tw / 2, (int)lround(vy(y)) - fn->height / 2, t, 0x000000);
        } else text(fn, (int)lround(vx(mx[b])) - tw / 2, (int)lround(vy(y)) - fn->height / 2, t, blend(0x000000, col, 170));
    }
}

/* ---- Channel EQ: the summed response of its bands over 20 Hz .. 20 kHz: a low shelf at 150 Hz, a bell at Mid
 * Freq, a high shelf at 3 kHz (cutting it also rolls the top off with a low pass that falls with the cut), and the
 * high pass, first order at 80 Hz; +/- 15 dB over the height. ---- */
#define CEQ_X0 132.0   /* 20 Hz .. 20 kHz over X0 .. X0 + XW (log); y = Y0 - K * dB */
#define CEQ_XW 690.0
#define CEQ_Y0 39.0
#define CEQ_K 2.6
static void vis_ceq(uint32_t col) {
    double lg = vdisp_num("Low Gain"), mg = vdisp_num("Mid Gain"), mf = vdisp_num("Mid Freq"), hg = vdisp_num("High Gain");
    double hpass = vpar("Highpass On", 0) >= 0.5;
    double lpf = hg < 0 ? 20000 * pow(10, hg / 20) : 0;   /* the high cut's low pass: an octave lower for every 6 dB */
    struct biquad F[5];
    int nf = 0;
    F[nf++] = bq_design(BQ_LSHELF, 150, M_SQRT1_2, lg, VIS_FS);
    F[nf++] = bq_design(BQ_PEAK, mf, 0.5, mg, VIS_FS);
    F[nf++] = bq_design(BQ_HSHELF, 3000, M_SQRT1_2, hg, VIS_FS);
    if (lpf > 0) F[nf++] = bq_design(BQ_LP, fmax(lpf, 1000), M_SQRT1_2, 0, VIS_FS);
    if (hpass) F[nf++] = bq_onepole(1, 80, VIS_FS);
    enum { N = 347 };
    double px[N], py[N];
    for (int i = 0; i < N; i++) {
        double x = CEQ_X0 + CEQ_XW * i / (N - 1), f = 20 * pow(1000, (x - CEQ_X0) / CEQ_XW);
        double y = CEQ_Y0 - CEQ_K * 20 * log10(bq_mag(F, nf, f, VIS_FS));
        px[i] = x; py[i] = y < -2 ? -2 : y > 80 ? 80 : y;
    }
    vpoly(px, py, N, 1.2, col);
}

/* ---- Saturator: the shaper's transfer curve over x 256 .. 584: the input -1.5 .. 1.5 times the drive, the output
 * -1.5 .. 1.5 over the full height. The drive acts on the curve with half its dB above 0 dB and a tenth of them
 * below. Post clip, mix and output do not change the picture. ---- */
/* the Waveshaper type: a straight part (Linearity) and a soft clip, a cubic bend (Curve) and a sine ripple of Period's
 * density and Depth's height, both flattened around zero by Damp, the whole mixed with the dry input by WS Drive */
static double sat_waveshaper(double x) {
    double drv = vpar("WS Drive", 1), lin = vpar("WS Linearity", 0.5), curve = vpar("WS Curve", 0.05);
    double depth = vpar("WS Depth", 0), period = vpar("WS Period", 0), damp = vpar("WS Damp", 0);
    double base = lin * x + (1 - lin) * tanh(x);
    double bend = curve * 2 * x * x * x / (1 + fabs(x * x * x));
    double ripple = depth * 0.5 * sin(M_PI * (1 + 20 * period) * x);
    double x4 = x * x * x * x, keep = damp > 0 ? x4 / (x4 + 0.02 * damp) : 1;
    return (1 - drv) * x + drv * (base + (bend + ripple) * keep);
}
static double sat_curve(int type, double x, double th) {
    double a = fabs(x), s = x < 0 ? -1 : 1;
    switch (type) {
    case 0: return x / pow(1 + pow(a, 6), 1.0 / 6);   /* Analog Clip: a smooth limiter, nearly linear up to about -3 dB */
    case 1: return sin(M_PI / 2 * fmin(fmax(x, -1), 1));   /* Soft Sine */
    case 2:   /* Bass Shaper: linear up to the threshold, then an exponential knee */
        return a <= th ? x : s * (1 - (1 - th) * exp(-(a - th) / (1 - th)));
    case 3:   /* Medium Curve: symmetrical soft clipping (Schetzen): 2x, then (3 - (2 - 3x)^2) / 3, then 1 */
        return s * (a < 1.0 / 3 ? 2 * a : a < 2.0 / 3 ? (3 - (2 - 3 * a) * (2 - 3 * a)) / 3 : 1);
    case 4: return atan(10 * x) / atan(10.0);   /* Hard Curve */
    case 5: return sin(M_PI / 2 * fmin(fmax(x, -9), 9));   /* Sinoid Fold: folds up to +/- 9, flat beyond */
    case 7: return sat_waveshaper(x);
    default: return fmin(fmax(x, -1), 1);       /* Digital Clip */
    }
}
static void sat_color(uint32_t col);
static void vis_sat(uint32_t col) {
    if (xbank.index == 2) { sat_color(col); return; }
    enum { W = 328, N = 4 * W };
    static double px[N], py[N];
    int t = (int)lround(vpar("Type", 0));
    double db = vdisp("Drive")[0] ? vdisp_num("Drive") : 72 * vpar("Drive", 0.5) - 36;
    double g = pow(10, db * (db > 0 ? 0.5 : 0.1) / 20), th = pow(10, (50 * vpar("Threshold", 0) - 50) / 20);
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), y = (sat_curve(t, g * (3 * u - 1.5), th) + 1.5) / 3;
        px[i] = 256 + W * u; py[i] = 78 * (1 - y);
    }
    vpoly(px, py, N, 1.5, col);
}
/* the Color bank: two peaks, a broad one at 40 Hz (Q 0.1) by Color Amt Low (+/- 36 dB) and one at Color Freq
 * (30 Hz .. 18.5 kHz, Q 2 .. 0.3 by Color Width) by Color Amt Hi (+/- 24 dB), -38 .. 38 dB over 20 Hz .. 20 kHz across
 * x 256 .. 705. Nothing with Color off; the signal's spectrum under it is Live's image. */
static void sat_color(uint32_t col) {
    if (vpar("Color On", 1) < 0.5) return;
    double px[449], py[449];
    double lo = 36 * (2 * vpar("Color Amt Low", 0.5) - 1), hi = 24 * (2 * vpar("Color Amt Hi", 0.5) - 1);
    struct biquad F[2] = {bq_design(BQ_PEAK, 40, 0.1, lo, VIS_FS),
                          bq_design(BQ_PEAK, 30 * pow(18500.0 / 30, vpar("Color Freq", 0.546)), 2 - 1.7 * vpar("Color Width", 0.3), hi, VIS_FS)};
    struct fplot P = {256, 20, 20000, VIS_FS, -38, 38, 449, 1, 78};
    vpoly(px, py, fplot_pts(&P, F, 2, px, py), 1.5, col);
}

/* ---- envelopes (Operator, Wavetable, Drift, Meld): each time 146 px times its normalised value, a level's y 72 - 66
 * times its normalised value; a segment of slope s (-1 .. 1) bends as (1 - |s|) u + |s| (1 - e^(-k u)) / (1 - e^(-k)),
 * k = 7 sign(s); hollow rings mark the peak, the decay's end and the release's start and end. ---- */
static double env_y(double v) { return 72 - 66 * v; }
static int env_seg(double *px, double *py, int k, double x0, double x1, double y0, double y1, double slope) {
    int n = x1 - x0 < 1 ? 1 : (int)((x1 - x0) / 2) + 2;
    double kk = 7 * (slope < 0 ? -1 : 1), a = fabs(slope);
    for (int i = 1; i <= n; i++) {
        double u = (double)i / n, c = (1 - a) * u + a * (1 - exp(-kk * u)) / (1 - exp(-kk));
        px[k] = x0 + (x1 - x0) * u; py[k] = y0 + (y1 - y0) * c; k++;
    }
    return k;
}
static void env_ring(double x, double y, uint32_t col) { vdisc(x, y, 4.75, 0x000000); vring(x, y, 4.75, 1.5, col); }
/* x0: the envelope's start, xrel: its release's start; hold: px the peak is held flat before the decay */
struct env_shape { double x0, xrel, a, d, r, init, peak, sus, end, sa, sd, sr; int rings; double hold; };
static void env_draw(const struct env_shape *e, uint32_t col) {
    double xa = e->x0 + 146 * e->a, xd = xa + 146 * e->d, xr = e->xrel + 146 * e->r;
    double yi = env_y(e->init), yp = env_y(e->peak), ys = env_y(e->sus), ye = env_y(e->end);
    double px[800], py[800]; int k = 0;
    px[k] = e->x0; py[k++] = yi;
    double xh = xa - e->hold < e->x0 ? e->x0 : xa - e->hold;
    k = env_seg(px, py, k, e->x0, xh, yi, yp, e->sa);
    if (xh < xa) { px[k] = xa; py[k++] = yp; }
    k = env_seg(px, py, k, xa, xd, yp, ys, e->sd);
    px[k] = e->xrel; py[k++] = ys;
    k = env_seg(px, py, k, e->xrel, xr, ys, ye, e->sr);
    vpoly(px, py, k, 1.5, col);
    if (e->rings) { env_ring(xa, yp, col); env_ring(xd, ys, col); env_ring(e->xrel, ys, col); env_ring(xr, ye, col); }
}

/* Operator: Osc Envelopes (the oscillator its chooser selects: attack straight, decay and release full curve, release
 * to silence) from x 382.5, release from 674; Filter, Pitch (+/- 48 st) and LFO Envelope from 261.5 / 553 */
static int vis_op_can(void) {
    const char *b = pg_bank_name();
    return !strcmp(b, "Osc Envelopes") || !strcmp(b, "Filter Envelope") || !strcmp(b, "Pitch Envelope") || !strcmp(b, "LFO Envelope");
}
static void vis_op(uint32_t col) {
    const char *b = pg_bank_name();
    char pre[3] = "Ae", n[32];
    int osc = !strcmp(b, "Osc Envelopes");
    if (osc) pre[0] = 'A' + ((int)lround(vpar("Oscillator", 0)) & 3);
    else pre[0] = !strcmp(b, "Filter Envelope") ? 'F' : !strcmp(b, "Pitch Envelope") ? 'P' : 'L';
    double lo = pre[0] == 'P' ? -48 : 0, span = pre[0] == 'P' ? 96 : 1;
#define OPE(name, d) (snprintf(n, sizeof n, "%s %s", pre, name), vpar(n, d))
#define OPL(name) ((OPE(name, lo) - lo) / span)
    struct env_shape e = {osc ? 382.5 : 261.5, osc ? 674 : 553, OPE("Attack", 0), OPE("Decay", 0), OPE("Release", 0),
                          OPL("Init"), OPL("Peak"), OPL("Sustain"), osc ? 0 : OPL("End"),
                          osc ? 0 : OPE("A Slope", 0), osc ? 1 : OPE("D Slope", 1), osc ? 1 : OPE("R Slope", 1), 1, 0};
#undef OPL
#undef OPE
    env_draw(&e, col);
}

/* Wavetable: the envelope its Envelopes chooser selects (Amp, Env 2, Env 3) on the Envelopes bank, from x 258 (release
 * from 549); slopes stored 0 .. 1 (0.5 straight); the amp envelope rises from and falls to silence without rings, Env
 * 2 and 3 have Initial / Final levels and rings */
static int vis_wtlfo_can(void);
static int vis_wt_can(void) { return !strcmp(pg_bank_name(), "Envelopes") || vis_wtlfo_can(); }
static void vis_wtlfo(uint32_t col);
static void vis_wt(uint32_t col) {
    if (strcmp(pg_bank_name(), "Envelopes")) { vis_wtlfo(col); return; }
    int which = (int)lround(vpar("Envelopes", 0));
    char pre[8], n[40];
    snprintf(pre, sizeof pre, which == 0 ? "Amp" : "Env %d", which + 1);
#define WTE(name, d) (snprintf(n, sizeof n, "%s %s", pre, name), vpar(n, d))
    struct env_shape e = {258.0, 549.0, WTE("Attack", 0), WTE("Decay", 0), WTE("Release", 0),
                          which ? WTE("Initial", 0) : 0, which ? WTE("Peak", 1) : 1, WTE("Sustain", 0.5), which ? WTE("Final", 0) : 0,
                          2 * WTE("A Slope", 0.5) - 1, 2 * WTE("D Slope", 0.5) - 1, 2 * WTE("R Slope", 0.5) - 1, which != 0, 2.1};
#undef WTE
    env_draw(&e, col);
}

/* Wavetable: the LFO its chooser selects on the LFOs bank: more cycles the faster it runs (3.75 f^0.29 across x 10 ..
 * 459, f in Hz; a synced rate through the song's tempo), centred on y 39 with an amplitude of 38 x Amount, Offset as
 * the starting phase, Attack a linear fade-in over its time; sine, triangle, saw (falling from 0), rectangle (high
 * first) and noise (a random value per cycle); Morph skews the triangle (its peak at Morph / 2 of a cycle) and bends
 * the phase of the others. */
static int vis_wtlfo_can(void) { return !strcmp(pg_bank_name(), "LFOs"); }
static double wt_wave(int w, double ph, double m) {
    double c = floor(ph), b = c + phase_bend(ph - c, 2 * m - 1, 3);
    switch (w) {
    case 0: return wave_sine(b);
    case 1: return wave_skewtri(ph + m / 2, m);   /* rising through 0 at the start, its peak at m / 2 */
    case 2: return -wave_saw(b);
    case 3: return wave_square(b);
    default: return lfo_random(0, 31, ph);
    }
}
static void vis_wtlfo(uint32_t col) {
    char n[32]; int k = (int)lround(vpar("LFO", 0)) + 1;
#define LFP(name, d) (snprintf(n, sizeof n, "LFO %d %s", k, name), vpar(n, d))
#define LFD(name) (snprintf(n, sizeof n, "LFO %d %s", k, name), vdisp(n))
    int w = (int)lround(LFP("Wave", 0));
    double m = LFP("Morph", 0.5), amt = LFP("Amount", 1), off = LFP("Offset", 0);
    double hz;
    if (LFP("Sync", 0) >= 0.5) hz = song_tempo() / 60 / lfo_note_beats(LFD("Synced"));   /* a note value */
    else { snprintf(n, sizeof n, "LFO %d Freq", k); hz = vdisp_num(n); }
    double att = lfo_secs(LFD("Attack"));
#undef LFD
#undef LFP
    hz = fmax(hz, 1e-6);
    double cycles = 3.75 * pow(hz, 0.29), window = cycles / hz;
    enum { N = 900 };
    static double px[N], py[N];
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), t = u * window, fade = att > 0 && t < att ? t / att : 1;
        px[i] = 10 + 449 * u; py[i] = 39 - 38 * amt * fade * wt_wave(w, cycles * u + off, m);
    }
    vpoly(px, py, N, 1.5, col);
}

/* ---- Drift: its two envelopes side by side on the Envelopes bank (Env 1 from x 20, Env 2 from x 504): the shared
 * envelope geometry, release 291 px after the start, a straight attack whose peak is held 2.1 px, decay and release
 * at the full curve, no rings; Env 2 as the cycling envelope when it cycles. ---- */
static int vis_drift_can(void) { return !strcmp(pg_bank_name(), "Envelopes"); }
/* the rate of Drift's cycling envelope or LFO (PRE "Cyc Env" / "LFO", its free rate RATE): the Freq, 1 / Time, Ratio x
 * 110 Hz or the synced note through the song's tempo */
static double drift_hz(const char *pre, const char *rate) {
    char n[32];
#define DRN(name) (snprintf(n, sizeof n, "%s %s", pre, name), n)
    int mode = (int)lround(vpar(DRN("Mode"), 0));
    double hz = mode == 0 ? vdisp_num(DRN(rate)) : mode == 1 ? 1 / fmax(lfo_secs(vdisp(DRN("Time"))), 1e-3)
              : mode == 2 ? vdisp_num(DRN("Ratio")) * 110
              : song_tempo() / 60 / lfo_note_beats(vdisp(DRN("Synced")));
#undef DRN
    return fmax(hz, 1e-3);
}
/* the cycles Drift's pictures show: one at its slowest rate (a 60 s cycle), ten at its fastest (1.7 kHz) */
static double drift_cycles(double hz) { return lfo_cycles(hz, 1 / 60.0, 1700, 10); }
/* the cycling envelope over x 498 .. 947: each cycle rises to its peak and falls back (the peak at the cycle's start
 * for Tilt up to 20 %, at its end from 80 %, in between evenly), the slopes curving
 * (up to a 4th power) as Tilt nears either end; Hold widens the top into a plateau */
static void drift_cyc_draw(uint32_t col) {
    enum { N = 1400 };
    static double px[N], py[N];
    double cyc = drift_cycles(drift_hz("Cyc Env", "Rate"));
    double tilt = fmin(fmax(vpar("Cyc Env Tilt", 0.5), 0), 1), hold = fmin(fmax(vpar("Cyc Env Hold", 0), 0), 1);
    double bend = 1 + 3 * fmin(fmax((fabs(2 * tilt - 1) - 0.6) / 0.4, 0), 1), peak = fmin(fmax((tilt - 0.2) / 0.6, 0), 1);
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), y = pow((wave_skewtri(cyc * u, peak) + 1) / 2, bend);
        y = fmin(y / (1 - 0.95 * hold), 1) * 2 - 1;
        px[i] = 498 + 449 * u; py[i] = 39 - 38.25 * y;
    }
    vpoly(px, py, N, 1.5, col);
}
static void vis_drift(uint32_t col) {
    int cyc = vpar("Env 2 Cyc On", 0) >= 0.5;
    if (cyc) drift_cyc_draw(col);
    for (int k = 0; k < (cyc ? 1 : 2); k++) {
        char n[32];
#define DRE(name) (snprintf(n, sizeof n, "Env %d %s", k + 1, name), vpar(n, 0))
        double x0 = k ? 504.0 : 20.0;
        struct env_shape e = {x0, x0 + 291, DRE("Attack"), DRE("Decay"), DRE("Release"), 0, 1, DRE("Sustain"), 0, 0, 1, 1, 0, 2.1};
#undef DRE
        env_draw(&e, col);
    }
}
/* Drift's LFO on the LFO bank, over its first four columns (x 14 .. 463, y 39 - 38.25 v). Push has no picture of it:
 * this is the curve of Live's device view in Push's frame. drift_cycles across it; sine and triangle start at their
 * top, the saws at their middle, the square high; sample and hold (a new value each cycle) and wander (an S-curve from
 * one value to the next); the two envelopes fall once over the first cycle (linear and exponential), then rest at 0.
 * Times Amount. */
static void vis_driftlfo(uint32_t col) {
    enum { N = 1800 };
    static double px[N], py[N];
    int wave = (int)lround(vpar("LFO Wave", 0));
    wave = wave < 0 ? 0 : wave > 8 ? 8 : wave;
    double cyc = drift_cycles(drift_hz("LFO", "Freq")), amt = vpar("LFO Amount", 1);
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), c = cyc * u, y;
        switch (wave) {
        case 1: y = wave_tri(c + 0.25); break;
        case 2: y = wave_saw(c + 0.5); break;
        case 3: y = -wave_saw(c + 0.5); break;
        case 4: y = wave_square(c); break;
        case 5: y = lfo_random(0, 1, c); break;
        case 6: y = lfo_random(2, 1, c); break;
        case 7: y = c < 1 ? 1 - c : 0; break;
        case 8: y = c < 1 ? (exp(-5 * c) - exp(-5.0)) / (1 - exp(-5.0)) : 0; break;
        default: y = wave_sine(c + 0.25); break;
        }
        px[i] = 14 + 449 * u; py[i] = 39 - 38.25 * y * amt;
    }
    vpoly(px, py, N, 1.5, col);
}

/* ---- Meld: the envelope its Selected Engine / Selected Env choosers pick on the Envelopes bank, from x 261.5 (release
 * from 553); slopes stored 0 .. 1 (0.5 straight), the peak held 2.1 px, rings; the amp envelopes rise from and fall
 * to silence, the mod envelopes have Initial, Peak and Final levels. ---- */
static void vis_meld(uint32_t col) {
    int eng = (int)lround(vpar("Selected Engine", 0)) & 1, mod = (int)lround(vpar("Selected Env", 0)) & 1;
    char pre[8], n[40];
    snprintf(pre, sizeof pre, "%c %s", 'A' + eng, mod ? "Mod" : "Amp");
#define MLE(name, d) (snprintf(n, sizeof n, "%s %s", pre, name), vpar(n, d))
    struct env_shape e = {261.5, 553.0, MLE("Attack", 0), MLE("Decay", 0), MLE("Release", 0),
                          mod ? MLE("Initial", 0) : 0, mod ? MLE("Peak", 1) : 1, MLE("Sustain", 0.5), mod ? MLE("Final", 0) : 0,
                          2 * MLE("A Slope", 0.5) - 1, 2 * MLE("D Slope", 0.5) - 1, 2 * MLE("R Slope", 0.5) - 1, 1, 2.1};
#undef MLE
    env_draw(&e, col);
}

/* Meld: LFO 1 of the selected engine (its LFO 1 bank) over x 135 .. 584 (centre 39, amplitude 38.25): the generator,
 * then the two effects, each result kept within -1 .. 1; where the effects change the generator, it shows at half
 * brightness behind their result. One cycle at 0.01 Hz up to seven at 200 Hz (a synced rate at 120 BPM whatever the
 * song's tempo); Offset is the starting phase. Generators: Basic Shapes (sine, triangle, saw, square, crossfaded by
 * Shape; Fold folds sine and triangle through a sine, moves the saw's reset forward and widens the square), Ramp (up
 * to its peak at Shape, down after it, Slope bending both sides), Wander (a smooth random line, Morph its pace, Step
 * quantising it), Alternate (L1, then L2), Euclid (Pulses spread evenly over Steps, each a falling ramp) and Pulsate
 * (short random pulses, Chance their probability, Length their width). The random ones draw a fixed series. */
static const char *const meld_gen_macros[6][2] = {{"Shape", "Fold"}, {"Shape", "Slope"}, {"Morph", "Step"}, {"L1", "L2"},
                                                  {"Steps", "Pulses"}, {"Chance", "Length"}};
enum { MFX_NONE, MFX_OFFSET, MFX_ATTENUVERTER, MFX_GATE, MFX_SKEW_UNI, MFX_SKEW_BI, MFX_UNIPOLAR, MFX_QUANTIZER, MFX_SH,
       MFX_SH_FREE, MFX_CLIPPER, MFX_FADE_IN, MFX_FADE_OUT, MFX_SLEW_FALL, MFX_SLEW_RISE, MFX_SLEW, MFX_TRIG_ENV, MFX_COMPARATOR,
       MFX_SCRAMBLER, MFX_COUNT };
static const char *const meld_fx_macro[MFX_COUNT] = {"None", "Offset", "Scale", "Time", "Shape", "Shape", "Morph", "Amount", "Rate",
                                                     "Rate", "Gain", "Ramp", "Ramp", "Slope", "Slope", "Slope", "Decay", "Threshold",
                                                     "Permute"};
static double meld_lfo_par(const char *name, double d) {
    char n[48]; snprintf(n, sizeof n, "%c LFO 1 %s", 'A' + ((int)lround(vpar("Selected Engine", 0)) & 1), name);
    return vpar(n, d);
}
static const char *meld_lfo_disp(const char *name) {
    char n[48]; snprintf(n, sizeof n, "%c LFO 1 %s", 'A' + ((int)lround(vpar("Selected Engine", 0)) & 1), name);
    return vdisp(n);
}
static int meld_fx_type(int slot) { return (int)lround(meld_lfo_par(slot ? "FX 2 Type" : "FX 1 Type", 0)); }
static double meld_fx_amount(int slot) {
    char n[32]; int t = meld_fx_type(slot);
    if (t < 0 || t >= MFX_COUNT) return 0;
    snprintf(n, sizeof n, "FX %d %s", slot + 1, meld_fx_macro[t]);
    return meld_lfo_par(n, 0);
}
static int vis_meld_can(void);
static int vis_meldlfo_can(void) {
    if (strcmp(pg_bank_name(), "LFO 1")) return 0;
    int w = (int)lround(meld_lfo_par("Wave", 0));
    return w >= 0 && w <= 5;
}
static double meld_bend(double u, double m) {   /* 0 .. 1 bent by m (0.5 straight): towards the top above 0.5 */
    if (u <= 0 || u >= 1) return u;
    double k = 1 + 6 * (2 * m - 1) * (2 * m - 1);
    return m >= 0.5 ? 1 - pow(1 - u, k) : pow(u, k);
}
static double meld_basic(int k, double f, double fold) {   /* one of the four basic shapes at phase f with Fold */
    switch (k) {
    case 0: case 1: {
        double x = k == 0 ? wave_sine(f) : wave_tri(f);
        return x * (1 - fold) + sin(M_PI / 2 * (1 + 4 * fold) * x) * fold;
    }
    case 2: {   /* saw: from -1 up to 1 by 1 - Fold / 2, then again at the same slope, reaching 1 at the cycle's end */
        double br = 1 - fold / 2;
        return f < br ? 2 * f / br - 1 : 2 * (f - 1) / br + 1;
    }
    default: return f < 0.5 + 0.45 * fold ? 1 : -1;
    }
}
static double meld_gen(int w, double a, double b, double ph) {
    double f = ph - floor(ph);
    switch (w) {
    case 0: {   /* Basic Shapes: sine, triangle, saw, square at Shape 0, 1/3, 2/3, 1 */
        double s = 3 * fmin(fmax(a, 0), 1);
        int i = s >= 3 ? 2 : (int)s;
        double t = s - i;
        return meld_basic(i, f, b) * (1 - t) + meld_basic(i + 1, f, b) * t;
    }
    case 1: {   /* Ramp */
        double x = f < a ? f / fmax(a, 1e-9) : 1 - (f - a) / fmax(1 - a, 1e-9);
        return meld_bend(x, b) * 2 - 1;
    }
    case 2: {   /* Wander: random values 1 .. 4 a cycle by Morph, S-curves between them; Step quantises */
        double v = lfo_random(2, 7, ph * (1 + 3 * a));
        if (b > 0.001) { double st = round(2 + 14 * (1 - b)); v = round((v + 1) / 2 * st) / st * 2 - 1; }
        return v;
    }
    case 3: return f < 0.5 ? 2 * a - 1 : 2 * b - 1;   /* Alternate */
    case 4: {   /* Euclid: 1 .. 16 steps a cycle, k pulses spread evenly over the n steps (step i: (i k) mod n < k) */
        int n = 1 + (int)lround(15 * fmin(fmax(a, 0), 1)), k = (int)lround(n * fmin(fmax(b, 0), 1));
        if (k < 1) k = 1;
        double sp = f * n;
        int i = (int)sp;
        return (i * k) % n < k ? 1 - 2 * (sp - i) : -1;
    }
    case 5: {   /* Pulsate: 8 slots a cycle, each a pulse of random height with probability Chance, Length wide */
        double sp = ph * 8, c = floor(sp), u = sp - c;
        if ((rnd_value(11, (uint32_t)(int32_t)c) + 1) / 2 >= a) return 0;
        return u < 0.04 + 0.9 * b ? rnd_value(13, (uint32_t)(int32_t)c) : 0;
    }
    default: return 0;
    }
}
/* an effect over the whole drawing: x[] in place; u[i] the position in it (0 .. 1), c[i] the cycles, ph[i] the phase */
static void meld_fx(int type, double m, double *x, const double *u, const double *c, const double *ph, double hz, int n) {
    switch (type) {
    case MFX_SH_FREE: {   /* Independent S&H: its own clock, 0.5 .. 64 samples a cycle, fewer as the amount rises */
        double rate = 0.5 + 64 * (1 - m) * (1 - m), last = -1, held = 0;
        for (int i = 0; i < n; i++) {
            double slot = floor(c[i] * rate);
            if (slot != last) held = x[i];
            last = slot; x[i] = held;
        }
        return;
    }
    case MFX_TRIG_ENV: {   /* Trig Env: 1 each time the input turns positive, then a decay of 0.01 .. 10 s */
        double t60 = 0.01 + 10 * m * m * m, env = 0, prev = 0;
        for (int i = 0; i < n; i++) {
            double dt = i ? (c[i] - c[i - 1]) / fmax(hz, 1e-6) : 0;
            env = x[i] > 0 && prev <= 0 ? 1 : env * exp(-6.9 * dt / t60);
            prev = x[i]; x[i] = env;
        }
        return;
    }
    case MFX_SCRAMBLER: {   /* Scrambler: the value's quarter of -1 .. 1 moved to another, by one of the 24 orders */
        int k = (int)fmin(fmax(m * 24, 0), 23), left[4] = {0, 1, 2, 3}, perm[4];
        static const int fact[4] = {6, 2, 1, 1};
        for (int j = 0; j < 4; j++) {   /* the k-th permutation in lexicographic order */
            int q = k / fact[j], cnt = 0;
            k %= fact[j];
            for (int t = 0; t < 4; t++) if (left[t] >= 0 && cnt++ == q) { perm[j] = left[t]; left[t] = -1; break; }
        }
        for (int i = 0; i < n; i++) {
            int q = (int)fmin(fmax((x[i] + 1) * 2, 0), 3);
            x[i] += 0.5 * (perm[q] - q);
        }
        return;
    }
    case MFX_QUANTIZER: {   /* 2 .. 48 steps over -1 .. 1, fewer as the amount rises */
        double st = round(2 + 46 * (1 - m) * (1 - m));
        for (int i = 0; i < n; i++) x[i] = round((x[i] + 1) / 2 * st) / st * 2 - 1;
        return;
    }
    case MFX_SH: {   /* 2 .. 32 samples a cycle, fewer as the amount rises */
        double k = round(2 + 30 * (1 - m) * (1 - m)), last = -1, held = 0;
        for (int i = 0; i < n; i++) {
            double slot = floor(k * (ph[i] - floor(ph[i])));
            if (slot != last) held = x[i];
            last = slot; x[i] = held;
        }
        return;
    }
    case MFX_SLEW_FALL: case MFX_SLEW_RISE: case MFX_SLEW: {   /* falls, rises or both limited: a full swing takes up to two
                                                                * cycles (amount 1); from rest */
        double r = 1 / (0.002 + 2 * m * m), up = type != MFX_SLEW_FALL ? r : 1e9, dn = type != MFX_SLEW_RISE ? r : 1e9, o = x[0];
        for (int pass = 0; pass < 2; pass++)   /* the first pass settles it */
            for (int i = 0; i < n; i++) {
                double dc = i ? c[i] - c[i - 1] : 0;
                o += fmin(fmax(x[i] - o, -dn * dc), up * dc);
                if (pass) x[i] = o;
            }
        return;
    }
    default: break;
    }
    for (int i = 0; i < n; i++) {
        double s = x[i], o = s;
        switch (type) {
        case MFX_OFFSET: o = s + 2 * m - 1; break;
        case MFX_ATTENUVERTER: o = s * (1 - 2 * m); break;
        case MFX_SKEW_UNI: o = meld_bend((s + 1) / 2, m) * 2 - 1; break;
        case MFX_SKEW_BI: o = (s < 0 ? -1 : 1) * meld_bend(fabs(s), m); break;
        case MFX_UNIPOLAR: {   /* bipolar to unipolar, then half-wave, then full-wave rectified */
            double pos = fmax(s, 0);
            o = m < 0.5 ? (s + 1) / 2 * (1 - 2 * m) + pos * 2 * m : pos * (2 - 2 * m) + fabs(s) * (2 * m - 1);
            break;
        }
        case MFX_CLIPPER:   /* below the middle a growing dead zone, above it a clip that tightens */
            if (m < 0.5) {
                double th = 0.95 * (1 - 2 * m);
                o = fabs(s) <= th ? 0 : (s < 0 ? -1 : 1) * (fmin(fabs(s), 1) - th) / (1 - th);
            } else {
                double th = 1 - 0.995 * (2 * m - 1);
                o = fmin(fmax(s, -th), th) / th;
            }
            break;
        case MFX_FADE_IN: if (m > 0) o = s * fmin(u[i] / (2 * m), 1); break;
        case MFX_FADE_OUT: o = m > 0 ? s * fmax(1 - u[i] / (2 * m), 0) : 0; break;
        case MFX_COMPARATOR: { double th = 2 * m - 1; o = s >= th && th < 1 ? 1 : -1; break; }
        case MFX_GATE: { double open = m < 1 ? 0.02 + 5 * m * m : 1e9; if (c[i] > open) o = 0; break; }   /* open 0.02 .. 5 cycles */
        default: break;
        }
        x[i] = o;
    }
}
static void vis_meldlfo(uint32_t col) {
    enum { N = 1800 };
    static double px[N], py[N], u[N], cy[N], ph[N], g[N], x[N];
    int w = (int)lround(meld_lfo_par("Wave", 0));
    double a = meld_lfo_par(meld_gen_macros[w][0], 0), b = meld_lfo_par(meld_gen_macros[w][1], 0), off = meld_lfo_par("Offset", 0);
    double hz = meld_lfo_par("Sync", 0) >= 0.5 ? 2 / lfo_note_beats(meld_lfo_disp("Synced")) : vpar_hz("A LFO 1 Freq", 0.01, 200, 0.23);
    if (meld_lfo_par("Sync", 0) < 0.5) {   /* the rate's law (0.01 .. 10 Hz cubic below the middle, 10 .. 200 Hz above) */
        double v = meld_lfo_par("Freq", 0.23);
        hz = meld_lfo_disp("Freq")[0] ? vdisp_num((int)lround(vpar("Selected Engine", 0)) & 1 ? "B LFO 1 Freq" : "A LFO 1 Freq")
                                       : v <= 0.5 ? 0.01 + 9.99 * pow(2 * v, 3) : 10 + 190 * pow(2 * v - 1, 3.5);
    }
    double cycles = lfo_cycles(hz, 0.01, 200, 7);
    for (int i = 0; i < N; i++) {
        u[i] = (double)i / (N - 1); cy[i] = cycles * u[i]; ph[i] = cy[i] + off;
        g[i] = x[i] = fmin(fmax(meld_gen(w, a, b, ph[i]), -1), 1);
    }
    for (int k = 0; k < 2; k++) {
        meld_fx(meld_fx_type(k), meld_fx_amount(k), x, u, cy, ph, hz, N);
        for (int i = 0; i < N; i++) x[i] = fmin(fmax(x[i], -1), 1);
    }
    int changed = 0;
    for (int i = 0; i < N && !changed; i++) changed = fabs(x[i] - g[i]) > 1e-6;
    if (changed) {   /* the generator behind, at half brightness */
        for (int i = 0; i < N; i++) { px[i] = 135 + 449 * u[i]; py[i] = 39 - 38.25 * g[i]; }
        vpoly(px, py, N, 1.5, vfade(col, 0.5));
    }
    for (int i = 0; i < N; i++) { px[i] = 135 + 449 * u[i]; py[i] = 39 - 38.25 * x[i]; }
    vpoly(px, py, N, 1.5, col);
}
static int vis_meld_can(void) { return !strcmp(pg_bank_name(), "Envelopes") || vis_meldlfo_can(); }
static void vis_meld_any(uint32_t col) { if (!strcmp(pg_bank_name(), "LFO 1")) vis_meldlfo(col); else vis_meld(col); }

/* ---- Chorus-Ensemble: its LFO over x 135 .. 584: one cycle at 0.1 Hz up to ten at 15 Hz; each voice Amount x the
 * LFO; Vibrato's Shape turns the sine into a triangle. The voices are a quarter cycle apart in Chorus (the second with
 * two delay taps), a third in Ensemble (the third with two taps), and Offset apart in Vibrato; drawn at full, half and
 * quarter brightness. ---- */
static void vis_chorus(uint32_t col) {
    enum { N = 900 };
    static double px[N], py[N];
    int mode = (int)lround(vpar("Mode", 0)), taps2 = vpar("Delay Taps", 1) >= 0.5;
    double hz = fmax(vdisp_num("Rate"), 0.1), amt = vpar("Amount", 0.5), cyc = lfo_cycles(hz, 0.1, 15, 10);
    double sh = mode == 2 ? fmin(fmax(vpar("Shape", 0), 0), 1) : 0;
    double ph[3] = {0, 0, 0}; int nv = 1;
    if (mode == 0) { ph[1] = 0.25; nv = taps2 ? 2 : 1; }
    else if (mode == 1) { ph[1] = 1.0 / 3; ph[2] = 2.0 / 3; nv = taps2 ? 3 : 2; }
    else { ph[1] = vpar("Offset", 0) / 2; nv = 2; }
    static const double alpha[3] = {1, 0.5, 0.25};
    for (int v = nv - 1; v >= 0; v--) {   /* the faintest first */
        uint32_t c = vfade(col, alpha[v]);
        for (int i = 0; i < N; i++) {
            double u = (double)i / (N - 1), p = cyc * u + ph[v];
            px[i] = 135 + 449 * u; py[i] = 39 - 38.25 * amt * (wave_sine(p) * (1 - sh) + wave_tri(p) * sh);
        }
        vpoly(px, py, N, 1.5, c);
    }
}

/* ---- Shifter: its LFO over x 135 .. 584: one cycle at 0.01 Hz up to five at 50 Hz (a synced rate through the song's
 * tempo); amplitude 38.25 x Amount; Morph bends the phase towards the cycle's end or start; the right channel at half
 * brightness, Phase later or at (1 + Spin / 2) x the rate. Tri A is a square through a one-pole of 1.59 s, Tri 8 / 16
 * a triangle of 8 / 16 steps; Random glides from one random value to the next each cycle, Random S&H holds them (at 4 x
 * the rate when free running, both channels alike); Offset and Width do not change the picture. ---- */
static int vis_shifter_can(void) { return !strcmp(pg_bank_name(), "LFO / S&H"); }
static double shifter_wave(int wave, double p) {
    switch (wave) {
    case 1: return wave_tri(p);
    case 3: return wave_tri(floor(p * 8 + 0.5) / 8);
    case 4: return wave_tri(floor(p * 16 + 0.5) / 16);
    case 5: return wave_saw(p);
    case 6: return -wave_saw(p);
    case 7: return wave_square(p);
    default: return wave_sine(p);
    }
}
static void vis_shifter(uint32_t col) {
    enum { N = 1800 };
    static double px[N], py[2][N];
    int wave = (int)lround(vpar("LFO Wave", 0));
    double hz = vpar("LFO Sync", 0) >= 0.5 ? song_tempo() / 60 / lfo_note_beats(vdisp("LFO Synced")) : vpar_hz("LFO Freq", 0.01, 50, 0.459);
    hz = fmax(hz, 0.01);
    if (wave == 9 && vpar("LFO Sync", 0) < 0.5) hz *= 4;
    double cyc = lfo_cycles(hz, 0.01, 50, 5);
    double amt = (int)lround(vpar("Mode", 0)) == 0 ? vpar("LFO Amt St", 0) : vpar("LFO Amt Hz", 0);
    double morph = 2 * vpar("LFO Morph", 0.5) - 1, phase = vpar("LFO Phase", 0);
    int spin = vpar("LFO Stereo Mode", 0) >= 0.5;
    double rmul = spin ? 1 + vpar("LFO Spin", 0) * 0.5 : 1, shift = spin || wave == 9 ? 0 : phase;
    double tau = 1.5874 * hz;   /* Tri A's one-pole, in cycles */
    for (int ch = 0; ch < 2; ch++) {
        double st = 0;
        for (int i = 0; i < N; i++) {
            double u = (double)i / (N - 1), c = cyc * (ch ? rmul : 1) * u + (ch ? shift : 0), y;
            double p = phase_bend(c - floor(c), wave >= 8 ? 0 : morph, 7);
            if (wave == 8) {   /* Random: the right channel shares the left's values by 1 - Phase */
                double l = lfo_random(1, 1, cyc * u), r = lfo_random(1, 2, cyc * u);
                y = ch ? l + (r - l) * phase : l;
            } else if (wave == 9) y = lfo_random(0, 1, cyc * u);
            else if (wave == 2) {
                double dc = i ? cyc * (ch ? rmul : 1) / (N - 1) : 0;
                st += (wave_square(p) - st) * (1 - exp(-dc / tau));
                y = st;
            } else y = shifter_wave(wave, p);
            px[i] = 135 + 449 * u; py[ch][i] = 39 - 38.25 * amt * y;
        }
    }
    int differ = 0;
    for (int i = 0; i < N && !differ; i++) differ = fabs(py[0][i] - py[1][i]) > 1e-3;
    if (differ) vpoly(px, py[1], N, 1.5, vfade(col, 0.5));   /* the right channel, at half brightness, under the left */
    vpoly(px, py[0], N, 1.5, col);
}

/* ---- Auto Pan-Tremolo: its LFO over x 377 .. 705 (y 32.5 - 27.75 v): one cycle at 0.005 Hz up to ten at 60 Hz (Rate,
 * 1 / Time, or the synced note, triplet, dotted or 16ths through the song's tempo). Panning: sine and triangle from a
 * quarter cycle, Shark Tooth (a square through a one-pole that settles within the cycle) and the saws from half a
 * cycle, square, random hold / glide / smooth; plus Offset (synced modes); LFO Morph pushes it towards a square; the
 * right channel at half brightness, Phase later, or with Spin the left at 1 / (1 + s) and the right at 1 + s times the
 * rate. Tremolo: one curve, Tremolo Morph turning a fast-rising ramp into a falling saw (0 .. 25 %), the saw into a
 * triangle (25 .. 50 %) and the triangle towards a square (50 .. 100 %). Both: Amount, Invert, Attack a linear fade-in
 * from the drawing's start. The level meter below the curve is Live's image (live_y). ---- */
static int vis_autopan_can(void) { return 1; }
static double autopan_tremolo(double u, double w, int inv) {
    double ramp = inv ? pow(u, 4) : 1 - pow(1 - u, 4);
    if (w < 0.25) return 1 - 2 * (ramp + (u - ramp) * 4 * w);
    if (w < 0.5) { double k = 2 * (w - 0.25); return wave_skewtri(u + k / 2, k); }   /* its rise lengthening */
    return soft_sat(wave_tri(u), 20 * (2 * w - 1) * (2 * w - 1));
}
static void vis_autopan(uint32_t col) {
    enum { N = 1600 };
    static double px[N], py[2][N];
    int trem = (int)lround(vpar("Mode", 0)) == 1, wave = (int)lround(vpar("LFO Wave", 0)), mode = (int)lround(vpar("LFO Mode", 0));
    wave = wave < 0 ? 0 : wave > 8 ? 8 : wave;
    double hz, tempo = song_tempo();
    if (mode == 0) hz = vdisp_num("LFO Freq");
    else if (mode == 1) hz = 1 / fmax(lfo_secs(vdisp("LFO Time")), 1e-3);
    else hz = tempo / (240 * (mode == 5 ? vpar("LFO 16th", 16) / 16
                                        : lfo_note_beats(vdisp("LFO Synced")) / 4 * (mode == 3 ? 2.0 / 3 : mode == 4 ? 1.5 : 1)));
    hz = fmax(hz, 1e-4);
    double cyc = lfo_cycles(hz, 0.005, 60, 10);
    double start = trem ? 0 : wave <= 1 ? 0.25 : wave <= 4 ? 0.5 : 0;   /* each wave's own start in the cycle */
    double off = start + (mode > 1 ? vpar("LFO Offset", 0) : 0);
    int stereo = !trem && vpar("LFO Stereo Mode", 0) >= 0.5;
    double s = stereo ? vpar("LFO Spin", 0) * 0.5 : 0, rate[2] = {1 / (1 + s), 1 + s};
    double p0[2] = {0, stereo ? 0 : vpar("LFO Phase", 0.5)};
    double sat = 20 * vpar("LFO Morph", 0) * vpar("LFO Morph", 0), w = vpar("Tremolo Morph", 0.5);
    int inv = vpar("LFO Invert", 0) >= 0.5;
    double amt = vpar("LFO Amount", 0.5) * (inv ? -1 : 1), att = lfo_secs(vdisp("LFO Attack"));
    for (int ch = 0; ch < 2; ch++) {
        double st = 0;
        for (int i = 0; i < N; i++) {
            double u = (double)i / (N - 1), c = cyc * rate[ch] * u, p = c + p0[ch] + off, y;
            p -= floor(p);
            if (trem) y = autopan_tremolo((cyc * rate[0] * u + off) - floor(cyc * rate[0] * u + off), w, inv);
            else {
                switch (wave) {
                case 1: y = wave_tri(p); break;
                case 2: {   /* Shark Tooth: a square through a one-pole of a seventh of the cycle */
                    double dc = i ? cyc * rate[ch] / (N - 1) : 0;
                    st += (wave_square(p) - st) * (1 - exp(-7 * dc));
                    y = st;
                    break;
                }
                case 3: y = wave_saw(p); break;
                case 4: y = -wave_saw(p); break;
                case 5: y = wave_square(p); break;
                case 6: case 7: case 8: {
                    static const int kind[3] = {1, 2, 0};   /* Random glides, Wander curves, S & H holds */
                    double l = lfo_random(kind[wave - 6], 1, c), r = lfo_random(kind[wave - 6], 2, c);
                    y = ch ? l + (r - l) * fabs(2 * p0[1] - 1) : l;
                    break;
                }
                default: y = wave_sine(p); break;
                }
                y = soft_sat(y, sat);
            }
            double t = u * cyc / hz, fade = att > 0 && t < att ? t / att : 1;
            px[i] = 377 + 328 * u; py[ch][i] = 32.5 - 27.75 * y * fade * amt;
        }
    }
    int differ = 0;
    for (int i = 0; i < N && !differ; i++) differ = fabs(py[0][i] - py[1][i]) > 1e-3;
    if (differ) vpoly(px, py[1], N, 1.5, vfade(col, 0.5));   /* the right channel, at half brightness, under the left */
    vpoly(px, py[0], N, 1.5, col);
}

/* ---- Echo: its rings. Concentric circles through the bottom corners of the view and 2 px below its top; an echo at
 * t bars has the radius R / (2t + 1) of the outer circle R. Each is a band 1.5 px wide in the colour at the brightness
 * sqrt(feedback^(n - 1)), drawn while that is above 1/500; where the echoes come closer than the band, the rest are
 * drawn 1 px apart. Left channel left of the centre, right channel right (ping-pong: each the sum of both times, the
 * right a step later); Mid/Side: the Mid's bands as arcs around the top, half way to where each circle leaves the view,
 * the Side's beside them. Grey dots of radius 2 mark 0 .. 1 bar in eighths down the centre (Mid/Side: on the arcs'
 * ends). Each channel's time (the right one the left's while linked) times 1 + its Offset (-33 .. 33 %). ---- */
static void vband(double cx, double cy1, double r1, double cy2, double r2, int right, uint32_t c, double alpha) {
    /* the band between the circle (cx, cy1, r1) and the circle (cx, cy2, r2), one quarter (left or right of cx),
     * filled per column with vertical anti-aliasing */
    int px0 = (int)floor(vx(right ? cx : cx - r1)), px1 = (int)ceil(vx(right ? cx + r1 : cx));
    for (int px = px0; px < px1; px++) {
        if (px < clx0 || px >= clx1) continue;
        double lx = (px + 0.5 - vr.x) / vr.sx, d = fabs(lx - cx);
        if ((right && lx < cx) || (!right && lx > cx) || d > r1) continue;
        double yo = vy(cy1 - sqrt(r1 * r1 - d * d)), yi = d < r2 ? vy(cy2 - sqrt(r2 * r2 - d * d)) : 1e9;
        if (yi <= yo) continue;
        for (int py = (int)floor(yo); py < (int)ceil(fmin(yi, (double)cly1)); py++) {
            if (py < cly0 || py >= cly1) continue;
            double a = (fmin(py + 1, yi) - fmax(py, yo)) * alpha;
            if (a <= 0) continue;
            canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
        mark(px, (int)floor(yo), px + 1, (int)ceil(fmin(yi, (double)cly1)));
    }
}
/* the band between two circles from angle t0 to t1 on the outer and u0 to u1 on the inner (from the top, clockwise) */
static void vband_arc(double cx, double cy1, double r1, double t0, double t1, double cy2, double r2, double u0, double u1,
                      uint32_t c, double alpha) {
    enum { K = 48 };
    double px[2 * K + 2], py[2 * K + 2];
    for (int i = 0; i <= K; i++) {
        double t = t0 + (t1 - t0) * i / K, u = u1 + (u0 - u1) * i / K;
        px[i] = cx + r1 * sin(t); py[i] = cy1 - r1 * cos(t);
        px[K + 1 + i] = cx + r2 * sin(u); py[K + 1 + i] = cy2 - r2 * cos(u);
    }
    vfill_path(px, py, 2 * K + 2, c, alpha);
}
static double echo_bars(int r) {   /* a channel's delay time in bars: its synced note, or its time through the tempo */
    char n[24];
#define EP(name, d) (snprintf(n, sizeof n, "%c %s", r ? 'R' : 'L', name), vpar(n, d))
    if (EP("Sync", 0) < 0.5) {
        snprintf(n, sizeof n, "%c Time", r ? 'R' : 'L');
        return lfo_secs(vdisp(n)) * song_tempo() / 240;
    }
    int mode = (int)lround(EP("Sync Mode", 0));
    double b = mode == 3 ? EP("16th", 1) / 16 : pow(2, EP("Synced", -3)) * (mode == 1 ? 2.0 / 3 : mode == 2 ? 1.5 : 1);
#undef EP
    return b;
}
static void echo_rings_frame(double left, double w, double h, uint32_t col);
/* the rings are geometry, not a value axis: in a frame taller than Push's they are built for that frame at the page's
 * x scale for both axes, so circles stay circles and line and dot sizes stay as they are */
static void echo_rings(double left, double w, double h, uint32_t col) {
    double hf = h * vr.sy / vr.sx;   /* the frame's height in frame pixels at the x scale */
    if (fabs(hf - h) < 0.5) { echo_rings_frame(left, w, h, col); return; }
    double osy = vr.sy;
    vr.sy = vr.sx;
    echo_rings_frame(left, w, hf, col);
    vr.sy = osy;
}
struct echo_geo { double cx, h, R, off; int mode; };
/* one ring: the band from r_out on the circle of nominal radius ro to r_in on the circle of nominal radius ri, on the
 * circle family whose outer circle R has its centre off below the view (each circle through its own corners) */
static void echo_band(const struct echo_geo *G, int ch, double ro, double r_out, double ri, double r_in, uint32_t col, double alpha) {
    double cyo = G->h + ro / G->R * G->off, cyi = G->h + ri / G->R * G->off;
    if (G->mode == 2) {   /* Mid/Side: half the angle (from the top) where each circle leaves the view */
        double a = (M_PI / 2 - asin(fmin(fmax(ro / G->R * G->off / fmax(r_out, 1), -1), 1))) / 2;
        double b = (M_PI / 2 - asin(fmin(fmax(ri / G->R * G->off / fmax(r_in, 1), -1), 1))) / 2;
        if (ch == 0) vband_arc(G->cx, cyo, r_out, -a, a, cyi, r_in, -b, b, col, alpha);
        else {
            vband_arc(G->cx, cyo, r_out, -M_PI / 2, -a, cyi, r_in, -M_PI / 2, -b, col, alpha);
            vband_arc(G->cx, cyo, r_out, a, M_PI / 2, cyi, r_in, b, M_PI / 2, col, alpha);
        }
    } else vband(G->cx, cyo, r_out, cyi, r_in, ch, col, alpha);
}
static void echo_rings_frame(double left, double w, double h, uint32_t col) {
    struct echo_geo G;
    double half = fmax(w / 2 - 2, 1), hh = h - 2 < 1 ? 1 : fmin(h - 2, half);
    G.cx = left + w / 2; G.h = h; G.R = (hh * hh + half * half) / (2 * hh); G.off = G.R - hh;   /* the outer circle */
    G.mode = (int)lround(vpar("Channel Mode", 0));
    double tl = echo_bars(0) * (1 + 0.66 * (vpar("L Offset", 0.5) - 0.5)),
           tr = (vpar("Link", 0) >= 0.5 ? echo_bars(0) : echo_bars(1)) * (1 + 0.66 * (vpar("R Offset", 0.5) - 0.5));
    double fb = vpar("Feedback", 0.333) * 1.5;   /* 0 .. 150 % */
    for (int ch = 0; ch < 2; ch++) {
        double step = ch ? tr : tl, first = step;   /* the echoes' times: first, first + step, ... */
        if (G.mode == 1) { step = tl + tr; first = ch ? tl + tr : tl; }
        step = fmax(step, 1e-4);
        /* the outer circle (now) at full brightness, then each echo while its brightness is above 1/500 */
        double r = G.R;
        echo_band(&G, ch, r, r + 0.75, r, r - 0.75, col, 1);
        for (int n = 1; n < 100000; n++) {
            double alpha = sqrt(fmin(pow(fb, n - 1), 1));
            if (alpha < 1.0 / 500) break;
            double rn = G.R / (2 * (first + step * (n - 1)) + 1);
            if (r - rn < 1.5) {   /* closer than the band: the rest 1 px apart, each as bright as its echo */
                for (double rr = r - 1; rr > 0; rr -= 1) {
                    double k = ((G.R / rr - 1) / 2 - first) / step + 1, a = sqrt(fmin(pow(fb, fmax(k - 1, 0)), 1));
                    if (a < 1.0 / 500) break;
                    echo_band(&G, ch, rr + 1, rr + 0.25, rr, fmax(rr - 2.75, 0), col, a);
                }
                break;
            }
            echo_band(&G, ch, rn, rn + 0.75, rn, fmax(rn - 0.75, 0), col, alpha);
            r = rn;
        }
    }
    for (int k = 0; k < 9; k++) {   /* the grey dots: 0 .. 1 bar in eighths */
        double f = 1 / (2 * (k / 8.0) + 1);
        if (G.mode == 2) {
            double rr = G.R * f, a = (M_PI / 2 - asin(fmin(fmax(G.off * f / fmax(rr, 1), -1), 1))) / 2;
            vdisc(G.cx - sin(a) * rr, h + G.off * f - cos(a) * rr, 2 * f, 0x5D5D5D);
            vdisc(G.cx + sin(a) * rr, h + G.off * f - cos(a) * rr, 2 * f, 0x5D5D5D);
        } else vdisc(G.cx, h - hh * f, 2 * f, 0x5D5D5D);
    }
}
/* Echo's filter: a two-pole high pass and low pass, critically damped (Q 0.5) at Res 0 and resonating up to Q 1.5 at
 * Res 1, in dB -12 .. 6 over 20 Hz .. 20 kHz; a disc of radius 5.75 per filter at its Freq (x) and Res (y, top = 1)
 * inside the frame's margin. Grey with the filter off. */
static void echo_filter(double left, double right, uint32_t col) {
    enum { N = 1024 };
    static double px[N], py[N];
    double r[2] = {vpar("HP Res", 0), vpar("LP Res", 0)};
    double f[2] = {20 * pow(1000, vpar("HP Freq", 0.133)), 20 * pow(1000, vpar("LP Freq", 0.799))};
    struct biquad F[2] = {bq_design(BQ_HP, f[0], 0.5 + r[0], 0, VIS_FS), bq_design(BQ_LP, f[1], 0.5 + r[1], 0, VIS_FS)};
    struct fplot P = {left, 20, 20000, VIS_FS, -12, 6, (int)(right - left), 1, 78};
    uint32_t c = vpar("Filter On", 1) >= 0.5 ? col : 0x5D5D5D;
    vpoly(px, py, fplot_pts(&P, F, 2, px, py), 1.5, c);
    vdisc(left + 5.75 + (right - left - 11.5) * vpar("HP Freq", 0.133), 5.75 + (78 - 11.5) * (1 - r[0]), 5.75, c);
    vdisc(left + 5.75 + (right - left - 11.5) * vpar("LP Freq", 0.799), 5.75 + (78 - 11.5) * (1 - r[1]), 5.75, c);
}
/* Echo's LFO: one cycle at 0.01 Hz up to ten at 40 Hz (synced notes through the song's tempo); the left channel from
 * phase 0, the right Phase x half a cycle later at half brightness. Random: a new value each cycle, the right channel
 * moving from its own values to the left's (or their inverse) as Phase leaves a quarter cycle. */
static void echo_lfo(double left, double right, uint32_t col) {
    enum { N = 1800 };
    static double px[N], py[2][N];
    static const double sync_bars[22] = {8, 6, 4, 3, 2, 1.5, 1, 0.75, 0.5, 0.375, 1.0 / 3, 0.3125, 0.25, 0.1875, 1.0 / 6, 0.125,
                                         1.0 / 12, 0.0625, 1.0 / 24, 1.0 / 32, 1.0 / 48, 1.0 / 64};   /* the Synced choices */
    int wave = (int)lround(vpar("LFO Wave", 0)), k = (int)lround(vpar("LFO Synced", 12));
    k = k < 0 ? 0 : k > 21 ? 21 : k;
    double hz = vpar("LFO Sync", 0) >= 0.5 ? song_tempo() / (sync_bars[k] * 240) : vpar_hz("LFO Freq", 0.01, 40, 0.639);
    double cyc = lfo_cycles(hz, 0.01, 40, 10), off = vpar("LFO Phase", 0.5) / 2;
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), c = cyc * u;
        px[i] = left + (right - left) * u;
        if (wave == 5) {
            double l = lfo_random(0, 1, c), r = lfo_random(0, 2, c), m = fabs(off - 0.25) * 4;
            py[0][i] = 39 - 38.25 * l; py[1][i] = 39 - 38.25 * (r * (1 - m) + (off > 0.25 ? -l : l) * m);
            continue;
        }
        for (int ch = 0; ch < 2; ch++) {
            double p = c + (ch ? off : 0), y;
            switch (wave) {
            case 1: y = wave_tri(p); break;
            case 2: y = wave_saw(p); break;
            case 3: y = -wave_saw(p); break;
            case 4: y = wave_square(p); break;
            default: y = wave_sine(p); break;
            }
            py[ch][i] = 39 - 38.25 * y;
        }
    }
    vpoly(px, py[1], N, 1.5, vfade(col, 0.5));
    vpoly(px, py[0], N, 1.5, col);
}
static int vis_echo_can(void) {
    const char *b = pg_bank_name();
    return !strcmp(b, "Modulation") || !strcmp(b, "Filter") || !strcmp(b, "Delay") || !strcmp(b, "Main");
}
static void vis_echo(uint32_t col) {   /* the view's frames per bank (Tunnel and Filter columns) */
    const char *b = pg_bank_name();
    if (!strcmp(b, "Filter")) echo_filter(135, 584, col);
    else if (!strcmp(b, "Modulation")) echo_lfo(14, 463, col);
    else if (!strcmp(b, "Main")) { echo_rings(14, 448, 78, col); echo_filter(498, 705, col); }
    else echo_rings(256, 448, 78, col);
}

/* ---- Delay: its filter: a high pass and a low pass (Q 1 / sqrt 2) at Freq / 2^(Width / 2) and Freq x 2^(Width / 2),
 * both kept in 50 Hz .. 18 kHz, the linear magnitude 0 .. 1.5 over 50 Hz .. 18 kHz across x 377 .. 705. Grey with the
 * filter off. ---- */
static void vis_delay(uint32_t col) {
    double px[328], py[328], f0 = 50 * pow(360, vpar("Filter Freq", 0.509)), s = pow(2, (0.5 + 8.5 * vpar("Filter Width", 0.882)) / 2);
    struct biquad F[2] = {bq_design(BQ_HP, fmin(fmax(f0 / s, 50), 18000), M_SQRT1_2, 0, VIS_FS),
                          bq_design(BQ_LP, fmin(fmax(f0 * s, 50), 18000), M_SQRT1_2, 0, VIS_FS)};
    struct fplot P = {377, 50, 18000, VIS_FS, 0, 1.5, 328, 0, 78};
    vpoly(px, py, fplot_pts(&P, F, 2, px, py), 1.5, vpar("Filter On", 1) >= 0.5 ? col : 0x5D5D5D);
}

/* ---- Auto Filter, both devices: a state-variable filter, one two-pole section at 12 dB, two at 24 dB (the second
 * resonating less), its low, band and high pass outputs mixed by type: LP, HP, BP, Notch, and for the legacy device's
 * Morph a crossfade LP -> BP -> HP -> Notch -> LP. Resonance 0 .. 1 raises the first section's Q from 0.5 to 18 (exponentially), the second's to 1. ---- */
static double af_q(double r, int sec) { r = fmin(fmax(r, 0), 1); return sec ? 0.5 + 0.5 * r : 0.5 * pow(36, r); }
static struct biquad af_section(int sec, double f, double r, double pos) {   /* pos: 0 LP, 1 BP, 2 HP, 3 Notch, 4 LP */
    pos = fmod(fmax(pos, 0), 4);
    double lp = fmax(0, 1 - fabs(pos)) + fmax(0, 1 - fabs(pos - 4));
    double bp = fmax(0, 1 - fabs(pos - 1)), hp = fmax(0, 1 - fabs(pos - 2)), notch = fmax(0, 1 - fabs(pos - 3));
    lp += notch; hp += notch;   /* the notch: low and high pass together */
    double q = af_q(r, sec);
    return bq_analog(hp, bp, lp, q, f, VIS_FS);   /* the band output unnormalised: its peak is Q */
}
/* the PRD circuit's low and high pass: a transistor ladder of four poles (24 dB) or two (12 dB), 1 / ((1 + s)^n + k),
 * its feedback k rising with Resonance towards self-oscillation (k 4 at four poles), the pass band level kept; s
 * normalised to the cutoff, 1 / s for the high pass */
struct ladder { double f0, k; int poles, hp; };
static double ladder_mag(double f, const void *ctx) {
    const struct ladder *L = ctx;
    double w = L->hp ? L->f0 / f : f / L->f0;
    cpx p = {1, 0}, one_s = {1, w};
    for (int i = 0; i < L->poles; i++) p = cmul(p, one_s);
    return (1 + L->k) / cmag((cpx){p.re + L->k, p.im});
}
/* Auto Filter (the legacy device): -23 .. 23 dB over its cutoff range (MIDI notes 20 .. 135: 26 Hz .. 19.9 kHz) across
 * x 10 .. 338; a ring of radius 5 at Frequency and Resonance */
static void vis_af1(uint32_t col) {
    double px[328], py[328];
    static const double pos[4] = {0, 2, 1, 3};   /* the types LP, HP, BP, Notch on the morph scale */
    int t = (int)lround(vpar("Filter Type", 0)), n = vpar("Slope", 1) >= 0.5 ? 2 : 1;
    double f = vdisp_num("Frequency"), r = fmin(fmax(vpar("Resonance", 0), 0), 0.9) / 0.9;   /* Resonance 0 .. 1.25, held at 0.9 */
    struct fplot P = {10, 440 * pow(2, (20 - 69) / 12.0), 440 * pow(2, (135 - 69) / 12.0), VIS_FS, -23, 23, 328, 1, 78};
    if (t < 2 && (int)lround(vpar("Filter Circuit - LP/HP", 0)) == 4) {
        struct ladder L = {f, n == 2 ? 3.6 * r : 6 * r, 2 * n, t == 1};
        vpoly(px, py, fplot_fn(&P, ladder_mag, &L, px, py), 1.5, col);
    } else {
        struct biquad F[2];
        for (int i = 0; i < n; i++) F[i] = af_section(i, f, r, t >= 0 && t < 4 ? pos[t] : 4 * vpar("Morph", 0));
        vpoly(px, py, fplot_pts(&P, F, n, px, py), 1.5, col);
    }
    vring(10 + 5.75 + (328 - 11.5) * (vpar("Frequency", 100) - 20) / 115, 78 - 5.75 - (78 - 11.5) * vpar("Resonance", 0) / 1.25, 5, 1.5, col);
}
/* Auto Filter: 20 Hz .. 20 kHz, -23 .. 23 dB over x 135 .. 584 at the set cutoff (its modulation is not drawn); the
 * handle a disc at Frequency and Resonance. Low, high and band pass and notch as two-pole sections (the PRD circuit's
 * low and high pass as its ladder); Morph crossfades LP -> BP -> HP -> Notch -> LP; DJ a low pass below the middle of
 * Filter Morph and a high pass above it; Notch+LP both; Comb its teeth at the cutoff's multiples; Resampling the
 * sinc of the reduced rate; Vowel two formant peaks moving with Filter Morph. */
struct af2_ctx { int t; double f, g, m; struct biquad F[3]; int n; };
static double af2_mag(double f, const void *ctx) {
    const struct af2_ctx *A = ctx;
    if (A->t == 6) return sqrt(1 + A->g * A->g + 2 * A->g * cos(2 * M_PI * f / A->f)) / (1 + A->g);
    if (A->t == 7) { double v = M_PI * f / A->f; return fabs(sin(v) / v); }
    return bq_mag(A->F, A->n, f, VIS_FS);
}
static void vis_af2(uint32_t col) {
    double px[449], py[449];
    static const double pos[4] = {0, 2, 1, 3};
    int t = (int)lround(vpar("Filter Type", 0)), n = vpar("Filter Slope", 1) >= 0.5 ? 2 : 1, prd = (int)lround(vpar("Circuit", 0)) == 3;
    double fz = vpar("Frequency", 0.5), f = 20 * pow(1000, fz), res = fmin(fmax(vpar("Resonance", 0), 0), 1), r = fmin(res, 0.9) / 0.9;
    double mo = fmin(fmax(vpar("Filter Morph", 0), 0), 1);
    struct af2_ctx A = {t, f, 0.1 + 0.85 * res, mo, {{{0}}}, 0};
    struct fplot P = {135, 20, 20000, VIS_FS, -23, 23, 449, 1, 78};
    int np;
    if (prd && t < 2) {
        struct ladder L = {f, n == 2 ? 3.6 * r : 6 * r, 2 * n, t == 1};
        np = fplot_fn(&P, ladder_mag, &L, px, py);
    } else {
        switch (t) {
        case 0: case 1: case 2: case 3: for (int i = 0; i < n; i++) A.F[A.n++] = af_section(i, f, r, pos[t]); break;
        case 4: for (int i = 0; i < n; i++) A.F[A.n++] = af_section(i, f, r, 4 * mo); break;
        case 5: {   /* DJ: one knob from low pass through flat to high pass */
            double d = 2 * mo - 1, fc = d < 0 ? 20000 * pow(1000, d) : 20 * pow(1000, d);
            if (fabs(d) > 0.02) A.F[A.n++] = af_section(0, fc, r, d < 0 ? 0 : 2);
            else A.F[A.n++] = bq_make(1, 0, 0, 1, 0, 0);
            break;
        }
        case 8: A.F[A.n++] = af_section(0, f, r, 3); A.F[A.n++] = af_section(1, f * 2, 0, 0); break;   /* Notch+LP */
        case 9: {   /* Vowel: two formants, from "a" to "u" over Filter Morph, shifted with the cutoff */
            double k = f / 1000, f1 = (700 - 400 * mo) * k, f2 = (1200 + 900 * (mo < 0.5 ? mo : 1 - mo)) * k;
            A.F[A.n++] = bq_design(BQ_PEAK, fmax(f1, 30), 2 + 8 * r, 18, VIS_FS);
            A.F[A.n++] = bq_design(BQ_PEAK, fmax(f2, 40), 2 + 8 * r, 14, VIS_FS);
            A.F[A.n++] = bq_design(BQ_LP, fmin(f2 * 2, 20000), M_SQRT1_2, 0, VIS_FS);
            break;
        }
        default: break;   /* Comb, Resampling: af2_mag */
        }
        np = fplot_fn(&P, af2_mag, &A, px, py);
    }
    vpoly(px, py, np, 1.5, col);
    vdisc(135 + 5.75 + (449 - 11.5) * fz, 78 - 5.75 - (78 - 11.5) * res, 5.75, col);
}

/* ---- Hybrid Reverb: its EQ across x 14 .. 947, -12 .. 12 dB over 20 Hz .. 20 kHz: the low band a Butterworth high
 * pass of its Slope's order (6 .. 96 dB per octave) or a low shelf, two peaks (Q 0.1 .. 4), the high band the same as
 * a low pass or a high shelf; a disc of radius 10 per band at its Freq (x) and Gain or Slope (y), the pair the Band
 * switch shows filled with a black number, the others black with the number in colour. The signal's spectrum under
 * it and the impulse response of the other banks are Live's image. ---- */
static void vis_hybrid(uint32_t col) {
    enum { N = 1024 };
    static double px[N], py[N];
    static const int order[10] = {1, 2, 3, 4, 6, 8, 10, 12, 14, 16};   /* the Slope choices, 6 dB per octave each */
    struct biquad F[20];
    int nf = 0;
#define HZ(name) (20 * pow(1000, vpar(name, 0.5)))
#define GDB(name) (24 * vpar(name, 0.5) - 12)
#define ORD(name, d) order[(int)fmin(fmax(lround(vpar(name, d)), 0), 9)]
    if (vpar("EQ Lo Type", 0) < 0.5) nf += bq_butterworth(F + nf, 1, ORD("EQ Lo Slope", 1), HZ("EQ Lo Freq"), VIS_FS);
    else F[nf++] = bq_design(BQ_LSHELF, HZ("EQ Lo Freq"), M_SQRT1_2, GDB("EQ Lo Gain"), VIS_FS);
    F[nf++] = bq_design(BQ_PEAK, HZ("EQ Peak 1 Freq"), 0.1 + 3.9 * vpar("EQ Peak 1 Q", 0.156), GDB("EQ Peak 1 Gain"), VIS_FS);
    F[nf++] = bq_design(BQ_PEAK, HZ("EQ Peak 2 Freq"), 0.1 + 3.9 * vpar("EQ Peak 2 Q", 0.156), GDB("EQ Peak 2 Gain"), VIS_FS);
    if (vpar("EQ Hi Type", 1) < 0.5) nf += bq_butterworth(F + nf, 0, ORD("EQ Hi Slope", 4), HZ("EQ Hi Freq"), VIS_FS);
    else F[nf++] = bq_design(BQ_HSHELF, HZ("EQ Hi Freq"), M_SQRT1_2, GDB("EQ Hi Gain"), VIS_FS);
#undef ORD
#undef GDB
#undef HZ
    double left = 14, right = 947;
    struct fplot P = {left, 20, 20000, VIS_FS, -12, 12, (int)(right - left), 1, 77};
    uint32_t c = vpar("EQ On", 1) >= 0.5 ? col : 0x5D5D5D;
    vpoly(px, py, fplot_pts(&P, F, nf, px, py), 1.5, c);
    static const char *const fq[4] = {"EQ Lo Freq", "EQ Peak 1 Freq", "EQ Peak 2 Freq", "EQ Hi Freq"};
    double v[4] = {vpar("EQ Lo Type", 0) < 0.5 ? vpar("EQ Lo Slope", 1) / 9 : vpar("EQ Lo Gain", 0.5), vpar("EQ Peak 1 Gain", 0.5),
                   vpar("EQ Peak 2 Gain", 0.5), vpar("EQ Hi Type", 1) < 0.5 ? vpar("EQ Hi Slope", 4) / 9 : vpar("EQ Hi Gain", 0.5)};
    int outer = vpar("Band", 0) < 0.5;   /* the pair the Band switch shows: 1 & 4 or 2 & 3 */
    const struct font *fn = vfont();
    for (int b = 0; b < 4; b++) {
        double x = left + 10 + (right - left - 20) * vpar(fq[b], 0.5), y = 10 + (78 - 20) * (1 - v[b]);
        int fill = (b == 0 || b == 3) == outer;
        char t[2] = {(char)('1' + b), 0};
        vdisc(x, y, 10, fill ? c : PG_BG);
        text(fn, (int)lround(vx(x)) - text_width(fn, t) / 2, (int)lround(vy(y)) - fn->height / 2, t, fill ? 0x000000 : c);
    }
}

/* ---- Roar: its shaper (Main bank over x 135 .. 463, Shaper bank over 256 .. 584), its filter (Shaper bank, 619 ..
 * 947) and its modulation sources (Mod Sources bank, 135 .. 584). The Shaper bank shows the stage its Stage Select
 * chooser picks; a stage or part switched off draws grey.
 * Shaper: the transfer curve for an input -1.5 .. 1.5 times the drive (up to 30 dB by Amount), -1.5 .. 1.5 over
 * the height; Bias a dashed line at its input. Filter: the type's response over 20 Hz .. 20 kHz, -30 .. 15 dB.
 * Sources: the LFO (one cycle whatever the rate, at 0.9 of the height: sine, triangle with Morph moving its peak,
 * square, ramp up and down; Morph bends the phase of the others; Smooth rounds it with a one-pole), the envelope
 * (attack, hold, release in proportion to their times) and the noise (a smoothed random line). The LFO's playhead
 * is Live's image (live_white). ---- */
static int roar_stage(void) { return !strcmp(pg_bank_name(), "Shaper") ? (int)lround(vpar("Stage Select", 0)) + 1 : 1; }
static double roar_par(const char *fmt, int k, double d) { char n[32]; snprintf(n, sizeof n, fmt, k); return vpar(n, d); }
static double roar_num(const char *fmt, int k) { char n[32]; snprintf(n, sizeof n, fmt, k); return vdisp_num(n); }
static double roar_curve(int t, double x, double a) {
    double c = fmin(fmax(x, -1), 1), ax = fabs(x), sg = x < 0 ? -1 : 1;
    switch (t) {
    case 0: return sin(M_PI / 2 * c);                                   /* Soft Sine */
    case 1: return c;                                                   /* Digital */
    case 2: { double L = pow(2, 1 + 5 * (1 - a)); return round(c * L) / L; }   /* Bit Crush: 64 levels down to 2 */
    case 3: return 0.8 * x / pow(1 + pow(ax / 0.8, 4), 0.25);           /* Diode: a hard knee at 0.8 */
    case 4: return x >= 0 ? tanh(x) : tanh(1.6 * x) / 1.25;            /* Tube: asymmetric */
    case 5: return x > 0 ? tanh(x) : 0;                                 /* Half Rect */
    case 6: return tanh(ax);                                            /* Full Rect */
    case 7: return ax <= 1 ? 1.5 * x - 0.5 * x * x * x : sg * (1 - 0.2 * sin(M_PI * (ax - 1)));   /* Poly */
    case 8: {   /* Fractal: four sines, each 5 x the rate of the last, weighted 0.8 Amount ^ i */
        double k = 0.8 * a, y = 0, norm = 0, w = 1, r = 1;
        for (int i = 0; i < 4; i++, w *= k, r *= 5) { y += w * sin(M_PI / 2 * c * r); norm += w; }
        return y / norm;
    }
    case 9: { double v = x / 4 + 0.25; return 4 * fabs(v - round(v)) - 1; }   /* Tri Fold */
    case 10: return fmin(fmax(c + 0.5 * a * rnd_value(17, (uint32_t)lround((x + 2) * 200)), -1), 1);   /* Noise */
    default: return fmin(fmax(c + 0.4 * a * rnd_value(19, (uint32_t)floor((x + 2) * 6)), -1), 1);    /* Shards */
    }
}
static void roar_shaper(double x0, uint32_t col) {
    enum { W = 328, N = 2 * W };
    double px[N], py[N];
    int k = roar_stage(), t = (int)lround(roar_par("Shaper %d Type", k, 0));
    double a = roar_par("Shaper %d Amt", k, 0), g = t == 2 || t == 8 ? 1 : pow(10, 30 * a / 20);   /* Bit Crush and Fractal: Amount shapes, not drives */
    uint32_t c = roar_par("Stage %d On", k, 1) >= 0.5 && roar_par("Shaper %d On", k, 1) >= 0.5 ? col : 0x5D5D5D;
    double B = 2 * roar_par("Shaper %d Bias", k, 0.5) - 1, bx = x0 + W * (B + 1.5) / 3;
    for (int i = 0; i < 6; i++) {   /* the bias: a dashed line */
        double dx[2] = {bx, bx}, dy[2] = {-3.5 + i * 15.6, 3.5 + i * 15.6};
        vpoly(dx, dy, 2, 1.0, c);
    }
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1), y = roar_curve(t, g * (3 * u - 1.5), a);
        px[i] = x0 + W * u; py[i] = fmin(fmax(78 * (1 - (y + 1.5) / 3), -2), 80);
    }
    vpoly(px, py, N, 1.5, c);
}
struct roar_flt { int t; double f0, g; struct biquad F; };
static double roar_mag(double f, const void *ctx) {
    const struct roar_flt *R = ctx;
    if (R->t == 6) return sqrt(1 + R->g * R->g + 2 * R->g * cos(2 * M_PI * f / R->f0)) / (1 + R->g);   /* Comb */
    if (R->t == 7) { double v = M_PI * f / R->f0; return fabs(sin(v) / v); }                          /* Resampling */
    return bq_mag(&R->F, 1, f, VIS_FS);
}
static void roar_filter(double x0, uint32_t col) {
    enum { W = 328 };
    double px[W], py[W];
    int k = roar_stage(), t = (int)lround(roar_par("Flt %d Type", k, 0));
    uint32_t c = roar_par("Stage %d On", k, 1) >= 0.5 && roar_par("Flt %d On", k, 1) >= 0.5 ? col : 0x5D5D5D;
    double f0 = fmax(roar_num("Flt %d Freq", k), 20), q = 0.5 + 2 * roar_par("Flt %d Res", k, 0.1), mo = roar_par("Flt %d Morph", k, 0);
    struct roar_flt R = {t, f0, 0.1 + 0.9 * roar_par("Flt %d Res", k, 0.1), {{0}, {0}}};
    struct fplot P = {x0, 20, 20000, VIS_FS, -30, 15, W, 1, 78};
    switch (t) {
    case 1: R.F = bq_analog(0, 1 / q, 0, q, f0, VIS_FS); break;   /* BP */
    case 2: R.F = bq_analog(1, 0, 0, q, f0, VIS_FS); break;       /* HP */
    case 3: R.F = bq_analog(1, 0, 1, q, f0, VIS_FS); break;       /* Notch */
    case 4: R.F = bq_design(BQ_PEAK, f0, q, roar_num("Flt %d Peak", k), VIS_FS); break;
    case 5: {   /* Morph: LP, BP, HP, Notch, LP over 0 .. 1 */
        double pos = 4 * fmin(fmax(mo, 0), 1), notch = fmax(0, 1 - fabs(pos - 3)), bp = fmax(0, 1 - fabs(pos - 1));
        double lp = fmax(0, 1 - pos) + fmax(0, pos - 3) + notch, hp = fmax(0, 1 - fabs(pos - 2)) + notch;
        R.F = bq_analog(hp, bp / q, lp, q, f0, VIS_FS);
        break;
    }
    case 8: {   /* Dispersion: the all pass's phase, one turn top to bottom */
        R.F = bq_design(BQ_AP, f0, q, 0, VIS_FS);
        double prev = 0, off = 0;
        for (int i = 0; i < W; i++) {
            double f = fplot_f(&P, i + 0.5), w = 2 * M_PI * f / VIS_FS;
            cpx z = {cos(w), -sin(w)}, z2 = cmul(z, z);
            cpx h = cdiv((cpx){R.F.b[0] + R.F.b[1] * z.re + R.F.b[2] * z2.re, R.F.b[1] * z.im + R.F.b[2] * z2.im},
                         (cpx){1 + R.F.a[1] * z.re + R.F.a[2] * z2.re, R.F.a[1] * z.im + R.F.a[2] * z2.im});
            double v = -atan2(h.im, h.re) + off;
            if (i && v < prev - M_PI) { v += 2 * M_PI; off += 2 * M_PI; }
            prev = v;
            px[i] = x0 + i + 0.5; py[i] = 2 + 74 * fmin(fmax(v / (2 * M_PI), 0), 1);
        }
        vpoly(px, py, W, 1.5, c);
        return;
    }
    default: if (t != 6 && t != 7) R.F = bq_analog(0, 0, 1, q, f0, VIS_FS); break;   /* LP */
    }
    vpoly(px, py, fplot_fn(&P, roar_mag, &R, px, py), 1.5, c);
}
static void roar_env(uint32_t col) {
    double at = fmax(vdisp_num("Env Attack"), 0.1), rl = fmax(vdisp_num("Env Release"), 0.1), hold = vpar("Env Hold On", 1) >= 0.5;
    double la = log(1 + at), lr = log(1 + rl), lh = hold ? 0.3 * (la + lr) : 0, sc = 449 / (la + lr + lh);
    double xa = 135 + la * sc, xh = xa + lh * sc, px[66], py[66];
    int n = 0;
    px[n] = 135; py[n++] = 73;
    px[n] = xa; py[n++] = 5;
    if (hold) { px[n] = xh; py[n++] = 5; }
    for (int i = 1; i <= 60; i++) { double u = i / 60.0; px[n] = xh + (584 - xh) * u; py[n++] = 73 - 68 * exp(-5 * u) * (1 - u); }
    vpoly(px, py, n, 1.5, col);
}
static void roar_noise(uint32_t col) {
    enum { N = 449 };
    double px[N], py[N], st = 0, sm = vdisp_num("Noise Smooth") / 100;
    int kind = (int)lround(vpar("Noise Type", 0));
    for (int i = 0; i < N; i++) {
        double y = lfo_random(kind == 0 ? 2 : kind == 3 ? 1 : 0, 23 + kind, 8.0 * i / N);
        st = i && sm > 1e-6 ? st + (y - st) * (1 - exp(-7.0 / (sm * N))) : y;
        px[i] = 135 + 449.0 * i / (N - 1); py[i] = 39 - 38.25 * 0.9 * st;
    }
    vpoly(px, py, N, 1.5, col);
}
static void roar_lfo(uint32_t col) {
    enum { N = 449 };
    double px[N], py[N];
    char n[32];
    int k = (int)lround(vpar("Source", 0)) + 1;
#define RP(fmt, d) (snprintf(n, sizeof n, fmt, k), vpar(n, d))
    int wave = (int)lround(RP("LFO %d Wave", 1));
    double m = 2 * RP("LFO %d Morph", 0.5) - 1;
    snprintf(n, sizeof n, "LFO %d Smooth", k);
    double sm = vdisp_num(n) / 100, st = 0;
#undef RP
    for (int pass = 0; pass < 2; pass++)   /* the first cycle settles the smoothing */
        for (int i = 0; i < N; i++) {
            double p = (double)i / N, x = phase_bend(p, m, 3), y;
            switch (wave) {
            case 0: y = wave_sine(x); break;
            case 1: y = wave_skewtri(p + (m + 1) / 4, (m + 1) / 2); break;
            case 2: y = wave_square(x); break;
            case 3: y = x; break;
            default: y = 1 - x; break;
            }
            st = sm > 1e-6 ? st + (y - st) * (1 - exp(-7.0 / (sm * N))) : y;
            if (pass) { px[i] = 135 + 449.0 * i / (N - 1); py[i] = 39 - 38.25 * 0.9 * st; }
        }
    vpoly(px, py, N, 1.5, col);
}
static int vis_roar_can(void) {
    const char *b = pg_bank_name();
    return !strcmp(b, "Mod Sources") || !strcmp(b, "Main") || !strcmp(b, "Shaper");
}
static void vis_roar(uint32_t col) {
    const char *b = pg_bank_name();
    int src = (int)lround(vpar("Source", 0));
    if (!strcmp(b, "Mod Sources")) { if (src < 2) roar_lfo(col); else if (src == 2) roar_env(col); else roar_noise(col); }
    else if (!strcmp(b, "Main")) roar_shaper(135, col);
    else { roar_shaper(256, col); roar_filter(619, col); }
}

/* ---- dynamics (Gate, Glue Compressor, Multiband Dynamics): the transfer curve, input -60 .. 0 dB left to right
 * over x0 .. x1, output -60 .. 0 dB bottom to top; the unity line dim behind it, the thresholds as dashed lines ---- */
static double dyn_x(double x0, double x1, double db) { return x0 + (x1 - x0) * (fmin(fmax(db, -60), 0) + 60) / 60; }
static double dyn_y(double db) { return 2 + 74 * (1 - (fmin(fmax(db, -62), 2) + 60) / 60); }
static void dyn_dash(double x, uint32_t c) {
    for (int i = 0; i < 6; i++) { double dx[2] = {x, x}, dy[2] = {-3.5 + i * 15.6, 3.5 + i * 15.6}; vpoly(dx, dy, 2, 1.0, c); }
}
static void dyn_draw(double x0, double x1, double (*out)(double in), uint32_t col) {
    enum { N = 240 };
    double px[N], py[N], ux[2] = {x0, x1}, uy[2] = {dyn_y(-60), dyn_y(0)};
    vpoly(ux, uy, 2, 1.0, vfade(col, 0.3));
    for (int i = 0; i < N; i++) { double in = -60 + 60.0 * i / (N - 1); px[i] = dyn_x(x0, x1, in); py[i] = dyn_y(out(in)); }
    vpoly(px, py, N, 1.5, col);
}
/* Gate: below Threshold the signal falls by Floor; Flip passes what lies below instead; Return (hysteresis) the
 * dimmer dashed line, where the open gate closes again. Over x 14 .. 342 (the columns of Threshold .. LookAhead). */
static double gate_out(double in) {
    double th = vdisp_num("Threshold"), fl = vdisp_num("Floor"), flip = vpar("FlipMode", 0) >= 0.5;
    return (in >= th) != flip ? in : in + fl;
}
static void vis_gate(uint32_t col) {
    if (strcmp(pg_bank_name(), "Gate")) return;
    dyn_dash(dyn_x(14, 342, vdisp_num("Threshold") - vdisp_num("Return")), vfade(col, 0.4));
    dyn_dash(dyn_x(14, 342, vdisp_num("Threshold")), col);
    dyn_draw(14, 342, gate_out, col);
}
static int vis_gate_can(void) { return !strcmp(pg_bank_name(), "Gate"); }
/* Glue Compressor: above Threshold the level rises by 1 / Ratio (a soft knee of 6 dB), the reduction at most Range,
 * then Makeup; Dry/Wet mixes the dry signal back in. Over x 14 .. 342. */
static double glue_out(double in) {
    double th = vdisp_num("Threshold"), r = fmax(atof(vdisp("Ratio")), 1), range = fabs(vdisp_num("Range"));
    double mk = vdisp_num("Makeup"), wet = vpar("Dry/Wet", 1), over = in - th, gr;
    gr = over <= -3 ? 0 : over >= 3 ? over * (1 - 1 / r) : (1 - 1 / r) * (over + 3) * (over + 3) / 12;
    gr = fmin(gr, range > 0 ? range : 70);
    double w = pow(10, (in - gr + mk) / 20), d = pow(10, in / 20), o = wet * w + (1 - wet) * d;
    return 20 * log10(fmax(o, 1e-6));
}
static void vis_glue(uint32_t col) {
    dyn_dash(dyn_x(14, 342, vdisp_num("Threshold")), col);
    dyn_draw(14, 342, glue_out, col);
}
static int vis_glue_can(void) { return !strcmp(pg_bank_name(), "Compression"); }
/* Multiband Dynamics: the Main bank shows the three bands on 20 Hz .. 20 kHz split at the crossovers (x 14 .. 342), the
 * selected band filled, a band switched off grey; a band's own bank its transfer curve (x 135 .. 584): Input Gain, then
 * below its Below Threshold the level falls or rises by its Below Ratio, above its Above Threshold by its Above Ratio
 * (the ratios are output to input: 1 : 0.5 halves the dB above the threshold), then Output Gain. */
static const char *const mbd_band[3] = {"Low", "Mid", "High"};
static int mbd_cur = 0;
static double mbd_num(const char *what, int b) { char n[48]; snprintf(n, sizeof n, "%s (%s)", what, mbd_band[b]); return vdisp_num(n); }
static double mbd_ratio(const char *what, int b) {
    char n[48]; snprintf(n, sizeof n, "%s (%s)", what, mbd_band[b]);
    const char *d = vdisp(n), *c = strchr(d, ':');
    if (!c) return 1;
    return strstr(c, "inf") ? (strchr(c, '-') ? 1e3 : 0) : atof(c + 1);
}
static double mbd_out(double in) {
    int b = mbd_cur;
    double x = in + mbd_num("Input Gain", b), ta = mbd_num("Above Threshold", b), tb = mbd_num("Below Threshold", b);
    if (x > ta) x = ta + (x - ta) * mbd_ratio("Above Ratio", b);
    else if (x < tb) x = tb - (tb - x) * mbd_ratio("Below Ratio", b);
    return x + mbd_num("Output Gain", b);
}
static void vis_mbd(uint32_t col) {
    const char *bank = pg_bank_name();
    for (int b = 0; b < 3; b++)
        if (strstr(bank, mbd_band[b])) {
            mbd_cur = b;
            dyn_dash(dyn_x(135, 584, mbd_num("Below Threshold", b)), vfade(col, 0.5));
            dyn_dash(dyn_x(135, 584, mbd_num("Above Threshold", b)), col);
            dyn_draw(135, 584, mbd_out, col);
            return;
        }
    double xo[4] = {14, 0, 0, 342};
    xo[1] = 14 + 328 * log(fmax(vdisp_num("Low-Mid Crossover"), 20) / 20) / log(1000.0);
    xo[2] = 14 + 328 * log(fmax(vdisp_num("Mid-High Crossover"), 20) / 20) / log(1000.0);
    int sel = (int)lround(vpar("Band Select", 0));
    const struct font *fn = vfont();
    for (int b = 0; b < 3; b++) {
        char n[32]; snprintf(n, sizeof n, "Band Activator (%s)", mbd_band[b]);
        uint32_t c = vpar(n, 1) >= 0.5 ? col : 0x5D5D5D;
        double l = xo[b] + 2, r = xo[b + 1] - 2;
        if (r <= l) continue;
        if (b == sel) vfill(l, 10, r, 68, vfade(c, 0.35));
        double bx[5] = {l, r, r, l, l}, by[5] = {10, 10, 68, 68, 10};
        vpoly(bx, by, 5, 1.5, c);
        const char *t = mbd_band[b];
        int tw = text_width(fn, t);
        if (vx(r) - vx(l) > tw + 4) text(fn, (int)lround(vx((l + r) / 2)) - tw / 2, (int)lround(vy(39)) - fn->height / 2, t, c);
    }
}
static int vis_mbd_can(void) { return strcmp(pg_bank_name(), "Sidechain") != 0; }

/* ---- Erosion: the band it adds its modulation to, a bell at Frequency, Filter Width wide, its height Amount, over
 * 20 Hz .. 20 kHz across x 377 .. 705; noise (Noise Blend) spreads it, a sine keeps it narrow ---- */
static double ero_mag(double f, const void *ctx) {
    const double *p = ctx;   /* centre, width in octaves, height */
    double o = log2(f / p[0]) / p[1];
    return p[2] * exp(-o * o * 2);
}
static void vis_erosion(uint32_t col) {
    double px[328], py[328], p[3];
    p[0] = fmax(vdisp_num("Frequency"), 20);
    p[1] = 0.3 + 1.2 * fmin(fmax(atof(vdisp("Filter Width")), 0.1), 10) / 10 * (0.5 + vpar("Noise Blend", 0.5));
    p[2] = 0.1 + 0.9 * vpar("Amount", 0.2);
    struct fplot P = {377, 20, 20000, VIS_FS, 0, 1, 328, 0, 76};
    vpoly(px, py, fplot_fn(&P, ero_mag, p, px, py), 1.5, col);
}

/* ---- Drum Sampler: its amplitude envelope over x 135 .. 463, attack, hold and decay in proportion to their times
 * (a held note's sustain in Gate mode), and above it the part of the sample it plays (Start, Length) ---- */
static void vis_drumcell(uint32_t col) {
    double a = lfo_secs(vdisp("Attack")), h = lfo_secs(vdisp("Hold")), d = lfo_secs(vdisp("Decay"));
    int gate = vpar("Env Mode", 0) >= 0.5;
    double la = log(1 + 1000 * a), lh = log(1 + 1000 * h), ld = log(1 + 1000 * d), sc = 300 / fmax(la + lh + ld, 1e-6);
    double xa = 140 + la * sc, xh = xa + lh * sc, px[70], py[70];
    int n = 0;
    px[n] = 140; py[n++] = 74;
    px[n] = xa; py[n++] = 20;
    px[n] = xh; py[n++] = 20;
    for (int i = 1; i <= 60; i++) {
        double u = i / 60.0;
        px[n] = xh + (458 - xh) * u; py[n++] = gate ? 20 + 54 * (u > 0.85 ? (u - 0.85) / 0.15 : 0) : 74 - 54 * exp(-4 * u) * (1 - u);
    }
    vpoly(px, py, n, 1.5, col);
    double s = vpar("Start", 0), l = vpar("Length", 1), bx[2] = {140 + 318 * s, 140 + 318 * fmin(s + l * (1 - s), 1)}, by[2] = {8, 8};
    double tx[2] = {140, 458};
    vpoly(tx, by, 2, 1.0, vfade(col, 0.3));
    vpoly(bx, by, 2, 3.0, col);
}

/* ---- Auto Shift: the scale it pulls the pitch to as a one-octave keyboard (Root and Scale; grey while the Quantizer
 * is off), on the Main bank over x 256 .. 705, on the Quantizer bank over 377 .. 584; the LFO bank its LFO (wave,
 * delay and attack) over 14 .. 463; the Vibrato bank the vibrato fading in over 14 .. 342 ---- */
static int ash_scale(int pc) {   /* 1: pitch class pc (0 = the root) is in the scale */
    static const struct { const char *name; unsigned mask; } sc[] = {
        {"Major", 0xAB5}, {"Minor", 0x5AD}, {"Dorian", 0x6AD}, {"Mixolydian", 0x6B5}, {"Lydian", 0xAD5}, {"Phrygian", 0x5AB},
        {"Locrian", 0x56B}, {"Harmonic Minor", 0x9AD}, {"Melodic Minor", 0xAAD}, {"Major Pentatonic", 0x295},
        {"Minor Pentatonic", 0x4A9}, {"Minor Blues", 0x4E9}, {"Whole Tone", 0x555}, {"Chromatic", 0xFFF}};
    const char *d = vdisp("Scale");
    for (unsigned i = 0; i < sizeof sc / sizeof sc[0]; i++) if (!strcmp(d, sc[i].name)) return sc[i].mask >> pc & 1;
    return 1;
}
static void ash_keys(double x0, double x1, uint32_t col) {
    static const int white[7] = {0, 2, 4, 5, 7, 9, 11}, black[5] = {1, 3, 6, 8, 10};
    static const double bpos[5] = {1, 2, 4, 5, 6};   /* black keys at these white-key boundaries */
    int root = (int)lround(vpar("Root", 0)) % 12;
    uint32_t c = vpar("Quantizer On", 1) >= 0.5 ? col : 0x5D5D5D, dim = vfade(c, 0.25);
    double w = (x1 - x0) / 7;
    for (int i = 0; i < 7; i++) {
        double l = x0 + i * w + 1.5, r = l + w - 3;
        int in = ash_scale((white[i] - root + 12) % 12);
        vfill(l, 4, r, 74, in ? c : dim);
    }
    for (int i = 0; i < 5; i++) {
        double cx = x0 + bpos[i] * w, l = cx - w * 0.3, r = cx + w * 0.3;
        int in = ash_scale((black[i] - root + 12) % 12);
        vfill(l - 2, 4, r + 2, 47, 0x000000);   /* the black keys a shade darker than the white ones */
        vfill(l, 4, r, 45, in ? vfade(c, 0.6) : vfade(c, 0.15));
    }
}
static void ash_lfo(uint32_t col) {
    enum { N = 449 };
    double px[N], py[N];
    const char *w = vdisp("LFO Wave");
    double hz = vpar("LFO Sync", 0) >= 0.5 ? 2 / lfo_note_beats(vdisp("LFO Synced")) : fmax(vdisp_num("LFO Freq"), 0.01);
    double secs = 4.0, dl = lfo_secs(vdisp("LFO Delay")), at = lfo_secs(vdisp("LFO Attack"));
    for (int i = 0; i < N; i++) {
        double t = secs * i / (N - 1), ph = (t - dl) * hz, y = 0;
        if (t >= dl) {
            y = strstr(w, "Sine") ? wave_sine(ph) : strstr(w, "Square") ? wave_square(ph) : strstr(w, "Saw Down") ? -wave_saw(ph)
              : strstr(w, "Saw") ? wave_saw(ph) : strstr(w, "Random") ? lfo_random(0, 29, ph) : wave_tri(ph);
            if (at > 0) y *= fmin((t - dl) / at, 1);
        }
        px[i] = 14 + 449.0 * i / (N - 1); py[i] = 39 - 34 * y;
    }
    vpoly(px, py, N, 1.5, col);
}
static void ash_vibrato(uint32_t col) {
    enum { N = 328 };
    double px[N], py[N], hz = fmax(vdisp_num("Vibrato Rate"), 0.1), fade = lfo_secs(vdisp("Vibrato Fade-In"));
    double amt = fmin(fabs(vdisp_num("Vibrato Amt")) / 100, 1);
    for (int i = 0; i < N; i++) {
        double t = 2.0 * i / (N - 1), y = wave_sine(t * hz) * (0.1 + 0.9 * amt) * (fade > 0 ? fmin(t / fade, 1) : 1);
        px[i] = 14 + 328.0 * i / (N - 1); py[i] = 39 - 34 * y;
    }
    vpoly(px, py, N, 1.5, col);
}
static void vis_autoshift(uint32_t col) {
    const char *b = pg_bank_name();
    if (!strcmp(b, "Main")) ash_keys(256, 705, col);
    else if (!strcmp(b, "Quantizer")) ash_keys(377, 584, col);
    else if (!strcmp(b, "LFO")) ash_lfo(col);
    else ash_vibrato(col);
}

/* ---- Simpler's waveform: the sample's waveform with its beat grid (warped), the selected slice behind it, the loop,
 * the slices, the start and end flags, the one-shot fades and the focused position, from the Push2 model's Simpler
 * view (XW) and lrhelper's peaks of the sample file (signed min / max per block). Push has no image of it: its
 * display draws it. The widget spans x 10 .. 943 of the frame and rows 1 .. 77: flags and grid from the top, the
 * waveform from 13 px lower; loop, one-shot line, slices and the focus line from 6 px under the top. In a taller frame
 * the waveform and those regions grow; the bands of fixed size (the flags' heads, the ruler) keep their size at the
 * page's scale. The playhead (a real-time channel) is not drawn. ---- */
#define SW_X0 10.0
#define SW_X1 943.0
static struct { double top, body, bot, loop, k; } sw;   /* y in frame units; k: one fixed-size pixel in y at the page's scale */
static void sw_frame(void) {
    sw.k = fmin(vr.sx, vr.sy) / vr.sy;
    sw.top = sw.k; sw.bot = 78 - sw.k; sw.body = sw.top + 13 * sw.k; sw.loop = sw.top + 6 * sw.k;
}
static int vis_simpler_can(void) { return xwave.valid && !strcmp(xwave.view, "waveform") && !xwave.multi; }
static uint32_t sw_grey(int v) {   /* a grey level over black, over the page instead (a screen blend) */
    int bg = PG_BG & 255, o = bg + v * (255 - bg) / 255;
    return (uint32_t)(o << 16 | o << 8 | o);
}
static double sw_rel(double t) { double d = xwave.vis1 - xwave.vis0; return d > 0 ? (t - xwave.vis0) / d : 0; }
static double sw_x(double t) { return SW_X0 + sw_rel(t) * (SW_X1 - SW_X0); }
static double sw_dx(double t) { double d = xwave.vis1 - xwave.vis0; return d > 0 ? t / d * (SW_X1 - SW_X0) : 0; }
static double sw_samples(double t) {   /* a position in the sample's frames: through the warp markers when warped */
    if (!xwave.warping) return t;
    int n = xwave.nmarks;
    if (n < 2) {   /* the visible region in both units */
        double d = xwave.vis1 - xwave.vis0;
        return d > 0 ? xwave.vis_s0 + (t - xwave.vis0) * (xwave.vis_s1 - xwave.vis_s0) / d : xwave.vis_s0;
    }
    int k = 0;
    while (k + 2 < n && t > xwave.mbeat[k + 1]) k++;   /* the segment around t; the end ones carry on beyond */
    double b0 = xwave.mbeat[k], b1 = xwave.mbeat[k + 1];
    double sec = b1 > b0 ? xwave.msec[k] + (t - b0) * (xwave.msec[k + 1] - xwave.msec[k]) / (b1 - b0) : xwave.msec[k];
    return sec * xwave.rate;
}
static int sw_touched(const char *name) {   /* a parameter of the bank held (on the screen or by its Q-Link) */
    for (int c = 0; c < PG_COLS; c++)
        if (xpar[c].valid && !strcmp(xpar[c].name, name) &&
            (c == pg_touch_col || (pg_qlink_touch && c >= qbank * 4 && c < qbank * 4 + 4 && (pg_qlink_touch >> (c - qbank * 4) & 1)))) return 1;
    return 0;
}
static const struct xpar *sw_par(const char *name) {
    for (int c = 0; c < PG_COLS; c++) if (xpar[c].valid && !strcmp(xpar[c].name, name)) return &xpar[c];
    return NULL;
}
/* the beat grid of a warped sample (4/4): alternate shading of tiles of bars, lines at the finest power-of-two note
 * value at least 10 px apart (bars brighter), a 14 px ruler on top with notches and "bar.beat.sixteenth" labels at
 * least 40 px apart */
static double sw_pow_above(double min, double base, double k) { return base * pow(k, ceil(log(min / base) / log(k))); }   /* base k^n >= min */
static double sw_grid_step(double want, double bar, double min, double next) {   /* want, if lines that far apart are wide enough */
    if (want >= min) return want;
    double thin = next >= min ? next : sw_pow_above(min, next, 2);
    if (fmod(bar, thin) == 0) return thin;
    return sw_pow_above(fmax(bar, min), bar, 2);
}
static int sw_on_tile(double t, double tile) { double k = floor(t / (2 * tile)); return t - k * 2 * tile > 0 && t - k * 2 * tile < tile; }
static uint32_t sw_line_grey(double t, double tile, double bar) {   /* bar lines 30, finer ones 20, plus a tile's 15 */
    return sw_grey((sw_on_tile(t, tile) ? 15 : 0) + (fmod(t, bar) == 0 ? 30 : 20));
}
static void sw_grid(void) {
    double span = xwave.vis1 - xwave.vis0, W = SW_X1 - SW_X0, bar = 4, ruler = 14 * sw.k;
    if (span <= 0) return;
    double beats_per_px = span / W;
    double tile = 1 >= 150 * beats_per_px ? 1 : sw_pow_above(fmax(bar, 150 * beats_per_px), bar, 4);   /* tiles at least 150 px */
    for (double t = floor(xwave.vis0 / (2 * tile)) * 2 * tile; t <= xwave.vis1; t += 2 * tile)   /* the tiles, under the ruler */
        vfill(fmax(sw_x(t), SW_X0), sw.top + ruler, fmin(sw_x(t + tile), SW_X1), sw.bot, sw_grey(15));
    double g = sw_grid_step(1, bar, 10 * beats_per_px, 2);   /* the grid's quarter notes, 10 px apart at least */
    for (double t = floor(xwave.vis0 / g) * g; t <= xwave.vis1; t += g)
        vfill(sw_x(t), sw.top + ruler, sw_x(t) + 1, sw.bot, sw_line_grey(t, tile, bar));
    double val = 1 >= 40 * beats_per_px ? 1 : sw_pow_above(fmax(bar, 40 * beats_per_px), bar, 2);   /* ruler values, 40 px apart */
    double rg = sw_grid_step(0.125, bar, 10 * beats_per_px, 0.25);
    const struct font *f = vfont();
    for (double t = floor(xwave.vis0 / rg) * rg; t <= xwave.vis1; t += rg)   /* notches at the labelled positions */
        if (fmod(t, val) == 0) vfill(sw_x(t), sw.top, sw_x(t) + 1, sw.top + ruler, sw_line_grey(t, tile, bar));
    for (double t = floor(xwave.vis0 / val) * val; t <= xwave.vis1; t += val) {
        char label[32];   /* bar.beat.sixteenth, from bar 1 (negative positions count back from bar 0) */
        double origin = 0, bar0 = 1;
        if (t < 0) { bar0 = floor(t / bar); origin = bar * bar0; }
        double from = t - origin, in_bar = fmod(from, bar), in_beat = fmod(in_bar, 1);
        int bars = (int)floor(from / bar), beats = (int)floor(in_bar), six = (int)floor(in_beat / 0.25);
        int n = snprintf(label, sizeof label, "%d", (int)(bar0 + bars));
        if (beats > 0 || six > 0) n += snprintf(label + n, sizeof label - (size_t)n, ".%d", beats + 1);
        if (six > 0) snprintf(label + n, sizeof label - (size_t)n, ".%d", six + 1);
        int lx = (int)lround(vx(sw_x(t) + 2)), ly = (int)lround(vy(sw.top + 7 * sw.k)) - f->ascent;
        if (vx(sw_x(t) + 2) + text_width(f, label) < vx(SW_X1)) text(f, lx, ly, label, sw_grey(0x2e));
    }
}
static void sw_waveform(uint32_t col) {
    wave_shown(xwave.fid);
    const struct m_wave *wv = wave_find(xwave.fid);
    double span = xwave.vis1 - xwave.vis0;
    if (!wv || span <= 0 || xwave.block < 1) return;
    const int8_t *pk = (const int8_t *)wv->peaks;
    long np = (long)(wv->n / 2);
    if (np < 1) return;
    double fake = fmax(xwave.active_start + (xwave.end_marker - xwave.start_marker) * xwave.length, xwave.active_end);
    double a0 = sw_rel(xwave.active_start), a1 = sw_rel(xwave.active_end), a2 = sw_rel(fake);
    double scale = pow(xwave.gain / 0.4, 3), yc = (sw.body + sw.bot) / 2, half = (sw.bot - sw.body) / 2;
    int px0 = (int)floor(vx(SW_X0)), px1 = (int)ceil(vx(SW_X1));
    for (int px = px0; px < px1; px++) {
        if (px < clx0 || px >= clx1) continue;
        double l0 = fmax((px - vr.x) / vr.sx, SW_X0), l1 = fmin((px + 1 - vr.x) / vr.sx, SW_X1);
        if (l1 <= l0) continue;
        double t0 = xwave.vis0 + (l0 - SW_X0) / (SW_X1 - SW_X0) * span, t1 = xwave.vis0 + (l1 - SW_X0) / (SW_X1 - SW_X0) * span;
        double s0 = sw_samples(t0), s1 = sw_samples(t1);
        if (s1 < s0) { double tmp = s0; s0 = s1; s1 = tmp; }
        if (s1 < 0 || s0 >= xwave.frames) continue;   /* outside the sample */
        /* the column's lowest and highest sample: the blocks inside it, and the line between block centres at its edges */
        double i0 = fmin(fmax(s0 / xwave.block - 0.5, 0), (double)(np - 1)), i1 = fmin(fmax(s1 / xwave.block - 0.5, 0), (double)(np - 1));
        double lo = 1e9, hi = -1e9;
        for (int e = 0; e < 2; e++) {
            double i = e ? i1 : i0; long k = (long)floor(i); double f = i - k;
            long k1 = k + 1 < np ? k + 1 : k;
            double vlo = pk[2 * k] + (pk[2 * k1] - pk[2 * k]) * f, vhi = pk[2 * k + 1] + (pk[2 * k1 + 1] - pk[2 * k + 1]) * f;
            lo = fmin(lo, vlo); hi = fmax(hi, vhi);
        }
        for (long k = (long)ceil(i0); k <= (long)floor(i1); k++) { lo = fmin(lo, pk[2 * k]); hi = fmax(hi, pk[2 * k + 1]); }
        double yt = yc - hi / 127 * scale * half, yb = yc - lo / 127 * scale * half;
        yt = fmax(yt, sw.body); yb = fmin(yb, sw.bot);
        if (yb - yt < sw.k) {   /* silence: a line one pixel high */
            double m = fmin(fmax((yt + yb) / 2, sw.body + sw.k / 2), sw.bot - sw.k / 2); yt = m - sw.k / 2; yb = m + sw.k / 2;
        }
        double r = ((l0 + l1) / 2 - SW_X0) / (SW_X1 - SW_X0);
        uint32_t c = r < a0 || r >= a2 ? sw_grey(0x2d) : r < a1 ? col : 0x5D5D5D;   /* outside / inside / past the played region */
        double cover = (l1 - l0) * vr.sx, Y0 = vy(yt), Y1 = vy(yb);
        for (int py = (int)floor(Y0); py < (int)ceil(Y1); py++) {
            if (py < cly0 || py >= cly1) continue;
            double a = (fmin(py + 1, Y1) - fmax(py, Y0)) * cover;
            if (a > 0) canvas[py][px] = a >= 1 ? c : blend(canvas[py][px], c, (int)(a * 255));
        }
        mark(px, (int)floor(Y0), px + 1, (int)ceil(Y1));
    }
}
static void sw_loop(uint32_t col) {   /* the loop over the waveform, its crossfade as ramps */
    double f = xwave.warping ? 0 : sw_dx(xwave.loop_fade), x1 = sw_x(xwave.loop_end), x0 = sw_x(xwave.loop_start) - f;
    double lum = (0.2126 * (col >> 16 & 255) + 0.7152 * (col >> 8 & 255) + 0.0722 * (col & 255)) / 255;
    double op = 0.3 + (0.25 - 0.3) * lum, fo = op / 2, y0 = sw.loop, y1 = sw.bot;
    if (x1 - f > x0 + f) vfill_path((double[]){x0 + f, x1 - f, x1 - f, x0 + f}, (double[]){y0, y0, y1, y1}, 4, col, op);
    if (f > 0) {
        vfill_path((double[]){x0 + f, x0, x0 + f}, (double[]){y1, y1, y0}, 3, col, fo);   /* start: lower right half */
        vfill_path((double[]){x1, x1 - f, x1}, (double[]){y0, y0, y1}, 3, col, fo);       /* end: upper right half */
        vfill_path((double[]){x1 - f, x1, x1 - f}, (double[]){y1, y1, y0}, 3, col, op);   /* and lower left half */
    }
}
static double sw_slice_px(double t) { return SW_X0 + lround(sw_rel(t) * (SW_X1 - SW_X0)); }   /* slices on whole pixels */
static void sw_slices(uint32_t col) {   /* a line per slice; runs of slices closer than 3 px become one hatched block */
    int n = xwave.nslices;
    double y0 = sw.loop, y1 = sw.bot;
    static double pos[XW_SLICES]; static char shown[XW_SLICES];
    for (int i = 0; i < n; i++) { pos[i] = sw_slice_px(xwave.slices[i]); shown[i] = 1; }
    int start = -1; double left = 0, right = 0;
    for (int i = 0; i < n; i++) {
        if (i < n - 1) {
            if (start < 0) {
                if (pos[i + 1] - pos[i] <= 3) { start = i; left = floor((pos[start] - SW_X0) / 2) * 2 + SW_X0; }
                continue;
            }
            right = ceil((pos[i] - SW_X0) / 2) * 2 + SW_X0;
            if (pos[i + 1] - right < 3) continue;
        } else {
            if (start < 0) continue;
            right = ceil((pos[i] - SW_X0) / 2) * 2 + SW_X0;
        }
        for (int k = start; k <= i; k++) shown[k] = 0;   /* the block: black, every other pixel in colour */
        vfill(left, y0, right + 1, y1, PG_BG);
        for (double x = left + 1; x <= right; x += 2) vfill(x, y0, x + 1, y1, col);
        start = -1;
    }
    for (int i = 0; i < n; i++)
        if (shown[i]) { vfill(pos[i] - 1, y0, pos[i] + 2, y1, PG_BG); vfill(pos[i], y0, pos[i] + 1, y1, col); }
    double sel = sw_slice_px(xwave.sel_slice);
    vfill(sel, y0, sel + 1, y1, 0xFFFFFF);
}
static double sw_slice_end(void) {   /* where the selected slice ends: the next slice, or the end marker */
    for (int i = 0; i < xwave.nslices; i++)
        if (xwave.slices[i] == xwave.sel_slice) return i == xwave.nslices - 1 ? xwave.end_marker : xwave.slices[i + 1];
    return 0;
}
/* a marker flag: a pennant 10 px wide and 10 high on a 2 px pole down to the bottom, in a black outline; the end
 * marker's points the other way */
static void sw_flag(double pos, int forward, uint32_t col) {
    static const double ox[] = {0, 2, 10, 2.5, 2.5, 0}, oy[] = {0, 0, 5, 10, 82, 82};   /* the outline */
    static const double ix[] = {1, 2, 8, 1.5, 1.5, 1}, iy[] = {1, 1, 5, 9, 81, 81};      /* the flag in colour */
    double x0 = forward ? lround(pos - 1) : lround(pos + 2), sx = forward ? 1 : -1, px[6], py[6];
    for (int i = 0; i < 6; i++) { px[i] = x0 + sx * ox[i]; py[i] = oy[i] > 80 ? 78 : sw.top + oy[i] * sw.k; }
    vfill_path(px, py, 6, PG_BG, 1);
    for (int i = 0; i < 6; i++) { px[i] = x0 + sx * ix[i]; py[i] = iy[i] > 80 ? 78 : sw.top + iy[i] * sw.k; }
    vfill_path(px, py, 6, col, 1);
}
static void sw_oneshot(uint32_t col) {   /* the one-shot region's fades: a line over it, 1 px on a 3 px black edge */
    double L = lround(sw_rel(xwave.start_marker) * (SW_X1 - SW_X0)), Wd = lround(sw_rel(xwave.end_marker) * (SW_X1 - SW_X0)) - L;
    double fi = lround(sw_dx(xwave.fade_in)), fo = lround(sw_dx(xwave.fade_out)), H = sw.bot - sw.loop, top = sw.loop;
    double cx = fmax(0, L), cw = fmin(SW_X1 - SW_X0, L + Wd) - cx;
    if (cw <= 0) return;
    double lc = fmin(0, L), rc = lc + Wd - 1, fin = lc + fmin(fi, rc), fout = lc + fmax(Wd - fo - 1, fin);
    double px[4], py[4]; int n = 0;
    px[n] = lc + 0.5; py[n++] = H;
    px[n] = fin + 0.5; py[n++] = 1.5 * sw.k;
    if (fout > fin) { px[n] = fout + 0.5; py[n++] = 1.5 * sw.k; }
    px[n] = rc + 0.5; py[n++] = H;
    for (int i = 0; i < n; i++) { px[i] += SW_X0 + cx; py[i] += top; }
    int c0 = clx0, c1 = cly0, c2 = clx1, c3 = cly1;   /* the region's part in view */
    int k0 = (int)floor(vx(SW_X0 + cx)), k1 = (int)ceil(vx(SW_X0 + cx + cw));
    clip_set(k0 > c0 ? k0 : c0, c1, k1 < c2 ? k1 : c2, c3);
    vpoly(px, py, n, 3, PG_BG);
    vpoly(px, py, n, 1, sw_touched("Fade In") || sw_touched("Fade Out") ? 0xFFFFFF : col);
    clip_set(c0, c1, c2, c3);
}
static void vis_simpler(uint32_t col) {
    sw_frame();
    int c0 = clx0, c1 = cly0, c2 = clx1, c3 = cly1;   /* every part clips to the widget */
    int k0 = (int)floor(vx(SW_X0)), k1 = (int)ceil(vx(SW_X1));
    int r0 = (int)floor(vy(sw.top)), r1 = (int)ceil(vy(sw.bot));
    clip_set(k0 > c0 ? k0 : c0, r0 > c1 ? r0 : c1, k1 < c2 ? k1 : c2, r1 < c3 ? r1 : c3);
    if (xwave.warping) sw_grid();
    int slicing = xwave.mode == 2, classic = xwave.mode == 0, oneshot = xwave.mode == 1;
    if (slicing) {   /* the selected slice behind the waveform */
        double a = sw_x(xwave.sel_slice), b = sw_x(sw_slice_end());
        if (b > a) vfill_path((double[]){a, b, b, a}, (double[]){sw.body, sw.body, sw.bot, sw.bot}, 4, sw_grey(0x22), 0.9);
    }
    sw_waveform(col);
    if (classic && xwave.loop_on != 0) sw_loop(col);
    if (slicing) sw_slices(col);
    int focus = xwave.show_focus;
    sw_flag(sw_x(xwave.start_marker), 1, (focus && !strcmp(xwave.focus, "start_marker")) || sw_touched("Start") ? 0xFFFFFF : col);
    sw_flag(sw_x(xwave.end_marker) - 1, 0, (focus && !strcmp(xwave.focus, "end_marker")) || sw_touched("End") ? 0xFFFFFF : col);
    const struct xpar *fi = sw_par("Fade In"), *fo = sw_par("Fade Out");
    if (oneshot && fi && fo && (strcmp(fi->disp, "0.0") || strcmp(fo->disp, "0.0"))) sw_oneshot(col);
    if (focus && !strcmp(xwave.focus, "position")) {   /* the focused position: a white line */
        double x = sw_x(xwave.focus_pos);
        vfill(x, sw.loop, x + 1, sw.bot, 0xFFFFFF);
    }
    clip_set(c0, c1, c2, c3);
}

/* ---- renderers (one per device class and bank kind) ---- */
typedef void (*vis_fn)(uint32_t col);
typedef int (*vis_can_fn)(void);   /* NULL: every state; else 0 where the renderer does not model the state (Live's image shows) */
struct vis_entry { const char *cls; const char *bank; vis_fn fn; vis_can_fn can;
                   int verified;    /* compared with Live's image and shown on the page; until then
                                     * the page shows Live's image and the renderer only draws in the tests */
                   int own;         /* own: Live's image keeps nothing under the graphic (else its dim pixels, a spectrum) */
                   double live_y;   /* > 0: from this row down Live's image shows as it is (a live meter) */
                   int live_white;     /* Live's white and grey pixels over the graphic (a playhead) */
                   unsigned shrink; };   /* a graphic with no image of Live's (one Push lacks, or one Push's display draws
                                          * itself): it shows without Live's image, the columns of this mask showing their
                                          * values small under it, as Push does under its graphics */
static const struct vis_entry vis_table[] = {
    {"Eq8", NULL, vis_eq8, NULL, 1},
    {"AutoFilter2", NULL, vis_af2, NULL, 1},
    {"ChannelEq", NULL, vis_ceq, NULL, 1},
    {"Operator", NULL, vis_op, vis_op_can, 1},
    {"Drift", NULL, vis_drift, vis_drift_can, 1},
    {"Drift", "LFO", vis_driftlfo, NULL, 1, 1, 0, 0, 0x0F},     /* the bank's name in Push 3's banks */
    {"Drift", "LFOs", vis_driftlfo, NULL, 1, 1, 0, 0, 0x0F},    /* ... and in Push 2's */
    {"InstrumentVector", NULL, vis_wt, vis_wt_can, 1},
    {"InstrumentMeld", NULL, vis_meld_any, vis_meld_can, 1, 1},
    {"Chorus2", NULL, vis_chorus, NULL, 1, 1},
    {"Shifter", NULL, vis_shifter, vis_shifter_can, 1, 1},
    {"Echo", NULL, vis_echo, vis_echo_can, 1, 1},
    {"Delay", "Main", vis_delay, NULL, 1, 1},
    {"Hybrid", "EQ", vis_hybrid, NULL, 1},
    {"AutoFilter", NULL, vis_af1, NULL, 1},
    {"AutoPan2", NULL, vis_autopan, vis_autopan_can, 1, 1, 63},
    {"Roar", "Mod Sources", vis_roar, vis_roar_can, 1, 1, 0, 1},
    {"Roar", NULL, vis_roar, vis_roar_can, 1},
    {"Saturator", NULL, vis_sat, NULL, 1},
    {"OriginalSimpler", NULL, vis_simpler, vis_simpler_can, 1, 1, 0, 0, 0xFF},   /* waveform banks; Envelopes / Filter: Live's image */
    {"Gate", "Gate", vis_gate, vis_gate_can, 1, 1, 0, 0, 0x07},
    {"GlueCompressor", "Compression", vis_glue, vis_glue_can, 1, 1, 0, 0, 0x07},
    {"MultibandDynamics", "Main", vis_mbd, vis_mbd_can, 1, 1, 0, 0, 0x07},
    {"MultibandDynamics", NULL, vis_mbd, vis_mbd_can, 1, 1, 0, 0, 0x1E},   /* the band banks */
    {"Erosion2", NULL, vis_erosion, NULL, 1, 1, 0, 0, 0x18},
    {"DrumCell", "Main", vis_drumcell, NULL, 1, 1, 0, 0, 0x0E},
    {"AutoShift", "Main", vis_autoshift, NULL, 1, 1, 0, 0, 0x3C},
    {"AutoShift", "Quantizer", vis_autoshift, NULL, 1, 1, 0, 0, 0x18},
    {"AutoShift", "LFO", vis_autoshift, NULL, 1, 1, 0, 0, 0x0F},
    {"AutoShift", "Vibrato", vis_autoshift, NULL, 1, 1, 0, 0, 0x07},
    {NULL, NULL, NULL, NULL, 0},
};

static int vis_test_mode;   /* the host's visshot: every renderer, verified or not */
static const struct vis_entry *vis_entry_find(void) {
    for (int i = 0; vis_table[i].cls; i++)   /* without Live's channel the engine shows no graphic on this bank */
        if ((xvis_channel[0] || vis_test_mode || vis_table[i].shrink) && !strcmp(vis_table[i].cls, xdev.cls) &&
            (!vis_table[i].bank || !strcmp(vis_table[i].bank, pg_bank_name())) &&
            (vis_table[i].verified || vis_test_mode) && (!vis_table[i].can || vis_table[i].can())) return &vis_table[i];
    return NULL;
}
static vis_fn vis_find(void) { const struct vis_entry *e = vis_entry_find(); return e ? e->fn : NULL; }
static int pg_shrunk(int c) {   /* a column showing its value small: under Live's graphic, or under one of ours */
    const struct vis_entry *e;
    return xshrink[c] || (!xvis_channel[0] && (e = vis_entry_find()) && (e->shrink >> c & 1));
}
static int pg_has_visual(void) { return vis_find() != NULL; }
/* draw the device's graphic into the rectangle; Live's 953 x 78 is scaled to it (x and y separately) */
static void vis_draw_in(int x, int y, int w, int h, uint32_t col) {
    vis_fn fn = vis_find();
    if (!fn) return;
    vr.x = x; vr.y = y; vr.sx = w / 953.0; vr.sy = h / 78.0;
    int c0 = clx0, c1 = cly0, c2 = clx1, c3 = cly1;   /* inside Live's frame, as its image is (curves that leave it) */
    clip_set(x > c0 ? x : c0, y > c1 ? y : c1, x + w < c2 ? x + w : c2, y + h < c3 ? y + h : c3);
    fn(col);
    clip_set(c0, c1, c2, c3);
}
/* ---- Live's own image (sent by lrhelper): every device's graphic and its animation, where no native renderer exists.
 * Packets: 'V' 1 | channel hash u32 | frame u16 | w u16 | h u16 | first pixel u32 | pixels u32 | runs (rgb565 u16,
 * count u8): what Live's image adds above the background (a screen blend), so black is exactly the background.
 * Shown only while its channel is the page's (the hash of the XV channel). ---- */
#define LIMG_MAX (1024 * 128)
static struct { uint32_t hash; int w, h, valid; uint16_t px[LIMG_MAX]; } limg;
static int vis_dirty;   /* a new image arrived: redraw the graphic only */
static uint32_t limg_fnv(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
static int limg_rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t limg_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void vis_packet(const uint8_t *b, int n) {
    if (n < 20 || b[1] != 1) return;
    uint32_t hash = limg_rd32(b + 2), first = limg_rd32(b + 12), count = limg_rd32(b + 16);
    int w = limg_rd16(b + 8), h = limg_rd16(b + 10);
    if (w <= 0 || h <= 0 || (long)w * h > LIMG_MAX || first > (uint32_t)(w * h) || count > (uint32_t)(w * h) - first) return;
    if (hash != limg.hash || w != limg.w || h != limg.h) {   /* another image: start clean */
        limg.hash = hash; limg.w = w; limg.h = h; limg.valid = 0;
        memset(limg.px, 0, sizeof limg.px[0] * (size_t)(w * h));
    }
    uint32_t i = first, end = first + count;
    for (int k = 20; k + 3 <= n && i < end; k += 3) {
        uint16_t v = (uint16_t)limg_rd16(b + k);
        for (int c = b[k + 2]; c > 0 && i < end; c--) limg.px[i++] = v;
    }
    limg.valid = 1; limg_stale = 0; vis_dirty = 1;
}
static int limg_current(void) { return limg.valid && !limg_stale && xvis_channel[0] && limg.hash == limg_fnv(xvis_channel); }
/* Live's colours lifted like ours (pg_lift), with its background staying the page background */
static uint8_t limg_lut[256]; static double limg_lut_gamma = -1;
static void limg_lut_build(void) {
    if (limg_lut_gamma == gamma_now) return;
    const int bg = PG_BG & 255;
    double lb = 255 * pow(bg / 255.0, gamma_now); lb += bg * (255 - lb) / 255;
    for (int x = 0; x < 256; x++) {
        double l = 255 * pow(x / 255.0, gamma_now); l += bg * (255 - l) / 255;
        int v = x <= bg ? x : (int)lround(bg + (l - lb) * (255 - bg) / (255 - lb));
        limg_lut[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    limg_lut_gamma = gamma_now;
}
/* bilinear, to dw x dh. dim_only: only what Live draws dimly (the live spectrum of the signal under a native graphic's
 * curve): pixels brighter than half the image's brightest (its curve, labels, discs) and their neighbours (their
 * anti-aliased edges) count as background */
static int limg_level(uint16_t p) { int r = (p >> 11 & 31) * 255 / 31, g = (p >> 5 & 63) * 255 / 63, b = (p & 31) * 255 / 31; return r > g ? (r > b ? r : b) : (g > b ? g : b); }
static void limg_white(int x0, int y0, int dw, int dh);
static void limg_draw(int x0, int y0, int dw, int dh, int dim_only) {
    if (dim_only == 2) { limg_white(x0, y0, dw, dh); return; }
    limg_lut_build();
    int sw = limg.w, sh = limg.h;
    static uint8_t drop[LIMG_MAX];   /* dim_only: Live's line art (bright pixels and the anti-aliased edge around them) */
    if (dim_only) {
        int peak = 0;
        for (int i = 0; i < sw * sh; i++) { int l = limg_level(limg.px[i]); if (l > peak) peak = l; }
        memset(drop, 0, (size_t)(sw * sh));
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x++) {
                if (limg_level(limg.px[y * sw + x]) <= peak / 2) continue;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int yy = y + dy, xx = x + dx;
                        if (yy >= 0 && yy < sh && xx >= 0 && xx < sw) drop[yy * sw + xx] = 1;
                    }
            }
    }
    for (int y = 0; y < dh; y++) {
        int yy = y0 + y;
        if (yy < cly0 || yy >= cly1) continue;
        double fy = (y + 0.5) * sh / dh - 0.5; if (fy < 0) fy = 0;
        int sy = (int)fy; double ty = fy - sy; if (sy >= sh - 1) { sy = sh - 1; ty = 0; }
        int sy1 = sy + 1 < sh ? sy + 1 : sy;
        for (int x = 0; x < dw; x++) {
            int xx = x0 + x;
            if (xx < clx0 || xx >= clx1) continue;
            double fx = (x + 0.5) * sw / dw - 0.5; if (fx < 0) fx = 0;
            int sx = (int)fx; double tx = fx - sx; if (sx >= sw - 1) { sx = sw - 1; tx = 0; }
            int sx1 = sx + 1 < sw ? sx + 1 : sx;
            uint16_t p00 = limg.px[sy * sw + sx], p01 = limg.px[sy * sw + sx1], p10 = limg.px[sy1 * sw + sx], p11 = limg.px[sy1 * sw + sx1];
            if (dim_only) {
                if (drop[sy * sw + sx]) p00 = 0;
                if (drop[sy * sw + sx1]) p01 = 0;
                if (drop[sy1 * sw + sx]) p10 = 0;
                if (drop[sy1 * sw + sx1]) p11 = 0;
            }
            uint32_t out = 0;
            for (int ch = 0; ch < 3; ch++) {
                int sh5 = ch == 0 ? 11 : ch == 1 ? 5 : 0, mask = ch == 1 ? 63 : 31, mul = ch == 1 ? 255 : 255;
                double a = (p00 >> sh5 & mask), b2 = (p01 >> sh5 & mask), c = (p10 >> sh5 & mask), d = (p11 >> sh5 & mask);
                double v = (a * (1 - tx) + b2 * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty;
                int iv = (int)lround(v * mul / mask) + (PG_BG >> (16 - 8 * ch) & 255);   /* the background added back */
                out |= (uint32_t)limg_lut[iv > 255 ? 255 : iv] << (16 - 8 * ch);
            }
            canvas[yy][xx] = out;
        }
    }
    mark(x0, y0, x0 + dw, y0 + dh);
}
/* only Live's white and grey pixels (a playhead dot), over what is drawn: each as white at its level's opacity */
static void limg_white(int x0, int y0, int dw, int dh) {
    limg_lut_build();
    int sw = limg.w, sh = limg.h;
    for (int y = 0; y < dh; y++) {
        int yy = y0 + y;
        if (yy < cly0 || yy >= cly1) continue;
        double fy = (y + 0.5) * sh / dh - 0.5; if (fy < 0) fy = 0;
        int sy = (int)fy; double ty = fy - sy; if (sy >= sh - 1) { sy = sh - 1; ty = 0; }
        for (int x = 0; x < dw; x++) {
            int xx = x0 + x;
            if (xx < clx0 || xx >= clx1) continue;
            double fx = (x + 0.5) * sw / dw - 0.5; if (fx < 0) fx = 0;
            int sx = (int)fx; double tx = fx - sx; if (sx >= sw - 1) { sx = sw - 1; tx = 0; }
            double a = 0, rgb[3] = {0, 0, 0};
            for (int k = 0; k < 4; k++) {
                int px = sx + (k & 1 && sx + 1 < sw), py = sy + (k >> 1 && sy + 1 < sh);
                double w = (k & 1 ? tx : 1 - tx) * (k >> 1 ? ty : 1 - ty);
                uint16_t p = limg.px[py * sw + px];
                int r = (p >> 11 & 31) * 255 / 31, g = (p >> 5 & 63) * 255 / 63, b = (p & 31) * 255 / 31;
                int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
                if (w <= 0 || mx < 24 || mx - mn > mx / 3) continue;   /* coloured: the curve, not the dot */
                a += w * mx / 255.0; rgb[0] += w * r; rgb[1] += w * g; rgb[2] += w * b;
            }
            if (a <= 0) continue;
            uint32_t out = 0;
            for (int ch = 0; ch < 3; ch++) { int v = (int)lround(rgb[ch] / a); out |= (uint32_t)limg_lut[v > 255 ? 255 : v] << (16 - 8 * ch); }
            canvas[yy][xx] = blend(canvas[yy][xx], out, (int)(fmin(a, 1) * 255));
        }
    }
    mark(x0, y0, x0 + dw, y0 + dh);
}
/* a native graphic: Live's 953 x 78 over Push's 8 columns x 4/3, as tall as the layout's graphic frame (pgl.vy, vh)
 * (vector code: its y axis takes the height), with Live's dim layer (the signal's spectrum, which exists nowhere else)
 * under it */
static void vis_rect(int *x, int *y, int *w, int *h) { *x = pg_colx(0); *y = pgl.vy; *w = (int)(953 * 4 / 3.0); *h = pgl.vh; }
/* Live's own image: a fixed picture, at Push's frame x 4/3 (from Push's left edge, as wide as its columns allow), centred
 * in the graphic frame */
static void limg_rect(int *x, int *y, int *w, int *h) {
    *w = (int)lround(limg.w * 4 / 3.0); *h = (int)lround(limg.h * 4 / 3.0);
    *x = dvx0; *y = pgl.vy + (pgl.vh - *h) / 2;
}
/* what the graphic covers on the page: its rectangle within the columns of the banks that keep Push's columns (a
 * bank in its 2 x 2 block has none of it); 0: no graphic */
static int pg_graph_rect(int *x, int *y, int *w, int *h) {
    if (vis_find()) vis_rect(x, y, w, h);
    else if (limg_current()) limg_rect(x, y, w, h);
    else return 0;
    int x0 = *x > pgl.gx0 ? *x : pgl.gx0, x1 = *x + *w < pgl.gx1 ? *x + *w : pgl.gx1;
    if (x1 <= x0) return 0;
    *x = x0; *w = x1 - x0;
    return 1;
}
static void vis_under(int x, int y, int w, int h) {   /* Live's dim pixels under a native graphic */
    const struct vis_entry *e = vis_entry_find();
    if (!e || !limg_current() || limg.w != 953) return;
    if (!e->own) limg_draw(x, y, w, h, 1);
    if (e->live_y > 0) {   /* the rows Live animates (a meter): its image as it is, inside the current clip */
        int c0 = clx0, c1 = cly0, c2 = clx1, c3 = cly1, top = y + (int)lround(e->live_y * h / 78.0);
        clip_set(c0, top > c1 ? top : c1, c2, c3);
        limg_draw(x, y, w, h, 0);
        clip_set(c0, c1, c2, c3);
    }
}
static void vis_over(int x, int y, int w, int h) {   /* Live's playhead over a native graphic */
    const struct vis_entry *e = vis_entry_find();
    if (e && e->live_white && limg_current() && limg.w == 953) limg_draw(x, y, w, h, 2);
}
static void pg_draw_visual(uint32_t dcol) {
    int gx, gy, gw, gh;
    if (!pg_graph_rect(&gx, &gy, &gw, &gh)) return;
    int c0 = clx0, c1 = cly0, c2 = clx1, c3 = cly1;
    clip_set(gx > c0 ? gx : c0, gy > c1 ? gy : c1, gx + gw < c2 ? gx + gw : c2, gy + gh < c3 ? gy + gh : c3);
    int x, y, w, h;
    if (vis_find()) {
        vis_rect(&x, &y, &w, &h);
        vis_under(x, y, w, h);
        vis_draw_in(x, y, w, h, dcol);
        vis_over(x, y, w, h);
    } else {
        limg_rect(&x, &y, &w, &h);
        limg_draw(x, y, w, h, 0);
    }
    clip_set(c0, c1, c2, c3);
}
/* a new image only: redraw what the graphic covers and what lies on it (the columns' text and dials, the gold frame);
 * the rectangle redrawn in *x .. (0: nothing to redraw here) */
static int pg_redraw_visual(int *x, int *y, int *w, int *h) {
    vis_dirty = 0;
    if (!pg_have || !limg_current()) return 0;
    pg_layout();
    if (!pg_graph_rect(x, y, w, h)) return 0;
    uint32_t dcol = pg_device_color();
    clip_set(*x, *y, *x + *w, *y + *h);
    fill(*x, *y, *w, *h, PG_BG);
    pg_draw_visual(dcol);
    for (int c = 0; c < PG_COLS; c++) {
        const struct pg_slot *s = &pgl.s[c];
        if (s->x < *x + *w && s->x + s->w > *x && s->y < *y + *h && s->y + s->h > *y) pg_draw_param(c, dcol);
    }
    pg_draw_frame();
    clip_reset();
    return 1;
}
