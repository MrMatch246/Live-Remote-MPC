/* view_song.c: Song (Main) in the lower pane, two levels:
 * Song = every track x the whole song (overview.c's arrangement); Track = the selected track large with its clips
 * and automation (overview.c's Track level). Levels, not modes: wheel press opens one level down (a group unfolds,
 * a track opens in Track, a clip in Clip), - goes up. Touch: overview.c's own (tap selects, drags, pinch zooms,
 * long press = the object's menu); a double tap on a clip opens it.
 * Copy picks the selected clip up (carry; wheel press or Copy places it), Shift + Copy deletes it, Erase clears its
 * notes (an audio clip refuses). Q-Links: time, zoom, lane height, tracks (scroll and zoom, the view's main
 * navigation); the Track bank (volume, pan, sends) comes with the Mixer's data. */

static const struct viewdef vw_clip;   /* view_clip.c */
static void sg_add(void);            /* addlist.c: + = the Add list (MIDI / audio / return track) */
static double sg_tap_t; static int sg_tap_track = -1; static double sg_tap_start = -1;
static void sg_open_at(double beat);
static void sg_on_tap(int x, int y) {   /* overview.c's main_tap, after it selected: a second tap on the same thing opens it */
    double t = now_s(), beat = -1;
    struct m_clip *c = NULL;
    int on_lane = 1;   /* the tap was on what opens: a clip (Track level: the main lane's), a lane or a name */
    if (main_sub == MAIN_TRACK) {   /* only the selected clip under the finger (main_tap_sel selected it): never the
                                       ruler or a neighbour strip; in the Automation Mode the envelope is drawn over the
                                       clips, which open as always */
        int ry0, main_h; ta_layout(&ry0, &main_h);
        double b = ta_beat_at(x);
        struct m_clip *sc = ta_selected_clip();
        on_lane = y >= ry0 + TA_NEIGH && y < ry0 + TA_NEIGH + main_h;
        if (on_lane && sc && b >= sc->start && b < sc->end) c = sc;
    } else {   /* Song: the clip under the finger, if it is the selected track's own (not a folded group's child) */
        int tr, k;
        on_lane = y >= OV_Y + OV_RULER;   /* the ruler is the playhead's and the time selection's */
        if (on_lane && ov_hit(x, y, &tr, &k, &beat) && k >= 0 && song.c[k].track == tp.sel) c = &song.c[k];
    }
    if (!on_lane) { sg_tap_t = 0; return; }
    int track = tp.sel; double start = c ? c->start : -1;
    int same = t - sg_tap_t < 0.4 && track == sg_tap_track && fabs(start - sg_tap_start) < 1e-3;
    sg_tap_t = t; sg_tap_track = track; sg_tap_start = start;
    if (!same) return;
    sg_tap_t = 0;
    if (c) {   /* a clip: its editor (from Song too; - comes back to where the tap was); Track level, on its name bar: Edit */
        if (main_sub == MAIN_TRACK) {
            int ry0, main_h; ta_layout(&ry0, &main_h);
            int top = ry0 + TA_NEIGH + 2;
            int nb = ta_mode == TA_EDIT ? TA_NAME_H_EDIT : TA_NAME_H;
            if (y >= top - 6 && y < top + nb + 6) { if (es_commit_auto()) { ta_mode = TA_EDIT; model_dirty = 1; } return; }
        }
        if (main_sub != MAIN_TRACK) { ta_sel_track = c->track; ta_sel_start = c->start; }
        ui_go(&vw_clip);
    } else if (main_sub != MAIN_TRACK) sg_open_at(beat);
}
static int sg_track_level(void) { return main_sub == MAIN_TRACK; }
static const char *ss_scene_name(int idx);   /* view_session.c: the scene's name, "" none / not known */
static const char *ss_slot_name(int track, int scene);   /* view_session.c: a slot's clip name, "" not known */
/* a song position as Live writes it, as short as it can be: 9, 9.3, 9.3.2 (bars from 1) */
static void song_pos_text(double beats, char *b, size_t n) {
    double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bt = tp.den > 0 ? 4.0 / tp.den : 1;
    if (beats < 0) beats = 0;
    int bar = (int)floor(beats / bl + 1e-6); double r = beats - bar * bl; if (r < 0) r = 0;
    int beat = (int)floor(r / bt + 1e-6); r -= beat * bt;
    int six = (int)floor(r / (bt / 4) + 1e-6);
    if (beat == 0 && six == 0 && r < 1e-3) snprintf(b, n, "%d", bar + 1);
    else if (six == 0 && r < 1e-3) snprintf(b, n, "%d.%d", bar + 1, beat + 1);
    else snprintf(b, n, "%d.%d.%d", bar + 1, beat + 1, six + 1);
}
/* which clip: "Bass 1 · Bass Loop 3 · bar 9–13" for an arrangement clip, "Bass 1 · Hook ·
 * Scene 3" for a Session clip (the scene's name when it has one); the message line shortens it in the middle */
