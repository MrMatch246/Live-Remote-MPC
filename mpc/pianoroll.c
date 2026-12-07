/* pianoroll.c: the notes of one MIDI clip (the Clip view's Notes tab, view_clip.c), included by lrmpc.c.
 * Live's script streams the clip's notes with their ids (PRB / PRN / PRE); edits stay local until a pause, a wheel
 * press or leaving, then go to Live as one batch (one undo step): pr_mod (pitch, start, length, velocity),
 * pr_add, pr_del. Modes: Select (wheel: notes), Draw (tap: add / remove), Move, Length, Velocity.
 * Times are clip time in beats, as Live's notes.
 * Live is the truth: the MPC takes notes only for the clip it opened (PRB names the track's id and the clip's start),
 * and an edit sent to Live stays pending (drawn hollow) until Live's notes show it. One without an answer after
 * PR_CONFIRM seconds is sent again once; still not there, Live's notes are shown and the edit is flagged as lost. */

#define PR_MAX 4096
#define PR_RULER 26
#define PR_KEYS 72
/* the view's rectangle: the Clip view's pane (it sets them before drawing); the modes are its action row */
static int pr_vy0, pr_vy1 = SH;
static int pr_vel_h(void) { return pr_vy1 - pr_vy0 > 330 ? 84 : 52; }   /* the velocity lane, narrower in a short pane */
struct pr_note { int id, pitch, vel, sel, mute; double start, dur; int o_pitch, o_vel; double o_start, o_dur;
                 int d_pitch, d_vel; double d_start, d_dur;      /* o_: as in Live, d_: where a drag started */
                 int props; float prob, vdev, rvel; };          /* Live's Chance, Velocity Range, release velocity
                                                                   (props: Live reported them; else 1, 0, 64) */
static struct {
    int open, track, track_id, loaded; double clip_start, loop_start, loop_end, start_marker, length; int looping;
    int n; struct pr_note nt[PR_MAX];
} pr, pr_stage;
/* edits sent to Live and not yet seen in its notes */
#define PR_EXP_MAX 1024
#define PR_CONFIRM 1.5
enum { PRX_MOD, PRX_ADD, PRX_DEL };
static struct pr_exp { int kind, id, pitch, vel, tries; double start, dur, t; } pr_exp[PR_EXP_MAX];
static int pr_nexp;
static void pr_confirm(void);
static void pr_overlay(void);
static void pr_changed(void);   /* what the piano roll shows changed: its damage is drawn (view_clip.c) */
static int xs_owns_pr(void);    /* cliptool.c: a tool's session shows its result here */
enum { PRM_SELECT, PRM_DRAW, PRM_MOVE, PRM_LENGTH, PRM_VEL, PRM_COUNT };
static int pr_mode = PRM_SELECT;
static double pr_start, pr_len = 16;    /* visible time, clip beats */
static int pr_top = 72, pr_row = 20;    /* highest visible pitch, row height */
static double pr_dirty_t;               /* last local edit (0: nothing pending) */
static int pr_cur = -1;
static int pr_band, pr_band_x0, pr_band_y0, pr_band_x1, pr_band_y1;   /* Select: the rubber band being dragged */                 /* the note the wheel stands on (index) */
static double pr_ql_last;
enum { PRG_NONE, PRG_MOVE, PRG_END, PRG_START, PRG_VEL };
static int pr_grab;   /* what a finger holds: nothing, the selection, a note's end or start, velocity */

static int pr_area_y0(void) { return pr_vy0 + PR_RULER; }
static int pr_area_y1(void) { return pr_vy1 - pr_vel_h(); }
static double pr_ppb(void) { return (SW - PR_KEYS) / pr_len; }
static int pr_x(double t) {   /* bounded: a note far outside the view is still an int (and off screen) */
    double v = (t - pr_start) * pr_ppb();
    return PR_KEYS + (int)(v > 1e6 ? 1e6 : v < -1e6 ? -1e6 : v);
}
/* rows: all 128 pitches; with Key only the scale's rows (plus rows that hold notes), with Fold only rows that hold
 * notes. pr_top is the pitch of the top row; everything vertical goes through the row index. */
static int pr_tab[128], pr_ntab = 128, pr_ri_of[128];
/* pr_fold, pr_key, pr_keyv (pr_key_on), pr_root, pr_iv, pr_niv, pr_scale_name: lrmpc.c (the menus use them too) */
static int pr_in_scale(int p) {
    if (!pr_niv) return 1;
    int d = ((p - pr_root) % 12 + 12) % 12;
    for (int k = 0; k < pr_niv; k++) if (pr_iv[k] == d) return 1;
    return 0;
}
static void pr_build_rows(void) {
    int has[128] = {0}, n = 0;
    for (int i = 0; i < pr.n; i++) if (pr.nt[i].pitch >= 0 && pr.nt[i].pitch < 128) has[pr.nt[i].pitch] = 1;
    /* Key: rows outside the scale go, unless a note sits there; Fold: only rows with notes */
    for (int p = 0; p < 128; p++) if (has[p] || (!pr_fold && (!pr_key_on() || pr_in_scale(p)))) pr_tab[n++] = p;
    if (!n) for (int p = 0; p < 128; p++) pr_tab[n++] = p;   /* Fold without notes or scale: everything */
    pr_ntab = n;
    for (int p = 0, r = 0; p < 128; p++) { while (r + 1 < n && pr_tab[r + 1] <= p) r++; pr_ri_of[p] = r; }
}
static int pr_ri(int p) { return pr_ri_of[p < 0 ? 0 : p > 127 ? 127 : p]; }
static int pr_pitch_of_row(int r) { return pr_tab[r < 0 ? 0 : r >= pr_ntab ? pr_ntab - 1 : r]; }
static int pr_y(int pitch) { return pr_area_y0() + (pr_ri(pr_top) - pr_ri(pitch)) * pr_row; }
static double pr_grid(void) { double g = 1.0 / 64, ppb = pr_ppb(); while (g * ppb < 24 && g < 16) g *= 2; return g; }   /* 1/256 note .. 4 bars */
/* An arrangement clip is shown in the song's bars: clip time t is the song's beat t + pr_off(),
 * the start marker on the clip's place in the song, as Live's clip view rules an arrangement clip (a looped take whose
 * start marker is not at its loop start too: the loop before the marker lies left of the clip's start). A Session
 * clip keeps its own bars (offset 0). The ruler, the grid and every snap to it use this frame. */
