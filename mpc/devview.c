/* devview.c: the device page (included by lrmpc.c).
 *
 * The data are the device page of Live's Push2 control surface, run headless in Live (LiveRemote script, devpage.py:
 * lines XD XB XP XO XL XV XA XPAL); the layout follows Push 3's display, redrawn as vectors at
 * the MPC's scale: x * 4/3 so Push's 8 columns span the 1280 px, text and dials * 4/3; a taller pane gives each bank
 * the height by what it holds (pg_layout).
 *   Push 3 (960 x 160)              here
 *   device chip   rows  1..18       chain row: every device of the chain as a chip, the selected one filled
 *   -                               bank row: the device's bank names, the selected one underlined
 *   label         rows 25..34       name, light face 19 px, grey
 *   small value   rows 45..54       light face 19 px in the device colour (columns that show the graphic)
 *   large value   rows 60..89       extra-light face 37 px in the device colour, unit in light 19 px
 *   dial          rows 92..142      46 px ring * 4/3, track #4a4e4a, value arc from the neutral point
 * Input: a vertical drag on a column (or cell) turns its parameter (touch = automation gesture), a tap on a list value picks
 * it, a tap on a chip selects the device, on a bank its bank; the Q-Links turn the 4 framed columns (the Q-Link key
 * moves the frame), the wheel steps through the chain. */
#include "font_light19.h"
#include "font_xlight37.h"
#include "font_book19.h"

#define PG_COLS 8
#define PG_MAXLIST 48
#define PG_MAXALL 768
#define PG_SEP 0x1f

static uint32_t pg_pal[128];   /* Live's chain / track colours (XPAL) */
static int pg_npal;
#define PG_MAXITEMS 64   /* a list parameter's choices (a sidechain's Input Type lists every track) */
static struct { char id[24], cls[40], name[64]; int active; } xdev;
/* XR <device id> <state> <plugin> <preset> <message>: the device's own presets (the script's presets.py): state ok,
 * ask (VST2 or VST3: settled when opened), format (a VST2, or another format the presets need: the message says), off
 * (its self-test failed), none, - (not a plug-in) */
static struct { char id[24], state[8], plugin[64], preset[96], msg[160]; } xpre;
static int pg_presets_offered(void) {   /* the Presets button: a plug-in whose presets the script knows */
    return xdev.id[0] && !strcmp(xpre.id, xdev.id) && (!strcmp(xpre.state, "ok") || !strcmp(xpre.state, "ask") ||
                                                       !strcmp(xpre.state, "format") || !strcmp(xpre.state, "off"));
}
static const char *pg_preset_name(void) { return xdev.id[0] && !strcmp(xpre.id, xdev.id) ? xpre.preset : ""; }
static int limg_stale;   /* the page's device changed since Live's last image (devvis.c) */
static struct { int index, count; char names[24][32]; } xbank;
static struct xpar { int valid; char name[48]; double min, max, value; char disp[40], unit[16]; int flags, nitems, at, ap;
                     char items[PG_MAXITEMS][28]; char images[24][44]; char small[24][44]; } xpar[PG_COLS];
static struct { int nchoices, active_idx, active; char choices[4][28]; } xopt[7];
struct xitem { char id[24], name[48], cls[32], icon[32]; int nest, active, chain_col, rack_col; };
static struct xitem xlist[PG_MAXLIST];
static int xnlist; static char xsel[24];
/* the list as it arrives: XL 0, 1, ... then XLS; the page takes it whole at XLS, and only a list that differs from the
 * one shown draws (the script resends the list every few seconds). A list with a gap (a packet lost) waits for the next */
static struct xitem xlist_in[PG_MAXLIST];
static int xnlist_in = -1;   /* -1: no list coming in whole */
static char xvis_channel[64]; static int xshrink[PG_COLS];
static struct { char key[32]; int value; } xstate[32];   /* device properties that are not parameters (XE) */
static int nxstate;
static int pg_dev_state(const char *key, int dflt) { for (int i = 0; i < nxstate; i++) if (!strcmp(xstate[i].key, key)) return xstate[i].value; return dflt; }
static struct { char name[40]; double value; char disp[32]; } xall[PG_MAXALL];
static int xnall;
/* Simpler's waveform view (XW, XWS, XWM: Push2's simplerDeviceView, devpage.py): positions in samples, or in beats
 * when the sample is warped; the peaks are lrhelper's (signed min / max bytes per block of frames, by file id) */
#define XW_SLICES 512
#define XW_MARKS 256
static struct {
    int valid;                         /* a Simpler with a sample is on the page */
    char view[16];                     /* Push's bank_view_description: "waveform" on the banks that show it */
    uint32_t fid; int block; double frames, rate;
    int warping, mode, multi;          /* mode: 0 Classic, 1 One-Shot, 2 Slicing */
    double loop_on, gain, length;      /* length: S Length, 0 .. 1 */
    double start, end, start_marker, end_marker, active_start, active_end, loop_start, loop_end, loop_fade, fade_in, fade_out;
    double vis0, vis1, vis_s0, vis_s1;  /* the visible region (positions' unit) and the same in samples */
    int show_focus; char focus[24]; double focus_pos, sel_slice;
    int nslices, nmarks;
    double slices[XW_SLICES], mbeat[XW_MARKS], msec[XW_MARKS];
} xwave;
static int pg_have;            /* any device page data has arrived */
static int pg_touch_col = -1;  /* column held by a finger (its parameter is "touched") */
static int pg_qlink_touch;     /* bit per Q-Link held */
/* a Max for Live device's own panel instead of the columns (maxpanel.c) */
static void mp_line(char **f, int n);
static int mp_ready(void);
static void mp_draw(int x0, int y0, int x1, int y1, uint32_t dcol);
static int mp_touch_down(int x, int y);
static void mp_touch_move(int x, int y);
static void mp_touch_up(void);
static int pg_mp_finger;   /* a finger went down on the panel */

/* the same lift as Push's image gets on the MPC (gamma, then "screen" over the theme background, see gamma_build),
 * so the page's colours match what Push's frames look like here */
