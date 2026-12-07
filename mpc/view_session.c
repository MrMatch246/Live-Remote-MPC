/* view_session.c: Session (Shift + Main, red label Grid), the clip grid in the lower pane (
 * 15.2, 15.3, 16.3, 10), and the grid data the pads' Launch mode shows (pads.c).
 *
 * Tracks x scenes in Live's state colours (playing, queued, recording, stopped, deactivated, empty with / without a
 * stop button, armed), Live's launch / stop targets at the left of every slot, the stop row under the clips, the
 * scene column with its own launch targets, tempo and signature. Two tabs: Grid and Clip (the selected clip's launch
 * settings, four controls in the Q-Links' columns). Scene and clip names / colours have their own editors in the pane.
 *
 * Hardware: wheel = scene, Shift + wheel = track (past the last track: the scene column), wheel press = launch the
 * selected scene, Next Seq / XYFX = next / previous scene, Copy = carry a copy of the clip (wheel / Shift + wheel
 * move it, wheel press places, - cancels) or duplicate the scene, Shift + Copy = delete the clip / scene, Erase =
 * clear the clip's notes, + = a new clip in the empty slot (MIDI) or a new scene, Q-Links: clip launch settings or
 * the scene's tempo, signature, colour; the action row reaches everything else (Shift + wheel press).
 * Touch: tap a target = launch / stop / record, tap elsewhere = select, double tap = open the clip, drag a clip = move
 * it (Shift: copy; onto a clip: replaced), long press = the popup (menus.c: Copy, Copy to playhead; Paste into an empty
 * slot), two fingers = scroll.
 *
 * Data: session.py's lines GH GN GC GK for the window the MPC asks for (gw: the screen's and the pads'). */

#define SS_TRACKS 24          /* tracks cached (the window: screen and pads) */
#define SS_ROWS 40            /* scenes cached per track */
#define SS_NSC 64             /* scene lines cached (by index modulo) */
#define SS_COLS 8             /* track columns on the screen, as Push */
#define SS_SCW 200            /* the scene column */
#define SS_ROW_MIN 44         /* a slot is never lower than the touch minimum */
#define SS_ROW_MAX 64
#define SS_TGT 40             /* the launch / stop target at the left of a slot (touch) */
#define SS_NAME_X 34          /* where a slot's name starts (its icon is drawn left of it) */
#define SS_BG 0x1E1E1E
#define SS_SLOT 0x2A2A2A
#define SS_HEAD 0x161616
#define SS_LINE 0x333333
#define SS_TEXT 0xE6E6E6
#define SS_DIM 0x8A8C8A
#define SS_ICON 0x6A6C6A
#define SS_SEL 0x3A3C3A
#define SS_PLAY 0x4CD964
#define SS_REC 0xE5483A
#define SS_GOLD 0xC8A040

/* Live's 70 clip / scene colours (colour index order) */
static const uint32_t ss_palette[70] = {
    0xFF94A6, 0xFFA529, 0xCC9927, 0xF7F47C, 0xBFFB00, 0x1AFF2F, 0x25FFA8, 0x5CFFE8, 0x8BC5FF, 0x5480E4, 0x92A7FF, 0xD86CE4, 0xE553A0, 0xFFFFFF,
    0xFF3636, 0xF66C03, 0x99724B, 0xFFF034, 0x87FF67, 0x3DC300, 0x00BFAF, 0x19E9FF, 0x10A4EE, 0x007DC0, 0x886CE4, 0xB677C6, 0xFF39D4, 0xD0D0D0,
    0xE2675A, 0xFFA374, 0xD3AD71, 0xEDFFAE, 0xD2E498, 0xBAD074, 0x9BC48D, 0xD4FDE1, 0xCDF1F8, 0xB9C1E3, 0xCDBBE4, 0xAE98E5, 0xE5DCE1, 0xA9A9A9,
    0xC6928B, 0xB78256, 0x99836A, 0xBFBA69, 0xA6BE00, 0x7DB04D, 0x88C2BA, 0x9BB3C4, 0x85A5C2, 0x8393CC, 0xA595B5, 0xBF9FBE, 0xBC7196, 0x7B7B7B,
    0xAF3333, 0xA95131, 0x724F41, 0xDBC300, 0x85961F, 0x539F31, 0x0A9C8E, 0x236384, 0x1A2F96, 0x2F52A2, 0x624BAD, 0xA34BAD, 0xCC2E6E, 0x3C3C3C,
};
static const char *const ss_launch_modes[4] = {"Trigger", "Gate", "Toggle", "Repeat"};
static const char *const ss_quants[15] = {"Global", "None", "8 Bars", "4 Bars", "2 Bars", "1 Bar", "1/2", "1/2T", "1/4",
                                          "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const int ss_lengths[6] = {0, 1, 2, 4, 8, 16};   /* record / new clip length in bars; 0 free; starts at 4 (sv.len_i 3), not saved */
static const int ss_dens[5] = {1, 2, 4, 8, 16};

/* ---- the model ---- */
struct ss_cell { char st, off; uint32_t col; char name[28]; };   /* st: session.py's state letter, 0 unknown */
static struct ss_track { int track, s0, n, playing, fired, flags; struct ss_cell c[SS_ROWS]; } ss_tr[SS_TRACKS];
static int ss_ntr;
static struct ss_scene { int idx, flags, num, den, colidx, has_col; double tempo; uint32_t col; char name[44]; } ss_sc[SS_NSC];
static struct { int have, nscenes, sel, flags; double sel_t; int sel_init; } ss = {0, 0, 0, 0, -10, 0};
static void ss_fresh(void) { ss.sel_init = 0; }
static const struct viewdef vw_session;
static int ui_view_clear(const struct viewdef *v);   /* ui.c: shown in its pane, nothing covers it */
static void ui_dim(int x0, int y0, int w, int h);
static struct { int have, track, scene, mode, quant, legato, midi, looping, colidx; double vel, length; } ss_clip;
enum { SS_ARMED = 1, SS_GROUP = 2, SS_MIDI = 4, SS_ARMABLE = 8, SS_ARM = 16 };   /* ARMED: records (also the pads' implicit
                                                                                     arm); ARM: Live's own Arm, shown */

static void ss_init_cache(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int i = 0; i < SS_NSC; i++) ss_sc[i].idx = -1;
}
static struct ss_track *ss_track_of(int track) {
    for (int i = 0; i < ss_ntr; i++) if (ss_tr[i].track == track) return &ss_tr[i];
    return NULL;
}
static const struct ss_cell *ss_cell(int track, int scene) {   /* NULL: not (yet) known */
    const struct ss_track *t = ss_track_of(track);
    if (!t || scene < t->s0 || scene >= t->s0 + t->n) return NULL;
    return t->c[scene - t->s0].st ? &t->c[scene - t->s0] : NULL;
}
static const struct ss_scene *ss_scene(int idx) {
    const struct ss_scene *s = idx >= 0 ? &ss_sc[idx % SS_NSC] : NULL;
    return s && s->idx == idx ? s : NULL;
}

/* GP: a playing / recording clip's position at a song beat (session.py): the MPC runs it on from the song beat and
 * the tempo (sent once, again only when Live's position leaves the estimate) */
#define SS_NGP 32
static struct ss_gp { int track, scene, secs, looping, rec; double pos, beat, ls, le; } ss_gp[SS_NGP];
static int ss_ngp;
static void ss_gp_line(char *l) {
    struct ss_gp g; char unit[4] = "b";
    if (sscanf(l + 2, "%d %d %lf %lf %3s %lf %lf %d %d", &g.track, &g.scene, &g.pos, &g.beat, unit, &g.ls, &g.le, &g.looping, &g.rec) != 9) return;
    g.secs = unit[0] == 's'; g.pos = fin(g.pos); g.beat = fin(g.beat); g.ls = fin(g.ls); g.le = fin(g.le);
    int k = 0;
    while (k < ss_ngp && ss_gp[k].track != g.track) k++;   /* one playing clip per track */
    if (k == ss_ngp) { if (ss_ngp == SS_NGP) k = 0; else ss_ngp++; }
    ss_gp[k] = g;
}
/* how far through its loop (its length, unlooped) the clip at (track, scene) is now: 0..1, -1 unknown */
static double ss_progress(int track, int scene) {
    const struct ss_gp *g = NULL;
    for (int k = 0; k < ss_ngp; k++) if (ss_gp[k].track == track && ss_gp[k].scene == scene) g = &ss_gp[k];
    if (!g) return -1;
    double rate = g->secs ? 60.0 / (tp.tempo > 0 ? tp.tempo : 120) : 1.0, pos = g->pos + (song_beat_now() - g->beat) * rate;
    if (g->rec) {   /* recording: its length grows; the bar it is in */
        double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, r = fmod(pos, bl);
        return r < 0 ? 0 : r / bl;
    }
    double len = g->le - g->ls;
    if (len <= 0) return -1;
    if (g->looping && pos >= g->le) pos = g->ls + fmod(pos - g->ls, len);
    double f = (pos - g->ls) / len;
    return f < 0 ? 0 : f > 1 ? 1 : f;
}
/* a playing clip's launch symbol pulses with the beat (bright on it, softer between), in 8 steps */
static int ss_pulse_level(void) {
    if (!tp.playing) return 7;
    double ph = fmod(song_beat_now(), 1.0); if (ph < 0) ph += 1;
    return (int)lround(3.5 + 3.5 * cos(2 * M_PI * ph));
}
static const char *ss_scene_name(int idx) { const struct ss_scene *s = ss_scene(idx); return s ? s->name : ""; }
static const char *ss_slot_name(int track, int scene) { const struct ss_cell *c = ss_cell(track, scene); return c ? c->name : ""; }
static void session_line(char *l) {   /* GH GN GC GK (session.py) */
    ss_init_cache();
    int n = 0;
    if (l[1] == 'H') {
        int ns = 0, sel = 0, fl = 0;
        if (sscanf(l + 2, "%d %d %d", &ns, &sel, &fl) != 3) return;
        ss.have = 1; ss.nscenes = bnd(ns, 0, 100000); ss.flags = fl;
        /* the scene is the MPC's own; GH only echoes it (at the start: the script's, once) */
        if (!ss.sel_init) { ss.sel_init = 1; ss.sel = bnd(sel, 0, ss.nscenes > 0 ? ss.nscenes - 1 : 0); ss.sel_t = now_s(); }
        if (ss.sel >= ss.nscenes) ss.sel = ss.nscenes - 1;
        if (ss.sel < 0 && ss.nscenes > 0) ss.sel = 0;
        if (sel != ss.sel && ss.sel >= 0 && now_s() - ss.sel_t > 0.6) {
            ss.sel_t = now_s();
            live_cmd("gsel %d %d", tp.sel >= 0 && tp.sel < song.nt && song.t[tp.sel].kind == 't' ? tp.sel : -1, ss.sel);
        }
    } else if (l[1] == 'N') {
        int idx, ci, fl; char col[16], tempo[16], sig[16];
        if (sscanf(l + 2, "%d %15s %d %d %15s %15s %n", &idx, col, &ci, &fl, tempo, sig, &n) < 6 || idx < 0) return;
        struct ss_scene *s = &ss_sc[idx % SS_NSC];
        s->idx = idx; s->flags = fl; s->colidx = ci;
        s->has_col = col[0] != '-'; s->col = s->has_col ? (uint32_t)strtoul(col, NULL, 16) & 0xFFFFFF : 0;
        s->tempo = tempo[0] == '-' ? 0 : fin(atof(tempo));
        s->num = s->den = 0;
        if (sig[0] != '-') { s->num = bnd(atoi(sig), 1, 99); char *d = strchr(sig, '/'); s->den = d ? bnd(atoi(d + 1), 1, 64) : 4; }
        snprintf(s->name, sizeof s->name, "%s", n && strcmp(l + 2 + n, "-") ? l + 2 + n : "");
    } else if (l[1] == 'C') {
        int track, s0, pl, fi, fl;
        if (sscanf(l + 2, "%d %d %d %d %d %n", &track, &s0, &pl, &fi, &fl, &n) < 5 || track < 0 || s0 < 0) return;
        struct ss_track *t = ss_track_of(track);
        if (!t) { if (ss_ntr == SS_TRACKS) return; t = &ss_tr[ss_ntr++]; }
        memset(t, 0, sizeof *t);
        t->track = track; t->s0 = s0; t->playing = pl; t->fired = fi; t->flags = fl;
        char *p = n ? l + 2 + n : NULL;
        while (p && *p && t->n < SS_ROWS) {   /* <state>[x]:<rrggbb|->:<name>, joined by | */
            char *bar = strchr(p, '|'); if (bar) *bar = 0;
            struct ss_cell *c = &t->c[t->n++];
            c->st = p[0]; c->off = p[0] && p[1] == 'x';
            char *a = strchr(p, ':'), *b = a ? strchr(a + 1, ':') : NULL;
            c->col = a && a[1] != '-' ? (uint32_t)strtoul(a + 1, NULL, 16) & 0xFFFFFF : 0xFFFFFFFF;   /* none */
            snprintf(c->name, sizeof c->name, "%s", b ? b + 1 : "");
            if (!strchr("enctprqgGT", c->st)) c->st = 'n';
            p = bar ? bar + 1 : NULL;
        }
    } else if (l[1] == 'P') {
        ss_gp_line(l); return;   /* the animation draws it (ss_anim): no full redraw */
    } else if (l[1] == 'K') {
        if (l[3] == '-') { ss_clip.have = 0; model_dirty = 1; return; }
        if (sscanf(l + 2, "%d %d %d %d %d %lf %d %lf %d %d", &ss_clip.track, &ss_clip.scene, &ss_clip.mode, &ss_clip.quant,
                   &ss_clip.legato, &ss_clip.vel, &ss_clip.midi, &ss_clip.length, &ss_clip.looping, &ss_clip.colidx) == 10) {
            ss_clip.have = 1; ss_clip.mode = bnd(ss_clip.mode, 0, 3); ss_clip.quant = bnd(ss_clip.quant, 0, 14);
            ss_clip.vel = fin(ss_clip.vel); ss_clip.length = fin(ss_clip.length);
            ctx_session_known(ss_clip.track, ss_clip.scene);   /* a popup on it: its labels with the length */
        }
    }
    model_dirty = 1;
}