static double pr_off(void) { return pr.clip_start >= 0 ? pr.clip_start - pr.start_marker : 0; }
static double pr_snap(double t, double g) { return snap(t + pr_off(), g) - pr_off(); }
static double pr_bar_len(void) { return tp.den > 0 ? tp.num * 4.0 / tp.den : 4; }
static double pr_fine(void) { double g = pr_grid(); return g > 0.25 ? 0.25 : g / 4; }
static int pr_rows(void) { return (pr_area_y1() - pr_area_y0()) / pr_row; }
static int pr_pitch_at_y(int y) { return pr_pitch_of_row(pr_ri(pr_top) - (y - pr_area_y0()) / pr_row); }
static void pr_set_top_row(int r) {   /* keep the rows inside 0..127 and the screen full where possible */
    int lo = pr_rows() - 1; if (lo > pr_ntab - 1) lo = pr_ntab - 1;
    if (r < lo) r = lo;
    if (r > pr_ntab - 1) r = pr_ntab - 1;
    pr_top = pr_tab[r]; pr_changed();
}
static void pr_scroll_rows(int d) { pr_set_top_row(pr_ri(pr_top) + d); }
static int pr_step_pitch(int p, int k) {   /* k rows up / down: through the shown rows (Fold), the scale (Key), or semitones */
    if (pr_fold) return pr_pitch_of_row(pr_ri(p) + k);   /* Key alone: the scale, so notes off it move onto it */
    if (pr_key_on() && pr_niv) {
        int dir = k > 0 ? 1 : -1;
        for (int n = k > 0 ? k : -k; n > 0; n--) { do p += dir; while (p > 0 && p < 127 && !pr_in_scale(p)); }
    } else p += k;
    return p < 0 ? 0 : p > 127 ? 127 : p;
}
static void pr_scale_line(const char *l) {   /* SC <root> <scale mode> <i,i,...> */
    int root, mode, g; if (sscanf(l + 3, "%d %d %n", &root, &mode, &g) < 2) return;
    root = bnd(root, 0, 11); mode = !!mode;   /* root indexes the note names */
    const char *q = l + 3 + g; int n = 0, iv[12];
    while (*q && n < 12) { char *e; long v = strtol(q, &e, 10); if (e == q) break; iv[n++] = (int)(v < 0 || v > 11 ? 0 : v); q = *e == ',' ? e + 1 : e; }
    while (*q == ' ') q++;
    if (*q && strcmp(q, pr_scale_name)) { snprintf(pr_scale_name, sizeof pr_scale_name, "%s", q); model_dirty = 1; }
    /* the intervals too: the piano roll's Key rows are the scale's (the same name may come with other intervals) */
    if (root != pr_root || mode != pr_key || n != pr_niv || memcmp(iv, pr_iv, sizeof iv[0] * (size_t)n)) model_dirty = 1;
    memcpy(pr_iv, iv, sizeof iv[0] * (size_t)n);
    pr_root = root; pr_key = mode; pr_niv = n;
}

static int pr_pending(void) { return pr_dirty_t > 0; }
static void pr_touch(void) { pr_dirty_t = now_s(); pr_changed(); }
static int pr_nsel(void) { int k = 0; for (int i = 0; i < pr.n; i++) k += pr.nt[i].sel; return k; }

/* ---- from Live ---- */
static void cl_clip_gone(void);   /* view_clip.c */
static void pr_line(char *l) {
    if (l[2] == 'G') {   /* PRG <track> <clip start> <track id>: the open clip is gone in Live */
        int t = -1, tid = -1; double st = 0;
        if (sscanf(l + 4, "%d %lf %d", &t, &st, &tid) < 2 || !pr.open) return;
        int mine = tid >= 0 && pr.track_id >= 0 ? tid == pr.track_id : t < 0 || t == pr.track;
        if (mine && fabs(fin(st) - pr.clip_start) < 1e-3) cl_clip_gone();
        return;
    }
    if (l[2] == 'B') {
        pr_stage.n = 0; pr_stage.track_id = -1;
        if (sscanf(l + 4, "%d %lf %lf %lf %lf %lf %d %d", &pr_stage.track, &pr_stage.clip_start, &pr_stage.loop_start, &pr_stage.loop_end,
                   &pr_stage.start_marker, &pr_stage.length, &pr_stage.looping, &pr_stage.track_id) < 7) pr_stage.track = -1;
        pr_stage.clip_start = fin(pr_stage.clip_start); pr_stage.loop_start = fin(pr_stage.loop_start); pr_stage.loop_end = fin(pr_stage.loop_end);
        pr_stage.start_marker = fin(pr_stage.start_marker); pr_stage.length = fin(pr_stage.length); pr_stage.looping = !!pr_stage.looping;
    } else if (l[2] == 'N') {
        char *q = l + 4; int g, g2, id, p, v, m; double st, du; float pb, vd, rv;
        while (pr_stage.n < PR_MAX && sscanf(q, "%d:%d:%lf:%lf:%d:%d%n", &id, &p, &st, &du, &v, &m, &g) == 6) {
            st = fin(st); du = fin(du); v = bnd(v, 1, 127);
            q += g;
            int props = sscanf(q, ":%f:%f:%f%n", &pb, &vd, &rv, &g2) == 3;   /* Chance, Velocity Range, release */
            if (props) q += g2;
            if (p >= 0 && p <= 127) {
                struct pr_note *n = &pr_stage.nt[pr_stage.n++];
                *n = (struct pr_note){id, p, v, 0, m, st, du, p, v, st, du};
                n->props = props;
                n->prob = props && isfinite(pb) ? (pb < 0 ? 0 : pb > 1 ? 1 : pb) : 1;
                n->vdev = props && isfinite(vd) ? (vd < -127 ? -127 : vd > 127 ? 127 : vd) : 0;
                n->rvel = props && isfinite(rv) ? (rv < 0 ? 0 : rv > 127 ? 127 : rv) : 64;
            }
            while (*q && *q != ' ') q++;   /* fields this version does not know */
            while (*q == ' ') q++;
        }
    } else if (l[2] == 'E') {
        if (!pr.open || pr_pending()) return;   /* local edits win until they are sent */
        if (xs_owns_pr()) return;               /* a tool's result is shown as it was computed (cliptool.c) */
        /* only the clip the MPC opened: a block in flight for the clip open before (or another track's) is not it */
        int mine = pr.track_id >= 0 && pr_stage.track_id >= 0 ? pr_stage.track_id == pr.track_id : pr_stage.track == pr.track;
        if (!mine || fabs(pr_stage.clip_start - pr.clip_start) > 1e-3) return;
        int nexp0 = pr_nexp;
        pr_confirm();   /* edits Live shows are done; the others stay drawn as sent, retried once, then flagged */
        /* the same notes again (resent every few seconds): nothing to draw. pr_stage's selection is still clear here,
         * Live's notes are compared with what pr holds from Live (o_ fields: an edit not yet in Live keeps its own) */
        int same = pr.loaded && nexp0 == 0 && pr_nexp == 0 && pr.n == pr_stage.n && pr.track == pr_stage.track &&
                   pr.loop_start == pr_stage.loop_start && pr.loop_end == pr_stage.loop_end && pr.start_marker == pr_stage.start_marker &&
                   pr.length == pr_stage.length && pr.looping == pr_stage.looping;
        for (int i = 0; same && i < pr.n; i++) {
            const struct pr_note *a = &pr.nt[i], *b = &pr_stage.nt[i];
            same = a->id == b->id && a->pitch == b->pitch && a->vel == b->vel && a->mute == b->mute && a->start == b->start && a->dur == b->dur &&
                   a->prob == b->prob && a->vdev == b->vdev && a->rvel == b->rvel;
        }
        if (same) return;
        int was_cur_id = pr_cur >= 0 && pr_cur < pr.n ? pr.nt[pr_cur].id : -1;
        for (int i = 0; i < pr_stage.n; i++)   /* keep the selection by id */
            for (int k = 0; k < pr.n; k++) if (pr.nt[k].id == pr_stage.nt[i].id && pr.nt[k].sel) pr_stage.nt[i].sel = 1;
        int open = pr.open;
        pr.track = pr_stage.track; pr.clip_start = pr_stage.clip_start; pr.loop_start = pr_stage.loop_start;
        pr.loop_end = pr_stage.loop_end; pr.start_marker = pr_stage.start_marker; pr.length = pr_stage.length; pr.looping = pr_stage.looping;
        pr.n = pr_stage.n; memcpy(pr.nt, pr_stage.nt, sizeof(pr.nt[0]) * (size_t)pr.n);
        pr.open = open; pr.loaded = 1;
        pr_overlay();
        pr_cur = -1;
        for (int i = 0; i < pr.n; i++) if (pr.nt[i].id == was_cur_id) pr_cur = i;
        pr_changed();
    }
}

