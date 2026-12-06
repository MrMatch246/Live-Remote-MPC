/* view_clip.c: Clip (Step Seq; Sample Edit; double tap / wheel press on a clip in Song), the lower pane.
 *
 * Tabs in the action row: Notes (MIDI: the piano roll, pianoroll.c) or Audio (audio: waveform, warp markers, loop,
 * start / end: views.c's clip view), and Clip (loop, start / end, name; the Q-Links edit them).
 * Step Seq never does nothing: the selected clip; else the clip under the playhead on the selected track; else an empty
 * one-bar step grid at the playhead's bar, in Draw, that becomes a MIDI clip in Live with its first step (pr_open_draft).
 * Notes: wheel = notes (Shift: fine), wheel press = commit the edits, Q-Links = position, pitch, length, velocity of
 * the selection; Copy = duplicate the selection, Erase = delete it, + = add a note; touch: the piano roll's own
 * (tap, band select, drag, pinch). - leaves the clip (its edits go to Live as one undo step). */

enum { CL_NOTES, CL_AUDIO, CL_PROPS };
static int cl_tab = CL_NOTES, cl_midi = 1;

static int cl_slot_track = -1, cl_slot_scene;   /* a Session clip to open (double tap in Session) */
static int cl_open(void) {   /* the clip Step Seq lands in; 0: none yet */
    if (cl_slot_track >= 0) {   /* from Session: that slot's clip */
        int t = cl_slot_track; cl_slot_track = -1;
        if (pr_open_slot(t, cl_slot_scene)) { cl_midi = 1; if (cl_tab == CL_AUDIO) cl_tab = CL_NOTES; return 1; }
    }
    if (pr_open_clip()) { cl_midi = 1; if (cl_tab == CL_AUDIO) cl_tab = CL_NOTES; return 1; }
    cv_pick();
    if (cv_audio()) { cl_midi = 0; if (cl_tab == CL_NOTES) cl_tab = CL_AUDIO; return 1; }
    return 0;
}
static void cl_enter(void) {
    if (cl_open()) return;
    if (tp.sel < 0 || tp.sel >= song.nt || song.t[tp.sel].kind != 't') { ui_flash("No track"); return; }
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4;   /* an empty one-bar grid at the playhead's bar, in Draw */
    if (pr_open_draft(tp.sel, floor(tp.pos / bar) * bar, bar)) { cl_midi = 1; cl_tab = CL_NOTES; pr_mode = PRM_DRAW; }
}
static const struct viewdef vw_song;
/* the one selection: when the selected track changes elsewhere (Live, the Mixer, the device page's track list), the
 * Clip view follows it to that track's clip (its selected one, else the one under the playhead); a track without one
 * shows its Track level instead (one level up, not a history step) */
static void cl_follow(void) {
    int shown = pr_is_open() ? pr.track : !cl_midi && cv_clip() ? cv_clip()->track : -1;
    if (shown < 0 || tp.sel < 0 || tp.sel >= song.nt || tp.sel == shown) return;
    if (pr_is_open()) pr_close();   /* pending edits go to Live */
    if (cl_open()) { model_dirty = 1; return; }
    sg_open_track_at(-1);
    ui_replace(&vw_song);
}
static void cl_tick(double t) {
    (void)t;
    if (ui_view_shown(&vw_clip)) cl_follow();
}
static void cl_leave(void) {
    if (pr_is_open()) pr_close();   /* pending edits go to Live */
}

/* Live's notation: a position bars.beats.sixteenths from 1 (11.1.1), a length from 0 (9.0.0) */
static void cl_bbs(double beats, int is_len, char *b, size_t n) {
    double beat = tp.den > 0 ? 4.0 / tp.den : 1, bar = beat * (tp.num > 0 ? tp.num : 4);
    int neg = beats < 0; if (neg) beats = -beats;
    int br = (int)floor(beats / bar + 1e-9); double r = beats - br * bar;
    int bt = (int)floor(r / beat + 1e-9); r -= bt * beat;
    int sx = (int)floor(r / (beat / 4) + 1e-6);
    snprintf(b, n, "%s%d.%d.%d", neg ? "-" : "", br + !is_len, bt + !is_len, sx + !is_len);
}

