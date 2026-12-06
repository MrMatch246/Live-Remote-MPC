/* lrmpc: the MPC end of Live Remote. Runs while the MPC app (acvs.service) is stopped and owns the hardware:
 *  - display (DRM dumb buffer) and touchscreen: the frame (ui.c) and its views (view_*.c)
 *  - network: the Mac's helper (lrhelper) relays the LiveRemote script's state and the commands, see
 *    common/lr_proto.h; the pads go to lrhelper's MIDI port (pads.c), Live's device images come from it (devvis.c)
 *  - front panel (/dev/snd/midiC0D0): buttons, Q-Links, wheel and pads, see mapping/panel_map.md
 * Exit: Home > Exit Live Remote, or SIGTERM.
 *
 * Release and development builds (mpc/build.sh [--dev]): LR_DEV adds what only development uses, never a release:
 * the test hooks (LR_PORT_TEST: keys, touches, screenshots, state and perf queries for the test tools),
 * the front-panel mapping mode (lrmpc --map), packet recording (LR_DUMP=<file>) and traces (LR_TRACE). The test host
 * is built with it. */
#include <arpa/inet.h>
#ifndef LR_HOST   /* LR_HOST: the test build on the Mac, no hardware */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/input.h>
#include <ucontext.h>
#else
#include "host_compat.h"
#endif
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <math.h>
#include "../common/lr_proto.h"

struct glyph { int off; short w, h, x0, y0, adv; };
struct font { const unsigned char *px; const struct glyph *g; int ascent, height; };
#include "btvol.h"
#include "font_small.h"
#include "font_big.h"
#include "font_light13.h"   /* small labels: the Song's automation choosers, devvis.c, the Session */
#include "icons.h"

#define SW 1280
#define SH 800
static int lower_y;   /* the arrangement's and the piano roll's top: the Song / Clip view sets it to its pane */
#define LOWER_Y lower_y

/* a short message in the status bar (in place of the wheel / Q-Link line) for actions with no visible result */
static char toast_msg[160]; static double toast_t;
static double now_s(void);
static int model_dirty;
static void toast(const char *m) { snprintf(toast_msg, sizeof toast_msg, "%s", m); toast_t = now_s(); model_dirty = 1; }

/* numbers from the network are checked once, where they are parsed: a damaged line must not reach drawing code as
 * NaN, as a beat position past any song or as an index outside the tables */
static double fin(double v) { return isfinite(v) ? (v > 1e6 ? 1e6 : v < -1e6 ? -1e6 : v) : 0; }
static int bnd(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static double perf_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
#ifdef LR_HOST
static double host_clock = 1000.0;   /* the test host's virtual clock */
static double now_s(void) { return host_clock; }
static void host_out(const char *kind, const char *fmt, ...);   /* what would leave lrmpc, for the tests */
#else
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
#endif

/* ---------------- display ---------------- */
static uint32_t canvas[SH][SW];          /* landscape XRGB */
static uint32_t *fbmem; static uint32_t fb_pitch_px; static int rotated;
/* what changed since the last present: a few rectangles (one bounding box would turn the status bar and a playhead
 * column into most of the screen); a new one joins any it overlaps or nearly touches, the list full: the one it
 * grows least */
#define NDIRTY 12
static struct drect { int x0, y0, x1, y1; } dirty[NDIRTY];
static int ndirty;

/* drawing is clipped to a rectangle (the whole screen unless a view or a menu sliding in narrows it), inside the limit
 * of a region redraw (ui_draw_region: only that rectangle of the frame is drawn again) */
static int clx0, cly0, clx1 = SW, cly1 = SH;
static int limx0, limy0, limx1 = SW, limy1 = SH;
static void mark(int x0, int y0, int x1, int y1) {   /* clamped to the clip: nothing outside it changed */
    if (x0 < clx0) x0 = clx0; if (y0 < cly0) y0 = cly0; if (x1 > clx1) x1 = clx1; if (y1 > cly1) y1 = cly1;
    if (x1 <= x0 || y1 <= y0) return;
    struct drect r = {x0, y0, x1, y1};
    for (;;) {   /* join every rectangle it meets (8 px apart counts), until none is left to join */
        int j = -1;
        for (int i = 0; i < ndirty; i++)
            if (r.x0 <= dirty[i].x1 + 8 && dirty[i].x0 <= r.x1 + 8 && r.y0 <= dirty[i].y1 + 8 && dirty[i].y0 <= r.y1 + 8) { j = i; break; }
        if (j < 0) break;
        if (dirty[j].x0 < r.x0) r.x0 = dirty[j].x0; if (dirty[j].y0 < r.y0) r.y0 = dirty[j].y0;
        if (dirty[j].x1 > r.x1) r.x1 = dirty[j].x1; if (dirty[j].y1 > r.y1) r.y1 = dirty[j].y1;
        dirty[j] = dirty[--ndirty];
    }
    if (ndirty < NDIRTY) { dirty[ndirty++] = r; return; }
    int best = 0; long grow = -1;
    for (int i = 0; i < ndirty; i++) {
        long ux0 = r.x0 < dirty[i].x0 ? r.x0 : dirty[i].x0, uy0 = r.y0 < dirty[i].y0 ? r.y0 : dirty[i].y0;
        long ux1 = r.x1 > dirty[i].x1 ? r.x1 : dirty[i].x1, uy1 = r.y1 > dirty[i].y1 ? r.y1 : dirty[i].y1;
        long g = (ux1 - ux0) * (uy1 - uy0) - (long)(dirty[i].x1 - dirty[i].x0) * (dirty[i].y1 - dirty[i].y0);
        if (grow < 0 || g < grow) { grow = g; best = i; }
    }
    struct drect b = dirty[best]; dirty[best] = dirty[--ndirty];
    mark(r.x0 < b.x0 ? r.x0 : b.x0, r.y0 < b.y0 ? r.y0 : b.y0, r.x1 > b.x1 ? r.x1 : b.x1, r.y1 > b.y1 ? r.y1 : b.y1);
}
/* a list of rectangles to draw again (a view's damage), as mark() keeps them: one that meets another (8 px apart
 * counts) joins it, the list full: the one it grows least. Clipped to the box (x0, y0, x1, y1) first. */
static void rects_add(int (*rl)[4], int *n, int max, const int *box, int x0, int y0, int x1, int y1) {
    if (x0 < box[0]) x0 = box[0]; if (y0 < box[1]) y0 = box[1]; if (x1 > box[2]) x1 = box[2]; if (y1 > box[3]) y1 = box[3];
    if (x1 <= x0 || y1 <= y0 || max <= 0) return;
    for (;;) {
        int j = -1;
        for (int i = 0; i < *n; i++)
            if (x0 <= rl[i][2] + 8 && rl[i][0] <= x1 + 8 && y0 <= rl[i][3] + 8 && rl[i][1] <= y1 + 8) { j = i; break; }
        if (j < 0) break;
        if (rl[j][0] < x0) x0 = rl[j][0]; if (rl[j][1] < y0) y0 = rl[j][1];
        if (rl[j][2] > x1) x1 = rl[j][2]; if (rl[j][3] > y1) y1 = rl[j][3];
        (*n)--; memcpy(rl[j], rl[*n], sizeof rl[0]);
    }
    if (*n < max) { rl[*n][0] = x0; rl[*n][1] = y0; rl[*n][2] = x1; rl[*n][3] = y1; (*n)++; return; }
    int best = 0; long grow = -1;
    for (int i = 0; i < *n; i++) {
        long ux0 = x0 < rl[i][0] ? x0 : rl[i][0], uy0 = y0 < rl[i][1] ? y0 : rl[i][1];
        long ux1 = x1 > rl[i][2] ? x1 : rl[i][2], uy1 = y1 > rl[i][3] ? y1 : rl[i][3];
        long g = (ux1 - ux0) * (uy1 - uy0) - (long)(rl[i][2] - rl[i][0]) * (rl[i][3] - rl[i][1]);
        if (grow < 0 || g < grow) { grow = g; best = i; }
    }
    int b[4]; memcpy(b, rl[best], sizeof b); (*n)--; memcpy(rl[best], rl[*n], sizeof rl[0]);
    rects_add(rl, n, max, box, x0 < b[0] ? x0 : b[0], y0 < b[1] ? y0 : b[1], x1 > b[2] ? x1 : b[2], y1 > b[3] ? y1 : b[3]);
}

/* where a frame's time goes (the 'F' test hook): seconds and counts since the last ask */
static struct { double t0, busy, draw, present, partial, rx; long frames, draws, presents, px, partials; double max_frame;
                double in_t, lat, lat_max; long lat_n; } perf;   /* in_t: the first input not yet on screen */
static double last_input_t;   /* the last key, wheel, Q-Link or touch: full frames come faster while someone works */
static double perf_now(void);
static double now_s(void);
static void perf_input(void) { if (!perf.in_t) perf.in_t = perf_now(); last_input_t = now_s(); }
static struct { char kind[4]; long n; } perf_dk[12];   /* the state lines that started a full redraw, by kind */
static void perf_dirty(const char *line) {
    char k[4] = {0}; for (int i = 0; i < 3 && line[i] && line[i] != ' ' && line[i] != '\t'; i++) k[i] = line[i];
    for (int i = 0; i < 12; i++) {
        if (!perf_dk[i].kind[0]) { memcpy(perf_dk[i].kind, k, 4); perf_dk[i].n = 1; return; }
        if (!memcmp(perf_dk[i].kind, k, 4)) { perf_dk[i].n++; return; }
    }
}
/* the canvas to the screen. The MPC's panel is 800 x 1280 portrait: landscape (x, y) lives at buffer row 1279 - x, column
 * y. Copied in 16 x 64 tiles, so the canvas rows read stay in the cache (column by column, every pixel was a cache miss:
 * a full frame took ~14 ms on the MPC) */
static void present_rect(int x0, int y0, int x1, int y1) {
    if (rotated) {
        for (int ty = y0; ty < y1; ty += 64) {
            int ty1 = ty + 64 < y1 ? ty + 64 : y1;
            for (int tx = x0; tx < x1; tx += 16) {
                int tx1 = tx + 16 < x1 ? tx + 16 : x1;
                for (int x = tx; x < tx1; x++) {
                    uint32_t *row = fbmem + (size_t)(SW - 1 - x) * fb_pitch_px;
                    for (int y = ty; y < ty1; y++) row[y] = canvas[y][x];
                }
            }
        }
    } else {
        for (int y = y0; y < y1; y++)
            memcpy(fbmem + (size_t)y * fb_pitch_px + x0, &canvas[y][x0], (size_t)(x1 - x0) * 4);
    }
}
static void present(void) {
    if (!ndirty) return;
    double pt = perf_now();
    for (int i = 0; i < ndirty; i++) {
        struct drect *r = &dirty[i];
        perf.presents++; perf.px += (long)(r->x1 - r->x0) * (r->y1 - r->y0);
        present_rect(r->x0, r->y0, r->x1, r->y1);
    }
    ndirty = 0;
    perf.present += perf_now() - pt;
}

#ifdef LR_HOST
static int drm_open(void) { static uint32_t mem[SH * SW]; fbmem = mem; fb_pitch_px = SW; rotated = 0; return 0; }
#else
static int drm_open(void) {
    for (int i = 0; i < 4; i++) {
        char p[32]; snprintf(p, sizeof p, "/dev/dri/card%d", i);
        int fd = open(p, O_RDWR | O_CLOEXEC); if (fd < 0) continue;
        ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
        struct drm_mode_card_res r; memset(&r, 0, sizeof r);
        if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r) || !r.count_connectors || !r.count_crtcs) { close(fd); continue; }
        uint32_t conns[16], crtcs[16], encs[16], fbs[16];
        r.count_connectors = r.count_connectors > 16 ? 16 : r.count_connectors;
        r.count_crtcs = r.count_crtcs > 16 ? 16 : r.count_crtcs;
        r.count_encoders = r.count_encoders > 16 ? 16 : r.count_encoders;
        r.count_fbs = r.count_fbs > 16 ? 16 : r.count_fbs;
        r.connector_id_ptr = (uintptr_t)conns; r.crtc_id_ptr = (uintptr_t)crtcs;
        r.encoder_id_ptr = (uintptr_t)encs; r.fb_id_ptr = (uintptr_t)fbs;
        if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r)) { close(fd); continue; }
        for (uint32_t c = 0; c < r.count_connectors; c++) {
            struct drm_mode_modeinfo modes[32]; struct drm_mode_get_connector gc; memset(&gc, 0, sizeof gc);
            gc.connector_id = conns[c];
            if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc) || gc.connection != 1 || !gc.count_modes) continue;
            gc.count_modes = gc.count_modes > 32 ? 32 : gc.count_modes; gc.modes_ptr = (uintptr_t)modes;
            gc.count_props = 0; gc.count_encoders = 0;
            if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc)) continue;
            uint32_t crtc_id = crtcs[0];
            if (gc.encoder_id) {
                struct drm_mode_get_encoder ge; memset(&ge, 0, sizeof ge); ge.encoder_id = gc.encoder_id;
                if (!ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &ge) && ge.crtc_id) crtc_id = ge.crtc_id;
            }
            struct drm_mode_modeinfo mode = modes[0];
            struct drm_mode_create_dumb cd; memset(&cd, 0, sizeof cd);
            cd.width = mode.hdisplay; cd.height = mode.vdisplay; cd.bpp = 32;
            if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { perror("create_dumb"); return -1; }
            struct drm_mode_fb_cmd fc; memset(&fc, 0, sizeof fc);
            fc.width = mode.hdisplay; fc.height = mode.vdisplay; fc.pitch = cd.pitch; fc.bpp = 32; fc.depth = 24; fc.handle = cd.handle;
            if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fc)) { perror("addfb"); return -1; }
            struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
            if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { perror("map_dumb"); return -1; }
            fbmem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)md.offset);
            if (fbmem == MAP_FAILED) { perror("mmap"); return -1; }
            memset(fbmem, 0, cd.size);
            fb_pitch_px = cd.pitch / 4;
            rotated = mode.vdisplay > mode.hdisplay;
            struct drm_mode_crtc sc; memset(&sc, 0, sizeof sc);
            sc.set_connectors_ptr = (uintptr_t)&gc.connector_id; sc.count_connectors = 1;
            sc.crtc_id = crtc_id; sc.fb_id = fc.fb_id; sc.mode = mode; sc.mode_valid = 1;
            if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) { perror("setcrtc"); return -1; }
            fprintf(stderr, "display %s: %ux%u %s\n", p, mode.hdisplay, mode.vdisplay, rotated ? "(rotated)" : "");
            return fd;
        }
        close(fd);
    }
    return -1;
}
#endif