/* ---- to Live: one batch per commit ---- */
static void pr_send_batch(const char *op, char *buf, int *len) {
    if (*len) { live_cmd("%s%s", op, buf); *len = 0; buf[0] = 0; }
}
/* ---- what was sent and not yet seen ---- */
static void pr_expect(int kind, const struct pr_note *n) {
    for (int i = 0; i < pr_nexp; i++)   /* the same note again: the newest values are what Live should show */
        if (pr_exp[i].kind == kind && kind != PRX_ADD && pr_exp[i].id == n->id) { pr_exp[i--] = pr_exp[--pr_nexp]; }
    if (pr_nexp == PR_EXP_MAX) return;
    pr_exp[pr_nexp++] = (struct pr_exp){kind, n->id, n->pitch, n->vel, 0, n->start, n->dur, now_s()};
}
static int pr_matches(const struct pr_note *s, const struct pr_exp *e) {
    return s->pitch == e->pitch && fabs(s->start - e->start) < 2e-4 && fabs(s->dur - e->dur) < 2e-4 && s->vel == e->vel;
}
static int pr_send_exp(const struct pr_exp *e) {   /* the edit's command, again (a retry) */
    if (e->kind == PRX_MOD) live_cmd("pr_mod %d:%d:%.4f:%.4f:%d", e->id, e->pitch, e->start, e->dur, e->vel);
    else if (e->kind == PRX_ADD) live_cmd("pr_add %d:%.4f:%.4f:%d", e->pitch, e->start, e->dur, e->vel);
    else live_cmd("pr_del %d", e->id);
    return 1;
}
static void pr_lost(int n) {
    char b[64]; snprintf(b, sizeof b, n == 1 ? "Note edit lost: not in Live" : "%d note edits lost: not in Live", n);
    toast(b);
}
static void pr_confirm(void) {   /* Live's notes for the open clip arrived (pr_stage): settle what they show */
    int lost = 0; double t = now_s();
    char used[PR_MAX]; memset(used, 0, sizeof used);
    for (int i = 0; i < pr_nexp; i++) {
        struct pr_exp *e = &pr_exp[i];
        int done = 0, k;
        if (e->kind == PRX_ADD) {
            for (k = 0; k < pr_stage.n && !done; k++) if (!used[k] && pr_matches(&pr_stage.nt[k], e)) { used[k] = 1; done = 1; }
        } else {
            for (k = 0; k < pr_stage.n; k++) if (pr_stage.nt[k].id == e->id) break;
            done = e->kind == PRX_DEL ? k == pr_stage.n : k < pr_stage.n && pr_matches(&pr_stage.nt[k], e);
            if (e->kind == PRX_MOD && k == pr_stage.n && t - e->t > PR_CONFIRM) { lost++; done = 1; }   /* the note is gone */
        }
        if (!done && t - e->t > PR_CONFIRM) {
            if (e->tries == 0) { e->tries = 1; e->t = t; pr_send_exp(e); }   /* once more */
            else { lost++; done = 1; }
        }
        if (done) pr_exp[i--] = pr_exp[--pr_nexp];
    }
    if (lost) pr_lost(lost);
}
static void pr_overlay(void) {   /* what is still on its way to Live is shown as sent (pending) over Live's notes */
    for (int i = 0; i < pr_nexp; i++) {
        const struct pr_exp *e = &pr_exp[i];
        if (e->kind == PRX_ADD) {
            if (pr.n < PR_MAX) pr.nt[pr.n++] = (struct pr_note){-2, e->pitch, e->vel, 0, 0, e->start, e->dur, e->pitch, e->vel, e->start, e->dur};
            continue;
        }
        for (int k = 0; k < pr.n; k++) if (pr.nt[k].id == e->id) {
            struct pr_note *n = &pr.nt[k];
            if (e->kind == PRX_DEL) { pr.nt[k] = pr.nt[--pr.n]; break; }
            n->pitch = n->o_pitch = e->pitch; n->start = n->o_start = e->start; n->dur = n->o_dur = e->dur; n->vel = n->o_vel = e->vel;
            break;
        }
    }
}
static int pr_note_pending(const struct pr_note *n) {
    if (n->id == -3) return 0;   /* a tool's result (cliptool.c): drawn as notes, Live has them at once */
    if (n->id < 0) return 1;
    for (int i = 0; i < pr_nexp; i++) if (pr_exp[i].kind == PRX_MOD && pr_exp[i].id == n->id) return 1;
    return 0;
}
static void pr_refused(const char *why) {   /* CX pr_...: Live refused an edit: its notes are the truth again */
    int n = pr_nexp; pr_nexp = 0;
    if (n || !strcmp(why, "gone")) pr_lost(n ? n : 1);
    pr_dirty_t = 0; pr_changed();
}
static void pr_commit(void) {
    if (!pr_pending()) return;
    char buf[1300]; int len = 0; buf[0] = 0;
    for (int i = 0; i < pr.n; i++) {   /* changed notes */
        struct pr_note *n = &pr.nt[i];
        if (n->id < 0 || (n->pitch == n->o_pitch && n->start == n->o_start && n->dur == n->o_dur && n->vel == n->o_vel)) continue;
        len += snprintf(buf + len, sizeof buf - (size_t)len, " %d:%d:%.4f:%.4f:%d", n->id, n->pitch, n->start, n->dur, n->vel);
        n->o_pitch = n->pitch; n->o_start = n->start; n->o_dur = n->dur; n->o_vel = n->vel;
        pr_expect(PRX_MOD, n);
        if (len > 1100) pr_send_batch("pr_mod", buf, &len);
    }
    pr_send_batch("pr_mod", buf, &len);
    for (int i = 0; i < pr.n; i++) {   /* new notes */
        struct pr_note *n = &pr.nt[i];
        if (n->id != -1) continue;
        len += snprintf(buf + len, sizeof buf - (size_t)len, " %d:%.4f:%.4f:%d", n->pitch, n->start, n->dur, n->vel);
        n->id = -2;   /* sent: waits for its id from Live */
        pr_expect(PRX_ADD, n);
        if (len > 1100) pr_send_batch("pr_add", buf, &len);
    }
    pr_send_batch("pr_add", buf, &len);
    pr_dirty_t = 0;
    pr_changed();   /* what was sent is drawn as sent (hollow) until Live's notes show it */
}

