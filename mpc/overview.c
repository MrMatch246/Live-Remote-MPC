/* overview.c: the song model fed by the LiveRemote script, and the Arrangement Overview view.
 * Included by lrmpc.c (shares its drawing primitives). Protocol: docs in live/LiveRemote/__init__.py
 *   structure, between "B <seq>" and "E <seq>": L <song length beats>, T <i> <kind t/g/r/m> <group> <rgb> <mute> <solo>
 *   <arm> <fold> <name>, C <track> <start> <end> <rgb> <midi> <name>, Q <time> <name>
 *   TV <version> (the track list's version), TI <first> <id>... (each track's id, in T order)
 *   transport, every ~100 ms: S <playing> <rec> <overdub> <loop> <loop start> <loop len> <pos> <tempo> <sel echo>
 *   <metronome> <automation arm> <re-enable lit> <sig num> <sig den> ...
 * The selection is the MPC's own: tp.sel is chosen here only (and by SL, an MPC action's result);
 * Live's selected track never moves it, and MPC navigation never moves Live's. The script learns the MPC's track by
 * "sel" and echoes its id in S; while the echo differs, sel goes again. Every command names the track list version
 * of the model it was made from ("@<version> ..."), so the script resolves its track indices to the tracks the MPC
 * showed; when a new structure arrives every track the MPC holds (selection, open clip, carry, ...) is found again by
 * its id (tracks_remapped, ui.c). */
static int pos_pending_on; static double pos_pending, pos_pending_t;   /* a playhead sent to Live, not yet reported */
static int sel_echo = -2;            /* the MPC's track as the script has it (its id, from S) */
static int live_sel_id = -1;         /* Live's own selected track (S): only for the start and "Take Live's track" */
static int sel_init;                 /* the start's selection is taken */
static int follow_live;              /* Settings > Follow Live: one selection with Live's window (single-user mode) */
static int follow_wait_id = -1; static double follow_wait_t;   /* our choice on its way into Live: S may still name the old */
static double sel_sent_t;            /* when sel was last sent */
static int live_link = -1;           /* LK: Ableton Link on in Live (-1: not reported since Live (re)appeared) */
static int sel_want_id = -1, sel_want_scene = -1; static double sel_want_t;   /* SL: select this id once it is known */
static void sel_track(int track);
static void sel_send(void);
static void tracks_remapped(const int *map, int oldn);   /* ui.c: every held track index follows its track */
static void sel_want_try(void);                          /* ui.c: SL's track, once the structure names it */
static void sl_line(char *l);                            /* ui.c */
static void ss_fresh(void);                              /* view_session.c: the scene starts where Live's is */
static void cx_line(char *l);                            /* ui.c */
static void xs_line(const char *l);                      /* ext_host.c: XS, a tool's session */
static void xh_sk_line(const char *l);                   /* ext_host.c: SK, the open Set's key */

#define MAX_TRACKS 256
#define MAX_CLIPS 4096
#define MAX_CUES 64
struct m_track { char kind; int group, fold, mute, solo, arm, id; uint32_t color; char name[48]; };
struct m_clip { int track, midi, looping, muted; double start, end, loop_start, loop_end, start_marker, content_end; uint32_t color; char name[40]; };
struct m_cue { double time; char name[32]; };
static struct song {
    struct m_track t[MAX_TRACKS]; int nt;
    struct m_clip c[MAX_CLIPS]; int nc;
    struct m_cue q[MAX_CUES]; int nq;
    double length;
    int tv;   /* the track list's version (TV): commands name it */
} song, stage;
static int have_structure, model_dirty, structure_new;
static void clip_len_text(double len, char *b, size_t n);
#define OV_LEN_LANE 40   /* the Song's lanes from this height show a clip's length */
/* A clip's region turned by the wheel (Track level: Loop start / end) or a Q-Link (the Clip tab): shown at once, sent
 * to Live as ONE command once the turn rests (as a trim is placed), so the turn is one undo step: Live does not keep
 * a clip's loop and length changes made over several ticks in one step. Until Live's
 * structure has the result, the clip is shown as asked (a structure sent meanwhile would undo the preview). Undo
 * during the turn cancels it: nothing reached Live. */
enum { CP_LOOP, CP_START, CP_END };
#define CP_REST 0.8    /* s without a turn: sent (as a trim is placed) */
#define CP_WAIT 2.0    /* s after sending: Live's answer, else the structure is the truth again */
static struct { int on, sent, kind, track; double start, t; struct m_clip want, orig; char cmd[112]; } cp;
static void live_cmd(const char *fmt, ...);
static void cp_flush(void) {
    if (!cp.on || cp.sent) return;
    live_cmd("%s", cp.cmd);
    cp.sent = 1; cp.t = now_s();
}
static void cp_begin(const struct m_clip *c, int kind) {   /* before a turn changes c */
    if (cp.on && !cp.sent && (cp.kind != kind || cp.track != c->track || fabs(cp.start - c->start) > 1e-3)) cp_flush();
    if (!cp.on || cp.sent) { cp.orig = *c; cp.kind = kind; cp.track = c->track; cp.start = c->start; }
}
static void cp_set(const struct m_clip *c, const char *fmt, ...) {   /* after: what to send for the turn so far */
    va_list ap; va_start(ap, fmt); vsnprintf(cp.cmd, sizeof cp.cmd, fmt, ap); va_end(ap);
    cp.want = *c; cp.on = 1; cp.sent = 0; cp.t = now_s(); model_dirty = 1;
}
static void cp_tick(double t) {
    if (cp.on && !cp.sent && t - cp.t > CP_REST) cp_flush();
    else if (cp.on && cp.sent && t - cp.t > CP_WAIT) cp.on = 0;
}
static int cp_cancel(void) {   /* Undo during the turn: the clip as it was, nothing sent */
    if (!cp.on || cp.sent) return 0;
    for (int k = 0; k < song.nc; k++)
        if (song.c[k].track == cp.track && fabs(song.c[k].start - cp.start) < 1e-3) song.c[k] = cp.orig;
    cp.on = 0; model_dirty = 1;
    return 1;
}
static void cp_apply(struct song *st) {   /* a structure from Live: the turn's clip as asked until Live has it */
    if (!cp.on) return;
    for (int k = 0; k < st->nc; k++) {
        struct m_clip *c = &st->c[k];
        if (c->track != cp.track || fabs(c->start - cp.start) > 1e-3) continue;
        int has = fabs(c->end - cp.want.end) < 1e-3 && fabs(c->loop_start - cp.want.loop_start) < 1e-3 &&
                  fabs(c->loop_end - cp.want.loop_end) < 1e-3 && fabs(c->start_marker - cp.want.start_marker) < 1e-3;
        if (has && cp.sent) { cp.on = 0; return; }
        c->end = cp.want.end; c->loop_start = cp.want.loop_start; c->loop_end = cp.want.loop_end; c->start_marker = cp.want.start_marker;
        return;
    }
}
static struct { int playing, rec, overdub, loop, sel, metro, autoarm, reenable, num, den, follow, punch_in, punch_out, back_arr;
                int rq;   /* Live's Record Quantization (0 Off ... 8 1/32): the MPC's Rec Quantize (rec.c) */
                int can_undo, can_redo;   /* UC: Live has something to undo / redo (until it says: Undo on, Redo off) */
                int armed;   /* SW: Live was asked to start and does not run yet (waiting for Link's bar): Play blinks */
                double loop_start, loop_len, pos, tempo; } tp = {.can_undo = 1, .can_redo = 0};
static double tp_armed_t;   /* the MPC's own Play: armed until the script has answered it */
static double tp_pos_t;     /* when tp.pos arrived (S): the song beat between two S lines is extrapolated from it */
static void pos_moved(void);   /* ui.c: the playhead moved: only what shows it is drawn again */
/* the song beat now: Live's last reported position, run on at the tempo while playing (at most half a second) */
static double song_beat_now(void) {
    if (!tp.playing) return tp.pos;
    double dt = now_s() - tp_pos_t; if (dt < 0) dt = 0; if (dt > 0.5) dt = 0.5;
    return tp.pos + dt * tp.tempo / 60.0;
}
/* TD: the tracks that left the arrangement (ids): Live greys their arrangement, the Song dims their lanes */
#define MAX_DETACHED 64
static int detached_ids[MAX_DETACHED], ndetached;
static int track_detached(int i) {
    if (i < 0 || i >= song.nt || song.t[i].id < 0) return 0;
    for (int k = 0; k < ndetached; k++) if (detached_ids[k] == song.t[i].id) return 1;
    return 0;
}
static void td_line(char *l) {
    int ids[MAX_DETACHED], n = 0; char *p = l + 3;
    if (*p != '-') while (*p && n < MAX_DETACHED) { char *e; long v = strtol(p, &e, 10); if (e == p) break; ids[n++] = (int)v; p = *e == ',' ? e + 1 : e; }
    if (n != ndetached || memcmp(ids, detached_ids, sizeof ids[0] * (size_t)n)) { memcpy(detached_ids, ids, sizeof ids[0] * (size_t)n); ndetached = n; model_dirty = 1; }
}
static int tp_armed_live;   /* the script said SW 1 (else our own Play's armed light ends after a second) */

/* audio clips: file id (peaks from lrhelper) and warp markers (beat -> seconds); MIDI notes of nearby tracks */
#define MAX_AUDIO 512
#define MAX_MARKS 256   /* the script sends the markers around the clip only */
struct m_audio { int track, warping, nm; double start, bt[MAX_MARKS], st[MAX_MARKS]; uint32_t fid; };
static struct m_audio audio[MAX_AUDIO], audio_stage[MAX_AUDIO];
static int naudio, naudio_stage;
#define MAX_NOTES 65536   /* every MIDI clip of the Set (previews) */
struct m_note { int track, pitch; double clip_start; float start, dur; };
static struct m_note notes[MAX_NOTES], notes_stage[MAX_NOTES];
static int nnotes, nnotes_stage;
/* waveform peaks from lrhelper ('P' packets, LR_PEAK_CHUNK bytes each; the clip views' and Simpler's), by file id.
 * UDP may lose a chunk: each wave counts the chunks it still misses, and wave_tick asks lrhelper again for a
 * wave the screen needs and does not have whole. */
#define MAX_WAVES 512
static struct m_wave { uint32_t id, n, missing; uint8_t *peaks, *have; double last_rx; } waves[MAX_WAVES];
static int nwaves;

static void wave_packet(const uint8_t *b, int n) {   /* 'P' id total offset bytes */
    if (n < 13) return;
    uint32_t id, total, off; memcpy(&id, b + 1, 4); memcpy(&total, b + 5, 4); memcpy(&off, b + 9, 4);
    if (total == 0 || total > 4000000 || off >= total) return;
    int w = -1;
    for (int i = 0; i < nwaves; i++) if (waves[i].id == id) w = i;
    if (w >= 0 && waves[w].n != total) {   /* the file changed under the same name: start again */
        free(waves[w].peaks); free(waves[w].have); waves[w].peaks = waves[w].have = NULL;
    }
    if (w < 0 || !waves[w].peaks) {
        if (w < 0) { if (nwaves == MAX_WAVES) return; w = nwaves++; }
        uint32_t nch = (total + LR_PEAK_CHUNK - 1) / LR_PEAK_CHUNK;
        waves[w].id = id; waves[w].n = total; waves[w].missing = nch;
        waves[w].peaks = calloc(total, 1); waves[w].have = calloc(nch, 1);
        if (!waves[w].peaks || !waves[w].have) { free(waves[w].peaks); free(waves[w].have); waves[w] = waves[--nwaves]; return; }
    }
    struct m_wave *wv = &waves[w];
    uint32_t len = (uint32_t)(n - 13); if (off + len > wv->n) len = wv->n - off;
    memcpy(wv->peaks + off, b + 13, len);
    uint32_t ch = off / LR_PEAK_CHUNK;
    if (!wv->have[ch]) { wv->have[ch] = 1; wv->missing--; }
    wv->last_rx = now_s();
    model_dirty = 1;
}
static const struct m_wave *wave_find(uint32_t id) {   /* the peaks of a file id, whole or in part (NULL: none yet) */
    for (int k = 0; k < nwaves; k++) if (waves[k].id == id && waves[k].peaks) return &waves[k];
    return NULL;
}
static void wave_want_send(uint32_t id);   /* lrmpc.c: LR_WAVE_WANT to lrhelper */
/* the waves the last full draw showed (the clip views, Simpler's): wave_tick asks lrhelper again for those it does not
 * have whole. ui_draw starts a new generation. */
static unsigned wave_gen = 1;
static struct { uint32_t id; unsigned gen; double asked; } wshown[64];
static void wave_shown(uint32_t id) {
    if (!id) return;
    int k0 = 0;
    for (int k = 0; k < 64; k++) {
        if (wshown[k].id == id) { wshown[k].gen = wave_gen; return; }
        if (wshown[k].gen < wshown[k0].gen) k0 = k;
    }
    wshown[k0].id = id; wshown[k0].gen = wave_gen; wshown[k0].asked = -1e9;
}
/* a wave on screen that is missing or incomplete, and nothing of it came for a second: asked for again, at most every
 * 3 s (a file lrhelper has not read yet is asked for until it has: it ignores ids it does not know) */
static void wave_tick(double t) {
    for (int k = 0; k < 64; k++) {
        if (!wshown[k].id || wshown[k].gen + 1 < wave_gen || t - wshown[k].asked < 3) continue;
        int w = -1;
        for (int i = 0; i < nwaves; i++) if (waves[i].id == wshown[k].id) w = i;
        if (w >= 0 && waves[w].peaks && (!waves[w].missing || t - waves[w].last_rx < 1)) continue;
        wshown[k].asked = t; wave_want_send(wshown[k].id);
    }
}
static double last_state;
static int qlink_touched;   /* bitmask, maintained by the panel code */

/* automation: autom.c (included after this file) keeps every track's automated parameters, their saved curves and
 * what Live played (the series here: observed points, at most SERIES_PTS per parameter) */