static uint32_t pg_lift(uint32_t c) {
    uint32_t out = 0; const int bg = THEME_BG & 255;
    for (int sh = 16; sh >= 0; sh -= 8) {
        int v = (int)lround(255 * pow((c >> sh & 255) / 255.0, gamma_now));
        out |= (uint32_t)(v + bg * (255 - v) / 255) << sh;
    }
    return out;
}

/* ---- lines ---- */
static int pg_split(char *s, char **f, int max, char sep) {   /* split in place */
    int n = 0;
    while (n < max) { f[n++] = s; char *t = strchr(s, sep); if (!t) break; *t = 0; s = t + 1; }
    return n;
}
static void pg_copy(char *dst, size_t n, const char *s) { snprintf(dst, n, "%s", s ? s : ""); }
static int pg_list(char *s, char out[][28], int max) {
    if (!s || !*s) return 0;
    char *f[PG_MAXITEMS]; int n = pg_split(s, f, max < PG_MAXITEMS ? max : PG_MAXITEMS, PG_SEP);
    for (int i = 0; i < n; i++) pg_copy(out[i], 28, f[i]);
    return n;
}
static void pg_list44(char *s, char out[][44], int max) {
    if (!s || !*s) return;
    char *f[32]; int n = pg_split(s, f, max < 32 ? max : 32, PG_SEP);
    for (int i = 0; i < n; i++) pg_copy(out[i], 44, f[i]);
}
static double xw_num(const char *s) { double v = atof(s); return isfinite(v) ? (v > 1e12 ? 1e12 : v < -1e12 ? -1e12 : v) : 0; }
static void xw_line(char *l) {   /* XW, XWS, XWM */
    char *f[40]; int n = pg_split(l, f, 40, '\t');
    if (!strcmp(f[0], "XW")) {
        if (n < 33) { xwave.valid = 0; return; }
        pg_copy(xwave.view, sizeof xwave.view, f[1]);
        xwave.fid = (uint32_t)strtoul(f[2], NULL, 16); xwave.block = bnd(atoi(f[3]), 1, 1 << 24);
        xwave.frames = xw_num(f[4]); xwave.rate = xw_num(f[5]);
        xwave.warping = atoi(f[6]); xwave.mode = atoi(f[7]); xwave.multi = atoi(f[8]);
        xwave.loop_on = xw_num(f[9]); xwave.gain = xw_num(f[10]); xwave.length = xw_num(f[11]);
        double *pos[] = {&xwave.start, &xwave.end, &xwave.start_marker, &xwave.end_marker, &xwave.active_start, &xwave.active_end,
                         &xwave.loop_start, &xwave.loop_end, &xwave.loop_fade, &xwave.fade_in, &xwave.fade_out,
                         &xwave.vis0, &xwave.vis1, &xwave.vis_s0, &xwave.vis_s1};
        for (int i = 0; i < 15; i++) *pos[i] = xw_num(f[12 + i]);
        xwave.show_focus = atoi(f[27]); pg_copy(xwave.focus, sizeof xwave.focus, f[28]);
        xwave.focus_pos = xw_num(f[29]); xwave.sel_slice = xw_num(f[30]);
        xwave.nslices = bnd(atoi(f[31]), 0, XW_SLICES); xwave.nmarks = bnd(atoi(f[32]), 0, XW_MARKS);
        xwave.valid = 1;
        return;
    }
    if (n < 3) return;
    int k = atoi(f[1]);
    char *t[100]; int m = pg_split(f[2], t, 100, ' ');
    for (int i = 0; i < m; i++, k++) {
        if (k < 0) continue;
        if (!strcmp(f[0], "XWS") && k < XW_SLICES) xwave.slices[k] = xw_num(t[i]);
        else if (!strcmp(f[0], "XWM") && k < XW_MARKS) {
            char *c = strchr(t[i], ':');
            xwave.mbeat[k] = xw_num(t[i]); xwave.msec[k] = c ? xw_num(c + 1) : 0;
        }
    }
}
/* The half of the bank the Q-Links reach (qbank), per device: Live remembers each device's bank (Push's page), the MPC
 * the half in it, so a device comes back as it was left and one seen for the first time starts at its first four */
static struct { char id[64]; int half; } pg_halves[48];
static int pg_nhalves;
static void pg_half_switch(const char *from, const char *to) {
    int i;
    if (from[0]) {
        for (i = 0; i < pg_nhalves && strcmp(pg_halves[i].id, from); i++) {}
        if (i == pg_nhalves) {
            if (pg_nhalves < (int)(sizeof pg_halves / sizeof pg_halves[0])) pg_nhalves++;
            else { memmove(&pg_halves[0], &pg_halves[1], sizeof pg_halves - sizeof pg_halves[0]); i = pg_nhalves - 1; }
        }
        pg_copy(pg_halves[i].id, sizeof pg_halves[i].id, from); pg_halves[i].half = qbank;
    }
    qbank = 0;
    for (i = 0; i < pg_nhalves; i++) if (!strcmp(pg_halves[i].id, to)) qbank = pg_halves[i].half;
}
static void x_line_do(char *l, char **f, int n);
static const struct viewdef vw_devices;
/* the page's data or its own state changed: where the page is shown, its damage is drawn (else nothing: it is drawn
 * whole when it is shown) */
static void pg_changed(void) { if (ui_view_shown(&vw_devices)) ui_dirty_view(&vw_devices); }
/* The script resends the device page's sections every few seconds as they were: a line that leaves what it sets as it
 * was draws nothing (the parts it can set, compared before and after; XL waits for XLS; XM and XW are always drawn). */