/* ---- the columns: tracks and groups as Live's Session shows them (not inside a folded group) ---- */
static int ss_columns(int *ids) {
    int n = 0;
    for (int i = 0; i < song.nt; i++) if ((song.t[i].kind == 't' || song.t[i].kind == 'g') && !hidden_by_fold(i)) ids[n++] = i;
    return n;
}
static int ss_col_of(int track) {
    int ids[MAX_TRACKS], n = ss_columns(ids);
    for (int i = 0; i < n; i++) if (ids[i] == track) return i;
    return -1;
}
static int ss_beats(int bars) { return (int)lround(bars * (tp.den > 0 ? tp.num * 4.0 / tp.den : 4)); }

/* ---- the view's state ---- */
enum { SS_GRID, SS_CLIP };
enum { SSB_CLIP, SSB_SCENE };
enum { SSE_NONE, SSE_NAME, SSE_COLOUR };
enum { ST_NONE, ST_HIT, ST_CARRY, ST_SCROLL, ST_DRAG };   /* what a finger is doing */
static struct {
    int shown;                     /* in its pane */
    int col0, row0;                /* the first column / scene on the screen */
    int on_scene;                  /* the cursor is in the scene column: the selection is the scene */
    int tab, bank, len_i;
    int follow_track, follow_scene;   /* the selection last scrolled to */
    struct { int on, copy, track, scene, col, row; } carry;   /* a clip being carried: from (track, scene) to (col, row) */
    int editor, ed_clip, ed_track, ed_scene, ed_key, ed_upper, ed_colidx; char ed_text[48];
    /* the last layout (for touch) */
    int x, y, w, h, hdr, stop_h, rh, cw, nrows, gx;
    /* touch */
    int fingers, t_kind, t_a, t_b, t_x0, t_y0, t_moved; double t_t0, tap_t; int tap_a, tap_b;
    double sc_x, sc_y, acc_x, acc_y;
    /* the window asked for */
    char win[512]; double win_t;
    char box[512]; double box_t;   /* the box Live's Session view shows (gbox) */
    int qacc[4];
} sv = {.len_i = 3, .follow_track = -2, .follow_scene = -2, .tap_t = -10};
static void ui_set_detent(int d);   /* ui.c: the editors need the Compact pane */
static void open_clip_session(int track, int scene);   /* the Clip view (below) */

static int ss_sel_col(void) { return ss_col_of(tp.sel); }
static int ss_sel_track_flags(void) { const struct ss_track *t = ss_track_of(tp.sel); return t ? t->flags : 0; }
static const struct ss_cell *ss_sel_cell(void) { return sv.on_scene ? NULL : ss_cell(tp.sel, ss.sel); }
static int ss_cell_has_clip(const struct ss_cell *c) { return c && c->col != 0xFFFFFFFF && strchr("cptrq", c->st); }
static int ss_sel_has_clip(void) { return ss_cell_has_clip(ss_sel_cell()); }
/* the long-press popup's (menus.c): a Session clip's length (Live's: its loop when looped) and kind; the details come
 * for the selected slot (GK), which the long press selects */
static double ss_clip_len_of(int track, int scene) {
    return ss_clip.have && ss_clip.track == track && ss_clip.scene == scene && ss_clip.length > 0 ? ss_clip.length : -1;
}
static int ss_clip_midi_of(int track, int scene) {
    if (ss_clip.have && ss_clip.track == track && ss_clip.scene == scene) return ss_clip.midi;
    const struct ss_track *t = ss_track_of(track);
    return t && (t->flags & SS_MIDI);
}
static int ss_clip_is_sel(void) { return ss_clip.have && ss_clip.track == tp.sel && ss_clip.scene == ss.sel && !sv.on_scene; }

static void ss_select(int track, int scene) {   /* track -1: the scene column */
    scene = bnd(scene, 0, ss.nscenes > 0 ? ss.nscenes - 1 : 0);
    sv.on_scene = track < 0;
    if (track >= 0) { sel_want_id = -1; tp.sel = track; sel_sent_t = now_s(); }   /* gsel names it to the script too */
    ss.sel = scene; ss.sel_t = now_s();
    live_cmd("gsel %d %d", track, scene);
    model_dirty = 1;
}
static void ss_launch_cell(int track, int scene) {   /* a launch / stop target: what Live's button there does */
    const struct ss_track *t = ss_track_of(track);
    const struct ss_cell *c = ss_cell(track, scene);
    if (!t || !c) return;
    int clip = c->col != 0xFFFFFFFF && strchr("cptrq", c->st);
    if (!clip && strchr("en", c->st) && (t->flags & SS_ARMED)) {   /* an armed empty slot: record, fixed length */
        live_cmd("gr %d %d %d", track, scene, ss_lengths[sv.len_i] ? ss_beats(ss_lengths[sv.len_i]) : 0);
        return;
    }
    if (c->st == 'n') return;
    live_cmd("gl %d %d", track, scene);
}

/* ---- scrolling: the selection stays in view ---- */
static void ss_clamp_scroll(int ncols) {
    sv.col0 = bnd(sv.col0, 0, ncols > SS_COLS ? ncols - SS_COLS : 0);
    int nr = sv.nrows > 0 ? sv.nrows : 6;
    sv.row0 = bnd(sv.row0, 0, ss.nscenes > nr ? ss.nscenes - nr : 0);
}
static void ss_follow(int ncols) {
    int col = ss_sel_col(), nr = sv.nrows > 0 ? sv.nrows : 6;
    if (tp.sel != sv.follow_track && col >= 0) {
        if (col < sv.col0) sv.col0 = col; else if (col >= sv.col0 + SS_COLS) sv.col0 = col - SS_COLS + 1;
    }
    if (ss.sel != sv.follow_scene && ss.sel >= 0) {
        if (ss.sel < sv.row0) sv.row0 = ss.sel; else if (ss.sel >= sv.row0 + nr) sv.row0 = ss.sel - nr + 1;
    }
    if (sv.carry.on) {
        if (sv.carry.col < sv.col0) sv.col0 = sv.carry.col; else if (sv.carry.col >= sv.col0 + SS_COLS) sv.col0 = sv.carry.col - SS_COLS + 1;
        if (sv.carry.row < sv.row0) sv.row0 = sv.carry.row; else if (sv.carry.row >= sv.row0 + nr) sv.row0 = sv.carry.row - nr + 1;
    }
    sv.follow_track = tp.sel; sv.follow_scene = ss.sel;
    ss_clamp_scroll(ncols);
}

/* ---- the pads' window (Launch mode): 4 tracks around the selected one x 4 scenes of the selected scene's 16 ---- */
static int ss_pad_window(int *ids, int *s0) {   /* ids: 4 tracks (-1 none); returns the first column */
    int all[MAX_TRACKS], n = ss_columns(all), col = ss_sel_col();
    if (col < 0) col = sv.col0;
    int c0 = col / 4 * 4;
    for (int i = 0; i < 4; i++) ids[i] = c0 + i < n ? all[c0 + i] : -1;
    *s0 = (ss.sel > 0 ? ss.sel : 0) / 16 * 16 + 4 * pads_launch_bank;
    return c0;
}
static int ss_blink(void) {   /* queued things blink on the beat while playing (else at 4 Hz) */
    return tp.playing ? fmod(song_beat_now(), 1.0) < 0.5 : fmod(now_s(), 0.5) < 0.25;
}
static uint32_t ss_scale(uint32_t c, int num, int den) {
    return ((c >> 16 & 255) * num / den) << 16 | ((c >> 8 & 255) * num / den) << 8 | (c & 255) * num / den;
}
static uint32_t ss_pad_pulse(uint32_t c) { return ss_scale(c, 3 + ss_pulse_level(), 10); }   /* 30 .. 100 % */
static uint32_t ss_pad_color(int i) {   /* pad 0 = bottom left; the top row is the window's first scene */
    int ids[4], s0; ss_pad_window(ids, &s0);
    int track = ids[i % 4], scene = s0 + 3 - i / 4;
    if (track < 0 || (ss.have && scene >= ss.nscenes)) return 0;
    const struct ss_track *t = ss_track_of(track);
    const struct ss_cell *c = ss_cell(track, scene);
    if (!t || !c) return 0;
    /* as on Push: playing pulses green, queued (to play, or the track's stop) blinks green, recording pulses red, queued to
     * record blinks red, all in time with Live's beat */
    int blink = ss_blink();
    uint32_t col = c->col == 0xFFFFFFFF ? song.t[track].color : c->col;
    int stopping = c->st == 'p' && t->fired == -2;
    switch (c->st) {
    case 'c': return c->off ? ss_scale(col, 1, 8) : col;
    case 'p': return stopping ? (blink ? 0x00FF00 : ss_scale(col, 1, 4)) : ss_pad_pulse(0x00FF00);
    case 't': return blink ? 0x00FF00 : ss_scale(col, 1, 4);
    case 'r': return ss_pad_pulse(0xFF0000);
    case 'q': return blink ? 0xFF0000 : 0x200000;
    case 'g': return ss_scale(col, 1, 3);
    case 'G': return ss_pad_pulse(0x00FF00);
    case 'T': return blink ? 0x00FF00 : ss_scale(col, 1, 4);
    }
    return t->flags & SS_ARMED ? 0x280000 : 0x0C0C0C;   /* empty: barely lit (armed: a dim red, it records) */
}
static void ss_pad_press(int i) {
    int ids[4], s0; ss_pad_window(ids, &s0);
    int track = ids[i % 4], scene = s0 + 3 - i / 4;
    if (track >= 0 && scene < ss.nscenes) ss_launch_cell(track, scene);
}