static void clip_set(int x0, int y0, int x1, int y1) {
    clx0 = x0 < limx0 ? limx0 : x0; cly0 = y0 < limy0 ? limy0 : y0; clx1 = x1 > limx1 ? limx1 : x1; cly1 = y1 > limy1 ? limy1 : y1;
}
static void clip_reset(void) { clx0 = limx0; cly0 = limy0; clx1 = limx1; cly1 = limy1; }
static void lim_set(int x0, int y0, int x1, int y1) {
    limx0 = x0 < 0 ? 0 : x0; limy0 = y0 < 0 ? 0 : y0; limx1 = x1 > SW ? SW : x1; limy1 = y1 > SH ? SH : y1; clip_reset();
}
static int lim_hits(int x0, int y0, int x1, int y1) { return x0 < limx1 && x1 > limx0 && y0 < limy1 && y1 > limy0; }
static void fill(int x0, int y0, int w, int h, uint32_t c) {
    int x1 = x0 + w, y1 = y0 + h;
    if (x0 < clx0) x0 = clx0; if (y0 < cly0) y0 = cly0; if (x1 > clx1) x1 = clx1; if (y1 > cly1) y1 = cly1;
    if (x1 <= x0 || y1 <= y0) return;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) canvas[y][x] = c;
    mark(x0, y0, x1, y1);
}

static uint32_t blend(uint32_t bg, uint32_t fg, int a) {
    uint32_t r = ((fg >> 16 & 255) * a + (bg >> 16 & 255) * (255 - a)) / 255;
    uint32_t g = ((fg >> 8 & 255) * a + (bg >> 8 & 255) * (255 - a)) / 255;
    uint32_t b = ((fg & 255) * a + (bg & 255) * (255 - a)) / 255;
    return r << 16 | g << 8 | b;
}

/* rounded box with smooth corners (r = radius); outline only when line > 0 */
static void rbox_ex(int x0, int y0, int w, int h, int r, uint32_t c, int line) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int ya = y0 < cly0 ? cly0 : y0, yb = y0 + h > cly1 ? cly1 : y0 + h, xa = x0 < clx0 ? clx0 : x0, xb = x0 + w > clx1 ? clx1 : x0 + w;
    for (int y = ya; y < yb; y++) {
        for (int x = xa; x < xb; x++) {
            double dx = 0, dy = 0;   /* distance into the corner square */
            if (x < x0 + r) dx = x0 + r - (x + 0.5); else if (x >= x0 + w - r) dx = (x + 0.5) - (x0 + w - r);
            if (y < y0 + r) dy = y0 + r - (y + 0.5); else if (y >= y0 + h - r) dy = (y + 0.5) - (y0 + h - r);
            double d = (dx > 0 && dy > 0) ? sqrt(dx * dx + dy * dy) : 0;
            double a = d > 0 ? r + 0.5 - d : 1;   /* coverage at the rounded edge */
            if (line > 0) {   /* ring: inside the outer edge and outside the inner one */
                double inner;
                if (d > 0) inner = d - (r - line) + 0.5;
                else {
                    int ex = x - x0, ey = y - y0, e = ex < ey ? ex : ey;
                    if (w - 1 - ex < e) e = w - 1 - ex;
                    if (h - 1 - ey < e) e = h - 1 - ey;
                    inner = e < line ? 1 : 0;
                }
                if (inner < a) a = inner;
            }
            if (a <= 0) continue;
            if (a >= 1) canvas[y][x] = c; else canvas[y][x] = blend(canvas[y][x], c, (int)(a * 255));
        }
    }
    mark(x0, y0, x0 + w, y0 + h);
}
static void rbox(int x, int y, int w, int h, int r, uint32_t c) { rbox_ex(x, y, w, h, r, c, 0); }
static void rframe(int x, int y, int w, int h, int r, int line, uint32_t c) { rbox_ex(x, y, w, h, r, c, line); }
static void circle(int cx, int cy, double rad, uint32_t c, double line) {   /* disc, or ring when line > 0 */
    int x0 = (int)(cx - rad - 1), x1 = (int)(cx + rad + 2), y0 = (int)(cy - rad - 1), y1 = (int)(cy + rad + 2);
    for (int y = y0 < cly0 ? cly0 : y0; y < y1 && y < cly1; y++) {
        for (int x = x0 < clx0 ? clx0 : x0; x < x1 && x < clx1; x++) {
            double d = sqrt((x + 0.5 - cx) * (x + 0.5 - cx) + (y + 0.5 - cy) * (y + 0.5 - cy));
            double a = rad + 0.5 - d;
            if (line > 0) { double b = d - (rad - line) + 0.5; if (b < a) a = b; }
            if (a <= 0) continue;
            canvas[y][x] = a >= 1 ? c : blend(canvas[y][x], c, (int)(a * 255));
        }
    }
    mark(x0, y0, x1, y1);
}
static void line_aa(double x0, double y0, double x1, double y1, uint32_t c) {   /* thin line, 1.5 px */
    double len = hypot(x1 - x0, y1 - y0);
    if (!(len < 4 * SW)) return;   /* NaN or off any screen */
    int n = (int)(len * 2) + 1;
    for (int i = 0; i <= n; i++) {
        double t = (double)i / n, x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;
        int ix = (int)x, iy = (int)y;
        if (ix >= clx0 && ix < clx1 && iy >= cly0 && iy < cly1) canvas[iy][ix] = blend(canvas[iy][ix], c, 200);
    }
    mark((int)fmin(x0, x1) - 1, (int)fmin(y0, y1) - 1, (int)fmax(x0, x1) + 2, (int)fmax(y0, y1) + 2);
}

/* ---- icons: 40 px alpha masks, tinted and scaled (bilinear) ---- */
static void draw_icon(int id, int x, int y, int size, uint32_t col) {
    if (id < 0 || id >= ICON_COUNT) return;
    const unsigned char *m = icon_px[id];
    if (x >= clx1 || y >= cly1 || x + size <= clx0 || y + size <= cly0) return;
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            int px = x + i, py = y + j;
            if (px < clx0 || px >= clx1 || py < cly0 || py >= cly1) continue;
            double u = (i + 0.5) * ICON_SIZE / size - 0.5, v = (j + 0.5) * ICON_SIZE / size - 0.5;
            int u0 = (int)floor(u), v0 = (int)floor(v); double fu = u - u0, fv = v - v0;
            #define PX(a, b) ((a) < 0 || (a) >= ICON_SIZE || (b) < 0 || (b) >= ICON_SIZE ? 0 : m[(b) * ICON_SIZE + (a)])
            double a = PX(u0, v0) * (1 - fu) * (1 - fv) + PX(u0 + 1, v0) * fu * (1 - fv) + PX(u0, v0 + 1) * (1 - fu) * fv + PX(u0 + 1, v0 + 1) * fu * fv;
            #undef PX
            if (a > 0.5) canvas[py][px] = blend(canvas[py][px], col, (int)a);
        }
    mark(x, y, x + size, y + size);
}

/* a character's glyph: printable ASCII, and from UTF-8 the middle dot, en dash and ellipsis (make_font.py's glyphs
 * 95-97); *len: the bytes it takes. Any other character takes its bytes and draws nothing (NULL). */
static const struct glyph *glyph_of(const struct font *f, const char *s, int *len) {
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) { *len = 1; return u[0] >= 32 && u[0] < 127 ? &f->g[u[0] - 32] : NULL; }
    if (u[0] == 0xC2 && u[1] == 0xB7) { *len = 2; return &f->g[95]; }                            /* · */
    if (u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0x93 || u[2] == 0xA6)) { *len = 3; return &f->g[u[2] == 0x93 ? 96 : 97]; }   /* – … */
    int n = u[0] >= 0xF0 ? 4 : u[0] >= 0xE0 ? 3 : u[0] >= 0xC0 ? 2 : 1;
    for (int i = 1; i < n; i++) if (!u[i]) { n = i; break; }   /* never past the end */
    *len = n;
    return NULL;
}
static int text_width(const struct font *f, const char *s) {
    int w = 0, l;
    for (; *s; s += l) { const struct glyph *g = glyph_of(f, s, &l); if (g) w += g->adv; }
    return w;
}