/* ---- open / close ---- */
static void pr_fit(void) {   /* show the clip's loop (or length) and its notes' pitch range */
    double a = pr.looping ? pr.loop_start : pr.start_marker, b = pr.looping ? pr.loop_end : pr.start_marker + pr.length;
    if (b - a < 4) b = a + 4;
    pr_start = a - (b - a) * 0.02; pr_len = (b - a) * 1.04;
    int lo = 127, hi = 0;
    for (int i = 0; i < pr.n; i++) { if (pr.nt[i].pitch < lo) lo = pr.nt[i].pitch; if (pr.nt[i].pitch > hi) hi = pr.nt[i].pitch; }
    if (!pr.n) { lo = 48; hi = 72; }
    pr_build_rows();
    pr_set_top_row((pr_ri(lo) + pr_ri(hi)) / 2 + pr_rows() / 2);
}
static int pr_fitted;   /* 0: not yet fitted in the view's own rectangle, 1: fitted empty, 2: fitted to the notes */
static int pr_open_clip(void) {   /* the selected MIDI clip, else the MIDI clip under the playhead on the selected track */
    struct m_clip *c = ta_selected_clip();
    if (c && c->track != tp.sel) c = NULL;   /* a clip selected on another track does not count */
    if (!c || !c->midi) {
        c = NULL;
        for (int k = 0; k < song.nc; k++)
            if (song.c[k].track == tp.sel && song.c[k].midi && tp.pos >= song.c[k].start && tp.pos < song.c[k].end) c = &song.c[k];
    }
    if (!c) return 0;
    es_commit_auto();
    memset(&pr, 0, sizeof pr);
    pr.open = 1; pr.track = c->track; pr.track_id = song.t[c->track].id; pr.clip_start = c->start; pr.loop_start = c->loop_start; pr.loop_end = c->loop_end;
    pr_nexp = 0;
    pr.start_marker = c->start_marker; pr.length = c->end - c->start; pr.looping = c->looping;
    pr_cur = -1; pr_dirty_t = 0; pr_fitted = 0;
    pr_fit();
    live_cmd("pr_open %d %.4f", c->track, c->start);
    if (menu_open) menu_close_now();
    model_dirty = 1;
    return 1;
}
static int pr_open_slot(int track, int scene) {   /* a Session clip: its start is -(scene + 1) (the script reads it so) */
    if (track < 0 || track >= song.nt || scene < 0) return 0;
    es_commit_auto();
    memset(&pr, 0, sizeof pr);
    pr.open = 1; pr.track = track; pr.track_id = song.t[track].id; pr.clip_start = -(scene + 1); pr.loop_start = 0; pr.loop_end = 4; pr.length = 4; pr.looping = 1;
    pr_nexp = 0;
    pr_cur = -1; pr_dirty_t = 0; pr_fitted = 0;
    pr_fit();
    live_cmd("pr_open %d %.4f", track, pr.clip_start);
    model_dirty = 1;
    return 1;
}
static int pr_open_at(int track, double start) {   /* a clip by its place (arrangement start, or -(scene + 1)), which the
                                                     MPC may not know yet: its block (PRB) tells the rest */
    if (track < 0 || track >= song.nt) return 0;
    es_commit_auto();
    memset(&pr, 0, sizeof pr);
    pr.open = 1; pr.track = track; pr.track_id = song.t[track].id; pr.clip_start = start;
    pr.loop_start = 0; pr.loop_end = 4; pr.length = 4; pr.looping = 1;
    pr_nexp = 0; pr_cur = -1; pr_dirty_t = 0; pr_fitted = 0;
    pr_fit();
    live_cmd("pr_open %d %.4f", track, start);
    model_dirty = 1;
    return 1;
}
static void pr_close(void) {
    if (!pr.open) return;
    pr_commit();   /* what is still pending is Live's to do; the next open shows Live's notes */
    live_cmd("pr_close");
    pr.open = 0;
    model_dirty = 1;
}