/* the window: the screen's (while Session is shown) and the pads' (while they launch); asked when it changes and
 * every 2 s (the script may have restarted) */
static void ss_long_tick(double t);
static void ss_tick(double t) {
    if (sv.shown) ss_long_tick(t);
    int ids[MAX_TRACKS], n = ss_columns(ids), want[SS_TRACKS], nw = 0, lo = 1 << 30, hi = -1;
    if (sv.shown) {
        ss_clamp_scroll(n);
        for (int c = sv.col0; c < sv.col0 + SS_COLS && c < n && nw < SS_TRACKS; c++) want[nw++] = ids[c];
        int nr = sv.nrows > 0 ? sv.nrows : 6;
        lo = sv.row0; hi = sv.row0 + nr;
    }
    if (pads_launch()) {
        int p[4], s0; ss_pad_window(p, &s0);
        for (int k = 0; k < 4; k++) {
            int dup = p[k] < 0;
            for (int j = 0; j < nw && !dup; j++) dup = want[j] == p[k];
            if (!dup && nw < SS_TRACKS) want[nw++] = p[k];
        }
        if (s0 < lo) lo = s0;
        if (s0 + 4 > hi) hi = s0 + 4;
    }
    if (sv.carry.on || sv.editor) { if (ss.sel < lo) lo = ss.sel; if (ss.sel + 1 > hi) hi = ss.sel + 1; }
    char w[512];
    if (hi < 0) snprintf(w, sizeof w, "gw -");
    else {
        if (hi - lo > SS_ROWS) hi = lo + SS_ROWS;
        int k = snprintf(w, sizeof w, "gw %d %d ", lo < 0 ? 0 : lo, hi - lo);
        for (int j = 0; j < nw && k < (int)sizeof w - 8; j++) k += snprintf(w + k, sizeof w - (size_t)k, "%s%d", j ? "," : "", want[j]);
        if (!nw) snprintf(w + k, sizeof w - (size_t)k, "-1");
    }
    if (strcmp(w, sv.win) || (hi >= 0 && t - sv.win_t > 2.0)) {
        if (strcmp(w, sv.win) && hi >= 0) {   /* cached tracks the window no longer has go (room for the new ones) */
            int k = 0;
            for (int i = 0; i < ss_ntr; i++) {
                int keep = 0;
                for (int j = 0; j < nw; j++) keep |= want[j] == ss_tr[i].track;
                if (keep) ss_tr[k++] = ss_tr[i];
            }
            ss_ntr = k;
        }
        live_cmd("%s", w); snprintf(sv.win, sizeof sv.win, "%s", w); sv.win_t = t;
    }
    /* Live's Session view shows the Session screen's window as a box (gbox), as a controller's ring: always, in every
     * MPC view, where the screen last was (Push, APC and Launchpad keep theirs while they are in other modes); it
     * follows the MPC's scrolling and layout (rows), never Live's selection */
    {
        int nr = sv.nrows > 0 ? sv.nrows : 6, k;
        ss_clamp_scroll(n);
        k = snprintf(w, sizeof w, "gbox %d %d ", sv.row0 < 0 ? 0 : sv.row0, nr);
        int any = 0;
        for (int c = sv.col0; c < sv.col0 + SS_COLS && c < n && k < (int)sizeof w - 8; c++, any = 1)
            k += snprintf(w + k, sizeof w - (size_t)k, "%s%d", any ? "," : "", ids[c]);
        if (!any) snprintf(w + k, sizeof w - (size_t)k, "-1");
        if (strcmp(w, sv.box) || t - sv.box_t > 2.0) { live_cmd("%s", w); snprintf(sv.box, sizeof sv.box, "%s", w); sv.box_t = t; }
    }
    /* what blinks outside the slots (a queued scene, a track's stop button while stopping) redraws the view on the
     * phase change; the slots themselves are the animation's (ss_anim), or the view's when it cannot run */
    static int last_blink = -1;
    int b = ss_blink();
    if (sv.shown && b != last_blink) {
        last_blink = b;
        int other = !ui_view_clear(&vw_session) || sv.tab != SS_GRID || sv.carry.on;
        for (int r = 0; r < sv.nrows && !other; r++) { const struct ss_scene *sc = ss_scene(sv.row0 + r); if (sc && (sc->flags & 1)) other = 1; }
        for (int i = 0; i < ss_ntr && !other; i++) if (ss_tr[i].fired == -2) other = 1;
        if (other) model_dirty = 1;
    }
}

/* ---- drawing ---- */
#define SS_MAXHIT 192
enum { SH_TARGET, SH_SLOT, SH_HEAD, SH_STOP, SH_STOPALL, SH_SCENE_TGT, SH_SCENE, SH_CTL, SH_KEY, SH_SWATCH };
static struct { int x, y, w, h, kind, a, b; } ss_hit[SS_MAXHIT];
static int ss_nhit;
static void ss_hit_add(int x, int y, int w, int h, int kind, int a, int b) {
    if (ss_nhit < SS_MAXHIT) ss_hit[ss_nhit++] = (typeof(ss_hit[0])){x, y, w, h, kind, a, b};
}
static int ss_hit_at(int x, int y, int *a, int *b) {
    for (int i = ss_nhit - 1; i >= 0; i--)
        if (x >= ss_hit[i].x && x < ss_hit[i].x + ss_hit[i].w && y >= ss_hit[i].y && y < ss_hit[i].y + ss_hit[i].h) {
            *a = ss_hit[i].a; *b = ss_hit[i].b;
            return ss_hit[i].kind;
        }
    return -1;
}
static uint32_t ss_ink(uint32_t c) {   /* text on a colour */
    int l = (int)(0.299 * (c >> 16 & 255) + 0.587 * (c >> 8 & 255) + 0.114 * (c & 255));
    return l > 150 ? 0x161616 : 0xFFFFFF;
}
static void ss_icon_play(int cx, int cy, int s, uint32_t c) {   /* a triangle pointing right, s high, centred */
    for (int i = 0; i < s; i++) { int half = i < s / 2 ? i : s - 1 - i; fill(cx - s / 4, cy - s / 2 + i, half * 3 / 4 + 1, 1, c); }
}
static void ss_icon_stop(int cx, int cy, int s, uint32_t c) { fill(cx - s / 2, cy - s / 2, s, s, c); }
static void ss_icon_rec(int cx, int cy, int r, uint32_t c, int ring) { circle(cx, cy, r, c, ring ? 2 : 0); }

static void ss_draw_cell(int x, int y, int w, int h, int track, int scene, int sel) {
    const struct ss_track *t = ss_track_of(track);
    const struct ss_cell *c = ss_cell(track, scene);
    int cy = y + h / 2, tx = x + 17, blink = ss_blink();
    if (!c) { rbox(x, y, w, h, 3, 0x232323); return; }   /* not here yet */
    int clip = c->col != 0xFFFFFFFF && strchr("cptrq", c->st);
    if (clip && !c->off) {
        /* state at a glance: playing = its progress along the bottom and the launch symbol pulsing with the
         * beat; queued to play or to stop = blinking in time until its quantize point; recording = red with progress */
        int rec = c->st == 'r', stopping = c->st == 'p' && t && t->fired == -2;   /* the track's stop is queued */
        uint32_t col = rec ? 0xC8382C : pg_lift(c->col);
        rbox(x, y, w, h, 3, col);
        rbox(x + 4, cy - 13, 26, 26, 4, blend(col, 0x101010, 150));   /* the launch target's icon */
        uint32_t ink = rec ? 0xFFFFFF : ss_ink(col), pulse = blend(0x1E4A26, SS_PLAY, 110 + ss_pulse_level() * 145 / 7);
        switch (c->st) {
        case 'p': ss_icon_play(tx, cy, 16, stopping ? (blink ? SS_PLAY : 0x9A9C9A) : pulse); break;
        case 't': ss_icon_play(tx, cy, 16, blink ? SS_PLAY : 0x9A9C9A); break;
        case 'r': ss_icon_rec(tx, cy, 7, blend(0x601010, 0xFFFFFF, 110 + ss_pulse_level() * 145 / 7), 0); break;
        case 'q': ss_icon_rec(tx, cy, 7, blink ? SS_REC : 0x9A9C9A, 0); break;
        default: ss_icon_play(tx, cy, 16, 0xD0D0D0);
        }
        if (c->st == 't' || c->st == 'q' || stopping) {   /* queued: the slot's edge blinks too */
            if (blink) rframe(x, y, w, h, 3, 2, c->st == 'q' ? SS_REC : SS_PLAY);
        }
        text_fit(&font_light19, x + SS_NAME_X + 2, cy - font_light19.height / 2 - (c->st == 'p' || rec ? 2 : 0), c->name, ink, w - SS_NAME_X - 6);
        double f = c->st == 'p' || rec ? ss_progress(track, scene) : -1;
        if (f >= 0) {   /* the progress along the clip's bottom */
            int bw = w - 8, fw = (int)lround(bw * f);
            fill(x + 4, y + h - 7, bw, 3, blend(col, 0x000000, 110));
            fill(x + 4, y + h - 7, fw, 3, rec ? 0xFFFFFF : ink == 0xFFFFFF ? 0xFFFFFF : 0x161616);
        }
    } else if (clip) {   /* deactivated: hollow and grey */
        rbox(x, y, w, h, 3, SS_SLOT);
        rframe(x, y, w, h, 3, 2, 0x5A5C5A);
        ss_icon_play(tx, cy, 16, 0x5A5C5A);
        text_fit(&font_light19, x + SS_NAME_X + 2, cy - font_light19.height / 2, c->name, 0x7A7C7A, w - SS_NAME_X - 6);
    } else if (strchr("gGT", c->st)) {   /* a group slot that launches its tracks' clips */
        uint32_t col = pg_lift(song.t[track].color);
        rbox(x, y, w, h, 3, blend(SS_SLOT, col, 70));
        fill(x + SS_NAME_X + 2, y + h / 2 - 1, w - SS_NAME_X - 12, 3, blend(SS_SLOT, col, 160));
        ss_icon_play(tx, cy, 16, c->st == 'G' ? blend(0x1E4A26, SS_PLAY, 110 + ss_pulse_level() * 145 / 7) : c->st == 'T' ? (blink ? SS_PLAY : 0x9A9C9A) : 0xB0B2B0);
    } else {
        rbox(x, y, w, h, 3, SS_SLOT);
        if (t && (t->flags & SS_ARMED)) ss_icon_rec(tx, cy, 7, c->st == 'q' && blink ? SS_REC : 0x8A4A44, c->st != 'q');
        else if (c->st == 'e') ss_icon_stop(tx, cy, 10, 0x4E504E);
    }
    if (sel) rframe(x - 2, y - 2, w + 4, h + 4, 4, 2, 0xFFFFFF);
}

