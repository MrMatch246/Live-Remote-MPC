/* view_mixer.c: the Mixer (Track Mix) in the upper pane. Push 3's mixer look at x 4/3:
 * eight strips on Push's 8-column grid (160 px), tracks in the Overview's order (folded groups closed), then the
 * returns, then Main; the window moves just far enough to keep the selected strip in view.
 *
 *   strip   mute / solo / arm buttons (in the track's colour; arm red, like every record state)
 *           send rows (Large and Full only: as many as fit, a dial each)
 *           stereo meter with peak hold, the fader, pan dial, Live's own value texts
 *           name with the track's colour line (as under the device page)
 * Text, buttons, dials and the strip width never change with the pane; a taller pane adds send rows and fader
 * length. The selected strip is lit; the gold frame marks what the Q-Links reach (the selected strip, or four strips
 * in Volumes / Pans).
 *
 * Q-Link banks: Track (volume, pan, send A, send B of the selected track), Sends C-F, G-J ... (when there are more
 * returns), Volumes and Pans (the group of four strips that holds the selection). The banks are also the action row.
 * Touch: a vertical drag on a fader, dial or send turns it (an automation gesture while the finger is down), a tap
 * on a button toggles it, a tap anywhere else on a strip selects its track. Hardware: wheel = track (Shift: by four),
 * Q-Links, Q-Link key = bank, Track Mute / Shift + Track Mute for mute and solo, Arm in the action row, wheel press =
 * the track's devices, + = a new return track.
 *
 * Data: MT lines (values with Live's texts, mute / solo / arm), streamed by the script's mixer.py while the view is
 * shown (mixv 1 / 0). Meters (meters.c): Live's real-time meters of the strips on screen (mtr names them), or the
 * script's ML lines; they animate alone, strip by strip, at the screen's frame rate (mx_anim). */

#define MX_SENDS 12
#define MX_COL 160                   /* Push's column x 4/3 */
#define MX_PER (SW / MX_COL)
#define MX_BTN_Y 6
#define MX_BTN_H 28
#define MX_SEND_Y 42                 /* first send row (Large / Full) */
#define MX_SEND_H 48
#define MX_NAME_H 26                 /* name row at the bottom */
#define MX_PAN_R 20
#define MX_SEND_R 15
#define MX_HOLD 0.6                  /* s: a value set here wins over Live's echo for this long */
#define MX_ZERO_DB 0.85              /* Live's volume: 0 dB at 0.85 of the fader */
#define MX_OFF 0x4A4E4A
#define MX_SEL_BG 0x2A2C2A
#define MX_REC 0xE5483A              /* the frame's colours (ui.c is included after the views) */
#define MX_GOLD 0xC8A040             /* the Q-Link gold: what the hardware reaches */
#define MX_TEXT 0xE6E6E6

static struct mxt {
    int have, mute, solo, arm, ns, send_on[MX_SENDS];
    double vol, pan, send[MX_SENDS];
    char vols[24], pans[16], sends[MX_SENDS][24];
    double local_t[2 + MX_SENDS];    /* when the MPC last set volume, pan, send k */
} mixv[MAX_TRACKS];

static int ui_view_clear(const struct viewdef *v);   /* ui.c */
static int ui_view_shown(const struct viewdef *v);
static void ui_dim(int x0, int y0, int w, int h);
static const struct viewdef vw_mixer, vw_song;