/* ---- the Clip tab: the clip's region ---- */
/* Live's own fields: looped, the loop brace (start, length) and the start marker (where play begins); unlooped, the
 * clip's start and end, which Live keeps as loop_start / loop_end (its start / end markers cannot be set then), and
 * the arrangement length follows them. Fields that do not apply are shown dim and the Q-Link does nothing. */
static void cl_region(const struct m_clip *c, double v[4], int live[4]) {
    v[0] = c->loop_start; v[1] = c->loop_end - c->loop_start;
    v[2] = c->looping ? c->start_marker : c->loop_start;
    v[3] = c->looping ? c->start_marker + (c->end - c->start) : c->loop_end;
    live[0] = live[1] = c->looping; live[2] = 1; live[3] = !c->looping;
}
static struct m_clip *cl_clip(void) {
    if (pr_is_open()) {
        for (int i = 0; i < song.nc; i++) if (song.c[i].track == pr.track && fabs(song.c[i].start - pr.clip_start) < 1e-3) return &song.c[i];
        return NULL;
    }
    return cv_clip();
}
static void cl_draw_props(int x, int y, int w, int h) {
    fill(x, y, w, h, THEME_BG);
    struct m_clip *c = cl_clip();
    if (!c) return;
    char b[96];
    fill(x + 20, y + 20, 8, 40, c->color);
    text_fit(&font_book19, x + 40, y + 20, c->name[0] ? c->name : "Clip", 0xFFFFFF, w - 60);
    char at[32]; cl_bbs(c->start, 0, at, sizeof at);
    snprintf(b, sizeof b, "%s   at %s", c->midi ? "MIDI" : "Audio", at);
    text(&font_light19, x + 40, y + 46, b, 0x989A98);
    static const char *lbl[4] = {"Loop start", "Loop length", "Start", "End"};
    double v[4]; int live[4]; cl_region(c, v, live);
    int cw = (w - 40) / 4;
    for (int i = 0; i < 4; i++) {
        int cx = x + 20 + i * cw;
        text(&font_light19, cx, y + 96, lbl[i], 0x989A98);
        cl_bbs(v[i], i == 1, b, sizeof b);
        text(&font_xlight37, cx, y + 120, b, live[i] ? 0xE6E6E6 : 0x5D5D5D);
    }
    text(&font_light19, x + 20, y + 180, c->looping ? "Loop on" : "Loop off", c->looping ? 0xC8A040 : 0x5D5D5D);
}

/* the message line: which clip is open: arrangement "Bass 1 · Bass Loop 3 · bar 9–13", Session "· Scene 3",
 * a Step Seq draft not in Live yet "· New clip · bar 5–6" */
static int cl_context(char *b, size_t n) {
    if (pr_is_open()) {
        if (pr.clip_start < 0) {   /* a Session clip: its slot */
            int scene = (int)lround(-pr.clip_start) - 1;
            return clip_context(pr.track, ss_slot_name(pr.track, scene), 0, 0, scene, b, n);
        }
        struct m_clip *c = cl_clip();
        if (c) return clip_context(c->track, c->name, c->start, c->end, -1, b, n);
        return clip_context(pr.track, "New clip", pr.clip_start, pr.clip_start + pr.length, -1, b, n);
    }
    struct m_clip *c = cv_clip();
    return c ? clip_context(c->track, c->name, c->start, c->end, -1, b, n) : 0;
}
/* ---- drawing less (the MPC's CPU): the playhead's columns and the damage of what the pane shows ----
 * The pane shows one of four things (cl_mode): the Clip tab, the piano roll, the audio editor or nothing (a MIDI clip
 * not open yet). Another one, or another clip, is the whole pane; inside one, the piano roll and the audio editor say
 * what changed (pianoroll.c pr_damage, views.c cv_damage); the Clip tab is drawn again when its numbers change. */