static void xl_in(char **f, int n) {   /* XL <k> ...: one entry of the list coming in */
    if (n < 10) { xnlist_in = -1; return; }
    int k = atoi(f[1]);
    if (k == 0) xnlist_in = 0;
    if (xnlist_in < 0 || k != xnlist_in || k >= PG_MAXLIST) { xnlist_in = -1; return; }
    struct xitem *x = &xlist_in[k];
    memset(x, 0, sizeof *x);
    pg_copy(x->id, sizeof x->id, f[2]); pg_copy(x->name, sizeof x->name, f[3]); x->nest = atoi(f[4]); x->active = atoi(f[5]);
    pg_copy(x->cls, sizeof x->cls, f[6]); pg_copy(x->icon, sizeof x->icon, f[7]); x->chain_col = atoi(f[8]); x->rack_col = atoi(f[9]);
    xnlist_in = k + 1;
}
static void x_line(char *l) {
    if (!strncmp(l, "XW", 2)) { pg_have = 1; xw_line(l); pg_changed(); return; }
    char *f[40]; int n = pg_split(l, f, 40, '\t');
    if (!strcmp(f[0], "XL")) { pg_have = 1; xl_in(f, n); return; }
    if (!strcmp(f[0], "XLS") && xnlist_in >= 0) {   /* the list that came in, whole */
        if (xnlist_in != xnlist || memcmp(xlist, xlist_in, sizeof xlist[0] * (size_t)xnlist_in)) {
            memcpy(xlist, xlist_in, sizeof xlist[0] * (size_t)xnlist_in); xnlist = xnlist_in; pg_changed();
        }
        xnlist_in = -1;
    }
    struct { void *p; size_t n; } part[2] = {{0}};
    int i = n > 1 ? atoi(f[1]) : -1;
    if (!strcmp(f[0], "XPAL")) { part[0].p = pg_pal; part[0].n = sizeof pg_pal; part[1].p = &pg_npal; part[1].n = sizeof pg_npal; }
    else if (!strcmp(f[0], "XD")) { part[0].p = &xdev; part[0].n = sizeof xdev; }
    else if (!strcmp(f[0], "XB")) { part[0].p = &xbank; part[0].n = sizeof xbank; }
    else if (!strcmp(f[0], "XP") && i >= 0 && i < PG_COLS) { part[0].p = &xpar[i]; part[0].n = sizeof xpar[i]; }
    else if (!strcmp(f[0], "XO") && i >= 0 && i < 7) { part[0].p = &xopt[i]; part[0].n = sizeof xopt[i]; }
    else if (!strcmp(f[0], "XLS")) { part[0].p = xsel; part[0].n = sizeof xsel; }
    else if (!strcmp(f[0], "XV")) { part[0].p = xvis_channel; part[0].n = sizeof xvis_channel; part[1].p = xshrink; part[1].n = sizeof xshrink; }
    else if (!strcmp(f[0], "XE")) { part[0].p = xstate; part[0].n = sizeof xstate; part[1].p = &nxstate; part[1].n = sizeof nxstate; }
    else if (!strcmp(f[0], "XR")) { part[0].p = &xpre; part[0].n = sizeof xpre; }
    else if ((!strcmp(f[0], "XA") || !strcmp(f[0], "XAN")) && i >= 0 && i < PG_MAXALL) {
        part[0].p = &xall[i]; part[0].n = sizeof xall[i]; part[1].p = &xnall; part[1].n = sizeof xnall;
    }
    static unsigned char before[2][8192];
    int cmp = part[0].p && part[0].n <= sizeof before[0] && part[1].n <= sizeof before[1] && pg_have;
    if (cmp) for (int k = 0; k < 2; k++) if (part[k].p) memcpy(before[k], part[k].p, part[k].n);
    int was = model_dirty;
    x_line_do(l, f, n);
    model_dirty = was;
    if (cmp && !memcmp(before[0], part[0].p, part[0].n) && (!part[1].p || !memcmp(before[1], part[1].p, part[1].n))) return;
    if (!strcmp(f[0], "XM") || !strcmp(f[0], "XMB") || !strcmp(f[0], "XPI")) model_dirty = 1;   /* a Max panel: the frame */
    else pg_changed();   /* the page says what changed (view_devices.c dv_damage), where it is shown */
}
static void x_line_do(char *l, char **f, int n) {
    (void)l;
    pg_have = 1; model_dirty = 1;
    if (!strcmp(f[0], "XPAL") && n > 1) {
        char *c[128]; int k = pg_split(f[1], c, 128, ' ');
        for (int i = 0; i < k; i++) pg_pal[i] = pg_lift((uint32_t)strtoul(c[i], NULL, 16));
        pg_npal = k;
    } else if (!strcmp(f[0], "XD") && n >= 5) {
        if (strcmp(xdev.id, f[1])) {   /* another device (or none): everything of the last one goes; the script resends
                                          every section after a new XD */
            pg_half_switch(xdev.id, f[1]);   /* the Q-Links' half is the device's own, as Live keeps its bank */
            limg_stale = 1;   /* Live reuses the image channel: the last image is the last device's */
            for (int i = 0; i < PG_COLS; i++) xpar[i].valid = 0;
            for (int i = 0; i < 7; i++) xopt[i].nchoices = 0;
            xnlist = 0; xnlist_in = -1; xsel[0] = 0; xnall = 0; xvis_channel[0] = 0; nxstate = 0; xwave.valid = 0;
        }
        pg_copy(xdev.id, sizeof xdev.id, f[1]); pg_copy(xdev.cls, sizeof xdev.cls, f[2]); pg_copy(xdev.name, sizeof xdev.name, f[3]);
        xdev.active = atoi(f[4]);
    } else if (!strcmp(f[0], "XB") && n >= 4) {
        xbank.index = atoi(f[1]); xbank.count = bnd(atoi(f[2]), 0, 24);
        char *b[24]; int k = pg_split(f[3], b, 24, PG_SEP);
        for (int i = 0; i < 24; i++) pg_copy(xbank.names[i], 32, i < k ? b[i] : "");
    } else if (!strcmp(f[0], "XP") && n >= 12) {
        int i = atoi(f[1]); if (i < 0 || i >= PG_COLS) return;
        struct xpar *p = &xpar[i]; memset(p, 0, sizeof *p);
        p->valid = 1; pg_copy(p->name, sizeof p->name, f[2]);
        p->min = fin(atof(f[3])); p->max = fin(atof(f[4])); p->value = fin(atof(f[5]));
        if (p->max <= p->min) p->max = p->min + 1;
        pg_copy(p->disp, sizeof p->disp, f[6]); pg_copy(p->unit, sizeof p->unit, f[7]); p->flags = atoi(f[8]);
        p->nitems = pg_list(f[9], p->items, PG_MAXITEMS); pg_list44(f[10], p->images, 24); pg_list44(f[11], p->small, 24);
        p->at = p->ap = -1;   /* the parameter as autom.c names it (track:pid), when the script says */
        if (n >= 13 && sscanf(f[12], "%d:%d", &p->at, &p->ap) != 2) p->at = p->ap = -1;
    } else if (!strcmp(f[0], "XO") && n >= 5) {
        int i = atoi(f[1]); if (i < 0 || i >= 7) return;
        xopt[i].nchoices = pg_list(f[2], xopt[i].choices, 4); xopt[i].active_idx = atoi(f[3]); xopt[i].active = atoi(f[4]);
    } else if (!strcmp(f[0], "XLS") && n >= 2) {
        pg_copy(xsel, sizeof xsel, f[1]);
    } else if (!strcmp(f[0], "XV") && n >= 2) {
        pg_copy(xvis_channel, sizeof xvis_channel, f[1]);
        for (int i = 0; i < PG_COLS; i++) xshrink[i] = n > 2 && f[2][i] == '1';
    } else if (!strcmp(f[0], "XE")) {   /* XE key=value ... */
        nxstate = 0;
        for (int i = 1; i < n && nxstate < 32; i++) {
            char *eq = strchr(f[i], '='); if (!eq) continue; *eq = 0;
            pg_copy(xstate[nxstate].key, 32, f[i]); xstate[nxstate].value = atoi(eq + 1); nxstate++;
        }
    } else if (!strcmp(f[0], "XR") && n >= 3) {
        memset(&xpre, 0, sizeof xpre);
        pg_copy(xpre.id, sizeof xpre.id, f[1]); pg_copy(xpre.state, sizeof xpre.state, f[2]);
        pg_copy(xpre.plugin, sizeof xpre.plugin, n > 3 ? f[3] : ""); pg_copy(xpre.preset, sizeof xpre.preset, n > 4 ? f[4] : "");
        pg_copy(xpre.msg, sizeof xpre.msg, n > 5 ? f[5] : "");
    } else if (!strcmp(f[0], "XM") || !strcmp(f[0], "XMB") || !strcmp(f[0], "XPI")) {
        mp_line(f, n);
    } else if (!strcmp(f[0], "XAN") && n >= 3) {
        int i = atoi(f[1]); if (i < 0 || i >= PG_MAXALL) return;
        pg_copy(xall[i].name, sizeof xall[i].name, f[2]); if (i + 1 > xnall) xnall = i + 1;
    } else if (!strcmp(f[0], "XA") && n >= 3) {
        int i = atoi(f[1]); if (i < 0 || i >= PG_MAXALL) return;
        xall[i].value = fin(atof(f[2])); pg_copy(xall[i].disp, sizeof xall[i].disp, n > 3 ? f[3] : "");
        if (i + 1 > xnall) xnall = i + 1;
    }
}