static int clip_context(int track, const char *name, double start, double end, int scene, char *b, size_t n) {
    if (track < 0 || track >= song.nt) return 0;
    char place[64];
    if (scene >= 0) {
        const char *sn = ss_scene_name(scene);
        if (sn[0]) snprintf(place, sizeof place, "%s", sn); else snprintf(place, sizeof place, "Scene %d", scene + 1);
    } else {
        char a[16], z[16]; song_pos_text(start, a, sizeof a); song_pos_text(end, z, sizeof z);
        snprintf(place, sizeof place, "bar %s\xE2\x80\x93%s", a, z);
    }
    snprintf(b, n, "%s \xC2\xB7 %s \xC2\xB7 %s", song.t[track].name, name && name[0] ? name : "Clip", place);
    return 1;
}
static int sg_context(char *b, size_t n) {   /* the selected clip (Song and Track level) */
    struct m_clip *c = ta_selected_clip();
    return c && c->track == tp.sel ? clip_context(c->track, c->name, c->start, c->end, -1, b, n) : 0;
}
/* the playhead's rectangle as the Song draws it now (draw_overview, draw_track_arr), inside the pane; 0: off screen */
static int sg_ph_rect(int *r) {
    if (!have_structure) return 0;
    int px;
    if (main_sub == MAIN_OVERVIEW) { px = ov_x(tp.pos); if (px < OV_NAMES) return 0; }
    else { ta_clamp(); px = (int)((tp.pos - ta_start) * (SW / ta_len)); if (px < 0) return 0; }
    if (px >= SW) return 0;
    r[0] = px; r[1] = OV_Y; r[2] = px + 2 > SW ? SW : px + 2; r[3] = OV_Y + OV_H;
    return 1;
}
static void sg_draw(int x, int y, int w, int h, int focused) {
    (void)x; (void)w;
    lower_y = y; status_y = y + h;
    draw_main(focused);
    if ((ov_tsel_on || ov_tsel_drag) && !sg_track_level()) {   /* the time selection over every lane, the ruler lit */
        double a = ov_tsel_a < ov_tsel_b ? ov_tsel_a : ov_tsel_b, b = ov_tsel_a < ov_tsel_b ? ov_tsel_b : ov_tsel_a;
        int x0 = ov_x(a), x1 = ov_x(b);
        if (x0 < OV_NAMES) x0 = OV_NAMES; if (x1 > SW) x1 = SW;
        int bx0 = x0 < clx0 ? clx0 : x0, bx1 = x1 > clx1 ? clx1 : x1;   /* inside the clip (a region redraw) */
        for (int yy = y < cly0 ? cly0 : y; yy < y + h && yy < cly1; yy++) for (int xx = bx0; xx < bx1; xx++)
            canvas[yy][xx] = blend(canvas[yy][xx], 0xC8A040, yy < y + OV_RULER ? 120 : 34);
        fill(x0, y, 2, h, 0xC8A040); fill(x1 - 2, y, 2, h, 0xC8A040);
        mark(x0, y, x1, y + h);
    }
}
/* Copy: with a time selection its clips are copied right after it on every track ("Copy clips after": Live cannot
 * insert time or copy track automation, so the script refuses when that space holds anything); else the selected clip
 * is picked up (carry) */
static void sg_copy(void) {
    if (ov_tsel_on && !sg_track_level()) { live_cmd("section_dup %.4f %.4f all", ov_tsel_a, ov_tsel_b); return; }
    clip_dup();
}
static int sg_tsel_loop(void) {   /* Loop = the time selection (Sampler) */
    if (!ov_tsel_on || sg_track_level()) return 0;
    live_cmd("loop_start %.4f", ov_tsel_a); live_cmd("loop_length %.4f", ov_tsel_b - ov_tsel_a); live_cmd("loop 1");
    tp.loop_start = ov_tsel_a; tp.loop_len = ov_tsel_b - ov_tsel_a; tp.loop = 1; model_dirty = 1;
    return 1;
}
static const char *sg_title(void) { return sg_track_level() ? "Track" : "Song"; }
static void sg_wheel(int d, int shift) {
    if (es.active && !sg_track_level()) { es_step_song(d, shift); return; }   /* Song: a carry moves by the bar (Shift: beat) */
    if (ta_owns_wheel()) ta_wheel(d, shift); else ov_wheel(d, shift);
}
/* Track level, opened on the selection: the track's selected clip, else the given time (a double tap's), else the
 * playhead, kept in view at the level's zoom */