/* ---- drawing ---- */
static void pr_note_name(int p, char *b, size_t n) {
    static const char *nn[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    snprintf(b, n, "%s%d", nn[p % 12], p / 12 - 2);
}
static int black_key(int p) { int k = p % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
/* before drawing (and before saying what changed): the rows, and the first fit in the view's own rectangle */
static void pr_prepare(void) {
    if (!pr_grab) pr_build_rows();   /* frozen while a finger carries notes, so the rows do not shift under it */
    if (pr_fitted == 0 || (pr_fitted == 1 && pr.n)) { pr_fit(); pr_fitted = pr.n ? 2 : 1; }   /* the rectangle is the pane's only now */
}
static struct m_clip *pr_song_clip(void) {   /* the open clip in the structure (its colour, its place for the playhead) */
    struct m_clip *cl = NULL;
    for (int k = 0; k < song.nc; k++) if (song.c[k].track == pr.track && song.c[k].start == pr.clip_start) cl = &song.c[k];
    return cl;
}
/* how a note looks: everything its drawing depends on besides the frame (pr_frame_key) */
struct pr_look { int x, y, w, pitch, vel, c, sel, hollow; };
static struct pr_look pr_note_look(const struct pr_note *n, uint32_t ccol) {
    struct pr_look k;
    memset(&k, 0, sizeof k);
    double w = n->dur * pr_ppb();
    k.x = pr_x(n->start); k.w = (int)(w > 1e6 ? 1e6 : w); k.y = pr_y(n->pitch);
    if (k.w < 3) k.w = 3;
    uint32_t c = blend(0x303030, ccol, 90 + n->vel * 165 / 127);
    if (n->mute) c = 0x505050;
    k.c = (int)c; k.pitch = n->pitch; k.vel = n->vel; k.sel = n->sel;
    k.hollow = pr_note_pending(n) && !pr_pending();   /* sent, not yet in Live's notes: hollow until Live shows it */
    return k;
}
/* the playhead's column (clip time, following the loop); 0: not in the clip or not in view */
static int pr_ph_x(const struct m_clip *cl, int *px) {
    if (!cl || !(tp.pos >= cl->start && tp.pos < cl->end)) return 0;
    double t = pr.start_marker + (tp.pos - cl->start);
    if (pr.looping && t >= pr.loop_end && pr.loop_end > pr.loop_start) t = pr.loop_start + fmod(t - pr.loop_end, pr.loop_end - pr.loop_start);
    *px = pr_x(t);
    return *px >= PR_KEYS && *px < SW;
}
static void pr_snapshot(void);
static void pr_draw(void) {
    int y0 = pr_area_y0(), y1 = pr_area_y1();
    pr_prepare();
    struct m_clip *cl = pr_song_clip();
    uint32_t ccol = cl ? cl->color : ACCENT;
    double ppb = pr_ppb(), g = pr_grid();
    /* ruler: the song's bars (an arrangement clip; a Session clip: its own), loop brace */
    double off = pr_off(), bl = pr_bar_len();
    fill(0, pr_vy0, SW, PR_RULER, 0x161616);
    fill(0, pr_vy0, PR_KEYS, pr_vy1 - pr_vy0, 0x161616);
    clip_set(PR_KEYS, pr_vy0, SW, pr_vy1);
    if (pr.looping) {
        int a = pr_x(pr.loop_start), b = pr_x(pr.loop_end);
        fill(a, pr_vy0 + 3, b - a, 6, 0x9A9A9A);
    }
    int step = 1; while (ppb * bl * step < 60 && step < 65536) step *= 2;   /* bounded: a broken zoom must not hang */
    for (int bar = (int)floor((pr_start + off) / bl) / step * step; bar * bl < pr_start + off + pr_len; bar += step) {
        if (bar < 0) continue;
        int x = pr_x(bar * bl - off); char b[12]; snprintf(b, sizeof b, "%d", bar + 1);
        fill(x, pr_vy0 + PR_RULER - 7, 1, 7, 0x5A5A5A); text(&font_small, x + 3, pr_vy0 + 1, b, 0x8A8A8A);
    }
    /* rows and grid */
    fill(PR_KEYS, y0, SW - PR_KEYS, y1 - y0, 0x121212);   /* below the last row (Fold): nothing left over */
    fill(0, y0, PR_KEYS, y1 - y0, 0x161616);
    for (int r = pr_ri(pr_top); r >= 0 && r >= pr_ri(pr_top) - pr_rows(); r--) {
        int p = pr_tab[r], y = pr_y(p);
        uint32_t bg = black_key(p) ? 0x1C1C1C : 0x242424;
        if (pr_key_on() && pr_niv) bg = !pr_in_scale(p) ? 0x161616 : (p - pr_root) % 12 == 0 ? 0x30302A : 0x262626;   /* Key: the scale stands out */
        fill(PR_KEYS, y, SW - PR_KEYS, pr_row, bg);
        if (p % 12 == 0 || pr_fold) fill(PR_KEYS, y + pr_row - 1, SW - PR_KEYS, 1, p % 12 == 0 ? 0x3A3A3A : 0x2C2C2C);
    }
    for (double b = floor((pr_start + off) / g) * g; b < pr_start + off + pr_len; b += g) {   /* song beats */
        int x = pr_x(b - off);
        double inbar = fmod(b, bl); if (inbar < 0) inbar += bl;
        fill(x, y0, 1, y1 - y0, inbar < 1e-6 || bl - inbar < 1e-6 ? 0x4A4A4A : fmod(b, 1) < 1e-6 ? 0x363636 : 0x2C2C2C);
    }
    /* outside the clip / loop: darker */
    double end = pr.looping ? pr.loop_end : pr.start_marker + pr.length, beg = pr.looping ? pr.loop_start : pr.start_marker;
    if (pr_x(end) < SW) blend_fill(pr_x(end), y0, SW - pr_x(end), y1 - y0, 0x0E0E0E, 140);
    if (pr_x(beg) > PR_KEYS) blend_fill(PR_KEYS, y0, pr_x(beg) - PR_KEYS, y1 - y0, 0x0E0E0E, 140);
    /* notes */
    clip_set(PR_KEYS, y0, SW, y1);
    for (int i = 0; i < pr.n; i++) {
        struct pr_note *n = &pr.nt[i];
        struct pr_look k = pr_note_look(n, ccol);
        int x = k.x, w = k.w, y = k.y;
        uint32_t c = (uint32_t)k.c;
        if (k.hollow) {   /* sent, not yet in Live's notes: hollow until Live shows it */
            fill(x + 1, y + 1, w - 1, pr_row - 2, shade(c, 35));
            fill(x + 1, y + 1, w - 1, 2, c); fill(x + 1, y + pr_row - 3, w - 1, 2, c);
            fill(x + 1, y + 1, 2, pr_row - 2, c); fill(x + w - 2, y + 1, 2, pr_row - 2, c);
        } else
        fill(x + 1, y + 1, w - 1, pr_row - 2, c);
        if (n->sel) { fill(x, y, w + 1, 2, 0xFFFFFF); fill(x, y + pr_row - 2, w + 1, 2, 0xFFFFFF); fill(x, y, 2, pr_row, 0xFFFFFF); fill(x + w - 1, y, 2, pr_row, 0xFFFFFF); }
        else fill(x + 1, y + 1, 2, pr_row - 2, shade(c, 60));
        if (pr_row >= font_small.height + 2) {   /* zoomed in far enough: every note says what it is */
            char nm[8]; pr_note_name(n->pitch, nm, sizeof nm);
            if (text_width(&font_small, nm) + 10 <= w) text(&font_small, x + 6, y + (pr_row - font_small.height) / 2, nm, shade(c, 25));
        }
    }
    if (pr_band) {   /* the rubber band */
        int ax = pr_band_x0 < pr_band_x1 ? pr_band_x0 : pr_band_x1, ay = pr_band_y0 < pr_band_y1 ? pr_band_y0 : pr_band_y1;
        int w = abs(pr_band_x1 - pr_band_x0), h = abs(pr_band_y1 - pr_band_y0);
        blend_fill(ax, ay, w, h, ACCENT, 50); rframe(ax, ay, w, h, 3, 2, ACCENT);
    }
    /* playhead (clip time, following the loop): over the notes, under the ruler (the clip above) */
    { int x; if (pr_ph_x(cl, &x)) fill(x, pr_vy0, 2, y1 - pr_vy0, 0xFFFFFF); }
    clip_reset();
    /* keyboard */
    for (int r = pr_ri(pr_top); r >= 0 && r >= pr_ri(pr_top) - pr_rows(); r--) {
        int p = pr_tab[r], y = pr_y(p); if (y >= y1) break;
        fill(0, y, PR_KEYS - 2, pr_row - 1, black_key(p) ? 0x2A2A2A : 0xC8C8C8);
        if (p % 12 == 0 || (pr_fold && pr_row >= font_small.height)) {   /* C rows; folded: every row says which note it is */
            char nm[8]; pr_note_name(p, nm, sizeof nm);
            text(&font_small, 6, y + (pr_row - font_small.height) / 2, nm, black_key(p) ? 0xC8C8C8 : 0x202020);
        }
    }
    /* velocity lane */
    fill(0, y1, SW, pr_vel_h(), 0x181818); fill(0, y1, SW, 1, 0x3A3A3A);
    clip_set(PR_KEYS, y1, SW, y1 + pr_vel_h());
    for (int i = 0; i < pr.n; i++) {
        struct pr_note *n = &pr.nt[i];
        int x = pr_x(n->start), h = (pr_vel_h() - 10) * n->vel / 127;
        fill(x, y1 + pr_vel_h() - 4 - h, 4, h, n->sel ? 0xFFFFFF : blend(0x303030, ccol, 200));
    }
    clip_reset();
    mark(0, pr_vy0, SW, pr_vy1);
    if (!ui_region_on) pr_snapshot();   /* what a whole draw left: later changes are drawn as its damage */
}

/* ---- drawing less: the Clip view's damage (view_clip.c) ----
 * What the piano roll showed when it was last drawn whole or last asked: the frame (zoom, scroll, rows, the clip's
 * region and colour, the grid, the pane) and every note's look. A changed frame is the whole pane; otherwise each note
 * that looks different (added, gone, moved, longer, another velocity or colour, selected, pending) is its own two
 * rectangles, its body and its velocity bar, and the rubber band its old and new rectangle. A region redraw draws the
 * whole frame inside each rectangle, so what lies under or over a note there (rows, grid, other notes, the playhead)
 * comes back as a whole draw would draw it. */
static uint32_t pr_fnv(uint32_t h, const void *p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u; return h; }
static uint32_t pr_frame_key(uint32_t ccol) {
    struct { double start, len, ls, le, sm, length, cs; int vy0, vy1, top, row, ntab, key, niv, root, fold, looping, num, den, rows; uint32_t ccol; } k;
    memset(&k, 0, sizeof k);
    k.start = pr_start; k.len = pr_len; k.ls = pr.loop_start; k.le = pr.loop_end; k.sm = pr.start_marker; k.length = pr.length;
    k.cs = pr.clip_start; k.vy0 = pr_vy0; k.vy1 = pr_vy1; k.top = pr_top; k.row = pr_row; k.ntab = pr_ntab; k.key = pr_key_on();
    k.niv = pr_niv; k.root = pr_root; k.fold = pr_fold; k.looping = pr.looping; k.num = tp.num; k.den = tp.den; k.rows = pr_rows();
    k.ccol = ccol;
    uint32_t h = pr_fnv(2166136261u, &k, sizeof k);
    h = pr_fnv(h, pr_tab, sizeof pr_tab[0] * (size_t)pr_ntab);
    return pr_fnv(h, pr_iv, sizeof pr_iv[0] * (size_t)pr_niv);
}
static struct pr_look pr_seen[PR_MAX];
static int pr_nseen, pr_seen_ok, pr_seen_band[5];   /* band: on, x0, y0, x1, y1 (ordered) */
static uint32_t pr_seen_key;
static int pr_look_cmp(const void *a, const void *b) { return memcmp(a, b, sizeof(struct pr_look)); }
static void pr_band_now(int *b) {
    b[0] = pr_band;
    b[1] = pr_band ? (pr_band_x0 < pr_band_x1 ? pr_band_x0 : pr_band_x1) : 0;
    b[2] = pr_band ? (pr_band_y0 < pr_band_y1 ? pr_band_y0 : pr_band_y1) : 0;
    b[3] = pr_band ? (pr_band_x0 < pr_band_x1 ? pr_band_x1 : pr_band_x0) : 0;
    b[4] = pr_band ? (pr_band_y0 < pr_band_y1 ? pr_band_y1 : pr_band_y0) : 0;
}
static void pr_looks(struct pr_look *v, int *n, uint32_t *key) {   /* the piano roll as it would be drawn now, sorted */
    pr_prepare();
    struct m_clip *cl = pr_song_clip();
    uint32_t ccol = cl ? cl->color : ACCENT;
    *key = pr_frame_key(ccol);
    for (int i = 0; i < pr.n; i++) v[i] = pr_note_look(&pr.nt[i], ccol);
    *n = pr.n;
    qsort(v, (size_t)*n, sizeof v[0], pr_look_cmp);
}
static void pr_snapshot(void) {
    pr_looks(pr_seen, &pr_nseen, &pr_seen_key);
    pr_band_now(pr_seen_band); pr_seen_ok = 1;
}
static void pr_look_rects(int (*rl)[4], int *n, int max, const int *box, const struct pr_look *k) {
    rects_add(rl, n, max, box, k->x - 1, k->y - 1, k->x + k->w + 2, k->y + pr_row + 1);   /* the body, its outline, its name */
    int ly = pr_area_y1();
    rects_add(rl, n, max, box, k->x - 1, ly, k->x + 5, ly + pr_vel_h());                  /* its velocity bar */
}
static int pr_damage(int (*rl)[4], int max) {   /* -1: the whole pane */
    static struct pr_look now[PR_MAX];
    int nn; uint32_t key;
    pr_looks(now, &nn, &key);
    int band[5]; pr_band_now(band);
    int whole = !pr_seen_ok || key != pr_seen_key, n = 0;
    if (!whole) {
        const int box[4] = {0, pr_vy0, SW, pr_vy1};
        int i = 0, j = 0;
        while (i < pr_nseen || j < nn) {   /* the two sorted lists: what is in only one of them changed */
            int c = i >= pr_nseen ? 1 : j >= nn ? -1 : pr_look_cmp(&pr_seen[i], &now[j]);
            if (c == 0) { i++; j++; continue; }
            if (c < 0) pr_look_rects(rl, &n, max, box, &pr_seen[i++]);
            else pr_look_rects(rl, &n, max, box, &now[j++]);
        }
        if (memcmp(band, pr_seen_band, sizeof band)) {   /* the rubber band: its frame is drawn 2 px inside */
            if (pr_seen_band[0]) rects_add(rl, &n, max, box, pr_seen_band[1] - 1, pr_seen_band[2] - 1, pr_seen_band[3] + 2, pr_seen_band[4] + 2);
            if (band[0]) rects_add(rl, &n, max, box, band[1] - 1, band[2] - 1, band[3] + 2, band[4] + 2);
        }
    }
    memcpy(pr_seen, now, sizeof now[0] * (size_t)nn); pr_nseen = nn; pr_seen_key = key;
    memcpy(pr_seen_band, band, sizeof band); pr_seen_ok = 1;
    return whole ? -1 : n;
}
/* the playhead's rectangle as pr_draw draws it now (its column, over the pane's height) */
static int pr_ph_rect(int *r) {
    int x;
    if (!pr_ph_x(pr_song_clip(), &x)) return 0;
    r[0] = x; r[1] = pr_vy0; r[2] = x + 2 > SW ? SW : x + 2; r[3] = pr_vy1;
    return 1;
}

/* ---- editing ---- */
static int pr_order(int i, int j) { return pr.nt[i].start != pr.nt[j].start ? pr.nt[i].start < pr.nt[j].start : pr.nt[i].pitch < pr.nt[j].pitch; }
static void pr_select_only(int i) { for (int k = 0; k < pr.n; k++) pr.nt[k].sel = k == i; pr_cur = i; pr_changed(); }
static void pr_show(int i) {   /* scroll so note i is visible */
    struct pr_note *n = &pr.nt[i];
    if (n->start < pr_start || n->start + n->dur > pr_start + pr_len) pr_start = n->start - pr_len * 0.15;
    int rows = pr_rows(), r = pr_ri(n->pitch), top = pr_ri(pr_top);
    if (r > top - 1) pr_set_top_row(r + 2);
    else if (r < top - rows + 2) pr_set_top_row(r + rows - 3);
}
static void pr_step_note(int d) {   /* Select: the wheel walks through the notes in time order */
    if (!pr.n) return;
    int cur = pr_cur;
    if (cur < 0) {   /* start at the first note in view */
        cur = 0;
        for (int i = 0; i < pr.n; i++) if (pr.nt[i].start >= pr_start) { cur = i; break; }
        pr_select_only(cur); pr_show(cur); return;
    }
    int best = -1;
    for (int i = 0; i < pr.n; i++) {
        if (i == cur) continue;
        int after = pr_order(cur, i);
        if (d > 0 ? !after : after) continue;
        if (best < 0 || (d > 0 ? pr_order(i, best) : pr_order(best, i))) best = i;
    }
    if (best >= 0) { pr_select_only(best); pr_show(best); }
}
static void pr_edit(int what, int d, int fine) {   /* what: 0 time, 1 pitch, 2 length, 3 velocity */
    if (!pr_nsel()) { if (pr_cur < 0) pr_step_note(1); return; }
    double g = pr_grid(), st = fine ? pr_fine() : g;
    for (int i = 0; i < pr.n; i++) {
        struct pr_note *n = &pr.nt[i];
        if (!n->sel) continue;
        if (what == 0) { n->start = pr_snap(n->start + d * st, st); if (n->start < 0) n->start = 0; }
        else if (what == 1) n->pitch = pr_step_pitch(n->pitch, d);
        else if (what == 2) { n->dur = snap(n->dur + d * st, st); if (n->dur < pr_fine()) n->dur = pr_fine(); }
        else { n->vel += d * (fine ? 1 : 4); if (n->vel < 1) n->vel = 1; if (n->vel > 127) n->vel = 127; }
    }
    if (pr_cur >= 0) pr_show(pr_cur);
    pr_touch();
}
static int pr_wheel(int d, int shift) {
    if (!pr.open) return 0;
    switch (pr_mode) {
    case PRM_SELECT: case PRM_DRAW:
        if (shift) pr_scroll_rows(d);
        else pr_step_note(d);
        break;
    case PRM_MOVE: pr_edit(0, d, shift); break;
    case PRM_LENGTH: pr_edit(2, d, shift); break;
    case PRM_VEL: pr_edit(3, d, shift); break;
    }
    pr_ql_last = 0;
    return 1;
}
static void pr_press(void) {   /* wheel press: send pending edits; in Select, go to Move */
    if (pr_pending()) { pr_commit(); return; }
    if (pr_mode == PRM_SELECT && pr_nsel()) { pr_mode = PRM_MOVE; pr_changed(); }
}
static void pr_pinch(double ratio, int cx);
static void pr_pinch_rows(double ratio, int cy);
static int pr_acc[4];
static void pr_erase(void) {   /* Erase: delete the selected notes (at once, one undo step) */
    char buf[1300]; int len = 0; buf[0] = 0;
    int w = 0;
    for (int i = 0; i < pr.n; i++) {
        struct pr_note *n = &pr.nt[i];
        if (!n->sel) { pr.nt[w++] = *n; continue; }
        if (n->id >= 0) {
            len += snprintf(buf + len, sizeof buf - (size_t)len, " %d", n->id); pr_expect(PRX_DEL, n);
            if (len > 1200) pr_send_batch("pr_del", buf, &len);
        }
    }
    pr_send_batch("pr_del", buf, &len);
    pr.n = w; pr_cur = -1; pr_changed();
}
static void pr_duplicate(void) {   /* Copy: the selection again right after itself; the copies become the selection */
    double a = 1e9, b = -1e9; int n0 = pr.n;
    for (int i = 0; i < n0; i++) if (pr.nt[i].sel) { if (pr.nt[i].start < a) a = pr.nt[i].start; if (pr.nt[i].start + pr.nt[i].dur > b) b = pr.nt[i].start + pr.nt[i].dur; }
    if (b < a) return;
    double g = pr_grid(), shift = ceil((b - a) / g - 1e-6) * g;
    for (int i = 0; i < n0 && pr.n < PR_MAX; i++) {
        if (!pr.nt[i].sel) continue;
        struct pr_note c = pr.nt[i]; c.id = -1; c.start += shift; c.sel = 1; pr.nt[i].sel = 0;
        pr.nt[pr.n++] = c;
    }
    pr_touch(); pr_commit();
}
static void pr_add_at(int pitch, double t, double dur) {
    if (pr.n >= PR_MAX) return;
    for (int k = 0; k < pr.n; k++) pr.nt[k].sel = 0;
    pr.nt[pr.n++] = (struct pr_note){-1, pitch, 100, 1, 0, t, dur, pitch, 100, t, dur};
    pr_cur = pr.n - 1;
    pr_touch(); pr_commit();
}
static int pr_is_open(void) { return pr.open; }
static void pr_add_note(int chord) {   /* Add popup: after the selected note (or at the view's start), its pitch or the middle row */
    double g = pr_grid(), t = pr_snap(pr_start + pr_len * 0.1, g); int p = pr_pitch_of_row(pr_ri(pr_top) - pr_rows() / 2);
    for (int i = 0; i < pr.n; i++) if (pr.nt[i].sel) { t = pr.nt[i].start + pr.nt[i].dur; p = pr.nt[i].pitch; }
    if (!chord) { pr_add_at(p, t, g); return; }
    for (int k = 0; k < pr.n; k++) pr.nt[k].sel = 0;
    static const int tri[3] = {0, 4, 7};
    for (int k = 0; k < 3 && pr.n < PR_MAX; k++) pr.nt[pr.n++] = (struct pr_note){-1, p + tri[k], 100, 1, 0, t, g, p + tri[k], 100, t, g};
    pr_cur = pr.n - 1; pr_touch(); pr_commit();
}
static void pr_tick(double t) {
    if (pr.open && pr_nexp) {   /* no notes from Live at all (the script answers every 0.25 s): flagged, not kept */
        int lost = 0;
        for (int i = 0; i < pr_nexp; i++) if (t - pr_exp[i].t > 3 * PR_CONFIRM) { pr_exp[i--] = pr_exp[--pr_nexp]; lost++; }
        if (lost) { pr_lost(lost); model_dirty = 1; }
    }
    if (!pr.open || !pr_pending()) return;
    if (qlink_touched) return;
    if (t - pr_dirty_t > 0.7) pr_commit();   /* a pause sends the edits */
}

/* ---- touch ---- */
/* One finger, every mode: from empty space a rubber band (Shift adds; Draw: a tap adds a note); on a note's start or
 * end its length; on its body the selection moves (Velocity mode: up / down sets velocity). Moving up / down has
 * resistance: two rows of finger travel per row of notes, through the shown rows or the scale. A tap selects
 * (Shift: toggles; Draw: removes). Two fingers pan and pinch (lrmpc.c). */
static int pr_grab_note = -1, pr_grab_moved, pr_drag_lastx, pr_drag_lasty;
static int pr_press_note = -1;   /* the note under a finger that came down (for the long press) */
static int pr_note_at(int x, int y) {
    for (int i = pr.n - 1; i >= 0; i--) {
        struct pr_note *n = &pr.nt[i];
        int nx = pr_x(n->start), nw = (int)(n->dur * pr_ppb()), ny = pr_y(n->pitch);
        if (nw < 8) nw = 8;
        if (x >= nx - 6 && x < nx + nw + 6 && y >= ny && y < ny + pr_row) return i;   /* a little extra for the edges */
    }
    return -1;
}
static int pr_press_added;   /* the finger's Shift + down added its note to the selection (its tap keeps it there) */
static void pr_cancel_touch(void) { pr_band = 0; pr_grab = 0; pr_press_note = -1; pr_changed(); }
static int pr_touch_down(int s, int x, int y) {
    if (!pr.open || y < pr_vy0) return 0;
    slot[s].kind = T_PR; slot[s].x0 = slot[s].lastx = x; slot[s].y0 = slot[s].lasty = y; slot[s].t0 = now_s();
    pr_grab = PRG_NONE; pr_grab_moved = 0; pr_drag_lastx = x; pr_drag_lasty = y; pr_press_note = -1;
    if (pr_view_only) return 1;   /* a drag scrolls (pr_touch_move), two fingers zoom */
    if (y < pr_area_y0() || y >= pr_area_y1() || x < PR_KEYS) return 1;
    int i = pr_note_at(x, y);
    pr_press_note = i;
    if (i < 0) { pr_band = 1; pr_band_x0 = pr_band_x1 = x; pr_band_y0 = pr_band_y1 = y; return 1; }   /* rubber band */
    struct pr_note *n = &pr.nt[i];
    int nx = pr_x(n->start), nw = (int)(n->dur * pr_ppb()), edge = nw >= 40 ? 14 : nw >= 20 ? 8 : 0;
    pr_grab = x >= nx + nw - edge ? PRG_END : x < nx + edge ? PRG_START : pr_mode == PRM_VEL ? PRG_VEL : PRG_MOVE;
    if (edge == 0 && x >= nx + nw) pr_grab = PRG_END;   /* a short note: just right of it stretches it */
    pr_grab_note = i;
    pr_press_added = 0;
    if (!n->sel) { if (ui_shift_now()) { n->sel = 1; pr_cur = i; pr_press_added = 1; } else pr_select_only(i); }
    for (int k = 0; k < pr.n; k++) { struct pr_note *m = &pr.nt[k]; m->d_pitch = m->pitch; m->d_vel = m->vel; m->d_start = m->start; m->d_dur = m->dur; }
    pr_changed();
    return 1;
}
static void pr_band_apply(int add) {   /* every note the band touches */
    int ax = pr_band_x0 < pr_band_x1 ? pr_band_x0 : pr_band_x1, bx = pr_band_x0 < pr_band_x1 ? pr_band_x1 : pr_band_x0;
    int ay = pr_band_y0 < pr_band_y1 ? pr_band_y0 : pr_band_y1, by = pr_band_y0 < pr_band_y1 ? pr_band_y1 : pr_band_y0;
    pr_cur = -1;
    for (int k = 0; k < pr.n; k++) {
        struct pr_note *n = &pr.nt[k];
        int nx = pr_x(n->start), nw = (int)(n->dur * pr_ppb()), ny = pr_y(n->pitch);
        int in = nx < bx && nx + (nw < 3 ? 3 : nw) > ax && ny < by && ny + pr_row > ay;
        if (in) { n->sel = 1; if (pr_cur < 0) pr_cur = k; }
        else if (!add) n->sel = 0;
    }
    pr_changed();
}
static void pr_pan(int dx, int dy) {   /* two fingers moving together */
    pr_start -= dx / pr_ppb();
    static int acc; acc += dy;
    int rows = acc / pr_row; if (rows) { pr_scroll_rows(rows); acc -= rows * pr_row; }
    pr_changed();
}
static void pr_touch_move(int s) {
    int x = slot[s].x, y = slot[s].y, dx = x - slot[s].x0, dy = y - slot[s].y0;
    if (pr_view_only) { pr_pan(x - slot[s].lastx, y - slot[s].lasty); slot[s].lastx = x; slot[s].lasty = y; return; }
    if (!pr_grab_moved && (abs(dx) > 8 || abs(dy) > 8)) { pr_grab_moved = 1; pr_press_note = -1; }
    if (pr_band) { pr_band_x1 = x; pr_band_y1 = y; pr_band_apply(ui_shift_now()); return; }
    if (!pr_grab || !pr_grab_moved || pr_grab_note < 0 || pr_grab_note >= pr.n) return;
    double g = ui_shift_now() ? pr_fine() : pr_grid(), gmin = pr_fine();
    struct pr_note *h = &pr.nt[pr_grab_note];
    if (pr_grab == PRG_MOVE) {
        double dt = snap(dx / pr_ppb(), g);   /* whole grid steps: an off-grid note stays off-grid, a vertical drag stays put */
        int rows = -dy / (2 * pr_row);   /* resistance: two rows of finger per row of notes */
        for (int k = 0; k < pr.n; k++) {
            struct pr_note *n = &pr.nt[k]; if (!n->sel) continue;
            n->start = n->d_start + dt; if (n->start < 0) n->start = 0;
            n->pitch = pr_step_pitch(n->d_pitch, rows);
        }
    } else if (pr_grab == PRG_END) {
        double d = pr_snap(h->d_start + h->d_dur + dx / pr_ppb(), g) - (h->d_start + h->d_dur);
        for (int k = 0; k < pr.n; k++) { struct pr_note *n = &pr.nt[k]; if (n->sel) { n->dur = n->d_dur + d; if (n->dur < gmin) n->dur = gmin; } }
    } else if (pr_grab == PRG_START) {
        double d = pr_snap(h->d_start + dx / pr_ppb(), g) - h->d_start;
        if (d > h->d_dur - gmin) d = h->d_dur - gmin;
        for (int k = 0; k < pr.n; k++) {
            struct pr_note *n = &pr.nt[k]; if (!n->sel) continue;
            double dd = d > n->d_dur - gmin ? n->d_dur - gmin : d;
            n->start = n->d_start + dd; n->dur = n->d_dur - dd; if (n->start < 0) { n->dur += n->start; n->start = 0; }
        }
    } else if (pr_grab == PRG_VEL) {
        int dv = -dy / 3;
        for (int k = 0; k < pr.n; k++) { struct pr_note *n = &pr.nt[k]; if (n->sel) { n->vel = n->d_vel + dv; if (n->vel < 1) n->vel = 1; if (n->vel > 127) n->vel = 127; } }
    }
    pr_touch();
}
static int pr_long_press_ok(int s) {   /* a finger resting on a note */
    return pr.open && slot[s].kind == T_PR && pr_press_note >= 0 && pr_press_note < pr.n;
}
static int pr_long_press_take(void) {   /* the note (with the selection it belongs to) becomes the popup's subject */
    int i = pr_press_note;
    pr_press_note = -1; pr_band = 0; pr_grab = 0;
    if (i < 0 || i >= pr.n) return -1;
    if (!pr.nt[i].sel) pr_select_only(i);
    pr_cur = i; model_dirty = 1;
    return i;
}
static void pr_edit_mode(int vel) { pr_commit(); pr_mode = vel ? PRM_VEL : PRM_LENGTH; pr_changed(); }
static const char *pr_note_title(void) {   /* "C3" or "4 notes" */
    static char b[24]; int ns = pr_nsel();
    static const char *nn[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (ns > 1) snprintf(b, sizeof b, "%d notes", ns);
    else if (pr_cur >= 0 && pr_cur < pr.n) snprintf(b, sizeof b, "%s%d", nn[pr.nt[pr_cur].pitch % 12], pr.nt[pr_cur].pitch / 12 - 2);
    else b[0] = 0;
    return b;
}
static void pr_touch_up(int s) {
    pr_press_note = -1;
    if (pr_view_only) return;
    int x = slot[s].x, y = slot[s].y, tap = !pr_grab_moved;
    if (pr_band) {
        pr_band = 0; pr_changed();
        if (!tap) return;
        if (pr_mode == PRM_DRAW) {   /* Draw: a tap on empty space adds a note */
            double g = pr_grid(), off = pr_off(), t = floor((pr_start + (x - PR_KEYS) / pr_ppb() + off) / g) * g - off;
            pr_add_at(pr_pitch_at_y(y), t, g);
        } else if (!ui_shift_now()) { for (int k = 0; k < pr.n; k++) pr.nt[k].sel = 0; pr_cur = -1; }
        return;
    }
    if (!pr_grab) return;
    int i = pr_grab_note; pr_grab = 0;
    if (!tap || i < 0 || i >= pr.n) { pr_changed(); return; }
    if (pr_mode == PRM_DRAW) { pr_select_only(i); pr_erase(); return; }   /* Draw: a tap removes */
    if (ui_shift_now()) {   /* Shift + tap: the note in or out of the selection (added on the finger's down: it stays) */
        if (!pr_press_added) pr.nt[i].sel = !pr.nt[i].sel;
        pr_press_added = 0;
        pr_cur = pr.nt[i].sel ? i : -1;
        if (pr_cur < 0) for (int k = 0; k < pr.n; k++) if (pr.nt[k].sel) { pr_cur = k; break; }
        pr_changed();
    }
    else pr_select_only(i);
}
#define PR_LEN_MIN 0.25   /* a quarter beat across the screen: room to draw 1/64 notes */
#define PR_ROW_MIN 10
#define PR_ROW_MAX 64
static void pr_pinch(double ratio, int cx) {   /* time zoom around cx */
    double anchor = pr_start + (cx - PR_KEYS) / pr_ppb();
    pr_len /= ratio; if (pr_len < PR_LEN_MIN) pr_len = PR_LEN_MIN; if (pr_len > 512) pr_len = 512;
    pr_start = anchor - (cx - PR_KEYS) / pr_ppb(); pr_changed();
}
static void pr_pinch_rows(double ratio, int cy) {   /* pitch zoom around cy */
    int row = pr_ri(pr_pitch_at_y(cy));
    int r = (int)lround(pr_row * ratio); if (r < PR_ROW_MIN) r = PR_ROW_MIN; if (r > PR_ROW_MAX) r = PR_ROW_MAX;
    if (r == pr_row) return;
    pr_row = r;
    pr_set_top_row(row + (cy - pr_area_y0()) / pr_row);
    pr_changed();
}
