/* meters.c: track meters as Live and Push draw them: fluid (drawn with the screen's frame rate, each meter's own
 * rectangle alone), instant attack, a steady release, a peak hold, peak and RMS.
 *
 * Sources, best first:
 *   'M' packets from lrhelper: Live's own real-time meters (the frame's peak and RMS per channel, linear, ~50 a
 *       second) for the tracks the MPC asked for (mtr: live/LiveRemote/meters.py, helper/core/lrh_meters.c)
 *   ML lines from the script (mixer.py): one value per channel per script tick (~10 a second), in Live's meter
 *       scale; for tracks the real-time pool has no room for, or while the helper is not delivering
 * Both become a level in dB here; the ballistics run per drawn frame on the real elapsed time; positions on screen are
 * Live's volume scale (the fader's: 0 dB at 0.85), so a meter reads against its fader.
 *
 * A view draws a meter with mt_draw (also from its full draw) and lets mt_changed say whether its pixels moved. */

#define MT_FRESH 0.4         /* s: real-time values older than this give way to the script's */
#define MT_RELEASE 26.0      /* dB per second: how fast a level falls (attack is instant) */
#define MT_HOLD 1.5          /* s: the peak hold stays, then falls at the release */
#define MT_FLOOR -70.0       /* dB: the bottom of the scale */

static struct mtrack {
    double rt_t, ml_t;        /* when the last value of each source arrived */
    float rt_pk[2], rt_rms[2];/* real-time: the highest peak since the last frame, the latest RMS (linear) */
    float ml[2];              /* the script's, Live's scale */
    double pk[2], rms[2], hold, hold_t, clip_t;   /* shown: dB */
    int rms_on;               /* the source gives RMS (real-time only) */
} mtv[MAX_TRACKS];
static double mt_t;          /* the last ballistics step (0: none yet) */
static long mt_packets;      /* real-time packets taken (the state hook shows it) */

/* Live's volume scale: dB at 0.01 .. 0.40 (Live 12.4's own mixer_device.volume texts); above 0.40, 40 dB per unit */
static const float mt_low[40] = {-66.4f, -63.373f, -60.92f, -59.04f, -57.2f, -55.4f, -53.64f, -51.92f, -50.24f, -48.6f,
    -47.0f, -45.44f, -43.92f, -42.44f, -41.0f, -39.6f, -38.24f, -36.92f, -35.64f, -34.4f, -33.2f, -32.04f, -30.92f,
    -29.84f, -28.8f, -27.8f, -26.84f, -25.92f, -25.04f, -24.2f, -23.4f, -22.64f, -21.92f, -21.24f, -20.6f, -20.0f,
    -19.44f, -18.92f, -18.44f, -18.0f};
static double mt_pos(double db) {   /* dB -> 0..1 on Live's volume scale */
    if (db >= -18) { double p = 0.85 + db / 40; return p > 1 ? 1 : p; }
    if (db <= MT_FLOOR) return 0;
    if (db < mt_low[0]) return 0.01 * (db - MT_FLOOR) / (mt_low[0] - MT_FLOOR);
    int k = 0; while (k < 38 && mt_low[k + 1] < db) k++;
    return 0.01 * (k + 1 + (db - mt_low[k]) / (mt_low[k + 1] - mt_low[k]));
}
static double mt_db_of_pos(double p) {   /* the inverse (the script's values are positions) */
    if (p >= 0.40) return (p - 0.85) * 40;
    if (p <= 0) return MT_FLOOR;
    if (p < 0.01) return MT_FLOOR + (mt_low[0] - MT_FLOOR) * p / 0.01;
    double k = p * 100 - 1; int i = (int)k; if (i > 38) i = 38;
    return mt_low[i] + (mt_low[i + 1] - mt_low[i]) * (k - i);
}
static double mt_db(double lin) { return lin > 3.2e-4 ? 20 * log10(lin) : MT_FLOOR; }

/* 'M' 1 | seq u16 | count u8 | 0 | count x (track u16, l peak, l rms, r peak, r rms: u16, 32768 = 0 dBFS) */
static void mt_packet(const uint8_t *b, int n) {
    if (n < 6 || b[1] != 1) return;
    int cnt = b[4];
    if (6 + cnt * 10 > n) return;
    double t = now_s();
    for (int k = 0; k < cnt; k++) {
        const uint8_t *e = b + 6 + k * 10;
        int tr = e[0] | e[1] << 8;
        if (tr >= MAX_TRACKS) continue;
        struct mtrack *m = &mtv[tr];
        if (t - m->rt_t > MT_FRESH) m->rt_pk[0] = m->rt_pk[1] = 0;
        for (int c = 0; c < 2; c++) {
            float pk = (float)(e[2 + c * 4] | e[3 + c * 4] << 8) / 32768.0f, rms = (float)(e[4 + c * 4] | e[5 + c * 4] << 8) / 32768.0f;
            if (pk > m->rt_pk[c]) m->rt_pk[c] = pk;
            m->rt_rms[c] = rms;
        }
        m->rt_t = t;
    }
    mt_packets++;
}
static void mt_script(int tr, double l, double r) {   /* an ML value (Live's scale 0..1) */
    if (tr < 0 || tr >= MAX_TRACKS) return;
    mtv[tr].ml[0] = (float)(l < 0 ? 0 : l > 1 ? 1 : l); mtv[tr].ml[1] = (float)(r < 0 ? 0 : r > 1 ? 1 : r);
    mtv[tr].ml_t = now_s();
}