/* ---- lines ---- */
static void mx_line(char *l) {
    if (l[1] == 'L') {   /* ML <i>:<left>:<right> ...: the meters' fallback (meters.c); they draw themselves */
        char *q = l + 2; int i, g; double a, b;
        while (sscanf(q, " %d:%lf:%lf%n", &i, &a, &b, &g) == 3) { q += g; mt_script(i, fin(a), fin(b)); }
        return;
    }
    char *f[12]; int n = pg_split(l, f, 12, '\t');   /* MT i mute solo arm vol vols pan pans sends */
    if (n < 10) return;
    int i = atoi(f[1]);
    if (i < 0 || i >= MAX_TRACKS) return;
    struct mxt *m = &mixv[i];
    struct mxt before = *m;
    double t = now_s();
    m->have = 1; m->mute = atoi(f[2]); m->solo = atoi(f[3]); m->arm = atoi(f[4]);
    if (t - m->local_t[0] > MX_HOLD) m->vol = fin(atof(f[5]));
    pg_copy(m->vols, sizeof m->vols, f[6]);
    if (t - m->local_t[1] > MX_HOLD) m->pan = fin(atof(f[7]));
    pg_copy(m->pans, sizeof m->pans, f[8]);
    char *s[MX_SENDS]; int k = f[9][0] ? pg_split(f[9], s, MX_SENDS, '|') : 0;
    m->ns = k;
    for (int j = 0; j < k; j++) {
        char *c = strchr(s[j], ':');
        m->send_on[j] = c != NULL;
        if (!c) { m->sends[j][0] = 0; continue; }
        *c = 0;
        if (t - m->local_t[2 + j] > MX_HOLD) m->send[j] = fin(atof(s[j]));
        pg_copy(m->sends[j], sizeof m->sends[j], c + 1);
    }
    /* drawn again when it changed something the screen shows (the Mixer; the Song's Track bank on the Q-Links) */
    if (memcmp(&before, m, sizeof *m) && (ui_view_shown(&vw_mixer) || ui_view_shown(&vw_song))) model_dirty = 1;
}

/* ---- the strips: tracks as the Overview shows them, then returns, then Main ---- */
static int mx_strips(int *ids) {
    int n = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < song.nt; i++) {
            char k = song.t[i].kind;
            if ((pass == 0 && (k == 't' || k == 'g') && !hidden_by_fold(i)) || (pass == 1 && k == 'r') || (pass == 2 && k == 'm'))
                ids[n++] = i;
        }
    return n;
}
static int mx_index(const int *ids, int n, int track) { for (int k = 0; k < n; k++) if (ids[k] == track) return k; return -1; }
static int mx_returns(int *ret) { int n = 0; for (int i = 0; i < song.nt && n < MX_SENDS; i++) if (song.t[i].kind == 'r') ret[n++] = i; return n; }
static int mx_first;   /* the first strip shown */
static int mx_window(const int *ids, int n) {   /* moves just far enough to keep the selection in view */
    int s = mx_index(ids, n, tp.sel);
    if (s >= 0) {
        if (s < mx_first) mx_first = s;
        if (s >= mx_first + MX_PER) mx_first = s - MX_PER + 1;
    }
    if (mx_first > n - MX_PER) mx_first = n - MX_PER;
    if (mx_first < 0) mx_first = 0;
    return mx_first;
}
static void mx_select(int track) {
    if (track < 0 || track >= song.nt || track == tp.sel) return;
    sel_track(track);
}