#define MAX_PARAMS 4096
#define MAX_SERIES 256
#define SERIES_PTS 1024
static struct m_series { int track, pid, n; double last_t, used; float t[SERIES_PTS], v[SERIES_PTS]; } *series;
static int nseries;
static struct m_series *series_get(int track, int pid, int create) {
    if (!series) { series = calloc(MAX_SERIES, sizeof *series); if (!series) return NULL; }
    for (int i = 0; i < nseries; i++) if (series[i].track == track && series[i].pid == pid) return &series[i];
    if (!create) return NULL;
    int k = nseries < MAX_SERIES ? nseries++ : 0;
    if (nseries == MAX_SERIES) for (int i = 1; i < MAX_SERIES; i++) if (series[i].used < series[k].used) k = i;   /* recycle the oldest */
    memset(&series[k], 0, sizeof series[k]);
    series[k].track = track; series[k].pid = pid; series[k].last_t = -1;
    return &series[k];
}
/* a new observation replaces what an earlier pass recorded over the same stretch */
static void series_add(struct m_series *se, double t, float v) {
    double from = t - 0.05;
    if (se->last_t >= 0 && t > se->last_t && t - se->last_t < 4) from = se->last_t + 1e-4;
    int w = 0, ins = -1;
    for (int i = 0; i < se->n; i++) {
        if (se->t[i] >= from && se->t[i] <= t + 0.05) continue;   /* overwritten */
        if (ins < 0 && se->t[i] > t) ins = w;
        se->t[w] = se->t[i]; se->v[w] = se->v[i]; w++;
    }
    se->n = w;
    if (ins < 0) ins = w;
    if (se->n == SERIES_PTS) { if (ins == 0) return; memmove(se->t, se->t + 1, (SERIES_PTS - 1) * sizeof(float)); memmove(se->v, se->v + 1, (SERIES_PTS - 1) * sizeof(float)); se->n--; ins--; }
    memmove(se->t + ins + 1, se->t + ins, (size_t)(se->n - ins) * sizeof(float));
    memmove(se->v + ins + 1, se->v + ins, (size_t)(se->n - ins) * sizeof(float));
    se->t[ins] = (float)t; se->v[ins] = v; se->n++;
    se->last_t = t; se->used = now_s();
}
/* autom.c */
static void am_list_line(char *l);
static void am_ap_line(char *l);
static void am_vh_line(char *l);
static void am_vc_line(char *l);
static void am_rz_line(char *l);
static int am_value_set(int track, int pid, float v);
static int am_point_matters(int track, int pid, double t, float v);
static int am_mode;
struct am_shown { int pid, state; uint32_t hash; const char *name; };
static struct am_shown am_shown_of(int track);
static void am_draw_lane(int track, struct am_shown s, int x, int y, int w, int h, double t0, double t1, int thick);
static const char *am_param_name(const char *dev_name);
static void am_mark(int cx, int cy, int state, int r);
static float am_value(int track, int pid);
static int am_shows(int track, struct am_shown s);
static void am_lane_label(struct am_shown s, int x, int y, int h);
static void blend_fill(int x0, int y0, int w, int h, uint32_t c, int a);
enum { MAIN_OVERVIEW, MAIN_TRACK };
static int main_sub = MAIN_OVERVIEW;   /* the Song view's level: the overview or one track (Track level) */
static const struct viewdef vw_song;
static void value_line(char *l) {
    int tr, pid, f, g; double t; float v;
    if (l[1] == 'H') { am_vh_line(l); return; }   /* VH / VC: a saved curve (autom.c) */
    if (l[1] == 'C') { am_vc_line(l); return; }
    if (l[1] == 'N') {   /* VN <track> <pid>:<value> ...: current values */
        if (sscanf(l + 3, "%d %n", &tr, &f) < 1) return;
        char *q = l + 3 + f; int changed = 0;
        while (sscanf(q, "%d:%f%n", &pid, &v, &g) == 2) { if (am_value_set(tr, pid, (float)fin(v))) changed = 1; q += g; }
        if (changed && am_mode) model_dirty = 1;   /* a value the lanes draw (not one an automation plays) */
        return;
    }
    /* V <track> <pid> <time>:<value> ...: what Live played. A hand's own turns are no automation, unless Live records
     * them (a take or a pass with Automation Arm): then they are what Live wrote */
    if (sscanf(l + 2, "%d %d %n", &tr, &pid, &f) < 2) return;
    if (qlink_touched && !(tp.rec && tp.autoarm)) return;
    struct m_series *se = series_get(tr, pid, 1);
    if (!se) return;
    char *q = l + 2 + f; int matters = 0;
    while (sscanf(q, "%lf:%f%n", &t, &v, &g) == 2) { series_add(se, fin(t), (float)fin(v)); matters |= am_point_matters(tr, pid, t, v); q += g; }
    if (am_mode && matters) model_dirty = 1;   /* only the Automation Mode draws them, where they differ from the save */
}

static int ov_cursor = -1;
static void loop_toggle(void);
struct m_clip;
static struct m_clip *ta_selected_clip(void);
static void clip_loop_toggle(void);
static void es_commit(void);
static int vis_index_of(int track);
static void pr_line(char *l);
static void io_line(char *l);
static void g3_line(char *l);   /* the Tempo page, Live's dialogs: dialog.c */
static void br_line(char *l);   /* the browser: view_browser.c */
static void mx_line(char *l);   /* the mixer: view_mixer.c */
static void uq_line(char *l);   /* the user Q-Links: view_user.c */
/* two structures the same, as the MPC draws them (tracks, clips, locators, length) */
static int song_same(const struct song *a, const struct song *b) {
    if (a->nt != b->nt || a->nc != b->nc || a->nq != b->nq || a->length != b->length) return 0;
    for (int i = 0; i < a->nt; i++) if (memcmp(&a->t[i], &b->t[i], sizeof a->t[i])) return 0;
    for (int i = 0; i < a->nc; i++) if (memcmp(&a->c[i], &b->c[i], sizeof a->c[i])) return 0;
    for (int i = 0; i < a->nq; i++) if (memcmp(&a->q[i], &b->q[i], sizeof a->q[i])) return 0;
    return 1;
}
static void pd_line_same(char *l);   /* lrmpc.c: PD / IT .. lines that change nothing draw nothing */
static void io_line_same(char *l);
/* Follow (Live's song.view.follow_song; the status bar's button beside Stop): while Live plays, the Song
 * (zoomed in) and Track level turn their page with the playhead, as Live's window does; a scroll by hand pauses it
 * (as in Live) until the transport starts again, Follow is switched on again or the playhead is set */