static void sg_open_track_at(double beat) {
    main_sub = MAIN_TRACK;
    struct m_clip *c = ta_selected_clip();
    if (c) {
        if (c->start < ta_start || c->end > ta_start + ta_len) {
            ta_start = c->start - ta_len * 0.15;
            if (c->end - c->start > ta_len * 0.8) ta_start = c->start - ta_len * 0.05;
        }
    } else {
        double b = beat >= 0 ? beat : tp.pos;
        if (b < ta_start || b > ta_start + ta_len * 0.95) ta_start = b - ta_len * 0.25;
    }
    ta_clamp();
    model_dirty = 1;
}
static void sg_open_track(void) { sg_open_track_at(-1); }
static int sg_group_sel(void) { return tp.sel >= 0 && tp.sel < song.nt && song.t[tp.sel].kind == 'g'; }
static void sg_open_at(double beat) {   /* Song level: one level down. A folded group unfolds (its tracks are its
                                             inside), any other track opens its Track level; never a toggle (folding
                                             is the action row's Fold) */
    if (sg_group_sel() && song.t[tp.sel].fold) ov_set_fold(tp.sel, 0);
    else if (tp.sel >= 0 && tp.sel < song.nt) sg_open_track_at(beat);
}
static void sg_open(void) { sg_open_at(-1); }
static void sg_press(void) {   /* commit: place a carry; open one level down; Track level: Edit on the selected clip */
    if (es.active) { ta_press(); return; }
    if (!sg_track_level()) { sg_open(); return; }
    ta_press();
}
static void k_automation(void);   /* ui.c: the Automation Mode on / off */
static int sg_back(void) {
    if (es.active) { es_cancel(); return 1; }                                   /* a carry is put back */
    if (sg_track_level() && ta_mode == TA_EDIT) { ta_mode = TA_SELECT; model_dirty = 1; return 1; }   /* Edit ends */
    if (ov_tsel_on && !sg_track_level()) { ov_tsel_on = 0; model_dirty = 1; return 1; }   /* the time selection goes */
    if (sg_track_level()) { main_sub = MAIN_OVERVIEW; model_dirty = 1; return 1; }   /* Track -> Song */
    return 0;
}

/* the action row: Song = Split, Loop = Clip (Back to Arrangement when Live left it; Follow is the status bar's, beside
 * Stop, as in Live's transport); Track = Select, Edit (on:
 * its sub-modes unfold beside it as one group), Looping (the selected clip's loop switch), Open. In the Automation Mode
 * first Exit Automation (the way out, as Shift + Step Seq and the status bar's AUTO), and in Track level the lane's
 * parameter: < Param / Param > (the track's previous / next automated one, pinned) and Pin (the lane keeps its
 * parameter; off: it follows the one touched last) */
enum { SG_SPLIT, SG_LOOP_CLIP, SG_BACK_ARR, SG_MODE, SG_OPEN, SG_FOLD, SG_SUB, SG_LOOPING, SG_AUTO_EXIT,
       SG_AUTO_STEP, SG_AUTO_PIN, SG_TOOL };   /* SG_TOOL: Transform / Generate (arg: the point) */