/* ---- Q-Link banks ---- */
enum { MB_TRACK, MB_SENDS, MB_VOLS, MB_PANS };
static int mx_bk = MB_TRACK, mx_bpage;   /* MB_SENDS: page 0 = sends C-F */
static int mx_send_pages(void) { int r[MX_SENDS], n = mx_returns(r); return n > 2 ? (n - 2 + 3) / 4 : 0; }
static int mx_nbanks(void) { return 3 + mx_send_pages(); }
static int mx_bank_index(void) {
    int p = mx_send_pages();
    if (mx_bk == MB_SENDS && mx_bpage >= p) { mx_bk = p ? MB_SENDS : MB_TRACK; mx_bpage = p ? p - 1 : 0; }   /* returns went */
    return mx_bk == MB_TRACK ? 0 : mx_bk == MB_SENDS ? 1 + mx_bpage : mx_bk == MB_VOLS ? 1 + p : 2 + p;
}
static void mx_bank_set(int idx) {
    int p = mx_send_pages();
    idx = bnd(idx, 0, mx_nbanks() - 1);
    if (idx == 0) mx_bk = MB_TRACK;
    else if (idx <= p) { mx_bk = MB_SENDS; mx_bpage = idx - 1; }
    else mx_bk = idx == p + 1 ? MB_VOLS : MB_PANS;
    model_dirty = 1;
}
static void mx_bank_name(int idx, char *b, size_t n) {
    int p = mx_send_pages();
    if (idx == 0) snprintf(b, n, "Track");
    else if (idx <= p) { int s0 = 2 + (idx - 1) * 4, r[MX_SENDS], nr = mx_returns(r), s1 = s0 + 3 < nr ? s0 + 3 : nr - 1;
                         if (s1 > s0) snprintf(b, n, "Sends %c-%c", 'A' + s0, 'A' + s1); else snprintf(b, n, "Send %c", 'A' + s0); }
    else snprintf(b, n, "%s", idx == p + 1 ? "Volumes" : "Pans");
}
/* what Q-Link q reaches: the track and the parameter ('v', 'p' or a send k as 's' with *send = k); 0 none */
static int mx_target(int q, int *track, char *which, int *send) {
    int ids[MAX_TRACKS], n = mx_strips(ids), r[MX_SENDS], nr = mx_returns(r);
    *send = -1;
    if (mx_bk == MB_VOLS || mx_bk == MB_PANS) {
        int s = mx_index(ids, n, tp.sel), g = (s < 0 ? 0 : s) / 4 * 4 + q;
        if (g >= n) return 0;
        *track = ids[g]; *which = mx_bk == MB_VOLS ? 'v' : 'p';
        return 1;
    }
    if (tp.sel < 0 || tp.sel >= song.nt) return 0;
    *track = tp.sel;
    if (mx_bk == MB_TRACK && q < 2) { *which = q ? 'p' : 'v'; return 1; }
    int k = mx_bk == MB_TRACK ? q - 2 : 2 + mx_bpage * 4 + q;
    if (song.t[tp.sel].kind == 'm' || k >= nr || k >= mixv[tp.sel].ns || !mixv[tp.sel].send_on[k]) return 0;
    *which = 's'; *send = k;
    return 1;
}

/* ---- values ---- */
static double *mx_value(int track, char which, int send) {
    struct mxt *m = &mixv[track];
    return which == 'v' ? &m->vol : which == 'p' ? &m->pan : &m->send[send];
}
static void mx_param_name(char which, int send, char *b, size_t n) {
    if (which == 's') snprintf(b, n, "s%d", send); else snprintf(b, n, "%c", which);
}
static void mx_set(int track, char which, int send, double v) {
    if (track < 0 || track >= song.nt) return;
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    double *p = mx_value(track, which, send);
    if (fabs(*p - v) < 1e-5) return;
    *p = v;
    mixv[track].local_t[which == 'v' ? 0 : which == 'p' ? 1 : 2 + send] = now_s();
    char w[8]; mx_param_name(which, send, w, sizeof w);
    live_cmd("mxv %d %s %.4f", track, w, v);
    model_dirty = 1;
}
static void mx_gesture(int track, char which, int send, int on) {
    char w[8]; mx_param_name(which, send, w, sizeof w);
    live_cmd("mxg %d %s %d", track, w, on);
}
static void mx_toggle(int track, int what) {   /* 0 mute, 1 solo, 2 arm */
    if (track < 0 || track >= song.nt) return;
    struct mxt *m = &mixv[track];
    int *f = what == 0 ? &m->mute : what == 1 ? &m->solo : &m->arm;
    if (*f < 0) return;
    *f = !*f;
    live_cmd("%s %d %d", what == 0 ? "mute" : what == 1 ? "solo" : "arm", track, *f);
    model_dirty = 1;
}
static uint32_t mx_color(int track) { return pg_lift(song.t[track].color); }