struct cl_mode { int tab, midi, open, track; double start; };
static struct cl_mode cl_mode_now(void) {
    struct cl_mode m; memset(&m, 0, sizeof m);
    m.tab = cl_tab; m.midi = cl_midi; m.open = pr_is_open();
    if (cl_midi && m.open) { m.track = pr.track; m.start = pr.clip_start; } else if (!cl_midi) { m.track = cv_track; m.start = cv_start; }
    return m;
}
static struct cl_mode cl_seen_mode; static int cl_seen_ok; static uint32_t cl_seen_props;
static int cl_y, cl_h;   /* the pane as last drawn */
static uint32_t cl_props_key(void) {   /* everything the Clip tab draws (and its geometry) */
    uint32_t h = 2166136261u;
    struct m_clip *c = cl_clip();
    struct { double start, end, ls, le, sm; int looping, midi, num, den, y0, y1; uint32_t color; } k;
    memset(&k, 0, sizeof k);
    k.num = tp.num; k.den = tp.den; k.y0 = cl_y; k.y1 = cl_y + cl_h;
    if (c) { k.start = c->start; k.end = c->end; k.ls = c->loop_start; k.le = c->loop_end; k.sm = c->start_marker; k.looping = c->looping; k.midi = c->midi; k.color = c->color; }
    h = pr_fnv(h, &k, sizeof k);
    return c ? pr_fnv(h, c->name, strlen(c->name)) : h;
}
static void cl_note_mode(void) { cl_seen_mode = cl_mode_now(); cl_seen_ok = 1; if (cl_tab == CL_PROPS) cl_seen_props = cl_props_key(); }
static int cl_damage(int (*r)[4], int max) {
    struct cl_mode m = cl_mode_now();
    int same = cl_seen_ok && !memcmp(&m, &cl_seen_mode, sizeof m);
    cl_seen_mode = m; cl_seen_ok = 1;
    if (cl_tab == CL_PROPS) { uint32_t k = cl_props_key(), was = cl_seen_props; cl_seen_props = k; return same && k == was ? 0 : -1; }
    int n = cl_midi ? (m.open ? pr_damage(r, max) : 0) : cv_damage(r, max);   /* asked either way: it notes the state */
    return same ? n : -1;
}
static int cl_ph_rect(int *r) {
    if (cl_tab == CL_PROPS) return 0;
    if (cl_midi) return pr_is_open() && pr_ph_rect(r);
    return cv_ph_rect(r);
}
static const struct viewdef vw_clip;
static void pr_changed(void) { ui_dirty_view(&vw_clip); }
static void cv_changed(void) { ui_dirty_view(&vw_clip); }
/* ---- the view ---- */
static void cl_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    cl_y = y; cl_h = h;
    if (!ui_region_on) cl_note_mode();
    if (cl_tab == CL_PROPS) { cl_draw_props(x, y, w, h); return; }
    if (cl_midi && pr_is_open()) { pr_vy0 = y; pr_vy1 = y + h; pr_draw(); return; }
    lower_y = y; status_y = y + h;
    if (!cl_midi) draw_clip_view(); else fill(x, y, w, h, THEME_BG);
}
static void cl_wheel(int d, int shift) {
    if (cl_tab == CL_PROPS) return;
    if (cl_midi) pr_wheel(d, shift); else cv_wheel(d, shift);
}
static void cl_press(void) { if (cl_midi) pr_press(); else cv_press(); }
static int cl_audio_shown(void) { return !cl_midi && cl_tab == CL_AUDIO; }   /* lrmpc.c: touch on the waveform */
static int cl_notes_shown(void) { return cl_midi && cl_tab == CL_NOTES; }   /* lrmpc.c: touch on the piano roll */
static int cl_back(void) {   /* - : an edit mode of the notes (Move, Length, Velocity: entered by a press or the long
                                 press, the wheel edits) back to Select, as - leaves Track level's Edit; Draw is a tool
                                 chosen on the row and stays; else the clip is left (the history goes back; leave commits) */
    if (cl_notes_shown() && pr.open && (pr_mode == PRM_MOVE || pr_mode == PRM_LENGTH || pr_mode == PRM_VEL)) {
        pr_commit(); pr_mode = PRM_SELECT; pr_changed(); return 1;
    }
    return 0;
}
static void k_quantize(void);   /* ui.c: TC */
enum { CLA_TAB_MAIN, CLA_TAB_PROPS, CLA_QUANTIZE, CLA_FOLD, CLA_KEY, CLA_MODE, CLA_LOOP };
static int cl_actions(struct uiact *a, int max) {
    int n = 0;
#define CL_ADDG(i, g, ar, on_, lbl) do { if (n < max) { a[n].id = i; a[n].arg = ar; a[n].grp = g; a[n].on = on_; snprintf(a[n].label, sizeof a[n].label, "%s", lbl); n++; } } while (0)
#define CL_ADD(i, on_, lbl) CL_ADDG(i, 0, 0, on_, lbl)
    CL_ADD(CLA_TAB_MAIN, cl_tab != CL_PROPS, cl_midi ? "Notes" : "Audio");
    CL_ADD(CLA_TAB_PROPS, cl_tab == CL_PROPS, "Clip");
    if (cl_midi && cl_tab != CL_PROPS) {
        /* what the wheel and a finger do to the notes: one group, the mode lit (- goes back to Select) */
        static const char *const mn[] = {"Select", "Move", "Length", "Velocity", "Draw"};
        static const int mv[] = {PRM_SELECT, PRM_MOVE, PRM_LENGTH, PRM_VEL, PRM_DRAW};
        for (int k = 0; k < 5; k++) CL_ADDG(CLA_MODE, 1, mv[k], pr_mode == mv[k], mn[k]);
        CL_ADD(CLA_QUANTIZE, 0, "Quantize");
        CL_ADD(CLA_FOLD, pr_fold, "Fold");
        CL_ADD(CLA_KEY, pr_key_on(), "Key");
    }
    if (cl_tab == CL_PROPS) { struct m_clip *c = cl_clip(); CL_ADD(CLA_LOOP, c && c->looping, "Loop"); }
#undef CL_ADD
#undef CL_ADDG
    return n;
}
static void cl_action(int id, int arg) {
    (void)arg;
    switch (id) {
    case CLA_TAB_MAIN: cl_tab = cl_midi ? CL_NOTES : CL_AUDIO; break;
    case CLA_TAB_PROPS: cl_tab = CL_PROPS; break;
    case CLA_QUANTIZE: k_quantize(); break;   /* = TC (ui.c) */
    case CLA_FOLD: pr_fold = !pr_fold; pr_build_rows(); break;
    case CLA_KEY: key_view_set(!pr_key_on()); break;   /* a view (linked: the pads' In Key too); Live's Scale Mode is the Tempo / Notes pages' */
    case CLA_MODE: pr_commit(); pr_mode = pr_mode == arg && arg != PRM_SELECT ? PRM_SELECT : arg; pr_changed(); break;   /* lit again: Select */
    case CLA_LOOP: { struct m_clip *c = cl_clip(); if (c) { c->looping = !c->looping; live_cmd("clip_loop %d %.4f %d", c->track, c->start, c->looping); } break; }
    }
    model_dirty = 1;
}
/* Q-Links: Notes = position, pitch, length, velocity of the selection; Clip = loop start, loop length, start, end */
static void cl_qlinks(struct uiql *q) {
    static const char *nl[4] = {"Position", "Pitch", "Length", "Velocity"}, *cl[4] = {"Loop start", "Loop length", "Start", "End"};
    if (cl_tab == CL_PROPS) {
        struct m_clip *c = cl_clip();
        if (!c) return;
        double v[4]; int live[4]; cl_region(c, v, live);
        for (int i = 0; i < 4; i++) {
            q[i].valid = 1; q[i].col = live[i] ? c->color : 0x5D5D5D; snprintf(q[i].name, sizeof q[i].name, "%s", cl[i]);
            cl_bbs(v[i], i == 1, q[i].value, sizeof q[i].value); q[i].v = 0.5;
        }
        return;
    }
    if (!cl_midi || !pr_is_open()) return;
    int k = -1; for (int i = 0; i < pr.n; i++) if (pr.nt[i].sel) { k = i; break; }
    uint32_t col = tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].color : 0xC8A040;
    for (int i = 0; i < 4; i++) {
        q[i].valid = 1; q[i].col = col; snprintf(q[i].name, sizeof q[i].name, "%s", nl[i]);
        if (k < 0) { snprintf(q[i].value, sizeof q[i].value, "-"); continue; }
        const struct pr_note *n = &pr.nt[k];
        switch (i) {
        case 0: cl_bbs(n->start, 0, q[i].value, sizeof q[i].value); q[i].v = pr.length > 0 ? n->start / pr.length : 0; break;
        case 1: pr_note_name(n->pitch, q[i].value, sizeof q[i].value); q[i].v = n->pitch / 127.0; break;
        case 2: cl_bbs(n->dur, 1, q[i].value, sizeof q[i].value); q[i].v = n->dur / 4 > 1 ? 1 : n->dur / 4; break;
        case 3: snprintf(q[i].value, sizeof q[i].value, "%d", n->vel); q[i].v = n->vel / 127.0; break;
        }
    }
}
static void cl_qturn(int q, int d, int fine) {
    if (cl_tab == CL_PROPS) {
        struct m_clip *c = cl_clip();
        if (!c) return;
        double v[4]; int live[4]; cl_region(c, v, live);
        if (q < 0 || q > 3 || !live[q]) return;
        double step = (fine ? 0.25 : 1.0) * d, ls = c->loop_start, le = c->loop_end;
        if (c->looping && q == 2) {   /* the start marker, inside the clip's content */
            double sm = c->start_marker + step;
            if (sm < -1e3 || sm >= le) return;
            c->start_marker = sm; live_cmd("clip_region %d %.4f start %.4f", c->track, c->start, sm);
            ui_dirty_view(&vw_clip);
            return;
        }
        if (q == 0) { ls += step; le += step; } else if (q == 1 || q == 3) le += step; else ls += step;   /* unlooped: start / end */
        if (le - ls < 0.25 || ls < -1e3) return;
        c->loop_start = ls; c->loop_end = le;
        if (!c->looping) { c->start_marker = ls; c->end = c->start + (le - ls); }   /* the arrangement follows */
        live_cmd("clip_region %d %.4f loop %.4f %.4f", c->track, c->start, ls, le);
        ui_dirty_view(&vw_clip);
        return;
    }
    if (cl_midi && pr_is_open()) pr_edit(q, d, fine);
}
static void cl_add(void) { if (cl_midi && pr_is_open()) pr_add_note(0); else if (!cl_midi) cv_add_marker(); }
static void cl_copy(void) { if (cl_midi && pr_is_open()) pr_duplicate(); }
/* Erase / Shift + Copy: the selected notes, after the confirm sheet (Settings > Confirm deleting); a warp marker at once */
static void cl_notes_gone(int key) {
    int n = 0; for (int i = 0; i < pr.n; i++) n += pr.nt[i].sel;
    if (!n) { ui_flash("No notes selected"); return; }
    struct m_clip *c = cl_clip();
    char q[160]; snprintf(q, sizeof q, "Delete %d note%s of %.60s?", n, n == 1 ? "" : "s", c && c->name[0] ? c->name : "the clip");
    ui_confirm(q, key, pr_erase);
}
static void cl_erase(void) { if (cl_midi && pr_is_open()) cl_notes_gone(UIC_ERASE); else if (!cl_midi) cv_erase(); }
static void cl_del(void) { if (cl_midi && pr_is_open()) cl_notes_gone(UIC_DELETE); else if (!cl_midi) cv_erase(); }