static int follow_paused;
static int follow_page(void);
static void state_line(char *l) {
    int i, a, b, c, d, e, f, g; char k; unsigned col; double x, y;
    switch (l[0]) {
    case 'B':
        if (l[1] == 'R') { br_line(l); break; }   /* BR..: the browser */
        stage.nt = stage.nc = stage.nq = 0; stage.length = 0; stage.tv = 0; naudio_stage = 0;
        for (int t = 0; t < MAX_TRACKS; t++) stage.t[t].id = -1;
        break;
    case 'E':
        /* group links that leave the list, point at themselves or run in a circle (lines of two structure sends
         * mixed after a lost packet) are dropped: every walk up the groups must end */
        { int n = 0;   /* clips of tracks that are not in this structure (lines of two sends mixed) */
          for (int ci = 0; ci < stage.nc; ci++) if (stage.c[ci].track >= 0 && stage.c[ci].track < stage.nt) stage.c[n++] = stage.c[ci];
          stage.nc = n;
          n = 0;
          for (int ai = 0; ai < naudio_stage; ai++) if (audio_stage[ai].track >= 0 && audio_stage[ai].track < stage.nt) audio_stage[n++] = audio_stage[ai];
          naudio_stage = n; }
        for (int t = 0; t < stage.nt; t++) {
            int g = stage.t[t].group, steps = 0;
            if (g >= stage.nt || g == t) { stage.t[t].group = -1; continue; }
            while (g >= 0 && g < stage.nt && steps < stage.nt) { g = stage.t[g].group; steps++; }
            if (steps >= stage.nt || g >= stage.nt) stage.t[t].group = -1;
        }
        {   /* every track the MPC holds follows its track by id (inserted / deleted / moved in Live) */
            static int map[MAX_TRACKS];
            int oldn = song.nt, ided = have_structure && stage.nt && stage.t[0].id >= 0 && oldn && song.t[0].id >= 0;
            for (int o = 0; o < oldn; o++) {
                map[o] = ided ? -1 : o < stage.nt ? o : -1;   /* no ids (an older script): by position */
                if (ided) for (int n = 0; n < stage.nt; n++) if (stage.t[n].id == song.t[o].id) { map[o] = n; break; }
            }
            int fresh = ided;   /* no track of the old list is left: another Set (the script restarts with it) */
            for (int o = 0; o < oldn && fresh; o++) if (map[o] >= 0) fresh = 0;
            cp_apply(&stage);
            /* the script resends its structure every few seconds: the same one again changes nothing on screen */
            int same = have_structure && song_same(&song, &stage) && naudio == naudio_stage &&
                       !memcmp(audio, audio_stage, sizeof(audio[0]) * (size_t)naudio_stage);
            if (same) { song.tv = stage.tv; sel_want_try(); break; }
            song = stage; have_structure = 1; model_dirty = 1; structure_new = 1;
            if (fresh) { sel_init = 0; ss_fresh(); }   /* start again: where Live is */
            else if (oldn) tracks_remapped(map, oldn);
            sel_want_try();   /* an SL waiting for its track */
        }
        memcpy(audio, audio_stage, sizeof(audio[0]) * (size_t)naudio_stage); naudio = naudio_stage;
        break;
    case 'A':
        if (l[1] == 'P') { am_ap_line(l); break; }   /* the parameter touched last on a track (autom.c) */
        if (l[1] == 'R') { ar_line(l); break; }   /* the MPC's arm, and what Live's Exclusive Arm disarmed (ui.c) */
        if (naudio_stage < MAX_AUDIO) {
            struct m_audio *a2 = &audio_stage[naudio_stage]; unsigned fid; int warp;
            if (sscanf(l + 2, "%d %lf %x %d %n", &a2->track, &a2->start, &fid, &warp, &f) >= 4) {
                a2->fid = fid; a2->warping = warp; a2->nm = 0; a2->start = fin(a2->start);
                char *q = l + 2 + f;
                while (a2->nm < MAX_MARKS && sscanf(q, "%lf:%lf%n", &a2->bt[a2->nm], &a2->st[a2->nm], &g) == 2) {
                    a2->bt[a2->nm] = fin(a2->bt[a2->nm]); a2->st[a2->nm] = fin(a2->st[a2->nm]); a2->nm++; q += g;
                }
                naudio_stage++;
            }
        }
        break;
    case 'N':
        if (l[1] == 'B') nnotes_stage = 0;
        else if (l[1] == 'E') {   /* the same notes again (resent every few seconds): nothing to draw */
            if (nnotes == nnotes_stage && !memcmp(notes, notes_stage, sizeof(notes[0]) * (size_t)nnotes_stage)) break;
            memcpy(notes, notes_stage, sizeof(notes[0]) * (size_t)nnotes_stage); nnotes = nnotes_stage; model_dirty = 1;
        }
        else {
            double cs; int tr;
            if (sscanf(l + 2, "%d %lf %n", &tr, &cs, &f) >= 2) {
                char *q = l + 2 + f; int pitch; float ns, nd;
                cs = fin(cs);
                while (nnotes_stage < MAX_NOTES && sscanf(q, "%d %f %f%n", &pitch, &ns, &nd, &g) == 3) {
                    if (pitch >= 0 && pitch <= 127) notes_stage[nnotes_stage++] = (struct m_note){tr, pitch, cs, (float)fin(ns), (float)fin(nd)};
                    q += g;
                }
            }
        }
        break;
    case 'L': if (l[1] == 'K') { live_link = atoi(l + 3) != 0; break; }   /* LK <0|1>: Live's Link switch */
              sscanf(l + 2, "%lf", &stage.length); stage.length = fin(stage.length); if (stage.length < 0) stage.length = 0; break;
    case 'P': if (l[1] == 'R') pr_line(l); else if (l[1] == 'D') pd_line_same(l); else am_list_line(l); break;
    case 'X': if (l[1] == 'S') xs_line(l); else x_line(l); break;   /* XS: a tool's session (ext_host.c) */
    case 'U':   /* UN <undo|redo> <what changed>: Undo says what it undid; UC <can undo> <can redo> */
        if (l[1] == 'N' && l[2] == ' ') {
            char op[8] = "", what[160] = ""; int k = 0;
            if (sscanf(l + 3, "%7s %n", op, &k) >= 1) {
                const char *name = !strcmp(op, "redo") ? "Redo" : "Undo", *w = l + 3 + k;
                if (!strncmp(w, "nothing", 7)) snprintf(what, sizeof what, "Nothing to %s", op);   /* "nothing to undo" */
                else if (w[0] == '(') snprintf(what, sizeof what, "%s %s", name, w);              /* "Undo (in Live)" */
                else snprintf(what, sizeof what, "%s: %s", name, w);
                toast(what);
            }
        } else if (l[1] == 'Q') uq_line(l);   /* UQ / UQT: the user Q-Links */
        else if (l[1] == 'C' && l[2] == ' ') {
            int u = 1, r = 1;
            if (sscanf(l + 3, "%d %d", &u, &r) == 2 && (u != tp.can_undo || r != tp.can_redo)) { tp.can_undo = u; tp.can_redo = r; model_dirty = 1; }
        }
        break;
    case 'R': if (l[1] == 'T' || l[1] == 'X') rt_line(l); else if (l[1] == 'A') ra_line(l); else if (l[1] == 'Z') am_rz_line(l); break;   /* RT / RX / RA: rec.c; RZ: autom.c */
    case 'M': if (l[1] == 'T' || l[1] == 'L') mx_line(l); break;
    case 'I': if (l[1] == 'O' || l[1] == 'T' || l[1] == 'C') io_line_same(l); break;
    case 'O': if (l[1] == 'T' || l[1] == 'C') io_line_same(l); break;
    case 'V': value_line(l); break;
    case 'G':   /* GH GN GC GK: the Session grid (view_session.c); GS GV GD GB: Live's scales, versions, dialogs (dialog.c) */
        if (l[1] == 'H' || l[1] == 'N' || l[1] == 'C' || l[1] == 'K' || l[1] == 'P') session_line(l); else g3_line(l);
        break;
    case 'T':
        if (l[1] == 'A') break;   /* TA <index>: superseded by SL <id> (a new track found by id, not position) */
        if (l[1] == 'D') { td_line(l); break; }   /* TD: tracks out of the arrangement */
        if (l[1] == 'V') { stage.tv = atoi(l + 3); break; }   /* TV: the track list's version */
        if (l[1] == 'I') {   /* TI <first> <id>...: the tracks' ids */
            char *q = l + 3, *e; long first = strtol(q, &e, 10);
            if (e == q || first < 0) break;
            for (long t = first; t < MAX_TRACKS; t++) { q = e; long v = strtol(q, &e, 10); if (e == q) break; stage.t[t].id = (int)v; }
            break;
        }
        if (stage.nt < MAX_TRACKS && sscanf(l + 2, "%d %c %d %x %d %d %d %d %n", &i, &k, &a, &col, &b, &c, &d, &e, &f) >= 8) {
            struct m_track *t = &stage.t[stage.nt++];
            int keep_id = t->id;   /* TI may come before or after the T lines */
            t->kind = k; t->group = a < -1 ? -1 : a; t->color = col & 0xFFFFFF; t->mute = b; t->solo = c; t->arm = d; t->fold = e;
            t->id = keep_id;
            snprintf(t->name, sizeof t->name, "%s", l + 2 + f);
        }
        break;
    case 'C':
        if (l[1] == 'X') { cx_line(l); break; }   /* CX: a command Live did not do */
        { double ls = 0, le = 0, sm = 0, ce = -1; int mu = 0;
        if (stage.nc < MAX_CLIPS && sscanf(l + 2, "%d %lf %lf %x %d %d %lf %lf %lf %lf %d %n", &i, &x, &y, &col, &g, &a, &ls, &le, &sm, &ce, &mu, &f) >= 11) {
            struct m_clip *cl = &stage.c[stage.nc++];
            cl->track = i; cl->start = fin(x); cl->end = fin(y); cl->color = col & 0xFFFFFF; cl->midi = !!g; cl->muted = !!mu;
            cl->looping = !!a; cl->loop_start = fin(ls); cl->loop_end = fin(le); cl->start_marker = fin(sm); cl->content_end = fin(ce);
            if (cl->end < cl->start) cl->end = cl->start;
            snprintf(cl->name, sizeof cl->name, "%s", strcmp(l + 2 + f, "-") ? l + 2 + f : "");
        } }
        break;
    case 'Q':
        if (stage.nq < MAX_CUES && sscanf(l + 2, "%lf %n", &x, &f) >= 1) {
            stage.q[stage.nq].time = fin(x); snprintf(stage.q[stage.nq].name, sizeof stage.q[0].name, "%s", l + 2 + f); stage.nq++;
        }
        break;
    case 'S': {
        if (l[1] == 'C') { pr_scale_line(l); break; }   /* SC: the Set's scale */
        if (l[1] == 'K') { xh_sk_line(l); break; }   /* SK: the open Set's key, for the extensions' state (ext_host.c) */
        if (l[1] == 'D') { toast(l[3] == '1' ? "Clips copied after the selection (no automation)" : "Not empty after the selection"); break; }   /* SD: section_dup's answer */
        if (l[1] == 'L') { sl_line(l); break; }   /* SL: an MPC action's result is selected (ui.c) */
        if (l[1] == 'W') {   /* SW <0|1>: Live's start waits (Link's bar); a moment for the script to answer our Play */
            int a = l[3] == '1' && !tp.playing;
            if (!a && !tp.playing && now_s() - tp_armed_t < 0.4) break;
            tp_armed_live = a;
            if (a != tp.armed) { tp.armed = a; model_dirty = 1; }
            break;
        }
        int p0 = tp.playing, f0 = tp.follow, echo = sel_echo, live_id = -1; double pos0 = tp.pos;
        int rq = -1;
        /* what the transport shows besides the position (the status bar, the loop brace, the grid, an unwarped clip's
         * length at the tempo): a change draws the frame; the position alone only what shows it (pos_moved) */
        struct { int rec, overdub, loop, metro, autoarm, reenable, num, den, follow, pin, pout, back; double ls, ll, tempo; } tf0 =
            {tp.rec, tp.overdub, tp.loop, tp.metro, tp.autoarm, tp.reenable, tp.num, tp.den, tp.follow, tp.punch_in, tp.punch_out,
             tp.back_arr, tp.loop_start, tp.loop_len, tp.tempo}, tf1;
        sscanf(l + 2, "%d %d %d %d %lf %lf %lf %lf %d %d %d %d %d %d %d %d %d %d %d %d", &tp.playing, &tp.rec, &tp.overdub, &tp.loop,
               &tp.loop_start, &tp.loop_len, &tp.pos, &tp.tempo, &echo, &tp.metro, &tp.autoarm, &tp.reenable,
               &tp.num, &tp.den, &tp.follow, &tp.punch_in, &tp.punch_out, &tp.back_arr, &live_id, &rq);
        if (rq >= 0 && rq <= 8) { tp.rq = rq; rec_rq_seen(); }
        tp.playing = !!tp.playing; tp.rec = !!tp.rec; tp.overdub = !!tp.overdub; tp.loop = !!tp.loop; tp.metro = !!tp.metro;
        tp.autoarm = !!tp.autoarm; tp.reenable = !!tp.reenable; tp.follow = !!tp.follow; tp.punch_in = !!tp.punch_in;
        tp.punch_out = !!tp.punch_out; tp.back_arr = !!tp.back_arr;
        tp.loop_start = fin(tp.loop_start); tp.loop_len = fin(tp.loop_len); if (tp.loop_len < 0) tp.loop_len = 0;
        tp.pos = fin(tp.pos); tp_pos_t = now_s();
        if (pos_pending_on) {   /* until Live reports the playhead we set (or runs on from it), show it */
            double d = tp.pos - pos_pending;
            if ((tp.playing ? d > -1e-3 && d < 2 : fabs(d) < 1e-3) || now_s() - pos_pending_t > 0.6) pos_pending_on = 0;
            else tp.pos = pos_pending;
        }
        tp.tempo = isfinite(tp.tempo) ? (tp.tempo < 1 ? 1 : tp.tempo > 999 ? 999 : tp.tempo) : 120;
        tp.num = bnd(tp.num, 1, 99); tp.den = bnd(tp.den, 1, 64);
        sel_echo = echo;   /* only an echo: Live's own selection is someone else's */
        live_sel_id = live_id;
        if (!sel_init && have_structure) {   /* the start: where the script had the MPC (a restarted lrmpc), else Live's */
            for (int n = 0; n < song.nt; n++) if (song.t[n].id >= 0 && song.t[n].id == (echo >= 0 ? echo : live_id)) {
                tp.sel = n; int v = vis_index_of(n); if (v >= 0) ov_cursor = v; model_dirty = 1;
            }
            sel_init = 1;
        } else if (follow_live && live_id >= 0 && have_structure) {   /* Follow Live: Live's selected track, by id */
            if (follow_wait_id >= 0 && (live_id == follow_wait_id || now_s() - follow_wait_t > 1.0)) follow_wait_id = -1;
            if (follow_wait_id < 0 && sel_want_id < 0 && (tp.sel < 0 || tp.sel >= song.nt || song.t[tp.sel].id != live_id))
                for (int n = 0; n < song.nt; n++) if (song.t[n].id == live_id) {
                    tp.sel = n; int v = vis_index_of(n); if (v >= 0) ov_cursor = v; model_dirty = 1; sel_send(); break;
                }
        }
        if (tp.playing) tp.armed = 0;   /* Live runs */
        tf1 = tf0; tf1.rec = tp.rec; tf1.overdub = tp.overdub; tf1.loop = tp.loop; tf1.metro = tp.metro; tf1.autoarm = tp.autoarm;
        tf1.reenable = tp.reenable; tf1.num = tp.num; tf1.den = tp.den; tf1.follow = tp.follow; tf1.pin = tp.punch_in;
        tf1.pout = tp.punch_out; tf1.back = tp.back_arr; tf1.ls = tp.loop_start; tf1.ll = tp.loop_len; tf1.tempo = tp.tempo;
        if ((!p0 && tp.playing) || (!f0 && tp.follow)) follow_paused = 0;   /* Follow takes the view again (Live's way) */
        if (follow_page() || p0 != tp.playing || memcmp(&tf0, &tf1, sizeof tf0)) model_dirty = 1;   /* a page turned */
        else if (pos0 != tp.pos) pos_moved();   /* only what shows the playhead (ui.c) */
        break;
    }
    }
}

static void state_packet(char *buf, int n) {
    if (n < 2 || buf[0] != 'L') return;
    buf[n] = 0;
    char *p = buf + 1;
    while (p && *p) {
        char *nl = strchr(p, '\n'); if (nl) *nl = 0;
        snprintf((char *)lr_line, sizeof lr_line, "%.100s", p);   /* for the watchdog's log */
        int was = model_dirty;
        state_line(p);
        if (!was && model_dirty) perf_dirty(p);   /* which lines cost full redraws (the perf test hook) */
        p = nl ? nl + 1 : NULL;
    }
}