/* ---- geometry: fixed rows, a taller pane adds send rows (as many as there are returns) and fader length ---- */
static int mx_y = 52, mx_h = 213;   /* the pane, from the last draw */
static int mx_send_rows(int h) {
    int r[MX_SENDS], nr = mx_returns(r), extra = h - 213;
    int fit = extra >= MX_SEND_H + 40 ? (extra - 40) / MX_SEND_H : 0;
    return nr < fit ? nr : fit;
}
static int mx_send_first(int rows) {   /* the send rows show the sends the Q-Links reach */
    int r[MX_SENDS], nr = mx_returns(r), want = mx_bk == MB_SENDS ? 2 + mx_bpage * 4 : 0, f = 0;
    if (want + 4 > f + rows) f = want + 4 - rows;
    if (f > want) f = want;
    if (f > nr - rows) f = nr - rows;
    return f < 0 ? 0 : f;
}
static int mx_body_y(int h) { return MX_SEND_Y + mx_send_rows(h) * MX_SEND_H; }   /* relative to the pane */
static int mx_body_end(int h) { return h - MX_NAME_H - 4; }
static void mx_fader_span(int y0, int h, int *top, int *bot) { *top = y0 + mx_body_y(h) + 12; *bot = y0 + mx_body_end(h) - 10; }

