/* maxpanel.c: a Max for Live device's own panel on the device page (included by lrmpc.c after devview.c).
 *
 * The LiveRemote script (live/LiveRemote/maxpanel.py) reads the device's .amxd and lrhelper packages its
 * presentation as a display list plus pictures (helper/core/lrh_maxpanel.c: panel.lrp). Here:
 *   XM <device id> <state> <key> <w> <h>   the device on the page has a panel (state ready) with this package key;
 *                                          other states (none, wait, locked, nofile, bad): Ableton's banks
 *   XMB <slot> <index> <min> <max> <q> <items>   panel parameter slot -> the device's parameter index (values: XA)
 *   XPI <k> x 8                            the device parameter of each bank column (the gold frame)
 * The package comes from the cache (/data/liveremote/cache/<key>.lrp, least recently used dropped beyond 64 MB) or
 * else from lrhelper over the waveform path: 'P' packets with id = key, asked for with "mxget <key> <offset>" (the
 * first missing chunk) until it is whole; then it is checked (crc32), stored and shown.
 *
 * The panel replaces the bank columns between the device list and the track list: Live's device face, scaled
 * uniformly to fit that frame and centred (taller layouts give it more height). The Q-Links keep turning Ableton's
 * banks; the controls they reach carry the gold frame. Touch: drag a dial / slider / number, tap a button, a tab,
 * a menu (next entry; drag for more), through the page's own commands (xp / xpd / xpt with @<index>). Controls
 * without a parameter in Live (ubutton hotspots, hidden parameters) and things Max draws at run time (jsui, scopes,
 * meters) are drawn as they are saved, and do nothing. */
#include <dirent.h>
#include <sys/stat.h>
#include <utime.h>
#include "font_light8.h"
#include "font_light16.h"
#include "font_light24.h"
#include "font_light30.h"

#ifndef MP_CACHE_DIR
#define MP_CACHE_DIR "/data/liveremote/cache"
#endif
#define MP_CACHE_MAX (64 << 20)
#define MP_MAX_PKG (24 << 20)
#define MP_CHUNK 1200
#define MP_MAXW 768
#define MP_MAXP 512
#define MP_MAXI 96

enum { MPK_RECT, MPK_TEXT, MPK_IMG, MPK_DIAL, MPK_NUM, MPK_SLIDER, MPK_BTN, MPK_TAB, MPK_MENU, MPK_LINE, MPK_EMPTY, MPK_HOT };
enum { MPB_TEXT, MPB_TOGGLE, MPB_X, MPB_CIRCLE };
struct mp_w {
    int kind;
    float x, y, w, h, cx, cy, cw, ch;   /* device px; clip (a bpatcher's box) */
    int p;                              /* parameter slot, -1 none */
    float v0;                           /* the saved value (0 .. 1) when Live has no parameter for it */
    uint32_t bg, bg2, bgon, fg, fgon, bd, arc, trk, nd, arc0, trk0, tri, col, pnl;   /* rrggbbaa, alpha 0: none */
    float fs, r, bw, ang, alpha;
    int j, st, mode, o, gain, shn, shv, rows, dir, shape, img, pm, fr;
    char *t, *ton, *name, *items;       /* into the package's text (items: \x1f between) */
};
struct mp_img { int w, h; float s, ox, oy; const uint8_t *px;   /* premultiplied RGBA, s px per device px */
                int sw, sh; double ss; uint32_t *spx; };        /* scaled for the panel as last drawn (ARGB, premult) */
struct mp_par { float min, max, init; int type; char *enumv; };
static struct {
    char dev[24], state[12], key[12];
    float dw, dh; uint32_t bg;
    /* the package shown */
    char loaded[12]; uint8_t *pkg; size_t pkg_n; char *text;
    struct mp_w w[MP_MAXW]; int nw;
    struct mp_img im[MP_MAXI]; int nim;
    struct mp_par par[MP_MAXP]; int npar;
    struct { int idx; double min, max; int q; char items[512]; } bind[MP_MAXP];
    int xpi[8];
    /* a package on its way */
    char fkey[12]; uint8_t *fbuf; uint32_t ftotal, fgot; uint8_t *fchunks; double frx, freq;
    int off;                            /* the page shows the banks although a panel is there (action row) */
    /* layout as last drawn */
    double sx, ox, oy; int px0, py0, px1, py1;
    int touch, touch_y0, touch_x0, touch_acc, touch_moved, touch_down_idx;
} mp = {.xpi = {-1, -1, -1, -1, -1, -1, -1, -1}, .touch = -1};