static void ss_draw_stop(int x, int y, int w, int h, int track) {   /* a track's stop button: lit while it plays */
    const struct ss_track *st = ss_track_of(track);
    uint32_t c = 0x4E504E;
    if (st && st->fired == -2) c = ss_blink() ? SS_TEXT : 0x4E504E;
    else if (st && st->playing >= 0) c = SS_TEXT;
    rbox(x + w / 2 - 22, y + 5, 44, h - 10, 4, 0x262626);
    ss_icon_stop(x + w / 2, y + h / 2, 12, c);
    ss_hit_add(x, y, w, h, SH_STOP, track, 0);
}
static void ss_draw_stop_all(int y, int h) {
    int on = ss.flags & 1, bw = SS_SCW - 10;
    if (on) rbox(sv.gx + 6, y + 4, bw, h - 8, 4, SS_SEL); else rframe(sv.gx + 6, y + 4, bw, h - 8, 4, 1, SS_LINE);
    ss_icon_stop(sv.gx + 30, y + h / 2, 12, on ? SS_TEXT : 0x6A6C6A);
    text(&font_light19, sv.gx + 48, y + (h - font_light19.height) / 2, "Stop All", on ? 0xFFFFFF : SS_DIM);
    ss_hit_add(sv.gx + 6, y, bw, h, SH_STOPALL, 0, 0);
}
static void ss_layout(int x, int y, int w, int h) {
    sv.x = x; sv.y = y; sv.w = w; sv.h = h;
    /* Compact: headers, clips, a stop row; Large: each track's stop button sits in its header (rows stay >= 44 px) */
    sv.hdr = h >= 300 ? 36 : 44; sv.stop_h = h >= 300 ? 44 : 0;
    sv.gx = x + w - SS_SCW;
    sv.cw = (sv.gx - x - 4) / SS_COLS;
    int avail = h - sv.hdr - sv.stop_h - 4;
    sv.nrows = avail / SS_ROW_MIN; if (sv.nrows < 1) sv.nrows = 1;
    sv.rh = avail / sv.nrows; if (sv.rh > SS_ROW_MAX) sv.rh = SS_ROW_MAX;
}
/* the slots on screen as the last full draw laid them out: the animation (ss_anim) draws only the ones whose look
 * changed (the MPC's CPU: visible clips only, a modest frame rate, only their rectangles) */
#define SS_MAXCELL (SS_COLS * 16)
static struct ss_vcell { int x, y, track, scene, sel, sig; } ss_vc[SS_MAXCELL];
static int ss_nvc, ss_vfocused;
static int ss_cell_sig(int track, int scene) {   /* what the slot's look depends on that changes over time */
    const struct ss_cell *c = ss_cell(track, scene);
    const struct ss_track *t = ss_track_of(track);
    if (!c) return 0;
    int sig = c->st;
    int stopping = c->st == 'p' && t && t->fired == -2;
    if (c->st == 'p' || c->st == 'r' || c->st == 'G') sig = sig * 8 + ss_pulse_level();
    if (c->st == 't' || c->st == 'q' || c->st == 'T' || stopping || (c->st == 'e' && t && (t->flags & SS_ARMED))) sig = sig * 2 + ss_blink();
    if (c->st == 'p' || c->st == 'r') { double f = ss_progress(track, scene); sig = sig * 4096 + (f < 0 ? 4095 : (int)lround(f * (sv.cw - 16))); }
    return sig;
}
static void ss_draw_padframe(void);
static void ss_draw_slot(const struct ss_vcell *v) {   /* one slot as the grid draws it */
    fill(v->x, v->y, sv.cw - 4, sv.rh, SS_BG);
    ss_draw_cell(v->x + 2, v->y + 2, sv.cw - 8, sv.rh - 4, v->track, v->scene, v->sel && ss_vfocused);
    if (v->sel && !ss_vfocused) rframe(v->x, v->y, sv.cw - 4, sv.rh, 4, 1, 0x8A8C8A);
}
static double ss_anim_t;
static int ss_anim(double t) {   /* 1: drew something */
    if (!ss_nvc || sv.editor || sv.tab != SS_GRID || sv.carry.on || !ui_view_clear(&vw_session)) return 0;
    if (t - ss_anim_t < 1.0 / 12) return 0;   /* at most 12 frames a second */
    ss_anim_t = t;
    int drew = 0;
    for (int i = 0; i < ss_nvc; i++) {
        int sig = ss_cell_sig(ss_vc[i].track, ss_vc[i].scene);
        if (sig == ss_vc[i].sig) continue;
        ss_vc[i].sig = sig;
        clip_set(ss_vc[i].x - 2, ss_vc[i].y - 2, ss_vc[i].x + sv.cw - 2, ss_vc[i].y + sv.rh + 2);
        ss_draw_slot(&ss_vc[i]);
        if (pads_launch()) ss_draw_padframe();
        clip_reset();
        if (!ss_vfocused) ui_dim(ss_vc[i].x - 2, ss_vc[i].y - 2, sv.cw, sv.rh + 4);
        present();   /* this rectangle alone (the next slot's is its own) */
        drew = 1;
    }
    return drew;
}
static void ss_draw_grid(int focused) {
    int ids[MAX_TRACKS], n = ss_columns(ids), x = sv.x, y = sv.y;
    ss_follow(n);
    int gy = y + sv.hdr, sy = gy + sv.nrows * sv.rh + 2;   /* clips from gy, the stop row at sy */
    /* track headers */
    fill(x, y, sv.w, sv.hdr, SS_HEAD);
    for (int k = 0; k < SS_COLS; k++) {
        int ci = sv.col0 + k, cx = x + 4 + k * sv.cw;
        if (ci >= n) break;
        const struct m_track *tr = &song.t[ids[ci]];
        const struct ss_track *st = ss_track_of(ids[ci]);
        int sel = ids[ci] == tp.sel;
        if (sel) fill(cx, y, sv.cw - 4, sv.hdr, SS_SEL);
        fill(cx, y, sv.cw - 4, 4, pg_lift(tr->color));
        int bx = cx + sv.cw - 10;   /* states at the right: (stop,) arm, solo, mute */
        if (!sv.stop_h) { ss_draw_stop(cx + sv.cw - 4 - 44, y + 4, 44, sv.hdr - 4, ids[ci]); bx -= 46; }
        if ((st && (st->flags & SS_ARM)) || tr->arm) { circle(bx - 6, y + 4 + (sv.hdr - 4) / 2, 6, SS_REC, 0); bx -= 18; }
        if (tr->solo) { rbox(bx - 16, y + (sv.hdr - 18) / 2 + 2, 16, 18, 3, 0x4D9DE0); text(&font_light13, bx - 12, y + (sv.hdr - 18) / 2 + 2, "S", 0x101010); bx -= 20; }
        if (tr->mute) { rbox(bx - 16, y + (sv.hdr - 18) / 2 + 2, 16, 18, 3, 0xD9B23A); text(&font_light13, bx - 13, y + (sv.hdr - 18) / 2 + 2, "M", 0x101010); bx -= 20; }
        int nx = cx + 6;
        if (tr->kind == 'g') {   /* a group: its bars, as in the Song */
            for (int b = 0; b < 3; b++) fill(nx + b * 4, y + 4 + (sv.hdr - 4) / 2 - 6, 2, 12, pg_lift(tr->color));
            nx += 16;
        }
        text_fit(sel ? &font_book19 : &font_light19, nx, y + 4 + (sv.hdr - 4 - font_light19.height) / 2, tr->name,
                 tr->mute ? SS_DIM : sel ? 0xFFFFFF : SS_TEXT, bx - nx - 4);
        ss_hit_add(cx, y, sv.cw - 4 - (sv.stop_h ? 0 : 44), sv.hdr, SH_HEAD, ids[ci], 0);
    }
    fill(sv.gx, y, SS_SCW, sv.hdr, SS_HEAD);
    if (!sv.stop_h) ss_draw_stop_all(y + 4, sv.hdr - 4);
    /* clips */
    ss_nvc = 0; ss_vfocused = focused;
    for (int r = 0; r < sv.nrows; r++) {
        int scene = sv.row0 + r, ry = gy + r * sv.rh + 2;
        if (ss.have && scene >= ss.nscenes) break;
        for (int k = 0; k < SS_COLS; k++) {
            int ci = sv.col0 + k, cx = x + 4 + k * sv.cw;
            if (ci >= n) break;
            int sel = !sv.on_scene && ids[ci] == tp.sel && scene == ss.sel;
            if (ss_nvc < SS_MAXCELL) {
                struct ss_vcell *v = &ss_vc[ss_nvc++];
                *v = (struct ss_vcell){cx, ry, ids[ci], scene, sel, ss_cell_sig(ids[ci], scene)};
                ss_draw_slot(v);
            }
            ss_hit_add(cx, ry, SS_TGT + 2, sv.rh, SH_TARGET, ids[ci], scene);
            ss_hit_add(cx + SS_TGT + 2, ry, sv.cw - 4 - SS_TGT - 2, sv.rh, SH_SLOT, ids[ci], scene);
        }
        /* the scene */
        const struct ss_scene *sc = ss_scene(scene);
        int sx = sv.gx + 6, sw = SS_SCW - 10, cy = ry + sv.rh / 2;
        int ssel = scene == ss.sel;
        rbox(sx, ry + 2, sw, sv.rh - 4, 3, ssel ? SS_SEL : 0x262626);
        if (sc && sc->has_col) fill(sx, ry + 2, 5, sv.rh - 4, pg_lift(sc->col));
        int playing = sc && (sc->flags & 2), queued = sc && (sc->flags & 1);
        ss_icon_play(sx + 8 + SS_TGT / 2, cy, 16, queued ? (ss_blink() ? SS_PLAY : 0x9A9C9A) : playing ? SS_PLAY : 0xB0B2B0);
        char nm[48], info[32] = "";
        snprintf(nm, sizeof nm, "%s", sc && sc->name[0] ? sc->name : "");
        if (sc && sc->tempo > 0 && sc->num) snprintf(info, sizeof info, "%.0f  %d/%d", sc->tempo, sc->num, sc->den);
        else if (sc && sc->tempo > 0) snprintf(info, sizeof info, "%.0f", sc->tempo);
        else if (sc && sc->num) snprintf(info, sizeof info, "%d/%d", sc->num, sc->den);
        int iw = info[0] ? text_width(&font_light13, info) + 8 : 0;
        if (nm[0]) text_fit(&font_light19, sx + SS_TGT + 8, cy - font_light19.height / 2, nm, ssel ? 0xFFFFFF : SS_TEXT, sw - SS_TGT - 12 - iw);
        else { char num[16]; snprintf(num, sizeof num, "%d", scene + 1); text(&font_light19, sx + SS_TGT + 8, cy - font_light19.height / 2, num, 0x6A6C6A); }
        if (info[0]) text(&font_light13, sx + sw - iw, cy - font_light13.height / 2, info, SS_DIM);
        if (sv.on_scene && ssel && focused) rframe(sx - 2, ry, sw + 4, sv.rh, 4, 2, 0xFFFFFF);
        ss_hit_add(sx, ry, SS_TGT + 8, sv.rh, SH_SCENE_TGT, scene, 0);
        ss_hit_add(sx + SS_TGT + 8, ry, sw - SS_TGT - 8, sv.rh, SH_SCENE, scene, 0);
    }
    /* the stop row: a track's stop button, Stop All */
    if (sv.stop_h) {
        fill(x, sy, sv.w, sv.stop_h, SS_HEAD);
        for (int k = 0; k < SS_COLS; k++) {
            int ci = sv.col0 + k, cx = x + 4 + k * sv.cw;
            if (ci >= n) break;
            ss_draw_stop(cx, sy, sv.cw - 4, sv.stop_h, ids[ci]);
        }
        ss_draw_stop_all(sy, sv.stop_h);
    }
    /* where the window is in a larger grid */
    if (n > SS_COLS) {
        int bw = sv.gx - x - 8, tw = bw * SS_COLS / n, tx = x + 4 + bw * sv.col0 / n;
        fill(x + 4, y + sv.hdr - 3, bw, 2, 0x2A2A2A); fill(tx, y + sv.hdr - 3, tw, 2, 0x6A6C6A);
    }
    if (ss.nscenes > sv.nrows) {
        int bh = sv.nrows * sv.rh, th = bh * sv.nrows / ss.nscenes, ty = gy + 2 + bh * sv.row0 / ss.nscenes;
        fill(x + sv.w - 4, gy + 2, 2, bh, 0x2A2A2A); fill(x + sv.w - 4, ty, 2, th > 8 ? th : 8, 0x6A6C6A);
    }
    /* the pads' window while they launch */
    if (pads_launch()) ss_draw_padframe();
    /* a carried clip: its ghost where it would land */
    if (sv.carry.on) {
        int k = sv.carry.col - sv.col0, r = sv.carry.row - sv.row0;
        const struct ss_cell *c = ss_cell(sv.carry.track, sv.carry.scene);
        int ok = ss_col_of(sv.carry.track) - sv.col0, orow = sv.carry.scene - sv.row0;
        if (!sv.carry.copy && ok >= 0 && ok < SS_COLS && orow >= 0 && orow < sv.nrows)   /* a move: where it leaves, dimmed */
            ui_dim(x + 4 + ok * sv.cw + 2, gy + 2 + orow * sv.rh + 2, sv.cw - 8, sv.rh - 4);
        if (k >= 0 && k < SS_COLS && r >= 0 && r < sv.nrows) {
            int cx = x + 4 + k * sv.cw + 2, ry = gy + 2 + r * sv.rh + 2;
            if (c && c->col != 0xFFFFFFFF) {
                rbox(cx, ry, sv.cw - 8, sv.rh - 4, 3, blend(SS_BG, pg_lift(c->col), 150));
                text_fit(&font_light19, cx + SS_NAME_X + 2, ry + (sv.rh - 4 - font_light19.height) / 2, c->name, ss_ink(pg_lift(c->col)), sv.cw - SS_NAME_X - 14);
            }
            rframe(cx - 2, ry - 2, sv.cw - 4, sv.rh, 4, 2, SS_GOLD);
        }
    }
}