/* ---- live commands (to the LiveRemote script on the Mac) ---- */
static int sock_cmd = -1;
static int song_stale(void);
static void live_cmd(const char *fmt, ...) {
    if (!mac_known) return;
    if (song_stale()) return;   /* Live not answering: dropped, never queued */
    char b[1400]; b[0] = LR_COMMAND;   /* via lrhelper, which relays it to the script on localhost */
    int n = song.tv > 0 ? snprintf(b + 1, sizeof b - 1, "@%d ", song.tv) : 0;   /* the track list its indices are from */
    va_list ap; va_start(ap, fmt); n += vsnprintf(b + 1 + n, sizeof b - 1 - (size_t)n, fmt, ap); va_end(ap);
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
#ifdef LR_HOST
    host_out("cmd", "%s", b + 1); return;
#endif
    struct sockaddr_in to = mac; to.sin_port = htons(LR_PORT_BRIDGE);
    if (sock_cmd < 0) sock_cmd = socket(AF_INET, SOCK_DGRAM, 0);
    sendto(sock_cmd, b, (size_t)n + 1, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
}

/* the MPC's selection: chosen here, told to the script (sel), never to Live's own selection */
static void sel_send(void) {   /* "sel <track> <follow>": follow 1 selects it in Live too */
    if (tp.sel >= 0 && tp.sel < song.nt) { live_cmd("sel %d %d", tp.sel, follow_live); sel_sent_t = now_s(); }
}
static void follow_set(int on) {
    follow_live = !!on; follow_wait_id = -1;
    if (on && tp.sel >= 0 && tp.sel < song.nt) { follow_wait_id = song.t[tp.sel].id; follow_wait_t = now_s(); }   /* Live takes ours first */
    sel_send();
}
static void sel_track(int track) {
    if (track < 0 || track >= song.nt) return;
    sel_want_id = -1;   /* the person's choice wins over an action's result still on its way */
    sel_init = 1;       /* ... and over the start's */
    if (track != tp.sel) { tp.sel = track; model_dirty = 1; }
    if (follow_live) { follow_wait_id = song.t[track].id; follow_wait_t = now_s(); }
    int v = vis_index_of(track); if (v >= 0) ov_cursor = v;
    sel_send();
}
static void sel_tick(double t) {   /* the script has the MPC's track (UDP may lose a sel): again while the echo differs */
    if (!have_structure || !sel_init || tp.sel < 0 || tp.sel >= song.nt || song.t[tp.sel].id < 0) return;   /* the start first */
    int want = sel_want_id >= 0 && t - sel_want_t < 5 ? sel_want_id : song.t[tp.sel].id;
    if (sel_echo != want && t - sel_sent_t > 0.4 && sel_want_id < 0) sel_send();
}

/* ---- Arrangement Overview ---- */
#define OV_Y LOWER_Y
#define OV_H (STATUS_Y - LOWER_Y)
#define OV_NAMES 200
#define OV_RULER 24
static int ov_vis[MAX_TRACKS], ov_nvis, ov_scroll, ov_follow_cursor = 1;
static int ov_ctx_clip = -1;   /* the clip the long-press popup is about (outlined) */   /* scroll follows the wheel until a drag */
/* lane height: fitted to the screen (within limits) until a pinch sets it */
#define OV_LANE_MIN 22
#define OV_LANE_FIT_MAX 72
#define OV_LANE_MAX 140
static double ov_lane_user;   /* 0: fitted */
static double ov_start, ov_len;   /* visible time; ov_len 0: the whole song */
static double ov_song_len(void) {
    double beats = song.length > 16 ? song.length : 16;
    if (tp.loop && tp.loop_start + tp.loop_len > beats) beats = tp.loop_start + tp.loop_len;
    return beats;
}
static double ov_vlen(void) { return ov_len > 0 ? ov_len : ov_song_len(); }
static double ov_vstart(void) { return ov_len > 0 ? ov_start : 0; }
static double ov_ppb(void) { return (SW - OV_NAMES - 8) / ov_vlen(); }
static int ov_x(double beat) { return OV_NAMES + (int)((beat - ov_vstart()) * ov_ppb()); }
static double ov_beat_at(int x) { return ov_vstart() + (x - OV_NAMES) / ov_ppb(); }
static int ov_lane(void) {
    if (ov_lane_user > 0) return (int)ov_lane_user;
    int area = OV_H - OV_RULER - 4, lane = ov_nvis ? area / ov_nvis : area;
    return lane > OV_LANE_FIT_MAX ? OV_LANE_FIT_MAX : lane < OV_LANE_MIN ? OV_LANE_MIN : lane;
}
static double content_shift;
static void draw_clip_content(const struct m_clip *c, int x0, int x1, int y, int h, double ppb);
static uint32_t content_ink;   /* 0: dark marks on the clip colour (Overview, Track view); else this colour */
static double ta_start;
static const uint32_t ACCENT = 0xFFB13B;

static int hidden_by_fold(int i) {
    int d = 0;   /* bounded: group links come over UDP and are checked on arrival, but never trust a chain */
    for (int g = song.t[i].group; g >= 0 && g < song.nt && d < 16; g = song.t[g].group, d++) if (song.t[g].fold) return 1;
    return 0;
}
static void ov_build(void) {
    int cur_track = tp.sel;   /* the cursor sits on the selection (indices are the new structure's: remapped) */
    ov_nvis = 0;
    for (int i = 0; i < song.nt; i++) if (!hidden_by_fold(i)) ov_vis[ov_nvis++] = i;
    ov_cursor = 0;
    for (int v = 0; v < ov_nvis; v++) if (ov_vis[v] == cur_track) ov_cursor = v;
}
static uint32_t shade(uint32_t c, int pct) {
    return (((c >> 16 & 255) * pct / 100) << 16) | (((c >> 8 & 255) * pct / 100) << 8) | ((c & 255) * pct / 100);
}
static int depth_of(int i) { int d = 0; for (int g = song.t[i].group; g >= 0 && g < song.nt && d < 8; g = song.t[g].group) d++; return d; }

static void ov_draw_carry(int y_top, int lane);   /* a carried clip on the Song level (below) */
static void draw_overview(int focused) {
    lr_stage = "draw overview";
    fill(0, OV_Y, SW, OV_H, 0x1E1E1E);
    if (!have_structure) return;
    double ppb = ov_ppb(), vs = ov_vstart(), ve = vs + ov_vlen();
    int tx = OV_NAMES;
    /* ruler: bars, loop brace, locators */
    fill(0, OV_Y, SW, OV_RULER, 0x161616);
    clip_set(tx, OV_Y, SW, OV_Y + OV_H);
    int step = 1; while (ppb * 4 * step < 48 && step < 65536) step *= 2;   /* bounded: a broken zoom must not hang */
    for (int bar = (int)floor(vs / 4) / step * step; bar * 4 < ve; bar += step) {
        int x = ov_x(bar * 4.0);
        char s[12]; snprintf(s, sizeof s, "%d", bar + 1);
        fill(x, OV_Y + OV_RULER - 6, 1, 6, 0x5A5A5A);
        text(&font_small, x + 3, OV_Y + 1, s, 0x8A8A8A);
    }
    if (tp.loop) fill(ov_x(tp.loop_start), OV_Y + 2, (int)(tp.loop_len * ppb), 5, 0x9A9A9A);
    for (int q = 0; q < song.nq; q++) fill(ov_x(song.q[q].time), OV_Y + 8, 2, OV_RULER - 8, 0xFFCC66);
    clip_reset();
    /* lanes */
    int area = OV_H - OV_RULER - 4, lane = ov_lane();
    int fit = area / lane; if (fit < 1) fit = 1;
    if (ov_follow_cursor) {
        if (ov_cursor < ov_scroll) ov_scroll = ov_cursor;
        if (ov_cursor >= ov_scroll + fit) ov_scroll = ov_cursor - fit + 1;
    }
    if (ov_scroll > ov_nvis - fit) ov_scroll = ov_nvis - fit;
    if (ov_scroll < 0) ov_scroll = 0;
    int y = OV_Y + OV_RULER + 2;
    for (int v = ov_scroll; v < ov_nvis && v < ov_scroll + fit + 1; v++, y += lane) {
        int i = ov_vis[v]; struct m_track *t = &song.t[i];
        int sel = i == tp.sel, cur = v == ov_cursor && focused;
        uint32_t bg = sel ? 0x3A3A3A : (v & 1) ? 0x262626 : 0x2A2A2A;
        if (t->kind == 'r' || t->kind == 'm') bg = sel ? 0x3A3A3A : 0x202020;
        clip_set(0, OV_Y + OV_RULER, SW, OV_Y + OV_H);
        fill(0, y, SW, lane - 1, bg);
        int ind = depth_of(i) * 14, nx = 16 + ind;
        if (t->kind == 'g') {   /* groups as on Push: III in the group's colour */
            draw_icon(ICON_GROUP, 6 + ind, y + (lane - 18) / 2, 18, t->fold ? shade(t->color, 70) : t->color);
            nx = 30 + ind;
        } else fill(6 + ind, y + 3, 5, lane - 7, t->color);
        /* Automation Mode: a track with automation draws its envelope over its own row, as Live's lane in
         * the track's main lane: the clips stay under it with their colour strip, their bodies dimmed as in Live; a
         * track without automation stays as it is */
        struct am_shown as = am_mode ? am_shown_of(i) : (struct am_shown){-1, 0, 0, ""};
        int auto_on = am_mode && am_shows(i, as);
        /* clips (a folded group shows its children's clips) */
        clip_set(tx, OV_Y + OV_RULER, SW, OV_Y + OV_H);
        for (int k = 0; k < song.nc; k++) {
            struct m_clip *c = &song.c[k];
            if (c->end < vs || c->start > ve) continue;
            int owner = c->track;
            if (owner != i) {
                if (!(t->kind == 'g' && t->fold)) continue;
                int g = song.t[owner].group, d = 0; while (g >= 0 && g < song.nt && g != i && d++ < 16) g = song.t[g].group;
                if (g != i) continue;
            }
            int x0 = ov_x(c->start), x1 = ov_x(c->end);
            if (x1 - x0 < 2) x1 = x0 + 2;
            uint32_t cc = c->muted ? 0x5A5A5A : c->color;
            if (track_detached(owner)) cc = blend(cc, 0x5E5E5E, 200);   /* out of the arrangement: greyed, as Live */
            fill(x0, y + 2, x1 - x0, lane - 5, shade(cc, auto_on ? 36 : 70));
            fill(x0, y + 2, x1 - x0, 2, cc);
            if (lane >= 26 && x1 - x0 >= 6 && !c->muted) {   /* notes / waveform: which clip is drums, which the arpeggio */
                double keep = ta_start; ta_start = vs - tx / ppb;   /* draw_clip_content maps beats with ta_start */
                if (auto_on) content_ink = shade(cc, 14);   /* dark on the dimmed body, as Live */
                draw_clip_content(c, x0 < tx ? tx : x0, x1 > SW ? SW : x1, y + 5, lane - 10, ppb);
                ta_start = keep; content_ink = 0;
            }
            if (lane >= OV_LEN_LANE) {   /* tall enough: its length in a tab of its colour at the top left */
                char lb[16]; clip_len_text(c->end - c->start, lb, sizeof lb);
                int tw = text_width(&font_small, lb) + 10, th = font_small.height + 2;
                if (x1 - x0 >= tw + 6) {
                    fill(x0, y + 2, tw, th, cc);
                    text(&font_small, x0 + 5, y + 3, lb, 0x111111);
                }
            }
            if (ov_ctx_clip == k) rframe(x0, y + 1, x1 - x0, lane - 3, 4, 2, 0xFFFFFF);
        }
        if (auto_on) {   /* the row's height is the range; the parameter's name at the clip area's left edge, at every
                            lane height and wherever the timeline is scrolled */
            am_draw_lane(i, as, tx, y, SW - tx, lane - 1, vs, ve, 0);
            am_lane_label(as, tx + 4, y + 2, lane - 5);
        }
        clip_set(0, OV_Y + OV_RULER, SW, OV_Y + OV_H);
        if (cur) rframe(0, y, SW, lane - 1, 4, 2, ACCENT);   /* wheel cursor */
        /* the name over the cursor's frame: at the lowest lane heights the descenders reach its line; Live's own Arm
         * (not the pads' implicit arm) a red dot at the header's right */
        int ny = y, nh = lane - 1, nw = OV_NAMES - nx - (t->arm ? 26 : 6);
        if (t->arm) circle(OV_NAMES - 14, ny + nh / 2, 5, 0xE5483A, 0);
        text_fit(&font_small, nx, text_mid(&font_small, ny, nh), t->name, track_detached(i) ? 0x7A7A7A : sel ? 0xFFFFFF : 0xC8C8C8, nw);
        if (v + 1 < ov_nvis && song.t[ov_vis[v + 1]].kind == 'r' && t->kind != 'r') fill(0, y + lane - 1, SW, 2, 0x555555);
    }
    clip_reset();
    ov_draw_carry(OV_Y + OV_RULER + 2, lane);
    /* playhead */
    int px = ov_x(tp.pos);
    if (px >= tx) fill(px, OV_Y, 2, OV_H, 0xFFFFFF);
    if (focused) { fill(0, OV_Y, SW, 3, ACCENT); }
}
/* what is under a finger in the Overview: track (visible index), clip (index or -1), beat */
static int ov_hit(int x, int y, int *track, int *clip, double *beat) {
    *track = -1; *clip = -1; *beat = ov_beat_at(x);
    if (y < OV_Y + OV_RULER || x < OV_NAMES) return 0;
    int v = ov_scroll + (y - OV_Y - OV_RULER - 2) / ov_lane();
    if (v < 0 || v >= ov_nvis) return 0;
    int i = ov_vis[v]; *track = i;
    for (int k = 0; k < song.nc; k++) {
        const struct m_clip *c = &song.c[k];
        if (c->end <= c->start || *beat < c->start || *beat >= c->end) continue;
        int owner = c->track;
        if (owner != i) {
            if (!(song.t[i].kind == 'g' && song.t[i].fold)) continue;
            int g = song.t[owner].group, d = 0; while (g >= 0 && g < song.nt && g != i && d++ < 16) g = song.t[g].group;
            if (g != i) continue;
        }
        *clip = k;
    }
    return 1;
}

/* input while the Overview has focus */
static int es_commit_auto(void);
static void ov_wheel(int d, int shift) {
    if (!ov_nvis) return;
    ov_follow_cursor = 1;
    if (!es_commit_auto()) return;
    if (main_sub == MAIN_TRACK) { int v = vis_index_of(tp.sel); if (v >= 0) ov_cursor = v; }
    if (shift) {   /* jump to the next / previous group header, then returns, then main */
        int v = ov_cursor;
        do { v += d > 0 ? 1 : -1; } while (v > 0 && v < ov_nvis - 1 &&
                 !(song.t[ov_vis[v]].kind == 'g' || song.t[ov_vis[v]].kind == 'r' || song.t[ov_vis[v]].kind == 'm'));
        ov_cursor = v < 0 ? 0 : v >= ov_nvis ? ov_nvis - 1 : v;
    } else {
        ov_cursor += d;
        if (ov_cursor < 0) ov_cursor = 0;
        if (ov_cursor >= ov_nvis) ov_cursor = ov_nvis - 1;
    }
    sel_track(ov_vis[ov_cursor]);   /* the selection follows the wheel */
    model_dirty = 1;
}
static void ov_set_fold(int i, int fold) {   /* a group folded / unfolded in Live */
    if (i < 0 || i >= song.nt || song.t[i].kind != 'g' || song.t[i].fold == !!fold) return;
    song.t[i].fold = !!fold;   /* optimistic, corrected by the next structure */
    live_cmd("fold %d %d", i, song.t[i].fold);
    ov_build(); model_dirty = 1;
}

/* ---- the Song view's state: overview / Track level ---- */
static void es_commit(void);
/* Track level: Select (one finger scrolls; tap, wheel or a long press select clips; a double tap
 * on a clip's body opens it, on its name bar enters Edit) and Edit (Edit button or a wheel press on a clip; the
 * selected clip's name bar is taller and its edges have handles: a drag on the body or name bar moves it, on a handle
 * resizes it; one finger elsewhere still scrolls, two fingers scroll and zoom). Edit's sub-mode is what the wheel does
 * to the selected clip: Move, Trim start, Trim end, Loop start, Loop end; touch sets it (a move: Move, an edge: that
 * trim). The Song view's action row has the buttons (view_song.c). */
enum { TA_SELECT, TA_EDIT };
static int ta_mode = TA_SELECT;
enum { TS_MOVE, TS_START, TS_END, TS_LOOP_START, TS_LOOP_END, TS_N };
static int ta_sub = TS_MOVE;
/* a picked-up clip: nothing reaches Live until it is placed (wheel press / Copy again / a finger let go in Edit / the
 * wheel resting in Edit), - or Undo cancel */
static struct { int active, copy, track, new_track, midi, wheel_auto; double start, len, new_start, keep_from, keep_to, min_from, max_to, ql_last; } es;
enum { FLASH_NONE, FLASH_GHOST, FLASH_LANE };
static int ta_flash; static double ta_flash_t;   /* a short red flash on what refused the action */
static int flashing(int k) { return ta_flash == k && now_s() - ta_flash_t < 0.6; }
enum { EDGE_START, EDGE_END };
static int ta_edge = EDGE_END;   /* the edge a trim / loop sub-mode or a handle moves */
static void ta_set_sub(int s) {
    ta_sub = s < 0 ? 0 : s >= TS_N ? TS_N - 1 : s;
    ta_edge = ta_sub == TS_START || ta_sub == TS_LOOP_START ? EDGE_START : EDGE_END;
    model_dirty = 1;
}
static int ta_trimming(void) { return ta_mode == TA_EDIT && (ta_sub == TS_START || ta_sub == TS_END); }
static int ta_looping_sub(void) { return ta_mode == TA_EDIT && (ta_sub == TS_LOOP_START || ta_sub == TS_LOOP_END); }
#define TA_NAME_H 22        /* a clip's name bar */
#define TA_NAME_H_EDIT 34   /* the selected clip's in Edit: taller, grabbable */
#define TA_HANDLE_W 24      /* an edge handle in Edit (its touch reaches 24 px further out) */

/* ---- Track Arrangement: one track large, neighbours as thin strips ---- */
#define TA_RULER 24
#define TA_NEIGH 44
static double ta_start = 0, ta_len = 64;   /* visible range in beats (touch: drag scrolls, pinch zooms) */
static int ta_sel_track = -1; static double ta_sel_start = -1;   /* selected clip: by track + start time */

static int vis_index_of(int track) { for (int v = 0; v < ov_nvis; v++) if (ov_vis[v] == track) return v; return -1; }

static void ta_clamp(void) {
    double max_len = (song.length > 16 ? song.length : 16) + 16;
    if (ta_len < 2) ta_len = 2;
    if (ta_len > max_len) ta_len = max_len;
    if (ta_start < 0) ta_start = 0;
}

static int follow_page(void) {   /* 1: the view turned its page */
    if (!tp.follow || !tp.playing || follow_paused || es.active || !have_structure) return 0;
    double p = tp.pos;
    if (main_sub == MAIN_TRACK) {
        if (p >= ta_start && p < ta_start + ta_len * 0.97) return 0;
        ta_start = p - ta_len * 0.03; ta_clamp();
        return 1;
    }
    if (ov_len <= 0) return 0;   /* the whole song is shown */
    if (p >= ov_start && p < ov_start + ov_len * 0.97) return 0;
    ov_start = p - ov_len * 0.03; if (ov_start < 0) ov_start = 0;
    return 1;
}
static void follow_pause(void) { if (tp.follow && tp.playing) follow_paused = 1; }   /* scrolled by hand */

/* Live-style adaptive grid ("Medium"): the largest power-of-two division of a bar (1/32 .. 8 bars) whose lines are
 * at least GRID_MIN_PX apart at the current zoom. Returned in beats (4 beats = 1 bar). */
#define GRID_MIN_PX 28
static double ta_grid(void) {
    double ppb = SW / ta_len, g = 0.125;   /* 1/32 note */
    while (g * ppb < GRID_MIN_PX && g < 32) g *= 2;
    return g;
}
static double snap(double v, double g) { return floor(v / g + 0.5) * g; }

/* The playhead: Play starts from it (k_play), playing it jumps there. Set by a tap on the ruler or Q-Link 1; the
 * view keeps it in sight. */
static double ov_song_len(void);
static void set_playhead(double beat) {
    if (!isfinite(beat)) return;
    if (beat < 0) beat = 0;
    tp.pos = beat; live_cmd("pos %.4f", beat);
    follow_paused = 0;   /* the view goes with the playhead set */
    pos_pending_on = 1; pos_pending = beat; pos_pending_t = now_s();
    if (main_sub == MAIN_TRACK) {
        if (beat < ta_start || beat > ta_start + ta_len * 0.95) { ta_start = beat - ta_len * 0.25; ta_clamp(); }
    } else if (ov_len > 0 && (beat < ov_start || beat > ov_start + ov_len * 0.95)) {
        ov_start = beat - ov_len * 0.25; if (ov_start < 0) ov_start = 0;
    }
    model_dirty = 1;
}
static void step_playhead(int d, double step) {   /* to the next / previous grid line, one per detent */
    double p = tp.pos;
    for (; d > 0; d--) p = floor(p / step + 1e-6) * step + step;
    for (; d < 0; d++) p = ceil(p / step - 1e-6) * step - step;
    set_playhead(p);
}
static void playhead_text(char *b, size_t n) {   /* bar.beat, like Live's arrangement position */
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, beat = tp.den > 0 ? 4.0 / tp.den : 1;
    int br = (int)floor(tp.pos / bar + 1e-6);
    snprintf(b, n, "%d.%d", br + 1, (int)floor((tp.pos - br * bar) / beat + 1e-6) + 1);
}

/* a looped clip that plays its loop exactly once (a new MIDI clip): its edges carry the loop with them (the script's
 * _one_loop; an unwarped audio clip's markers are seconds and the MPC does not know it is unwarped: the script decides,
 * the structure corrects this preview) */
static int clip_one_loop(const struct m_clip *c) {
    return c->looping && fabs(c->start_marker - c->loop_start) < 1e-3 && fabs(c->loop_end - c->loop_start - (c->end - c->start)) < 1e-3;
}
/* a clip's length as Live writes lengths: bars.beats (and .sixteenths when not on a beat), in the Set's signature */
static void clip_len_text(double len, char *b, size_t n) {
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, beat = tp.den > 0 ? 4.0 / tp.den : 1;
    if (len < 0) len = 0;
    len += 1e-6;
    int br = (int)floor(len / bar); double r = len - br * bar;
    int bt = (int)floor(r / beat); r -= bt * beat;
    int sx = (int)floor(r / 0.25);
    if (sx) snprintf(b, n, "%d.%d.%d", br, bt, sx); else snprintf(b, n, "%d.%d", br, bt);
}
/* arrangement offset t (beats into the clip) -> clip time, following Live's looping */
static double clip_time(const struct m_clip *c, double t) {
    if (!c->looping) return c->start_marker + t;
    double first = c->loop_end - c->start_marker, L = c->loop_end - c->loop_start;
    if (t < first || L <= 0) return c->start_marker + t;
    return c->loop_start + fmod(t - first, L);
}
static double audio_seconds(const struct m_audio *a, double beat) {   /* warped clip time (beats) -> sample seconds */
    if (a->nm == 0) return beat * 60.0 / (tp.tempo > 0 ? tp.tempo : 120);
    if (a->nm == 1) return a->st[0] + (beat - a->bt[0]) * 60.0 / (tp.tempo > 0 ? tp.tempo : 120);
    int k = 0;
    while (k < a->nm - 2 && beat > a->bt[k + 1]) k++;
    double db = a->bt[k + 1] - a->bt[k];
    return db > 0 ? a->st[k] + (beat - a->bt[k]) * (a->st[k + 1] - a->st[k]) / db : a->st[k];
}
static double content_shift;   /* draws a clip's content this many beats later (the ghost of a picked-up clip) */
static void draw_clip_content(const struct m_clip *c, int x0, int x1, int y, int h, double ppb) {
    uint32_t ink = content_ink ? content_ink : shade(c->color, 30);
    if (c->midi) {
        /* one pitch range for the whole track, as in Live, so clips are comparable with each other */
        int lo = 127, hi = 0, any = 0;
        for (int k = 0; k < nnotes; k++) if (notes[k].track == c->track) {
            if (notes[k].pitch < lo) lo = notes[k].pitch;
            if (notes[k].pitch > hi) hi = notes[k].pitch;
            if (notes[k].clip_start == c->start) any = 1;
        }
        if (!any) return;
        if (hi - lo < 11) { int mid = (hi + lo) / 2; lo = mid - 6; hi = mid + 6; }
        lo -= 1; hi += 1;   /* a little air above and below, like Live */
        double nh = (double)h / (hi - lo + 1);
        double len = c->end - c->start, first = c->loop_end - c->start_marker, L = c->loop_end - c->loop_start;
        for (int k = 0; k < nnotes; k++) {
            const struct m_note *nt = &notes[k];
            if (nt->track != c->track || nt->clip_start != c->start) continue;
            int ny = y + (int)((hi - nt->pitch) * nh), nhh = nh > 2 ? (int)nh - 1 : 1;
            for (int rep = 0; rep < 512; rep++) {   /* first pass, then repetitions of the loop */
                double t;
                if (rep == 0) { if (nt->start < c->start_marker || (c->looping && nt->start >= c->loop_end)) continue; t = nt->start - c->start_marker; }
                else { if (!c->looping || L <= 0 || nt->start < c->loop_start || nt->start >= c->loop_end) break; t = first + (rep - 1) * L + (nt->start - c->loop_start); }
                if (t >= len) break;
                int a = (int)((c->start + content_shift + t - ta_start) * ppb), b = (int)((c->start + content_shift + t + nt->dur - ta_start) * ppb);
                if (b <= a) b = a + 1;
                if (a < x0) a = x0;
                if (b > x1) b = x1;
                if (b > a) fill(a, ny, b - a, nhh, ink);
                if (!c->looping) break;
            }
        }
        return;
    }
    const struct m_audio *au = NULL;
    for (int k = 0; k < naudio; k++) if (audio[k].track == c->track && audio[k].start == c->start) au = &audio[k];
    if (!au) return;
    wave_shown(au->fid);
    const struct m_wave *wv = wave_find(au->fid);
    if (!wv) return;
    int mid = y + h / 2;
    for (int x = x0 < clx0 ? clx0 : x0; x < x1 && x < clx1; x++) {   /* the columns inside the clip only (a region redraw) */
        double t0 = (x - x0) / ppb + (x0 / ppb + ta_start - c->start - content_shift), t1 = t0 + 1 / ppb;
        double s0, s1;
        if (au->warping) { s0 = audio_seconds(au, clip_time(c, t0)); s1 = audio_seconds(au, clip_time(c, t1)); }
        else { double spb = 60.0 / (tp.tempo > 0 ? tp.tempo : 120); s0 = c->start_marker + t0 * spb; s1 = s0 + spb / ppb; }
        if (!(fabs(s0) < 1e6 && fabs(s1) < 1e6)) continue;   /* outside any sample (a broken marker or tempo) */
        int i0 = (int)(s0 * 100), i1 = (int)(s1 * 100);
        if (i1 < i0) { int tmp = i0; i0 = i1; i1 = tmp; }
        if (i1 == i0) i1 = i0 + 1;
        int pk = 0;
        for (int i = i0; i < i1 && i < (int)wv->n; i++) if (i >= 0 && wv->peaks[i] > pk) pk = wv->peaks[i];
        int a = pk * (h / 2) / 255;
        if (a) fill(x, mid - a, 1, 2 * a, ink);
    }
}

/* the Track level's chooser (Automation Mode): where Live has its device and parameter choosers, at the lane's left,
 * under the clips' name bars: the state (red automated, grey overridden), "Device > Parameter", the value; or why the
 * lane is empty. The lane's buttons are in the action row (< Param / Param > / Pin) */
static void ta_auto_chooser(int track, struct am_shown s, int y) {
    char dev[64], lb[160]; snprintf(dev, sizeof dev, "%s", s.name);
    char *bar = strchr(dev, '|'); if (bar) *bar = 0;
    int shows = am_shows(track, s);
    if (s.pid < 0) snprintf(lb, sizeof lb, "No automation on this track");
    else if (!shows) snprintf(lb, sizeof lb, "No automation on %s", am_param_name(s.name));
    else snprintf(lb, sizeof lb, "%s  >  %s", dev, am_param_name(s.name));
    char val[16] = "";
    float v = s.pid >= 0 && shows ? am_value(track, s.pid) : -1;
    if (v >= 0) snprintf(val, sizeof val, "%d%%", (int)(v * 100 + 0.5));
    int tw = text_width(&font_small, lb); if (tw > SW / 2) tw = SW / 2;
    int vw = val[0] ? text_width(&font_small, val) + 14 : 0;
    int x = 12, h = 28, w = (shows ? 26 : 12) + tw + vw + 12;
    blend_fill(x, y, w, h, 0x141414, 215);
    rframe(x, y, w, h, 5, 1, 0x4A4A4A);
    if (shows) am_mark(x + 13, y + h / 2, s.state, 5);
    text_fit(&font_small, x + (shows ? 26 : 12), text_mid(&font_small, y, h), lb, shows ? 0xE0E0E0 : 0x9A9A9A, tw);
    if (val[0]) text(&font_small, x + w - 10 - text_width(&font_small, val), text_mid(&font_small, y, h), val, 0xC0C0C0);
}
static int loop_flag_x = -1;   /* the selected clip's loop edge the wheel moves (Loop start / end), drawn over the handles */
static void ta_draw_lane(int track, int y, int h, int dim) {
    int tx = 0, tw = SW;
    double ppb = tw / ta_len;
    if (dim) fill(0, y, SW, h, 0x1B1B1B);
    if (track < 0) return;
    /* Automation Mode on the track's own lane: its envelope over its clips, as Live's main automation lane; the clips
     * stay with their name bars, their bodies dimmed as in Live (the neighbour strips draw their curves thin) */
    struct am_shown as = !dim && am_mode ? am_shown_of(track) : (struct am_shown){-1, 0, 0, ""};
    int auto_on = !dim && am_mode && am_shows(track, as);
    for (int pass = 0; pass < 2; pass++) {   /* the clips; then, over the envelope, what belongs to the selection */
        if (pass && auto_on) am_draw_lane(track, as, 0, y + 2 + TA_NAME_H, SW, h - TA_NAME_H - 4, ta_start, ta_start + ta_len, 1);
        for (int k = 0; k < song.nc; k++) {
            struct m_clip *c = &song.c[k];
            if (c->track != track || c->end < ta_start || c->start > ta_start + ta_len) continue;
            int x0 = tx + (int)((c->start - ta_start) * ppb), x1 = tx + (int)((c->end - ta_start) * ppb);
            if (x0 < 0) x0 = 0;
            if (x1 > SW) x1 = SW;
            if (x1 - x0 < 2) continue;
            int sel = !dim && c->track == ta_sel_track && c->start == ta_sel_start;
            int edit = sel && ta_mode == TA_EDIT, nb = dim ? 2 : edit ? TA_NAME_H_EDIT : TA_NAME_H;
            uint32_t cc = c->muted ? 0x5A5A5A : c->color;   /* deactivated clips are grey, as in Live */
            if (track_detached(track)) cc = blend(cc, 0x5E5E5E, 200);   /* the track left the arrangement: greyed, as Live */
            if (!pass) {
                fill(x0, y + 2, x1 - x0, h - 4, dim ? shade(cc, 35) : shade(cc, auto_on ? 36 : 75));
                fill(x0, y + 2, x1 - x0, nb, dim ? shade(cc, 60) : cc);   /* the name bar, the name in it */
                if (!dim) {
                    if (auto_on) content_ink = shade(cc, 14);   /* dark on the dimmed body, as Live */
                    draw_clip_content(c, x0, x1, y + nb + 6, h - nb - 12, ppb);
                    content_ink = 0;
                }
                if (!dim && x1 - x0 > 30) {   /* its length at the top left, then its name */
                    char lb[16]; clip_len_text(c->end - c->start, lb, sizeof lb);
                    int ty = text_mid(&font_small, y + 2, edit ? nb - 10 : nb), lw = text_width(&font_small, lb);
                    if (lw + 16 <= x1 - x0) {
                        text(&font_small, x0 + 6, ty, lb, shade(cc, 30));
                        if (x1 - x0 > lw + 40) text_fit(&font_small, x0 + 6 + lw + 10, ty, c->name, 0x111111, x1 - x0 - lw - 26);
                    } else text_fit(&font_small, x0 + 6, ty, c->name, 0x111111, x1 - x0 - 10);
                }
                continue;
            }
            if (edit) for (int gx = x0 + (x1 - x0) / 2 - 12; gx <= x0 + (x1 - x0) / 2 + 12; gx += 6)   /* grip: it can be taken */
                fill(gx, y + 2 + nb - 9, 3, 3, shade(cc, 35));
            if (sel && c->looping) {   /* the clip's loop brace, at its first occurrence in the clip; in Loop start / end
                                          * gold, the edge the wheel moves marked */
                double lx0 = c->start + (c->loop_start - c->start_marker), lx1 = lx0 + (c->loop_end - c->loop_start);
                int a0 = (int)((lx0 - ta_start) * ppb), a1 = (int)((lx1 - ta_start) * ppb), ra0 = a0, ra1 = a1;
                if (a0 < x0) a0 = x0;
                if (a1 > x1) a1 = x1;
                int lp = edit && ta_looping_sub() && !es.active;
                if (lp && a1 > a0) fill(a0, y + h - 16, a1 - a0, 12, 0x161616);   /* a dark edge: readable on any clip colour */
                if (a1 > a0) fill(a0, y + h - 14, a1 - a0, 8, lp ? 0xC8A040 : 0xE0E0E0);
                loop_flag_x = lp && a1 > a0 ? (ta_edge == EDGE_START ? ra0 : ra1) : -1;
            }
            if (sel) { fill(x0, y + 1, x1 - x0, 3, 0xFFFFFF); fill(x0, y + h - 4, x1 - x0, 3, 0xFFFFFF);
                       fill(x0, y + 1, 3, h - 2, 0xFFFFFF); fill(x1 - 3, y + 1, 3, h - 2, 0xFFFFFF); }
            if (edit && !es.active) {   /* the edge handles: large, for a finger; the one the wheel moves in gold */
                int cs = c->start >= ta_start, ce = c->end <= ta_start + ta_len, hy = y + nb + 8, hh = h - nb - 16;
                for (int e = 0; e < 2; e++) {
                    if (!(e ? ce : cs)) continue;
                    int hx = e ? x1 - TA_HANDLE_W - 2 : x0 + 2;
                    int on = ta_trimming() && ta_edge == (e ? EDGE_END : EDGE_START);
                    rbox(hx, hy, TA_HANDLE_W, hh, 6, on ? 0xC8A040 : 0xF0F0F0);
                    for (int k = -1; k <= 1; k++) fill(hx + TA_HANDLE_W / 2 - 1 + k * 5, hy + hh / 2 - 10, 2, 20, on ? 0x3A2A08 : 0x6A6A6A);
                }
            }
            if (sel && loop_flag_x >= x0 - 1 && loop_flag_x <= x1 + 1) {   /* Loop start / end: the brace's edge the wheel
                                                                      * moves, over the handles: a gold flag on the bar */
                int fx = ta_edge == EDGE_START ? loop_flag_x : loop_flag_x - 6;
                if (fx < x0) fx = x0;
                if (fx + 6 > x1) fx = x1 - 6;
                int tx = ta_edge == EDGE_START ? fx + 6 : fx - 14;
                fill(fx - 2, y + h - 42, 10, 38, 0x161616); fill(tx - 2, y + h - 42, 18, 12, 0x161616);
                fill(fx, y + h - 40, 6, 34, 0xC8A040);
                fill(tx, y + h - 40, 14, 8, 0xC8A040);
            }
            loop_flag_x = -1;
        }
    }
    char nm[64]; snprintf(nm, sizeof nm, "%s", song.t[track].name);
    fill(0, y, 6, h, song.t[track].color);
    /* the neighbours' names centred in their strip; the track's own above the loop bar (the underscore, below the
     * baseline, vanished on it) */
    text(&font_small, 12, dim ? text_mid(&font_small, y, h) : text_mid(&font_small, y + h - 44, 28), nm, dim ? 0x6A6A6A : 0xE0E0E0);
    if (!dim && am_mode) ta_auto_chooser(track, as, y + 2 + TA_NAME_H + 6);
}

/* Track Arrangement layout: ruler, neighbour strip, the track's lane (its clips; in the Automation Mode its envelope
 * over them), neighbour strip */
static void ta_layout(int *y0, int *main_h) {
    *y0 = OV_Y + TA_RULER; *main_h = OV_H - TA_RULER - 2 * TA_NEIGH;
}

/* bar.beat.sixteenth (4/4), and a readable distance */
static void bbs(double b, char *o, size_t n) {
    if (b < 0) b = 0;
    b += 1e-6;
    snprintf(o, n, "%d.%d.%d", (int)(b / 4) + 1, (int)fmod(b, 4) + 1, (int)(fmod(b, 1) * 4) + 1);
}
static double es_ghost_start(void) { return es.new_start + es.keep_from; }
static int ta_grab;   /* touch: 0 none (scroll), 1 body, 2 edge */
static int ta_grab_new;   /* this finger picked the clip up (a second finger puts it back) */
static int ta_loop_drag; static double ta_loop_a, ta_loop_b;   /* a finger drawing Live's loop on the ruler */
static int es_edge_shown(void) { return ta_trimming() || ta_grab == 2; }
/* a clip the ghost would cover (Live would overwrite that part): the ghost turns red, only a press places it */
static const struct m_clip *es_overlap(void) {
    double gs = es_ghost_start(), ge = gs + (es.keep_to - es.keep_from);
    for (int k = 0; k < song.nc; k++) {
        const struct m_clip *c = &song.c[k];
        if (c->track != es.new_track || c->end <= c->start) continue;
        if (!es.copy && c->track == es.track && c->start == es.start) continue;   /* the original itself */
        if (c->start < ge - 1e-6 && c->end > gs + 1e-6) return c;
    }
    return NULL;
}
static void blend_fill(int x0, int y0, int w, int h, uint32_t c, int a) {
    if (x0 < clx0) { w -= clx0 - x0; x0 = clx0; }
    if (x0 + w > clx1) w = clx1 - x0;
    if (y0 < cly0) { h -= cly0 - y0; y0 = cly0; }
    if (y0 + h > cly1) h = cly1 - y0;
    if (w <= 0 || h <= 0) return;
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) canvas[y][x] = blend(canvas[y][x], c, a);
    mark(x0, y0, x0 + w, y0 + h);
}
/* the picked-up clip: the original dimmed (unless copying), the ghost translucent with an accent frame where it
 * will land; in Trim the edge being moved is drawn thick */