/* ---- colours ---- */
#define PG_BG 0x1E1E1E
#define PG_LABEL 0x989A98
#define PG_DIAL 0x4A4E4A
#define PG_INACTIVE 0x5D5D5D
static uint32_t pg_color(int index) { return index >= 0 && index < pg_npal ? pg_pal[index] : 0x7C64CF; }
static uint32_t pg_device_color(void) {
    for (int k = 0; k < xnlist; k++) if (!strcmp(xlist[k].id, xsel)) return pg_color(xlist[k].chain_col);
    return pg_color(-1);
}
static double pg_par(const char *name) {   /* a parameter of the whole device by name (visualisations) */
    for (int i = 0; i < xnall; i++) if (!strcmp(xall[i].name, name)) return xall[i].value;
    return 0;
}

/* ---- drawing ---- */
/* an anti-aliased arc: angles in radians, 0 = 3 o'clock, counter-clockwise; drawn from a0 to a1 (a1 > a0) */
static void arc_aa(double cx, double cy, double r, double a0, double a1, double thick, uint32_t c) {
    int x0 = (int)(cx - r - thick - 1), x1 = (int)(cx + r + thick + 2), y0 = (int)(cy - r - thick - 1), y1 = (int)(cy + r + thick + 2);
    for (int y = y0; y < y1; y++) {
        if (y < cly0 || y >= cly1) continue;
        for (int x = x0; x < x1; x++) {
            if (x < clx0 || x >= clx1) continue;
            double dx = x + 0.5 - cx, dy = cy - (y + 0.5), d = sqrt(dx * dx + dy * dy);
            double a = thick / 2 + 0.5 - fabs(d - r);
            if (a <= 0) continue;
            double ang = atan2(dy, dx);
            while (ang < a0) ang += 2 * M_PI;
            while (ang > a0 + 2 * M_PI) ang -= 2 * M_PI;
            double inside = ang <= a1 ? 1 : 0;
            if (!inside) {   /* soft ends: distance past the end along the circle */
                double past = (ang - a1) * d, before = (a0 + 2 * M_PI - ang) * d, e = past < before ? past : before;
                inside = 0.5 - e; if (inside <= 0) continue;
            }
            a *= inside > 1 ? 1 : inside;
            if (a > 1) a = 1;
            canvas[y][x] = blend(canvas[y][x], c, (int)(a * 255));
        }
    }
    mark(x0, y0, x1, y1);
}
/* Push's dial: 270 degrees, open at the bottom, the value arc from the neutral point */
static void pg_dial_w(int cx, int cy, int r, double thick, double v, double neutral, uint32_t col, int active) {
    double start = M_PI * 1.25, span = M_PI * 1.5;   /* from 7:30 clockwise to 4:30 */
    arc_aa(cx, cy, r, start - span, start, thick, PG_DIAL);
    double av = start - span * v, an = start - span * neutral;
    if (fabs(av - an) > 1e-3) arc_aa(cx, cy, r, av < an ? av : an, av < an ? an : av, thick, active ? col : PG_INACTIVE);
}
static void pg_dial(int cx, int cy, int r, double v, double neutral, uint32_t col, int active) { pg_dial_w(cx, cy, r, 2.7, v, neutral, col, active); }