static void ss_draw_padframe(void) {   /* the gold frame of the pads' 4 x 4 window */
    int p[4], s0, c0 = ss_pad_window(p, &s0), x = sv.x, gy = sv.y + sv.hdr;
    int k0 = c0 - sv.col0, r0 = s0 - sv.row0, k1 = k0 + 4, r1 = r0 + 4;
    if (k0 < SS_COLS && k1 > 0 && r0 < sv.nrows && r1 > 0) {
        if (k0 < 0) k0 = 0; if (k1 > SS_COLS) k1 = SS_COLS; if (r0 < 0) r0 = 0; if (r1 > sv.nrows) r1 = sv.nrows;
        rframe(x + 4 + k0 * sv.cw - 1, gy + 2 + r0 * sv.rh - 1, (k1 - k0) * sv.cw - 2, (r1 - r0) * sv.rh + 2, 5, 2, SS_GOLD);
    }
}
/* the Clip tab: the selected clip's launch settings, in the Q-Links' four columns */
static void ss_button(int x, int y, int w, int h, const char *label, int on, int kind, int a, int b) {
    if (on) rbox(x, y, w, h, 5, SS_TEXT); else rframe(x, y, w, h, 5, 1, SS_LINE);
    text_fit(&font_book19, x + (w - text_width(&font_book19, label)) / 2 > x + 6 ? x + (w - text_width(&font_book19, label)) / 2 : x + 6,
             y + (h - font_book19.height) / 2, label, on ? 0x161616 : SS_TEXT, w - 12);
    ss_hit_add(x, y, w, h, kind, a, b);
}
static void ss_draw_clip(void) {
    int x = sv.x, y = sv.y, w = sv.w, h = sv.h;
    const struct ss_cell *c = ss_sel_cell();
    fill(x, y, w, 44, SS_HEAD);
    int nx = x + 16;
    if (c && c->col != 0xFFFFFFFF) {
        rbox(nx, y + 10, 24, 24, 4, pg_lift(c->col)); nx += 36;
        text_fit(&font_book19, nx, y + (44 - font_book19.height) / 2, c->name[0] ? c->name : "Clip", 0xFFFFFF, 360);
        nx += (text_width(&font_book19, c->name) < 360 ? text_width(&font_book19, c->name) : 360) + 24;
    }
    if (!ss_clip_is_sel()) return;
    {
        const struct ss_scene *sc = ss_scene(ss.sel);
        double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bars = ss_clip.length / bl;
        char sn[48], b[160];
        if (sc && sc->name[0]) snprintf(sn, sizeof sn, "%s", sc->name); else snprintf(sn, sizeof sn, "Scene %d", ss.sel + 1);
        snprintf(b, sizeof b, "%s    %s    %g bar%s    %s%s", song.t[tp.sel].name, sn, round(bars * 100) / 100, fabs(bars - 1) < 1e-6 ? "" : "s",
                 ss_clip.midi ? "MIDI" : "Audio", ss_clip.looping ? "    Loop" : "");
        text_fit(&font_light19, nx, y + (44 - font_light19.height) / 2, b, SS_DIM, x + w - nx - 16);
    }
    int cw = w / 4, top = y + 56, compact = h >= 300;
    static const char *const lbl[4] = {"Launch Mode", "Quantization", "Legato", "Velocity"};
    for (int i = 0; i < 4; i++) {
        int cx = x + i * cw + 16, ww = cw - 32, by = top + 32;
        if (i) fill(x + i * cw, top, 1, y + h - top - 10, SS_LINE);
        text(&font_light19, cx, top, lbl[i], PG_LABEL);
        switch (i) {
        case 0:   /* the four modes: a list (Compact), 2 x 2 (Large) */
            for (int m = 0; m < 4; m++) {
                if (compact) ss_button(cx, by + m * 54, ww, 48, ss_launch_modes[m], m == ss_clip.mode, SH_CTL, 0, m);
                else ss_button(cx + (m % 2) * (ww / 2 + 3), by + (m / 2) * 48, ww / 2 - 3, 44, ss_launch_modes[m], m == ss_clip.mode, SH_CTL, 0, m);
            }
            break;
        case 1:
            if (compact) {   /* every value, 3 x 5 */
                int bw = (ww - 12) / 3;
                for (int k = 0; k < 15; k++)
                    ss_button(cx + (k % 3) * (bw + 6), by + (k / 3) * 50, bw, 44, ss_quants[k], k == ss_clip.quant, SH_CTL, 1, 100 + k);
            } else {   /* < value > */
                const char *v = ss_quants[ss_clip.quant];
                ss_button(cx, by, 52, 44, "", 0, SH_CTL, 1, -1);
                line_aa(cx + 30, by + 14, cx + 22, by + 22, SS_TEXT); line_aa(cx + 22, by + 22, cx + 30, by + 30, SS_TEXT);
                ss_button(cx + ww - 52, by, 52, 44, "", 0, SH_CTL, 1, 1);
                line_aa(cx + ww - 30, by + 14, cx + ww - 22, by + 22, SS_TEXT); line_aa(cx + ww - 22, by + 22, cx + ww - 30, by + 30, SS_TEXT);
                text(&font_xlight37, cx + (ww - text_width(&font_xlight37, v)) / 2, by + (44 - font_xlight37.height) / 2, v, SS_TEXT);
                ss_hit_add(cx + 52, by, ww - 104, 44, SH_CTL, 1, 0);
            }
            break;
        case 2:
            ss_button(cx, by, ww / 2 - 3, compact ? 48 : 44, "Off", !ss_clip.legato, SH_CTL, 2, 0);
            ss_button(cx + ww / 2 + 3, by, ww / 2 - 3, compact ? 48 : 44, "On", ss_clip.legato, SH_CTL, 2, 1);
            break;
        case 3: {
            char b[16]; snprintf(b, sizeof b, "%d %%", (int)lround(ss_clip.vel * 100));
            text(&font_xlight37, cx, by - 4, b, SS_TEXT);
            int ly = by + font_xlight37.height + 4;
            fill(cx, ly, ww, 4, PG_DIAL); fill(cx, ly, (int)(ww * (ss_clip.vel < 0 ? 0 : ss_clip.vel > 1 ? 1 : ss_clip.vel)), 4, SS_TEXT);
            ss_hit_add(cx - 8, top, ww + 16, y + h - top, SH_CTL, 3, 0);   /* the whole column: drag */
            break;
        }
        }
    }
}

/* the editors: a name (keyboard) and a colour (Live's palette) */
static const char *const ss_kb_rows[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM-.&"};
enum { SSK_SHIFT = 40, SSK_SPACE, SSK_BACK, SSK_DONE, SSK_N };
static void ss_draw_editor(void) {
    int x = sv.x, y = sv.y, w = sv.w, h = sv.h;
    fill(x, y, w, h, 0x121212);
    if (sv.editor == SSE_COLOUR) {
        int cw = (w - 40) / 14, ch = (h - 24) / 5;
        for (int i = 0; i < 70; i++) {
            int cx = x + 20 + (i % 14) * cw, cy = y + 12 + (i / 14) * ch;
            rbox(cx + 3, cy + 3, cw - 6, ch - 6, 4, pg_lift(ss_palette[i]));
            if (i == sv.ed_colidx) rframe(cx, cy, cw, ch, 6, 3, 0xFFFFFF);
            ss_hit_add(cx, cy, cw, ch, SH_SWATCH, i, 0);
        }
        return;
    }
    int fh = 48, kh = (h - fh - 24) / 5, kw = (w - 40) / 10;
    rframe(x + 20, y + 8, w - 40, fh - 8, 5, 1, SS_LINE);
    text_fit(&font_book19, x + 34, y + 8 + (fh - 8 - font_book19.height) / 2, sv.ed_text, 0xFFFFFF, w - 80);
    fill(x + 35 + text_width(&font_book19, sv.ed_text), y + 16, 2, fh - 24, SS_GOLD);
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 10; k++) {
            int idx = r * 10 + k, kx = x + 20 + k * kw, ky = y + fh + 8 + r * kh;
            char s[2] = {ss_kb_rows[r][k], 0};
            if (!sv.ed_upper && s[0] >= 'A' && s[0] <= 'Z') s[0] = (char)(s[0] - 'A' + 'a');
            rbox(kx + 3, ky + 3, kw - 6, kh - 6, 5, sv.ed_key == idx ? 0x4A4C4A : 0x2A2A2A);
            text(&font_book19, kx + (kw - text_width(&font_book19, s)) / 2, ky + (kh - font_book19.height) / 2, s, SS_TEXT);
            ss_hit_add(kx, ky, kw, kh, SH_KEY, idx, 0);
        }
    static const char *const lbl[4] = {"Shift", "Space", "Delete", "Done"};
    static const int span[4] = {2, 4, 2, 2};
    for (int i = 0, k = 0; i < 4; k += span[i], i++) {
        int kx = x + 20 + k * kw, ky = y + fh + 8 + 4 * kh, ww = span[i] * kw, on = (i == 0 && sv.ed_upper) || sv.ed_key == SSK_SHIFT + i;
        rbox(kx + 3, ky + 3, ww - 6, kh - 6, 5, i == 3 ? (sv.ed_key == SSK_DONE ? 0xE0E0E0 : SS_TEXT) : on ? 0x4A4C4A : 0x2A2A2A);
        text(&font_book19, kx + (ww - text_width(&font_book19, lbl[i])) / 2, ky + (kh - font_book19.height) / 2, lbl[i], i == 3 ? 0x161616 : SS_TEXT);
        ss_hit_add(kx, ky, ww, kh, SH_KEY, SSK_SHIFT + i, 0);
    }
    if (sv.ed_key >= 0 && sv.ed_key < 40) {
        int kx = x + 20 + (sv.ed_key % 10) * kw, ky = y + fh + 8 + (sv.ed_key / 10) * kh;
        rframe(kx + 1, ky + 1, kw - 2, kh - 2, 6, 2, SS_GOLD);
    } else if (sv.ed_key >= SSK_SHIFT) {
        int k = sv.ed_key - SSK_SHIFT, k0 = k == 0 ? 0 : k == 1 ? 2 : k == 2 ? 6 : 8;
        rframe(x + 20 + k0 * kw + 1, y + fh + 8 + 4 * kh + 1, span[k] * kw - 2, kh - 2, 6, 2, SS_GOLD);
    }
}