/* Session's double tap (view_session.c): open the slot's clip here */
#define HAVE_CLIP_SESSION 1
static void ss_select(int track, int scene);
static const struct viewdef vw_clip;
static void open_clip_session(int track, int scene) {
    ss_select(track, scene);
    cl_slot_track = track; cl_slot_scene = scene;
    if (ui_focused_is(&vw_clip)) { if (pr_is_open()) pr_close(); cl_open(); model_dirty = 1; }
    else ui_go(&vw_clip);
}

/* Help: one set per tab; "Wheel", "Copy", ... are what Help's Keys page shows for those keys */
static const char *const cl_help_notes[] = {
    "=Clip: Notes", "",
    "#On the screen", "",
    "Tap", "a note: select it (Shift: in or out of the selection); empty space: select none",
    "Drag a note", "move the selected notes: time on the grid (Shift: fine), pitch by rows",
    "Drag an edge", "a note's start or end: the selected notes' length",
    "Drag on empty space", "a box: the notes in it are selected (Shift: added)",
    "Two fingers", "pinch: sideways the time, up / down the rows; drag: scroll",
    "Long press", "a note: Velocity or Length (that mode), Duplicate",
    "#Wheel and keys", "",
    "Step Seq", "this view: the selected clip, else the one under the playhead, else a new one-bar clip in Draw",
    "Wheel", "Select, Draw: the notes in time order; Move, Length, Velocity: that of the selected notes (Shift: fine)",
    "Shift + wheel", "scroll the rows (pitch)",
    "Wheel press", "Select with notes selected: Move; with edits waiting: send them to Live now",
    "-", "Move, Length, Velocity: back to Select; else back (the edits go to Live)",
    "+", "add a note after the selected one, at its pitch",
    "Copy", "duplicate the selected notes right after themselves",
    "Erase", "delete the selected notes (on release; asks first)",
    "Shift + Copy", "delete the selected notes (asks first)",
    "TC", "quantize the selected notes, else the whole clip",
    "Pads", "Steps: 16 sixteenths of the last pitch played; a tap adds or removes that note",
    "Pad Bank A-D", "the bar the steps show (bars 1-4 from the loop start)",
    "#Q-Links", "",
    "Q-Links", "Position, Pitch, Length, Velocity of the selected notes (Shift: fine)",
    "#Action row", "",
    "Notes, Clip", "the tabs: the notes, the clip's loop, start and end",
    "Quantize", "as TC",
    "Fold", "only the pitches that have notes",
    "Key", "only the Set's scale (with Settings > Pads follow Key also the pads' In Key)",
    "Select ... Draw", "the mode, lit: Select; Move, Length, Velocity (the wheel and a drag on a note change that); Draw (a tap adds or removes a note); a lit one again: Select",
    NULL};