/* ---- drawing ---- */
static void mx_button(int x, int y, int w, const char *label, int on, uint32_t col, int arm) {
    if (on) rbox(x, y, w, MX_BTN_H, 5, arm ? MX_REC : col);
    else rframe(x, y, w, MX_BTN_H, 5, 1, MX_OFF);
    if (arm) circle(x + w / 2, y + MX_BTN_H / 2, 6, on ? PG_BG : PG_LABEL, 0);
    else text(&font_light19, x + (w - text_width(&font_light19, label)) / 2, y + (MX_BTN_H - font_light19.height) / 2, label, on ? PG_BG : PG_LABEL);
}
/* the meters on screen as the last full draw laid them out: mx_anim draws only the ones whose pixels moved */
static struct mxm { int x, top, bot, track; uint32_t dim, bg; struct mtpx px; } mx_mv[MX_PER];
static int mx_nmv, mx_focused;
static void mx_draw_strip(int x, int y0, int h, int track, int sel, int send_first, int rows) {
    const struct m_track *t = &song.t[track];
    struct mxt *m = &mixv[track];
    uint32_t col = mx_color(track), ink = m->mute > 0 ? PG_INACTIVE : col;
    if (sel) rbox(x + 3, y0 + 2, MX_COL - 6, h - 4, 8, MX_SEL_BG);
    /* buttons */
    if (t->kind != 'm') {
        mx_button(x + 8, y0 + MX_BTN_Y, 44, "M", m->mute > 0, col, 0);
        mx_button(x + 58, y0 + MX_BTN_Y, 44, "S", m->solo > 0, col, 0);
        if (m->arm >= 0) mx_button(x + 108, y0 + MX_BTN_Y, 44, "", m->arm > 0, col, 1);
    }
    /* sends */
    int r[MX_SENDS], nr = mx_returns(r);
    for (int k = 0; k < rows; k++) {
        int s = send_first + k, ry = y0 + MX_SEND_Y + k * MX_SEND_H;
        if (s >= nr || t->kind == 'm' || s >= m->ns || !m->send_on[s]) continue;
        pg_dial(x + 24, ry + MX_SEND_H / 2, MX_SEND_R, m->send[s], 0, ink, 1);
        am_mark(x + 24 + MX_SEND_R, ry + MX_SEND_H / 2 - MX_SEND_R, am_state(track, 2 + s), 4);   /* automated: red, overridden: grey */
        text_fit(&font_light19, x + 48, ry + 1, song.t[r[s]].name, PG_LABEL, MX_COL - 56);
        text_fit(&font_light19, x + 48, ry + 22, m->sends[s], m->mute > 0 ? PG_INACTIVE : MX_TEXT, MX_COL - 56);
    }
    /* meter, 0 dB tick, fader */
    int top, bot; mx_fader_span(y0, h, &top, &bot);
    uint32_t dim = m->mute > 0 ? 0x3A3C3A : 0;
    if (mx_nmv < MX_PER) {
        struct mxm *v = &mx_mv[mx_nmv++];
        v->x = x + 12; v->top = top; v->bot = bot; v->track = track; v->dim = dim; v->bg = sel ? MX_SEL_BG : PG_BG;
        mt_draw(v->x, top, bot, track, dim, v->bg, &v->px);
    }
    int fx = x + 46, zy = bot - (int)((bot - top) * MX_ZERO_DB);
    fill(x + 26, zy, 14, 1, 0x6A6C6A);   /* 0 dB, from the meter to the fader */
    fill(fx - 2, top, 4, bot - top, MX_OFF);
    int vy = bot - (int)lround((bot - top) * (m->vol < 0 ? 0 : m->vol > 1 ? 1 : m->vol));
    fill(fx - 2, vy, 4, bot - vy, ink);
    rbox(fx - 15, vy - 6, 30, 12, 3, 0xD4D6D4);
    fill(fx - 9, vy - 1, 18, 2, ink);
    am_mark(fx + 22, top + 4, am_state(track, 0), 5);   /* the volume's automation: red, overridden grey (Live) */
    /* pan and the value texts */
    int by = y0 + mx_body_y(h), cx = x + 112;
    pg_dial(cx, by + 6 + MX_PAN_R, MX_PAN_R, m->pan, 0.5, ink, 1);
    am_mark(cx + MX_PAN_R + 4, by + 8, am_state(track, 1), 4);
    if (m->have) {
        text(&font_light19, cx - text_width(&font_light19, m->pans) / 2, by + 10 + 2 * MX_PAN_R, m->pans, PG_LABEL);
        int vw = text_width(&font_book19, m->vols), vx = cx - vw / 2;
        if (vx + vw > x + MX_COL - 6) vx = x + MX_COL - 6 - vw;
        text(&font_book19, vx, y0 + mx_body_end(h) - font_book19.height - 2, m->vols, m->mute > 0 ? PG_INACTIVE : MX_TEXT);
    }
    /* name, under its colour line */
    int ny = y0 + h - MX_NAME_H, tx = x + 10;
    fill(x + 4, ny, MX_COL - 10, sel ? 3 : 2, col);
    if (t->kind == 'g') { for (int b = 0; b < 3; b++) fill(tx + b * 4, ny + 8, 2, 12, col); tx += 16; }
    /* between the colour line and the frame / window bar at the pane's bottom (3 px each): an underscore below the
     * baseline stays visible */
    text_fit(&font_light19, tx, text_mid(&font_light19, ny + 3, MX_NAME_H - 6), t->name, sel ? 0xFFFFFF : col, MX_COL - (tx - x) - 8);
}
static void mx_draw(int x0, int y0, int w, int h, int focused) {
    (void)w;
    mx_y = y0; mx_h = h; mx_nmv = 0; mx_focused = focused;
    mt_step(now_s());
    fill(x0, y0, SW, h, PG_BG);
    int ids[MAX_TRACKS], n = mx_strips(ids), first = mx_window(ids, n), rows = mx_send_rows(h), sf = mx_send_first(rows);
    for (int k = 0; k < MX_PER && first + k < n; k++)
        mx_draw_strip(x0 + k * MX_COL, y0, h, ids[first + k], ids[first + k] == tp.sel, sf, rows);
    /* the gold frame: what the Q-Links reach */
    int s = mx_index(ids, n, tp.sel), a = s, b = s;
    if (mx_bk == MB_VOLS || mx_bk == MB_PANS) { a = (s < 0 ? 0 : s) / 4 * 4; b = a + 3 < n - 1 ? a + 3 : n - 1; }
    if (a < first) a = first;
    if (b > first + MX_PER - 1) b = first + MX_PER - 1;
    if (s >= 0 && b >= a) rframe(x0 + (a - first) * MX_COL + 1, y0 + 1, (b - a + 1) * MX_COL - 2, h - 2, 8, 2, MX_GOLD);
    if (n > MX_PER) {   /* where the window is among all strips */
        int bw = SW * MX_PER / n, bx = SW * first / n;
        fill(x0 + bx, y0 + h - 3, bw, 3, 0x5A5C5A);
    }
}