static void ss_draw(int x, int y, int w, int h, int focused) {
    ss_nhit = 0;
    ss_layout(x, y, w, h);
    fill(x, y, w, h, SS_BG);
    if (sv.editor) { ss_draw_editor(); return; }
    if (sv.tab == SS_CLIP && !ss_sel_has_clip()) sv.tab = SS_GRID;   /* its clip went */
    if (sv.tab == SS_CLIP) ss_draw_clip(); else ss_draw_grid(focused);
}

/* ---- actions ---- */
static void ss_editor_open(int kind) {
    if (sv.on_scene || !ss_sel_has_clip()) {
        const struct ss_scene *sc = ss_scene(ss.sel);
        if (ss.sel < 0) return;
        sv.ed_clip = 0; sv.ed_scene = ss.sel;
        snprintf(sv.ed_text, sizeof sv.ed_text, "%s", sc ? sc->name : "");
        sv.ed_colidx = sc && sc->colidx >= 0 ? sc->colidx : 0;
    } else {
        sv.ed_clip = 1; sv.ed_track = tp.sel; sv.ed_scene = ss.sel;
        snprintf(sv.ed_text, sizeof sv.ed_text, "%s", ss_sel_cell()->name);
        sv.ed_colidx = ss_clip_is_sel() && ss_clip.colidx >= 0 ? ss_clip.colidx : 0;
    }
    sv.editor = kind; sv.ed_key = kind == SSE_NAME ? SSK_DONE : sv.ed_colidx; sv.ed_upper = !sv.ed_text[0];
    if (sv.h < 300) ui_set_detent(0);   /* keys and swatches need the Compact pane's height */
    model_dirty = 1;
}
static void ss_editor_commit(void) {
    if (sv.editor == SSE_NAME) {
        if (sv.ed_clip) live_cmd("gcset %d %d name %s", sv.ed_track, sv.ed_scene, sv.ed_text);
        else live_cmd("gsname %d %s", sv.ed_scene, sv.ed_text);
    } else if (sv.editor == SSE_COLOUR) {
        if (sv.ed_clip) live_cmd("gcset %d %d color_index %d", sv.ed_track, sv.ed_scene, sv.ed_colidx);
        else live_cmd("gscol %d %d", sv.ed_scene, sv.ed_colidx);
    }
    sv.editor = SSE_NONE; model_dirty = 1;
}
static void ss_key(int k) {   /* a key of the name editor */
    size_t n = strlen(sv.ed_text);
    if (k >= 0 && k < 40) {
        char ch = ss_kb_rows[k / 10][k % 10];
        if (!sv.ed_upper && ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if (n < sizeof sv.ed_text - 1) { sv.ed_text[n] = ch; sv.ed_text[n + 1] = 0; }
        if (ch >= 'A' && ch <= 'Z') sv.ed_upper = 0;   /* a capital, then lower case (Shift again for more) */
    } else if (k == SSK_SHIFT) sv.ed_upper = !sv.ed_upper;
    else if (k == SSK_SPACE) { if (n && n < sizeof sv.ed_text - 1 && sv.ed_text[n - 1] != ' ') { sv.ed_text[n] = ' '; sv.ed_text[n + 1] = 0; } }
    else if (k == SSK_BACK) { if (n) sv.ed_text[n - 1] = 0; if (!sv.ed_text[0]) sv.ed_upper = 1; }
    else if (k == SSK_DONE) ss_editor_commit();
    model_dirty = 1;
}
static void ss_carry_place(void) {
    int ids[MAX_TRACKS], n = ss_columns(ids);
    if (sv.carry.col >= 0 && sv.carry.col < n) {
        int t = ids[sv.carry.col], s = sv.carry.row;
        if (t != sv.carry.track || s != sv.carry.scene)
            live_cmd("%s %d %d %d %d", sv.carry.copy ? "gcdup" : "gcmove", sv.carry.track, sv.carry.scene, t, s);
        ss_select(t, s);
    }
    sv.carry.on = 0; model_dirty = 1;
}
static void ss_carry_start(int copy) {   /* the selected clip */
    if (!ss_sel_has_clip()) return;
    sv.carry.on = 1; sv.carry.copy = copy; sv.carry.track = tp.sel; sv.carry.scene = ss.sel;
    sv.carry.col = ss_sel_col(); sv.carry.row = ss.sel;
    model_dirty = 1;
}

/* ---- the view's inputs ---- */
static void ss_wheel(int d, int shift) {
    int ids[MAX_TRACKS], n = ss_columns(ids);
    if (sv.editor == SSE_COLOUR) { sv.ed_colidx = bnd(sv.ed_colidx + d, 0, 69); model_dirty = 1; return; }
    if (sv.editor == SSE_NAME) { sv.ed_key = bnd(sv.ed_key + d, 0, SSK_N - 1); model_dirty = 1; return; }
    if (sv.carry.on) {
        if (shift) sv.carry.col = bnd(sv.carry.col + d, 0, n - 1);
        else sv.carry.row = bnd(sv.carry.row + d, 0, ss.nscenes - 1);
        model_dirty = 1;
        return;
    }
    if (shift) {   /* track; past the last one: the scene column */
        int col = sv.on_scene ? n : ss_sel_col();
        col = bnd((col < 0 ? -1 : col) + d, 0, n);
        if (col == n) ss_select(-1, ss.sel); else ss_select(ids[col], ss.sel);
    } else ss_select(sv.on_scene ? -1 : tp.sel, ss.sel + d);
}
static void ss_press(void) {   /* commit: type / choose, place the carry, launch the selected scene */
    if (sv.editor == SSE_COLOUR) { ss_editor_commit(); return; }
    if (sv.editor == SSE_NAME) { ss_key(sv.ed_key); return; }
    if (sv.carry.on) { ss_carry_place(); return; }
    if (ss.sel >= 0) live_cmd("gsf %d", ss.sel);
}
static void ss_step(int d) {   /* Next Seq / XYFX: next / previous scene */
    if (sv.editor) return;
    ss_select(sv.on_scene ? -1 : tp.sel, ss.sel + d);
}
static int ss_back(void) {
    if (sv.editor) { sv.editor = SSE_NONE; return 1; }
    if (sv.carry.on) { sv.carry.on = 0; return 1; }
    if (sv.tab == SS_CLIP) { sv.tab = SS_GRID; return 1; }
    return 0;
}
static void ss_add(void) {   /* +: a new clip in the empty slot (MIDI), a new scene from the scene column */
    if (sv.editor || sv.carry.on) return;
    if (sv.on_scene) { if (ss.sel >= 0) live_cmd("gsins %d", ss.sel); return; }
    const struct ss_cell *c = ss_sel_cell();
    if (!c) return;
    if (ss_sel_has_clip()) { ui_flash("Slot has a clip"); return; }
    if (!(ss_sel_track_flags() & SS_MIDI) || (ss_sel_track_flags() & SS_GROUP)) { ui_flash("Not a MIDI track"); return; }
    live_cmd("gcnew %d %d %d", tp.sel, ss.sel, ss_beats(ss_lengths[sv.len_i] ? ss_lengths[sv.len_i] : 4));   /* free: 4 bars */
}
static void ss_copy(void) {
    if (sv.editor) return;
    if (sv.on_scene) { if (ss.sel >= 0) live_cmd("gsdup %d", ss.sel); return; }
    if (sv.carry.on) { ss_carry_place(); return; }
    ss_carry_start(1);
}
static int ss_bank_now(void);
/* Erase: the selected clip's notes; Shift + Copy: the clip, or the scene. Both ask first (ui_confirm) */
static int ss_er_track = -1, ss_er_scene = -1;
static void ss_erase_do(void) { if (ss_er_track >= 0) live_cmd("gcerase %d %d", ss_er_track, ss_er_scene); }
static void ss_del_clip(void) { if (ss_er_track >= 0) live_cmd("gcdel %d %d", ss_er_track, ss_er_scene); }
static void ss_del_scene(void) { if (ss_er_scene >= 0) live_cmd("gsdel %d", ss_er_scene); }
static void ss_erase(void) {
    if (sv.editor || sv.on_scene || !ss_sel_has_clip()) return;
    if (ss_clip_is_sel() && !ss_clip.midi) { ui_flash("Audio clip"); return; }
    const struct ss_cell *c = ss_sel_cell();
    char q[160]; snprintf(q, sizeof q, "Clear the notes of %.60s?", c && c->name[0] ? c->name : "this clip");
    ss_er_track = tp.sel; ss_er_scene = ss.sel;
    ui_confirm(q, UIC_ERASE, ss_erase_do);
}
static void ss_del(void) {
    if (sv.editor || sv.carry.on) return;
    char q[160];
    ss_er_track = tp.sel; ss_er_scene = ss.sel;
    if (sv.on_scene) {
        if (ss.sel < 0 || ss.nscenes <= 1) return;
        const struct ss_scene *sc = ss_scene(ss.sel);
        if (sc && sc->name[0]) snprintf(q, sizeof q, "Delete scene %.60s?", sc->name); else snprintf(q, sizeof q, "Delete scene %d?", ss.sel + 1);
        ui_confirm(q, UIC_DELETE, ss_del_scene);
        return;
    }
    if (!ss_sel_has_clip()) return;
    const struct ss_cell *c = ss_sel_cell();
    snprintf(q, sizeof q, "Delete clip %.60s?", c && c->name[0] ? c->name : "");
    ui_confirm(q, UIC_DELETE, ss_del_clip);
}
/* Erase + Q-Link: the clip's launch defaults (Trigger, Global, Legato off, Velocity 0 %), a scene's tempo and
 * signature off; a colour has none */
static int ss_qreset(int q) {
    if (sv.editor) return 0;
    if (ss_bank_now() == SSB_CLIP) {
        if (!ss_clip_is_sel()) return 0;
        int t = tp.sel, s = ss.sel;
        switch (q) {
        case 0: ss_clip.mode = 0; live_cmd("gcset %d %d launch_mode 0", t, s); break;
        case 1: ss_clip.quant = 0; live_cmd("gcset %d %d launch_quantization 0", t, s); break;
        case 2: ss_clip.legato = 0; live_cmd("gcset %d %d legato 0", t, s); break;
        case 3: ss_clip.vel = 0; live_cmd("gcset %d %d velocity_amount 0.000", t, s); break;
        default: return 0;
        }
        return 1;
    }
    struct ss_scene *sc = ss.sel >= 0 && ss_scene(ss.sel) ? &ss_sc[ss.sel % SS_NSC] : NULL;
    if (!sc) return 0;
    if (q == 0) { sc->tempo = 0; live_cmd("gstempo %d off", ss.sel); return 1; }
    if (q == 1 || q == 2) { sc->num = 0; live_cmd("gssig %d off", ss.sel); return 1; }
    return 0;
}
static void ss_enter(void) {
    sv.shown = 1; sv.follow_track = sv.follow_scene = -2;   /* opens on the selection */
    sv.on_scene = 0; sv.carry.on = 0; sv.editor = SSE_NONE; sv.fingers = 0; sv.t_kind = ST_NONE;
    sv.win[0] = 0;
}
static void ss_leave(void) { sv.shown = 0; sv.carry.on = 0; sv.editor = SSE_NONE; sv.fingers = 0; sv.t_kind = ST_NONE; }

/* the action row */
enum { SSA_GRID, SSA_CLIP, SSA_RECORD, SSA_LENGTH, SSA_STOPALL, SSA_PADS, SSA_DUP, SSA_INSERT, SSA_CAPTURE, SSA_RENAME,
       SSA_COLOUR, SSA_DONE, SSA_CANCEL, SSA_TOOL };   /* SSA_TOOL: Transform / Generate (arg: the point) */
static int ss_actions(struct uiact *a, int max) {
    int n = 0;
#define SSA(i, on_, ...) do { if (n < max) { a[n].id = i; a[n].arg = 0; a[n].on = on_; snprintf(a[n].label, sizeof a[n].label, __VA_ARGS__); n++; } } while (0)
    if (sv.editor) {
        SSA(SSA_DONE, 1, "Done"); SSA(SSA_CANCEL, 0, "Cancel");
        return n;
    }
    SSA(SSA_GRID, sv.tab == SS_GRID, "Grid");
    if (ss_sel_has_clip()) SSA(SSA_CLIP, sv.tab == SS_CLIP, "Clip");
    if (sv.tab == SS_CLIP) { SSA(SSA_RENAME, 0, "Rename"); SSA(SSA_COLOUR, 0, "Colour"); return n; }
    if (sv.on_scene) {
        SSA(SSA_DUP, 0, "Duplicate"); SSA(SSA_INSERT, 0, "Insert"); SSA(SSA_CAPTURE, 0, "Capture");
        SSA(SSA_RENAME, 0, "Rename"); SSA(SSA_COLOUR, 0, "Colour");
    } else {
        const struct ss_cell *c = ss_sel_cell();
        if (ss_sel_track_flags() & SS_ARMABLE) SSA(SSA_RECORD, c && (c->st == 'r' || c->st == 'q'), "Record");
        if (ss_lengths[sv.len_i]) SSA(SSA_LENGTH, 0, "Length %d bar%s", ss_lengths[sv.len_i], ss_lengths[sv.len_i] > 1 ? "s" : "");
        else SSA(SSA_LENGTH, 0, "Length free");
        if (ss_sel_has_clip()) { SSA(SSA_RENAME, 0, "Rename"); SSA(SSA_COLOUR, 0, "Colour"); }
        int midi = (ss_sel_track_flags() & SS_MIDI) && !(ss_sel_track_flags() & SS_GROUP);
        if (midi && ss_sel_has_clip()) { SSA(SSA_TOOL, 0, "Transform"); a[n - 1].arg = LRX_TRANSFORM; }
        if (midi) { SSA(SSA_TOOL, 0, "Generate"); a[n - 1].arg = LRX_GENERATE; }   /* an empty slot: into a new clip */
    }
    SSA(SSA_STOPALL, ss.flags & 1, "Stop All");
    SSA(SSA_PADS, pads_launch_latched, "Launch Pads");
#undef SSA
    return n;
}
static void ss_action(int id, int arg) {
    switch (id) {
    case SSA_GRID: sv.tab = SS_GRID; break;
    case SSA_CLIP: sv.tab = SS_CLIP; sv.bank = SSB_CLIP; break;
    case SSA_RECORD: {   /* on the arm the track has (the pads' implicit arm on a MIDI track); never armed for it */
        const struct ss_track *t = ss_track_of(tp.sel);
        if (!t || !(t->flags & SS_ARMED)) { toast("Track not armed"); break; }
        live_cmd("gr %d %d %d", tp.sel, ss.sel, ss_lengths[sv.len_i] ? ss_beats(ss_lengths[sv.len_i]) : 0);
        break;
    }
    case SSA_LENGTH: sv.len_i = (sv.len_i + 1) % 6; break;
    case SSA_STOPALL: live_cmd("gsa"); break;
    case SSA_PADS: pads_launch_latched = !pads_launch_latched; pads_release_all(); break;
    case SSA_DUP: if (ss.sel >= 0) live_cmd("gsdup %d", ss.sel); break;
    case SSA_INSERT: if (ss.sel >= 0) live_cmd("gsins %d", ss.sel); break;
    case SSA_CAPTURE: live_cmd("gscap"); break;
    case SSA_RENAME: ss_editor_open(SSE_NAME); break;
    case SSA_COLOUR: ss_editor_open(SSE_COLOUR); break;
    case SSA_DONE: ss_editor_commit(); break;
    case SSA_CANCEL: sv.editor = SSE_NONE; break;
    case SSA_TOOL:   /* the Clip view's Transform / Generate tab on the slot's clip, or Generate into a new clip */
        if (ss.sel < 0 || tp.sel < 0) break;
        if (ss_sel_has_clip()) { ct_open_point = arg; open_clip_session(tp.sel, ss.sel); }
        else if (arg == LRX_GENERATE) cl_tool_open_new(LRX_NEW_SLOT, tp.sel, ss.sel, ss_beats(ss_lengths[sv.len_i] ? ss_lengths[sv.len_i] : 4));
        break;
    }
    model_dirty = 1;
}

/* Q-Links: the clip's launch settings (bank Clip) or the scene's tempo, signature, colour (bank Scene) */
static int ss_bank_now(void) {
    if (sv.tab == SS_CLIP) return SSB_CLIP;
    if (sv.on_scene || !ss_clip_is_sel()) return SSB_SCENE;
    return sv.bank;
}
static void ss_qlinks(struct uiql *q) {
    if (sv.editor) return;
    if (ss_bank_now() == SSB_CLIP) {
        if (!ss_clip_is_sel()) return;
        const struct ss_cell *c = ss_sel_cell();
        uint32_t col = c && c->col != 0xFFFFFFFF ? pg_lift(c->col) : SS_TEXT;
        static const char *const nm[4] = {"Launch Mode", "Quantization", "Legato", "Velocity"};
        for (int i = 0; i < 4; i++) { q[i].valid = 1; q[i].col = col; snprintf(q[i].name, sizeof q[i].name, "%s", nm[i]); }
        snprintf(q[0].value, sizeof q[0].value, "%s", ss_launch_modes[ss_clip.mode]); q[0].v = ss_clip.mode / 3.0;
        snprintf(q[1].value, sizeof q[1].value, "%s", ss_quants[ss_clip.quant]); q[1].v = ss_clip.quant / 14.0;
        snprintf(q[2].value, sizeof q[2].value, "%s", ss_clip.legato ? "On" : "Off"); q[2].v = ss_clip.legato;
        snprintf(q[3].value, sizeof q[3].value, "%d %%", (int)lround(ss_clip.vel * 100)); q[3].v = ss_clip.vel;
        return;
    }
    const struct ss_scene *sc = ss_scene(ss.sel);
    if (!sc) return;
    uint32_t col = sc->has_col ? pg_lift(sc->col) : SS_TEXT;
    static const char *const nm[4] = {"Scene Tempo", "Beats", "Beat Unit", "Colour"};
    for (int i = 0; i < 4; i++) { q[i].valid = 1; q[i].col = col; snprintf(q[i].name, sizeof q[i].name, "%s", nm[i]); }
    if (sc->tempo > 0) { snprintf(q[0].value, sizeof q[0].value, "%.2f BPM", sc->tempo); q[0].v = (sc->tempo - 20) / 280.0; }
    else snprintf(q[0].value, sizeof q[0].value, "Off");
    if (sc->num) {
        snprintf(q[1].value, sizeof q[1].value, "%d", sc->num); q[1].v = (sc->num - 1) / 31.0;
        snprintf(q[2].value, sizeof q[2].value, "%d", sc->den);
        for (int k = 0; k < 5; k++) if (ss_dens[k] == sc->den) q[2].v = k / 4.0;
    } else { snprintf(q[1].value, sizeof q[1].value, "Off"); snprintf(q[2].value, sizeof q[2].value, "Off"); }
    snprintf(q[3].value, sizeof q[3].value, "%d", sc->colidx >= 0 ? sc->colidx + 1 : 0); q[3].v = sc->colidx >= 0 ? sc->colidx / 69.0 : 0;
}
static int ss_qsteps(int q, int d, int per) { return detent_steps(&sv.qacc[q], d, per); }   /* detents -> steps of an enum */
static void ss_qturn(int q, int d, int fine) {
    if (sv.editor) return;
    if (ss_bank_now() == SSB_CLIP) {
        if (!ss_clip_is_sel()) return;
        int t = tp.sel, s = ss.sel, k;
        switch (q) {
        case 0: if ((k = ss_qsteps(q, d, 4))) { ss_clip.mode = bnd(ss_clip.mode + k, 0, 3); live_cmd("gcset %d %d launch_mode %d", t, s, ss_clip.mode); } break;
        case 1: if ((k = ss_qsteps(q, d, 3))) { ss_clip.quant = bnd(ss_clip.quant + k, 0, 14); live_cmd("gcset %d %d launch_quantization %d", t, s, ss_clip.quant); } break;
        case 2: if ((k = ss_qsteps(q, d, 4))) { ss_clip.legato = k > 0; live_cmd("gcset %d %d legato %d", t, s, ss_clip.legato); } break;
        case 3:
            ss_clip.vel = ss_clip.vel + d * (fine ? 0.001 : 0.01);
            ss_clip.vel = ss_clip.vel < 0 ? 0 : ss_clip.vel > 1 ? 1 : ss_clip.vel;
            live_cmd("gcset %d %d velocity_amount %.3f", t, s, ss_clip.vel);
            break;
        }
        model_dirty = 1;
        return;
    }
    struct ss_scene *sc = ss.sel >= 0 && ss_scene(ss.sel) ? &ss_sc[ss.sel % SS_NSC] : NULL;
    if (!sc) return;
    int k;
    switch (q) {
    case 0:   /* off below 20 BPM; from off it starts at the Set's tempo */
        if (sc->tempo <= 0) { if (d > 0) sc->tempo = round(tp.tempo); else break; }
        else sc->tempo += d * (fine ? 0.01 : 1.0);
        if (sc->tempo < 20) { sc->tempo = 0; live_cmd("gstempo %d off", ss.sel); }
        else { if (sc->tempo > 999) sc->tempo = 999; live_cmd("gstempo %d %.2f", ss.sel, sc->tempo); }
        break;
    case 1: case 2:
        if (!(k = ss_qsteps(q, d, 3))) break;
        if (!sc->num) { if (k < 0) break; sc->num = tp.num; sc->den = tp.den; }
        else if (q == 1) sc->num += k;
        else { int di = 2; for (int j = 0; j < 5; j++) if (ss_dens[j] == sc->den) di = j; sc->den = ss_dens[bnd(di + k, 0, 4)]; }
        if (sc->num < 1) { sc->num = 0; live_cmd("gssig %d off", ss.sel); }
        else { sc->num = bnd(sc->num, 1, 99); live_cmd("gssig %d %d %d", ss.sel, sc->num, sc->den); }
        break;
    case 3:
        if (!(k = ss_qsteps(q, d, 2))) break;
        sc->colidx = bnd((sc->colidx < 0 ? 0 : sc->colidx) + k, 0, 69); sc->has_col = 1; sc->col = ss_palette[sc->colidx];
        live_cmd("gscol %d %d", ss.sel, sc->colidx);
        break;
    }
    model_dirty = 1;
}
static void ss_bank(int d) { (void)d; if (sv.tab == SS_GRID && ss_clip_is_sel() && !sv.on_scene) sv.bank = sv.bank == SSB_CLIP ? SSB_SCENE : SSB_CLIP; }
static void ss_bank_text(char *b, size_t n) { snprintf(b, n, "%s", sv.editor ? "" : ss_bank_now() == SSB_CLIP ? "Clip" : "Scene"); }

/* touch (15.2): a target = its action, elsewhere = select, double tap = open, the selected clip dragged = moved,
 * two fingers = scroll */
static void ss_centroid(double *cx, double *cy) {
    int k = 0; *cx = *cy = 0;
    for (int i = 0; i < SLOTS; i++) if (slot[i].down) { *cx += slot[i].x; *cy += slot[i].y; k++; }
    if (k) { *cx /= k; *cy /= k; }
}
static int ss_cell_at(int x, int y, int *col, int *row) {   /* the grid position under a point (for the carry) */
    int gy = sv.y + sv.hdr + 2;
    if (x < sv.x + 4 || x >= sv.gx || y < gy || y >= gy + sv.nrows * sv.rh) return 0;
    *col = sv.col0 + (x - sv.x - 4) / sv.cw; *row = sv.row0 + (y - gy) / sv.rh;
    return 1;
}
static int ss_touch(int phase, int x, int y) {
    int a = 0, b = 0;
    if (phase == 0) {
        sv.fingers++;
        if (sv.fingers >= 2) {   /* a second finger: scroll; the first finger's tap is off */
            if (sv.t_kind == ST_CARRY) sv.carry.on = 0;
            sv.t_kind = ST_SCROLL; ss_centroid(&sv.sc_x, &sv.sc_y); sv.acc_x = sv.acc_y = 0;
            return 1;
        }
        sv.t_x0 = x; sv.t_y0 = y; sv.t_moved = 0; sv.t_t0 = now_s();
        int k = ss_hit_at(x, y, &a, &b);
        sv.t_kind = k < 0 ? ST_NONE : ST_HIT; sv.t_a = k; sv.t_b = a; sv.tap_a = b;   /* kind, a, b */
        if (k == SH_CTL && (a == 1 || a == 3) && !(a == 1 && b != 0)) sv.t_kind = ST_DRAG;
        return 1;
    }
    if (phase == 1) {
        if (sv.t_kind == ST_SCROLL) {
            double cx, cy; ss_centroid(&cx, &cy);
            sv.acc_x += cx - sv.sc_x; sv.acc_y += cy - sv.sc_y; sv.sc_x = cx; sv.sc_y = cy;
            int dc = (int)(sv.acc_x / sv.cw), dr = (int)(sv.acc_y / sv.rh);
            if (dc) { sv.col0 -= dc; sv.acc_x -= dc * sv.cw; }
            if (dr) { sv.row0 -= dr; sv.acc_y -= dr * sv.rh; }
            int ids[MAX_TRACKS]; ss_clamp_scroll(ss_columns(ids));
            return 1;
        }
        if (abs(x - sv.t_x0) > 12 || abs(y - sv.t_y0) > 12) sv.t_moved = 1;
        if (sv.t_kind == ST_DRAG) {   /* a Clip-tab value dragged, up = more: quantization 16 px a step, velocity 4 px a % */
            int px = sv.t_b == 1 ? 16 : 4, steps = (y - sv.t_y0) / px;
            if (steps) { ss_qturn(sv.t_b, sv.t_b == 1 ? -steps * 3 : -steps, 0); sv.t_y0 += steps * px; }
            return 1;
        }
        if (sv.t_kind == ST_HIT && sv.t_moved && (sv.t_a == SH_SLOT || sv.t_a == SH_TARGET) && !sv.carry.on &&
            ss_cell_has_clip(ss_cell(sv.t_b, sv.tap_a))) {   /* a clip dragged: it is selected and carried (Shift: a copy) */
            ss_select(sv.t_b, sv.tap_a);
            ss_carry_start(ui_shift_now()); sv.t_kind = ST_CARRY;
        }
        if (sv.t_kind == ST_CARRY) {
            if (ui_shift_now() && !sv.carry.copy) { sv.carry.copy = 1; model_dirty = 1; }   /* Shift during the drag: a copy */
            int col, row;
            if (ss_cell_at(x, y, &col, &row)) {
                int ids[MAX_TRACKS], n = ss_columns(ids);
                sv.carry.col = bnd(col, 0, n - 1); sv.carry.row = bnd(row, 0, ss.nscenes - 1);
            }
        }
        return 1;
    }
    /* up */
    if (sv.fingers > 0) sv.fingers--;
    int kind = sv.t_kind;
    if (kind == ST_SCROLL) { if (!sv.fingers) sv.t_kind = ST_NONE; return 1; }
    sv.t_kind = ST_NONE;
    if (kind == ST_CARRY) { if (ui_shift_now()) sv.carry.copy = 1; ss_carry_place(); return 1; }   /* over a clip: replaced */
    if (kind != ST_HIT || sv.t_moved) return 1;
    int hk = sv.t_a; a = sv.t_b; b = sv.tap_a;
    if (sv.carry.on && (hk == SH_SLOT || hk == SH_TARGET)) {   /* carrying (Copy): a tap places it there */
        sv.carry.col = ss_col_of(a); sv.carry.row = b; ss_carry_place(); return 1;
    }
    double t = now_s();
    switch (hk) {
    case SH_TARGET: ss_launch_cell(a, b); break;
    case SH_SLOT:
        if (t - sv.tap_t < 0.35 && a == tp.sel && b == ss.sel) {   /* double tap: open the clip */
            if (ss_sel_has_clip()) open_clip_session(a, b);
            sv.tap_t = -10;
            return 1;
        }
        ss_select(a, b); sv.tap_t = t;
        break;
    case SH_HEAD: ss_select(a, ss.sel); break;
    case SH_STOP: live_cmd("gst %d", a); break;
    case SH_STOPALL: live_cmd("gsa"); break;
    case SH_SCENE_TGT: live_cmd("gsf %d", a); break;
    case SH_SCENE: ss_select(-1, a); break;
    case SH_CTL:
        if (a == 0) { ss_clip.mode = b; live_cmd("gcset %d %d launch_mode %d", tp.sel, ss.sel, b); }
        else if (a == 1 && b != 0) {   /* an arrow (-1 / +1) or a value (100 + index) */
            ss_clip.quant = b >= 100 ? b - 100 : bnd(ss_clip.quant + b, 0, 14);
            live_cmd("gcset %d %d launch_quantization %d", tp.sel, ss.sel, ss_clip.quant);
        }
        else if (a == 2) { ss_clip.legato = b; live_cmd("gcset %d %d legato %d", tp.sel, ss.sel, b); }
        break;
    case SH_KEY: sv.ed_key = a; ss_key(a); break;
    case SH_SWATCH: sv.ed_colidx = a; ss_editor_commit(); break;
    }
    model_dirty = 1;
    return 1;
}

/* Help: the grid, the Clip tab, the editors; "Wheel", "Copy", ... are what Help's Keys page shows */
static const char *const ss_help_grid[] = {
    "=Session", "",
    "#On the screen", "",
    "Tap a slot's button", "its left part: launch the clip; on an armed track's empty slot record (Length); else stop the track",
    "Tap a slot", "select it; a second tap soon after: its clip in the Clip view",
    "Drag a clip", "move it to another slot; Shift + drag: a copy; onto a clip: it replaces it",
    "Long press a clip", "Copy (for Paste); Copy to playhead: into the arrangement at the playhead on its track (Overwrite at playhead: over what is there)",
    "Long press an empty slot", "Paste the copied clip (Session or arrangement) into it",
    "Track name", "select the track",
    "Stop buttons", "stop the track's clips; Stop All: every track",
    "Scene", "its button: launch the scene; its name: select it (the scene column)",
    "Two fingers", "scroll",
    "#Wheel and keys", "",
    "Wheel", "the scene",
    "Shift + wheel", "the track (past the last: the scene column)",
    "Wheel press", "launch the selected scene; a carried clip: place it",
    "Next Seq", "the next scene (Shift: the previous one)",
    "-", "put a carried clip back, else back",
    "+", "a new MIDI clip of the Length in an empty slot; in the scene column: a new scene after it",
    "Copy", "pick up a copy of the clip: the wheel, Shift + wheel or a tap moves it, Copy, a press or a tap places it (in place of what is there); in the scene column: duplicate the scene",
    "Shift + Copy", "delete the clip, or in the scene column the scene (asks first)",
    "Erase", "clear the clip's notes (on release; asks first; MIDI clips)",
    "TC", "quantize the selected clip",
    "Shift + Main", "the Session; held: the pads launch the 4 x 4 window in the gold frame (a double press latches)",
    "Pad Bank A-D", "the pads launching: which 4 scenes",
    "#Q-Links", "",
    "Q-Links", "a clip: Launch Mode, Quantization, Legato, Velocity; a scene or an empty slot: Scene Tempo, Beats, Beat Unit, Colour",
    "Q-Link key", "Clip / Scene",
    "Erase + Q-Link", "Trigger, Global, Legato off, Velocity 0 %; a scene's tempo and signature off",
    "#Action row", "",
    "Grid, Clip", "the tabs: the grid, the clip's launch settings",
    "Record", "record into the selected slot (an armed track)",
    "Length", "of new and recorded clips: 4 bars at every start, then 8, 16, free, 1, 2 (a new clip: free is 4 bars)",
    "Rename, Colour", "the clip's, or in the scene column the scene's",
    "Duplicate, Insert, Capture", "the scene column: duplicate it, a new scene, capture what plays as a scene",
    "Stop All", "stop every clip",
    "Launch Pads", "the pads launch until pressed again",
    NULL};
static const char *const ss_help_clip[] = {
    "=Session: Clip", "",
    "Tap", "a launch mode, a quantization, Legato Off / On",
    "Drag", "Velocity; in a short pane also the quantization",
    "Q-Links", "Launch Mode, Quantization, Legato, Velocity (Shift: fine)",
    "Erase + Q-Link", "Trigger, Global, Legato off, Velocity 0 %",
    "-", "back to the grid",
    "Grid", "the grid",
    "Rename, Colour", "the clip's name and colour",
    NULL};
static const char *const ss_help_editor[] = {
    "=Session: Rename, Colour", "",
    "Tap", "a key types; a colour is taken at once",
    "Wheel", "the keys or the colours",
    "Wheel press", "type the key, take the colour",
    "Done", "keep the name",
    "-", "cancel (also Cancel)",
    NULL};
static const char *const *ss_help_now(void) { return sv.editor ? ss_help_editor : sv.tab == SS_CLIP ? ss_help_clip : ss_help_grid; }
static int ss_context(char *b, size_t n) {   /* the selected Session clip: track · clip · scene */
    const struct ss_cell *c = ss_sel_cell();
    return ss_sel_has_clip() && c ? clip_context(tp.sel, c->name, 0, 0, ss.sel, b, n) : 0;
}
/* a finger resting on a slot: the long-press popup (menus.c) on its clip, or Paste into the empty slot */
#define SS_LONG_PRESS 0.45
static void ss_long_tick(double t) {
    if (sv.fingers != 1 || sv.t_kind != ST_HIT || sv.t_moved || sv.editor || sv.carry.on || menu_open) return;
    if ((sv.t_a != SH_SLOT && sv.t_a != SH_TARGET) || t - sv.t_t0 < SS_LONG_PRESS) return;
    int track = sv.t_b, scene = sv.tap_a, has = ss_cell_has_clip(ss_cell(track, scene));
    sv.t_kind = ST_NONE;   /* the finger's release does nothing more */
    if (has || clipboard.valid) ss_select(track, scene);
    ctx_open_session(sv.t_x0, sv.t_y0, track, scene, has);
}
static const struct viewdef vw_session = {
    .context = ss_context,
    .help = ss_help_grid, .help_now = ss_help_now,
    .name = "Session", .key = "Shift + Main", .pane = UI_LOWER,
    .draw = ss_draw, .touch = ss_touch, .wheel = ss_wheel, .press = ss_press, .step = ss_step,
    .actions = ss_actions, .action = ss_action,
    .qlinks = ss_qlinks, .qturn = ss_qturn, .qreset = ss_qreset, .bank = ss_bank, .bank_text = ss_bank_text,
    .enter = ss_enter, .leave = ss_leave, .back = ss_back,
    .add = ss_add, .copy = ss_copy, .erase = ss_erase, .del = ss_del,
};

/* the Clip view (built separately) opens a Session clip; until it is merged a double tap only selects.
 * The Clip view defines HAVE_CLIP_SESSION and its own open_clip_session before this file is included. */
#ifndef HAVE_CLIP_SESSION
static void open_clip_session(int track, int scene) { ss_select(track, scene); }
#endif