static void draw_ghost(int y0, int main_h, int above, int below, double ppb) {
    int main_y = y0 + TA_NEIGH;
    if (!es.copy && es.track == tp.sel) {
        int ox0 = (int)((es.start - ta_start) * ppb), ox1 = (int)((es.start + es.len - ta_start) * ppb);
        blend_fill(ox0, main_y + 2, ox1 - ox0, main_h - 4, 0x1E1E1E, 170);
    }
    double gs = es_ghost_start(), ge = gs + (es.keep_to - es.keep_from);
    int gy = es.new_track == tp.sel ? main_y : es.new_track == above ? y0 : es.new_track == below ? main_y + main_h : -1;
    int gh = es.new_track == tp.sel ? main_h : TA_NEIGH;
    int gx0 = (int)((gs - ta_start) * ppb), gx1 = (int)((ge - ta_start) * ppb);
    if (gy < 0 || gx1 <= 0 || gx0 >= SW) return;
    struct m_clip *c = ta_selected_clip();
    blend_fill(gx0, gy + 2, gx1 - gx0, gh - 4, c ? c->color : ACCENT, 110);
    if (c && gh > 40) {   /* the content goes along: notes / waveform at the new place */
        int cx0 = gx0 < 0 ? 0 : gx0, cx1 = gx1 > SW ? SW : gx1;
        content_shift = es.new_start - es.start;
        draw_clip_content(c, cx0, cx1, gy + 20, gh - 26, ppb);
        content_shift = 0;
    }
    int cx0 = gx0 < 0 ? 0 : gx0, cx1 = gx1 > SW ? SW : gx1;
    if (c && gh > 40 && clip_one_loop(c) && cx1 > cx0) fill(cx0, gy + gh - 14, cx1 - cx0, 8, 0xE0E0E0);   /* its loop goes along */
    uint32_t fc = es_overlap() ? 0xFF3B30 : ACCENT;
    if (flashing(FLASH_GHOST) && fmod(now_s() * 8, 2) < 1) fc = 0xFFFFFF;
    fill(cx0, gy, cx1 - cx0, 3, fc); fill(cx0, gy + gh - 3, cx1 - cx0, 3, fc);
    int es_e = es_edge_shown();
    int lw = es_e && ta_edge == EDGE_START ? 8 : 3, rw = es_e && ta_edge == EDGE_END ? 8 : 3;
    if (gx0 >= 0) fill(gx0, gy, lw, gh, es_e && ta_edge == EDGE_START ? 0xFFFFFF : fc);
    if (gx1 <= SW) fill(gx1 - rw, gy, rw, gh, es_e && ta_edge == EDGE_END ? 0xFFFFFF : fc);
}