/* the meters alone, each in its own rectangle, at the screen's frame rate (none while a full draw is due) */
static double mx_anim_t;
static int mx_anim(double t) {   /* 1: drew something */
    if (!mx_nmv || !ui_view_clear(&vw_mixer) || t - mx_anim_t < 1.0 / 60) return 0;
    mx_anim_t = t;
    mt_step(t);
    int drew = 0;
    for (int i = 0; i < mx_nmv; i++) {
        struct mxm *v = &mx_mv[i];
        if (!mt_changed(v->track, v->bot - v->top, &v->px)) continue;
        mt_draw(v->x, v->top, v->bot, v->track, v->dim, v->bg, &v->px);
        if (!mx_focused) ui_dim(v->x, v->top - 1, MT_W, v->bot - v->top + 2);
        present();   /* this meter alone */
        drew = 1;
    }
    return drew;
}
/* the strips whose meters Live sends in real time (Live's pool is 9): those on screen, told again every 2 s (UDP) */
static char mx_mtr_sent[200]; static double mx_mtr_t;
static void mx_meters_want(int on, double t) {
    char b[200] = "mtr"; size_t n = 3;
    if (on) {
        int ids[MAX_TRACKS], c = mx_strips(ids), first = mx_window(ids, c);
        for (int k = 0; k < MX_PER && first + k < c; k++) n += (size_t)snprintf(b + n, sizeof b - n, " %d", ids[first + k]);
    }
    if (strcmp(b, mx_mtr_sent) || (on && t - mx_mtr_t > 2.0)) {
        live_cmd("%s", b);
        snprintf(mx_mtr_sent, sizeof mx_mtr_sent, "%s", b); mx_mtr_t = t;
    }
}
static void mx_tick(double t) { mx_meters_want(1, t); }

/* ---- input ---- */
static struct { int on, track, kind, send, moved, x0, y0; double v0; } mx_t;   /* kind: 0 tap, 1 fader, 2 pan, 3 send, 4 button */
static int mx_touch(int phase, int x, int y) {
    int pane_y = mx_y, h = mx_h;
    if (phase == 0) {
        int ids[MAX_TRACKS], n = mx_strips(ids), first = mx_window(ids, n), k = x / MX_COL;
        if (k >= MX_PER || first + k >= n) return 0;
        int track = ids[first + k], rx = x - k * MX_COL, ry = y - pane_y, rows = mx_send_rows(h);
        mx_t = (typeof(mx_t)){1, track, 0, -1, 0, x, y, 0};
        const struct m_track *t = &song.t[track];
        if (ry < MX_SEND_Y - 2) {   /* the buttons, generous: the whole row */
            if (t->kind == 'm') return 1;
            mx_t.kind = 4; mx_t.send = rx < 55 ? 0 : rx < 105 ? 1 : 2;
            if (mx_t.send == 2 && mixv[track].arm < 0) mx_t.kind = 0;
        } else if (ry < mx_body_y(h)) {
            int s = mx_send_first(rows) + (ry - MX_SEND_Y) / MX_SEND_H;
            if (t->kind != 'm' && s < mixv[track].ns && mixv[track].send_on[s]) { mx_t.kind = 3; mx_t.send = s; mx_t.v0 = mixv[track].send[s]; }
        } else if (ry < h - MX_NAME_H) {
            if (rx < 74 || ry > mx_body_y(h) + 2 * MX_PAN_R + 40) { mx_t.kind = 1; mx_t.v0 = mixv[track].vol; }
            else { mx_t.kind = 2; mx_t.v0 = mixv[track].pan; }
        }
        return 1;
    }
    if (!mx_t.on) return 0;
    int dy = mx_t.y0 - y;
    if (phase == 1) {
        if (!mx_t.moved && abs(dy) < 6 && abs(x - mx_t.x0) < 12) return 1;
        if (mx_t.kind >= 1 && mx_t.kind <= 3) {
            char which = mx_t.kind == 1 ? 'v' : mx_t.kind == 2 ? 'p' : 's';
            if (!mx_t.moved) mx_gesture(mx_t.track, which, mx_t.send, 1);
            int top, bot; mx_fader_span(pane_y, h, &top, &bot);
            double scale = mx_t.kind == 1 ? bot - top : 160;   /* the fader follows the finger; dials 160 px */
            if (ui_shift_now()) scale *= 4;
            mx_set(mx_t.track, which, mx_t.send, mx_t.v0 + dy / scale);
        }
        mx_t.moved = 1;
        return 1;
    }
    /* up */
    if (mx_t.moved && mx_t.kind >= 1 && mx_t.kind <= 3)
        mx_gesture(mx_t.track, mx_t.kind == 1 ? 'v' : mx_t.kind == 2 ? 'p' : 's', mx_t.send, 0);
    else if (!mx_t.moved && mx_t.kind == 4) mx_toggle(mx_t.track, mx_t.send);
    else if (!mx_t.moved) mx_select(mx_t.track);
    mx_t.on = 0;
    return 1;
}
static void mx_wheel(int d, int shift) {
    int ids[MAX_TRACKS], n = mx_strips(ids), s = mx_index(ids, n, tp.sel);
    if (!n) return;
    s = s < 0 ? 0 : s + d * (shift ? 4 : 1);
    mx_select(ids[bnd(s, 0, n - 1)]);
}
static void mx_press(void) { if (tp.sel >= 0 && tp.sel < song.nt) ui_go(&vw_devices); }   /* open the track: its devices */
static void mx_add(void) { live_cmd("track_add return"); toast("New return track"); }