static const char *const cl_help_audio[] = {
    "=Clip: Audio", "",
    "#On the screen", "",
    "Drag a warp marker", "move it on the grid (Shift: finer); placed when let go",
    "#Wheel and keys", "",
    "Sample Edit", "this view: the selected clip, else the track's clip nearest the playhead",
    "Wheel", "the warp markers; one picked up: move it (Shift: fine)",
    "Wheel press", "pick up the selected warp marker; again: place it",
    "-", "back",
    "+", "add a warp marker after the selected one (else at the playhead)",
    "Erase", "delete the selected warp marker (no question)",
    "Shift + Copy", "delete the selected warp marker (no question)",
    "TC", "quantize the clip",
    "#Q-Links", "",
    "Q-Links", "none here; the Clip tab has the loop, start and end",
    "#Action row", "",
    "Audio, Clip", "the tabs: the waveform, the clip's loop, start and end",
    NULL};
static const char *const cl_help_props[] = {
    "=Clip: Clip", "",
    "Q-Links", "Loop start, Loop length, Start, End (by the beat; Shift: 1/16); what does not apply is dim",
    "Loop", "the clip's loop on / off: looped, Loop start / length and Start; unlooped, Start and End",
    "Notes, Audio", "back to the notes or the waveform",
    "Pads", "a MIDI clip: Steps, as in Notes",
    "-", "back",
    NULL};
static const char *const *cl_help_now(void) {
    return cl_tab == CL_PROPS ? cl_help_props : cl_midi ? cl_help_notes : cl_help_audio;
}
static const struct viewdef vw_clip = {
    .help = cl_help_notes, .help_now = cl_help_now,
    .name = "Clip", .key = "Step Seq", .pane = UI_LOWER,
    .draw = cl_draw, .legacy_touch = 1, .wheel = cl_wheel, .press = cl_press,
    .actions = cl_actions, .action = cl_action, .qlinks = cl_qlinks, .qturn = cl_qturn,
    .enter = cl_enter, .leave = cl_leave, .tick = cl_tick, .back = cl_back,
    .add = cl_add, .copy = cl_copy, .erase = cl_erase, .del = cl_del, .context = cl_context,
    .ph_rect = cl_ph_rect, .damage = cl_damage,
};