/* the Song level's carry: as in Track level, the place it came from dimmed (a move) and the ghost where it
 * would land, in the clip's colour with a gold frame (red: over another clip; white blink: refused) */
static void ov_draw_carry(int y_top, int lane) {
    if (!es.active || main_sub != MAIN_OVERVIEW) return;
    clip_set(OV_NAMES, OV_Y + OV_RULER, SW, OV_Y + OV_H);
    double ppb = ov_ppb();
    int vo = vis_index_of(es.track), vn = vis_index_of(es.new_track);
    if (!es.copy && vo >= ov_scroll) {
        int y = y_top + (vo - ov_scroll) * lane, x0 = ov_x(es.start);
        blend_fill(x0, y + 2, (int)(es.len * ppb) + 1, lane - 5, 0x1E1E1E, 170);
    }
    if (vn >= ov_scroll) {
        double gs = es_ghost_start(), ge = gs + (es.keep_to - es.keep_from);
        int y = y_top + (vn - ov_scroll) * lane, x0 = ov_x(gs), x1 = ov_x(ge);
        if (x1 - x0 < 6) x1 = x0 + 6;
        struct m_clip *c = ta_selected_clip();
        blend_fill(x0, y + 1, x1 - x0, lane - 3, c ? c->color : ACCENT, 110);
        uint32_t fc = es_overlap() ? 0xFF3B30 : ACCENT;
        if (flashing(FLASH_GHOST) && fmod(now_s() * 8, 2) < 1) fc = 0xFFFFFF;
        rframe(x0, y + 1, x1 - x0, lane - 3, 3, 3, fc);
    }
    clip_reset();
}

static void draw_track_arr(int focused) {
    fill(0, OV_Y, SW, OV_H, 0x1E1E1E);
    if (!have_structure) return;
    ta_clamp();
    double ppb = SW / ta_len;
    /* ruler */
    fill(0, OV_Y, SW, TA_RULER, 0x161616);
    int step = 1; while (ppb * 4 * step < 60 && step < 65536) step *= 2;   /* bounded: a broken zoom must not hang */
    for (int bar = (int)(ta_start / 4) / step * step; bar * 4 < ta_start + ta_len; bar += step) {
        int x = (int)((bar * 4 - ta_start) * ppb); if (x < 0) continue;
        char b[12]; snprintf(b, sizeof b, "%d", bar + 1);
        fill(x, OV_Y + TA_RULER - 6, 1, 6, 0x5A5A5A); text(&font_small, x + 3, OV_Y + 1, b, 0x8A8A8A);
    }
    if (tp.loop && !ta_loop_drag) fill((int)((tp.loop_start - ta_start) * ppb), OV_Y + 2, (int)(tp.loop_len * ppb), 5, 0x9A9A9A);
    if (ta_loop_drag) {   /* the loop being drawn */
        double a = ta_loop_a < ta_loop_b ? ta_loop_a : ta_loop_b, b = ta_loop_a < ta_loop_b ? ta_loop_b : ta_loop_a;
        rbox((int)((a - ta_start) * ppb), OV_Y + 2, (int)((b - a) * ppb), 7, 3, ACCENT);
    }
    int v = vis_index_of(tp.sel);
    int above = v > 0 ? ov_vis[v - 1] : -1, below = v >= 0 && v + 1 < ov_nvis ? ov_vis[v + 1] : -1;
    int y0, main_h; ta_layout(&y0, &main_h);
    ta_draw_lane(above, y0, TA_NEIGH, 1);
    if (am_mode && above >= 0) am_draw_lane(above, am_shown_of(above), 0, y0, SW, TA_NEIGH, ta_start, ta_start + ta_len, 0);
    {   /* grid lines behind the clips of the main lane */
        double g = ta_grid();
        fill(0, y0 + TA_NEIGH, SW, main_h, 0x262626);
        for (double b = floor(ta_start / g) * g; b < ta_start + ta_len; b += g) {
            int x = (int)((b - ta_start) * ppb); if (x < 0) continue;
            fill(x, y0 + TA_NEIGH, 1, main_h, fmod(b, 4) < 1e-6 ? 0x3A3A3A : 0x2E2E2E);
        }
    }
    ta_draw_lane(tp.sel, y0 + TA_NEIGH, main_h, 0);
    ta_draw_lane(below, y0 + TA_NEIGH + main_h, TA_NEIGH, 1);
    if (am_mode && below >= 0) am_draw_lane(below, am_shown_of(below), 0, y0 + TA_NEIGH + main_h, SW, TA_NEIGH, ta_start, ta_start + ta_len, 0);
    fill(0, y0 + TA_NEIGH, SW, 1, 0x444444); fill(0, y0 + TA_NEIGH + main_h - 1, SW, 1, 0x444444);
    int px = (int)((tp.pos - ta_start) * ppb);
    if (px >= 0 && px < SW) fill(px, OV_Y, 2, OV_H, 0xFFFFFF);
    if (es.active) draw_ghost(y0, main_h, above, below, ppb);
    if (flashing(FLASH_LANE)) {
        int ly = y0 + TA_NEIGH;
        fill(0, ly, SW, 3, 0xFF3B30); fill(0, ly + main_h - 3, SW, 3, 0xFF3B30); fill(0, ly, 3, main_h, 0xFF3B30); fill(SW - 3, ly, 3, main_h, 0xFF3B30);
    }
    if (focused) fill(0, OV_Y, SW, 3, ACCENT);
}