static void cl_tool_open(int point);   /* view_clip.c */
static void cl_tool_open_new(int target, int track, double start, double length);
static int sg_tool_clip(void) {   /* a MIDI clip selected on the selected track: Transform / Generate open on it */
    struct m_clip *c = ta_selected_clip();
    return c && c->track == tp.sel && c->midi;
}
static int sg_tool_range(void) {   /* a time selection on a track: Generate makes a clip there */
    return !sg_track_level() && ov_tsel_on && tp.sel >= 0 && tp.sel < song.nt && song.t[tp.sel].kind == 't';
}
static int sg_actions(struct uiact *a, int max) {
    int n = 0;
#define SG_ADD(i, g, on_, lbl) do { if (n < max) { a[n].id = i; a[n].arg = g; a[n].on = on_; snprintf(a[n].label, sizeof a[n].label, "%s", lbl); n++; } } while (0)
    if (am_mode) SG_ADD(SG_AUTO_EXIT, 0, 0, "Exit Automation");
    if (am_mode && sg_track_level()) {
        SG_ADD(SG_AUTO_STEP, -1, 0, "< Param"); if (n) a[n - 1].grp = 2;
        SG_ADD(SG_AUTO_STEP, 1, 0, "Param >"); if (n) a[n - 1].grp = 2;
        SG_ADD(SG_AUTO_PIN, 0, am_pin_on(tp.sel), "Pin"); if (n) a[n - 1].grp = 2;
    }
    if (sg_track_level()) {
        SG_ADD(SG_MODE, TA_SELECT, ta_mode == TA_SELECT, "Select");
        SG_ADD(SG_MODE, TA_EDIT, ta_mode == TA_EDIT, "Edit");
        if (ta_mode == TA_EDIT) {
            static const char *sn[TS_N] = {"Move", "Trim start", "Trim end", "Loop start", "Loop end"};
            for (int k = 0; k < TS_N; k++) { SG_ADD(SG_SUB, k, ta_sub == k, sn[k]); if (n) a[n - 1].grp = 1; }
            struct m_clip *c = ta_selected_clip();
            if (c) SG_ADD(SG_LOOPING, 0, c->looping, "Looping");
        }
        if (ta_selected_clip()) SG_ADD(SG_OPEN, 0, 0, "Open");
        if (sg_tool_clip()) { SG_ADD(SG_TOOL, LRX_TRANSFORM, 0, "Transform"); SG_ADD(SG_TOOL, LRX_GENERATE, 0, "Generate"); }
    } else {
        SG_ADD(SG_OPEN, 0, 0, "Open Track");
        if (sg_group_sel()) SG_ADD(SG_FOLD, 0, song.t[tp.sel].fold, "Fold");   /* the group's tracks hidden / shown */
        if (sg_tool_range()) SG_ADD(SG_TOOL, LRX_GENERATE, 0, "Generate");   /* into a new clip on the selection */
        else if (sg_tool_clip()) { SG_ADD(SG_TOOL, LRX_TRANSFORM, 0, "Transform"); SG_ADD(SG_TOOL, LRX_GENERATE, 0, "Generate"); }
    }
    SG_ADD(SG_SPLIT, 0, 0, "Split");
    SG_ADD(SG_LOOP_CLIP, 0, 0, "Loop = Clip");
    if (tp.back_arr) SG_ADD(SG_BACK_ARR, 0, 1, "Back to Arrangement");
#undef SG_ADD
    return n;
}
static void sg_action(int id, int arg) {
    switch (id) {
    case SG_MODE:   /* Edit toggles (the button again leaves it); Select is Select */
        if (es_commit_auto()) ta_mode = arg == TA_EDIT && ta_mode == TA_EDIT ? TA_SELECT : arg;
        break;
    case SG_SUB: if (es_commit_auto()) ta_set_sub(arg); break;
    case SG_LOOPING: clip_loop_toggle(); break;
    case SG_OPEN: if (sg_track_level()) { if (ta_selected_clip()) ui_go(&vw_clip); } else sg_open_track(); break;
    case SG_FOLD: if (sg_group_sel()) ov_set_fold(tp.sel, !song.t[tp.sel].fold); break;
    case SG_SPLIT: clip_split(); break;
    case SG_LOOP_CLIP: if (!sg_tsel_loop()) loop_to_selected_clip(); break;
    case SG_BACK_ARR: live_cmd("back_to_arranger"); break;
    case SG_AUTO_EXIT: if (am_mode) k_automation(); break;
    case SG_AUTO_STEP: if (!am_step(tp.sel, arg)) ui_flash("No other automated parameter on this track"); break;
    case SG_AUTO_PIN: am_pin_toggle(tp.sel); break;
    case SG_TOOL:
        if (arg == LRX_GENERATE && sg_tool_range()) cl_tool_open_new(LRX_NEW_RANGE, tp.sel, ov_tsel_a, ov_tsel_b - ov_tsel_a);
        else if (sg_tool_clip()) cl_tool_open(arg);
        break;
    }
    model_dirty = 1;
}

/* Shift + Copy (Delete): the selected object, one named undo step, after the confirm sheet (Settings >
 * Confirm deleting): the selected clip on the selected track, else the selected track itself (a group with its tracks,
 * a return track); the Main track stays */