/* text cut to max_w pixels (whole characters only), ending on an ellipsis when cut */
#define TEXT_ELLIPSIS "\xE2\x80\xA6"
static void text(const struct font *f, int x, int y, const char *s, uint32_t col);
/* Help's test (the test host's helpcheck): while text_cut_watch is on, every cut line is counted and the first kept */
static int text_cut_watch, text_cut_n;
static char text_cut_s[8][120];
static void text_cut_add(const char *s) {
    if (!text_cut_watch) return;
    if (text_cut_n < 8) snprintf(text_cut_s[text_cut_n], sizeof text_cut_s[0], "%s", s);
    text_cut_n++;
}
static void text_fit(const struct font *f, int x, int y, const char *s, uint32_t col, int max_w) {
    char buf[160]; int w = 0, n = 0, l, ends[160], ne = 0;   /* ends: where each character ends in buf */
    while (s[n]) {
        const struct glyph *g = glyph_of(f, s + n, &l);
        int adv = g ? g->adv : 0;
        if (w + adv > max_w || n + l > (int)sizeof buf - 5) break;
        memcpy(buf + n, s + n, (size_t)l); n += l; w += adv; ends[ne++] = n;
    }
    if (s[n]) {   /* cut: whole characters off until the ellipsis fits */
        text_cut_add(s);
        int el = text_width(f, TEXT_ELLIPSIS);
        while (ne > 0 && w + el > max_w) {
            int from = ne > 1 ? ends[ne - 2] : 0;
            const struct glyph *g = glyph_of(f, buf + from, &l); if (g) w -= g->adv;
            n = from; ne--;
        }
        while (n > 0 && buf[n - 1] == ' ') n--;
        memcpy(buf + n, TEXT_ELLIPSIS, 3); n += 3;
    }
    buf[n] = 0;
    if (n) text(f, x, y, buf, col);
}
/* a line shortened in the middle: head and tail kept, an ellipsis between, so its end (a place, a number) stays */
static void text_mid_cut(const struct font *f, const char *s, int max_w, char *out, size_t on) {
    snprintf(out, on, "%s", s);
    if (text_width(f, s) <= max_w) return;
    int n = (int)strlen(s), keep_head = n / 2, keep_tail = n - n / 2;
    char b[256];
    while (keep_head + keep_tail > 1) {
        if (keep_head >= keep_tail) keep_head--; else keep_tail--;
        while (keep_head > 0 && ((unsigned char)s[keep_head] & 0xC0) == 0x80) keep_head--;            /* whole characters */
        while (keep_tail > 0 && ((unsigned char)s[n - keep_tail] & 0xC0) == 0x80) keep_tail--;
        int h = keep_head; while (h > 0 && s[h - 1] == ' ') h--;
        int t0 = n - keep_tail; while (s[t0] == ' ' && keep_tail > 0) { t0++; keep_tail--; }
        snprintf(b, sizeof b, "%.*s" TEXT_ELLIPSIS "%s", h, s, s + t0);
        if (text_width(f, b) <= max_w) { snprintf(out, on, "%s", b); return; }
    }
    snprintf(out, on, TEXT_ELLIPSIS);
}
static void text(const struct font *f, int x, int y, const char *s, uint32_t col) {   /* y = top of line */
    int x0 = x, ymin = y, ymax = y + f->height, l;
    for (; *s; s += l) {
        const struct glyph *g = glyph_of(f, s, &l);
        if (!g) continue;
        int gx = x + g->x0, gy = y + g->y0;
        if (gx < clx1 && gy < cly1 && gx + g->w > clx0 && gy + g->h > cly0)   /* a glyph outside the clip: nothing to do */
            for (int j = gy < cly0 ? cly0 - gy : 0; j < g->h && gy + j < cly1; j++)
                for (int i = gx < clx0 ? clx0 - gx : 0; i < g->w && gx + i < clx1; i++) {
                    int a = f->px[g->off + j * g->w + i];
                    if (a) canvas[gy + j][gx + i] = blend(canvas[gy + j][gx + i], col, a);
                }
        x += g->adv;
    }
    mark(x0 < 0 ? 0 : x0, ymin, x > SW ? SW : x, ymax > SH ? SH : ymax);
}

/* the top of a line of text in the row y .. y + h: the capitals centred, lifted only as far as the descenders (g, y and
 * the underscore, which the font draws below the baseline) need to stay inside the row. A row lower than the font's
 * line (a 22 px lane, font_small's line is 27) otherwise cuts them, and the next row's fill paints over an underscore:
 * "A_B" would read "A B". */
static int text_mid(const struct font *f, int y, int h) {
    const struct glyph *H = &f->g['H' - 32];
    int desc = 0;
    for (const char *c = "gjpqy_"; *c; c++) { const struct glyph *g = &f->g[*c - 32]; if (g->h && g->y0 + g->h > desc) desc = g->y0 + g->h; }
    int top = y + (h - H->h) / 2 - H->y0;
    if (top + desc > y + h) top = y + h - desc;
    if (top + H->y0 < y) top = y - H->y0;   /* never the capitals' tops instead */
    return top;
}

/* the colour lift (Settings: Colour Brightness): a gamma curve over Live's colours, which are tuned for Push's bright
 * panel and look dull on the MPC (devview.c pg_lift, devvis.c Live's images) */
#define THEME_BG 0x1E1E1E
static double gamma_now;
static void gamma_init(void) { const char *g = getenv("LR_GAMMA"); gamma_now = g ? atof(g) : 0.7; }

static int menu_open;   /* the long-press popup (menus.c) */
static int ui_shift_now(void);   /* ui.c: Shift held or latched on screen (fine steps, adding to a selection) */
static int pr_is_open(void);
static void cv_add_marker(void);
static void menu_draw(void);
static void menu_close(void);
static int status_y = SH;   /* the arrangement's bottom: the Song view sets it to its pane */
#define STATUS_Y status_y

/* ---------------- network ---------------- */
static int sock_midi;
static struct sockaddr_in mac; static int mac_known; static double mac_last;
static uint32_t session;