static void mx_qlinks(struct uiql *q) {
    for (int i = 0; i < 4; i++) {
        int track, send; char which;
        if (!mx_target(i, &track, &which, &send)) continue;
        struct mxt *m = &mixv[track];
        q[i].valid = 1; q[i].col = mx_color(track);
        q[i].v = *mx_value(track, which, send); q[i].neutral = which == 'p' ? 0.5 : 0;
        if (mx_bk == MB_VOLS || mx_bk == MB_PANS) snprintf(q[i].name, sizeof q[i].name, "%s", song.t[track].name);
        else if (which == 's') { int r[MX_SENDS]; mx_returns(r); snprintf(q[i].name, sizeof q[i].name, "%s", song.t[r[send]].name); }
        else snprintf(q[i].name, sizeof q[i].name, "%s", which == 'v' ? "Volume" : "Pan");
        snprintf(q[i].value, sizeof q[i].value, "%s", !m->have ? "" : which == 'v' ? m->vols : which == 'p' ? m->pans : m->sends[send]);
        q[i].aset = 1; q[i].at = track; q[i].ap = which == 'v' ? 0 : which == 'p' ? 1 : 2 + send;   /* the script's mixer pids */
    }
}
static void mx_qturn(int q, int d, int fine) {
    int track, send; char which;
    if (!mx_target(q, &track, &which, &send)) return;
    double step = fine ? 0.001 : abs(d) >= 3 ? 0.01 : 0.004;   /* slow turns: fine steps, fast turns: coarse */
    mx_set(track, which, send, *mx_value(track, which, send) + d * step);
}
static void mx_qtouch(int q, int on) {
    static struct { int track, send; char which; } held[4];
    if (on) {
        int track, send; char which;
        if (!mx_target(q, &track, &which, &send)) { held[q].which = 0; return; }
        held[q].track = track; held[q].send = send; held[q].which = which;
        mx_gesture(track, which, send, 1);
    } else if (held[q].which) { mx_gesture(held[q].track, held[q].which, held[q].send, 0); held[q].which = 0; }
}
static void mx_bank(int d) { mx_bank_set((mx_bank_index() + d + mx_nbanks()) % mx_nbanks()); }
static void mx_bank_text(char *b, size_t n) {
    int idx = mx_bank_index();
    mx_bank_name(idx, b, n);
    if (mx_bk == MB_VOLS || mx_bk == MB_PANS) {
        int ids[MAX_TRACKS], c = mx_strips(ids), s = mx_index(ids, c, tp.sel), a = (s < 0 ? 0 : s) / 4 * 4;
        size_t l = strlen(b);
        snprintf(b + l, n - l, "  %d-%d", a + 1, a + 4 < c ? a + 4 : c);
    }
}