/* ---- layout: where everything of the page goes at the pane's size; drawing and touch both read it ----
 * Compact (Push's height, 213 px) is Push 3's frame x 4/3: 8 columns, the 2 Q-Link banks of 4 side by side, the
 * graphic 104 px tall. The rows of Push 3 (frame 960 x 160) x 4/3: device list 1-18, labels 25-34, small values 45-54,
 * large values 60-89, dials 92-142, track list 146-160. The device list stays at the top and the track list at the
 * bottom in every height; a taller pane gives the height to each bank by what it holds:
 *   a bank under the graphic (one of its columns shows its value small) keeps Push's columns: the graphic grows to the
 *     track list, the other columns' dials double;
 *   a bank free of it becomes a 2 x 2 block in its half (Q-Link 1 2 over 3 4), each parameter a cell with its name on
 *     top, under it the dial as large as the cell allows and the value beside it. */
static int dvx0, dvy0, dvw, dvh;
static int pg_colx(int c) { return dvx0 + (int)((4 + 121 * c) * 4 / 3.0); }       /* Push's button_left + spacing, x 4/3 */
static int pg_lightx(int c) { return dvx0 + (int)((14 + 121 * c) * 4 / 3.0); }    /* Push's light_left: text starts here */
static int pg_colw(void) { return (int)(121 * 4 / 3.0); }
#define PG_CHIP_Y (dvy0 + 1)
#define PG_CHIP_H 24
#define PG_PAR_Y (dvy0 + 33)      /* label line */
#define PG_SMALL_Y (dvy0 + 60)
#define PG_LARGE_Y (dvy0 + 80)
#define PG_DIAL_R 31
#define PG_VIS_Y (dvy0 + 83)      /* the graphic below the small values */
#define PG_TRACKS_H 20            /* the track list, at the bottom of the pane */
#define PG_COMPACT_H 213          /* Push's height x 4/3 */
#define PG_ENTRY_H 30             /* a list entry */
#define PG_ENTRY_W 150            /* a list column in a cell (Push's entry width) */
#define PG_LABEL_DY 7             /* label line below the top of a column or cell */
#define PG_VALUE_H 45             /* font_xlight37's line */
static int pg_tracks_y(void) { return dvy0 + dvh - PG_TRACKS_H; }
static int pg_area_y0(void) { return PG_PAR_Y - PG_LABEL_DY; }   /* the columns (and the gold frame): below the device list */
static int pg_area_y1(void) { return pg_tracks_y() - 3; }        /* .. above the track list */
enum { PG_COLUMN, PG_SMALL, PG_CELL };
struct pg_slot {
    int style, x, y, w, h;            /* the parameter's rectangle: its touch target */
    int lx, ly, tw;                   /* name (and large value) start, label line, text width */
    int vx, vy;                       /* large value (PG_SMALL: the small value's line) */
    int dcx, dcy, dr;                 /* dial */
    int ey, erows, ecols, epitch;     /* list: first entry's line, entries under each other, columns, column pitch */
};
static struct {
    int grid[2];                      /* bank in its 2 x 2 block */
    struct pg_slot s[PG_COLS];
    int gx0, gx1;                     /* the graphic's columns (the banks that keep columns), x range */
    int vy, vh;                       /* the graphic's frame (native graphics are drawn to it, Live's image centred) */
} pgl;
static int pg_shrunk(int c);   /* devvis.c */
static double pg_dial_thick(int r) { return 2.7 * r / PG_DIAL_R; }   /* Push's 2.7 px line at its 31 px radius */
static void pg_layout(void) {
    int y0 = pg_area_y0(), y1 = pg_area_y1(), half = pg_colx(4) - pg_colx(0);
    int cell_h = (y1 - y0) / 2, cell_top = PG_LABEL_DY + font_light19.height + 10, cell_pad = 10;
    /* taller than Push: once a cell of the 2 x 2 block holds a dial twice Push's (from the large detent on) */
    int tall = dvh > PG_COMPACT_H && (cell_h - cell_top - cell_pad) / 2 >= 2 * PG_DIAL_R;
    int col_r = tall ? 2 * PG_DIAL_R : PG_DIAL_R;   /* dials in Push's columns */
    pgl.gx0 = dvx0 + dvw; pgl.gx1 = dvx0;
    for (int b = 0; b < 2; b++) {
        int free = tall;
        for (int c = b * 4; c < b * 4 + 4; c++) if (pg_shrunk(c)) free = 0;
        pgl.grid[b] = free;
        if (!free) {
            int a = b ? pg_colx(4) : dvx0, e = b ? dvx0 + dvw : pg_colx(4);
            if (a < pgl.gx0) pgl.gx0 = a;
            if (e > pgl.gx1) pgl.gx1 = e;
        }
    }
    for (int c = 0; c < PG_COLS; c++) {
        struct pg_slot *s = &pgl.s[c]; memset(s, 0, sizeof *s);
        if (!pgl.grid[c / 4]) {   /* Push's column */
            s->style = pg_shrunk(c) ? PG_SMALL : PG_COLUMN;
            s->x = pg_colx(c); s->y = y0; s->w = pg_colw(); s->h = pg_tracks_y() - y0;
            s->lx = pg_lightx(c); s->ly = PG_PAR_Y; s->tw = pg_colw() - 22;
            s->vx = s->lx; s->vy = s->style == PG_SMALL ? PG_SMALL_Y : PG_LARGE_Y;
            s->dr = col_r; s->dcx = s->lx + 2 + col_r; s->dcy = PG_LARGE_Y + PG_VALUE_H + col_r;
            s->ey = PG_LARGE_Y + 4; s->erows = (pg_tracks_y() - 8 - s->ey) / PG_ENTRY_H; s->ecols = 1; s->epitch = s->tw;
            continue;
        }
        int i = c % 4;   /* the 2 x 2 block: Q-Link 1 2 over 3 4 */
        s->style = PG_CELL;
        s->x = pg_colx(c / 4 * 4) + (i & 1) * (half / 2); s->w = half / 2;
        s->y = y0 + (i >> 1) * cell_h; s->h = i >> 1 ? pg_tracks_y() - s->y : cell_h;
        s->lx = s->x + (pg_lightx(0) - pg_colx(0)); s->ly = s->y + PG_LABEL_DY; s->tw = s->w - 22;
        int bottom = s->y + cell_h - cell_pad;   /* the cell's own height, also in the lower row (the track list below) */
        /* the dial under the name as large as the cell's height allows, with room right of it for a value of Push's
         * column width */
        int top = s->y + cell_top, r = (bottom - top) / 2;
        int r_max = (s->w - (s->lx - s->x) - 24 - (pg_colw() - 22)) / 2;
        s->dr = r < r_max ? r : r_max; s->dcx = s->lx + 2 + s->dr; s->dcy = (top + bottom) / 2;
        s->vx = s->dcx + s->dr + 24; s->vy = s->dcy - PG_VALUE_H / 2;
        s->ey = top + 4; s->erows = (bottom - s->ey + 6) / PG_ENTRY_H;
        s->ecols = (s->w - (s->lx - s->x)) / PG_ENTRY_W; s->epitch = PG_ENTRY_W;
        if (s->erows < 1) s->erows = 1;
        if (s->ecols < 1) s->ecols = 1;
    }
    /* the graphic: from under the small values to the track list (compact: Push's 104 px; a pane shorter than Push's
     * only while the divider moves, clipping the page) */
    pgl.vy = PG_VIS_Y; pgl.vh = y1 - 3 - PG_VIS_Y;
    if (pgl.vh < 104) pgl.vh = 104;
}
/* a list's entries: how many show at once in its slot, and the first (a long list as a window around the current
 * choice, like Push's vertical lists) */