/* one step of every meter's ballistics, on the time since the last (once per frame, whoever asks first) */
static void mt_step(double t) {
    if (mt_t == 0)   /* the first step: every meter at the floor (zero would be 0 dB) */
        for (int i = 0; i < MAX_TRACKS; i++) mtv[i].pk[0] = mtv[i].pk[1] = mtv[i].rms[0] = mtv[i].rms[1] = mtv[i].hold = MT_FLOOR;
    double dt = t - mt_t;
    if (dt <= 0) return;
    if (dt > 0.1) dt = 0.1;   /* after a pause: no jump to the floor */
    mt_t = t;
    double fall = MT_RELEASE * dt;
    for (int i = 0; i < song.nt && i < MAX_TRACKS; i++) {
        struct mtrack *m = &mtv[i];
        int rt = t - m->rt_t < MT_FRESH, ml = m->ml_t > 0;   /* the script's: the latest (it streams them every tick) */
        m->rms_on = rt;
        double top = MT_FLOOR;
        for (int c = 0; c < 2; c++) {
            double in = rt ? mt_db(m->rt_pk[c]) : ml ? mt_db_of_pos(m->ml[c]) : MT_FLOOR;
            if (rt && m->rt_pk[c] >= 1.0f) m->clip_t = t;
            double held = m->pk[c] - fall;
            m->pk[c] = in > held ? in : held < MT_FLOOR ? MT_FLOOR : held;
            double rin = rt ? mt_db(m->rt_rms[c]) : MT_FLOOR, rheld = m->rms[c] - fall;
            m->rms[c] = rin > rheld ? rin : rheld < MT_FLOOR ? MT_FLOOR : rheld;
            if (m->rms[c] > m->pk[c]) m->rms[c] = m->pk[c];
            if (m->pk[c] > top) top = m->pk[c];
            if (rt) m->rt_pk[c] = 0;   /* taken: the next frame's peak starts afresh */
        }
        if (top >= m->hold) { m->hold = top; m->hold_t = t; }
        else if (t - m->hold_t > MT_HOLD) { m->hold -= fall; if (m->hold < top) m->hold = top; }
    }
}

/* ---- drawing: two 5 px channels 2 px apart, the hold line across both (12 x (bot - top + 2) px from x, top - 1) ---- */
#define MT_W 12
#define MT_TRACK_BG 0x2A2C2A
struct mtpx { short pk[2], rms[2], hold, red; };
static void mt_pixels(int tr, int len, struct mtpx *p) {
    const struct mtrack *m = &mtv[tr];
    for (int c = 0; c < 2; c++) {
        p->pk[c] = (short)lround(len * mt_pos(m->pk[c]));
        p->rms[c] = m->rms_on ? (short)lround(len * mt_pos(m->rms[c])) : p->pk[c];
    }
    p->hold = m->hold > MT_FLOOR + 0.5 ? (short)lround(len * mt_pos(m->hold)) : -1;
    p->red = m->hold >= 0 || (m->clip_t > 0 && now_s() - m->clip_t < MT_HOLD);
}
static uint32_t mt_shade(uint32_t c, int pct) {   /* the peak part above the RMS: the colour, darker */
    return ((((c >> 16) & 255) * pct / 100) << 16) | ((((c >> 8) & 255) * pct / 100) << 8) | ((c & 255) * pct / 100);
}
static void mt_channel(int x, int top, int bot, int pk, int rms, uint32_t dim) {
    int len = bot - top, yz = bot - (int)(len * 0.85), yy = bot - (int)(len * 0.75);   /* 0 dB, -4 dB */
    fill(x, top, 5, len - pk, MT_TRACK_BG);
    /* green below -4 dB, yellow to 0 dB, red above; the part between RMS and peak darker (Live's peak / RMS look) */
    int y0 = bot - pk, yr = bot - rms;
    struct { int a, b; uint32_t c; } seg[3] = {{yy, bot, 0x4CC35A}, {yz, yy, 0xE8C547}, {top, yz, 0xE5483A}};
    for (int s = 0; s < 3; s++) {
        int a = seg[s].a > y0 ? seg[s].a : y0, b = seg[s].b;
        if (b <= a) continue;
        uint32_t full = dim ? dim : seg[s].c, part = dim ? dim : mt_shade(seg[s].c, 62);
        int split = yr < a ? a : yr > b ? b : yr;   /* rows a .. split: peak part; split .. b: RMS */
        if (split > a) fill(x, a, 5, split - a, part);
        if (b > split) fill(x, split, 5, b - split, full);
    }
}
/* the meter of track tr in its rectangle; bg: what lies between and around the channels */
static void mt_draw(int x, int top, int bot, int tr, uint32_t dim, uint32_t bg, struct mtpx *drawn) {
    struct mtpx p; mt_pixels(tr, bot - top, &p);
    fill(x, top - 1, MT_W, 1, bg); fill(x, bot, MT_W, 1, bg);
    fill(x + 5, top, 2, bot - top, bg);
    mt_channel(x, top, bot, p.pk[0], p.rms[0], dim); mt_channel(x + 7, top, bot, p.pk[1], p.rms[1], dim);
    if (p.hold >= 0) {
        int py = bot - p.hold; if (py > bot - 2) py = bot - 2; if (py < top - 1) py = top - 1;
        fill(x, py, MT_W, 2, dim ? dim : p.red ? 0xE5483A : 0xBDBDBD);
    }
    if (drawn) {
        *drawn = p;
        if (x < clx0 || x + MT_W > clx1 || top - 1 < cly0 || bot + 1 > cly1) drawn->pk[0] = -1;   /* clipped: not all drawn */
    }
}
static int mt_changed(int tr, int len, const struct mtpx *drawn) {
    struct mtpx p; mt_pixels(tr, len, &p);
    return memcmp(&p, drawn, sizeof p) != 0;
}