static int sg_del_track = -1, sg_del_tid = -1; static double sg_del_start = -1;
static void sg_delete_clip(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c || c->track != sg_del_track || fabs(c->start - sg_del_start) > 1e-3) { ui_flash("Not done: the clip changed"); return; }
    clip_delete(); toast("Clip deleted");
}
static void sg_delete_track(void) {
    int i = sg_del_track;
    if (i < 0 || i >= song.nt || song.t[i].id != sg_del_tid) { ui_flash("Not done: the track changed"); return; }
    char b[80]; snprintf(b, sizeof b, "Deleted %.60s", song.t[i].name);
    live_cmd("track_delete %d", i);
    toast(b);
}
static void sg_delete(void) {
    struct m_clip *c = ta_selected_clip();
    char q[160];
    if (c && c->track == tp.sel) {
        sg_del_track = c->track; sg_del_start = c->start;
        snprintf(q, sizeof q, "Delete clip %.60s?", c->name[0] ? c->name : "");
        ui_confirm(q, UIC_DELETE, sg_delete_clip);
        return;
    }
    if (tp.sel < 0 || tp.sel >= song.nt) { ui_flash("Nothing selected"); return; }
    const struct m_track *t = &song.t[tp.sel];
    if (t->kind == 'm') { ui_flash("The Main track stays"); return; }
    sg_del_track = tp.sel; sg_del_tid = t->id;
    snprintf(q, sizeof q, "Delete %s %.60s?", t->kind == 'g' ? "group" : t->kind == 'r' ? "return track" : "track", t->name);
    ui_confirm(q, UIC_DELETE, sg_delete_track);
}
/* Erase: the selected clip's notes (16.5), after the confirm sheet; an audio clip has none to clear */
static void sg_erase_do(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c || c->track != sg_del_track || fabs(c->start - sg_del_start) > 1e-3) { ui_flash("Not done: the clip changed"); return; }
    live_cmd("clip_clear %d %.4f", c->track, c->start);
    toast("Notes cleared");
}
static void sg_erase(void) {
    struct m_clip *c = ta_selected_clip();
    if (!c) { ui_flash("No clip"); return; }
    if (!c->midi) { ui_flash("Audio clip"); return; }
    int n = 0;
    for (int k = 0; k < nnotes; k++) if (notes[k].track == c->track && notes[k].clip_start == c->start) n++;
    if (!n) { ui_flash("No notes in the clip"); return; }
    sg_del_track = c->track; sg_del_start = c->start;
    char q[160]; snprintf(q, sizeof q, "Clear %d note%s of %.60s?", n, n == 1 ? "" : "s", c->name[0] ? c->name : "the clip");
    ui_confirm(q, UIC_ERASE, sg_erase_do);
}
static int sg_bank_now;   /* the Q-Link bank (below) */
/* Erase + Q-Link on the Navigation bank: the song's start, the whole song (Track level: 16 bars), the fitted lane
 * height, the first track; the Track bank's are Live's own parameters (the script) */
static int sg_qreset(int q) {
    if (sg_bank_now) return 0;
    if (q == 0) { set_playhead(0); return 1; }
    if (sg_track_level()) { if (q == 1) { ta_len = 64; ta_clamp(); model_dirty = 1; return 1; } return 0; }
    if (q == 1) { ov_len = 0; ov_start = 0; model_dirty = 1; return 1; }
    if (q == 2) { ov_lane_user = 0; model_dirty = 1; return 1; }
    if (q == 3) { ov_scroll = 0; ov_follow_cursor = 0; model_dirty = 1; return 1; }
    return 0;
}

/* Q-Link banks: Navigation (time, zoom, lane height / clip, tracks) and Track (the selected track's volume, pan,
 * send A, send B: the Mixer's data and gestures, streamed while this bank is shown) */
static int sg_bank_now;   /* 0 navigation, 1 track */
static void sg_track_bank(int on) { if (on != sg_bank_now) { sg_bank_now = on; mx_stream(on ? 1 : -1); model_dirty = 1; } }
static void sg_bank(int d) { (void)d; sg_track_bank(!sg_bank_now); }
static void sg_bank_text(char *b, size_t n) { snprintf(b, n, "%s", sg_bank_now ? "Track" : "Navigation"); }
static void sg_leave(void) {
    if (sg_bank_now) { mx_stream(-1); sg_bank_now = 0; }
    /* a clip still in hand goes where it was placed; one that would cover another clip goes back (never carried into
     * another view) */
    if (es.active && !es_commit_auto()) { es_cancel(); toast("Not moved: a clip is in the way"); }
}
static int sg_track_target(int q, char *which, int *send) {
    if (tp.sel < 0 || tp.sel >= song.nt || !mixv[tp.sel].have) return 0;
    *send = -1;
    if (q < 2) { *which = q ? 'p' : 'v'; return 1; }
    if (song.t[tp.sel].kind == 'm' || q - 2 >= mixv[tp.sel].ns) return 0;
    *which = 's'; *send = q - 2;
    return 1;
}
static void sg_track_qlinks(struct uiql *q) {
    static const char *nm[4] = {"Volume", "Pan", "Send A", "Send B"};
    for (int i = 0; i < 4; i++) {
        char which; int send;
        if (!sg_track_target(i, &which, &send)) continue;
        const struct mxt *m = &mixv[tp.sel];
        q[i].valid = 1; q[i].col = song.t[tp.sel].color;
        snprintf(q[i].name, sizeof q[i].name, "%s", nm[i]);
        snprintf(q[i].value, sizeof q[i].value, "%s", which == 'v' ? m->vols : which == 'p' ? m->pans : m->sends[send]);
        q[i].v = *mx_value(tp.sel, which, send);
        q[i].neutral = which == 'p' ? 0.5 : 0;
        q[i].aset = 1; q[i].at = tp.sel; q[i].ap = which == 'v' ? 0 : which == 'p' ? 1 : 2 + send;
    }
}