static int pg_list_fit(int c, int n) {
    const struct pg_slot *s = &pgl.s[c];
    int cols = (n + s->erows - 1) / s->erows;
    return s->erows * (cols < 1 ? 1 : cols > s->ecols ? s->ecols : cols);
}
static int pg_list_first(const struct xpar *p, int c) {
    int fit = pg_list_fit(c, p->nitems), cur = (int)lround(p->value - p->min), f = cur - fit / 2;
    if (f > p->nitems - fit) f = p->nitems - fit;
    return f < 0 ? 0 : f;
}
static void pg_entry_pos(int c, int k, int *x, int *y) {   /* entry k of the window: down, then the next column */
    const struct pg_slot *s = &pgl.s[c];
    *x = s->lx + k / s->erows * s->epitch; *y = s->ey + k % s->erows * PG_ENTRY_H;
}
static int pg_slot_at(int x, int y) {   /* the parameter under a finger, -1 none */
    for (int c = 0; c < PG_COLS; c++) {
        const struct pg_slot *s = &pgl.s[c];
        if (x >= s->x && x < s->x + s->w && y >= s->y && y < s->y + s->h) return c;
    }
    return -1;
}

/* the device list in the 8 column slots, like Push: the selected device filled in the device colour */
static void pg_draw_chain(uint32_t dcol) {
    for (int k = 0; k < xnlist && k < PG_COLS; k++) {
        int x = pg_colx(k) + 4, w = pg_colw() - 10, sel = !strcmp(xlist[k].id, xsel);
        uint32_t c = xlist[k].active ? dcol : PG_INACTIVE;
        if (!xlist[k].name[0]) {   /* Push's arrow: more devices to the right */
            int cx = pg_lightx(k) + 6, cy = PG_CHIP_Y + PG_CHIP_H / 2;
            line_aa(cx - 7, cy, cx + 7, cy, c); line_aa(cx + 2, cy - 5, cx + 7, cy, c); line_aa(cx + 2, cy + 5, cx + 7, cy, c);
            continue;
        }
        int tx = pg_lightx(k) + xlist[k].nest * 8;
        if (sel) {
            fill(x, PG_CHIP_Y, w, PG_CHIP_H, c);
            fill(x + w - 9, PG_CHIP_Y + PG_CHIP_H - 9, 6, 2, PG_BG); fill(x + w - 5, PG_CHIP_Y + PG_CHIP_H - 13, 2, 6, PG_BG);   /* Push's corner mark */
        }
        for (int d = 0; d < xlist[k].nest; d++) fill(pg_lightx(k) - 6 + d * 8, PG_CHIP_Y + 6, 2, PG_CHIP_H - 12, sel ? PG_BG : c);
        text_fit(&font_light19, tx, PG_CHIP_Y + (PG_CHIP_H - font_light19.height) / 2, xlist[k].name, sel ? PG_BG : c, w - (tx - x) - 12);
    }
    const char *pn = pg_preset_name();
    int unsupported = xdev.id[0] && !strcmp(xpre.id, xdev.id) && (!strcmp(xpre.state, "format") || !strcmp(xpre.state, "off"));
    if (unsupported && xpre.msg[0] && xnlist < PG_COLS - 1) {   /* why its presets cannot be browsed, where the preset goes */
        int x0 = pg_colx(xnlist) + 16, x1 = dvx0 + dvw - 14, ty = PG_CHIP_Y + (PG_CHIP_H - font_light19.height) / 2;
        int w = text_width(&font_light19, xpre.msg);
        if (w > x1 - x0) w = x1 - x0;
        text_fit(&font_light19, x1 - w, ty, xpre.msg, PG_INACTIVE + 0x1A1A1A, x1 - x0);
    } else if (pn[0] && xnlist < PG_COLS - 1) {   /* the plug-in's preset (Live cannot show it): in the row's free columns */
        int x0 = pg_colx(xnlist) + 16, x1 = dvx0 + dvw - 14, ty = PG_CHIP_Y + (PG_CHIP_H - font_light19.height) / 2;
        int lw = text_width(&font_light19, "Preset"), nw = text_width(&font_light19, pn), room = x1 - x0 - lw - 12;
        if (room > 40) {
            if (nw > room) nw = room;
            int x = x1 - nw;
            text(&font_light19, x - lw - 12, ty, "Preset", PG_INACTIVE + 0x1A1A1A);
            text_fit(&font_light19, x, ty, pn, dcol, room);
        }
    }
}
/* the track list (Push's bottom row): 8 tracks around the selected one, a line in each track's colour */
static int pg_track_window(int *ids) {
    int n = 0, sel = -1, all[MAX_TRACKS];
    for (int i = 0; i < song.nt; i++) if (song.t[i].kind == 't' || song.t[i].kind == 'g') { if (i == tp.sel) sel = n; all[n++] = i; }
    int first = sel < 0 ? 0 : sel - 3;
    if (first > n - PG_COLS) first = n - PG_COLS;
    if (first < 0) first = 0;
    int k = 0;
    for (int i = first; i < n && k < PG_COLS; i++) ids[k++] = all[i];
    return k;
}
static void pg_draw_tracks(void) {
    int ids[PG_COLS], n = pg_track_window(ids), y = pg_tracks_y();
    for (int k = 0; k < n; k++) {
        const struct m_track *t = &song.t[ids[k]];
        uint32_t c = pg_lift(t->color);
        int x = pg_colx(k) + 4, w = pg_colw() - 10, sel = ids[k] == tp.sel;
        fill(x, y, w, sel ? 3 : 2, c);
        int tx = pg_lightx(k);
        if (t->kind == 'g') { for (int b = 0; b < 3; b++) fill(tx + b * 4, y + 5, 2, 12, c); tx += 16; }
        text_fit(&font_light19, tx, y - 2, t->name, sel ? 0xFFFFFF : c, w - (tx - x) - 4);   /* caps on Push rows 148-159 */
    }
}
static void pg_draw_param(int c, uint32_t dcol) {
    struct xpar *p = &xpar[c];
    const struct pg_slot *s = &pgl.s[c];
    if (!p->valid || !p->name[0]) return;
    int x = s->lx, maxw = s->tw;
    int active = (p->flags & 8) && xdev.active && (p->flags & 1);
    uint32_t vcol = active ? dcol : PG_INACTIVE;
    if (c == pg_touch_col || (pg_qlink_touch && c >= qbank * 4 && c < qbank * 4 + 4 && (pg_qlink_touch >> (c - qbank * 4) & 1))) vcol = 0xFFFFFF;
    text_fit(&font_light19, x, s->ly, p->name, PG_LABEL, maxw);
    if (p->flags & 2) am_mark(s->x + s->w - 14, s->ly + 10, p->flags & 4 ? 2 : 1, 4);   /* automated red, overridden grey */
    if (p->nitems > 0 || (p->flags & 16)) {   /* a list: every choice, the current one lit (none: an empty list) */
        int cur = (int)lround(p->value - p->min);
        if (s->style == PG_SMALL) {   /* one line, like Push 3: every choice when they fit ("1 2 S Mix"), else the current one */
            int total = 0;
            for (int k = 0; k < p->nitems; k++) total += text_width(&font_light19, p->items[k]) + 10;
            if (total - 10 <= maxw) {
                int xx = x;
                for (int k = 0; k < p->nitems; k++) {
                    text(&font_light19, xx, s->vy, p->items[k], k == cur ? vcol : PG_INACTIVE);
                    xx += text_width(&font_light19, p->items[k]) + 10;
                }
            } else if (cur >= 0 && cur < p->nitems) text_fit(&font_light19, x, s->vy, p->items[cur], vcol, maxw);
        } else {   /* under each other (in a cell: then in the next column); a long list as a window around the choice */
            int first = pg_list_first(p, c), fit = pg_list_fit(c, p->nitems);
            int ew = s->style == PG_CELL ? s->epitch - 16 : maxw;
            for (int k = first; k < p->nitems && k < first + fit; k++) {
                int ex, ey; pg_entry_pos(c, k - first, &ex, &ey);
                if (k == cur) rbox(ex - 6, ey - 3, ew + 6, 28, 3, active ? dcol : PG_INACTIVE);
                text_fit(&font_light19, ex, ey, p->items[k][0] ? p->items[k] : "-", k == cur ? 0x1E1E1E : PG_LABEL, ew - 4);
            }
        }
        return;
    }
    double v = (p->value - p->min) / (p->max - p->min);
    double neutral = p->min <= 0 && p->max >= 0 ? (0 - p->min) / (p->max - p->min) : 0;
    if (s->style == PG_SMALL) {
        char buf[64]; snprintf(buf, sizeof buf, "%s%s%s", p->disp, p->unit[0] ? " " : "", p->unit);
        text_fit(&font_light19, x, s->vy, buf, vcol, maxw);
        return;
    }
    int vw = s->vx == x ? maxw : s->x + s->w - 10 - s->vx;   /* the value under the name, or beside the dial */
    text_fit(&font_xlight37, s->vx - 2, s->vy, p->disp, vcol, vw);
    if (p->unit[0]) {
        int w = text_width(&font_xlight37, p->disp);
        if (w + 8 + text_width(&font_light19, p->unit) <= vw)
            text(&font_light19, s->vx + w + 6, s->vy + font_xlight37.ascent - font_light19.ascent, p->unit, vcol);
    }
    pg_dial_w(s->dcx, s->dcy, s->dr, pg_dial_thick(s->dr), v < 0 ? 0 : v > 1 ? 1 : v, neutral, active ? dcol : PG_INACTIVE, active);
}
/* the gold frame: the 4 parameters the Q-Links turn (their columns, or their 2 x 2 block: the same half) */
static void pg_draw_frame(void) {
    int any = 0;
    for (int c = 0; c < PG_COLS; c++) any |= xpar[c].valid && xpar[c].name[0];
    if (!any) return;   /* nothing to turn */
    int fx = pg_colx(qbank * 4) + 2, fw = pg_colx(qbank * 4 + 4) - pg_colx(qbank * 4) - 6;
    rframe(fx, pg_area_y0(), fw, pg_area_y1() - pg_area_y0(), 6, 2, 0xC8A040);
}
static void pg_draw_visual(uint32_t dcol);   /* the device's graphic: devvis.c */
static void pg_draw(int x0, int y0, int w, int h) {
    dvx0 = x0; dvy0 = y0; dvw = w; dvh = h;
    fill(x0, y0, w, h, PG_BG);
    if (!pg_have) return;
    pg_layout();
    uint32_t dcol = pg_device_color();
    clip_set(x0, y0, x0 + w, y0 + h);
    pg_draw_chain(dcol);
    if (mp_ready()) {   /* the panel between the device list and the track list */
        mp_draw(x0 + 8, pg_area_y0(), x0 + w - 8, pg_area_y1(), dcol);
        pg_draw_tracks();
        clip_reset();
        return;
    }
    pg_draw_visual(dcol);
    for (int c = 0; c < PG_COLS; c++) pg_draw_param(c, dcol);
    pg_draw_tracks();
    pg_draw_frame();
    clip_reset();
}