static int song_stale(void) { return have_structure && now_s() - last_state > 3; }   /* Live (or the script) silent */
static void draw_main(int focused) {
    if (main_sub == MAIN_OVERVIEW) draw_overview(focused); else draw_track_arr(focused);
    if (song_stale()) {   /* last known state, greyed; nothing can be edited until Live is back */
        blend_fill(0, OV_Y, SW, OV_H, 0x161616, 170);   /* the status bar shows OFFLINE */
    }
}

/* touch in the Main view area */
static void sg_on_tap(int x, int y);   /* view_song.c (double tap = open) */
static void main_tap_sel(int x, int y);
static void main_tap(int x, int y) {
    main_tap_sel(x, y);
    sg_on_tap(x, y);
}
static void main_tap_sel(int x, int y) {   /* a tap selects: a track in the overview, a clip at Track level */
    if (main_sub == MAIN_OVERVIEW) {
        if (!have_structure || y < OV_Y + OV_RULER) return;
        if (x < OV_NAMES || y < OV_Y + OV_RULER) { int v = ov_scroll + (y - OV_Y - OV_RULER - 2) / ov_lane(); if (v >= 0 && v < ov_nvis) { ov_cursor = v; sel_track(ov_vis[v]); } model_dirty = 1; return; }
        int v = ov_scroll + (y - OV_Y - OV_RULER - 2) / ov_lane();
        if (v >= 0 && v < ov_nvis) { ov_cursor = v; sel_track(ov_vis[v]); }
    } else {
        int ry0, main_h; ta_layout(&ry0, &main_h);
        int y0 = ry0 + TA_NEIGH;
        if (y < y0 || y >= y0 + main_h) return;   /* neighbour strips: no clip selection */
        if (!es_commit_auto()) return;
        double beat = ta_start + x * ta_len / SW;
        ta_sel_track = -1; ta_sel_start = -1;
        for (int k = 0; k < song.nc; k++)
            if (song.c[k].track == tp.sel && beat >= song.c[k].start && beat < song.c[k].end) {
                ta_sel_track = song.c[k].track; ta_sel_start = song.c[k].start;
            }
    }
    model_dirty = 1;
}
/* one finger in the Track Arrangement: in Edit a drag that starts on the selected clip's body or name bar carries it,
 * one on its handles resizes it (both snapped to the grid, Shift: 1/16) and the release places it; any other drag
 * scrolls. */
static double ta_grab_off;
static double fine_step(double g) { return g > 0.25 ? 0.25 : g / 4; }   /* Shift: 1/16 note (finer when zoomed in) */
static int es_begin(int copy);
static double ta_beat_at(int x) { return ta_start + x * ta_len / SW; }
/* Song level: the time selection, dragged on the ruler (bars; a tap on the ruler clears it) */
static int ov_tsel_on, ov_tsel_drag; static double ov_tsel_a, ov_tsel_b, ov_tap_beat;
static double ov_bar(void) { return tp.den > 0 ? tp.num * 4.0 / tp.den : 4; }
static void main_touch_begin(int x, int y) {
    ta_grab = 0; ta_loop_drag = 0;
    if ((main_sub == MAIN_OVERVIEW) && x >= OV_NAMES && y >= OV_Y && y < OV_Y + OV_RULER + 8) {
        ov_tsel_drag = 1; ov_tsel_a = ov_tsel_b = floor(ov_beat_at(x) / ov_bar() + 1e-9) * ov_bar();
        ov_tap_beat = snap(ov_beat_at(x), ov_ppb() >= 16 ? 1 : ov_bar()); return;
    }
    if (main_sub == MAIN_TRACK && y >= OV_Y && y < OV_Y + TA_RULER + 12) {   /* the ruler: draw the loop */
        ta_loop_drag = 1; ta_loop_a = ta_loop_b = snap(ta_beat_at(x), ta_grid()); return;
    }
    if (main_sub == MAIN_OVERVIEW || ta_mode != TA_EDIT) return;
    int ry0, main_h; ta_layout(&ry0, &main_h);
    int y0 = ry0 + TA_NEIGH;
    if (y < y0 || y >= y0 + main_h) return;
    struct m_clip *c = ta_selected_clip();
    if (!c && !es.active) return;
    double ppb = SW / ta_len;
    double gs = es.active ? es_ghost_start() : c->start, ge = es.active ? gs + (es.keep_to - es.keep_from) : c->end;
    if (es.active && es.new_track != tp.sel) return;
    int gx0 = (int)((gs - ta_start) * ppb), gx1 = (int)((ge - ta_start) * ppb);
    int in_s = x >= gx0 - TA_HANDLE_W && x < gx0 + TA_HANDLE_W + 4, in_e = x > gx1 - TA_HANDLE_W - 4 && x <= gx1 + TA_HANDLE_W;
    int body = x >= gx0 && x < gx1;
    int namebar = y < y0 + 2 + TA_NAME_H_EDIT + 4;
    ta_grab_new = !es.active;
    if ((in_s || in_e) && !namebar) {   /* a handle (the nearer edge when the clip is narrow) */
        if (!es_begin(0)) return;
        ta_edge = in_s && (!in_e || abs(x - gx0) <= abs(x - gx1)) ? EDGE_START : EDGE_END; ta_grab = 2; es.ql_last = 0;
    } else if (body) {   /* the body or the name bar: carry */
        if (!es_begin(0)) return;
        ta_grab = 1; ta_grab_off = ta_beat_at(x) - es.new_start; es.ql_last = 0;
    } else return;
    es.wheel_auto = 0;
    model_dirty = 1;
}
static void es_set_edge(double abs_pos);
static void main_touch_move(int x, int y, int dx) {
    if (ov_tsel_drag) {   /* the time selection follows the finger, whole bars */
        double bt = ov_beat_at(x), bar = ov_bar(), a0 = ov_tsel_a;
        ov_tsel_b = bt >= a0 ? ceil(bt / bar - 1e-9) * bar : floor(bt / bar + 1e-9) * bar;
        if (fabs(ov_tsel_b - a0) < bar - 1e-6) ov_tsel_b = a0 + (bt >= a0 ? bar : -bar);
        model_dirty = 1;
        return;
    }
    if (main_sub == MAIN_OVERVIEW) {   /* Overview: a vertical drag scrolls the lanes */
        static int last_y, acc; static double last_t;
        double t = now_s();
        if (t - last_t > 0.15) { last_y = y; acc = 0; }   /* a new drag */
        last_t = t; acc += y - last_y; last_y = y;
        int lane = ov_lane(), steps = acc / lane;
        if (steps) { acc -= steps * lane; ov_scroll -= steps; ov_follow_cursor = 0; model_dirty = 1; }
        if (dx) {   /* sideways: through the song (zooms in first if the whole song is shown) */
            if (ov_len <= 0) { ov_len = ov_song_len(); ov_start = 0; }
            ov_start -= dx / ov_ppb();
            if (ov_start < 0) ov_start = 0;
            follow_pause(); model_dirty = 1;
        }
        (void)x;
        return;
    }
    if (ta_loop_drag) { ta_loop_b = snap(ta_beat_at(x), ui_shift_now() ? fine_step(ta_grid()) : ta_grid()); model_dirty = 1; return; }
    if (!ta_grab || !es.active) { ta_start -= dx * ta_len / SW; ta_clamp(); follow_pause(); model_dirty = 1; return; }
    double g = ta_grid();
    if (ta_grab == 1) {
        double ns = ta_beat_at(x) - ta_grab_off, st = ui_shift_now() ? fine_step(g) : g;
        es.new_start = snap(ns + es.keep_from, st) - es.keep_from;
        if (es.new_start + es.keep_from < 0) es.new_start = -es.keep_from;
        int y0 = OV_Y + TA_RULER, main_h = OV_H - TA_RULER - 2 * TA_NEIGH, v = vis_index_of(tp.sel), t = tp.sel;
        if (y < y0 + TA_NEIGH && v > 0) t = ov_vis[v - 1];
        else if (y >= y0 + TA_NEIGH + main_h && v >= 0 && v + 1 < ov_nvis) t = ov_vis[v + 1];
        if (song.t[t].kind == 't') es.new_track = t;   /* clips live on tracks, not on groups / returns */
    } else {
        es_set_edge(snap(ta_beat_at(x), ui_shift_now() ? fine_step(g) : g));
    }
    model_dirty = 1;
}
static void main_touch_end(void) {
    if (ov_tsel_drag) {   /* at least a bar: the selection; a tap: no selection, the playhead there */
        ov_tsel_drag = 0;
        ov_tsel_on = fabs(ov_tsel_b - ov_tsel_a) >= ov_bar() - 1e-6;
        if (!ov_tsel_on) set_playhead(ov_tap_beat);
        if (ov_tsel_a > ov_tsel_b) { double t = ov_tsel_a; ov_tsel_a = ov_tsel_b; ov_tsel_b = t; }
        model_dirty = 1;
        return;
    }
    if (ta_grab && es.active) {   /* Edit: the release places what the finger did (over another clip: it waits, red,
                                     for a wheel press; - puts it back); the wheel continues with the same */
        ta_set_sub(ta_grab == 1 ? TS_MOVE : ta_edge == EDGE_START ? TS_START : TS_END);
        es_commit_auto();
    }
    if (ta_loop_drag) {   /* a loop at least one grid step long becomes Live's loop, switched on */
        double a = ta_loop_a < ta_loop_b ? ta_loop_a : ta_loop_b, b = ta_loop_a < ta_loop_b ? ta_loop_b : ta_loop_a;
        if (b - a >= fine_step(ta_grid()) - 1e-9) {
            live_cmd("loop_start %.4f", a); live_cmd("loop_length %.4f", b - a); live_cmd("loop 1");
            tp.loop_start = a; tp.loop_len = b - a; tp.loop = 1;
        } else set_playhead(ta_loop_a);   /* a tap: the playhead there */
        ta_loop_drag = 0;
    }
    ta_grab = 0; model_dirty = 1;
}
static void es_cancel(void);
static void ta_second_finger(void) {   /* two fingers scroll and zoom: a clip the first one picked up goes back */
    if (!ta_grab) return;
    ta_grab = 0;
    if (ta_grab_new && es.active) es_cancel();
}
static void ov_pinch(double rx, double ry, int cx) {   /* Overview: across = time, up-down = lane height */
    if (rx > 0 && fabs(rx - 1) > 1e-3) {
        double anchor = ov_beat_at(cx), len = ov_vlen() / rx, full = ov_song_len();
        if (len < 4) len = 4;
        if (len >= full) { ov_len = 0; ov_start = 0; }   /* back to the whole song */
        else { ov_len = len; ov_start = anchor - (cx - OV_NAMES) / ov_ppb(); if (ov_start < 0) ov_start = 0; }
    }
    if (ry > 0 && fabs(ry - 1) > 1e-3) {
        double l = (ov_lane_user > 0 ? ov_lane_user : ov_lane()) * ry;
        ov_lane_user = l < OV_LANE_MIN ? OV_LANE_MIN : l > OV_LANE_MAX ? OV_LANE_MAX : l;
    }
    model_dirty = 1;
}
static void main_pinch(double ratio, int cx) {   /* two fingers in the Track view: time zoom */
    if (ratio <= 0) return;
    if (main_sub == MAIN_OVERVIEW) { ov_pinch(ratio, 1, cx); return; }
    double anchor = ta_start + cx * ta_len / SW;
    ta_len /= ratio; ta_clamp();
    ta_start = anchor - cx * ta_len / SW; ta_clamp(); model_dirty = 1;
}

/* ---- clip edit session: changes stay local (preview) and are committed to Live as ONE operation after a pause ---- */