/* Q-Links: time, zoom, lane height, tracks (Song) / time, zoom, clip, tracks (Track) */
static void sg_qlinks(struct uiql *q) {
    if (sg_bank_now) { sg_track_qlinks(q); return; }
    static const char *sn[4] = {"Position", "Zoom", "Lane height", "Tracks"}, *tn[4] = {"Position", "Zoom", "Clip", "Track"};
    uint32_t col = tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].color : 0xC8A040;
    for (int i = 0; i < 4; i++) {
        q[i].valid = 1; q[i].col = col;
        snprintf(q[i].name, sizeof q[i].name, "%s", sg_track_level() ? tn[i] : sn[i]);
        q[i].v = 0.5;
    }
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4;
    playhead_text(q[0].value, sizeof q[0].value);
    if (sg_track_level()) {
        snprintf(q[1].value, sizeof q[1].value, "%d bars", (int)lround(ta_len / bar));
        struct m_clip *c = ta_selected_clip();
        snprintf(q[2].value, sizeof q[2].value, "%s", c ? (c->name[0] ? c->name : "clip") : "-");
        snprintf(q[3].value, sizeof q[3].value, "%s", tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].name : "-");
    } else {
        snprintf(q[1].value, sizeof q[1].value, "%d bars", (int)lround(ov_vlen() / bar));
        snprintf(q[2].value, sizeof q[2].value, "%d px", ov_lane());
        snprintf(q[3].value, sizeof q[3].value, "%d / %d", ov_scroll + 1, ov_nvis);
    }
}
static void sg_qtouch(int q, int on) {
    char which; int send;
    if (sg_bank_now && sg_track_target(q, &which, &send)) mx_gesture(tp.sel, which, send, on);
}
static void sg_qturn(int q, int d, int fine) {
    if (sg_bank_now) {
        char which; int send;
        if (sg_track_target(q, &which, &send)) mx_set(tp.sel, which, send, *mx_value(tp.sel, which, send) + d * (fine ? 0.001 : 0.004));
        return;
    }
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4;
    if (q == 0) { step_playhead(d, fine ? (tp.den > 0 ? 4.0 / tp.den : 1) : bar); return; }   /* Shift: by the beat */
    if (sg_track_level()) {
        if (q == 1) main_pinch(pow(1.06, d), SW / 2);
        else if (q == 2) ta_wheel(d > 0 ? 1 : -1, 0);
        else ov_wheel(d > 0 ? 1 : -1, 0);
    } else {
        if (q == 1) ov_pinch(pow(1.06, d), 1, (OV_NAMES + SW) / 2);
        else if (q == 2) ov_pinch(1, pow(1.06, d), 0);
        else if (es.active) es_track_song(d);   /* a carry: to the next / previous track */
        else { ov_scroll += d > 0 ? 1 : -1; if (ov_scroll < 0) ov_scroll = 0; if (ov_scroll > ov_nvis - 1) ov_scroll = ov_nvis - 1; ov_follow_cursor = 0; }
    }
    model_dirty = 1;
}