static uint32_t mp_crc_table[256];
static uint32_t mp_crc32(const uint8_t *p, size_t n) {
    if (!mp_crc_table[1])
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; mp_crc_table[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = mp_crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---- the cache on the MPC ---- */
static const char *mp_cache_dir(void) { const char *d = getenv("LR_CACHE_DIR"); return d && *d ? d : MP_CACHE_DIR; }
static int mp_key_ok(const char *k) {
    if (strlen(k) != 8) return 0;
    for (int i = 0; i < 8; i++) if (!((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f'))) return 0;
    return 1;
}
static void mp_cache_trim(void) {   /* least recently used first, down to MP_CACHE_MAX */
    DIR *d = opendir(mp_cache_dir());
    if (!d) return;
    struct { char name[32]; time_t t; off_t n; } e[256]; int ne = 0; off_t total = 0;
    struct dirent *de;
    while ((de = readdir(d)) && ne < 256) {
        size_t l = strlen(de->d_name);
        if (l != 12 || strcmp(de->d_name + 8, ".lrp")) continue;
        char p[600]; struct stat st; snprintf(p, sizeof p, "%s/%s", mp_cache_dir(), de->d_name);
        if (stat(p, &st)) continue;
        snprintf(e[ne].name, sizeof e[ne].name, "%s", de->d_name); e[ne].t = st.st_mtime; e[ne].n = st.st_size; total += st.st_size; ne++;
    }
    closedir(d);
    while (total > MP_CACHE_MAX && ne > 0) {
        int old = 0;
        for (int i = 1; i < ne; i++) if (e[i].t < e[old].t) old = i;
        char p[600]; snprintf(p, sizeof p, "%s/%s", mp_cache_dir(), e[old].name);
        unlink(p); total -= e[old].n; e[old] = e[--ne];
    }
}
static void mp_cache_store(const char *key, const uint8_t *b, size_t n) {
    char dir[512], p[600], tmp[640];
    snprintf(dir, sizeof dir, "%s", mp_cache_dir());
    mkdir(dir, 0755);
    snprintf(p, sizeof p, "%s/%s.lrp", dir, key); snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(b, 1, n, f) == n;
    if (f) ok &= fclose(f) == 0;
    if (!ok || rename(tmp, p)) { unlink(tmp); fprintf(stderr, "maxpanel: cannot store %s\n", p); return; }
    mp_cache_trim();
}

/* ---- the package ---- */
static uint32_t mp_hexc(const char *s) { return (uint32_t)strtoul(s, NULL, 16); }
static void mp_unload(void) {
    for (int i = 0; i < mp.nim; i++) free(mp.im[i].spx);
    free(mp.pkg); free(mp.text);
    mp.pkg = NULL; mp.text = NULL; mp.pkg_n = 0; mp.nw = mp.nim = mp.npar = 0; mp.loaded[0] = 0;
    mp.touch = -1;
}
static int mp_valid(const uint8_t *b, size_t n) {
    if (n < 20 || memcmp(b, "LRP1", 4)) return 0;
    uint32_t total, crc; memcpy(&total, b + 4, 4); memcpy(&crc, b + 8, 4);
    return total == n && mp_crc32(b + 12, n - 12) == crc;
}
static void mp_parse_widget(char **f, int n) {
    if (mp.nw >= MP_MAXW || n < 6) return;
    struct mp_w *w = &mp.w[mp.nw]; memset(w, 0, sizeof *w);
    static const char *kinds[] = {"rect", "text", "img", "dial", "num", "slider", "btn", "tab", "menu", "line", "empty", "hot"};
    w->kind = -1;
    for (int k = 0; k < 12; k++) if (!strcmp(f[1], kinds[k])) w->kind = k;
    if (w->kind < 0) return;
    w->x = (float)fin(atof(f[2])); w->y = (float)fin(atof(f[3])); w->w = (float)fin(atof(f[4])); w->h = (float)fin(atof(f[5]));
    w->cx = 0; w->cy = 0; w->cw = mp.dw; w->ch = mp.dh;
    w->p = -1; w->img = -1; w->rows = 1; w->alpha = 1; w->shn = w->shv = 1; w->fs = 9.5f; w->ang = 270;
    static char empty[1];
    w->t = w->ton = w->name = w->items = empty;
    for (int i = 6; i < n; i++) {
        char *k = f[i], *v = strchr(k, '=');
        if (!v) continue;
        *v++ = 0;
        #define C(name) else if (!strcmp(k, #name)) w->name = mp_hexc(v)
        #define F(name) else if (!strcmp(k, #name)) w->name = (float)fin(atof(v))
        #define I(name) else if (!strcmp(k, #name)) w->name = atoi(v)
        #define S(name) else if (!strcmp(k, #name)) w->name = v
        if (!strcmp(k, "clip")) { float c[4] = {0}; sscanf(v, "%f,%f,%f,%f", &c[0], &c[1], &c[2], &c[3]); w->cx = c[0]; w->cy = c[1]; w->cw = c[2]; w->ch = c[3]; }
        else if (!strcmp(k, "st")) w->st = !strcmp(v, "toggle") ? MPB_TOGGLE : !strcmp(v, "x") ? MPB_X : !strcmp(v, "circle") ? MPB_CIRCLE : !strcmp(v, "text") ? MPB_TEXT : atoi(v);
        else if (!strcmp(k, "a")) w->alpha = (float)fin(atof(v));
        else if (!strcmp(k, "v")) w->v0 = (float)fin(atof(v));
        else if (!strcmp(k, "i")) w->img = atoi(v);
        C(bg); C(bg2); C(bgon); C(fg); C(fgon); C(bd); C(arc); C(trk); C(nd); C(arc0); C(trk0); C(tri); C(col); C(pnl);
        F(fs); F(r); F(bw); F(ang);
        I(j); I(mode); I(o); I(gain); I(shn); I(shv); I(rows); I(dir); I(shape); I(pm); I(fr); I(p);
        S(t); S(ton); S(name); S(items);
        #undef C
        #undef F
        #undef I
        #undef S
    }
    if (w->p >= mp.npar) w->p = -1;
    if (w->img >= mp.nim) w->img = -1;
    if (w->rows < 1) w->rows = 1;
    mp.nw++;
}
static int mp_load(const char *key, uint8_t *b, size_t n) {   /* takes b */
    mp_unload();
    if (!mp_valid(b, n)) { free(b); return -1; }
    uint32_t tn; memcpy(&tn, b + 12, 4);
    if ((size_t)tn + 20 > n) { free(b); return -1; }
    mp.pkg = b; mp.pkg_n = n;
    mp.text = malloc(tn + 1);
    if (!mp.text) { mp_unload(); return -1; }
    memcpy(mp.text, b + 16, tn); mp.text[tn] = 0;
    size_t p = 16 + tn; uint32_t ni; memcpy(&ni, b + p, 4); p += 4;
    for (uint32_t i = 0; i < ni && mp.nim < MP_MAXI; i++) {
        if (p + 20 > n) break;
        struct mp_img *im = &mp.im[mp.nim]; memset(im, 0, sizeof *im);
        uint32_t w, h; memcpy(&w, b + p, 4); memcpy(&h, b + p + 4, 4);
        memcpy(&im->s, b + p + 8, 4); memcpy(&im->ox, b + p + 12, 4); memcpy(&im->oy, b + p + 16, 4);
        p += 20;
        if ((uint64_t)w * h * 4 > n - p) break;
        im->w = (int)w; im->h = (int)h; im->px = b + p;
        if (!(im->s > 0.01f && im->s < 100)) im->s = 1;
        p += (size_t)w * h * 4; mp.nim++;
    }
    /* the text: size, par, w lines (img lines are lrhelper's) */
    for (char *l = mp.text; l && *l; ) {
        char *e = strchr(l, '\n'); if (e) *e = 0;
        char *f[64]; int k = 0;
        for (char *s = l; k < 64; ) { f[k++] = s; char *t = strchr(s, '\t'); if (!t) break; *t = 0; s = t + 1; }
        if (!strcmp(f[0], "size") && k >= 4) { mp.dw = (float)fin(atof(f[1])); mp.dh = (float)fin(atof(f[2])); mp.bg = mp_hexc(f[3]); }
        else if (!strcmp(f[0], "par") && k >= 9 && mp.npar < MP_MAXP) {
            struct mp_par *q = &mp.par[mp.npar++];
            q->type = atoi(f[4]); q->min = (float)fin(atof(f[5])); q->max = (float)fin(atof(f[6])); q->init = (float)fin(atof(f[7]));
            q->enumv = k > 9 ? f[9] : (char *)"";
        }
        else if (!strcmp(f[0], "w")) mp_parse_widget(f, k);
        l = e ? e + 1 : NULL;
    }
    if (mp.dw < 1 || mp.dh < 1) { mp_unload(); return -1; }
    snprintf(mp.loaded, sizeof mp.loaded, "%s", key);
    model_dirty = 1;
    return 0;
}
static int mp_load_cached(const char *key) {
    char p[600]; snprintf(p, sizeof p, "%s/%s.lrp", mp_cache_dir(), key);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 20 && n <= MP_MAX_PKG ? malloc((size_t)n) : NULL;
    int ok = b && fread(b, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) { free(b); unlink(p); return -1; }
    if (mp_load(key, b, (size_t)n)) { unlink(p); return -1; }   /* damaged: fetched again */
    utime(p, NULL);   /* recently used */
    return 0;
}

/* ---- the package on its way ('P' packets with id = key) ---- */
static void mp_fetch_reset(void) { free(mp.fbuf); free(mp.fchunks); mp.fbuf = mp.fchunks = NULL; mp.ftotal = mp.fgot = 0; mp.fkey[0] = 0; }
static uint32_t mp_first_missing(void) {
    if (!mp.fbuf) return 0;
    uint32_t nc = (mp.ftotal + MP_CHUNK - 1) / MP_CHUNK;
    for (uint32_t c = 0; c < nc; c++) if (!mp.fchunks[c]) return c * MP_CHUNK;
    return mp.ftotal;
}
static int mp_packet(const uint8_t *b, int n) {   /* 1: it was the package being fetched */
    if (n < 13 || !mp.fkey[0]) return 0;
    uint32_t id, total, off; memcpy(&id, b + 1, 4); memcpy(&total, b + 5, 4); memcpy(&off, b + 9, 4);
    if (id != (uint32_t)strtoul(mp.fkey, NULL, 16)) return 0;
    if (total < 20 || total > MP_MAX_PKG || off >= total || off % MP_CHUNK) return 1;
    if (mp.fbuf && mp.ftotal != total) { free(mp.fbuf); free(mp.fchunks); mp.fbuf = mp.fchunks = NULL; mp.fgot = 0; }   /* rebuilt meanwhile */
    if (!mp.fbuf) {
        mp.fbuf = malloc(total); mp.fchunks = calloc((total + MP_CHUNK - 1) / MP_CHUNK, 1);
        if (!mp.fbuf || !mp.fchunks) { free(mp.fbuf); free(mp.fchunks); mp.fbuf = mp.fchunks = NULL; return 1; }
        mp.ftotal = total; mp.fgot = 0;
    }
    uint32_t len = (uint32_t)(n - 13), c = off / MP_CHUNK;
    if (len > total - off) len = total - off;
    if (len != (total - off < MP_CHUNK ? total - off : MP_CHUNK)) return 1;   /* a chunk is whole or not at all */
    mp.frx = now_s();
    if (mp.fchunks[c]) return 1;
    memcpy(mp.fbuf + off, b + 13, len); mp.fchunks[c] = 1; mp.fgot += len;
    if (mp.fgot >= mp.ftotal) {
        char key[12]; snprintf(key, sizeof key, "%s", mp.fkey);
        uint8_t *buf = mp.fbuf; uint32_t tot = mp.ftotal;
        mp.fbuf = NULL; mp_fetch_reset();
        if (mp_valid(buf, tot)) {
            mp_cache_store(key, buf, tot);
            if (!strcmp(key, mp.key)) mp_load(key, buf, tot); else free(buf);
        } else { free(buf); fprintf(stderr, "maxpanel: %s arrived damaged, again\n", key); }
    }
    return 1;
}
/* every frame while the device page shows: the package of the page's panel, from the cache or lrhelper */
static void mp_tick(void) {
    if (strcmp(mp.state, "ready") || !mp_key_ok(mp.key) || !strcmp(mp.loaded, mp.key)) return;
    if (strcmp(mp.fkey, mp.key)) {   /* a new one: the cache, else ask */
        mp_fetch_reset();
        if (!mp_load_cached(mp.key)) return;
        snprintf(mp.fkey, sizeof mp.fkey, "%s", mp.key);
        mp.freq = 0; mp.frx = 0;
    }
    double t = now_s();
    if (t - mp.freq > 1.5 && t - mp.frx > 0.8) {   /* nothing for a while: from the first missing chunk on */
        mp.freq = t;
        live_cmd("mxget %s %u", mp.key, mp_first_missing());
    }
}
static int mp_ready(void) { return !mp.off && !strcmp(mp.state, "ready") && mp.loaded[0] && !strcmp(mp.loaded, mp.key) && !strcmp(mp.dev, xdev.id); }
static int mp_available(void) { return !strcmp(mp.state, "ready") && !strcmp(mp.dev, xdev.id); }

/* ---- lines ---- */
static void mp_line(char **f, int n) {
    if (!strcmp(f[0], "XM") && n >= 4) {
        if (strcmp(mp.dev, f[1])) { mp.off = 0; mp.touch = -1; for (int i = 0; i < MP_MAXP; i++) mp.bind[i].idx = -1; }
        pg_copy(mp.dev, sizeof mp.dev, f[1]); pg_copy(mp.state, sizeof mp.state, f[2]); pg_copy(mp.key, sizeof mp.key, f[3]);
        if (!mp_key_ok(mp.key)) mp.key[0] = 0;
        if (strcmp(mp.state, "ready") && mp.fkey[0]) mp_fetch_reset();
    } else if (!strcmp(f[0], "XMB") && n >= 6) {
        int s = atoi(f[1]); if (s < 0 || s >= MP_MAXP) return;
        mp.bind[s].idx = atoi(f[2]); mp.bind[s].min = fin(atof(f[3])); mp.bind[s].max = fin(atof(f[4])); mp.bind[s].q = atoi(f[5]);
        pg_copy(mp.bind[s].items, sizeof mp.bind[s].items, n > 6 ? f[6] : "");
        if (mp.bind[s].max <= mp.bind[s].min) mp.bind[s].max = mp.bind[s].min + 1;
    } else if (!strcmp(f[0], "XPI")) {
        for (int i = 0; i < 8; i++) mp.xpi[i] = i + 1 < n ? atoi(f[i + 1]) : -1;
    }
}

/* ---- values ---- */
static int mp_bound(const struct mp_w *w) { return w->p >= 0 && mp.bind[w->p].idx >= 0 && mp.bind[w->p].idx < xnall; }
static double mp_value(const struct mp_w *w) {   /* 0 .. 1 */
    if (mp_bound(w)) {
        double v = (xall[mp.bind[w->p].idx].value - mp.bind[w->p].min) / (mp.bind[w->p].max - mp.bind[w->p].min);
        return v < 0 ? 0 : v > 1 ? 1 : v;
    }
    return w->v0 < 0 ? 0 : w->v0 > 1 ? 1 : w->v0;
}
static int mp_item_count(const char *items) { if (!items || !*items) return 0; int n = 1; for (; *items; items++) n += *items == 0x1f; return n; }
static void mp_item(const char *items, int k, char *out, size_t n) {
    out[0] = 0;
    for (int i = 0; items && *items; i++) {
        const char *e = strchr(items, 0x1f); size_t l = e ? (size_t)(e - items) : strlen(items);
        if (i == k) { snprintf(out, n, "%.*s", (int)l, items); return; }
        if (!e) return;
        items = e + 1;
    }
}
static const char *mp_items(const struct mp_w *w) { return mp_bound(w) && mp.bind[w->p].items[0] ? mp.bind[w->p].items : w->items; }
static int mp_choice(const struct mp_w *w) {   /* the current entry of a list */
    int n = mp_item_count(mp_items(w));
    if (n <= 0) return 0;
    int k = (int)lround(mp_value(w) * (n - 1));
    return k < 0 ? 0 : k >= n ? n - 1 : k;
}
static void mp_display(const struct mp_w *w, char *out, size_t n) {   /* Live's value text */
    if (mp_bound(w)) { snprintf(out, n, "%s", xall[mp.bind[w->p].idx].disp); return; }
    if (mp_item_count(w->items)) { mp_item(w->items, mp_choice(w), out, n); return; }
    double v = w->p >= 0 ? mp.par[w->p].min + mp_value(w) * (mp.par[w->p].max - mp.par[w->p].min) : mp_value(w) * 127;
    snprintf(out, n, "%.2f", v);
}

/* ---- drawing ---- */
static int mp_X(double x) { return (int)lround(mp.ox + x * mp.sx); }
static int mp_Y(double y) { return (int)lround(mp.oy + y * mp.sx); }
static uint32_t mp_rgb(uint32_t c) { return c >> 8; }
static int mp_a(uint32_t c) { return (int)(c & 255); }
static void mp_px(int x, int y, uint32_t c, int a) {   /* one pixel, rgb c at alpha a (0..255) */
    if (x < clx0 || x >= clx1 || y < cly0 || y >= cly1 || a <= 0) return;
    canvas[y][x] = a >= 255 ? c : blend(canvas[y][x], c, a);
}
/* a rounded rectangle in device px, filled (line 0) or its outline, colour with alpha; oval: shape 1 */
static void mp_rrect(double x, double y, double w, double h, double r, uint32_t rgba, double line, int oval) {
    if (!mp_a(rgba) || w <= 0 || h <= 0) return;
    double X0 = mp.ox + x * mp.sx, Y0 = mp.oy + y * mp.sx, X1 = X0 + w * mp.sx, Y1 = Y0 + h * mp.sx;
    double R = oval ? fmin(X1 - X0, Y1 - Y0) / 2 : r * mp.sx, L = line * mp.sx;
    if (R * 2 > X1 - X0) R = (X1 - X0) / 2;
    if (R * 2 > Y1 - Y0) R = (Y1 - Y0) / 2;
    if (line > 0 && L < 1) L = 1;
    uint32_t c = mp_rgb(rgba); int ca = mp_a(rgba);
    int ix0 = (int)floor(X0), ix1 = (int)ceil(X1), iy0 = (int)floor(Y0), iy1 = (int)ceil(Y1);
    for (int py = iy0; py < iy1; py++) {
        if (py < cly0 || py >= cly1) continue;
        double cy = py + 0.5;
        for (int px = ix0; px < ix1; px++) {
            if (px < clx0 || px >= clx1) continue;
            double cx = px + 0.5;
            /* signed distance to the rounded rectangle (negative inside) */
            double qx = fabs(cx - (X0 + X1) / 2) - ((X1 - X0) / 2 - R), qy = fabs(cy - (Y0 + Y1) / 2) - ((Y1 - Y0) / 2 - R);
            double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - R;
            double a = 0.5 - d;
            if (line > 0) { double b = d + L + 0.5; if (b < a) a = b; }
            if (a <= 0) continue;
            if (a > 1) a = 1;
            mp_px(px, py, c, (int)(a * ca));
        }
    }
    mark(ix0, iy0, ix1, iy1);
}
static void mp_gradient(const struct mp_w *w) {   /* a panel's two colours along its angle (270: top to bottom) */
    double X0 = mp.ox + w->x * mp.sx, Y0 = mp.oy + w->y * mp.sx, W = w->w * mp.sx, H = w->h * mp.sx;
    double a = w->ang * M_PI / 180, dx = cos(a), dy = -sin(a), R = w->r * mp.sx;
    double span = fabs(dx) * W + fabs(dy) * H; if (span < 1) span = 1;
    for (int py = (int)floor(Y0); py < (int)ceil(Y0 + H); py++) {
        if (py < cly0 || py >= cly1) continue;
        for (int px = (int)floor(X0); px < (int)ceil(X0 + W); px++) {
            if (px < clx0 || px >= clx1) continue;
            double cx = px + 0.5, cy = py + 0.5;
            double qx = fabs(cx - (X0 + W / 2)) - (W / 2 - R), qy = fabs(cy - (Y0 + H / 2)) - (H / 2 - R);
            double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - R, cov = 0.5 - d;
            if (cov <= 0) continue;
            double t = ((cx - (X0 + W / 2)) * dx + (cy - (Y0 + H / 2)) * dy) / span + 0.5;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            uint32_t c1 = w->bg, c2 = w->bg2, c = 0; int al = 0;
            for (int sh = 24; sh >= 8; sh -= 8) c |= (uint32_t)lround((c1 >> sh & 255) * (1 - t) + (c2 >> sh & 255) * t) << (sh - 8);
            al = (int)lround((c1 & 255) * (1 - t) + (c2 & 255) * t);
            mp_px(px, py, c, (int)(al * (cov > 1 ? 1 : cov)));
        }
    }
    mark((int)X0, (int)Y0, (int)(X0 + W) + 1, (int)(Y0 + H) + 1);
}
static const struct font *const mp_fonts[] = {&font_light8, &font_light10, &font_light13, &font_light16, &font_light19, &font_light24, &font_light30, &font_xlight37};
static int mp_font(double px) {   /* the font nearest a Max font size at this scale */
    static const int sz[] = {8, 10, 13, 16, 19, 24, 30, 37};
    int best = 0;
    for (int i = 1; i < 8; i++) if (fabs(sz[i] - px) < fabs(sz[best] - px)) best = i;
    return best;
}
static int mp_fits(const struct font *f, const char *s, int w) {   /* every line of s (\x1e between) within w */
    char line[160]; int n = 0;
    for (;; s++) {
        if (!*s || *s == 0x1e) { line[n] = 0; if (text_width(f, line) > w) return 0; n = 0; if (!*s) return 1; continue; }
        if (n < 159) line[n++] = *s;
    }
}
/* text in a box: justify 0 left, 1 centre, 2 right; wrapped at the box's width, cut at its bottom; NL = \x1e */
static void mp_text(const char *s, double x, double y, double w, double h, double fs, int j, uint32_t rgba, int wrap, int vcentre) {
    if (!mp_a(rgba) || !s || !*s) return;
    /* our fonts run a little wider than Max's: a line that does not fit takes a smaller size before it wraps */
    int fi = mp_font(fs * mp.sx);
    for (int lim = fi - 2; fi > 0 && fi > lim && !mp_fits(mp_fonts[fi], s, (int)(w * mp.sx)); ) fi--;
    const struct font *f = mp_fonts[fi];
    int X = mp_X(x), Y = mp_Y(y), W = (int)(w * mp.sx), H = (int)(h * mp.sx), lh = f->height;
    char lines[8][160]; int nl = 0;
    const char *p = s;
    while (*p && nl < 8) {   /* lines: the text's own breaks, and word wrap */
        char *out = lines[nl]; int n = 0, last_sp = -1;
        while (*p && *p != 0x1e && n < 159) {
            out[n] = *p; out[n + 1] = 0;
            if (*p == ' ') last_sp = n;
            if (wrap && text_width(f, out) > W && n > 0) {
                if (last_sp > 0) { p -= n - last_sp - 1; n = last_sp; }
                break;
            }
            n++; p++;
        }
        out[n] = 0;
        if (*p == 0x1e) p++;
        while (*p == ' ' && wrap) p++;
        nl++;
    }
    int y0 = vcentre ? Y + (H - nl * lh) / 2 : Y + (int)(2 * mp.sx * 0);
    int cx0 = clx0, cy0 = cly0, cx1 = clx1, cy1 = cly1;
    if (Y + H < cy1) cly1 = Y + H + lh / 3 > cy1 ? cy1 : Y + H + lh / 3;
    for (int i = 0; i < nl; i++) {
        int tw = text_width(f, lines[i]), tx = j == 1 ? X + (W - tw) / 2 : j == 2 ? X + W - tw : X;
        text(f, tx, y0 + i * lh, lines[i], mp_rgb(rgba));
    }
    clx0 = cx0; cly0 = cy0; clx1 = cx1; cly1 = cy1;
}
static void mp_arc(double cx, double cy, double r, double a0, double a1, double thick, uint32_t rgba) {
    if (!mp_a(rgba) || a1 <= a0) return;
    arc_aa(cx, cy, r, a0, a1, thick, mp_rgb(rgba));   /* devview.c (opaque) */
}
static void mp_image(const struct mp_w *w, int frame_col, int frame_row, int frames_c, int frames_r) {
    if (w->img < 0) return;
    struct mp_img *im = &mp.im[w->img];
    if (im->w <= 0 || im->h <= 0) return;
    /* the picture's rectangle on screen; scaled once per panel scale (area average down, bilinear up) */
    double ss = mp.sx / im->s;
    int sw = (int)lround(im->w * ss), sh = (int)lround(im->h * ss);
    if (sw < 1 || sh < 1 || (long)sw * sh > 4000000) return;
    if (!im->spx || im->sw != sw || im->sh != sh) {
        free(im->spx); im->spx = malloc((size_t)sw * sh * 4);
        if (!im->spx) return;
        im->sw = sw; im->sh = sh; im->ss = ss;
        for (int y = 0; y < sh; y++) for (int x = 0; x < sw; x++) {
            double u0 = x / ss, u1 = (x + 1) / ss, v0 = y / ss, v1 = (y + 1) / ss;
            double acc[4] = {0}, wsum = 0;
            if (ss >= 1) {   /* up: bilinear */
                double u = (x + 0.5) / ss - 0.5, v = (y + 0.5) / ss - 0.5;
                int iu = (int)floor(u), iv = (int)floor(v); double fu = u - iu, fv = v - iv;
                for (int k = 0; k < 4; k++) {
                    int qu = iu + (k & 1), qv = iv + (k >> 1);
                    qu = qu < 0 ? 0 : qu >= im->w ? im->w - 1 : qu; qv = qv < 0 ? 0 : qv >= im->h ? im->h - 1 : qv;
                    double wt = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
                    const uint8_t *s = im->px + ((size_t)qv * im->w + qu) * 4;
                    for (int c = 0; c < 4; c++) acc[c] += s[c] * wt;
                    wsum += wt;
                }
            } else {   /* down: the average of the source pixels the target covers */
                for (int v = (int)v0; v < (int)ceil(v1) && v < im->h; v++) {
                    double wv = fmin(v + 1, v1) - fmax(v, v0); if (wv <= 0) continue;
                    for (int u = (int)u0; u < (int)ceil(u1) && u < im->w; u++) {
                        double wu = fmin(u + 1, u1) - fmax(u, u0); if (wu <= 0) continue;
                        const uint8_t *s = im->px + ((size_t)v * im->w + u) * 4;
                        for (int c = 0; c < 4; c++) acc[c] += s[c] * wu * wv;
                        wsum += wu * wv;
                    }
                }
            }
            if (wsum <= 0) wsum = 1;
            uint32_t r = (uint32_t)lround(acc[0] / wsum), g = (uint32_t)lround(acc[1] / wsum), b = (uint32_t)lround(acc[2] / wsum), a = (uint32_t)lround(acc[3] / wsum);
            im->spx[(size_t)y * sw + x] = a << 24 | r << 16 | g << 8 | b;
        }
    }
    /* a frame of a strip: the widget's box out of the picture (cols x rows of frames) */
    int fx0 = 0, fy0 = 0, fw = sw, fh = sh;
    if (frames_c > 1 || frames_r > 1) {
        fw = sw / (frames_c > 0 ? frames_c : 1); fh = sh / (frames_r > 0 ? frames_r : 1);
        fx0 = frame_col * fw; fy0 = frame_row * fh;
    }
    int X = mp_X(w->x + im->ox), Y = mp_Y(w->y + im->oy);
    double al = w->alpha < 0 ? 0 : w->alpha > 1 ? 1 : w->alpha;
    for (int y = 0; y < fh; y++) {
        int py = Y + y; if (py < cly0 || py >= cly1) continue;
        const uint32_t *row = im->spx + (size_t)(fy0 + y) * sw + fx0;
        for (int x = 0; x < fw; x++) {
            int px = X + x; if (px < clx0 || px >= clx1) continue;
            uint32_t s = row[x]; int a = (int)((s >> 24) * al);
            if (!a) continue;
            uint32_t d = canvas[py][px], out = 0;   /* premultiplied: src + dst * (1 - a) */
            for (int sh2 = 16; sh2 >= 0; sh2 -= 8) {
                int v = (int)((s >> sh2 & 255) * al) + (int)(d >> sh2 & 255) * (255 - a) / 255;
                out |= (uint32_t)(v > 255 ? 255 : v) << sh2;
            }
            canvas[py][px] = out;
        }
    }
    mark(X, Y, X + fw, Y + fh);
}
static void mp_triangle(double cx, double cy, double s, int dir, uint32_t rgba) {   /* dir 0 right, 1 down, 2 left */
    if (!mp_a(rgba)) return;
    double X = mp.ox + cx * mp.sx, Y = mp.oy + cy * mp.sx, S = s * mp.sx;
    for (int py = (int)(Y - S); py <= (int)(Y + S) + 1; py++)
        for (int px = (int)(X - S); px <= (int)(X + S) + 1; px++) {
            double u = px + 0.5 - X, v = py + 0.5 - Y, a;
            if (dir == 1) { double t = u; u = v; v = t; }
            if (dir == 2) u = -u;
            a = fmin(S / 2 - fabs(v) - (u + S / 2) / 2 + 0.5, S / 2 - u + 0.5);   /* tip at +S/2 */
            if (u < -S / 2 - 0.5) continue;
            if (a <= 0) continue;
            mp_px(px, py, mp_rgb(rgba), (int)((a > 1 ? 1 : a) * mp_a(rgba)));
        }
}
static int mp_active(void) { return xdev.active; }
static void mp_draw_widget(const struct mp_w *w, uint32_t dcol) {
    (void)dcol;
    double v = mp_value(w);
    char buf[160];
    int active = mp_active();
    switch (w->kind) {
    case MPK_RECT:
        if (w->bg2 && mp_a(w->bg2)) mp_gradient(w);
        else mp_rrect(w->x, w->y, w->w, w->h, w->r, w->bg, 0, w->shape == 1);
        if (w->bw > 0) mp_rrect(w->x, w->y, w->w, w->h, w->r, w->bd, w->bw, w->shape == 1);
        break;
    case MPK_TEXT:
        mp_rrect(w->x, w->y, w->w, w->h, 0, w->bg, 0, 0);
        mp_text(w->t, w->x + 2, w->y + 1, w->w - 4, w->h, w->fs, w->j, w->fg, 1, 0);
        break;
    case MPK_IMG: {
        if (w->p >= 0 || w->pm) {   /* a pictctrl: the frame of its state */
            struct mp_img *im = w->img >= 0 ? &mp.im[w->img] : NULL;
            if (!im || im->w <= 0) break;
            int cols = (int)lround(im->w / im->s / w->w), rows = (int)lround(im->h / im->s / w->h);
            if (cols < 1) cols = 1;
            if (rows < 1) rows = 1;
            int fc = 0, fr = 0;
            if (w->pm == 2) { int n = w->fr > 0 ? w->fr : (rows > cols ? rows : cols), k = (int)lround(v * (n - 1)); if (rows >= cols) fr = k < rows ? k : rows - 1; else fc = k < cols ? k : cols - 1; }
            else fc = v > 0.5 && cols > 1 ? 1 : 0;
            mp_image(w, fc, fr, cols, rows);
        } else mp_image(w, 0, 0, 1, 1);
        break;
    }
    case MPK_DIAL: {   /* Live's dial: the name above, the ring (300 degrees from 7 to 5 o'clock), the value below */
        double th = w->fs * 1.25, top = w->y, bot = w->y + w->h;
        int vertical = w->st == 0 || w->st == 2 || w->st == 9;
        if (w->st == 2) mp_rrect(w->x, w->y, w->w, w->h, 3, w->pnl, 0, 0);
        if (vertical && w->shn && w->st != 9) { mp_text(w->name, w->x, top, w->w, th, w->fs, 1, w->fg, 0, 0); top += th; }
        if (vertical && w->shv && w->st != 9) { mp_display(w, buf, sizeof buf); mp_text(buf, w->x, bot - th, w->w, th, w->fs, 1, w->fg, 0, 0); bot -= th; }
        double dcx = w->x + w->w / 2, size = fmin(w->w, bot - top), dcy = (top + bot) / 2;
        if (w->st == 1) { size = fmin(w->h, w->w / 2); dcx = w->x + size / 2; dcy = w->y + w->h / 2;
                          mp_display(w, buf, sizeof buf); mp_text(buf, w->x + size + 2, w->y, w->w - size - 2, w->h, w->fs, 0, w->fg, 0, 1); }
        double r = size / 2 * 0.82, thick = fmax(1.2, size * 0.075);
        double R = r * mp.sx, T = thick * mp.sx, CX = mp.ox + dcx * mp.sx, CY = mp.oy + dcy * mp.sx;
        double start = M_PI * 1.25 + M_PI / 12, span = M_PI * 5 / 3;   /* 300 degrees */
        double lo = w->p >= 0 ? mp.par[w->p].min : 0, hi = w->p >= 0 ? mp.par[w->p].max : 1;
        if (mp_bound(w)) { lo = mp.bind[w->p].min; hi = mp.bind[w->p].max; }
        double neutral = lo < 0 && hi > 0 ? -lo / (hi - lo) : 0;
        uint32_t arc = active ? w->arc : (w->arc0 ? w->arc0 : w->arc), trk = active ? w->trk : (w->trk0 ? w->trk0 : w->trk);
        mp_arc(CX, CY, R, start - span, start, T, trk);
        double av = start - span * v, an = start - span * neutral;
        if (fabs(av - an) > 1e-3) mp_arc(CX, CY, R, fmin(av, an), fmax(av, an), T, arc);
        if (mp_a(w->nd)) {
            double ex = CX + cos(av) * R, ey = CY - sin(av) * R;
            line_aa(CX + cos(av) * R * 0.25, CY - sin(av) * R * 0.25, ex, ey, mp_rgb(w->nd));
        }
        break;
    }
    case MPK_NUM: {
        mp_rrect(w->x, w->y, w->w, w->h, 0, w->bg, 0, 0);
        if (mp_a(w->bd)) mp_rrect(w->x, w->y, w->w, w->h, 0, w->bd, 1, 0);
        double ts = fmin(w->h * 0.35, 4);
        mp_triangle(w->x + 2 + ts / 2, w->y + w->h / 2, ts, 0, w->tri);
        mp_display(w, buf, sizeof buf);
        mp_text(buf, w->x + ts + 3, w->y, w->w - ts - 5, w->h, w->fs, 1, w->fg, 0, 1);
        break;
    }
    case MPK_SLIDER: {
        double th = w->fs * 1.25, x0 = w->x, y0 = w->y, x1 = w->x + w->w, y1 = w->y + w->h;
        if (!w->o) {
            if (w->shn) { mp_text(w->name, x0, y0, w->w, th, w->fs, 1, w->fg, 0, 0); y0 += th; }
            if (w->shv) { mp_display(w, buf, sizeof buf); mp_text(buf, x0, y1 - th, w->w, th, w->fs, 1, w->fg, 0, 0); y1 -= th; }
            double bw = w->gain ? fmin(w->w * 0.5, 14) : fmin(4, w->w / 3), bx = (x0 + x1) / 2 - bw / 2;
            mp_rrect(bx, y0 + 2, bw, y1 - y0 - 4, 0, w->bg, 0, 0);
            double yv = y1 - 2 - (y1 - y0 - 4) * v;
            if (!w->gain) mp_rrect(bx, yv, bw, y1 - 2 - yv, 0, w->tri, 0, 0);
            mp_triangle(bx + bw + 3, yv, 5, 2, w->tri);
        } else {
            double lw = 0;
            if (w->shn) { lw = fmin(w->w * 0.3, 40); mp_text(w->name, x0, y0, lw, w->h, w->fs, 0, w->fg, 0, 1); x0 += lw; }
            if (w->shv) { mp_display(w, buf, sizeof buf); mp_text(buf, x1 - 34, y0, 34, w->h, w->fs, 2, w->fg, 0, 1); x1 -= 36; }
            double bh = w->gain ? fmin(w->h * 0.5, 14) : fmin(4, w->h / 3), by = (y0 + y1) / 2 - bh / 2;
            mp_rrect(x0 + 2, by, x1 - x0 - 4, bh, 0, w->bg, 0, 0);
            double xv = x0 + 2 + (x1 - x0 - 4) * v;
            if (!w->gain) mp_rrect(x0 + 2, by, xv - x0 - 2, bh, 0, w->tri, 0, 0);
            mp_triangle(xv, by - 3, 5, 1, w->tri);
        }
        break;
    }
    case MPK_BTN: {
        int on = v > 0.5 || (mp.touch >= 0 && &mp.w[mp.touch] == w && w->mode == 0);
        uint32_t bg = on ? w->bgon : w->bg;
        if (w->st == MPB_CIRCLE) {
            mp_rrect(w->x + 1, w->y + 1, w->w - 2, w->h - 2, 0, bg, 0, 1);
            if (mp_a(w->bd)) mp_rrect(w->x + 1, w->y + 1, w->w - 2, w->h - 2, 0, w->bd, 1, 1);
        } else if (w->st == MPB_X) {
            mp_rrect(w->x, w->y, w->w, w->h, 0, w->bg, 0, 0);
            if (on) { int a = mp_X(w->x + w->w * 0.2), b = mp_Y(w->y + w->h * 0.2), c = mp_X(w->x + w->w * 0.8), d = mp_Y(w->y + w->h * 0.8);
                      line_aa(a, b, c, d, mp_rgb(w->bgon)); line_aa(a, d, c, b, mp_rgb(w->bgon)); }
        } else {
            mp_rrect(w->x, w->y, w->w, w->h, w->r, bg, 0, 0);
            if (mp_a(w->bd)) mp_rrect(w->x, w->y, w->w, w->h, w->r, w->bd, 1, 0);
            if (w->st == MPB_TEXT) mp_text(on ? w->ton : w->t, w->x, w->y, w->w, w->h, w->fs, 1, on ? w->fgon : w->fg, 0, 1);
        }
        break;
    }
    case MPK_TAB: {
        const char *items = mp_items(w);
        int n = mp_item_count(items), rows = w->rows, cur = mp_choice(w);
        if (n <= 0) break;
        if (rows > n) rows = n;
        int cols = (n + rows - 1) / rows;
        double cw = w->w / cols, chh = w->h / rows;
        for (int k = 0; k < n; k++) {
            double x = w->x + (k % cols) * cw, y = w->y + (k / cols) * chh;
            mp_rrect(x + 0.5, y + 0.5, cw - 1, chh - 1, 0, k == cur ? w->bgon : w->bg, 0, 0);
            if (mp_a(w->bd)) mp_rrect(x, y, cw, chh, 0, w->bd, 1, 0);
            mp_item(items, k, buf, sizeof buf);
            mp_text(buf, x, y, cw, chh, w->fs, 1, k == cur ? w->fgon : w->fg, 0, 1);
        }
        break;
    }
    case MPK_MENU: {
        mp_rrect(w->x, w->y, w->w, w->h, 0, w->bg, 0, 0);
        if (mp_a(w->bd)) mp_rrect(w->x, w->y, w->w, w->h, 0, w->bd, 1, 0);
        double ts = fmin(w->h * 0.4, 5);
        mp_triangle(w->x + w->w - ts - 2, w->y + w->h / 2, ts, 1, w->tri);
        mp_item(mp_items(w), mp_choice(w), buf, sizeof buf);
        mp_text(buf, w->x + 3, w->y, w->w - ts - 7, w->h, w->fs, 0, w->fg, 0, 1);
        break;
    }
    case MPK_LINE: {
        if (!mp_a(w->col)) break;
        double x0 = w->x, y0 = w->y, x1 = w->x + w->w, y1 = w->y + w->h;
        if (w->dir == 0) y0 = y1 = w->y + w->h / 2;
        else if (w->dir == 1) x0 = x1 = w->x + w->w / 2;
        else if (w->dir == 3) { double t = y0; y0 = y1; y1 = t; }
        double bw = w->bw > 0 ? w->bw : 1;
        if (w->dir <= 1) mp_rrect(fmin(x0, x1) - (w->dir == 1) * bw / 2, fmin(y0, y1) - (w->dir == 0) * bw / 2,
                                  w->dir == 1 ? bw : x1 - x0, w->dir == 0 ? bw : y1 - y0, 0, w->col, 0, 0);
        else line_aa(mp_X(x0), mp_Y(y0), mp_X(x1), mp_Y(y1), mp_rgb(w->col));
        break;
    }
    case MPK_EMPTY:
        mp_rrect(w->x, w->y, w->w, w->h, 0, w->bg, 0, 0);
        break;
    case MPK_HOT:
        break;
    }
}
static int mp_in_qbank(const struct mp_w *w) {   /* one of the 4 parameters the Q-Links turn */
    if (!mp_bound(w)) return 0;
    for (int c = qbank * 4; c < qbank * 4 + 4; c++) if (mp.xpi[c] >= 0 && mp.xpi[c] == mp.bind[w->p].idx) return 1;
    return 0;
}
static void mp_layout(int x0, int y0, int x1, int y1) {
    mp.px0 = x0; mp.py0 = y0; mp.px1 = x1; mp.py1 = y1;
    double s = fmin((x1 - x0) / mp.dw, (y1 - y0) / mp.dh);
    mp.sx = s; mp.ox = x0 + ((x1 - x0) - mp.dw * s) / 2; mp.oy = y0 + ((y1 - y0) - mp.dh * s) / 2;
}
static void mp_draw(int x0, int y0, int x1, int y1, uint32_t dcol) {
    mp_layout(x0, y0, x1, y1);
    int cx0 = clx0, cy0 = cly0, cx1 = clx1, cy1 = cly1;
    int X0 = mp_X(0), Y0 = mp_Y(0), X1 = mp_X(mp.dw), Y1 = mp_Y(mp.dh);
    fill(X0, Y0, X1 - X0, Y1 - Y0, mp_rgb(mp.bg));
    for (int i = 0; i < mp.nw; i++) {
        const struct mp_w *w = &mp.w[i];
        int a = mp_X(w->cx), b = mp_Y(w->cy), c = mp_X(w->cx + w->cw), d = mp_Y(w->cy + w->ch);
        clip_set(a > X0 ? a : X0, b > Y0 ? b : Y0, c < X1 ? c : X1, d < Y1 ? d : Y1);
        if (clx0 < cx0) clx0 = cx0; if (cly0 < cy0) cly0 = cy0; if (clx1 > cx1) clx1 = cx1; if (cly1 > cy1) cly1 = cy1;
        mp_draw_widget(w, dcol);
    }
    clx0 = cx0; cly0 = cy0; clx1 = cx1; cly1 = cy1;
    for (int i = 0; i < mp.nw; i++) {   /* the gold frame: what the Q-Links reach */
        const struct mp_w *w = &mp.w[i];
        if (mp_in_qbank(w)) rframe(mp_X(w->x) - 3, mp_Y(w->y) - 3, (int)(w->w * mp.sx) + 6, (int)(w->h * mp.sx) + 6, 5, 2, UI_ACCENT);
    }
    if (mp.touch >= 0) { const struct mp_w *w = &mp.w[mp.touch];
        rframe(mp_X(w->x) - 3, mp_Y(w->y) - 3, (int)(w->w * mp.sx) + 6, (int)(w->h * mp.sx) + 6, 5, 2, 0xFFFFFF); }
}

/* ---- touch ---- */
static int mp_operable(const struct mp_w *w) {
    if (!mp_bound(w)) return 0;
    return w->kind == MPK_DIAL || w->kind == MPK_NUM || w->kind == MPK_SLIDER || w->kind == MPK_BTN || w->kind == MPK_TAB ||
           w->kind == MPK_MENU || (w->kind == MPK_IMG && w->p >= 0) || w->kind == MPK_EMPTY;
}
static int mp_hit(int x, int y) {   /* the topmost operable control under a finger (the last drawn) */
    for (int i = mp.nw - 1; i >= 0; i--) {
        const struct mp_w *w = &mp.w[i];
        if (!mp_operable(w)) continue;
        double pad = 6 / mp.sx;   /* small controls get a finger's slop */
        if (x >= mp_X(w->x - pad) && x < mp_X(w->x + w->w + pad) && y >= mp_Y(w->y - pad) && y < mp_Y(w->y + w->h + pad)) return i;
    }
    return -1;
}
static int mp_touch_down(int x, int y) {
    if (x < mp.px0 || x >= mp.px1 || y < mp.py0 || y >= mp.py1) return 0;
    int i = mp_hit(x, y);
    mp.touch = i;
    if (i < 0) return 1;
    const struct mp_w *w = &mp.w[i];
    int idx = mp.bind[w->p].idx;
    mp.touch_x0 = x; mp.touch_y0 = y; mp.touch_acc = 0; mp.touch_moved = 0;
    live_cmd("xpt @%d 1", idx);
    if (w->kind == MPK_BTN && w->mode == 0) live_cmd("xp @%d 1", idx);   /* a momentary button: pressed while held */
    model_dirty = 1;
    return 1;
}
static void mp_touch_move(int x, int y) {
    if (mp.touch < 0) return;
    const struct mp_w *w = &mp.w[mp.touch];
    int idx = mp.bind[w->p].idx;
    int horiz = w->kind == MPK_SLIDER && w->o;
    if (abs(x - mp.touch_x0) > 12 || abs(y - mp.touch_y0) > 12) mp.touch_moved = 1;
    if (!(w->kind == MPK_DIAL || w->kind == MPK_NUM || w->kind == MPK_SLIDER || w->kind == MPK_MENU || w->kind == MPK_EMPTY ||
          (w->kind == MPK_IMG && w->pm == 2))) return;
    int d = horiz ? x - mp.touch_x0 : mp.touch_y0 - y;   /* up / right = more */
    mp.touch_x0 = x; mp.touch_y0 = y;
    mp.touch_acc += d;
    int px = w->kind == MPK_MENU || mp.bind[w->p].q ? 16 : 3;   /* lists: an entry per 16 px; values 3 px per step */
    int steps = mp.touch_acc / px;
    if (steps) { live_cmd("xpd @%d %d", idx, steps); mp.touch_acc -= steps * px; }
}
static void mp_touch_up(void) {
    if (mp.touch < 0) return;
    const struct mp_w *w = &mp.w[mp.touch];
    int idx = mp.bind[w->p].idx;
    if (!mp.touch_moved) {   /* a tap */
        if (w->kind == MPK_BTN && w->mode != 0) live_cmd("xp @%d %d", idx, mp_value(w) > 0.5 ? 0 : 1);
        else if (w->kind == MPK_IMG && w->pm != 2) live_cmd("xp @%d %d", idx, mp_value(w) > 0.5 ? 0 : 1);
        else if (w->kind == MPK_TAB) {
            int n = mp_item_count(mp_items(w)), rows = w->rows > n ? n : w->rows, cols = (n + rows - 1) / rows;
            int c = (int)((mp.touch_x0 - mp_X(w->x)) / (w->w * mp.sx / cols)), r = (int)((mp.touch_y0 - mp_Y(w->y)) / (w->h * mp.sx / rows));
            c = bnd(c, 0, cols - 1); r = bnd(r, 0, rows - 1);
            int k = r * cols + c;
            if (k < n) live_cmd("xp @%d %.6f", idx, n > 1 ? (double)k / (n - 1) : 0.0);
        } else if (w->kind == MPK_MENU) {
            int n = mp_item_count(mp_items(w)), k = (mp_choice(w) + 1) % (n > 0 ? n : 1);
            live_cmd("xp @%d %.6f", idx, n > 1 ? (double)k / (n - 1) : 0.0);
        }
    }
    if (w->kind == MPK_BTN && w->mode == 0) live_cmd("xp @%d 0", idx);
    live_cmd("xpt @%d 0", idx);
    mp.touch = -1; model_dirty = 1;
}