static struct m_clip *ta_selected_clip(void) {   /* the selection's clip: on the selected track (a carry may take it elsewhere) */
    if (ta_sel_track != tp.sel && !es.active) return NULL;
    for (int k = 0; k < song.nc; k++) if (song.c[k].track == ta_sel_track && song.c[k].start == ta_sel_start) return &song.c[k];
    return NULL;
}
static void es_follow(void) {   /* keep the ghost on screen */
    double gs = es_ghost_start(), ge = gs + (es.keep_to - es.keep_from);
    double focus = es_edge_shown() ? (ta_edge == EDGE_START ? gs : ge) : -1;
    if (focus >= 0) { gs = ge = focus; }
    if (ge > ta_start + ta_len) ta_start = ge - ta_len * 0.85;
    if (gs < ta_start) ta_start = gs - ta_len * 0.15;
    ta_clamp();
}
static int song_stale(void);
static int es_begin(int copy) {
    if (es.active) return 1;
    if (song_stale()) return 0;
    struct m_clip *c = ta_selected_clip();
    if (!c) return 0;
    es.active = 1; es.copy = copy; es.track = es.new_track = c->track; es.start = c->start; es.ql_last = 0; es.wheel_auto = 0;
    es.len = c->end - c->start; es.keep_from = 0; es.keep_to = es.len; es.midi = c->midi;
    es.new_start = copy ? c->end : c->start;   /* a copy starts right after the original: Copy, press = duplicate */
    /* how far the edges may grow: MIDI freely; audio only over existing sample material (as in Live) */
    es.min_from = c->midi ? -1e9 : -(c->start_marker > 0 ? c->start_marker : 0);   /* plus: never before bar 1 */
    es.max_to = (c->midi || c->looping || c->content_end < 0) ? 1e9 : c->content_end - c->start_marker;
    if (es.max_to < es.len) es.max_to = es.len;
    if (copy) es_follow();
    model_dirty = 1;
    return 1;
}
static void es_set_edge(double abs_pos) {   /* put the active edge at a song position (the ghost may be moved too) */
    if (ta_edge == EDGE_START) {
        es.keep_from = abs_pos - es.new_start;
        if (es.keep_from < es.min_from) es.keep_from = es.min_from;
        if (es.keep_from < -es.new_start) es.keep_from = -es.new_start;
        if (es.keep_from > es.keep_to - 0.0625) es.keep_from = es.keep_to - 0.0625;
    } else {
        es.keep_to = abs_pos - es.new_start;
        if (es.keep_to > es.max_to) es.keep_to = es.max_to;
        if (es.keep_to < es.keep_from + 0.0625) es.keep_to = es.keep_from + 0.0625;
    }
}
/* one step of the wheel (or of a Q-Link): grid steps that land on the grid like Live; fine = 1/16 steps */
static void es_step(int d, int fine, int coarse) {
    double g = ta_grid(), unit = fine ? fine_step(g) : g, st = coarse ? 4 * g : unit;
    if (ta_trimming()) {
        double cur = es.new_start + (ta_edge == EDGE_START ? es.keep_from : es.keep_to);
        es_set_edge(snap(cur + d * st, unit));
    } else {
        es.new_start = snap(es.new_start + es.keep_from + d * st, unit) - es.keep_from;
        if (es.new_start + es.keep_from < 0) es.new_start = -es.keep_from;
    }
    es_follow(); model_dirty = 1;
}
/* q = 0..3. Move: Q1 4 grid steps, Q2 grid, Q3 1/16 (Q4 free; - / + change the track). Trim: Q1/Q2 start grid / 1/16,
 * Q3/Q4 end. A Q-Link edit is placed on its own a moment after the hand leaves the Q-Links (unless it covers a clip). */
#define QLINK_TICKS_PER_STEP 4   /* raw Q-Link value changes per edit step */
static int es_acc[4];
static void es_commit(void) {   /* place the picked-up clip: ONE operation (and undo step) in Live */
    if (!es.active) return;
    double final_start = es_ghost_start();
    if (es.copy || es.new_track != es.track || es.new_start != es.start || es.keep_from != 0 || es.keep_to != es.len) {
        live_cmd("clip_edit %d %.4f %d %.4f %.4f %.4f %d", es.track, es.start, es.new_track,
                 final_start, es.keep_from, es.keep_to, es.copy);
        struct m_clip *c = ta_selected_clip();   /* optimistic local update until Live's structure arrives */
        if (c && !es.copy) {
            int one = clip_one_loop(c);
            c->track = es.new_track; c->start = final_start; c->end = final_start + (es.keep_to - es.keep_from);
            if (one) {   /* one loop stays one loop: its loop from the start marker to the clip's end */
                c->start_marker += es.keep_from; c->loop_start = c->start_marker; c->loop_end = c->start_marker + (c->end - c->start);
            }
        }
        ta_sel_track = es.new_track; ta_sel_start = final_start;
        if (es.new_track != tp.sel) sel_track(es.new_track);   /* follow the clip to its new track */
    }
    es.active = 0; es.copy = 0; model_dirty = 1;
}
/* placing without the explicit press (leaving the edit, Q-Link pause): never over another clip */
static void ta_warn(int kind) { ta_flash = kind; ta_flash_t = now_s(); model_dirty = 1; }
static int es_commit_auto(void) {
    cp_flush();   /* a region turn waiting for its rest goes first */
    if (!es.active) return 1;
    if (es_overlap()) { ta_warn(FLASH_GHOST); return 0; }
    es_commit();
    return 1;
}
#define ES_QLINK_PLACE_AFTER 0.8
static void es_tick(double t) {
    cp_tick(t);
    if (es.active && es.ql_last > 0 && !qlink_touched && t - es.ql_last > ES_QLINK_PLACE_AFTER) {
        es.ql_last = 0;
        es_commit_auto();
    }
    static int flash_shown;   /* on / off, and a refused carry's ghost blinks while it flashes (draw_es_ghost) */
    int fs = t - ta_flash_t < 0.6 ? 1 + (ta_flash == FLASH_GHOST && fmod(t * 8, 2) < 1) : 0;
    if (fs != flash_shown) { flash_shown = fs; model_dirty = 1; }
}
static int loop_acc[4];
/* a looped clip's loop that ends past the clip: Live's clip shows only its first part, so the script lengthens the clip
 * until the loop's first pass is whole (up to the next clip); the same here until the structure comes */
static void clip_loop_shown(struct m_clip *c) {
    if (!c->looping) return;
    double end = c->start + (c->loop_end - c->start_marker), lim = 1e12;
    for (int k = 0; k < song.nc; k++) {
        const struct m_clip *o = &song.c[k];
        if (o != c && o->track == c->track && o->end > o->start && o->start >= c->end - 1e-6 && o->start < lim) lim = o->start;
    }
    if (end > lim) end = lim;
    if (end > c->end + 1e-6) c->end = end;
}
static void loop_wheel(int d, int fine) {   /* Loop mode: the wheel moves the active loop edge, sent right away */
    struct m_clip *c = ta_selected_clip();
    if (!c) return;
    cp_begin(c, CP_LOOP);
    double g = ta_grid(), st = fine ? fine_step(g) : g, ls = c->loop_start, le = c->loop_end;
    if (ta_edge == EDGE_START) { ls = snap(ls + d * st, st); if (ls < 0) ls = 0; if (ls > le - 0.0625) ls = le - 0.0625; }
    else { le = snap(le + d * st, st); if (le < ls + 0.0625) le = ls + 0.0625; }
    c->loop_start = ls; c->loop_end = le;
    if (!c->looping) { c->start_marker = ls; c->end = c->start + (le - ls); }   /* unlooped: the clip's start / end */
    clip_loop_shown(c);
    cp_set(c, "clip_loop_region %d %.4f %.4f %.4f", c->track, c->start, ls, le);
}
static void clip_loop_toggle(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c) return;
    c->looping = !c->looping; live_cmd("clip_loop %d %.4f %d", c->track, c->start, c->looping); model_dirty = 1;
}
static void loop_to_selected_clip(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c) return;
    live_cmd("loop_start %.4f", c->start); live_cmd("loop_length %.4f", c->end - c->start); live_cmd("loop 1");
    tp.loop_start = c->start; tp.loop_len = c->end - c->start; tp.loop = 1; model_dirty = 1;
}
static void loop_toggle(void) { tp.loop = !tp.loop; live_cmd("loop %d", tp.loop); model_dirty = 1; }

static void es_cancel(void) { es.active = 0; es.copy = 0; model_dirty = 1; }
/* the Song level's carry: the wheel moves it by the bar (Shift: by the beat), Q-Link 4 to the next / previous
 * track that takes clips; Copy again or a wheel press places it, - puts it back. Kept in view. */
static void es_song_show(void) {
    int v = vis_index_of(es.new_track), fit = (OV_H - OV_RULER - 4) / ov_lane(); if (fit < 1) fit = 1;
    if (v >= 0 && v < ov_scroll) ov_scroll = v;
    if (v >= 0 && v >= ov_scroll + fit) ov_scroll = v - fit + 1;
    ov_follow_cursor = 0;
    double gs = es_ghost_start(), ge = gs + (es.keep_to - es.keep_from), vs = ov_vstart(), vl = ov_vlen();
    if (ov_len > 0 && (ge > vs + vl || gs < vs)) { ov_start = gs - vl * 0.25; if (ov_start < 0) ov_start = 0; }   /* zoomed in: follow it */
    model_dirty = 1;
}
static void es_step_song(int d, int fine) {
    double unit = fine ? (tp.den > 0 ? 4.0 / tp.den : 1) : (tp.den > 0 ? tp.num * 4.0 / tp.den : 4);
    es.new_start = snap(es.new_start + es.keep_from + d * unit, unit) - es.keep_from;
    if (es.new_start + es.keep_from < 0) es.new_start = -es.keep_from;
    es_song_show();
}
static void es_track_song(int d) {
    int v = vis_index_of(es.new_track);
    if (v < 0) return;
    for (v += d > 0 ? 1 : -1; v >= 0 && v < ov_nvis; v += d > 0 ? 1 : -1)
        if (song.t[ov_vis[v]].kind == 't') { es.new_track = ov_vis[v]; es_song_show(); return; }
}
static int ta_active(void) { return main_sub == MAIN_TRACK; }
/* The data wheel in the Track view: cycles through the track's clips (Shift: tracks); a press picks the clip up
 * (Select / Move: to move it, Trim: its edge), turning carries it (Shift: 1/16), a press places it. Loop mode: the
 * wheel moves the selected clip's loop edge directly. */
static int ta_owns_wheel(void) { return ta_active(); }
static void ta_cycle(int d) {
    int idx[MAX_CLIPS], n = 0;
    for (int k = 0; k < song.nc && n < MAX_CLIPS; k++)
        if (song.c[k].track == tp.sel && song.c[k].end > song.c[k].start) {
            int j = n++;
            while (j > 0 && song.c[idx[j - 1]].start > song.c[k].start) { idx[j] = idx[j - 1]; j--; }
            idx[j] = k;
        }
    if (!n) { ta_warn(FLASH_LANE); return; }
    int cur = -1;
    for (int i = 0; i < n; i++) if (song.c[idx[i]].track == ta_sel_track && song.c[idx[i]].start == ta_sel_start) cur = i;
    int next;
    if (cur < 0) {   /* nothing selected: start at the first clip in view (from the left or right) */
        next = d > 0 ? 0 : n - 1;
        if (d > 0) { for (int i = 0; i < n; i++) if (song.c[idx[i]].end > ta_start) { next = i; break; } }
        else { for (int i = n - 1; i >= 0; i--) if (song.c[idx[i]].start < ta_start + ta_len) { next = i; break; } }
    } else {
        next = cur + d;
        if (next < 0) next = 0;
        if (next >= n) next = n - 1;
    }
    const struct m_clip *c = &song.c[idx[next]];
    ta_sel_track = c->track; ta_sel_start = c->start;
    if (c->start < ta_start || c->end > ta_start + ta_len) {   /* bring it into view */
        ta_start = c->start - ta_len * 0.15;
        if (c->end - c->start > ta_len * 0.8) ta_start = c->start - ta_len * 0.05;
        ta_clamp();
    }
    model_dirty = 1;
}
/* the wheel: Select = the track's clips (Shift: tracks); Edit = the sub-mode on the selected clip (Shift: 1/16), placed
 * on its own once the wheel rests (as a Q-Link edit), never over another clip (red: a press places, - cancels) */
static void ta_wheel(int d, int shift) {
    if (es.active) { es_step(d, shift, 0); if (es.wheel_auto) es.ql_last = now_s(); else es.ql_last = 0; return; }
    if (ta_mode == TA_EDIT) {
        if (!ta_selected_clip()) { ta_warn(FLASH_LANE); return; }
        if (ta_sub == TS_LOOP_START || ta_sub == TS_LOOP_END) { loop_wheel(d, shift); return; }
        if (!es_begin(0)) return;
        es.wheel_auto = 1; es_step(d, shift, 0); es.ql_last = now_s();
        return;
    }
    if (shift) { ov_wheel(d, 0); return; }                    /* Shift + wheel: tracks */
    ta_cycle(d);
}
/* wheel press: place a carried / pending clip; in Select, Edit on the selected clip (the clip opens by a double
 * tap, Sample Edit or the action row's Open) */
static void ta_press(void) {
    if (cp.on && !cp.sent) { cp_flush(); return; }   /* a region turn: placed now */
    if (es.active) { es_commit(); return; }
    if (!ta_selected_clip()) { ta_warn(FLASH_LANE); return; }
    if (ta_mode == TA_SELECT) { ta_mode = TA_EDIT; model_dirty = 1; }
}


/* ---- actions on the selected clip ---- */
/* Copy: pick up a copy (it starts right after the original); Copy again or a wheel press places it, so Copy Copy =
 * duplicate. Copy while moving turns the move into a copy. */
static void clip_dup(void) {
    if (es.active && es.copy) { es_commit(); return; }
    if (es.active) { es.copy = 1; es.wheel_auto = 0; es.ql_last = 0; model_dirty = 1; return; }
    if (ta_mode == TA_EDIT) ta_set_sub(TS_MOVE);
    es_begin(1);
}
static void clip_delete(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c) return;
    live_cmd("clip_delete %d %.4f", c->track, c->start);
    c->end = c->start; ta_sel_track = -1; ta_sel_start = -1; model_dirty = 1;   /* optimistic: gone */
}
static void clip_split(void) {   /* at the playhead: the selected clip, else the clip under the playhead on the selected track */
    struct m_clip *c = ta_selected_clip();
    if (!c || tp.pos <= c->start || tp.pos >= c->end) {
        c = NULL;
        for (int k = 0; k < song.nc; k++)
            if (song.c[k].track == tp.sel && tp.pos > song.c[k].start && tp.pos < song.c[k].end) c = &song.c[k];
    }
    if (c) live_cmd("clip_split %d %.4f %.4f", c->track, c->start, tp.pos);
    model_dirty = 1;
}