enum { MXA_BANK, MXA_ARM, MXA_IO };
static const struct viewdef vw_io;
static int mx_actions(struct uiact *a, int max) {
    int n = 0, nb = mx_nbanks(), cur = mx_bank_index();
    for (int b = 0; b < nb && n < max; b++, n++) {
        a[n].id = MXA_BANK; a[n].arg = b; a[n].on = b == cur;
        mx_bank_name(b, a[n].label, sizeof a[n].label);
    }
    if (tp.sel >= 0 && tp.sel < song.nt && mixv[tp.sel].arm >= 0 && n < max) {   /* the key path of the arm button */
        a[n].id = MXA_ARM; a[n].arg = 0; a[n].on = mixv[tp.sel].arm > 0; snprintf(a[n].label, sizeof a[n].label, "Arm"); n++;
    }
    if (n < max) { a[n].id = MXA_IO; a[n].arg = 0; a[n].on = 0; snprintf(a[n].label, sizeof a[n].label, "Track I/O"); n++; }
    return n;
}
static void mx_action(int id, int arg) {
    if (id == MXA_BANK) mx_bank_set(arg);
    else if (id == MXA_ARM) mx_toggle(tp.sel, 2);
    else if (id == MXA_IO) ui_go(&vw_io);
}
/* the stream has more than one user (this view, the Song's Track bank): on while any of them needs it */
static int mx_users;
static void mx_stream(int d) {
    int was = mx_users > 0;
    mx_users += d; if (mx_users < 0) mx_users = 0;
    if ((mx_users > 0) != was) live_cmd("mixv %d", mx_users > 0);   /* off: the script ends any open gesture */
}
static void mx_enter(void) { mx_stream(1); mx_nmv = 0; }
static void mx_leave(void) {
    mx_stream(-1);
    mx_meters_want(0, now_s());
    mx_t.on = 0; mx_nmv = 0;
}

static const char *const mx_help[] = {
    "=Mixer", "",
    "#On the screen", "",
    "Tap a strip", "select its track",
    "Tap M, S, arm", "mute, solo, arm the track (Main has none)",
    "Drag a fader or pan", "turn it (Shift: finer); held, Live writes automation (Live's touch)",
    "Drag a send", "turn it (the sends show in Large and Full)",
    "Dots", "red: automated, grey: overridden (Re-Enable in the status bar)",
    "#Wheel and keys", "",
    "Wheel", "the selected track (Shift: by four)",
    "Wheel press", "the track's devices",
    "+", "a new return track",
    "Track Mute", "mute the selected track; held: the pads are tracks",
    "Shift + Track Mute", "solo the selected track",
    "Erase + Q-Link", "the parameter to Live's default",
    "#Q-Links", "",
    "Q-Links", "the bank in the gold frame (Shift: fine); held, Live writes automation",
    "Q-Link key", "Track (Volume, Pan, the first two sends), the further sends by four, then Volumes and Pans of four strips (Shift: back)",
    "#Action row", "",
    "Banks", "the same banks as the Q-Link key",
    "Arm", "the track's arm (tracks that have one)",
    "Track I/O", "the track's inputs, outputs and monitoring (also Shift + Track Mix)",
    NULL};
static const struct viewdef vw_mixer = {
    .help = mx_help,
    .name = "Mixer", .key = "Track Mix", .pane = UI_UPPER,
    .draw = mx_draw, .touch = mx_touch, .wheel = mx_wheel, .press = mx_press,
    .actions = mx_actions, .action = mx_action,
    .qlinks = mx_qlinks, .qturn = mx_qturn, .qtouch = mx_qtouch, .bank = mx_bank, .bank_text = mx_bank_text,
    .enter = mx_enter, .leave = mx_leave, .add = mx_add, .tick = mx_tick,
};