/* Help: one set per level and mode; "Wheel", "Copy", ... are what Help's Keys page shows for those keys */
static const char *const sg_help_song[] = {
    "=Song: every track", "",
    "#On the screen", "",
    "Tap", "select a track (its lane or its name)",
    "Double tap", "a clip of the selected track: the Clip view; elsewhere: Track level there (a folded group unfolds)",
    "Drag", "up / down: the tracks; sideways: the time",
    "Two fingers", "pinch: sideways the time, up / down the lane height",
    "Ruler", "tap: the playhead there (Play starts from it); drag: a time selection in whole bars",
    "Long press", "a track's name: Colour, Fold, Duplicate; a clip: Activate, Edit, Duplicate, Copy, Paste after, Colour; an empty place: Paste, Locator, MIDI Clip",
    "Paste", "the copied clip (an arrangement or a Session clip) at the held place and track, or after the held clip; what it covers is replaced, as in Live",
    "MIDI Clip", "an empty clip of 4 bars at the held place; 2 or 1 bar when 4 would reach the next clip",
    "Clip length", "at the top left of a clip (bars.beats), where the lane is tall enough",
    "#Wheel and keys", "",
    "Wheel", "the selected track",
    "Shift + wheel", "the next / previous group, return track or Main",
    "Wheel press", "open the track (Track level); a folded group unfolds; a carried clip: place it",
    "-", "put a carried clip back, clear the time selection, else back",
    "+", "Add: MIDI Track, Audio Track (after the selected track), Return Track",
    "Copy", "a time selection: its clips copied right after it on every track (no automation); else pick up a copy of the selected clip",
    "Carry", "the picked-up clip, drawn where it lands: the wheel moves it by the bar (Shift: by the beat), Q-Link 4 to another track; Copy again or a wheel press places it, - puts it back",
    "Shift + Copy", "delete the selected clip, else the selected track (asks first)",
    "Erase", "clear the selected clip's notes (on release; asks first)",
    "Selected clip", "the clip last chosen in Track level on the selected track (the message line names it)",
    "Sampler", "Live's loop = the time selection, else the selected clip",
    "TC", "quantize the selected clip, else the clip under the playhead",
    "Next Seq", "the next locator (Shift: the previous one)",
    "Shift + Overdub", "an automation pass: Live records automation only, no notes or audio; again: punch out",
    "#Q-Links", "",
    "Q-Links", "Navigation: Position (Shift: by beat), Zoom, Lane height, Tracks (scrolls the list; a carry: its track)",
    "Q-Link key", "Navigation / Track: Volume, Pan, Send A, Send B of the selected track (Shift: fine)",
    "Erase + Q-Link", "its default: the start, the whole song, the fitted lane height, the first track; Track: Live's",
    "#Action row", "",
    "Open Track", "Track level",
    "Fold", "a group's tracks hidden or shown (groups only)",
    "Split", "split the selected clip, else the one under the playhead, at the playhead",
    "Loop = Clip", "Live's loop = the time selection, else the selected clip (as Sampler)",
    "Back to Arrangement", "shown while Session clips play over the arrangement: the arrangement again",
    NULL};
static const char *const sg_help_track[] = {
    "=Track level: one track, Select", "",
    "#On the screen", "",
    "Tap", "select a clip of the track; empty space: none",
    "Double tap", "a clip: on its name bar Edit, on its body the Clip view",
    "Drag", "scroll the time",
    "Two fingers", "pinch: zoom; drag: scroll",
    "Ruler", "tap: the playhead there; drag: Live's loop, on the grid (Shift: 1/16)",
    "Long press", "a clip: Activate, Edit, Duplicate, Copy, Paste after, Colour; an empty place: Paste, Locator, MIDI Clip (4 bars, else 2, else 1: never over a clip)",
    "Clip length", "in its name bar, left of its name (bars.beats)",
    "#Wheel and keys", "",
    "Wheel", "the track's clips in time order",
    "Shift + wheel", "the previous / next track",
    "Wheel press", "Edit on the selected clip; a carried clip: place it",
    "-", "put a carried clip back, else up to the Song",
    "+", "Add: MIDI Track, Audio Track (after this track), Return Track",
    "Copy", "pick up a copy of the selected clip: the wheel or a drag moves it, Copy again or a wheel press places it",
    "Shift + Copy", "delete the selected clip, else the track (asks first)",
    "Erase", "clear the selected clip's notes (on release; asks first)",
    "Sampler", "Live's loop = the selected clip",
    "TC", "quantize the selected clip",
    "Next Seq", "the next locator (Shift: the previous one)",
    "Shift + Overdub", "an automation pass: Live records automation only, no notes or audio; again: punch out",
    "#Q-Links", "",
    "Q-Links", "Navigation: Position (Shift: by beat), Zoom, Clip (as the wheel), Track",
    "Q-Link key", "Navigation / Track: Volume, Pan, Send A, Send B of the track (Shift: fine)",
    "Erase + Q-Link", "Position: the start; Zoom: 16 bars; Track: Live's default",
    "#Action row", "",
    "Select, Edit", "what the wheel and a drag do to the clips: select them, or edit the selected one",
    "Open", "the selected clip in the Clip view",
    "Split", "split the selected clip, else the one under the playhead, at the playhead",
    "Loop = Clip", "Live's loop = the selected clip",
    "Back to Arrangement", "shown while Session clips play over the arrangement: the arrangement again",
    NULL};