static void send_hello(void) {
#ifdef LR_HOST
    return;
#endif
    lr_hello h = {LR_HELLO, LR_VERSION, 0, session};
    struct sockaddr_in to = mac;
    if (!mac_known) { memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_addr.s_addr = htonl(INADDR_BROADCAST); }
    to.sin_port = htons(LR_PORT_BRIDGE);
    sendto(sock_midi, &h, sizeof h, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
}
static void wave_want_send(uint32_t id) {   /* overview.c wave_tick: lrhelper sends these peaks (again) */
#ifdef LR_HOST
    host_out("net", "want %08x", id); return;
#endif
    if (!mac_known) return;
    uint8_t b[5] = {LR_WAVE_WANT}; memcpy(b + 1, &id, 4);
    struct sockaddr_in to = mac; to.sin_port = htons(LR_PORT_BRIDGE);
    sendto(sock_midi, b, sizeof b, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
}

static void pr_scale_line(const char *l);
static void x_line(char *l);   /* the device page: devview.c */
static int pg_have;
static void pg_draw(int x0, int y0, int w, int h);
static int pg_touch_down(int x, int y);
static void pg_touch_move(int x, int y);
static void pg_touch_up(void);
static void pg_wheel(int d);
static void pg_qlink(int q, int delta);
static void pg_qlink_touch_set(int q, int on);
static void pd_line(char *l);                   /* the pads: pads.c */
static void rt_line(char *l);                   /* recording: rec.c */
static void ra_line(char *l);                   /* the automation pass: rec.c */
static void rec_rq_seen(void);                 /* recording: Live's Record Quantization arrived (rec.c) */
static void ar_line(char *l);                   /* the MPC's arm as Live has it (Exclusive Arm): ui.c */
static void session_line(char *l);              /* the Session grid: view_session.c */
static struct sockaddr_in state_from; static int state_from_ok;   /* who sent the state packet being read */
static int ui_panel(const uint8_t *m, int l);
static void legacy_touch_down(int s);   /* the arrangement's and the piano roll's touch path (ui.c UIT_LOWER) */
static int pr_fold, pr_key, pr_root, pr_iv[12], pr_niv;   /* piano roll Fold, Live's Scale Mode (SC), the Set's scale */
static int pr_keyv = -1;   /* the piano roll's Key: the MPC's own view (rows and steps in the scale), never written to
                            * Live's Scale Mode; -1: not set on the MPC yet, Live's Scale Mode decides (pr_key_on).
                            * Set: key_view_set (pads.c; with Settings > Pads follow Key the pads' In Key too); kept in
                            * settings.conf (key_view) */
static int pr_key_on(void) { return pr_keyv < 0 ? pr_key : pr_keyv; }
static char pr_scale_name[32] = "Major";
static volatile const char *lr_stage = "start";   /* where the main loop is (watchdog) */
static volatile char lr_line[104];   /* the state line being parsed (watchdog) */
static volatile unsigned lr_beat;
#include "viewdef.h"
#include "overview.c"
#include "autom.c"

/* ---------------- front panel (see mapping/panel_map.md) ----------------
 * What each key does is ui.c's key table (ui_keys); the pads are pads.c's. */
static const uint8_t pad_notes[16] = {0x25, 0x24, 0x2A, 0x52, 0x28, 0x26, 0x2E, 0x2C, 0x30, 0x2F, 0x2D, 0x2B, 0x31, 0x37, 0x33, 0x35};
static int panel_fd = -1, qbank, qlast[4] = {-1, -1, -1, -1};   /* qlast -1: not synced yet */

#ifdef LR_HOST
static void host_panel(const uint8_t *b, int n);   /* the test host: the panel as the firmware behaves (its session) */
#endif
static void panel_write(const uint8_t *b, int n) {
#ifdef LR_HOST
    if (n == 3) host_out("led", "%02x %d %d", b[0], b[1], b[2]);
    else if (n == 12 && b[0] == 0xF0 && b[4] == 0x65) host_out("pled", "%d %02x%02x%02x", b[7], b[8], b[9], b[10]);   /* 0..127 */
    else if (n > 3) {
        char t[3 * 64 + 1]; int p = 0; t[0] = 0;
        for (int i = 0; i < n && i < 64; i++) p += snprintf(t + p, sizeof t - (size_t)p, "%s%02X", i ? " " : "", b[i]);
        host_out("panel", "%s", t);
    }
    host_panel(b, n); return;
#endif
    if (panel_fd >= 0 && write(panel_fd, b, (size_t)n) < 0) { /* full or gone: LEDs are cosmetic */ } }
static void panel_led(int led, int v) { uint8_t m[3] = {0xB0, (uint8_t)led, (uint8_t)v}; panel_write(m, 3); }
static int panel_ready;   /* the panel is ours (its host session, below): lights sent before it is are lost */

static void panel_msg(const uint8_t *m, int l) { ui_panel(m, l); }
/* a pad's colour: F0 47 7F 56 65 00 04 <pad> <r> <g> <b> F7 (r g b 0..127; pad 0 = PAD 1) */
static void pad_send(int pad, uint32_t rgb) {
    uint8_t m[12] = {0xF0, 0x47, 0x7F, 0x56, 0x65, 0x00, 0x04, (uint8_t)pad,
                     (uint8_t)((rgb >> 16 & 255) >> 1), (uint8_t)((rgb >> 8 & 255) >> 1), (uint8_t)((rgb & 255) >> 1), 0xF7};
    panel_write(m, 12);
}
static void pr_erase(void);
static void pr_duplicate(void);
static int pr_long_press_take(void);
static int pr_long_press_ok(int s);
static int cl_notes_shown(void);
static int cl_tool_tab(void);                       /* view_clip.c: a Transform / Generate tab */
static int ct_touch_down(int x, int y);             /* cliptool.c */
static void ct_touch_move(int x, int y);
static void ct_touch_up(int x, int y);
static int pr_view_only;                            /* pianoroll.c: a finger scrolls and zooms, never edits */
static void pr_edit_mode(int vel);
static const char *pr_note_title(void);
static void pr_cancel_touch(void);
static void pr_pan(int dx, int dy);

static void panel_read(void) {
    static uint8_t msg[64]; static int ml, need;
    uint8_t buf[256];
    ssize_t r = read(panel_fd, buf, sizeof buf);
    for (ssize_t i = 0; i < r; i++) {
        uint8_t b = buf[i];
        if (b & 0x80) { if (b >= 0xF8) continue; ml = 0; msg[ml++] = b; need = b == 0xF0 ? 0 : (((b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0) ? 2 : 3); }
        else if (ml && ml < (int)sizeof msg) msg[ml++] = b;
        else continue;
        if (need ? ml == need : (msg[0] == 0xF0 && b == 0xF7)) { if (need) panel_msg(msg, ml); ml = need ? 1 : 0; }
    }
}

static int udp_bind_on(uint32_t addr, int port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    int rb = 1 << 20; setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(addr);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { perror("bind"); exit(1); }
    fcntl(s, F_SETFL, O_NONBLOCK);
    return s;
}
static int udp_bind(int port) { return udp_bind_on(INADDR_ANY, port); }

/* ---------------- touch ---------------- */
#define SLOTS 10
/* the legacy touch path's kinds (legacy_touch_down): the arrangement (T_VIEW), the piano roll (T_PR), an audio clip's
 * warp markers (T_CV), the long-press popup's entries (T_MITEM) and the finger that opened it (T_CTXDRAG) */
enum { T_NONE, T_VIEW, T_MITEM, T_PR, T_CV, T_CTXDRAG, T_XT };   /* T_XT: a tool's panel (cliptool.c) */
static struct { int id, x, y, kind, arg, down, x0, y0, lastx, lasty; double t0; } slot[SLOTS];
#include "menus.c"
/* ---- audio from Live (Link Audio): lrlink plays it, lrmpc keeps it set up (Settings) ---- */
#define AU_MAXCH 64
static struct { int on, playing, peers, buf, low, drops, nch, target, bt, btq, btdrop; char ch[64], chs[AU_MAXCH][48]; double last; } au;
static int au_sock = -1;   /* lrlink's (and lrbt's) status in, commands out */
/* ---- Bluetooth headphones: lrbt finds, pairs and connects them and hands them to lrlink (Settings > Output, the
 * Bluetooth page: view_bluetooth.c). Its status (BT/BD/BK/BM lines) comes to lrlink's port, 47811. ---- */
#define BT_MAXDEV 24
static struct {
    int ok, powered, searching, delay, bitpool, vol; char volmode; char out[18], state[12], pairing[18];
    int ndev; struct { char addr[18], flags[8], name[64]; int rssi; } dev[BT_MAXDEV];
    char key_addr[18], key_kind[8]; unsigned key; int msg_n; double last;
} bt;
static void bt_cmd(const char *fmt, ...) {
    char b[160]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
#ifdef LR_HOST
    host_out("bt", "%s", b); return;
#endif
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(47813); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(au_sock, b, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
}
static double bt_vol_set_t = -1e9;   /* when the MPC last changed the volume (its own change is shown at once) */
static const char *bt_name(const char *addr);
static void bt_vol_toast(void) {
    char v[16], m[120]; btvol_text(bt.vol, bt.volmode, v, sizeof v);
    snprintf(m, sizeof m, "%s volume %s", bt.out[0] ? bt_name(bt.out) : "Headphones", v); toast(m);
}
/* the headphones' volume d steps (Settings, the Bluetooth page): at once on the screen, lrbt applies it */
static void bt_vol_change(int d) {
    if (!bt.out[0] || bt.vol < 0 || !d) return;
    int v = btvol_step(bt.vol, d, bt.volmode);
    if (v == bt.vol) return;
    bt.vol = v; bt_vol_set_t = now_s();
    bt_cmd("vol %d", v); bt_vol_toast(); model_dirty = 1;
}
static int bt_has(int i, char f) { return strchr(bt.dev[i].flags, f) != NULL; }
static int bt_find(const char *addr) { for (int i = 0; i < bt.ndev; i++) if (!strcasecmp(bt.dev[i].addr, addr)) return i; return -1; }
static const char *bt_name(const char *addr) { int i = bt_find(addr); return i >= 0 ? bt.dev[i].name : addr; }
static int bt_alive(void) { return bt.last > 0 && now_s() - bt.last < 2.5; }
/* where Live's audio is: 1 on the headphones, 0 the MPC's outputs (also while the headphones are being reached) */
static int bt_playing(void) { return bt_alive() && bt.out[0] && !strcmp(bt.state, "streaming") && au.bt == 1; }
static struct { int on, buf; char ch[64]; } au_want = {0, 0, "Main"};   /* buf 0: automatic (lrlink follows the network) */
static void au_cmd(const char *fmt, ...) {
    char b[160]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
#ifdef LR_HOST
    host_out("au", "%s", b); return;
#endif
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(47812); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(au_sock, b, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
}
static void au_save(void) {
#ifdef LR_HOST
    return;
#endif
    FILE *f = fopen("/data/liveremote/audio.conf", "w");
    if (f) { fprintf(f, "%d %d %s\n", au_want.on, au_want.buf, au_want.ch); fclose(f); }
}
static void au_load(void) {
#ifdef LR_HOST
    return;
#endif
    FILE *f = fopen("/data/liveremote/audio.conf", "r"); char ch[64];
    if (f) { if (fscanf(f, "%d %d %63[^\n]", &au_want.on, &au_want.buf, ch) == 3) snprintf(au_want.ch, sizeof au_want.ch, "%s", ch); fclose(f); }
}
static void bt_packet(char *b) {   /* BT ... BD ... BK ... BM ... from lrbt */
    int n_dev = 0, had_key = 0;
    for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n")) {
        int f = 0;
        if (!strncmp(l, "BT ", 3)) {
            char out[18] = "", st[12] = "", pr[18] = "", vm = 's'; int vol = -1;
            int got = sscanf(l + 3, "%d %d %d %17s %11s %d %d %17s %d %c", &bt.ok, &bt.powered, &bt.searching, out, st, &bt.delay, &bt.bitpool, pr, &vol, &vm);
            if (got >= 8) {
                int was = bt.vol; char wasm = bt.volmode;
                bt.vol = got >= 10 && vol >= -1 && vol <= BTVOL_MAX ? vol : -1; bt.volmode = vm == 'a' ? 'a' : 's';
                /* a change made elsewhere (the headphones' own buttons): said in the message line */
                if (bt.last > 0 && bt.vol >= 0 && was >= 0 && (bt.vol != was || bt.volmode != wasm) && now_s() - bt_vol_set_t > 1.5) bt_vol_toast();
                snprintf(bt.out, sizeof bt.out, "%s", strcmp(out, "-") ? out : "");
                snprintf(bt.state, sizeof bt.state, "%s", st);
                snprintf(bt.pairing, sizeof bt.pairing, "%s", strcmp(pr, "-") ? pr : "");
            }
        } else if (!strncmp(l, "BD ", 3) && n_dev < BT_MAXDEV) {
            char a[18], fl[8]; int rssi = 0;
            if (sscanf(l + 3, "%17s %7s %d %n", a, fl, &rssi, &f) >= 3 && f > 0) {
                snprintf(bt.dev[n_dev].addr, sizeof bt.dev[0].addr, "%s", a); snprintf(bt.dev[n_dev].flags, sizeof bt.dev[0].flags, "%s", fl);
                snprintf(bt.dev[n_dev].name, sizeof bt.dev[0].name, "%s", l + 3 + f); bt.dev[n_dev].rssi = rssi;
                n_dev++;
            }
        } else if (!strncmp(l, "BK ", 3)) {
            char a[18], k[8]; unsigned v = 0;
            if (sscanf(l + 3, "%17s %u %7s", a, &v, k) == 3) {
                snprintf(bt.key_addr, sizeof bt.key_addr, "%s", a); snprintf(bt.key_kind, sizeof bt.key_kind, "%s", k); bt.key = v; had_key = 1;
            }
        } else if (!strncmp(l, "BM ", 3)) {
            int m = 0;
            if (sscanf(l + 3, "%d %n", &m, &f) >= 1 && f > 0 && m != bt.msg_n) {
                if (bt.msg_n || bt.last > 0) toast(l + 3 + f);   /* (a message from before lrmpc listened: not shown) */
                bt.msg_n = m;
            }
        }
    }
    bt.ndev = n_dev;
    if (!had_key) bt.key_addr[0] = 0;
    bt.last = now_s();
}
static void au_packet(char *b, int n) {   /* AU ... and CH lines from lrlink */
    b[n] = 0;
    if (b[0] == 'B') { bt_packet(b); return; }
    au.nch = 0;
    for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n")) {
        int f = 0;
        if (!strncmp(l, "AU ", 3) && sscanf(l + 3, "%d %d %d %d %d %d %n", &au.on, &au.playing, &au.peers, &au.buf, &au.low, &au.drops, &f) >= 6)
            snprintf(au.ch, sizeof au.ch, "%s", l + 3 + f);
        else if (!strncmp(l, "CH ", 3) && au.nch < AU_MAXCH) snprintf(au.chs[au.nch++], sizeof au.chs[0], "%s", l + 3);
        else if (!strncmp(l, "AS ", 3)) {
            const char *tg = strstr(l, " target="); if (tg) au.target = atoi(tg + 8);
            tg = strstr(l, " bt="); au.bt = tg ? atoi(tg + 4) : 0;   /* 0 no headphones, 1 playing there, 2 stalled */
            tg = strstr(l, " btq="); au.btq = tg ? atoi(tg + 5) : 0;
            tg = strstr(l, " btdrop="); au.btdrop = tg ? atoi(tg + 8) : 0;
        }
    }
    au.last = now_s();
}
/* Live's audio needs Ableton Link on, so Live's Link follows the MPC's Audio: while Audio from Live
 * is on here and Link is off in Live, the MPC switches it on and flashes "Link on" once Live reports it. Once per
 * change: when Audio is turned on here, and when Live's Link goes off (or is first reported off, also after Live
 * restarted) while Audio is on; then not again until Live's switch changes once more, so a Live that keeps Link off
 * is never fought in a loop (State then says so). Turning Audio off here leaves Live's Link as it is: to have Link
 * off, turn the MPC's Audio off.
 * lrlink is a Link peer only while it plays, and only while Live answers and has said its Link is on, for at least
 * AU_JOIN_HOLD: Link merges two sessions into the older one (or, within half a second of each other, by their ids), and
 * a peer that (re)joins starts a session of its own, so a peer that is there first, or joins at the moment Live switches
 * Link on, hands Live its tempo. Live gone (quit, crashed, the script silent) is lrlink
 * out of the session and Live's Link unknown again, so a restarted Live finds no session of the MPC's to take a tempo
 * from; lrlink joins Live's once Live has said Link is on, and subscribes to the channel under its new id. */
#define AU_JOIN_HOLD 1.5
static double au_link_asked = -1e9;   /* when the MPC last switched Live's Link on */
static int au_link_pending;           /* ... and Live has not reported it on since */
static int au_link_seen = -1;         /* Live's Link as last handled (-1: not reported yet) */
static double au_link_on_t = -1;      /* since when Live says its Link is on (-1: it does not) */
static int au_active(void) {          /* lrlink in Live's Link session, playing */
    return au_want.on && have_structure && !song_stale() && live_link == 1 && au_link_on_t >= 0 && now_s() - au_link_on_t >= AU_JOIN_HOLD;
}
static int au_asking(void) { return au_link_pending && now_s() - au_link_asked < 3; }
static int au_link_off(void) { return au_want.on && live_link == 0 && !au_asking(); }   /* Live kept it off */
static void au_link_on(void) { live_cmd("link 1"); au_link_asked = now_s(); au_link_pending = 1; }
static void au_link_follow(void) {   /* every frame: Live's Link switch changed (LK) */
    if (song_stale()) { au_link_seen = live_link = -1; au_link_on_t = -1; return; }   /* Live gone: its Link unknown */
    if (live_link == au_link_seen) return;
    au_link_seen = live_link;
    au_link_on_t = live_link == 1 ? now_s() : -1;
    if (live_link == 1) {
        if (au_asking()) toast("Link on");   /* the MPC's switch, now in Live */
        au_link_pending = 0;
    } else if (live_link == 0 && au_want.on && !au_asking()) au_link_on();   /* off in Live: on again, once */
}
static void au_switch(int on) {   /* the user's Audio switch (Settings) */
    au_want.on = on;
    if (on && live_link != 1) au_link_on();
    au_save();   /* lrlink follows in au_tick */
}
/* the headphones going and coming while they are the output: said once each way */
static void bt_tick(double t) {
    static int was = -1; static double last_sync;
    int now = bt_playing();
    if (was == 1 && !now && bt.out[0] && bt_alive()) {
        char m[120]; snprintf(m, sizeof m, "%s: no connection, playing on the MPC's outputs", bt_name(bt.out)); toast(m);
    } else if (was == 0 && now) { char m[120]; snprintf(m, sizeof m, "Playing on %s", bt_name(bt.out)); toast(m); }
    if (now != was) { was = now; model_dirty = 1; }
    static uint32_t chip_was;   /* the status bar's headphones chip (ui.c) follows lrbt's state */
    uint32_t chip = (uint32_t)bt_alive() | (uint32_t)(bt.out[0] != 0) << 1 | (uint32_t)(bt.state[0] + bt.state[1] * 7 + bt.state[2] * 31) << 2;
    if (chip != chip_was) { chip_was = chip; model_dirty = 1; }
    if (t - last_sync >= 1) { last_sync = t; bt_cmd("audio %d", au_want.on); }   /* lrbt releases the headphones while Audio is off */
}
static void au_tick(double t) {   /* lrlink follows the settings while Live's Link is on */
    static double last_sync; static int last_active = -1;
    au_link_follow();
    bt_tick(t);
    int want = au_active();
    if (want != last_active) { last_active = want; au_cmd(want ? "on" : "off"); }   /* a change: at once */
    if (t - last_sync < 1) return;
    last_sync = t;
    if (au.last && t - au.last < 2) {   /* then kept in step with lrlink's status (twice a second), once a second */
        if (au.on != want) au_cmd(want ? "on" : "off");
        if (want && strcmp(au.ch, au_want.ch)) au_cmd("ch %s", au_want.ch);
        if (au.buf != au_want.buf) au_cmd("buf %d", au_want.buf);
    }
}
#include "pianoroll.c"
#include "views.c"
#include "devview.c"
#include "devvis.c"
#include "maxpanel.c"
#include "pads.c"
/* lines the script resends every few seconds as they were: handled, but drawn again only when they changed something */
static void pd_line_same(char *l) {
    int was = model_dirty; __typeof__(pd) before = pd;
    pd_line(l);
    if (!memcmp(&before, &pd, sizeof pd)) model_dirty = was;
}
static void io_line_same(char *l) {
    static __typeof__(io) before; int was = model_dirty;
    before = io;
    io_line(l);
    if (!memcmp(&before, &io, sizeof io)) model_dirty = was;
}
#include "rec.c"
#include "view_devices.c"
#include "meters.c"
#include "view_mixer.c"
#include "view_io.c"
#include "dialog.c"
#define LRX_BUILTIN 1
#include "../extensions/miditools/miditools.c"   /* the built-in tools, through the extension interface */
#include "ext_host.c"
#include "cliptool.c"
#include "view_song.c"
#include "view_clip.c"
#include "page.c"
#include "view_tempo.c"
#include "view_notes.c"
#include "view_user.c"
#include "view_settings.c"
#include "view_bluetooth.c"
#include "view_home.c"
#include "view_session.c"
#include "view_browser.c"
#include "ui.c"
#include "addlist.c"
static int tfd, cur_slot; static struct input_absinfo ax, ay; static int swapxy, invx, invy;

static void touch_open(void) {
    tfd = -1;
    for (int i = 0; tfd < 0 && i < 8; i++) {
        char p[32]; snprintf(p, sizeof p, "/dev/input/event%d", i);
        int f = open(p, O_RDONLY | O_NONBLOCK); if (f < 0) continue;
        struct input_absinfo a; memset(&a, 0, sizeof a);
        if (ioctl(f, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0 && a.maximum > a.minimum) tfd = f; else close(f);
    }
    if (tfd < 0) { fprintf(stderr, "no touchscreen\n"); return; }
    ioctl(tfd, EVIOCGABS(ABS_MT_POSITION_X), &ax); ioctl(tfd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
    const char *o = getenv("TOUCH_ORIENT");
    if (!o) o = "sy";   /* ILI2117: raw X = landscape y, raw Y = inverted landscape x */
    if (o) { swapxy = !!strchr(o, 's'); invx = !!strchr(o, 'x'); invy = !!strchr(o, 'y'); }
    for (int i = 0; i < SLOTS; i++) slot[i].id = -1;
}

static void to_screen(int rx, int ry, int *x, int *y) {
    double u = (double)(rx - ax.minimum) / (ax.maximum - ax.minimum), v = (double)(ry - ay.minimum) / (ay.maximum - ay.minimum);
    if (invx) u = 1 - u; if (invy) v = 1 - v;   /* invert the raw axes, then swap */
    if (swapxy) { double t = u; u = v; v = t; }
    *x = (int)(u * (SW - 1)); *y = (int)(v * (SH - 1));
}

/* the touch path of the legacy_touch views (the Song's arrangement, the Clip view's piano roll and audio) and of the long-press
 * popup (menus.c): slots, pinch, band select, long press. ui.c sends a finger here (UIT_LOWER) and its moves and
 * release follow. */
static void legacy_touch_down(int s) {
    int x = slot[s].x, y = slot[s].y;
#ifdef LR_DEV
    if (getenv("LR_TRACE")) fprintf(stderr, "touch down slot %d id %d %d,%d\n", s, slot[s].id, x, y);
#endif
    slot[s].kind = T_NONE;
    if (menu_touch_down(s, x, y)) return;                     /* the open popup */
    slot[s].x0 = x; slot[s].y0 = y;
    if (ui.view[UI_LOWER] == &vw_clip && cl_tool_tab() && ct_touch_down(x, y)) { slot[s].kind = T_XT; return; }   /* a
                                                         tool's panel or list (cliptool.c) */
    pr_view_only = ui.view[UI_LOWER] == &vw_clip && cl_tool_tab();   /* under a tool's panel: scroll and zoom only */
    if (ui.view[UI_LOWER] == &vw_clip && cl_notes_shown() && pr_touch_down(s, x, y)) return;   /* the piano roll, only while
                                                         its tab shows it (not the Clip tab; not suspended under a peek) */
    if (ui.view[UI_LOWER] == &vw_clip) {   /* the Clip view's audio: its warp markers */
        if (cl_audio_shown() && y >= LOWER_Y && y < STATUS_Y) { slot[s].kind = T_CV; cv_touch(x, y, 0); }
        return;
    }
    if (y >= LOWER_Y && y < STATUS_Y) {   /* the arrangement: tap selects, drag scrolls, pinch zooms */
        int other = 0;
        for (int k = 0; k < SLOTS; k++) if (k != s && slot[k].kind == T_VIEW && slot[k].id >= 0) other = 1;
        slot[s].kind = T_VIEW; slot[s].x0 = slot[s].lastx = x; slot[s].y0 = slot[s].lasty = y; slot[s].t0 = now_s();
        if (other) ta_second_finger();   /* a second finger: scroll and zoom, never a second grab */
        else main_touch_begin(x, y);
    }
}

static int map_active;   /* lrmpc --map: touches only count there, no view gets them */
static void touch_down(int s) { if (!map_active) ui_touch_down(s); }

static void touch_move(int s) {
    if (map_active) return;
    if (uit[s].kind != UIT_LOWER) { ui_touch_move(s); return; }
    if (slot[s].kind == T_CTXDRAG) return;   /* the finger that opened a popup does nothing more: entries are tapped */
    if (slot[s].kind == T_CV) { cv_touch(slot[s].x, slot[s].y, 1); return; }
    if (slot[s].kind == T_XT) { ct_touch_move(slot[s].x, slot[s].y); ui_dirty_view(&vw_clip); return; }
    if (slot[s].kind == T_PR) {
        int other = -1;
        for (int k = 0; k < SLOTS; k++) if (k != s && slot[k].kind == T_PR && slot[k].id >= 0) other = k;
        if (other >= 0) {   /* pinch: horizontal spread zooms time, vertical spread zooms pitch */
            double dxn = fabs((double)(slot[s].x - slot[other].x)), dxb = fabs((double)(slot[s].lastx - slot[other].x));
            double dyn = fabs((double)(slot[s].y - slot[other].y)), dyb = fabs((double)(slot[s].lasty - slot[other].y));
            pr_cancel_touch();   /* a second finger: no band, no carried notes */
            if (dxb > 20 && dxn > 20) pr_pinch(dxn / dxb, (slot[s].x + slot[other].x) / 2);
            if (dyb > 20 && dyn > 20) pr_pinch_rows(dyn / dyb, (slot[s].y + slot[other].y) / 2);
            pr_pan((slot[s].x - slot[s].lastx) / 2, (slot[s].y - slot[s].lasty) / 2);   /* moving together: pan */
            slot[s].lastx = slot[s].x; slot[s].lasty = slot[s].y;
        } else pr_touch_move(s);
        return;
    }
    if (slot[s].kind == T_VIEW) {
        int other = -1;
        for (int k = 0; k < SLOTS; k++) if (k != s && slot[k].kind == T_VIEW && slot[k].id >= 0) other = k;
        if (other >= 0) {   /* pinch: compare the spread (Track level: horizontal, overview: any direction) */
            int ov = main_sub == MAIN_OVERVIEW;
            ta_second_finger();
            double dxn = fabs((double)(slot[s].x - slot[other].x)), dyn = fabs((double)(slot[s].y - slot[other].y));
            double dxb = fabs((double)(slot[s].lastx - slot[other].x)), dyb = fabs((double)(slot[s].lasty - slot[other].y));
            int cx = (slot[s].x + slot[other].x) / 2;
            if (ov) ov_pinch(dxb > 20 && dxn > 20 ? dxn / dxb : 1, dyb > 20 && dyn > 20 ? dyn / dyb : 1, cx);   /* both axes */
            else {   /* Track level: spread zooms, moving together scrolls (half each finger's move: both report it) */
                if (dxb > 20 && dxn > 20) main_pinch(dxn / dxb, cx);
                if (slot[s].x != slot[s].lastx) { ta_start -= (slot[s].x - slot[s].lastx) / 2.0 * ta_len / SW; ta_clamp(); follow_pause(); }
                model_dirty = 1;
            }
        } else main_touch_move(slot[s].x, slot[s].y, slot[s].x - slot[s].lastx);
        slot[s].lastx = slot[s].x; slot[s].lasty = slot[s].y;
    }
}

static void touch_up(int s) {
    if (map_active) return;
    if (uit[s].kind != UIT_LOWER) { ui_touch_up(s); return; }
    uit[s].kind = UIT_NONE;
#ifdef LR_DEV
    if (getenv("LR_TRACE")) fprintf(stderr, "touch up slot %d %d,%d kind %d\n", s, slot[s].x, slot[s].y, slot[s].kind);
#endif
    switch (slot[s].kind) {
    case T_MITEM: menu_touch_up(s); break;
    case T_PR: pr_touch_up(s); break;
    case T_CV: cv_touch(slot[s].x, slot[s].y, 2); break;
    case T_XT: ct_touch_up(slot[s].x, slot[s].y); ui_dirty_view(&vw_clip); break;
    case T_VIEW:
        if (abs(slot[s].x - slot[s].x0) < 14 && abs(slot[s].y - slot[s].y0) < 14 && now_s() - slot[s].t0 < 0.5)
            main_tap(slot[s].x, slot[s].y);
        main_touch_end();
        break;
    }
    slot[s].kind = T_NONE;
}

static void touch_read(void) {
    struct input_event ev[64];
    ssize_t n = read(tfd, ev, sizeof ev);
    static int rawx[SLOTS], rawy[SLOTS], changed[SLOTS], got[SLOTS];   /* got: bit 1 x, bit 2 y seen this frame */
    for (int i = 0; i < (int)(n / (ssize_t)sizeof ev[0]); i++) {
        struct input_event *e = &ev[i];
        if (e->type == EV_ABS) {
            if (e->code == ABS_MT_SLOT) cur_slot = e->value >= 0 && e->value < SLOTS ? e->value : 0;
            else if (e->code == ABS_MT_TRACKING_ID) {
                if (e->value < 0) { if (slot[cur_slot].down) touch_up(cur_slot); slot[cur_slot].down = 0; slot[cur_slot].id = -1; }
                else { slot[cur_slot].id = e->value; changed[cur_slot] = 2; }   /* 2 = new contact */
            }
            else if (e->code == ABS_MT_POSITION_X) { rawx[cur_slot] = e->value; got[cur_slot] |= 1; if (!changed[cur_slot]) changed[cur_slot] = 1; }
            else if (e->code == ABS_MT_POSITION_Y) { rawy[cur_slot] = e->value; got[cur_slot] |= 2; if (!changed[cur_slot]) changed[cur_slot] = 1; }
        } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
            for (int s = 0; s < SLOTS; s++) {
                if (!changed[s] || slot[s].id < 0) { changed[s] = 0; got[s] = 0; continue; }
                if (changed[s] == 2 && got[s] != 3) {   /* the kernel drops a coordinate equal to the slot's last one: ask it */
                    struct { uint32_t code; int32_t v[SLOTS]; } q;
                    q.code = ABS_MT_POSITION_X; if (!(got[s] & 1) && ioctl(tfd, EVIOCGMTSLOTS(sizeof q), &q) == 0) rawx[s] = q.v[s];
                    q.code = ABS_MT_POSITION_Y; if (!(got[s] & 2) && ioctl(tfd, EVIOCGMTSLOTS(sizeof q), &q) == 0) rawy[s] = q.v[s];
                }
                got[s] = 0;
                to_screen(rawx[s], rawy[s], &slot[s].x, &slot[s].y);
                if (changed[s] == 2 || !slot[s].down) { slot[s].down = 1; touch_down(s); } else touch_move(s);
                changed[s] = 0;
            }
        }
    }
}

/* watchdog: if the main loop stops turning (a bug looping forever), log where it was and leave, so lrmpc.sh brings
 * the MPC app back instead of leaving a frozen screen */
int main(int argc, char **argv);
static pthread_t lr_main_thread;
static void xh_hang_guard(void);   /* ext_host.c */
static volatile unsigned long lr_hang_pc, lr_hang_lr;
static void on_hang_probe(int sig, siginfo_t *si, void *uc) {   /* runs on the stuck main thread: where is it? */
    (void)sig; (void)si;
#ifdef __arm__
    ucontext_t *u = uc;
    lr_hang_pc = u->uc_mcontext.arm_pc; lr_hang_lr = u->uc_mcontext.arm_lr;
#else
    (void)uc;
#endif
}
static void *watchdog(void *arg) {
    (void)arg;
    unsigned seen = lr_beat; int still = 0;
    for (;;) {
        sleep(1);
        if (lr_beat != seen) { seen = lr_beat; still = 0; continue; }
        if (++still < 4) continue;
        pthread_kill(lr_main_thread, SIGUSR1); usleep(200000);   /* ask the main thread for its program counter */
#ifdef LR_HOST
        FILE *f = stderr;
#else
        FILE *f = fopen("/data/liveremote/hang.log", "a");
#endif
        if (f) {
            fprintf(f, "%ld hang in %s (build %s) line: %s\n", (long)time(NULL), (const char *)lr_stage, LR_BUILD, (const char *)lr_line);
            fprintf(f, "pc %#lx lr %#lx (main at %#lx)\n", lr_hang_pc, lr_hang_lr, (unsigned long)(uintptr_t)&main);
            FILE *st = fopen("/proc/self/status", "r"); char ln[128];   /* memory, in case it is the system, not a loop */
            while (st && fgets(ln, sizeof ln, st)) if (!strncmp(ln, "VmRSS", 5) || !strncmp(ln, "VmSize", 6) || !strncmp(ln, "State", 5)) fputs(ln, f);
            if (st) fclose(st);
            st = fopen("/proc/meminfo", "r");
            for (int k = 0; st && k < 3 && fgets(ln, sizeof ln, st); k++) fputs(ln, f);
            if (st) fclose(st);
            if (f != stderr) fclose(f);
        }
        fprintf(stderr, "watchdog: hang in %s\n", (const char *)lr_stage);
        xh_hang_guard();   /* in an extension's code: it is not loaded again (ext_host.c) */
        _exit(3);
    }
    return NULL;
}
static volatile sig_atomic_t quit;
static void on_sig(int s) { (void)s; quit = 1; }

#ifdef LR_DEV
/* ---------------- mapping mode (lrmpc --map) ----------------
 * Shows a running number for every new front-panel control event so the panel can be mapped by hand. Encoder
 * turns (same CC again within 0.5 s), aftertouch and releases do not count as new events. Log: /tmp/lrmpc_map.log */
static void map_screen(int pass, int count, char lines[8][96], int panel) {
    fill(0, 0, SW, SH, 0x000000);
    text(&font_small, 40, 8, panel >= 0 ? "Front panel open" : "Front panel NOT OPEN", panel >= 0 ? 0x909090 : 0xFF8080);
    char t[64]; snprintf(t, sizeof t, "Mapping - pass %d", pass);
    text(&font_big, 40, 30, t, 0x909090);
    snprintf(t, sizeof t, "#%d", count);
    text(&font_big, 40, 110, t, 0x30E060);
    for (int i = 0; i < 8; i++) text(&font_small, 40, 200 + i * 40, lines[i], 0xC0C0C0);
    text(&font_small, 40, 560, "Tap the left half: next pass.  Tap the right half: quit.", 0x707070);
}

static int map_mode(int panel) {
    FILE *log = fopen("/tmp/lrmpc_map.log", "w");
    int pass = 1, count = 0, last_cc = -1; double last_cc_t = 0;
    char lines[8][96]; memset(lines, 0, sizeof lines);
    map_active = 1;
    map_screen(pass, count, lines, panel); present();
    uint8_t buf[512], msg[64]; int ml = 0, need = 0;
    while (!quit) {
        struct pollfd pf[2] = {{panel, POLLIN, 0}, {tfd, POLLIN, 0}};
        poll(pf, 2, 50);
        double t = now_s();
        if (tfd >= 0 && (pf[1].revents & POLLIN)) {
            int before = slot[0].down;
            touch_read();
            if (!before && slot[0].down && slot[0].x >= SW / 2) break;
            if (!before && slot[0].down) {
                pass++; count = 0; memset(lines, 0, sizeof lines);
                if (log) { fprintf(log, "=== pass %d\n", pass); fflush(log); }
                map_screen(pass, count, lines, panel);
            }
        }
        if (panel >= 0 && (pf[0].revents & POLLIN)) {
            ssize_t r = read(panel, buf, sizeof buf);
            for (ssize_t i = 0; i < r; i++) {   /* reassemble MIDI messages */
                uint8_t b = buf[i];
                if (b & 0x80) { if (b >= 0xF8) continue; ml = 0; msg[ml++] = b; need = b == 0xF0 ? 0 : (((b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0) ? 2 : 3); }
                else if (ml && ml < (int)sizeof msg) msg[ml++] = b;
                else continue;
                int done = need ? ml == need : (msg[0] == 0xF0 && b == 0xF7);
                if (!done) continue;
                char hex[80] = ""; for (int k = 0; k < ml && k < 20; k++) snprintf(hex + strlen(hex), sizeof hex - strlen(hex), "%02X ", msg[k]);
                int st = msg[0] & 0xF0, counts;
                if (st == 0xA0 || st == 0xD0 || st == 0x80 || (st == 0x90 && msg[2] == 0)) counts = 0;
                else if (st == 0xB0) { counts = !(msg[1] == last_cc && t - last_cc_t < 0.5); last_cc = msg[1]; last_cc_t = t; }
                else counts = 1;
                if (log) { fprintf(log, "%s%d %.3f %s\n", counts ? "#" : " ", counts ? count + 1 : count, t, hex); fflush(log); }
                if (counts) {
                    count++;
                    memmove(lines[1], lines[0], sizeof lines[0] * 7);
                    snprintf(lines[0], sizeof lines[0], "#%d   %s", count, hex);
                    map_screen(pass, count, lines, panel);
                }
                ml = need ? 1 : 0;   /* keep the status byte for running status */
            }
        }
        present();
    }
    return 0;
}

#endif

/* ---------------- main ---------------- */

/* ---------------- incoming packets ----------------
 * One function per source, called by the main loop for every packet; the test host calls them with
 * recorded or scripted packets. LR_DUMP=<file> records every packet from the Mac and lrlink:
 * per packet  double time, char source ('M' MIDI socket, 'S' state socket, 'A' lrlink), int32 length, bytes
 * (old recordings may hold 'D' packets, the retired Push display: they are skipped) */
static FILE *dump_f;
static void dump_rec(char src, const void *b, int n, double t) {
    if (!dump_f) return;
    int32_t len = n; fwrite(&t, sizeof t, 1, dump_f); fwrite(&src, 1, 1, dump_f); fwrite(&len, sizeof len, 1, dump_f); fwrite(b, 1, (size_t)n, dump_f);
}
#ifdef LR_DEV
static int touch_ids;
static void lr_touch(int s, int phase, int x, int y) {   /* phase 0 down, 1 move, 2 up: the same steps as touch_read */
    if (s < 0 || s >= SLOTS) return;
    if (phase == 2) { if (slot[s].down) touch_up(s); slot[s].down = 0; slot[s].id = -1; return; }
    if (phase == 0) slot[s].id = 1000 + touch_ids++;
    if (slot[s].id < 0) return;
    slot[s].x = x < 0 ? 0 : x >= SW ? SW - 1 : x; slot[s].y = y < 0 ? 0 : y >= SH ? SH - 1 : y;
    if (phase == 0 || !slot[s].down) { slot[s].down = 1; touch_down(s); } else touch_move(s);
}
static int write_ppm(const char *path) {   /* the screen as drawn (landscape), for tests */
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SW, SH);
    static uint8_t row[SW * 3];
    for (int y = 0; y < SH; y++) {
        for (int x = 0; x < SW; x++) {
#ifdef LR_HOST
            uint32_t c = fbmem[(size_t)y * fb_pitch_px + x];   /* the tests: what reached the screen (every present) */
#else
            uint32_t c = canvas[y][x];
#endif
            row[x * 3] = c >> 16; row[x * 3 + 1] = c >> 8; row[x * 3 + 2] = c;
        }
        fwrite(row, 1, sizeof row, f);
    }
    return fclose(f);
}
static void lr_reset_ui(void) {   /* test hook: a known start for every scripted task (ui.c ui_reset) */
    for (int k = 0; k < SLOTS; k++) if (slot[k].down) lr_touch(k, 2, slot[k].x, slot[k].y);
    if (menu_open) menu_close_now();
    ui_reset();
}
/* the test hooks (the test tools, through mpc/tools/udprelay.c): LR_PORT_TEST on the MPC's loopback only, never
 * the protocol's port, so no hook can take a protocol packet for its own */
static int sock_test = -1;
static void rx_test(uint8_t *buf, int r, const struct sockaddr_in *from) {
    if (r >= 4 && buf[0] == 'K') { perf_input(); panel_msg(buf + 1, r - 1); return; }   /* simulated panel MIDI */
    if (r >= 1 && buf[0] == 'R') { lr_reset_ui(); return; }   /* known start */
    if (r >= 1 && buf[0] == 'Q' && from && sock_test >= 0) {   /* what is on screen, answered to the asker */
        char q[300]; int n = ui_state_text(q, sizeof q);
        sendto(sock_test, q, (size_t)n, MSG_DONTWAIT, (const struct sockaddr *)from, sizeof *from);
        return;
    }
    if (r >= 1 && buf[0] == 'F' && from && sock_test >= 0) {   /* where the frames' time went since the last ask */
        double t = perf_now(), span = perf.t0 > 0 ? t - perf.t0 : 0;
        char q[400];
        int n = snprintf(q, sizeof q, "F span=%.3f frames=%ld busy=%.4f draws=%ld draw=%.4f partials=%ld partial=%.4f presents=%ld present=%.4f mpx=%.3f rx=%.4f max_frame=%.4f inputs=%ld input_to_screen=%.4f input_max=%.4f",
                         span, perf.frames, perf.busy, perf.draws, perf.draw, perf.partials, perf.partial, perf.presents, perf.present,
                         perf.px / 1e6, perf.rx, perf.max_frame, perf.lat_n, perf.lat_n ? perf.lat / perf.lat_n : 0, perf.lat_max);
        n += snprintf(q + n, sizeof q - (size_t)n, " dirty_by=");
        for (int i = 0; i < 12 && perf_dk[i].kind[0] && n < (int)sizeof q - 16; i++) n += snprintf(q + n, sizeof q - (size_t)n, "%s:%ld,", perf_dk[i].kind, perf_dk[i].n);
        sendto(sock_test, q, (size_t)n, MSG_DONTWAIT, (const struct sockaddr *)from, sizeof *from);
        memset(&perf, 0, sizeof perf); memset(perf_dk, 0, sizeof perf_dk); perf.t0 = t;
        return;
    }
    if (r >= 1 && buf[0] == 'P' && from && sock_test >= 0) {   /* the pads as lit */
        char q[400]; int n = pads_state_text(q, sizeof q);
        sendto(sock_test, q, (size_t)n, MSG_DONTWAIT, (const struct sockaddr *)from, sizeof *from);
        return;
    }
    if (r >= 2 && buf[0] == 'W') { panel_write(buf + 1, r - 1); return; }   /* raw bytes to the front panel */
    if (r >= 2 && buf[0] == 'G') {   /* screenshot to the path that follows */
        char p[256]; snprintf(p, sizeof p, "%.*s", r - 1 > 255 ? 255 : r - 1, (const char *)buf + 1);
        if (strncmp(p, "/tmp/", 5) == 0 && !strstr(p, "..")) write_ppm(p);
        return;
    }
    if (r >= 7 && buf[0] == 'T') {   /* touch  'T' phase slot x(le16) y(le16) */
        perf_input();
        lr_touch(buf[2], buf[1], buf[3] | buf[4] << 8, buf[5] | buf[6] << 8); return;
    }
}
#endif
/* the MIDI socket (LR_PORT_MIDI): the Mac helper's empty MIDI packet (where the Mac is: commands go there), waveform
 * peaks and Max panel packages ('P') */
static void rx_midi(uint8_t *buf, int r, const struct sockaddr_in *from, double t) {
    dump_rec('M', buf, r, t);
    if (r >= 13 && buf[0] == 'P') { if (!mp_packet(buf, r)) wave_packet(buf, r); return; }   /* waveform peaks, Max panels */
    const lr_midi_hdr *h = (const lr_midi_hdr *)buf;
    if (r < (int)sizeof *h || h->type != LR_MIDI || (int)(sizeof *h + h->len) > r) return;
    if (!mac_known || mac.sin_addr.s_addr != from->sin_addr.s_addr) { mac = *from; mac_known = 1; }
    mac_last = t;
}
static void rx_state(uint8_t *buf, int r, double t) {   /* buf has room for one more byte (a terminating 0) */
    dump_rec('S', buf, r, t);
    if (buf[0] == 'P') { lr_stage = "state: wave"; if (!mp_packet(buf, r)) wave_packet(buf, r); }
    else if (buf[0] == 'V') { lr_stage = "state: image"; vis_packet(buf, r); }
    else if (buf[0] == 'M' && r >= 2 && buf[1] == 1) { lr_stage = "state: meters"; mt_packet(buf, r); }   /* lrhelper: Live's meters */
    else if (buf[0] == 'H') {   /* lrhelper: where the pads go */
        if (state_from_ok) { helper_addr = state_from; helper_addr.sin_port = htons(PADS_PORT); helper_ok = 1; }
        helper_last = t;   /* the Mac is there even when Live is not (dialog.c) */
        helper_live = r >= 3 ? buf[2] != 0 : 1;   /* Live's process runs (older helpers do not say: assume so) */
    }
    else { lr_stage = "state: lines"; state_packet((char *)buf, r); last_state = t; }
    lr_stage = "state: recv";
}
static void rx_audio(char *buf, int r, double t) {   /* lrlink's status; room for a terminating 0 */
    dump_rec('A', buf, r, t);
    au_packet(buf, r);
}

/* ---------------- the Power key ----------------
 * The MPC's Power key is a gpio key of its own (KEY_POWER), not on the panel's MIDI. The MPC app reads it and asks
 * "Do you want to shut down your MPC?"; while Live Remote runs nobody else does (logind is not running; az01-pwrbtn
 * only acts on a 6 s hold, the emergency off). A press opens Home's Power off sheet. Read alongside az01-pwrbtn, not
 * grabbed: its emergency off stays. */
static int pwrkey = -1;
#ifndef LR_HOST   /* the test host presses it with home_power_key (key power) */
static void pwrkey_open(void) {
    pwrkey = open("/dev/input/by-path/platform-gpio-keys-event", O_RDONLY | O_NONBLOCK);
    if (pwrkey < 0) fprintf(stderr, "no Power key\n");
}
static void pwrkey_read(void) {
    struct input_event ev[16];
    ssize_t n = read(pwrkey, ev, sizeof ev);
    for (int i = 0; i < (int)(n / (ssize_t)sizeof ev[0]); i++)
        if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1) { last_input_t = now_s(); home_power_key(); }
}
#endif

/* ---------------- the panel's host ----------------
 * The front panel (an STM32 microcontroller) serves one host at a time, a session:
 *   F0 47 00 56 52 00 04 <id: 4 x 7 bits> F7   keep-alive; the panel answers on its Private port (cable 1):
 *   F0 47 7F 56 53 00 05 <holder's id> <r> F7  r = 2 a new session (the id now holds it), 1 the same, 0 another holds it.
 * A session that hears no keep-alive for 10-20 s ends (it checks every 10 s), and the panel then switches
 * every light off, the keys' LEDs and the pads, and keeps no record of them: what a host sent before stays dark.
 *   F0 47 7F 56 62 00 01 <flags> F7   (bit 0 or 1 set) ends any session at once, switches every light off and chooses
 *   where the panel's input goes: bit 1 the Public port (cable 0: lrmpc's, the codes of mapping/panel_map.md), bit 0
 *   the Private port, with relative Q-Links and the transport keys as notes.
 * The MPC app sets 0x65 (Private) and keeps its session alive every 4 s. A host that only listened after it would hear
 * nothing (keys, pads and Q-Links go to the Private port) until the app's session ran out, and then every light it had
 * set would go dark. So lrmpc takes the panel over as a host does: 0x62 with the Public port
 * (the app's session ends, every light off), a session of its own kept alive every 2 s, and the lights painted in full
 * once the panel has answered for it (its answer comes after the 0x62 is done). Any later answer that is not "the same"
 * (the session lapsed after a stall, or another host took the panel) takes it over again and paints again. Without an
 * answer (no Private port) the lights are painted 1 s after the claim. Leaving, lrmpc ends its session the same way:
 * every light off, nothing of it left for the MPC app, which claims the panel for itself when it starts. */
#define PANEL_KEEPALIVE_S 2.0
static int panel_priv = -1;            /* the Private port's input: the panel's answers */
static double panel_ka_t = -1e9, panel_claim_t = -1e9;
static int panel_claiming;             /* the claim is sent, its answer not here yet */
/* The pads' velocity is the panel's: it turns a hit's pressure into the velocity through a curve in its flash that the
 * MPC app sets from its preferences (Hardware: Pad Sensitivity, Pad Threshold, Pad Curve) and Live Remote passes on
 * unchanged. Live Remote never sends the panel a curve (0x5A) or any other setting it keeps in flash (0x78, 0x79, 0x7C):
 * each changed one erases the panel's 16 KB settings sector, rated for 10,000 erases, and stalls the panel for
 * 0.25-0.5 s. What it sends: 0x62, the keep-alive, LEDs, pad colours. */
static void panel_repaint(void) { panel_ready = 1; ui_leds(1); pads_shown_ok = 0; }
static void panel_keepalive(void) {
    uint8_t m[12] = {0xF0, 0x47, 0x00, 0x56, 0x52, 0x00, 0x04, (uint8_t)(session & 127), (uint8_t)(session >> 8 & 127),
                     (uint8_t)(session >> 16 & 127), (uint8_t)(session >> 24 & 127), 0xF7};
    panel_write(m, sizeof m);
    panel_ka_t = now_s();
}
static void panel_claim(void) {
    static const uint8_t m[9] = {0xF0, 0x47, 0x7F, 0x56, 0x62, 0x00, 0x01, 0x02, 0xF7};   /* Public port; every light off */
    panel_ready = 0; panel_claiming = 1; panel_claim_t = now_s();
    panel_write(m, sizeof m);
    panel_keepalive();
}
static void panel_answer(const uint8_t *m, int l) {   /* F0 47 7F 56 53 00 05 <id x 4> <r> F7 */
    if (l != 13 || m[1] != 0x47 || m[3] != 0x56 || m[4] != 0x53) return;
    uint8_t id[4] = {(uint8_t)(session & 127), (uint8_t)(session >> 8 & 127), (uint8_t)(session >> 16 & 127), (uint8_t)(session >> 24 & 127)};
    int ours = !memcmp(m + 7, id, 4), r = m[11];   /* the id is the holder's, whoever asked */
    if (!ours) { panel_claim(); return; }           /* another host holds the panel: take it back */
    if (r == 0) return;                             /* another host asked; the panel stays ours */
    if (panel_claiming || r == 2) { panel_claiming = 0; panel_repaint(); }   /* claimed, or the session had lapsed: dark */
}
static void panel_release(void) {   /* leaving: every light off and no session left behind */
    static const uint8_t m[9] = {0xF0, 0x47, 0x7F, 0x56, 0x62, 0x00, 0x01, 0x02, 0xF7};
    for (int i = 0; i < 16; i++) pad_send(i, 0);
    panel_write(m, sizeof m);
    panel_ready = 0;
}
#ifdef LR_HOST
static int host_panel_answer(uint8_t *b, int max);   /* the test host: the panel's next answer, 0 none */
#endif
static void panel_tick(double t) {
    static uint8_t msg[64]; static int ml;
    uint8_t buf[256]; int r;
#ifdef LR_HOST
    while ((r = host_panel_answer(buf, sizeof buf)) > 0) panel_answer(buf, r);
    (void)msg; (void)ml;
#else
    while (panel_priv >= 0 && (r = (int)read(panel_priv, buf, sizeof buf)) > 0)
        for (int i = 0; i < r; i++) {   /* only system exclusive comes here (the input goes to the Public port) */
            if (buf[i] == 0xF0) ml = 0;
            if (ml < (int)sizeof msg) msg[ml++] = buf[i];
            if (buf[i] == 0xF7 && msg[0] == 0xF0) { panel_answer(msg, ml); ml = 0; }
        }
#endif
    if (panel_claiming && t - panel_claim_t > 1.0) { panel_claiming = 0; panel_repaint(); }   /* no answer: lit blind */
    if (t - panel_ka_t >= PANEL_KEEPALIVE_S) panel_keepalive();
}

/* ---------------- main ---------------- */
static int sock_state = -1, panel = -1;
static double last_hello;

static int lr_init(int argc, char **argv) {   /* 0: run, else the exit code */
    setvbuf(stderr, NULL, _IOLBF, 0);
    signal(SIGTERM, on_sig); signal(SIGINT, on_sig); signal(SIGPIPE, SIG_IGN);
    srand((unsigned)time(NULL) ^ (unsigned)getpid()); session = (uint32_t)rand();
    if (drm_open() < 0) { fprintf(stderr, "no display\n"); return 1; }
    gamma_init();
#ifndef LR_HOST
    touch_open();
    pwrkey_open();
    sock_midi = udp_bind(LR_PORT_MIDI);
    sock_state = udp_bind(47806);
#ifdef LR_DEV
    sock_test = udp_bind_on(INADDR_LOOPBACK, LR_PORT_TEST);
#endif
    panel = open("/dev/snd/midiC0D0", O_RDWR | O_NONBLOCK);   /* its first port: Public (cable 0) */
    panel_priv = open("/dev/snd/midiC0D0", O_RDONLY | O_NONBLOCK);   /* the next free one: Private (the panel's answers) */
    { uint8_t b[64]; if (panel >= 0 && read(panel, b, sizeof b) < 0) {} if (panel_priv >= 0 && read(panel_priv, b, sizeof b) < 0) {} }
    /* (ALSA starts a port's input at its first read: the claim's answer comes within 10 ms) */
#ifdef LR_DEV
    if (argc > 1 && !strcmp(argv[1], "--map")) { fill(0, 0, SW, SH, 0); map_mode(panel); fill(0, 0, SW, SH, 0); present(); return -1; }
#else
    (void)argc; (void)argv;
#endif
    au_sock = udp_bind_on(INADDR_LOOPBACK, 47811);   /* lrlink's status: from this MPC only, never the network */
#else
    (void)argc; (void)argv;
    tfd = -1; sock_midi = -1;
    for (int i = 0; i < SLOTS; i++) slot[i].id = -1;
#endif
#ifdef LR_DEV
    if (getenv("LR_DUMP")) dump_f = fopen(getenv("LR_DUMP"), "wb");
#endif

    panel_fd = panel;
    panel_claim();   /* the panel's input to lrmpc's port, every light off; painted when the panel answers */
    for (int q = 0; q < 4; q++) { uint8_t m[3] = {0xB0, (uint8_t)(0x10 + q), 64}; panel_write(m, 3); }   /* qlast stays -1: first report only syncs */
    fill(0, 0, SW, SH, THEME_BG); present();   /* the frame draws itself on the first turn (ui_init) */
    au_load();
    ui_init();
    lr_main_thread = pthread_self();
    { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_hang_probe; sa.sa_flags = SA_SIGINFO; sigaction(SIGUSR1, &sa, NULL); }
    { pthread_t wd; pthread_create(&wd, NULL, watchdog, NULL); pthread_detach(wd); }
    return 0;
}

/* full frames: at most ~30 a second while someone works the MPC (the wheel through a list follows the hand), ~16 a
 * second otherwise (state from Live; a full frame costs ~25 ms of a core) */
static double lr_last_draw;
static double lr_draw_gap(void) { return now_s() - last_input_t < 0.5 ? 0.033 : 0.06; }
static int lr_frame(void) {   /* one turn of the main loop; 1: leave */
    lr_beat++; lr_stage = "poll";
    int touch_ready = 0, panel_ready = 0, pwrkey_ready = 0;
#ifndef LR_HOST
    {
        /* a full frame that is due wakes the loop when its time comes (not up to a whole poll later) */
        int wait = 16;
        if (model_dirty) { double due = lr_last_draw + lr_draw_gap() - now_s(); wait = due <= 0 ? 0 : due < 0.016 ? (int)(due * 1000) + 1 : 16; }
#ifdef LR_DEV
        struct pollfd pf[6] = {{sock_midi, POLLIN, 0}, {tfd, POLLIN, 0}, {panel, POLLIN, 0}, {sock_state, POLLIN, 0}, {pwrkey, POLLIN, 0}, {sock_test, POLLIN, 0}};
        poll(pf, 6, wait);
#else
        struct pollfd pf[5] = {{sock_midi, POLLIN, 0}, {tfd, POLLIN, 0}, {panel, POLLIN, 0}, {sock_state, POLLIN, 0}, {pwrkey, POLLIN, 0}};
        poll(pf, 5, wait);
#endif
        touch_ready = pf[1].revents & POLLIN; panel_ready = pf[2].revents & POLLIN; pwrkey_ready = pf[4].revents & POLLIN;
    }
#endif
    /* input first: what a key, the wheel, a Q-Link or a finger changes is drawn in this frame */
    lr_stage = "touch"; if (tfd >= 0 && touch_ready) { perf_input(); touch_read(); }
    lr_stage = "panel"; if (panel >= 0 && panel_ready) { perf_input(); panel_read(); }
#ifndef LR_HOST
    lr_stage = "power key"; if (pwrkey >= 0 && pwrkey_ready) { perf_input(); pwrkey_read(); }
#else
    (void)pwrkey_ready;
#endif
    double t = now_s(), pf0 = perf_now();
    static uint8_t buf[2048];
    /* each drain has a budget per frame: a flood from the Mac (a big Set loading) must not starve drawing, input
     * and the watchdog; what is left waits in the socket buffer for the next turn */
    double budget;
    lr_stage = "midi";
    for (int np = 0; sock_midi >= 0 && np < 500; np++) {
        struct sockaddr_in from; socklen_t fl = sizeof from;
        ssize_t r = recvfrom(sock_midi, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (r < 0) break;
        rx_midi(buf, (int)r, &from, t);
    }
#ifdef LR_DEV
    for (int np = 0; sock_test >= 0 && np < 64; np++) {   /* the test hooks */
        struct sockaddr_in from; socklen_t fl = sizeof from;
        ssize_t r = recvfrom(sock_test, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (r < 0) break;
        rx_test(buf, (int)r, &from);
    }
#endif
    lr_stage = "state"; budget = now_s() + 0.02;
    double prx = perf_now();
    for (int np = 0; sock_state >= 0 && np < 400 && now_s() < budget; np++) {   /* song state from the LiveRemote script, Live's images and the helper's hello from lrhelper */
        static uint8_t sbuf[9000];
        socklen_t fl = sizeof state_from;
        ssize_t r = recvfrom(sock_state, sbuf, sizeof sbuf - 1, 0, (struct sockaddr *)&state_from, &fl);
        if (r < 0) break;
        state_from_ok = 1;
        rx_state(sbuf, (int)r, t);
#ifdef LR_DEV
        if (getenv("LR_TRACE")) {   /* packets and bytes per second */
            static double t0; static long pk, by; pk++; by += r;
            if (t - t0 >= 1) { fprintf(stderr, "state %ld pkt/s %ld B/s\n", pk, by); pk = by = 0; t0 = t; }
        }
#endif
    }
    perf.rx += perf_now() - prx;
    for (int np = 0; au_sock >= 0 && np < 8; np++) {   /* lrlink's status */
        static char abuf[8192]; ssize_t r = recv(au_sock, abuf, sizeof abuf - 1, 0);
        if (r <= 0) break;
        rx_audio(abuf, (int)r, t);
    }
    au_tick(t);
    lr_stage = "ov_build";
    if (structure_new) { ov_build(); structure_new = 0; }
    lr_stage = "ticks";
    if (toast_msg[0] && t - toast_t >= 1.5) { toast_msg[0] = 0; model_dirty = 1; }
    es_tick(t); menu_tick(t); pr_tick(t); xs_tick(t);
    lr_stage = "long press";
    for (int k = 0; k < SLOTS; k++)   /* long press on the arrangement: the context popup at the finger */
        if (slot[k].kind == T_VIEW && slot[k].id >= 0 && !ta_grab && t - slot[k].t0 > 0.45 &&
            abs(slot[k].x - slot[k].x0) < 12 && abs(slot[k].y - slot[k].y0) < 12) {
            int multi = 0; for (int j = 0; j < SLOTS; j++) if (j != k && slot[j].kind == T_VIEW && slot[j].id >= 0) multi = 1;
            if (!multi && ctx_open(slot[k].x, slot[k].y)) { slot[k].kind = T_CTXDRAG; }
            else slot[k].t0 = t + 1e9;   /* only once */
        }
    for (int k = 0; k < SLOTS; k++)   /* long press on a note in the piano roll */
        if (slot[k].kind == T_PR && slot[k].id >= 0 && t - slot[k].t0 > 0.45 && pr_long_press_ok(k) &&
            abs(slot[k].x - slot[k].x0) < 12 && abs(slot[k].y - slot[k].y0) < 12) {
            int multi = 0; for (int j = 0; j < SLOTS; j++) if (j != k && slot[j].kind == T_PR && slot[j].id >= 0) multi = 1;
            if (!multi && ctx_open_note(slot[k].x, slot[k].y)) slot[k].kind = T_CTXDRAG;
        }
    { static int was_stale; int st = song_stale(); if (st != was_stale) { was_stale = st; model_dirty = 1; } }
    {
        static double last_vis;
        panel_tick(t);
        pads_tick(t);
        ui_leds(0);   /* blinking keys (record-ready) change without a redraw */
        ui_peek_tick(t);
        ui_reconnect_tick();
        rec_tick(t);
        sel_tick(t);
        for (int pn = 0; pn < 2; pn++) if (ui.view[pn]->tick) ui.view[pn]->tick(t);
        if (ui.overlay && ui.overlay->tick) ui.overlay->tick(t);   /* Home, Settings: what they show on their own */
        double pd = perf_now();
        if (model_dirty && t - lr_last_draw >= lr_draw_gap()) {
            lr_stage = "draw"; ui_draw(); model_dirty = 0; vis_dirty = 0; ui_bar_dirty = 0; lr_last_draw = t;
            lr_stage = "present"; present();
            double e = perf_now(); perf.draws++; perf.draw += e - pd;
            if (perf.in_t) { double l = e - perf.in_t; perf.lat += l; perf.lat_n++; if (l > perf.lat_max) perf.lat_max = l; perf.in_t = 0; }
        }
        else if (!model_dirty) {
            int drew = 0;
            if (vis_dirty && t - last_vis > 0.033) { lr_stage = "draw image"; ui_draw_visual(); last_vis = t; drew = 1; }
            if (ui_bar_dirty) { lr_stage = "draw bar"; ui_draw_bar_partial(); drew = 1; }
            if (ui_pdirty[0] || ui_pdirty[1]) { lr_stage = "draw damage"; drew |= ui_draw_dirty(); }
            if (ui_ph_dirty) { lr_stage = "draw playhead"; drew |= ui_draw_playhead(); }
            lr_stage = "session anim"; drew |= ss_anim(t);
            lr_stage = "meters"; drew |= mx_anim(t);
            lr_stage = "present"; present();
            if (drew) { perf.partials++; perf.partial += perf_now() - pd; }
        }
    }
    if (mac_known && t - mac_last > 5) mac_known = 0;   /* the helper silent: fall back to broadcast */
    if (t - last_hello > 0.5) { send_hello(); wave_tick(t); last_hello = t; }
    if (home_quit) return 1;   /* Exit Live Remote or Power off on Home */
    lr_stage = "present"; present();
    if (dump_f) fflush(dump_f);
    { double b = perf_now() - pf0; perf.frames++; perf.busy += b; if (b > perf.max_frame) perf.max_frame = b; }
    return 0;
}

static void lr_shutdown(void) {   /* let go of everything we hold before leaving, then blank the screen */
    xs_shutdown();     /* a tool's result in Live: kept or discarded, never left half done */
    xh_unload_all();
    for (int s = 0; s < SLOTS; s++) if (slot[s].down) touch_up(s);
    ui_release_all();
    panel_release();
    fill(0, 0, SW, SH, 0); present();   /* (the screen is the kernel's again once lrmpc ends: nothing drawn here stays) */
    if (dump_f) fclose(dump_f);
}

#ifndef LR_HOST
int main(int argc, char **argv) {
    int r = lr_init(argc, argv);
    if (r) return r < 0 ? 0 : r;
    while (!quit && !lr_frame()) {}
    lr_shutdown();
    return home_quit == HOME_QUIT_POWEROFF ? LR_EXIT_POWEROFF : 0;   /* lrmpc.sh: power off, else the MPC app back */
}
#endif