/* ---- input ---- */
static int pg_hit_col(int x) { int c = (int)((x - dvx0) * 3.0 / 4 - 4) / 121; return c < 0 ? 0 : c >= PG_COLS ? PG_COLS - 1 : c; }
static int pg_drag_y, pg_drag_acc;
static int pg_chip = -1, pg_chip_x0, pg_chip_dx;   /* a finger on the device list (chip index), how far it moved */
static int pg_touch_down(int x, int y) {
    if (!pg_have) return 0;
    pg_layout();   /* the page as last drawn (its data may have changed since) */
    if (y < pg_area_y0()) {   /* the device list: a tap selects, a sideways drag of the selected device moves it */
        int k = pg_hit_col(x);
        pg_chip = k < xnlist ? k : -1; pg_chip_x0 = x;
        return 1;
    }
    if (y >= pg_tracks_y()) {   /* the track list: select that track */
        int ids[PG_COLS], n = pg_track_window(ids), k = pg_hit_col(x);
        if (k < n) sel_track(ids[k]);
        return 1;
    }
    if (mp_ready()) { pg_mp_finger = mp_touch_down(x, y); return 1; }
    int c = pg_slot_at(x, y);
    if (c < 0) return 1;
    struct xpar *p = &xpar[c];
    const struct pg_slot *s = &pgl.s[c];
    if (!p->valid) return 1;
    if (p->nitems > 0 && s->style != PG_SMALL) {   /* a list entry (of the window shown): pick it */
        int fit = pg_list_fit(c, p->nitems), ncols = fit / s->erows, row = (y - (s->ey - 4)) / PG_ENTRY_H;
        int col = (x - (s->lx - 6)) / s->epitch;   /* the slot's whole width: its outer columns reach its edges */
        if (x < s->lx - 6) col = 0;
        if (col > ncols - 1) col = ncols - 1;
        int k = pg_list_first(p, c) + col * s->erows + row;
        if (y >= s->ey - 4 && row < s->erows && k < p->nitems)
            live_cmd("xp %d %.6f", c, p->nitems > 1 ? (double)k / (p->nitems - 1) : 0.0);
        return 1;
    }
    pg_touch_col = c; pg_drag_y = y; pg_drag_acc = 0;
    live_cmd("xpt %d 1", c);
    pg_changed();
    return 1;
}
static void pg_touch_move(int x, int y) {
    if (pg_mp_finger) { mp_touch_move(x, y); return; }
    if (pg_chip >= 0) { pg_chip_dx = x - pg_chip_x0; pg_changed(); return; }
    if (pg_touch_col < 0) return;
    int d = pg_drag_y - y;   /* up = more */
    pg_drag_acc += d; pg_drag_y = y;
    int steps = pg_drag_acc / 3;   /* 3 px per step */
    if (steps) { live_cmd("xpd %d %d", pg_touch_col, steps); pg_drag_acc -= steps * 3; }
}
static void pg_touch_up(void) {
    if (pg_mp_finger) { pg_mp_finger = 0; mp_touch_up(); return; }
    if (pg_chip >= 0) {
        int k = pg_chip, steps = (int)lround(pg_chip_dx / (double)pg_colw());
        pg_chip = -1; pg_chip_dx = 0;
        if (steps && !strcmp(xlist[k].id, xsel)) live_cmd("xmv %d", steps);           /* the selected device moves */
        else if (abs(steps) == 0) { if (xlist[k].name[0]) live_cmd("xd %s", xlist[k].id); else pg_wheel(1); }   /* a tap */
        pg_changed();
        return;
    }
    if (pg_touch_col >= 0) live_cmd("xpt %d 0", pg_touch_col);
    pg_touch_col = -1; pg_changed();
}
static int pg_qacc[PG_COLS];
static void pg_qlink(int q, int delta) {   /* lists step one entry per 5 detents (Push's feel), values every detent */
    int c = qbank * 4 + q;
    if (c < 0 || c >= PG_COLS) return;
    if (xpar[c].nitems > 0) {
        for (int s = detent_steps(&pg_qacc[c], delta, 5); s; s -= s > 0 ? 1 : -1) live_cmd("xpd %d %d", c, s > 0 ? 1 : -1);
        return;
    }
    live_cmd("xpd %d %d", c, delta);
}
static void pg_qlink_touch_set(int q, int on) {
    int was = pg_qlink_touch >> q & 1;
    if (on) pg_qlink_touch |= 1 << q; else pg_qlink_touch &= ~(1 << q);
    if (was != on) { live_cmd("xpt %d %d", qbank * 4 + q, on); pg_changed(); }
}
static void pg_wheel(int d) {   /* the wheel steps through the chain */
    int cur = -1, n = 0, ids[PG_MAXLIST];
    for (int k = 0; k < xnlist; k++) if (xlist[k].name[0]) { if (!strcmp(xlist[k].id, xsel)) cur = n; ids[n++] = k; }
    if (!n) return;
    int t = cur < 0 ? 0 : cur + (d > 0 ? 1 : -1);
    if (t < 0 || t >= n) return;
    live_cmd("xd %s", xlist[ids[t]].id);
}