static const char *const sg_help_edit[] = {
    "=Track level: one track, Edit", "",
    "#On the screen", "",
    "Drag the clip", "its body or name bar: move it, also to a neighbour track; let go: placed (red over another clip: a wheel press places it, - puts it back)",
    "Drag a handle", "the clip's start or end in the arrangement, as Trim start / end",
    "One loop", "a clip whose loop is all of it (a new MIDI clip) keeps its loop as long as the clip when an edge moves",
    "Snap", "to the grid; Shift: 1/16",
    "Tap", "select another clip of the track",
    "Two fingers", "pinch: zoom; drag: scroll",
    "Ruler", "tap: the playhead there; drag: Live's loop, on the grid (Shift: 1/16)",
    "#Wheel and keys", "",
    "Wheel", "what is lit: Move, Trim start / end, Loop start / end; shown at once, placed 0.8 s after the wheel rests (one undo step; Undo before: put back)",
    "Shift + wheel", "the same by 1/16",
    "Wheel press", "place the clip (or the loop) now",
    "-", "put a carried clip back, else back to Select",
    "Copy", "pick up a copy (Copy during a move: a copy instead); Copy again or a wheel press places it",
    "Shift + Copy", "delete the selected clip (asks first)",
    "Erase", "clear the selected clip's notes (on release; asks first)",
    "Sampler", "Live's loop = the selected clip",
    "TC", "quantize the selected clip",
    "#Q-Links", "",
    "Q-Links", "Navigation: Position (Shift: by beat), Zoom, Clip (as the wheel), Track",
    "Q-Link key", "Navigation / Track: Volume, Pan, Send A, Send B of the track (Shift: fine)",
    "#Action row", "",
    "Move, Trim, Loop", "Move, Trim start, Trim end, Loop start, Loop end: what the wheel does (a drag lights what it did)",
    "Trim start / end", "the clip's edges: past its loop the loop repeats, as in Live (a clip that is one loop stays one)",
    "Loop start / end", "the loop brace, the gold bar under the clip; a loop end past the clip lengthens the clip to show it",
    "Looping", "the clip's loop on / off",
    "Select", "leave Edit (also Edit, or -)",
    "Open", "the clip in the Clip view",
    NULL};
static const char *const sg_help_auto_off[] = {
    "#Automation", "",
    "Shift + Step Seq", "the Automation Mode (also AUTO): every lane draws its track's automation; nothing moves",
    NULL};
static const char *const sg_help_song_auto[] = {
    "#Automation Mode (on)", "",
    "Lanes", "each track's automation over its clips in its own row, as Live's lane: the parameter touched last, else its first automated one; a track without automation stays as it is",
    "Parameter", "its name at the left edge of the lane's clip area, at any lane height (red: automated, grey: overridden)",
    "Colours", "red: automated, grey: overridden; hatched: may differ from the saved Set",
    "Shift + Step Seq", "the mode off (also AUTO and Exit Automation)",
    NULL};
static const char *const sg_help_track_auto[] = {
    "#Automation Mode (on)", "",
    "Lane", "the automation over the track's clips, as Live's lane, with its breakpoints; at the left Device > Parameter and its value; red: automated, grey: overridden",
    "< Param, Param >", "the track's previous / next automated parameter (the lane keeps it)",
    "Pin", "lit: the lane keeps its parameter; off: it follows the one touched last",
    "Shift + Step Seq", "the mode off (also AUTO and Exit Automation)",
    NULL};
static const char *const *sg_help_now(void) {
    static const char *out[2 * 64 + 1];
    const char *const *lv = !sg_track_level() ? sg_help_song : ta_mode == TA_EDIT ? sg_help_edit : sg_help_track;
    const char *const *au = !am_mode ? sg_help_auto_off : sg_track_level() ? sg_help_track_auto : sg_help_song_auto;
    const char *const *parts[] = {lv, au, NULL};
    return help_join(out, 64, parts);
}
static const struct viewdef vw_song = {
    .help = sg_help_song, .help_now = sg_help_now,
    .name = "Song", .key = "Main", .pane = UI_LOWER, .title = sg_title,
    .draw = sg_draw, .legacy_touch = 1, .wheel = sg_wheel, .press = sg_press,
    .ph_rect = sg_ph_rect,
    .actions = sg_actions, .action = sg_action, .back = sg_back, .qlinks = sg_qlinks, .qturn = sg_qturn,
    .qtouch = sg_qtouch, .qreset = sg_qreset, .bank = sg_bank, .bank_text = sg_bank_text, .leave = sg_leave,
    .copy = sg_copy, .del = sg_delete, .erase = sg_erase, .add = sg_add, .context = sg_context,
};

