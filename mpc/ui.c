/* ui.c: the frame, included by lrmpc.c after the views.
 *
 * Status bar (the touch twin of the panel) | message line (what the focused view has open, what is carried, and what
 * just happened: toasts have this place of their own and never cover anything) | upper pane (device page) | divider |
 * lower pane (Song) | action row | Q-Link strip. One focus: the focused pane owns the wheel, wheel press, - / +, the Q-Links and the action row; the
 * other pane is dimmed and a tap on it only moves the focus. The divider has three detents (compact: the device
 * page at Push x 4/3, large: its graphic grows, full: the focused pane alone, the device page or the Song / Track /
 * Clip / Session, with the divider at the edge where the other pane went).
 *
 * One key table (ui_keys) says what every key does with and without Shift; the panel, the LEDs, the on-screen Shift
 * legend (whose entries are tappable: the touch path of every Shift function) and Help all read it. Every
 * on-screen control has a key path: the action row through Shift + wheel press (a focus ring the wheel walks, a
 * press fires, - leaves), the status bar through the keys it mirrors. */

#define UI_ACT_H 56
#define UI_QL_H 84
#define UI_DIV_H 14
#define UI_MSG_Y UI_BAR_H
#define UI_PANES_Y (UI_BAR_H + UI_MSG_H)
#define UI_PANES_H (SH - UI_PANES_Y - UI_ACT_H - UI_QL_H)
#define UI_ACT_Y (UI_PANES_Y + UI_PANES_H)
#define UI_QL_Y (UI_ACT_Y + UI_ACT_H)
#define UI_BG 0x1E1E1E
#define UI_BAR 0x161616
#define UI_LINE 0x333333
#define UI_TEXT 0xE6E6E6
#define UI_DIM 0x8A8C8A
#define UI_ACCENT 0xC8A040   /* the Q-Link gold: what the hardware reaches */
#define UI_REC 0xE5483A

enum { UI_COMPACT, UI_LARGE, UI_FULL };
static int addl_open(void);              /* addlist.c: the Add list (+), a sheet that is not modal */
static void addl_close(void);
static const struct viewdef vw_addlist;
/* the upper pane's height in a layout: Compact, Large (398: the device page's 2 x 2 cells), Full of the upper pane (the
 * divider under it, at the bottom) or of the lower pane (no upper pane, the divider at the top) */
static int ui_layout_h(int detent, int full_pane) {
    return detent == UI_COMPACT ? 213 : detent == UI_LARGE ? UI_PANES_H - UI_DIV_H - 172 : full_pane == UI_UPPER ? UI_PANES_H - UI_DIV_H : 0;
}
/* the views (viewdef.h), in the order of Home */
static const struct viewdef *const ui_view_list[] = {&vw_song, &vw_session, &vw_clip, &vw_devices, &vw_mixer, &vw_io, &vw_browser, &vw_tempo, &vw_notes, &vw_user, &vw_settings};
#define UI_NVIEWS (int)(sizeof ui_view_list / sizeof ui_view_list[0])

static struct {
    int focus;                    /* UI_UPPER / UI_LOWER */
    const struct viewdef *view[2]; /* the view each pane shows */
    int detent; double upper_h;   /* upper pane height (follows a finger on the divider, then settles on a detent) */
    int full_pane;                /* Full: the pane that has the whole area (the focused one) */
    int whole;                    /* a pane has the whole area without the divider for a moment (a peek, the Browser's
                                     keyboard): the layout's detent comes back after it */
    int div_drag; double div_from;
    int shift_key, shift_latch;   /* Shift held on the panel; the on-screen Shift (one action) */
    double shift_t, shift_up_t;   /* when Shift went on, when the panel's Shift was last released */
    int shift_used, shift_tap;    /* something was done with Shift on; the last release was a bare tap */
    int legend_pin;               /* the Shift legend, opened by a double tap on Shift */
    int ring;                     /* action row focus ring: -1 off */
    int help;                     /* the help overlay */
    const struct viewdef *overlay; /* a UI_OVERLAY view over both panes (Home, Settings), NULL none */
    struct { int focus; const struct viewdef *view[2], *overlay; } hist[16]; int nhist;
} ui = {.focus = UI_LOWER, .view = {&vw_devices, &vw_song}, .detent = UI_COMPACT, .upper_h = 213, .full_pane = UI_UPPER, .ring = -1};

static int ui_shift(void) { return ui.shift_key || ui.shift_latch; }
/* The Shift legend never comes with Shift itself (Shift + something stays undisturbed): a double tap on Shift (the
 * key or the on-screen one) opens it, the next press or any other input closes it */
#define UI_DOUBLE_TAP 0.35
static int ui_legend_on(void) { return ui.legend_pin; }
static void ui_shift_on(void) { ui.shift_t = now_s(); ui.shift_used = 0; }
static void ui_shift_key(int down) {   /* the panel's Shift */
    double t = now_s();
    if (down && !ui.shift_key) {
        ui_shift_on();
        if (ui.legend_pin) { ui.legend_pin = 0; ui.shift_used = 1; }
        else if (ui.shift_tap && t - ui.shift_up_t < UI_DOUBLE_TAP && !ui.help) { ui.legend_pin = 1; ui.shift_used = 1; }
    } else if (!down && ui.shift_key) {
        ui.shift_tap = !ui.shift_used && t - ui.shift_t < UI_DOUBLE_TAP; ui.shift_up_t = t;
    }
    ui.shift_key = down; model_dirty = 1;
}
static void ui_input_used(void) {   /* any input but Shift itself: it was Shift + something; a pinned legend closes */
    if (ui_shift()) ui.shift_used = 1;
    ui.shift_tap = 0;
    if (ui.legend_pin) { ui.legend_pin = 0; model_dirty = 1; }
}
static int ui_shift_now(void) { return ui_shift(); }
/* the view that gets the input: Live's dialog sheet over everything (dialog.c), else an overlay, else the focused pane */
static int ui_cf_open(void);             /* the confirm sheet (Erase, Delete) */
static const struct viewdef vw_confirm;
static const struct viewdef *ui_sheet(void) {
    return dlg_open() ? &vw_dialog : ui_cf_open() ? &vw_confirm : xs_sheet_open() ? &vw_xsleave : addl_open() ? &vw_addlist : NULL;
}
static const struct viewdef *ui_fview(void) { return ui_sheet() ? ui_sheet() : ui.overlay ? ui.overlay : ui.view[ui.focus]; }
static int ui_nviews(void) { return UI_NVIEWS; }
static const struct viewdef *ui_view_at(int i) { return ui_view_list[i < 0 ? 0 : i >= UI_NVIEWS ? UI_NVIEWS - 1 : i]; }
static int ui_view_shown(const struct viewdef *v) { return ui.view[ui.focus] == v || ui.overlay == v ? 2 : ui.view[0] == v || ui.view[1] == v; }
static void ui_help_set(int tab);
static void ui_help_open(void) { ui_help_set(1); }
static int ui_focused_is(const struct viewdef *v) { return ui_fview() == v; }
static void ui_flash(const char *msg) { toast(msg); }
static int ui_upper_h(void) { return (int)lround(ui.upper_h); }
static int ui_div_shown(void) { return !ui.whole && ui_upper_h() + UI_DIV_H <= UI_PANES_H; }   /* the divider, under the upper pane */
static int ui_lower_y(void) { return UI_PANES_Y + ui_upper_h() + (ui_div_shown() ? UI_DIV_H : 0); }
static int ui_lower_h(void) { int h = UI_PANES_Y + UI_PANES_H - ui_lower_y(); return h > 0 ? h : 0; }

/* ---- hit regions: whatever draws a control registers it, touch looks it up ---- */
enum { H_HELPTAB = 200, H_ACTPAGE, H_HELPKEY, H_HELPPAGE };   /* Help's tabs (arg: 1 this view, 2 keys, 3 screen, 4 glossary), its
                                                               Keys entries, its pages (arg: -1 / +1) */
enum { H_NONE, H_BACK, H_SWITCHER, H_PLAY, H_STOP, H_REC, H_LOOP, H_METRO, H_UNDO, H_REDO, H_SHIFT, H_HELP, H_TRACK,
       H_ACTION, H_QLINK, H_DIVIDER, H_LEGEND, H_OVERLAY, H_TEMPO, H_REPEAT, H_LEVEL, H_OVERDUB, H_AUTOARM, H_BT, H_AUTO, H_REENABLE, H_FOLLOW };
#define UI_TRANSPORT_X 320   /* the status bar's transport starts here, with Follow (the track's name ends before it) */
#define UI_MAXHIT 96
static struct { int x, y, w, h, id, arg; } ui_hit[UI_MAXHIT];
static int ui_nhit;
static int ui_hits_off;   /* a partial redraw registers no hit regions (the full draw's stay) */
static void ui_hit_add(int x, int y, int w, int h, int id, int arg) {
    if (!ui_hits_off && ui_nhit < UI_MAXHIT) ui_hit[ui_nhit++] = (typeof(ui_hit[0])){x, y, w, h, id, arg};
}
static int ui_hit_at(int x, int y, int *arg) {   /* the last one registered wins (overlays are drawn last) */
    for (int i = ui_nhit - 1; i >= 0; i--)
        if (x >= ui_hit[i].x && x < ui_hit[i].x + ui_hit[i].w && y >= ui_hit[i].y && y < ui_hit[i].y + ui_hit[i].h) {
            if (arg) *arg = ui_hit[i].arg;
            return ui_hit[i].id;
        }
    return H_NONE;
}

/* ---- peek: a view key held longer than the long-press time shows its view while held
 * (the whole panes area once the hold is a peek) and its release brings back the view before, as it was: panes,
 * layout, history, level, scroll and the MPC's selection. A tap keeps the new view. What was shown before is
 * suspended, not left (its leave is not run: the Clip view keeps its open clip, its notes' selection and scroll), and
 * comes back without enter. Any other navigation while held (a second view key, -, a tile, a double tap to a clip)
 * makes the switch for good. ---- */
#define UI_HOLD 0.45   /* the long-press time (Track Mute, long press) */
static int ui_go_count;   /* views opened (ui_go): a key that opened one may peek */
struct ui_snap {
    int focus, detent, full_pane, whole, nhist, full_saved; double upper_h; const struct viewdef *view[2], *overlay;
    int sel, ta_sel_track, main_sub, ta_mode, ov_scroll, ov_cursor, ov_follow, tsel_on;
    double ta_sel_start, ta_start, ta_len, ov_start, ov_len, ov_lane_user, tsel_a, tsel_b;
    int ss_sel, ss_on_scene, ss_col0, ss_row0, ss_tab;
};
static struct { int on, key, full, arming, suspending, nsusp; double t0; const struct viewdef *susp[4]; struct ui_snap snap; } uipk;
static void ui_suspend_or_leave(const struct viewdef *old) {
    if (!old) return;
    if (uipk.suspending && uipk.nsusp < 4) { uipk.susp[uipk.nsusp++] = old; return; }
    if (old->leave) old->leave();
}
static int ui_suspended(const struct viewdef *v) { for (int i = 0; i < uipk.nsusp; i++) if (uipk.susp[i] == v) return 1; return 0; }
static void ui_show(int pane, const struct viewdef *v) {   /* leave / enter as the pane's view changes */
    if (ui.view[pane] == v) return;
    ui_suspend_or_leave(ui.view[pane]);
    ui.view[pane] = v;
    if (v->enter && !ui_suspended(v)) v->enter();
}
static void ui_set_overlay(const struct viewdef *v) {
    if (ui.overlay == v) return;
    ui_suspend_or_leave(ui.overlay);
    ui.overlay = v;
    if (v && v->enter && !ui_suspended(v)) v->enter();
}
static int ui_is_shown(const struct viewdef *v) { return ui.view[0] == v || ui.view[1] == v || ui.overlay == v; }
static int rec_session_shown(void) { return ui_is_shown(&vw_session); }   /* no automation pass in the Session */
static void ui_peek_flush(void) {   /* suspended views no longer shown are left now */
    for (int i = 0; i < uipk.nsusp; i++) if (!ui_is_shown(uipk.susp[i]) && uipk.susp[i]->leave) uipk.susp[i]->leave();
    uipk.nsusp = 0;
}
static int ui_full_saved;
static void ui_snap_take(struct ui_snap *s) {
    s->focus = ui.focus; s->detent = ui.detent; s->full_pane = ui.full_pane; s->whole = ui.whole; s->upper_h = ui.upper_h;
    s->nhist = ui.nhist; s->full_saved = ui_full_saved;
    s->view[0] = ui.view[0]; s->view[1] = ui.view[1]; s->overlay = ui.overlay;
    s->sel = tp.sel; s->ta_sel_track = ta_sel_track; s->ta_sel_start = ta_sel_start; s->main_sub = main_sub; s->ta_mode = ta_mode;
    s->ta_start = ta_start; s->ta_len = ta_len; s->ov_scroll = ov_scroll; s->ov_cursor = ov_cursor; s->ov_follow = ov_follow_cursor;
    s->ov_start = ov_start; s->ov_len = ov_len; s->ov_lane_user = ov_lane_user;
    s->tsel_on = ov_tsel_on; s->tsel_a = ov_tsel_a; s->tsel_b = ov_tsel_b;
    s->ss_sel = ss.sel; s->ss_on_scene = sv.on_scene; s->ss_col0 = sv.col0; s->ss_row0 = sv.row0; s->ss_tab = sv.tab;
}
static void ui_layout_back(const struct ui_snap *s) {   /* a snapshot's layout */
    ui.detent = s->detent; ui.full_pane = s->full_pane; ui.whole = s->whole; ui.upper_h = s->upper_h; ui_full_saved = s->full_saved;
}
static void ui_layout_fit(void);
static void ui_peek_cancel(void) {   /* navigation while held: the switch stays, the peek's full area goes */
    if (!uipk.on || uipk.arming) return;
    uipk.on = 0;
    if (uipk.full) { ui_layout_back(&uipk.snap); ui_layout_fit(); }
    uipk.full = 0;
    ui_peek_flush();
    model_dirty = 1;
}
/* back to a snapshot: panes, overlay, focus, history, layout, the Song's level, zoom and scroll, the Session's scroll
 * and tab; with sel also the MPC's selection (track, clip, scene; the script is told again when it changed). Views
 * suspended by a peek come back without enter; any other view shown or hidden on the way is entered / left. */
static void ui_snap_restore(const struct ui_snap *s, int sel) {
    if (menu_open) menu_close_now();
    for (int p = 0; p < 2; p++) if (ui.view[p] != s->view[p]) {
        if (ui.view[p]->leave && !ui_suspended(ui.view[p])) ui.view[p]->leave();
        ui.view[p] = s->view[p];
        if (!ui_suspended(s->view[p]) && s->view[p]->enter) s->view[p]->enter();
    }
    if (ui.overlay != s->overlay) {
        if (ui.overlay && ui.overlay->leave && !ui_suspended(ui.overlay)) ui.overlay->leave();
        ui.overlay = s->overlay;
        if (s->overlay && !ui_suspended(s->overlay) && s->overlay->enter) s->overlay->enter();
    }
    ui.focus = s->focus; ui.nhist = s->nhist < ui.nhist ? s->nhist : ui.nhist; ui.ring = -1;   /* Help stays open */
    ui_layout_back(s);
    int sel_changed = sel && tp.sel != s->sel && s->sel >= 0 && s->sel < song.nt;
    if (sel_changed) tp.sel = s->sel;
    if (sel) { ta_sel_track = s->ta_sel_track; ta_sel_start = s->ta_sel_start; }
    main_sub = s->main_sub; ta_mode = s->ta_mode;
    ta_start = s->ta_start; ta_len = s->ta_len; ov_scroll = s->ov_scroll; ov_cursor = s->ov_cursor; ov_follow_cursor = s->ov_follow;
    ov_start = s->ov_start; ov_len = s->ov_len; ov_lane_user = s->ov_lane_user;
    ov_tsel_on = s->tsel_on; ov_tsel_a = s->tsel_a; ov_tsel_b = s->tsel_b;
    if (!sel && s->sel != tp.sel) { int v = vis_index_of(tp.sel); if (v >= 0) { ov_cursor = v; ov_follow_cursor = 1; } }   /* the
                                                                    selection made meanwhile stays, in view */
    int scene_changed = sel && (ss.sel != s->ss_sel || sv.on_scene != s->ss_on_scene);
    if (sel) { ss.sel = s->ss_sel; sv.on_scene = s->ss_on_scene; }
    sv.col0 = s->ss_col0; sv.row0 = s->ss_row0; sv.tab = s->ss_tab;
    sv.follow_track = tp.sel; sv.follow_scene = ss.sel;   /* the scroll as it was, not scrolled to the selection again */
    if (sel_changed) { int v = vis_index_of(tp.sel); if (v >= 0) ov_cursor = v; sel_send(); }
    if (scene_changed) { ss.sel_t = now_s(); live_cmd("gsel %d %d", sv.on_scene ? -1 : tp.sel, ss.sel); }
    model_dirty = 1;
}
static void ui_peek_restore(void) {   /* released after the long-press time: back to the view before, as it was */
    ui_snap_restore(&uipk.snap, 1);
    uipk.on = uipk.full = 0;
    ui_peek_flush();
}
static void ui_peek_tick(double t) {   /* held past the long-press time: the peeked view takes the whole panes area */
    if (!uipk.on || uipk.full || t - uipk.t0 < UI_HOLD) return;
    uipk.full = 1;
    if (!ui.overlay) {   /* the focused pane over the whole area, the divider goes */
        ui.whole = 1; ui.detent = UI_FULL; ui.full_pane = ui.focus;
        ui.upper_h = ui.focus == UI_UPPER ? UI_PANES_H : 0;
    }
    model_dirty = 1;
}
static void ui_replace(const struct viewdef *v) { if (v->pane != UI_OVERLAY) { ui_show(v->pane, v); model_dirty = 1; } }
static void ui_go(const struct viewdef *view) {   /* open a view in its pane (or over both) and focus it; - comes back */
    int pane = view->pane;
    ui_peek_cancel();   /* navigating while a view key is held: the switch is made for good */
    ui_go_count++;
    if (menu_open) menu_close_now();   /* a long-press menu belongs to the view it was opened on */
    if (pane == UI_OVERLAY ? ui.overlay == view : !ui.overlay && ui.focus == pane && ui.view[pane] == view) return;
    if (!(ui.overlay && ui.overlay->launcher)) {   /* a launcher is not a step: the step is where it was opened */
        if (ui.nhist == 16) { memmove(ui.hist, ui.hist + 1, sizeof ui.hist[0] * 15); ui.nhist--; }
        ui.hist[ui.nhist].focus = ui.focus; ui.hist[ui.nhist].view[0] = ui.view[0]; ui.hist[ui.nhist].view[1] = ui.view[1];
        ui.hist[ui.nhist].overlay = ui.overlay;
        ui.nhist++;
    }
    ui.ring = -1;   /* Help stays open (only ? and - close it) and shows the new view's */
    if (pane == UI_OVERLAY) { ui_set_overlay(view); model_dirty = 1; return; }
    ui_set_overlay(NULL);
    ui_show(pane, view); ui.focus = pane;
    ui_layout_fit();   /* Full of the other pane: a view key of this one brings the two panes back (Compact) */
    model_dirty = 1;
}
static void ui_back(void) {   /* - : the topmost thing closes, one per press */
    ui_peek_cancel();
    if (menu_open) { menu_close(); model_dirty = 1; return; }
    if (ui.ring >= 0) { ui.ring = -1; model_dirty = 1; return; }
    if (ui.help) { ui.help = 0; model_dirty = 1; return; }
    if (recstate.ready) { recstate.ready = 0; model_dirty = 1; return; }
    if (ui_fview()->back && ui_fview()->back()) { model_dirty = 1; return; }   /* the view's own level first */
    if (!ui.nhist) { if (ui.overlay) { ui_set_overlay(NULL); model_dirty = 1; } return; }
    ui.nhist--;
    ui.focus = ui.hist[ui.nhist].focus;
    ui_set_overlay(ui.hist[ui.nhist].overlay);
    ui_show(UI_UPPER, ui.hist[ui.nhist].view[UI_UPPER]); ui_show(UI_LOWER, ui.hist[ui.nhist].view[UI_LOWER]);
    ui_layout_fit();
    model_dirty = 1;
}
static int ui_overlay_is(const struct viewdef *v) { return ui.overlay == v; }
static void ui_focus(int pane) { if (ui.focus != pane) { ui.focus = pane; ui.ring = -1; ui_layout_fit(); model_dirty = 1; } }
/* the layout: Compact, Large, or Full of one pane, which then has the focus. Full of the lower pane is
 * the Song / Track / Clip / Session alone ("only the track"); the divider stays at the top, so a drag down,
 * Layout or a key of an upper view brings the device page back. */
static void ui_set_layout(int d, int full_pane) {
    ui.detent = d; ui.whole = 0;
    if (d == UI_FULL) { ui.full_pane = full_pane; ui.focus = full_pane; ui.ring = -1; }
    ui.upper_h = ui_layout_h(d, ui.full_pane);
    model_dirty = 1;
}
static void ui_set_detent(int d) { ui_set_layout(d, ui.focus); }   /* Full: of the focused pane */
/* the focus on a pane a Full layout hides (history, a view key, the peek's switch): both panes again, Compact */
static void ui_layout_fit(void) {
    if (ui.detent == UI_FULL && !ui.whole && ui.focus != ui.full_pane && !ui.overlay) ui_set_layout(UI_COMPACT, ui.full_pane);
}
/* a view takes the whole panes area for a moment (the Browser's keyboard); 0 gives the layout back (-1: none) */
static int ui_full_saved = -1;
static int ui_full_saved_pane;
static void ui_full_height(int on) {
    if (on && ui_full_saved < 0) {
        ui_full_saved = ui.detent; ui_full_saved_pane = ui.full_pane;
        ui.detent = UI_FULL; ui.full_pane = ui.focus; ui.whole = 1; ui.upper_h = ui.focus == UI_UPPER ? UI_PANES_H : 0;
        model_dirty = 1;
    } else if (!on && ui_full_saved >= 0) {
        int d = ui_full_saved; ui_full_saved = -1;
        if (ui.whole) ui_set_layout(d, ui_full_saved_pane);
    }
}

/* ---- the keys (section 4) ---- */
static void k_song(void) { ui_go(&vw_song); }
static void k_session(void) { ui_go(&vw_session); }
static void k_devices(void) { ui_go(&vw_devices); }
static int cl_can_open(void);   /* view_clip.c */
static void k_clip(void) {   /* Sample Edit: the Clip view on the selection's clip; without one nothing opens */
    if (!ui_focused_is(&vw_clip) && !cl_can_open()) { ui_flash("No clip on this track"); return; }
    ui_go(&vw_clip);
}
static void k_add(void) { if (ui_fview()->add) ui_fview()->add(); }
static void k_copy(void) { if (ui_fview()->copy) ui_fview()->copy(); }
static void k_erase(void) { if (ui_fview()->erase) ui_fview()->erase(); }   /* on its release (ui_erase_key) */
static void k_delete(void) { if (ui_fview()->del) ui_fview()->del(); }

/* ---- the confirm sheet: Erase on notes and Delete (Shift + Copy) of clips, tracks, devices, scenes ask
 * first, Cancel selected first. A second press of the same key confirms, the wheel walks Cancel / Confirm / Don't ask
 * again and a press does it, a tap does it, - cancels, another key cancels. "Don't ask again" (a press or a tap ticks
 * it) turns Settings > Confirm deleting off when confirmed; Settings turns it back on. */
static int ui_confirm_on = 1;   /* Settings > Confirm deleting (settings.conf confirm_delete) */
static struct { int open, key, sel, dont, down; void (*fn)(void); char q[160]; } uicf;
static void settings_save(void);
static void ui_confirm(const char *question, int key, void (*fn)(void)) {
    if (!ui_confirm_on) { fn(); return; }
    uicf.open = 1; uicf.key = key; uicf.sel = 0; uicf.dont = 0; uicf.down = -1; uicf.fn = fn;
    snprintf(uicf.q, sizeof uicf.q, "%s", question);
    model_dirty = 1;
}
static void ui_confirm_done(int yes) {
    void (*fn)(void) = uicf.fn;
    int dont = uicf.dont;
    uicf.open = 0; uicf.fn = NULL; model_dirty = 1;
    if (!yes) return;
    if (dont) { ui_confirm_on = 0; settings_save(); }
    if (fn) fn();
}
/* the sheet as the Exit / Power off ones (dialog.c sheet_*), with a row for the box between question and buttons */
#define UICF_BOX_W 300
static int uicf_box_y;
static void uicf_draw(int x, int y, int w, int h, int focused) {
    (void)x; (void)y; (void)w; (void)h; (void)focused;
    int k0 = clx0, k1 = cly0, k2 = clx1, k3 = cly1;
    clip_reset();
    for (int yy = cly0; yy < cly1; yy++) for (int xx = clx0; xx < clx1; xx++) canvas[yy][xx] = blend(canvas[yy][xx], 0x000000, 170);
    mark(0, 0, SW, SH);
    int ph = 32 + font_xlight37.height + 20 + 40 + 24 + SH_BTN_H + 28, px = (SW - SH_W) / 2, py = (SH - ph) / 2;
    rbox(px, py, SH_W, ph, 10, 0x262626);
    rframe(px, py, SH_W, ph, 10, 1, 0x3A3C3A);
    text_fit(&font_xlight37, px + 32, py + 28, uicf.q, 0xFFFFFF, SH_W - 64);
    int bx = px + 32, by = py + 28 + font_xlight37.height + 20;   /* Don't ask again */
    uicf_box_y = by;
    if (uicf.sel == 2) rframe(bx - 8, by - 6, UICF_BOX_W, 40, 6, 2, UI_ACCENT);
    rframe(bx, by + 1, 26, 26, 4, 2, uicf.dont ? 0xFFFFFF : 0x8A8C8A);
    if (uicf.dont) for (int k = 0; k < 2; k++) { line_aa(bx + 6, by + 14 + k, bx + 11, by + 20 + k, 0xFFFFFF); line_aa(bx + 11, by + 20 + k, bx + 20, by + 8 + k, 0xFFFFFF); }
    text(&font_light19, bx + 38, by + 14 - font_light19.height / 2, "Don't ask again", uicf.sel == 2 ? 0xFFFFFF : 0xC8C8C8);
    static const char *lb[2] = {"Cancel", "Confirm"};
    int gap = 12, bw = (SH_W - 64 - gap) / 2, yb = py + ph - 28 - SH_BTN_H;
    sheet_nbtn = 2;
    for (int i = 0; i < 2; i++) {
        int xb = px + 32 + i * (bw + gap);
        rbox(xb, yb, bw, SH_BTN_H, 6, i == uicf.sel ? 0x3A3C3A : 0x2E2E2E);
        if (i == uicf.sel) rframe(xb - 3, yb - 3, bw + 6, SH_BTN_H + 6, 8, 2, UI_ACCENT);
        text(&font_book19, xb + (bw - text_width(&font_book19, lb[i])) / 2, yb + (SH_BTN_H - font_book19.height) / 2, lb[i], i == 1 ? 0xFF6B60 : 0xFFFFFF);
        sheet_btn[i].x = xb; sheet_btn[i].y = yb; sheet_btn[i].w = bw; sheet_btn[i].h = SH_BTN_H;
    }
    clx0 = k0; cly0 = k1; clx1 = k2; cly1 = k3;
}
static int uicf_hit(int x, int y) {   /* 0 Cancel, 1 Confirm, 2 the box, -1 none */
    int b = sheet_hit(x, y);
    if (b >= 0) return b;
    int bx = sheet_btn[0].x, by = uicf_box_y;
    return x >= bx - 10 && x < bx + UICF_BOX_W && y >= by - 8 && y < by + 36 ? 2 : -1;
}
static int uicf_touch(int phase, int x, int y) {
    int b = uicf_hit(x, y);
    if (phase == 0) { uicf.down = b; if (b >= 0) uicf.sel = b; model_dirty = 1; return 1; }
    if (phase == 2) {
        if (b >= 0 && b == uicf.down) { if (b == 2) uicf.dont = !uicf.dont; else ui_confirm_done(b == 1); }
        uicf.down = -1; model_dirty = 1;
    }
    return 1;
}
static void uicf_wheel(int d, int shift) { (void)shift; uicf.sel = bnd(uicf.sel + (d > 0 ? 1 : -1), 0, 2); model_dirty = 1; }
static void uicf_press(void) { if (uicf.sel == 2) { uicf.dont = !uicf.dont; model_dirty = 1; } else ui_confirm_done(uicf.sel == 1); }
static int uicf_back(void) { ui_confirm_done(0); return 1; }
static int ui_cf_open(void) { return uicf.open; }
static const struct viewdef vw_confirm = {
    .name = "Confirm", .key = "", .pane = UI_OVERLAY,
    .draw = uicf_draw, .touch = uicf_touch, .wheel = uicf_wheel, .press = uicf_press, .back = uicf_back,
};

/* ---- Erase: the focused view's clear acts on the key's release, and only when no Q-Link was touched
 * while it was held. Erase held + a Q-Link touched (or its slot tapped) = that parameter to its default: Live's
 * default (the script, ar; a list or a switch has none: "No default"), or the default of one of Live Remote's own
 * slots (the view's qreset). Several in one hold; each its own undo step ("Reset: <parameter>"). A Q-Link touched
 * during the hold turns nothing until it is let go. ---- */
static struct { int held, used, qheld, swallow_up; } uier;
static int ui_live_silent(void);
static int rec_qreset(int q);
static int pads_repeat_reset(void);
static void ui_qlinks(struct uiql *q);
static void ui_qlink_reset(int q) {
    struct uiql s[4]; ui_qlinks(s);
    uier.used = 1;
    if (q < 0 || q > 3 || !s[q].valid) { ui_flash("Nothing on this Q-Link"); return; }
    if (s[q].aset) { live_cmd("ar %d %d", s[q].at, s[q].ap); return; }   /* the script answers (RZ) */
    char b[96];
    int done = recstate.ready ? rec_qreset(q) : pads_repeat_held ? (q == 0 ? pads_repeat_reset() : 0)
             : ui_fview()->qreset ? ui_fview()->qreset(q) : 0;
    if (done) { ui_qlinks(s); snprintf(b, sizeof b, "Reset: %s", s[q].name); toast(b); }
    else { snprintf(b, sizeof b, "No default: %s", s[q].name); ui_flash(b); }
    model_dirty = 1;
}
static int ui_any_slot(void) { struct uiql s[4]; ui_qlinks(s); return s[0].valid || s[1].valid || s[2].valid || s[3].valid; }
static void ui_erase_key(int down) {
    if (down) { uier.held = 1; uier.used = 0; return; }
    if (!uier.held) return;
    uier.held = 0;
    if (uier.swallow_up) { uier.swallow_up = 0; return; }
    if (!uier.used && !(ui_live_silent() && ui_fview()->erase)) k_erase();
}
static void k_mute(void) { if (tp.sel >= 0 && tp.sel < song.nt) live_cmd("mute %d %d", tp.sel, !song.t[tp.sel].mute); }
static void k_solo(void) { if (tp.sel >= 0 && tp.sel < song.nt) live_cmd("solo %d %d", tp.sel, !song.t[tp.sel].solo); }
/* Next Seq / XYFX: the next / previous locator (Session: scenes). Without one there Live's own jump would go to the
 * song's end or start, a place the user did not ask for: the key says so instead */
static int ui_cue_beyond(int d) {
    for (int i = 0; i < song.nq; i++) if (d > 0 ? song.q[i].time > tp.pos + 1e-3 : song.q[i].time < tp.pos - 1e-3) return 1;
    return 0;
}
static void k_next_cue(void) {
    if (ui_fview()->step) ui_fview()->step(1);
    else if (!ui_cue_beyond(1)) ui_flash(song.nq ? "No locator after the playhead" : "No locators");
    else live_cmd("next_cue");
}
static void k_prev_cue(void) {
    if (ui_fview()->step) ui_fview()->step(-1);
    else if (!ui_cue_beyond(-1)) ui_flash(song.nq ? "No locator before the playhead" : "No locators");
    else live_cmd("prev_cue");
}
static void k_undo(void) {   /* the script names what it undid (UN line); a tool's result not applied: Cancel; a clip
                               * edit not sent yet (a carry or trim, a region turn): put back, nothing reached Live */
    if (xs_dirty_live()) { xs_end(0); return; }
    if (cp_cancel()) return;
    if (es.active) { es_cancel(); return; }
    live_cmd("undo");
}
static void k_redo(void) { live_cmd("redo"); }
static void k_back(void) { ui_back(); }
static int sg_tsel_loop(void);
static void k_loop_clip(void) { if (!(ui_focused_is(&vw_song) && sg_tsel_loop())) loop_to_selected_clip(); }   /* Sampler: loop = the selection */
static void k_loop(void) { loop_toggle(); }
static void k_rec(void) { rec_toggle(); }   /* record-ready (rec.c) */
static void k_overdub(void) { tp.overdub = !tp.overdub; live_cmd("overdub %d", tp.overdub); model_dirty = 1; }
static void k_autoarm(void) { tp.autoarm = !tp.autoarm; live_cmd("autoarm %d", tp.autoarm); model_dirty = 1; }   /* the bar's envelope */
static void k_autopass(void) { rec_pass_toggle(); }   /* Shift + Overdub: an automation pass on / off (rec.c) */
static void ui_armed(void) { tp.armed = 1; tp_armed_live = 0; tp_armed_t = now_s(); model_dirty = 1; }   /* until Live runs (SW, S) */
static void k_play(void) {
    if (recstate.ready) { rec_start(REC_FROM_PLAYHEAD); return; }
    if (!tp.playing && !tp.armed) { live_cmd("play_at %.4f", tp.pos); ui_armed(); }   /* from the playhead shown (stopped: Live's insert marker) */
}
static void k_stop(void) {   /* also a start still waiting for Link's bar (Live drops it), a take or pass not running yet */
    if (tp.playing || tp.armed || recstate.running) { live_cmd("play 0"); tp.playing = tp.armed = 0; model_dirty = 1; }
}
static void k_play_start(void) {
    if (recstate.ready) { rec_start(REC_FROM_SONG_START); return; }
    live_cmd("play_start"); model_dirty = 1;
    if (!tp.playing) ui_armed();   /* playing: a jump */
}
/* Shift + Play Start: from the loop start (Live's loop on), else from the song's start; Live's insert marker and Play
 * (play_at), which leave Live's selection alone; playing: a jump there. Record-ready: the take starts there. */
static void k_play_loop(void) {
    int loop = tp.loop && tp.loop_len > 0;
    if (recstate.ready) { rec_start(loop ? REC_FROM_LOOP_START : REC_FROM_SONG_START); return; }
    live_cmd("play_at %.4f", loop ? tp.loop_start : 0.0); model_dirty = 1;
    if (!tp.playing) ui_armed();
}
/* Shift + Rec: Live's Arm of the MPC's track, on / off (an explicit action, so it changes Live's arm; Live's Exclusive
 * Arm may disarm others: the script says which, AR). Groups, returns and the Main track have no arm. */
static void k_arm(void) {
    if (recstate.autop) { ui_flash("Inputs are off for the automation pass"); return; }   /* no track can be armed */
    if (tp.sel < 0 || tp.sel >= song.nt) { ui_flash("No track"); return; }
    struct m_track *t = &song.t[tp.sel];
    if (t->kind != 't') { ui_flash(t->kind == 'g' ? "A group has no arm" : "This track has no arm"); return; }
    t->arm = !t->arm;   /* shown at once; the structure confirms it */
    live_cmd("arm %d %d", tp.sel, t->arm);
    model_dirty = 1;
}
static void k_metro(void) { tp.metro = !tp.metro; live_cmd("metronome %d", tp.metro); model_dirty = 1; }
static void k_home(void) { if (ui.overlay == &vw_home) ui_back(); else ui_go(&vw_home); }
static void k_settings(void) { ui_go(&vw_settings); }
static void k_tap(void) { tf_tap(); }
static void k_save(void) { live_cmd("save"); }   /* Live's own save (globalpage.py); the answer is a flash (GW) */
static void k_tempo(void) { ui_go(&vw_tempo); }
static void k_rec_quant(void) {   /* TC's red label On/Off: Live's Record Quantization on / off (the last grid that was on) */
    rec_rq_toggle();
    char b[48]; snprintf(b, sizeof b, "Rec Quantize %s", rec_quants[rec_quantize()]); ui_flash(b);
}
/* the clip of the selection, as the Clip view finds it: the selected clip on the selected track, else the clip under the
 * playhead there */
static struct m_clip *ui_sel_clip(void) {
    struct m_clip *c = ta_selected_clip();
    if (c && c->track == tp.sel) return c;
    for (int k = 0; k < song.nc; k++)
        if (song.c[k].track == tp.sel && tp.pos >= song.c[k].start && tp.pos < song.c[k].end) return &song.c[k];
    return NULL;
}
/* TC: Live's quantize of the selection (notes selected in the piano roll; else the selection's clip, in Song,
 * Session or Clip) at Live's Record Quantization grid (Tempo page: Rec Quantize, TC's On/Off; Off: the last grid that
 * was on), 100 %, note starts; one undo step */
static void k_quantize(void) {
    int grid = rec_quantize() ? rec_quantize() : rec_rq_last;
    char b[1300]; int len = 0; b[0] = 0;
    if (ui_focused_is(&vw_clip) && pr_is_open()) {
        pr_commit();
        int chunk = 0;
        for (int i = 0; i < pr.n; i++) {
            if (!pr.nt[i].sel || pr.nt[i].id < 0) continue;
            len += snprintf(b + len, sizeof b - (size_t)len, " %d", pr.nt[i].id);
            if (len > 1150) { live_cmd("quantize %d %.4f %d%s", pr.track, pr.clip_start, grid, b); len = 0; b[0] = 0; chunk = 1; }
        }
        if (len || !chunk) live_cmd("quantize %d %.4f %d%s", pr.track, pr.clip_start, grid, b);   /* none selected: the clip */
    } else if (ui_focused_is(&vw_session)) {
        if (!ss_sel_has_clip()) { ui_flash("No clip selected"); return; }
        live_cmd("quantize %d %.4f %d", tp.sel, -(ss.sel + 1.0), grid);
    } else {
        struct m_clip *c = ui_focused_is(&vw_clip) && cl_clip() ? cl_clip() : ui_sel_clip();
        if (!c) { ui_flash("No clip selected"); return; }
        live_cmd("quantize %d %.4f %d", c->track, c->start, grid);
    }
    snprintf(b, sizeof b, "Quantize %s", rec_quants[grid]); ui_flash(b);
}
/* ---- the Automation Mode (Shift + Step Seq, the status bar's AUTO, autom.c) ----
 * A layer like Live's A, never a jump: switching it on or off changes what the Song, the Track level and the Q-Link
 * strip draw, never the view, the level, the focus or the scroll. */
static void k_automation(void) { am_mode_set(!am_mode); }   /* the status bar's AUTO shows it (no message: state is shown) */
static void k_reenable(void) {   /* the status bar's Re-Enable: Live's Re-Enable Automation (all), lit while Live's is */
    if (!tp.reenable) { ui_flash("Nothing overridden"); return; }
    live_cmd("reenable"); tp.reenable = 0; model_dirty = 1;
}
/* the status bar's Follow, beside Stop: Live's Follow (song.view.follow_song), one state with Live's window; while it
 * is on and Live plays, the Song and Track level turn their page with the playhead too (overview.c follow_page) */
static void k_follow(void) {
    tp.follow = !tp.follow; follow_paused = 0;
    live_cmd("follow %d", tp.follow);
    if (follow_page()) model_dirty = 1;
    model_dirty = 1;
}
static void ui_bank(int d);
static void k_full_level(void) { pads_level_set(PL_FULL); }
static void k_half_level(void) { pads_level_set(PL_HALF); }
static void k_16_levels(void) { pads_level_set(PL_16); }
static void k_notes(void) { ui_go(&vw_notes); }
static void k_qlink_edit(void) { ui_go(&vw_user); uq.assign = 1; model_dirty = 1; }   /* Q-Link Edit: Assign on */
/* Note Repeat: held (ui_panel); its Shift label latches; the table's fn marks the key */
static void k_repeat(void) {}
static void k_repeat_latch(void) { pads_repeat_latch_toggle(); }
static void k_bank_a(void) { pads_bank_set(0); }
static void k_bank_b(void) { pads_bank_set(1); }
static void k_bank_c(void) { pads_bank_set(2); }
static void k_bank_d(void) { pads_bank_set(3); }
static void k_bank_next(void) { ui_bank(1); }
static void k_bank_prev(void) { ui_bank(-1); }

/* in: the panel's input number (cc: 1 for keys that report as a controller); led: its LED. A key without a
 * function stays dark and does nothing. topic: the name a view's Help gives the key (NULL: its label; keys sharing
 * one are one line in Help's panel); mx, my, mw, mh: the key on the MPC's front panel (in the panel's layout units,
 * x 165..770, y 75..680; centre and size), where Help's panel draws it. */
struct uikey {
    uint8_t cc, in, led; const char *label, *shift_label, *does, *shift_does; void (*fn)(void), (*shift_fn)(void);
    const char *topic; short mx, my, mw, mh;
};
static const struct uikey ui_keys[] = {
    {0, 0x34, 0x34, "Main", "Grid", "the Song view", "Session (held: pads launch)", k_song, k_session, NULL, 540, 397, 34, 18},
    {0, 0x02, 0x02, "Program Edit", "MIDI Control", "the Devices view", "Swap: the device's presets", k_devices, brw_swap, NULL, 740, 580, 34, 18},
    {0, 0x32, 0x32, "Browse", "Save", "the Browser", "save the Set", brw_open, k_save, NULL, 590, 397, 34, 18},
    {0, 0x74, 0x74, "Track Mix", "Pad Mix", "the Mixer", "Track I/O", k_mixer, k_io, NULL, 640, 397, 34, 18},
    {0, 0x2B, 0x2B, "Track Mute", "Pad Mute", "mute the track; held: the pads are tracks", "solo the track", k_mute, k_solo, NULL, 690, 397, 34, 18},
    {0, 0x2A, 0x2A, "Next Seq", "XYFX", "the next locator (Session: scene)", "previous locator (scene)", k_next_cue, k_prev_cue, NULL, 740, 397, 34, 18},
    {0, 0x7B, 0x7B, "Menu", "Prefs", "Home (again: back)", "Settings", k_home, k_settings, NULL, 540, 448, 34, 18},
    {0, 0x35, 0x35, "Tap Tempo", "Master", "tap the tempo", "the Tempo page", k_tap, k_tempo, NULL, 740, 448, 34, 18},
    {0, 0x29, 0x29, "Step Seq", "Automation", NULL, "Automation Mode on / off", NULL, k_automation, NULL, 540, 580, 34, 18},
    {0, 0x0C, 0x0C, "TC", "On/Off", "quantize the clip or the notes", "record quantize on / off", k_quantize, k_rec_quant, NULL, 590, 580, 34, 18},
    {0, 0x7D, 0x7D, "Sampler", "Looper", "loop = the selection or clip", "loop on / off", k_loop_clip, k_loop, NULL, 640, 580, 34, 18},
    {0, 0x06, 0x06, "Sample Edit", "Q-Link Edit", "the Clip view", "assign user Q-Links", k_clip, k_qlink_edit, NULL, 690, 580, 34, 18},
    {1, 0x77, 0x49, "Rec", NULL, "record-ready: the next Play records (again: off)", "arm the track in Live", k_rec, k_arm, NULL, 540, 648, 34, 18},
    {0, 0x50, 0x50, "Overdub", NULL, "MIDI overdub on / off", "automation pass on / off", k_overdub, k_autopass, NULL, 590, 648, 34, 18},
    {1, 0x75, 0x51, "Stop", NULL, "stop", NULL, k_stop, NULL, NULL, 640, 648, 34, 18},
    {1, 0x76, 0x52, "Play", NULL, "play", NULL, k_play, NULL, NULL, 690, 648, 34, 18},
    {0, 0x53, 0x53, "Play Start", NULL, "play from the start", "play from the loop start", k_play_start, k_play_loop, NULL, 740, 648, 34, 18},
    {0, 0x43, 0x43, "Undo", "Redo", "undo (the message line names it)", "redo", k_undo, k_redo, NULL, 740, 497, 34, 18},
    {0, 0x37, 0x37, "-", NULL, "back", "previous preset or sample", k_back, brw_prev, NULL, 612, 516, 22, 12},
    {0, 0x36, 0x36, "+", NULL, "Add (the view's)", "next preset or sample", k_add, brw_next, NULL, 660, 516, 22, 12},
    {0, 0x00, 0x00, "Q-Link", NULL, "the next Q-Link bank", "the previous Q-Link bank", k_bank_next, k_bank_prev, "Q-Link key", 718, 215, 34, 14},
    {0, 0x7A, 0x7A, "Copy", "Delete", "pick up a copy", "delete (asks first)", k_copy, k_delete, NULL, 190, 498, 44, 22},
    {0, 0x09, 0x09, "Erase", NULL, "clear, on release (asks first); held + a Q-Link: its default", NULL, k_erase, NULL, NULL, 190, 568, 44, 34},
    {0, 0x27, 0x27, "Full Level", "Half Level", "the pads at full velocity (again: off)", "pads at half velocity", k_full_level, k_half_level, NULL, 190, 397, 44, 22},
    {0, 0x28, 0x28, "16 Levels", "Notes", "the last pad at 16 velocities (again: off)", "Notes page: pads, scale", k_16_levels, k_notes, NULL, 190, 448, 44, 22},
    {0, 0x0B, 0x0B, "Note Repeat", "Latch", "repeat while held (Q-Link 1: the rate)", "note repeat stays on", k_repeat, k_repeat_latch, NULL, 190, 625, 44, 34},
    {0, 0x23, 0x23, "Pad Bank A", NULL, "the pads' page: Drum Rack window, octave or scenes", NULL, k_bank_a, NULL, "Pad Bank A-D", 687, 307, 30, 16},
    {0, 0x24, 0x24, "Pad Bank B", NULL, "the pads' page: Drum Rack window, octave or scenes", NULL, k_bank_b, NULL, "Pad Bank A-D", 737, 307, 30, 16},
    {0, 0x25, 0x25, "Pad Bank C", NULL, "the pads' page: Drum Rack window, octave or scenes", NULL, k_bank_c, NULL, "Pad Bank A-D", 687, 345, 30, 16},
    {0, 0x26, 0x26, "Pad Bank D", NULL, "the pads' page: Drum Rack window, octave or scenes", NULL, k_bank_d, NULL, "Pad Bank A-D", 737, 345, 30, 16},
};
#define UI_NKEYS (int)(sizeof ui_keys / sizeof ui_keys[0])
#define UI_SHIFT_IN 0x31
static int ui_key_down[UI_NKEYS];

static int ui_blink(void) { return (int)(now_s() * 2.5) & 1; }   /* a blinking light's phase: bright / dim */
static int ui_key_needs_live(void (*f)(void));
static int ui_live_silent(void) { return !have_structure || song_stale(); }   /* not answering (or not yet) */
static int ui_key_lit(const struct uikey *k) {   /* 0 off, 1 dim (it does something), 3 bright (its state is on) */
    if (!k->fn) return 0;   /* only a Shift function (Step Seq): dark */
    if (k->fn && ui_key_needs_live(k->fn) && ui_live_silent()) return 0;   /* Live silent: the key does nothing (ui_fire) */
    /* Play, Rec and Overdub are a light above the key: on or off; a blink stays lit (bright / dim) */
    if (k->fn == k_play) return tp.playing ? 3 : tp.armed ? (ui_blink() ? 3 : 1) : 0;   /* armed: Live waits for Link's bar */
    if (k->fn == k_rec) return recstate.running || tp.rec ? 3 : recstate.ready ? (ui_blink() ? 3 : 1) : 0;   /* ready: blinks */
    if (k->fn == k_overdub) return tp.overdub ? 3 : 0;
    if (k->fn == k_loop_clip) return tp.loop ? 3 : 1;
    if (k->fn == k_song) return ui_fview() == &vw_song || ui_fview() == &vw_session ? 3 : 1;
    if (k->fn == k_devices) return ui_fview() == &vw_devices ? 3 : 1;
    if (k->fn == brw_open) return ui_fview() == &vw_browser ? 3 : 1;
    if (k->fn == k_home) return ui_fview() == &vw_home || ui_fview() == &vw_settings ? 3 : 1;
    if (k->fn == k_tap) return ui_fview() == &vw_tempo ? 3 : 1;
    if (k->shift_fn == k_rec_quant) return rec_quantize() ? 3 : 1;
    if (k->fn == k_clip) return ui_fview() == &vw_clip ? 3 : 1;
    if (k->fn == k_mixer) return ui_fview() == &vw_mixer || ui_fview() == &vw_io ? 3 : 1;
    if (k->fn == k_add) return ui_fview()->add ? 1 : 0;
    if (k->fn == k_copy) return ui_fview()->copy || ui_fview()->del ? 1 : 0;
    if (k->fn == k_erase) return ui_fview()->erase || ui_any_slot() ? 1 : 0;   /* a clear, or a Q-Link's default */
    if (k->fn == k_mute) return tp.sel >= 0 && tp.sel < song.nt && song.t[tp.sel].mute ? 3 : 1;
    if (k->fn == k_back) return ui.nhist || ui.ring >= 0 || ui.overlay || ui.help ? 1 : 0;
    if (k->fn == k_full_level) return pads_level == PL_FULL || pads_level == PL_HALF ? 3 : 1;
    if (k->fn == k_16_levels) return pads_level == PL_16 ? 3 : 1;
    if (k->fn == k_repeat) return pads_repeat() ? 3 : 1;
    if (k->fn == k_bank_a) return pads_bank_shown() == 0 ? 3 : 1;
    if (k->fn == k_bank_b) return pads_bank_shown() == 1 ? 3 : 1;
    if (k->fn == k_bank_c) return pads_bank_shown() == 2 ? 3 : 1;
    if (k->fn == k_bank_d) return pads_bank_shown() == 3 ? 3 : 1;
    return 1;
}
static void ui_leds(int force) {   /* force: every key again (the panel was cleared: lrmpc.c, the panel's host) */
    static int last[UI_NKEYS + 1], phase;
    if (tp.armed && !tp_armed_live && now_s() - tp_armed_t > 1.0) { tp.armed = 0; model_dirty = 1; }   /* no answer */
    if (tp.armed && ui_blink() != phase) { phase = ui_blink(); model_dirty = 1; }   /* the screen's Play blinks too */
    if (!panel_ready) return;   /* not the panel's host yet: lost; the claim's answer paints them all */
    for (int i = 0; i < UI_NKEYS; i++) {
        int v = ui_key_lit(&ui_keys[i]) + 1;   /* + 1: 0 means "never sent" */
        if (force || v != last[i]) { panel_led(ui_keys[i].led, v - 1); last[i] = v; }
    }
    int sv = (ui_shift() ? 3 : 1) + 1;
    if (force || sv != last[UI_NKEYS]) { panel_led(UI_SHIFT_IN, sv - 1); last[UI_NKEYS] = sv; }
}
/* keys that act on Live: while Live is not answering they do nothing at all (no optimistic local state either) */
static int ui_key_needs_live(void (*f)(void)) {
    static void (*const live[])(void) = {k_play, k_stop, k_play_start, k_play_loop, k_arm, k_rec, k_overdub, k_autoarm, k_autopass, k_mute, k_solo,
        k_next_cue, k_prev_cue, k_undo, k_redo, k_loop, k_loop_clip, k_metro, k_tap, k_rec_quant, k_copy, k_erase,
        k_delete, k_save, k_quantize, k_reenable};   /* not + : the Browser's "into" and the Add list are the MPC's own
                                                      (what the list then adds is refused there while Live is silent) */
    for (size_t i = 0; i < sizeof live / sizeof live[0]; i++) if (live[i] == f) return 1;
    return 0;
}
/* a key pressed: when it opens a view (ui_go ran), the peek starts: held past the long-press time its release
 * returns */
static void ui_fire(const struct uikey *k, int shift);
static void ui_fire_key(int i, int shift) {
    if (uipk.on) ui_peek_cancel();   /* a second key while one is held: navigation, the first one's switch stays */
    struct ui_snap s; ui_snap_take(&s);
    int g0 = ui_go_count;
    uipk.arming = 1; uipk.suspending = 1; uipk.nsusp = 0;
    ui_fire(&ui_keys[i], shift);
    uipk.arming = 0; uipk.suspending = 0;
    if (ui_go_count != g0) {
        uipk.on = 1; uipk.key = i; uipk.full = 0; uipk.t0 = now_s(); uipk.snap = s;
    } else ui_peek_flush();
}
static void ui_key_up(int i) {   /* a view key let go: a tap keeps the view, a hold returns */
    if (!uipk.on || uipk.key != i) return;
    if (now_s() - uipk.t0 >= UI_HOLD) ui_peek_restore();
    else { uipk.on = 0; ui_peek_flush(); }
}
static void ui_fire(const struct uikey *k, int shift) {
    void (*f)(void) = shift ? k->shift_fn : k->fn;
    if (f && ui_live_silent() && ui_key_needs_live(f)) return;   /* dropped (the flash already said why); its light is off */
    if (f) f();
    if (ui.shift_latch && shift) { ui.shift_latch = 0; model_dirty = 1; }   /* the on-screen Shift lasts one action */
}

/* ---- the focused view's inputs ---- */
/* an input a view handled: a view with damage says what changed itself (ui_dirty_view), else the frame is drawn */
static void ui_view_input(const struct viewdef *v) { if (v->damage) ui_dirty_view(v); else model_dirty = 1; }
static void ui_bank(int d) { if (ui_fview()->bank) { ui_fview()->bank(d); ui_view_input(ui_fview()); } }

/* the action row: the focused view's own actions, then the frame's Layout (id UI_LAYOUT) */
#define UI_LAYOUT -1
static int ui_actions(struct uiact *a, int max) {
    memset(a, 0, sizeof *a * (size_t)max);
    int n = ui_fview()->actions ? ui_fview()->actions(a, max - 1) : 0;
    if (ui.overlay) return n;   /* over both panes there is no layout */
    a[n].id = UI_LAYOUT; a[n].arg = 0; a[n].on = 0;
    snprintf(a[n].label, sizeof a[n].label, "%s", ui.detent == UI_COMPACT ? "Layout: Compact" : ui.detent == UI_LARGE ? "Layout: Large" : "Layout: Full");
    a[n].on = ui.detent == UI_FULL;   /* lit while a pane is gone: here is the way back */
    return n + 1;
}
static void ui_action(int id, int arg) {
    if (id == UI_LAYOUT) { ui_set_detent(ui.whole ? UI_COMPACT : (ui.detent + 1) % 3); model_dirty = 1; return; }
    const struct viewdef *v = ui_fview();
    if (v->action) v->action(id, arg);
    if (ui_fview() == v) ui_view_input(v); else model_dirty = 1;   /* an action that opened another view: the frame */
}

/* Q-Link strip: four slots, what each Q-Link turns in the focused view */
static void ui_qlinks(struct uiql *q) {   /* record-ready lends the strip to the take's settings */
    memset(q, 0, sizeof *q * 4);
    if (pads_repeat_held) {   /* Note Repeat held lends Q-Link 1: its rate */
        q[0].valid = 1; q[0].col = UI_ACCENT; snprintf(q[0].name, sizeof q[0].name, "Repeat Rate");
        snprintf(q[0].value, sizeof q[0].value, "%s", pads_rate_names[pads_repeat_rate]); q[0].v = pads_repeat_rate / 7.0;
    } else if (recstate.ready) rec_qlinks(q);
    else if (ui_fview()->qlinks) ui_fview()->qlinks(q);
}
/* a held Q-Link belongs to the view it was touched in until it is let go, even if the focus moves meanwhile: its
 * turns go there and its release ends the gesture there (an automation gesture is never left open) */
static const struct viewdef *ui_qheld[4];
static const struct viewdef *ui_qview(int q) { return q >= 0 && q < 4 && ui_qheld[q] ? ui_qheld[q] : ui_fview(); }
static void ui_qlink_turn(int q, int d) {
    static int racc;
    if (q >= 0 && q < 4 && (uier.qheld >> q & 1)) return;   /* touched for a reset (Erase held): it turns nothing */
    if (pads_repeat_held && !ui_qheld[q]) { if (q == 0) { int s = detent_steps(&racc, d, 3); if (s) pads_repeat_rate_step(s); } return; }
    if (recstate.ready && !ui_qheld[q]) rec_qturn(q, d);
    else if (ui_qview(q)->qturn) ui_qview(q)->qturn(q, d, ui_shift());
}
static void ui_qlink_touch(int q, int on) {
    if (q < 0 || q >= 4) return;
    if (on && uier.held) { uier.qheld |= 1 << q; ui_qlink_reset(q); return; }   /* Erase + Q-Link: its default, no gesture */
    if (!on && (uier.qheld >> q & 1)) { uier.qheld &= ~(1 << q); return; }
    live_cmd("ug %d %d", q, on);   /* the script's undo: a held Q-Link's turns are one step, however slow (undosteps.py) */
    const struct viewdef *v = on ? ui_fview() : ui_qview(q);
    int lent = recstate.ready || pads_repeat_held;
    ui_qheld[q] = on && !lent ? v : NULL;
    if (!lent || !on) { if (v->qtouch) v->qtouch(q, on); }
}
static const char *ui_bank_text(char *b, size_t n) {
    b[0] = 0;
    if (pads_repeat_held) { snprintf(b, n, "Note Repeat"); return b; }
    if (recstate.ready) { snprintf(b, n, "Take"); return b; }
    if (ui_fview()->bank_text) ui_fview()->bank_text(b, n);
    return b;
}

/* ---- drawing ---- */
static int ui_ql_state(const struct uiql *q) { return q->aset ? am_state(q->at, q->ap) : q->astate; }   /* its automation */
static void ui_dim(int x0, int y0, int w, int h) {   /* the unfocused pane: 40 % towards the background */
    int x1 = x0 + w, y1 = y0 + h;
    if (x0 < clx0) x0 = clx0; if (y0 < cly0) y0 = cly0; if (x1 > clx1) x1 = clx1; if (y1 > cly1) y1 = cly1;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) canvas[y][x] = blend(canvas[y][x], UI_BG, 102);
    mark(x0, y0, x1, y1);
}
static void ui_button(int x, int y, int w, int h, const char *label, int on, int ring, int id, int arg) {
    if (on) rbox(x, y, w, h, 5, 0x3A3C3A); else rframe(x, y, w, h, 5, 1, UI_LINE);
    if (ring) rframe(x - 2, y - 2, w + 4, h + 4, 7, 2, UI_ACCENT);
    text_fit(&font_book19, x + (w - text_width(&font_book19, label)) / 2 > x + 8 ? x + (w - text_width(&font_book19, label)) / 2 : x + 8,
             y + (h - font_book19.height) / 2, label, on ? 0xFFFFFF : UI_TEXT, w - 16);
    ui_hit_add(x, y, w, h, id, arg);
}
static void ui_icon_play(int x, int y, int s, uint32_t c) {   /* a triangle s high */
    for (int i = 0; i < s; i++) { int half = (i < s / 2 ? i : s - 1 - i); fill(x, y + i, half + 1, 1, c); }
}
static double ui_offline_t;   /* an input was dropped while Live is not answering: the connection chip flashes */
static void ui_chip(int *rx, int x0, const char *m, uint32_t bg) {   /* a status chip right to left, cut to fit */
    int cy = UI_BAR_H / 2, room = *rx - x0 - 8, tw = text_width(&font_book19, m);
    if (room < 60) return;
    if (tw + 20 > room) tw = room - 20;
    rbox(*rx - tw - 24, 9, tw + 20, UI_BAR_H - 18, 5, bg);
    text_fit(&font_book19, *rx - tw - 14, cy - font_book19.height / 2, m, 0xFFFFFF, tw);
    *rx -= tw + 32;
}
static int ui_carry_text(char *b, size_t n);
static void ui_draw_bar(void) {
    fill(0, 0, SW, UI_BAR_H, UI_BAR);
    fill(0, UI_BAR_H - 1, SW, 1, UI_LINE);
    int cy = UI_BAR_H / 2, x = 0;
    /* back */
    uint32_t bc = ui.nhist || ui.ring >= 0 || ui.overlay || ui.help ? UI_TEXT : 0x505050;
    line_aa(x + 30, cy - 10, x + 20, cy, bc); line_aa(x + 20, cy, x + 30, cy + 10, bc);
    ui_hit_add(x, 0, 52, UI_BAR_H, H_BACK, 0); x += 56;
    /* the focused view: a button opening Home */
    const char *vn = ui_fview()->title ? ui_fview()->title() : ui_fview()->name;
    int vw = text_width(&font_book19, vn) + 40;
    rframe(x, 8, vw, UI_BAR_H - 16, 5, 1, UI_LINE);
    text(&font_book19, x + 12, cy - font_book19.height / 2, vn, 0xFFFFFF);
    line_aa(x + vw - 20, cy - 3, x + vw - 15, cy + 2, UI_DIM); line_aa(x + vw - 15, cy + 2, x + vw - 10, cy - 3, UI_DIM);
    ui_hit_add(x, 0, vw, UI_BAR_H, H_SWITCHER, 0); x += vw + 12;
    /* the selected track */
    if (tp.sel >= 0 && tp.sel < song.nt) {
        const struct m_track *t = &song.t[tp.sel];
        fill(x, 12, 6, UI_BAR_H - 24, pg_lift(t->color));
        int nw = UI_TRANSPORT_X - x - 24; if (nw > 160) nw = 160;   /* the name ends before the transport */
        if (t->arm) nw -= 22;   /* armed for real (Live's Arm; the pads' implicit arm is not shown): a red dot after it */
        text_fit(&font_book19, x + 14, cy - font_book19.height / 2, t->name, UI_TEXT, nw);
        if (t->arm) { int tw = text_width(&font_book19, t->name); circle(x + 14 + (tw < nw ? tw : nw) + 14, cy, 6, UI_REC, 0); }
        ui_hit_add(x, 0, nw + 20, UI_BAR_H, H_TRACK, 0);
    }
    /* transport: Live's Follow, stop, play, record, Live's Automation Arm beside Rec (a record setting, labelled "Auto
     * Arm" so it is not read as "show automation"), MIDI overdub, Live's Re-Enable Automation, position, tempo, loop,
     * metronome */
    x = UI_TRANSPORT_X;
    {   /* Follow: Live's symbol (an arrow into a bar line), gold while on; outlined while a scroll by hand pauses it */
        uint32_t c = tp.follow ? (follow_paused ? UI_ACCENT : UI_BG) : 0x6A6A6A;
        if (tp.follow) { if (follow_paused) rframe(x + 4, 10, 32, UI_BAR_H - 20, 5, 2, UI_ACCENT); else rbox(x + 4, 10, 32, UI_BAR_H - 20, 5, UI_ACCENT); }
        line_aa(x + 10, cy, x + 24, cy, c); line_aa(x + 10, cy + 1, x + 24, cy + 1, c);
        line_aa(x + 24, cy, x + 19, cy - 5, c); line_aa(x + 24, cy + 1, x + 19, cy + 6, c);
        fill(x + 27, cy - 8, 2, 17, c);
        ui_hit_add(x, 0, 40, UI_BAR_H, H_FOLLOW, 0); x += 40;
    }
    fill(x + 12, cy - 8, 16, 16, tp.playing || tp.armed ? UI_DIM : UI_TEXT); ui_hit_add(x, 0, 40, UI_BAR_H, H_STOP, 0); x += 40;
    ui_icon_play(x + 13, cy - 10, 21, tp.playing ? 0x4CD964 : tp.armed ? (ui_blink() ? 0x4CD964 : 0x2A6B38) : UI_TEXT);   /* armed: blinks */
    ui_hit_add(x, 0, 40, UI_BAR_H, H_PLAY, 0); x += 40;
    circle(x + 20, cy, 9, tp.rec ? UI_REC : 0x7A3A34, 0); ui_hit_add(x, 0, 40, UI_BAR_H, H_REC, 0); x += 40;
    {   /* Auto Arm: Live's envelope over its name, red while on, as in Live */
        uint32_t c = tp.autoarm ? UI_REC : 0x6A6A6A;
        int ex = x + 18, ey = 15;
        int px[4] = {ex, ex + 6, ex + 13, ex + 20}, py[4] = {ey + 6, ey - 5, ey + 2, ey - 6};
        for (int i = 0; i < 3; i++) { line_aa(px[i], py[i], px[i + 1], py[i + 1], c); line_aa(px[i], py[i] + 1, px[i + 1], py[i + 1] + 1, c); }
        for (int i = 1; i < 3; i++) fill(px[i] - 2, py[i] - 1, 4, 4, c);
        const char *lb = "Auto Arm";
        text(&font_light13, x + 29 - text_width(&font_light13, lb) / 2, 27, lb, tp.autoarm ? UI_REC : UI_DIM);
        ui_hit_add(x, 0, 58, UI_BAR_H, H_AUTOARM, 0); x += 60;
    }
    {   /* Live's MIDI Arrangement Overdub (+): red while on */
        uint32_t c = tp.overdub ? UI_REC : 0x505050;
        line_aa(x + 6, cy, x + 20, cy, c); line_aa(x + 6, cy + 1, x + 20, cy + 1, c);
        line_aa(x + 13, cy - 7, x + 13, cy + 7, c); line_aa(x + 14, cy - 7, x + 14, cy + 7, c);
        ui_hit_add(x, 0, 28, UI_BAR_H, H_OVERDUB, 0); x += 28;
    }
    {   /* Re-Enable Automation: Live's button, lit while anything is overridden; a tap re-enables all */
        if (tp.reenable) rbox(x + 1, 10, 32, UI_BAR_H - 20, 5, 0x3A3020);
        am_reenable_icon(x + 17, cy, 16, tp.reenable ? 0xFFB040 : 0x505050);
        ui_hit_add(x, 0, 34, UI_BAR_H, H_REENABLE, 0); x += 40;
    }
    {
        double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bt = tp.den > 0 ? 4.0 / tp.den : 1;
        int bar = (int)floor(tp.pos / bl) + 1, beat = (int)floor(fmod(tp.pos, bl) / bt) + 1;
        char b[48]; snprintf(b, sizeof b, "%d.%d", bar, beat);
        text(&font_book19, x, cy - font_book19.height / 2, b, UI_TEXT); x += 58;
        snprintf(b, sizeof b, "%.2f", tp.tempo);
        text(&font_book19, x, cy - font_book19.height / 2, b, UI_TEXT); ui_hit_add(x - 58, 0, 130, UI_BAR_H, H_TEMPO, 0); x += 72;
    }
    rframe(x, cy - 9, 34, 18, 9, 2, tp.loop ? UI_ACCENT : 0x505050); ui_hit_add(x - 4, 0, 40, UI_BAR_H, H_LOOP, 0); x += 40;
    for (int i = 0; i < 4; i++) circle(x + 5 + i * 9, cy, 3, tp.metro ? UI_TEXT : 0x505050, 0);
    ui_hit_add(x - 4, 0, 44, UI_BAR_H, H_METRO, 0); x += 44;
    int chips_x0 = x;   /* status chips live between here and Undo, never over the transport */
    /* right side: undo, redo, Shift, help */
    int rx = SW - 52;
    text(&font_book19, rx + 20, cy - font_book19.height / 2, "?", UI_TEXT); ui_hit_add(rx, 0, 52, UI_BAR_H, H_HELP, 0); rx -= 84;
    if (ui_shift()) rbox(rx + 4, 10, 76, UI_BAR_H - 20, 5, UI_ACCENT); else rframe(rx + 4, 10, 76, UI_BAR_H - 20, 5, 1, UI_LINE);
    text(&font_book19, rx + 18, cy - font_book19.height / 2, "Shift", ui_shift() ? UI_BG : UI_TEXT);
    ui_hit_add(rx, 0, 84, UI_BAR_H, H_SHIFT, 0); rx -= 60;
    text(&font_book19, rx + 8, cy - font_book19.height / 2, "Redo", tp.can_redo && !song_stale() ? UI_TEXT : 0x505050); ui_hit_add(rx, 0, 60, UI_BAR_H, H_REDO, 0); rx -= 60;
    text(&font_book19, rx + 8, cy - font_book19.height / 2, "Undo", tp.can_undo && !song_stale() ? UI_TEXT : 0x505050); ui_hit_add(rx, 0, 60, UI_BAR_H, H_UNDO, 0); rx -= 6;
    {   /* AUTO: the Automation Mode (Shift + Step Seq), lit while on; a tap toggles it */
        const char *m = "AUTO"; int w = text_width(&font_light19, m) + 18;
        if (am_mode) rbox(rx - w, 11, w, UI_BAR_H - 22, 5, 0xB8463C); else rframe(rx - w, 11, w, UI_BAR_H - 22, 5, 1, 0x5A5A5A);
        text(&font_light19, rx - w + 9, cy - font_light19.height / 2, m, am_mode ? 0xFFFFFF : UI_DIM);
        ui_hit_add(rx - w - 4, 0, w + 8, UI_BAR_H, H_AUTO, 0); rx -= w + 10;
    }
    if (song_stale() || !have_structure)   /* connection; a dropped input makes it flash */
        ui_chip(&rx, chips_x0, !have_structure ? "Waiting for Live" :   /* the reason: the Mac's helper talks or not; Live runs */
                !(helper_last > 0 && now_s() - helper_last < 3) ? "No connection" : helper_live ? "Live busy" : "Live closed",
                now_s() - ui_offline_t < 0.6 ? UI_REC : 0x5A2420);
    if (bt.out[0] && bt_alive() && strcmp(bt.state, "idle")) {   /* Bluetooth headphones are the output: a headphones chip, blue while they play, amber
                                        while they do not (connecting, out of reach: Live's audio is on the MPC's outputs
                                        then; Settings and the Bluetooth page say which); a tap opens the Bluetooth page */
        int ok = bt_playing(), w = 42;
        if (rx - w - 4 - chips_x0 >= 40) {
            rbox(rx - w - 4, 9, w, UI_BAR_H - 18, 5, ok ? 0x2E3A48 : 0x6A4A10);
            btv_headphones(rx - w - 4 + 10, cy - 13, ok ? 0xFFFFFF : 0xFFD080);
            ui_hit_add(rx - w - 8, 0, w + 8, UI_BAR_H, H_BT, 0);
            rx -= w + 12;
        }
    }
    if (recstate.ready || recstate.running)   /* an automation pass: REC AUTO */
        ui_chip(&rx, chips_x0, recstate.running ? (recstate.autop ? "REC AUTO" : "REC") : "REC READY",
                recstate.running ? UI_REC : 0x5A2420);
    if (pads_repeat() || pads_level != PL_PADS) {   /* the pads' state: Note Repeat (a tap: the next rate), the velocity mode */
        int r0 = rx; char b[32];
        if (pads_repeat()) { snprintf(b, sizeof b, "Repeat %s", pads_rate_names[pads_repeat_rate]); ui_chip(&rx, chips_x0, b, 0x4A3A10); }
        if (rx < r0) ui_hit_add(rx, 0, r0 - rx, UI_BAR_H, H_REPEAT, 0);
        r0 = rx;
        if (pads_level != PL_PADS) ui_chip(&rx, chips_x0, pads_level == PL_FULL ? "Full Level" : pads_level == PL_HALF ? "Half Level" : "16 Levels", 0x3A3C3A);
        if (rx < r0) ui_hit_add(rx, 0, r0 - rx, UI_BAR_H, H_LEVEL, 0);
    }
    {   /* the take's length (Tempo page); a tap opens the Tempo page */
        int r0 = rx; char b[24];
        if (rec_lengths[recstate.length]) { snprintf(b, sizeof b, "%d Bar%s", rec_lengths[recstate.length], recstate.length == 1 ? "" : "s"); ui_chip(&rx, chips_x0, b, 0x2E3A48); }
        if (rx < r0) ui_hit_add(rx, 0, r0 - rx, UI_BAR_H, H_TEMPO, 0);
    }
}
/* the message line under the status bar: left what the focused view has open (its context) or what is carried, right
 * what just happened (a toast, 1.5 s). Its own row: a message never covers the transport, a view or the Q-Links. A long
 * context is shortened in the middle so its end (the place) stays; the message keeps its room first. */
static void ui_draw_msg(void) {
    int y = UI_MSG_Y, h = UI_MSG_H;
    fill(0, y, SW, h, 0x121212);
    fill(0, y + h - 1, SW, 1, UI_LINE);
    char ctx[200] = "", b[200]; int carry = ui_carry_text(ctx, sizeof ctx);
    if (!carry && !(ui_fview()->context && ui_fview()->context(ctx, sizeof ctx))) ctx[0] = 0;
    int rx = SW - 16;
    if (toast_msg[0]) {   /* right: the message, white on a lifted chip */
        int tw = text_width(&font_light19, toast_msg), room = SW / 2;
        if (tw > room) tw = room;
        rbox(rx - tw - 16, y + 2, tw + 16, h - 4, 4, 0x3A3C3A);
        text_fit(&font_light19, rx - tw - 8, text_mid(&font_light19, y, h), toast_msg, 0xFFFFFF, tw);
        rx -= tw + 32;
    }
    if (ctx[0]) {   /* left: the context (a carry in the Q-Link gold: placing is what the hands do now) */
        text_mid_cut(&font_light19, ctx, rx - 16, b, sizeof b);
        text(&font_light19, 16, text_mid(&font_light19, y, h), b, carry ? UI_ACCENT : UI_TEXT);
    }
}
/* the carry: what is carried and where it would land, "Copy: Bass to Bass 2 at 5.1.1";
 * the message line shortens a long one in the middle, so the place always shows */
static int ui_carry_text(char *b, size_t n) {
    char at[16];
    if (cp.on && !cp.sent) {   /* a region turn, placed when it rests: what it will be */
        const char *what = cp.want.name[0] ? cp.want.name : "Clip";
        char len[24];
        if (cp.kind == CP_START) { cl_bbs(cp.want.start_marker, 0, len, sizeof len); snprintf(b, n, "Start: %s at %s", what, len); }
        else if (cp.kind == CP_END) { cl_bbs(cp.want.end - cp.want.start, 1, len, sizeof len); snprintf(b, n, "End: %s, %s long", what, len); }
        else if (!cp.want.looping) { cl_bbs(cp.want.loop_end - cp.want.loop_start, 1, len, sizeof len); snprintf(b, n, "Start / end: %s, %s long", what, len); }
        else {
            cl_bbs(cp.want.loop_end - cp.want.loop_start, 1, len, sizeof len);
            snprintf(b, n, "Loop: %s, %s long%s", what, len, cp.want.end - cp.orig.end > 1e-6 ? ", the clip lengthened to show it" : "");
        }
        return 1;
    }
    if (es.active) {
        const struct m_clip *c = NULL;
        for (int k = 0; k < song.nc; k++) if (song.c[k].track == es.track && fabs(song.c[k].start - es.start) < 1e-3) c = &song.c[k];
        const char *what = c && c->name[0] ? c->name : es.track >= 0 && es.track < song.nt ? song.t[es.track].name : "Clip";
        const char *to = es.new_track >= 0 && es.new_track < song.nt ? song.t[es.new_track].name : "?";
        bbs(es_ghost_start(), at, sizeof at);
        if (!es.copy && es_edge_shown() && es.new_track == es.track) {   /* a trim: the clip's span, and its loop when it goes along */
            char to_at[16]; bbs(es_ghost_start() + (es.keep_to - es.keep_from), to_at, sizeof to_at);
            snprintf(b, n, "%s: %s, %s to %s%s", ta_edge == EDGE_START ? "Trim start" : "Trim end", what, at, to_at,
                     c && clip_one_loop(c) ? ", its loop along" : "");
            return 1;
        }
        snprintf(b, n, "%s: %s to %s at %s", es.copy ? "Copy" : "Move", what, to, at);
        return 1;
    }
    if (sv.carry.on) {
        int ids[MAX_TRACKS], nc = ss_columns(ids);
        const struct ss_cell *c = ss_cell(sv.carry.track, sv.carry.scene);
        const char *what = c && c->name[0] ? c->name : "Clip";
        int t = sv.carry.col >= 0 && sv.carry.col < nc ? ids[sv.carry.col] : -1;
        const struct ss_scene *sc = ss_scene(sv.carry.row);
        char scn[40]; if (sc && sc->name[0]) snprintf(scn, sizeof scn, "%s", sc->name); else snprintf(scn, sizeof scn, "Scene %d", sv.carry.row + 1);
        snprintf(b, n, "%s: %s to %s, %s", sv.carry.copy ? "Copy" : "Move", what,
                 t >= 0 && t < song.nt ? song.t[t].name : "?", scn);
        return 1;
    }
    return 0;
}
static void ui_draw_divider(int y) {
    fill(0, y, SW, UI_DIV_H, UI_BAR);
    rbox(SW / 2 - 30, y + UI_DIV_H / 2 - 2, 60, 4, 2, ui.div_drag ? UI_TEXT : 0x505050);
    ui_hit_add(0, y - 6, SW, UI_DIV_H + 12, H_DIVIDER, 0);
}
/* the action row: the view's actions in pages that fit (the frame's Layout always at the right, "<" / ">" turn the
 * page; the hardware ring turns it by itself) */
static int ui_act_page, ui_act_np = 1;
static int ui_act_w(const struct uiact *a) { return text_width(&font_book19, a->label) + 28; }
static int ui_act_gap(const struct uiact *a, int i, int n) {   /* the room after action i: none inside a group */
    return i + 1 < n && a[i].grp && a[i + 1].grp == a[i].grp ? 0 : 8;
}
static int ui_act_pages(const struct uiact *a, int n, int room, int *first) {   /* first[p]: the page's first action */
    int p = 0, x = 0; first[0] = 0;
    for (int i = 0; i < n;) {
        int j = i + 1, w = ui_act_w(&a[i]) + ui_act_gap(a, i, n);   /* a group is one unit: never split over pages */
        while (j < n && a[i].grp && a[j].grp == a[i].grp) { w += ui_act_w(&a[j]) + ui_act_gap(a, j, n); j++; }
        if (x + w > room && x > 0) { if (p < 15) first[++p] = i; x = 0; }
        x += w; i = j;
    }
    first[p + 1] = n;
    return p + 1;
}
static void ui_draw_actions(void) {
    static const struct viewdef *shown;   /* another view: its first page */
    if (shown != ui_fview()) { shown = ui_fview(); ui_act_page = 0; }
    struct uiact a[16]; int total = ui_actions(a, 16);
    int n = ui.overlay ? total : total - 1;   /* the last one is the frame's Layout (none over both panes) */
    fill(0, UI_ACT_Y, SW, UI_ACT_H, UI_BAR);
    fill(0, UI_ACT_Y, SW, 1, UI_LINE);
    if (total <= 0) return;   /* a page over both panes without buttons (Home, Settings): no action row */
    int y = UI_ACT_Y + 8, h = UI_ACT_H - 16, lw = ui.overlay ? 0 : ui_act_w(&a[n]);
    if (!ui.overlay) ui_button(SW - lw - 10, y, lw, h, a[n].label, a[n].on, ui.ring == n, H_ACTION, n);
    int first[17], room = SW - lw - 30 - 2 * 52;   /* room for "<" and ">" if paged */
    int np = ui_act_pages(a, n, SW - lw - 30, first) > 1 ? ui_act_pages(a, n, room, first) : 1;
    if (np == 1) { first[0] = 0; first[1] = n; }
    ui_act_np = np;
    if (ui.ring >= 0 && ui.ring < n) for (int p = 0; p < np; p++) if (ui.ring >= first[p] && ui.ring < first[p + 1]) ui_act_page = p;
    if (ui_act_page >= np) ui_act_page = np - 1;
    if (ui_act_page < 0) ui_act_page = 0;
    int x = 10;
    if (np > 1) { ui_button(x, y, 44, h, "<", 0, 0, H_ACTPAGE, -1); x += 52; }
    for (int i = first[ui_act_page]; i < first[ui_act_page + 1]; i++) {
        int w = ui_act_w(&a[i]);
        if (a[i].grp) {   /* a group: one container, its segments inside (the lit one filled), divided by lines */
            int g0 = i == first[ui_act_page] || a[i - 1].grp != a[i].grp, gw = 0;
            if (g0) {
                for (int j = i; j < first[ui_act_page + 1] && a[j].grp == a[i].grp; j++) gw += ui_act_w(&a[j]);
                rframe(x, y, gw, h, 5, 1, 0x5A5C5A);
            } else fill(x, y + 8, 1, h - 16, UI_LINE);
            if (a[i].on) rbox(x + 2, y + 2, w - 4, h - 4, 4, 0x4A4C4A);
            if (ui.ring == i) rframe(x - 2, y - 2, w + 4, h + 4, 7, 2, UI_ACCENT);
            text_fit(&font_book19, x + (w - text_width(&font_book19, a[i].label)) / 2, y + (h - font_book19.height) / 2, a[i].label,
                     a[i].on ? 0xFFFFFF : UI_TEXT, w - 8);
            ui_hit_add(x, y, w, h, H_ACTION, i);
        } else ui_button(x, y, w, h, a[i].label, a[i].on, ui.ring == i, H_ACTION, i);
        x += w + ui_act_gap(a, i, n);
    }
    if (np > 1) ui_button(SW - lw - 10 - 52, y, 44, h, ">", 0, 0, H_ACTPAGE, 1);
}
static void ui_draw_qlinks(void) {
    struct uiql q[4]; ui_qlinks(q);
    fill(0, UI_QL_Y, SW, UI_QL_H, UI_BG);
    fill(0, UI_QL_Y, SW, 1, UI_LINE);
    int sw = SW / 4;
    for (int i = 0; i < 4; i++) {
        int x = i * sw;
        if (i) fill(x, UI_QL_Y + 10, 1, UI_QL_H - 20, UI_LINE);
        int touched = qlink_touched >> i & 1;
        ui_hit_add(x, UI_QL_Y, sw, UI_QL_H, H_QLINK, i);
        if (!q[i].valid) continue;
        int cx = x + 44, cy = UI_QL_Y + UI_QL_H / 2 + 2;
        pg_dial(cx, cy, 24, q[i].v < 0 ? 0 : q[i].v > 1 ? 1 : q[i].v, q[i].neutral, touched ? 0xFFFFFF : q[i].col, 1);
        int st = ui_ql_state(&q[i]);
        text_fit(&font_light19, x + 82, UI_QL_Y + 14, q[i].name, PG_LABEL, sw - 92 - (st ? 16 : 0));
        if (st) am_mark(x + sw - 16, UI_QL_Y + 24, st, 5);   /* automated: red, overridden: grey (as Live) */
        if (am_mode && q[i].aset && st) {   /* the Automation Mode: the slot's automation around the playhead (two bars) */
            double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, pos = song_beat_now();
            int cx0 = x + 82, cw = sw - 98, cy0 = UI_QL_Y + 64, ch = 16;
            struct am_shown as = am_shown_pid(q[i].at, q[i].ap);
            fill(cx0, cy0, cw, ch, 0x161616);
            am_draw_lane(q[i].at, as, cx0, cy0, cw, ch, pos - bl, pos + bl, 0);
            fill(cx0 + cw / 2, cy0, 1, ch, 0x8A8A8A);   /* now */
            text_fit(&font_book19, x + 82, UI_QL_Y + 38, q[i].value, touched ? 0xFFFFFF : q[i].col, sw - 92);
        } else text_fit(&font_book19, x + 82, UI_QL_Y + 42, q[i].value, touched ? 0xFFFFFF : q[i].col, sw - 92);
    }
    char b[64]; ui_bank_text(b, sizeof b);
    if (b[0]) {   /* which bank the Q-Links are on */
        int w = text_width(&font_light19, b) + 20;
        fill(SW - w - 8, UI_QL_Y - 12, w, 24, UI_BG); rframe(SW - w - 8, UI_QL_Y - 12, w, 24, 4, 1, UI_ACCENT);
        text(&font_light19, SW - w + 2, UI_QL_Y - 12 + (24 - font_light19.height) / 2, b, UI_ACCENT);
    }
}
/* ---- the panel's places (layout units: x 165..770, y 75..680) ----
 * Help's Keys page and the Shift legend list the controls in the panel's reading order: the left column, the pads, the top
 * right, then the right block row by row. */
static double ui_panel_rank(int mx, int my, int mw, double bx, double by) {
    int area = mx < 230 ? 0 : mw > 200 ? 1 : my < 370 ? 2 : 3;
    return area * 1e6 + (area == 3 ? (int)(by / 25) * 1000 + bx : by * 1000 + bx);
}

/* the Shift legend (a double tap on Shift): the keys' Shift functions in the panel's order, column by column; each a
 * button (the touch path of every Shift function) */
static void ui_draw_legend(void) {
    int y0 = UI_PANES_Y, h = UI_PANES_H;
    fill(0, y0, SW, h, 0x121212);
    int idx[UI_NKEYS], n = 0; double rk[UI_NKEYS];
    for (int i = 0; i < UI_NKEYS; i++) {
        const struct uikey *kk = &ui_keys[i];
        if (!kk->shift_does) continue;
        rk[n] = ui_panel_rank(kk->mx, kk->my, kk->mw, kk->mx, kk->my); idx[n++] = i;
    }
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && rk[b - 1] > rk[b]; b--) { double t = rk[b]; rk[b] = rk[b - 1]; rk[b - 1] = t; int u = idx[b]; idx[b] = idx[b - 1]; idx[b - 1] = u; }
    int cols = 3, cw = (SW - 40) / cols, rows = (n + cols - 1) / cols, row = 40, lw = 138;
    for (int k = 0; k < n; k++) {
        const struct uikey *kk = &ui_keys[idx[k]];
        int x = 20 + (k / rows) * cw, y = y0 + 16 + (k % rows) * row;
        uint32_t c = kk->shift_fn ? UI_TEXT : 0x505050;
        text_fit(&font_light19, x, y + 8, kk->shift_label ? kk->shift_label : kk->label, kk->shift_fn ? UI_REC : 0x603030, lw - 8);
        text_fit(&font_book19, x + lw, y + 8, kk->shift_does, c, cw - lw - 12);
        if (kk->shift_fn) ui_hit_add(x, y, cw - 8, row - 4, H_LEGEND, idx[k]);
    }
}

/* ---- Help ----
 * Four tabs: This view (the focused view's controls in its current level or tab, on the screen and on the panel),
 * Keys (the MPC's front panel, numbered, with what each control does in the focused view), Screen (the frame's own
 * controls) and Glossary. Every line is whole: text wraps in its column, and a tab longer than the page is paged
 * (the page arrows beside the tabs; the wheel walks every page of every tab in order). Tabs: tap; - closes. */
#define UI_HELP_TABS 4
#define UI_HELP_LH 23            /* a line */
#define UI_HELP_TOP (UI_PANES_Y + 56)
#define UI_HELP_BOT (UI_PANES_Y + UI_PANES_H - 8)
static int ui_help_page;         /* the page of the tab shown */
static int ui_help_pick = -1;    /* Keys: the entry tapped (framed on the panel and in the list), -1 none */
static void ui_help_set(int tab) { ui.help = tab; ui_help_page = 0; ui_help_pick = -1; model_dirty = 1; }
static const char *const *ui_view_help(const struct viewdef *v) { return v->help_now ? v->help_now() : v->help; }

static const char *const ui_glossary[] = {
    "#The Set", "",
    "Arrangement", "the song on a timeline: the Song view (Main)",
    "Session", "clips in slots, launched in any order: the Session view (Shift + Main)",
    "Scene", "a row of Session slots launched together",
    "Track level", "one track large with its clips: a wheel press on a track in the Song",
    "Clip", "a piece of notes or audio on a track; it opens in the Clip view",
    "Group", "a track holding tracks; folded, its tracks are hidden (Fold)",
    "Return track", "a track fed by the other tracks' sends (reverb, delay)",
    "Send", "how much of a track goes to a return track",
    "Locator", "a named point in the arrangement (Next Seq / XYFX)",
    "Loop brace", "the part of the song that repeats while the loop is on (Sampler, Shift + Sampler)",
    "Time selection", "bars dragged on the Song's ruler: Copy duplicates them, Sampler loops them",
    "Device", "an instrument or effect on a track; its page shows Ableton's parameter banks",
    "Rack", "a device holding chains of devices",
    "Bank", "a device's parameters in groups of 8; the Q-Links reach 4 of them (the gold frame)",
    "Swap", "the Browser on the selected device: another preset loads in its place (Shift + Program Edit)",
    "Warp", "audio stretched to follow the tempo; warp markers pin its beats",
    "#Recording", "",
    "Record-ready", "Rec pressed: the next Play starts a take (Rec again: off)",
    "Take", "one recording pass; Live keeps every pass of a loop in the track's take lanes",
    "Arm", "Live's record switch of a track (a red dot); Shift + Rec arms the selected track",
    "Exclusive Arm", "Live's preference: arming one track disarms the others (the message line names them)",
    "Overdub", "recording adds notes to what is there instead of replacing it",
    "Quantize", "notes moved to the grid (TC); record quantize does it while recording (Shift + TC)",
    "Punch In / Out", "a take records only inside the loop brace (the Tempo page)",
    "#Automation", "",
    "Automation", "a control's changes over time; red: automated, grey: overridden (as in Live)",
    "Automation Mode", "Shift + Step Seq or AUTO: every lane draws its track's automation (Live's A); nothing moves",
    "Pin", "Track level, Automation Mode: the lane keeps its parameter instead of following the one touched",
    "Auto Arm", "Live's Automation Arm (beside Rec): a take or a pass writes the controls you turn",
    "Automation pass", "Shift + Overdub: Live records automation only; armed tracks' inputs are off until it ends",
    "Touch", "a Q-Link writes automation while it is touched, then Live's automation goes on",
    "Overridden", "an automated control turned by hand: Live holds it (grey) until Re-Enable",
    "Re-Enable", "the status bar's arrow, lit while something is overridden: Live plays all automation again",
    "Hatched", "a stretch that may differ from the saved Set (changed in Live since the last save)",
    "Reset", "Erase held + a Q-Link (or a tap on its slot): the parameter to its default",
    "#Working on the MPC", "",
    "Focus", "the pane that gets the wheel, the keys and the Q-Links; the other one is dimmed",
    "Layout", "Compact, Large or Full: how the device page and the Song / Clip share the screen",
    "Carry", "a clip picked up (Copy, or a drag): the wheel moves it, a press places it, - puts it back",
    "Peek", "a view key held: its view while held, back as it was on release; a tap switches",
    "Confirm deleting", "Settings: Erase on notes and Delete ask first; the sheet's Don't ask again turns it off",
    "Fold (Clip)", "the piano roll shows only the pitches that have notes",
    "Key (Clip)", "the piano roll shows the Set's scale; with Pads follow Key also the pads' In Key",
    "Follow Live", "Settings: the MPC and Live's window share one selected track",
    "Audio from Live", "Live's audio on the MPC's outputs or Bluetooth headphones, over Link Audio (Settings)",
    NULL};
/* the frame's own controls on the screen (the same in every view) */
static const char *const ui_screen_help[] = {
    "#The status bar, left to right", "",
    "<", "back, as the - key",
    "View name", "Home: every view as a tile",
    "Track name", "the selected track (a red dot: armed in Live); a tap: the Song view",
    "Follow", "Live's Follow (the arrow into a bar, gold: on): while Live plays, the Song and Track level turn their page with the playhead, as Live's window; a scroll by hand pauses it (outlined) until Play, Follow or a new playhead",
    "Stop, Play, Rec", "the transport; Rec is record-ready (it blinks until Play)",
    "Auto Arm", "Live's Automation Arm (red: on): takes and passes write the controls you turn",
    "+", "Live's MIDI overdub (red: on); with Shift: an automation pass",
    "Re-Enable", "the arrow, lit while automation is overridden; a tap: Live plays all automation again",
    "Position, tempo", "bar.beat and BPM; a tap: the Tempo page",
    "Loop", "Live's loop on / off (gold: on)",
    "Dots", "the metronome on / off",
    "Chips", "REC READY / REC / REC AUTO; Live's connection; the headphones (tap: Bluetooth); Note Repeat (tap: the next rate); Full / Half / 16 Levels (tap: off); a fixed take length (tap: Tempo)",
    "AUTO", "the Automation Mode on / off (red: on)",
    "Undo, Redo", "Live's undo and redo (the message line names the step)",
    "Shift", "Shift for one action; a double tap: the Shift legend",
    "?", "this Help: ? again or - closes it; the wheel turns its pages",
    "Keys in Help", "play, move and open views as always (Help then shows that view); Copy, Delete, Erase, +, TC, Sampler, Shift + - / + do nothing",
    "#Under the status bar", "",
    "Message line", "left: what the focused view has open, or what is carried; right: what just happened",
    "Tap a pane", "focus it: the wheel, the keys and the Q-Links go there (the other pane dims)",
    "Divider", "drag: the device page Compact or Large, or one pane Full (it settles on the nearest)",
    "View key held", "peek: its view over the whole area while held; let go: back as it was",
    "Shift legend", "a double tap on Shift (key or screen): every Shift function, a tap does it; any other input closes it",
    "#At the bottom", "",
    "Action row", "the focused view's buttons, then Layout (Compact, Large, Full); > shows more when they do not fit",
    "Shift + wheel press", "the action row by hardware: the wheel walks, a press fires, - leaves",
    "Q-Link strip", "the four Q-Links: name, value, bank (gold label); drag a slot to turn its Q-Link",
    "Slot dot", "red: automated, grey: overridden; in the Automation Mode two bars of the curve",
    "Erase + slot", "Erase held + a tap on a slot: that parameter to its default",
    NULL};

/* a line of s cut into lines of at most w pixels at its spaces: st / ln the lines' starts and lengths; a word wider
 * than w is cut (text_cut_add: Help's test fails on it) */
static int ui_width_n(const struct font *f, const char *s, int n) {
    char b[256]; if (n > 255) n = 255;
    memcpy(b, s, (size_t)n); b[n] = 0;
    return text_width(f, b);
}
static int ui_wrap(const struct font *f, const char *s, int w, int *st, int *ln, int max) {
    int n = 0, i = 0, len = (int)strlen(s);
    while (i < len) {
        while (s[i] == ' ') i++;
        if (!s[i]) break;
        if (n == max) { text_cut_add(s); break; }
        int end = -1, k = i;
        while (k < len) {
            int e = k; while (e < len && s[e] != ' ') e++;
            if (ui_width_n(f, s + i, e - i) > w) break;
            end = e; k = e; while (k < len && s[k] == ' ') k++;
        }
        if (end < 0) {   /* one word wider than the column: as much of it as fits */
            text_cut_add(s);
            end = i + 1; while (end < len && s[end] != ' ' && ui_width_n(f, s + i, end + 1 - i) <= w) end++;
        }
        st[n] = i; ln[n] = end - i; n++; i = end;
    }
    return n;
}
static void ui_text_lines(const struct font *f, int x, int y, const char *s, int w, uint32_t c) {
    int st[12], ln[12], n = ui_wrap(f, s, w, st, ln, 12);
    for (int i = 0; i < n; i++) {
        char b[256]; int l = ln[i] < 255 ? ln[i] : 255;
        memcpy(b, s + st[i], (size_t)l); b[l] = 0;
        text(f, x, y + i * UI_HELP_LH, b, c);
    }
}
static int ui_lines(const struct font *f, const char *s, int w) { int st[12], ln[12]; return ui_wrap(f, s, w, st, ln, 12); }

/* (term, text) pairs, NULL-ended. A term "=..." is the page's title (This view), "#..." a heading over the lines
 * after it. The terms take a column as wide as the longest (within limits), the texts the rest; both wrap. Pages
 * break between pairs, never after a heading. Draws page `page` when draw; returns the number of pages. */
static int ui_help_flow(const char *const *p, int y0, int page, int draw) {
    if (!p) return 1;
    int tcw = 160;
    for (int i = 0; p[i]; i += 2) {
        if (p[i][0] == '=' || p[i][0] == '#') continue;
        int w = text_width(&font_light19, p[i]) + 28;
        if (w > tcw) tcw = w;
    }
    if (tcw > 300) tcw = 300;
    int x0 = 24, tx = x0 + tcw, tw = SW - 24 - tx, pg = 0, y = y0;
    for (int i = 0; p[i]; i += 2) {
        if (p[i][0] == '=') continue;
        int head = p[i][0] == '#', h;
        if (head) {
            h = (y > y0 ? 10 : 0) + UI_HELP_LH + 6;
            int nh = p[i + 2] && p[i + 2][0] != '#' ? UI_HELP_LH * ui_lines(&font_light19, p[i + 3], tw) : 0;
            if (y > y0 && y + h + nh > UI_HELP_BOT) { pg++; y = y0; h = UI_HELP_LH + 6; }
        } else {
            int a = ui_lines(&font_light19, p[i], tcw - 28), b = ui_lines(&font_light19, p[i + 1], tw);
            h = UI_HELP_LH * (a > b ? a : b);
            if (y > y0 && y + h > UI_HELP_BOT) { pg++; y = y0; }
            if (y + h > UI_HELP_BOT) text_cut_add(p[i]);   /* taller than a page: lines lost */
        }
        if (draw && pg == page) {
            if (head) {
                int hy = y + h - UI_HELP_LH - 6;
                text(&font_book19, x0, hy, p[i] + 1, 0xFFFFFF);
                fill(x0, hy + UI_HELP_LH + 1, SW - 48, 1, UI_LINE);
            } else {
                ui_text_lines(&font_light19, x0, y, p[i], tcw - 28, UI_TEXT);
                ui_text_lines(&font_light19, tx, y, p[i + 1], tw, UI_DIM);
            }
        }
        y += h;
    }
    return pg + 1;
}
static const char *ui_help_title(const struct viewdef *v) {   /* This view's title: the help's "=" line, else the level */
    const char *const *h = ui_view_help(v);
    for (int i = 0; h && h[i]; i += 2) if (h[i][0] == '=') return h[i] + 1;
    return v->title ? v->title() : v->name;
}

/* ---- Help's Keys page: the MPC's front panel with what every control does in the focused view ----
 * The keys, their places and both layers come from ui_keys (what the frame runs on); what a key, the wheel, the
 * Q-Links or the pads do in this view comes from the view's own Help lines when it names them ("Wheel", "Copy",
 * "Shift + Copy", "Pad Bank A-D", ...), so the page never needs a table of its own. Shift held (or the on-screen
 * Shift) shows the red layer; a key without a function in the layer shown is dark. The list is paged like the other
 * tabs; the panel shows every number, a tapped one frames its line (on its page). */
static const char *ui_view_says(const char *ctl) {   /* the focused view's Help line for a control, NULL none */
    const char *const *h = ui_view_help(ui_fview());
    for (int i = 0; h && h[i]; i += 2) if (!strcmp(h[i], ctl)) return h[i + 1];
    return NULL;
}
/* the controls that are not keys: where they are, what Help calls them, what they do when the view does not say */
static const struct { const char *name, *topic, *does, *shift_topic, *shift_does; short mx, my, mw, mh, round; } ui_ctl[] = {
    {"Shift", NULL, "the red labels; a double tap: the Shift legend", NULL, NULL, 540, 497, 34, 18, 0},
    {"Wheel", "Wheel", "the focused pane's list", "Shift + wheel", "fine, or the second list", 635, 468, 76, 76, 1},
    {"Wheel press", "Wheel press", "open / confirm", "Shift + wheel press", "the action row by hardware: the wheel walks, a press fires, - leaves", 635, 468, 30, 30, 1},
    {"Q-Link 1-4", "Q-Links", "the four slots of the strip", "Shift + Q-Links", "fine", 610, 242, 36, 230, 2},
    {"Pads", "Pads", NULL, NULL, NULL, 383, 520, 290, 268, 0},
};
#define UI_NCTL (int)(sizeof ui_ctl / sizeof ui_ctl[0])
static const char *ui_pads_does(void) {   /* the pads now (pads.c's mode) */
    if (pads_launch()) return "launch the Session's clips (4 x 4)";
    if (pads_level == PL_16) return "the last pad's note at 16 velocities";
    return pd.have ? "the Drum Rack's pads" : pads_chromatic() ? "notes, every semitone (the Notes page)" : "notes in the Set's key (the Notes page)";
}
/* a key whose job is the focused view's: does it do anything there (Help says "-" when not) */
static int ui_key_acts(void (*f)(void)) {
    const struct viewdef *v = ui_fview();
    if (f == k_add) return v->add != NULL;
    if (f == k_copy) return v->copy != NULL;
    if (f == k_delete) return v->del != NULL;
    if (f == k_erase) return v->erase || ui_any_slot();
    if (f == k_bank_next || f == k_bank_prev) return v->bank != NULL;
    return 1;
}
struct ui_hentry { const char *name, *what; int red, key, ctl; double bx, by; };   /* key / ctl: index, -1 none */
static void ui_badge_at(int mx, int my, int mw, int mh, int round, double *x, double *y) {   /* manual coordinates */
    *x = mx; *y = my;
    if (mw > 200) { *x = mx - mw / 2 + 12; *y = my - mh / 2 + 12; }   /* pads: the top left corner */
    else if (round == 2) *x = mx - 30;                                 /* Q-Links: left of the column */
    else if (round == 1 && mw > 50) { *x = mx - 30; *y = my - 30; }     /* the wheel: on its rim */
}
/* the entries in the manual's order */
static int ui_help_entries(struct ui_hentry *e, int max, int shift) {
    int n = 0;
    for (int i = 0; i < UI_NKEYS && n < max; i++) {
        const struct uikey *k = &ui_keys[i];
        const char *topic = k->topic ? k->topic : k->label;
        int dup = 0;
        for (int j = 0; j < i; j++) if (ui_keys[j].topic && k->topic && !strcmp(ui_keys[j].topic, k->topic)) dup = 1;
        if (dup) continue;   /* one line for the keys of one topic (Pad Bank A-D) */
        char st[64]; snprintf(st, sizeof st, "Shift + %s", topic);
        const char *what;
        int red = shift && k->shift_fn;
        if (red) what = ui_view_says(st) ? ui_view_says(st) : ui_key_acts(k->shift_fn) ? k->shift_does : NULL;
        else if (shift) what = NULL;   /* nothing with Shift (ui_fire) */
        else what = k->fn ? (ui_view_says(topic) ? ui_view_says(topic) : ui_key_acts(k->fn) ? k->does : NULL) : NULL;
        if (!shift && k->fn == k_erase && !ui_fview()->erase && what == k->does) what = "held + a Q-Link: that parameter to its default";
        e[n] = (struct ui_hentry){red ? (k->shift_label ? k->shift_label : k->label) : topic, what, red, i, -1, 0, 0};
        ui_badge_at(k->mx, k->my, k->mw, k->mh, 0, &e[n].bx, &e[n].by);
        n++;
    }
    for (int c = 0; c < UI_NCTL && n < max; c++) {
        const char *what = NULL;
        if (shift) {
            if (ui_ctl[c].shift_topic) what = ui_view_says(ui_ctl[c].shift_topic);
            if (!what) what = ui_ctl[c].shift_does;
        } else if (ui_ctl[c].topic) what = ui_view_says(ui_ctl[c].topic);
        int none = (c == 1 && !ui_fview()->wheel) || (c == 2 && !shift && !ui_fview()->press);   /* the view has none */
        if (!what && !shift && !none) what = ui_ctl[c].does ? ui_ctl[c].does : ui_pads_does();
        e[n] = (struct ui_hentry){ui_ctl[c].name, what, 0, -1, c, 0, 0};
        ui_badge_at(ui_ctl[c].mx, ui_ctl[c].my, ui_ctl[c].mw, ui_ctl[c].mh, ui_ctl[c].round, &e[n].bx, &e[n].by);
        n++;
    }
    double rk[64];
    for (int i = 0; i < n; i++) {
        int mx = e[i].key >= 0 ? ui_keys[e[i].key].mx : ui_ctl[e[i].ctl].mx, my = e[i].key >= 0 ? ui_keys[e[i].key].my : ui_ctl[e[i].ctl].my;
        int mw = e[i].key >= 0 ? ui_keys[e[i].key].mw : ui_ctl[e[i].ctl].mw;
        rk[i] = ui_panel_rank(mx, my, mw, e[i].bx, e[i].by);
    }
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && rk[b - 1] > rk[b]; b--) { double t = rk[b]; rk[b] = rk[b - 1]; rk[b - 1] = t; struct ui_hentry u = e[b]; e[b] = e[b - 1]; e[b - 1] = u; }
    return n;
}
static void ui_help_badge(int cx, int cy, int num, int red) {   /* a number on the panel and in the list */
    char b[8]; snprintf(b, sizeof b, "%d", num);
    int w = text_width(&font_light19, b) + 12; if (w < 24) w = 24;
    rbox(cx - w / 2, cy - 12, w, 24, 12, red ? UI_REC : UI_ACCENT);
    text(&font_light19, cx - text_width(&font_light19, b) / 2, cy - font_light19.height / 2, b, 0x101010);
}
#define UI_KP_W 470                      /* the panel's size on the page */
#define UI_KL_X (12 + UI_KP_W + 18)       /* the list */
/* the list: number, name, what it does (wrapped); returns the pages; page_of: each entry's page */
static int ui_keys_list(const struct ui_hentry *e, int n, int page, int draw, int *page_of) {
    int nw = 0;
    for (int k = 0; k < n; k++) { int w = text_width(&font_light19, e[k].name); if (w > nw) nw = w; }
    if (nw > 150) nw = 150;
    int x0 = UI_KL_X, nx = x0 + 34, tx = nx + nw + 14, tw = SW - 16 - tx, y0 = UI_HELP_TOP - 4, y = y0, pg = 0;
    for (int k = 0; k < n; k++) {
        const char *what = e[k].what ? e[k].what : "-";
        int a = ui_lines(&font_light19, e[k].name, nw), b = ui_lines(&font_light19, what, tw), h = UI_HELP_LH * (a > b ? a : b) + 5;
        if (y > y0 && y + h > UI_HELP_BOT) { pg++; y = y0; }
        if (page_of) page_of[k] = pg;
        if (draw && pg == page) {
            if (k == ui_help_pick) rbox(x0 - 6, y - 3, SW - 8 - x0, h - 1, 5, 0x2A2C2A);
            ui_hit_add(x0 - 6, y - 3, SW - 8 - x0, h, H_HELPKEY, k);
            ui_help_badge(x0 + 14, y + font_light19.height / 2 + 1, k + 1, e[k].red);
            ui_text_lines(&font_light19, nx, y, e[k].name, nw, e[k].red ? UI_REC : UI_TEXT);
            ui_text_lines(&font_light19, tx, y, what, tw, e[k].what ? UI_DIM : 0x505050);
        }
        y += h;
    }
    return pg + 1;
}
static int ui_keys_pages(void) {
    struct ui_hentry e[48]; int n = ui_help_entries(e, 48, ui_shift());
    return ui_keys_list(e, n, 0, 0, NULL);
}
static void ui_draw_keys_help(void) {
    int shift = ui_shift();
    static int shown_shift; if (shift != shown_shift) { shown_shift = shift; ui_help_pick = -1; }
    struct ui_hentry e[48]; int page_of[48], n = ui_help_entries(e, 48, shift);
    int np = ui_keys_list(e, n, 0, 0, page_of);
    if (ui_help_page >= np) ui_help_page = np - 1;
    if (ui_help_pick >= n) ui_help_pick = -1;
    int top = UI_PANES_Y + 50, bot = UI_PANES_Y + UI_PANES_H - 6;
    int pw = UI_KP_W, px = 12;
    double sc = pw / 605.0;
    top += (bot - top - pw) / 2;
#define UIMX(v) (px + (int)(((v) - 165) * sc))
#define UIMY(v) (top + (int)(((v) - 75) * sc))
    /* the panel: body, screen, pads, Q-Links, data wheel */
    rbox(px, top, pw, pw, 20, 0x202020); rframe(px, top, pw, pw, 20, 2, 0x3A3A3A);
    rbox(UIMX(183), UIMY(122), (int)(377 * sc), (int)(243 * sc), 8, 0x0C0C0C);
    text(&font_light19, UIMX(183) + ((int)(377 * sc) - text_width(&font_light19, ui_fview()->name)) / 2,
         UIMY(122) + ((int)(243 * sc) - font_light19.height) / 2, ui_fview()->name, UI_DIM);   /* the view it describes */
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        uint32_t pc = pads_shown_ok ? pads_shown[(3 - r) * 4 + c] : 0;   /* the pads as lit now, as they look */
        rbox(UIMX(240 + c * 73), UIMY(390 + r * 67), (int)(64 * sc), (int)(60 * sc), 6, pc ? pads_screen_rgb(pc) : 0x2E2E2E);
    }
    for (int q = 0; q < 4; q++) circle(UIMX(610), UIMY(145 + q * 65), 17 * sc, 0x3A3A3A, 0);
    circle(UIMX(635), UIMY(468), 38 * sc, 0x2A2A2A, 0); circle(UIMX(635), UIMY(468), 38 * sc, 0x555555, 2); circle(UIMX(635), UIMY(468), 15 * sc, 0x3A3A3A, 0);
    {   /* Shift */
        int w = (int)(34 * sc), h = (int)(18 * sc);
        rbox(UIMX(540) - w / 2, UIMY(497) - h / 2, w, h, 4, shift ? UI_ACCENT : 0x4A4A4A);
    }
    for (int i = 0; i < UI_NKEYS; i++) {   /* the keys: lit as on the panel, dark without a function in this layer */
        const struct uikey *k = &ui_keys[i];
        int w = (int)(k->mw * sc), h = (int)(k->mh * sc), has = shift ? k->shift_fn != NULL : k->fn != NULL;
        int lit = !shift && ui_key_lit(k) == 3;
        uint32_t c = !has ? 0x262626 : shift ? 0x6A2A26 : lit ? 0x8A8C8A : 0x4A4A4A;
        rbox(UIMX(k->mx) - w / 2, UIMY(k->my) - h / 2, w, h, 4, c);
    }
    /* every number on the panel (a topic of several keys: on each); a tap shows its line, on its page */
    for (int k = 0; k < n; k++) {
        const struct ui_hentry *h = &e[k];
        for (int i = 0; i < (h->key >= 0 ? UI_NKEYS : 1); i++) {
            double bx = h->bx, by = h->by;
            if (h->key >= 0) {
                const struct uikey *kk = &ui_keys[i], *k0 = &ui_keys[h->key];
                if (i != h->key && !(k0->topic && kk->topic && !strcmp(k0->topic, kk->topic))) continue;
                ui_badge_at(kk->mx, kk->my, kk->mw, kk->mh, 0, &bx, &by);
            }
            ui_help_badge(UIMX(bx), UIMY(by), k + 1, h->red);
            if (k == ui_help_pick) rframe(UIMX(bx) - 16, UIMY(by) - 15, 32, 30, 15, 2, 0xFFFFFF);
            ui_hit_add(UIMX(bx) - 14, UIMY(by) - 14, 28, 28, H_HELPKEY, k);
        }
    }
#undef UIMX
#undef UIMY
    ui_keys_list(e, n, ui_help_page, 1, NULL);
}
static void ui_help_pick_entry(int k) {   /* a tapped number or line: framed, its page shown */
    struct ui_hentry e[48]; int page_of[48], n = ui_help_entries(e, 48, ui_shift());
    ui_keys_list(e, n, 0, 0, page_of);
    if (k < 0 || k >= n) return;
    ui_help_pick = k; ui_help_page = page_of[k];
}

/* the pages of a tab */
static int ui_help_pages(int tab) {
    if (tab == 1) return ui_help_flow(ui_view_help(ui_fview()), UI_HELP_TOP + 28, 0, 0);
    if (tab == 2) return ui_keys_pages();
    return ui_help_flow(tab == 3 ? ui_screen_help : ui_glossary, UI_HELP_TOP, 0, 0);
}
/* the wheel: the next / previous page, through every tab in order */
static void ui_help_step(int d) {
    if (d > 0) {
        if (ui_help_page + 1 < ui_help_pages(ui.help)) ui_help_page++;
        else { ui.help = ui.help % UI_HELP_TABS + 1; ui_help_page = 0; }
    } else {
        if (ui_help_page > 0) ui_help_page--;
        else { ui.help = (ui.help + UI_HELP_TABS - 2) % UI_HELP_TABS + 1; ui_help_page = ui_help_pages(ui.help) - 1; }
    }
    ui_help_pick = -1; model_dirty = 1;
}
static void ui_help_tabs(int np) {
    static const char *const nm[UI_HELP_TABS] = {"This view", "Keys", "Screen", "Glossary"};
    for (int i = 0; i < UI_HELP_TABS; i++) {
        int x = 24 + i * 170, on = ui.help == i + 1;
        if (on) rbox(x, UI_PANES_Y + 8, 158, 32, 5, 0x3A3C3A); else rframe(x, UI_PANES_Y + 8, 158, 32, 5, 1, UI_LINE);
        text(&font_book19, x + (158 - text_width(&font_book19, nm[i])) / 2, UI_PANES_Y + 8 + (32 - font_book19.height) / 2, nm[i], on ? 0xFFFFFF : UI_DIM);
        ui_hit_add(x, UI_PANES_Y + 8, 158, 32, H_HELPTAB, i + 1);
    }
    if (np > 1) {   /* the pages: < 1 / 2 > */
        char b[16]; snprintf(b, sizeof b, "%d / %d", ui_help_page + 1, np);
        int y = UI_PANES_Y + 8, rx = SW - 24;
        int prev = ui_help_page > 0, next = ui_help_page + 1 < np;
        rframe(rx - 56, y, 56, 32, 5, 1, next ? 0x5A5C5A : UI_LINE);
        text(&font_book19, rx - 28 - text_width(&font_book19, ">") / 2, y + (32 - font_book19.height) / 2, ">", next ? UI_TEXT : 0x505050);
        if (next) ui_hit_add(rx - 56, y, 56, 32, H_HELPPAGE, 1);
        int tw = text_width(&font_book19, b);
        text(&font_book19, rx - 56 - 16 - tw, y + (32 - font_book19.height) / 2, b, UI_DIM);
        int lx = rx - 56 - 32 - tw - 56;
        rframe(lx, y, 56, 32, 5, 1, prev ? 0x5A5C5A : UI_LINE);
        text(&font_book19, lx + 28 - text_width(&font_book19, "<") / 2, y + (32 - font_book19.height) / 2, "<", prev ? UI_TEXT : 0x505050);
        if (prev) ui_hit_add(lx, y, 56, 32, H_HELPPAGE, -1);
    }
}
static void ui_draw_help(void) {
    fill(0, UI_PANES_Y, SW, UI_PANES_H, 0x121212);
    ui_hit_add(0, UI_PANES_Y, SW, UI_PANES_H, H_OVERLAY, 0);
    int np = ui_help_pages(ui.help);
    if (ui_help_page >= np) ui_help_page = np - 1;
    if (ui_help_page < 0) ui_help_page = 0;
    ui_help_tabs(np);
    if (ui.help == 1) {
        const struct viewdef *v = ui_fview();
        text_fit(&font_book19, 24, UI_HELP_TOP - 4, ui_help_title(v), 0xFFFFFF, SW - 48);
        ui_help_flow(ui_view_help(v), UI_HELP_TOP + 28, ui_help_page, 1);
        return;
    }
    if (ui.help == 3) { ui_help_flow(ui_screen_help, UI_HELP_TOP, ui_help_page, 1); return; }
    if (ui.help == 4) { ui_help_flow(ui_glossary, UI_HELP_TOP, ui_help_page, 1); return; }
    ui_draw_keys_help();
}
static int ui_bar_dirty, ui_ph_dirty;   /* the playhead moved: the status bar's position, the playheads */
static int ui_pdirty[2];                /* a pane's view changed (ui_dirty_view): 1 its damage, 2 the whole pane */
static void ui_frame_note(void);
static void ui_draw(void) {
    if (!ui_region_on) {
        ui_nhit = 0;
        wave_gen++;   /* the waves this draw shows (overview.c wave_tick) */
    }
    ui_draw_bar();
    ui_draw_msg();
    int nh_panes = ui_nhit;   /* the hit regions the panes and the divider add from here */
    int uh = ui_upper_h(), ly = ui_lower_y(), lh = ui_lower_h();
    if (uh > 0 && (!ui_region_on || lim_hits(0, UI_PANES_Y, SW, UI_PANES_Y + uh))) {
        clip_set(0, UI_PANES_Y, SW, UI_PANES_Y + uh);
        ui.view[UI_UPPER]->draw(0, UI_PANES_Y, SW, uh, ui.focus == UI_UPPER);
        clip_reset();
        if (ui.focus != UI_UPPER) ui_dim(0, UI_PANES_Y, SW, uh);
    }
    if (ui_div_shown()) ui_draw_divider(UI_PANES_Y + uh);
    if (lh > 0 && (!ui_region_on || lim_hits(0, ly, SW, ly + lh))) {
        clip_set(0, ly, SW, ly + lh);
        ui.view[UI_LOWER]->draw(0, ly, SW, lh, ui.focus == UI_LOWER);
        clip_reset();
        if (ui.focus != UI_LOWER) ui_dim(0, ly, SW, lh);
    }
    if (ui.overlay) {   /* Home, Settings: over both panes */
        if (!ui_hits_off) ui_nhit = nh_panes;   /* what it covers takes no finger (the divider took Home's second row) */
        clip_set(0, UI_PANES_Y, SW, UI_PANES_Y + UI_PANES_H);
        ui.overlay->draw(0, UI_PANES_Y, SW, UI_PANES_H, 1);
        clip_reset();
    }
    if (ui.help) { text_cut_watch = 1; ui_draw_help(); text_cut_watch = 0; }
    else if (ui_legend_on()) { text_cut_watch = 1; ui_draw_legend(); text_cut_watch = 0; }
    ui_draw_actions();
    ui_draw_qlinks();
    if (menu_open) menu_draw();   /* the long-press popup (menus.c): over the frame */
    if (ui_sheet()) ui_sheet()->draw(0, 0, SW, SH, 1);   /* Live's dialog: over everything (the Add list: its panel) */
    mark(0, 0, SW, SH);
    ui_leds(0);
    if (!ui_region_on) { ui_frame_note(); ui_ph_dirty = 0; ui_pdirty[0] = ui_pdirty[1] = 0; }   /* as this full draw left it */
}

/* ---- input: the panel ---- */
/* Live not answering: input that would reach Live is dropped (live_cmd, ui_fire); the connection chip flashes */
static void ui_offline_flash(void) { if (song_stale()) { ui_offline_t = now_s(); model_dirty = 1; } }
/* Live answers again: views that stream ask again (a restarted script knows nothing of them) */
static void ui_reconnect_tick(void) {
    static int was_stale;
    int st = song_stale();
    if (was_stale && !st && mx_users > 0) live_cmd("mixv 1");
    was_stale = st;
    /* the connection chip changes with time alone (its flash ends, the helper goes quiet): drawn when it does */
    static int chip_was = -1;
    int chip = (now_s() - ui_offline_t < 0.6) | (helper_last > 0 && now_s() - helper_last < 3) << 1;
    if (chip != chip_was) { if (chip_was >= 0 && (st || !have_structure)) model_dirty = 1; chip_was = chip; }
}
/* Help open: only ? and - close it. Keys that play, move through the Set or open a view
 * keep their meaning (Help then shows the new view's page); keys that edit what Help covers (Copy, Delete, Erase, +,
 * TC, Sampler, a preset step) do nothing and say how Help closes; the wheel pages, its press does nothing */
static int ui_help_blocks(const struct uikey *k, int shift) {
    void (*f)(void) = shift ? k->shift_fn : k->fn;
    return f == k_copy || f == k_delete || f == k_add || f == k_quantize || f == k_loop_clip || f == brw_prev || f == brw_next;
}
static void ui_help_refuse(void) { ui_flash("Help is open: - or ? closes it"); }
static int ui_panel(const uint8_t *m, int l) {   /* 1: handled (pads stay with lrmpc) */
    if ((m[0] & 0xF0) == 0x90 || (m[0] & 0xF0) == 0xB0) ui_offline_flash();
    (void)l;
    int st = m[0] & 0xF0, ch = m[0] & 15;
    if ((st == 0x90 || st == 0x80) && m[1] == UI_SHIFT_IN && ch != 9) { ui_shift_key(st == 0x90 && m[2]); return 1; }
    if ((st == 0x90 && m[2]) || st == 0xB0) ui_input_used();
    if (ch == 9 && (st == 0x90 || st == 0x80 || st == 0xA0)) {   /* pads */
        for (int p = 0; p < 16; p++) if (pad_notes[p] == m[1]) pads_input(st, p, m[2]);
        return 1;
    }
    if (ui_sheet()) {   /* Live's dialog: the wheel walks its buttons, a press answers; every other key waits. The Add
                           list: - closes it, + adds, any other key closes it and does its own */
        const struct viewdef *sh = ui_sheet();
        int key_down = st == 0x90 && m[2];
        if (st == 0x80 || ((st == 0x90 || st == 0xB0) && !m[2]))   /* a key let go meanwhile is up (else its next */
            for (int i = 0; i < UI_NKEYS; i++)                      /* press would read as still held, and be lost) */
                if (ui_keys[i].in == m[1] && ui_keys[i].cc == (st == 0xB0)) { if (ui_key_down[i]) ui_key_up(i); ui_key_down[i] = 0; }
        if (sh == &vw_confirm && key_down && m[1] != 0x6F && m[1] != 0x37 && m[1] != 0x36 && !(st == 0xB0 && m[1] >= 0x10 && m[1] <= 0x13)) {
            int same = (uicf.key == UIC_ERASE && m[1] == 0x09) || (uicf.key == UIC_DELETE && m[1] == 0x7A);
            for (int i = 0; i < UI_NKEYS; i++)   /* its release does nothing more */
                if (ui_keys[i].in == m[1] && ui_keys[i].cc == (st == 0xB0)) ui_key_down[i] = 1;
            if (m[1] == 0x09) uier.swallow_up = 1, uier.held = 1;
            ui_confirm_done(same);   /* the same key again: confirm; any other: cancel */
            model_dirty = 1;
            return 1;
        }
        if (st == 0xB0 && m[1] == 0x64 && sh->wheel) sh->wheel(m[2] < 64 ? m[2] : m[2] - 128, 0);
        else if (key_down && m[1] == 0x6F && sh->press) sh->press();
        else if (key_down && m[1] == 0x37 && sh->back) sh->back();
        else if (key_down && m[1] == 0x36 && sh->add && !ui_shift()) sh->add();
        else if (st == 0xB0 && m[1] >= 0x10 && m[1] <= 0x13) qlast[m[1] - 0x10] = m[2];   /* stay in sync */
        else if (sh == &vw_addlist && (st == 0x90 || st == 0x80 || st == 0xB0) && !(st == 0x80 && (m[1] == 0x6F || m[1] == 0x37 || m[1] == 0x36))) {
            addl_close(); model_dirty = 1;
            if (st != 0x80) goto not_sheet;   /* the key does its own (its release too, below) */
        }
        model_dirty = 1;
        return 1;
    }
not_sheet:
    if ((st == 0x90 || st == 0x80) && m[1] >= 0x54 && m[1] <= 0x57) {   /* Q-Link touch */
        int qi = m[1] - 0x54, on = st == 0x90 && m[2];
        if (on) qlink_touched |= 1 << qi; else qlink_touched &= ~(1 << qi);
        ui_qlink_touch(qi, on); ui_view_input(ui_qview(qi));
        return 1;
    }
    if (st == 0xB0 && m[1] >= 0x10 && m[1] <= 0x13) {   /* Q-Link turn: absolute -> steps, re-centred near the ends */
        int q = m[1] - 0x10, d = qlast[q] < 0 ? 0 : m[2] - qlast[q];
        if (d > 16 || d < -16) d = 0;
        qlast[q] = m[2];
        if (d) ui_qlink_turn(q, d);
        if (m[2] < 16 || m[2] > 111) { uint8_t r[3] = {0xB0, m[1], 64}; panel_write(r, 3); qlast[q] = 64; }
        return 1;
    }
    if (st == 0xB0 && m[1] == 0x64) {   /* wheel */
        int d = m[2] < 64 ? m[2] : m[2] - 128;
        if (ui.help) { ui_help_step(d); return 1; }   /* Help: its pages, through every tab */
        if (ui.ring >= 0) {
            struct uiact a[16]; int n = ui_actions(a, 16);
            ui.ring = bnd(ui.ring + (d > 0 ? 1 : -1), 0, n - 1); model_dirty = 1;
        } else if (ui_fview()->wheel) ui_fview()->wheel(d, ui_shift());
        return 1;
    }
    if ((st == 0x90 || st == 0x80) && m[1] == 0x6F) {   /* wheel press */
        if (!(st == 0x90 && m[2])) return 1;
        if (ui.help) return 1;   /* Help: the wheel pages; its press opens nothing under it */
        if (ui.ring >= 0) {
            struct uiact a[16]; int n = ui_actions(a, 16);
            if (ui.ring < n) ui_action(a[ui.ring].id, a[ui.ring].arg);
            ui.ring = -1;
        } else if (ui_shift()) { ui.ring = 0; if (ui.shift_latch) ui.shift_latch = 0; }
        else if (ui_fview()->press) { const struct viewdef *v = ui_fview(); v->press(); if (v->damage) { ui_dirty_view(v); return 1; } }
        model_dirty = 1;
        return 1;
    }
    if (st != 0x90 && st != 0x80 && st != 0xB0) return 1;
    int is_cc = st == 0xB0, down = (st == 0x90 || st == 0xB0) && m[2] > 0;
    for (int i = 0; i < UI_NKEYS; i++)
        if (ui_keys[i].in == m[1] && ui_keys[i].cc == is_cc) {
            if (ui_keys[i].fn == k_repeat) {   /* Note Repeat: held = on; Shift + press: latched */
                if (down && !ui_key_down[i]) { if (ui_shift()) ui_fire(&ui_keys[i], 1); else pads_repeat_hold(1); }
                else if (!down && ui_key_down[i] && pads_repeat_held) pads_repeat_hold(0);
            } else if (ui_keys[i].fn == k_erase) {   /* Erase: acts on release; held, a Q-Link touch resets it */
                if (ui.help) { if (down && !ui_key_down[i]) ui_help_refuse(); uier.held = 0; }   /* Help open: nothing */
                else if (down != ui_key_down[i]) ui_erase_key(down);
            } else if (ui_keys[i].fn == k_mute) {   /* Track Mute: a press mutes, held it turns the pads into tracks */
                if (down != ui_key_down[i]) pads_track_hold(down);
                if (!down && ui.shift_latch) ui.shift_latch = 0;
            } else if (ui_keys[i].shift_fn == k_session && (down ? !ui_key_down[i] && ui_shift() : pads_grid_held())) {
                if (down) ui_fire(&ui_keys[i], 1);   /* Grid: Session; held: the pads launch */
                pads_grid_hold(down);
            } else if (down && !ui_key_down[i] && ui.help && ui_keys[i].fn == k_back && !ui_shift()) {
                ui.help = 0;   /* - closes Help, and only that */
            } else if (down && !ui_key_down[i] && ui.help && ui_help_blocks(&ui_keys[i], ui_shift())) {
                ui_help_refuse();   /* an edit of what Help covers: nothing (Help stays) */
            } else if (down && !ui_key_down[i]) ui_fire_key(i, ui_shift());
            else if (!down && ui_key_down[i]) ui_key_up(i);
            ui_key_down[i] = down;
            model_dirty = 1;
            return 1;
        }
    return 1;
}

/* ---- input: touch ---- */
enum { UIT_NONE, UIT_FRAME, UIT_DIVIDER, UIT_QLINK, UIT_VIEW, UIT_LOWER };   /* UIT_LOWER: the legacy touch path */
static struct { int kind, id, arg, y0, acc; const struct viewdef *v; } uit[SLOTS];
static void ui_touch_down(int s) {
    ui_offline_flash();
    int x = slot[s].x, y = slot[s].y, arg = 0;
    slot[s].kind = T_NONE; uit[s].kind = UIT_NONE;
    if (ui_sheet()) {   /* Live's dialog takes every finger (a tap outside the Add list closes it: the finger ends there) */
        const struct viewdef *sh = ui_sheet();
        if (sh->touch && sh->touch(0, x, y) && ui_sheet() == sh) { uit[s].kind = UIT_VIEW; uit[s].v = sh; }
        return;
    }
    if (menu_open) {   /* the long-press popup takes the finger: an entry, or a tap elsewhere closes it */
        uit[s].kind = UIT_LOWER; legacy_touch_down(s);
        if (slot[s].kind == T_NONE) uit[s].kind = UIT_NONE;
        return;
    }
    int id = ui_hit_at(x, y, &arg);
    if (id != H_SHIFT && id != H_LEGEND) ui_input_used();
    if (id == H_DIVIDER) { uit[s].kind = UIT_DIVIDER; ui.div_drag = 1; ui.div_from = ui.upper_h; uit[s].y0 = y; model_dirty = 1; return; }
    if (id == H_QLINK && uier.held) { ui_qlink_reset(arg); return; }   /* Erase held + a tap on the slot: its default */
    if (id == H_QLINK) {
        uit[s].kind = UIT_QLINK; uit[s].arg = arg; uit[s].y0 = y; uit[s].acc = 0;
        qlink_touched |= 1 << arg; ui_qlink_touch(arg, 1); ui_view_input(ui_qview(arg));
        return;
    }
    if (id != H_NONE && id != H_OVERLAY) { uit[s].kind = UIT_FRAME; uit[s].id = id; uit[s].arg = arg; return; }   /* acts on release */
    if (id == H_OVERLAY) { uit[s].kind = UIT_FRAME; uit[s].id = H_OVERLAY; return; }
    if (ui.overlay) {   /* Home, Settings: the whole pane area */
        const struct viewdef *ov = ui.overlay;
        if (y >= UI_PANES_Y && y < UI_ACT_Y && ov->touch && ov->touch(0, x, y) && ui.overlay == ov) { uit[s].kind = UIT_VIEW; uit[s].v = ov; }
        model_dirty = 1;
        return;
    }
    int uh = ui_upper_h(), ly = ui_lower_y();
    int pane = y < UI_PANES_Y + uh ? UI_UPPER : y >= ly && y < UI_ACT_Y ? UI_LOWER : -1;
    if (pane < 0) return;
    if (pane != ui.focus) { ui_focus(pane); return; }   /* a tap on the other pane only moves the focus there */
    const struct viewdef *v = ui.view[pane];
    if (v->legacy_touch) {   /* lrmpc's own touch path (touch_move / touch_up there too) */
        uit[s].kind = UIT_LOWER;
        legacy_touch_down(s);
        if (slot[s].kind == T_NONE) uit[s].kind = UIT_NONE;
        if (!v->damage) model_dirty = 1;   /* what a finger begins shows at once (a view with damage says what itself) */
        return;
    }
    if (v->touch && v->touch(0, x, y)) { uit[s].kind = UIT_VIEW; uit[s].v = v; ui_view_input(v); }
}
/* A finger on a sheet or an overlay (Home, Settings) belongs to it only while it is up: closed meanwhile (a key, Live's
 * answer, a tap outside), the finger ends without acting on what is no longer shown. A pane's view keeps its finger
 * to the end, so a drag or a gesture it began is always closed. */
static int ui_finger_view_up(int s) {
    const struct viewdef *v = uit[s].v;
    if (!v) return 0;
    if (v == &vw_dialog || v == &vw_addlist || v == &vw_xsleave) return ui_sheet() == v;
    if (v->pane == UI_OVERLAY) return !ui_sheet() && ui.overlay == v;
    return 1;
}
static void ui_touch_move(int s) {
    if (uit[s].kind == UIT_VIEW && !ui_finger_view_up(s)) { uit[s].kind = UIT_NONE; uit[s].v = NULL; return; }
    switch (uit[s].kind) {
    case UIT_DIVIDER: {
        double h = ui.div_from + (slot[s].y - uit[s].y0);
        ui.upper_h = h < 0 ? 0 : h > UI_PANES_H - UI_DIV_H ? UI_PANES_H - UI_DIV_H : h;   /* the divider stays on screen */
        model_dirty = 1;
        break;
    }
    case UIT_QLINK: {   /* 3 px per step, up = more */
        uit[s].acc += uit[s].y0 - slot[s].y; uit[s].y0 = slot[s].y;
        int steps = uit[s].acc / 3;
        if (steps) { ui_qlink_turn(uit[s].arg, steps); uit[s].acc -= steps * 3; }
        break;
    }
    case UIT_VIEW: uit[s].v->touch(1, slot[s].x, slot[s].y); ui_view_input(uit[s].v); break;
    }
}
static void ui_touch_up(int s) {
    int x = slot[s].x, y = slot[s].y, arg = 0;
    if (uit[s].kind == UIT_VIEW && !ui_finger_view_up(s)) uit[s].kind = UIT_NONE;
    switch (uit[s].kind) {
    case UIT_DIVIDER: {   /* settle on the nearest detent: Full of the lower pane (top), Compact, Large, Full of the upper */
        static const int dl[4][2] = {{UI_FULL, UI_LOWER}, {UI_COMPACT, UI_UPPER}, {UI_LARGE, UI_UPPER}, {UI_FULL, UI_UPPER}};
        int best = 0;
        for (int d = 1; d < 4; d++)
            if (fabs(ui.upper_h - ui_layout_h(dl[d][0], dl[d][1])) < fabs(ui.upper_h - ui_layout_h(dl[best][0], dl[best][1]))) best = d;
        ui.div_drag = 0;
        ui_set_layout(dl[best][0], dl[best][0] == UI_FULL ? dl[best][1] : ui.full_pane);
        break;
    }
    case UIT_QLINK: qlink_touched &= ~(1 << uit[s].arg); ui_qlink_touch(uit[s].arg, 0); model_dirty = 1; break;
    case UIT_VIEW: uit[s].v->touch(2, x, y); ui_view_input(uit[s].v); break;
    case UIT_FRAME:
        if (ui_hit_at(x, y, &arg) != uit[s].id || arg != uit[s].arg) break;   /* slid off: nothing */
        if (song_stale() && (uit[s].id == H_PLAY || uit[s].id == H_STOP || uit[s].id == H_REC || uit[s].id == H_LOOP ||
                             uit[s].id == H_METRO || uit[s].id == H_UNDO || uit[s].id == H_REDO ||
                             uit[s].id == H_OVERDUB || uit[s].id == H_AUTOARM || uit[s].id == H_REENABLE ||
                             uit[s].id == H_FOLLOW)) break;   /* Live not answering */
        switch (uit[s].id) {
        case H_BACK: ui_back(); break;
        case H_SWITCHER: k_home(); break;   /* the view name: Home, every view as a tile (Help stays: Home's) */
        case H_TEMPO: k_tempo(); break;
        case H_BT: ui_go(&vw_bluetooth); break;
        case H_REPEAT: pads_repeat_rate_step(pads_repeat_rate == 7 ? -7 : 1); break;   /* the next rate, round again */
        case H_LEVEL: pads_level_set(pads_level); break;   /* the pads' own velocity again */
        case H_OVERLAY: break;   /* a tap on Help's page: nothing (only ? and - close it) */
        case H_PLAY: k_play(); break;
        case H_STOP: k_stop(); break;
        case H_REC: k_rec(); break;
        case H_LOOP: k_loop(); break;
        case H_METRO: k_metro(); break;
        case H_OVERDUB:   /* Shift: as the key's (the on-screen Shift lasts one action) */
            if (ui_shift()) { ui.shift_latch = 0; k_autopass(); } else k_overdub();
            break;
        case H_AUTOARM: k_autoarm(); break;
        case H_AUTO: k_automation(); break;
        case H_REENABLE: k_reenable(); break;
        case H_FOLLOW: k_follow(); break;
        case H_UNDO: k_undo(); break;
        case H_REDO: k_redo(); break;
        case H_SHIFT: {   /* one action shifted; a double tap: the legend */
            double t = now_s();
            if (ui.legend_pin) { ui.legend_pin = 0; ui.shift_latch = 0; ui.shift_tap = 0; }
            else if (ui.shift_latch && ui.shift_tap && t - ui.shift_up_t < UI_DOUBLE_TAP && !ui.help) { ui.legend_pin = 1; ui.shift_latch = 0; ui.shift_tap = 0; }
            else { ui.shift_latch = !ui.shift_latch; ui.shift_tap = ui.shift_latch; ui.shift_up_t = t; }
            break;
        }
        case H_HELP: if (ui.help) ui.help = 0; else ui_help_set(1); break;
        case H_HELPTAB: ui_help_set(arg); break;
        case H_HELPPAGE: ui_help_page += arg; ui_help_pick = -1; break;
        case H_HELPKEY: ui_help_pick_entry(arg); break;   /* Help's Keys: a number or a line, framed on its page */
        case H_TRACK: ui_go(&vw_song); break;
        case H_ACTION: { struct uiact a[16]; int n = ui_actions(a, 16); if (arg < n) ui_action(a[arg].id, a[arg].arg); ui.ring = -1; break; }
        case H_ACTPAGE: ui_act_page = (ui_act_page + arg + ui_act_np) % ui_act_np; break;   /* wraps around */
        case H_LEGEND: ui_fire(&ui_keys[arg], 1); ui.legend_pin = 0; ui.shift_used = 1; break;
        }
        model_dirty = 1;
        break;
    }
    uit[s].kind = UIT_NONE; uit[s].v = NULL; slot[s].kind = T_NONE;
}

/* ---- drawing less (the MPC's CPU) ---- */
/* a pane is on screen and nothing covers it (Help, the legend, an overlay, a sheet, a popup) */
static int ui_pane_clear(int pane) {
    if (ui.help || ui_legend_on() || ui.overlay || ui_sheet() || menu_open) return 0;
    return pane == UI_UPPER ? ui_upper_h() > 0 : ui_lower_h() > 0;
}
static int ui_view_clear(const struct viewdef *v) { return v->pane != UI_OVERLAY && ui.view[v->pane] == v && ui_pane_clear(v->pane); }
/* the playhead moved (S): views that show it (Song, Track, Clip: ph_rect) redraw only its columns (ui_draw_playhead)
 * when nothing covers them, else the frame; the status bar only when its position text changes (the Session's slots
 * animate on their own, ss_anim). Only the position: any other field of the transport line draws the frame. */
static int ui_pane_on(int p) { return p == UI_UPPER ? ui_upper_h() > 0 : ui_lower_h() > 0; }
static void pos_moved(void) {
    if (ui.overlay && ui.overlay->ph_rect) { model_dirty = 1; return; }
    for (int p = 0; p < 2; p++) {
        const struct viewdef *v = ui.view[p];
        if (!ui_pane_on(p) || !v->ph_rect) continue;
        if (!ui_view_clear(v)) { model_dirty = 1; return; }
        ui_ph_dirty = 1;
    }
    ui_bar_dirty = 1;
}
/* A region redraw: the whole frame drawn again inside one rectangle only (every primitive is clipped to it; panes
 * outside it are not drawn at all, the touch targets of the last full draw stay). For the playhead: its old and its new
 * columns, ~2 x 500 px instead of the whole screen (the MPC's CPU: lrmpc on the Song while playing). */
static void ui_draw(void);
/* Only the pixels a region redraw changed go to the screen (the rotated copy costs ~9 ms per million pixels): what the
 * rectangle held is kept, and after drawing each band of 16 rows is compared, its changed columns presented. The
 * screen shows everything presented, and anything drawn before is presented first, so an unchanged pixel is already
 * on the screen. */
static uint32_t ui_rg_old[SH][SW];
static void ui_draw_region(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > SW) x1 = SW; if (y1 > SH) y1 = SH;
    if (x1 <= x0 || y1 <= y0) return;
    present();   /* what earlier draws changed */
    for (int y = y0; y < y1; y++) memcpy(&ui_rg_old[y][x0], &canvas[y][x0], sizeof(uint32_t) * (size_t)(x1 - x0));
    lim_set(x0, y0, x1, y1); ui_region_on = 1; ui_hits_off = 1;
    ui_draw();
    ui_hits_off = 0; ui_region_on = 0; lim_set(0, 0, SW, SH);
    ndirty = 0;
    for (int by = y0; by < y1; by += 16) {
        int ey = by + 16 < y1 ? by + 16 : y1, a = x1, b = x0 - 1;
        for (int y = by; y < ey; y++) {
            const uint32_t *n = &canvas[y][0], *o = &ui_rg_old[y][0];
            int l = x0, r = x1 - 1;
            while (l < a && n[l] == o[l]) l++;   /* the band's leftmost and rightmost change (only what widens it) */
            if (l < a) a = l;
            while (r > b && n[r] == o[r]) r--;
            if (r > b) b = r;
        }
        if (b >= a) mark(a, by, b + 1, ey);
    }
    present();   /* the changed pixels of this rectangle */
}
/* the frame's rows as the last draw left them (what a pane's change may change besides the pane): the Q-Link row (the
 * Song's shows the playhead), the action row, the message line */
static uint32_t ui_fnv(uint32_t h, const void *p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u; return h; }
static uint32_t ui_ql_hash(void) {
    struct uiql q[4]; memset(q, 0, sizeof q); ui_qlinks(q);
    char b[64]; ui_bank_text(b, sizeof b);
    uint32_t h = 2166136261u;
    char t[200];
    for (int i = 0; i < 4; i++) {
        int n = snprintf(t, sizeof t, "%d|%s|%s|%.4f|%.4f|%06x|%d|%d;", q[i].valid, q[i].valid ? q[i].name : "", q[i].valid ? q[i].value : "",
                         q[i].valid ? q[i].v : 0, q[i].valid ? q[i].neutral : 0, q[i].valid ? q[i].col : 0, qlink_touched >> i & 1,
                         q[i].valid ? ui_ql_state(&q[i]) : 0);
        h = ui_fnv(h, t, (size_t)(n < (int)sizeof t ? n : (int)sizeof t - 1));
    }
    int curves = 0;
    for (int i = 0; i < 4; i++) curves |= am_mode && q[i].valid && q[i].aset && ui_ql_state(&q[i]);
    if (curves) {   /* the slots' curves move with the playhead (an eighth of a beat) and fill in as they arrive */
        int k[2] = {(int)floor(song_beat_now() * 8), am_gen}; h = ui_fnv(h, k, sizeof k);
    }
    return ui_fnv(h, b, strlen(b));
}
static uint32_t ui_act_hash(void) {
    struct uiact a[16]; int n = ui_actions(a, 16);
    uint32_t h = ui_fnv(2166136261u, &n, sizeof n);
    for (int i = 0; i < n; i++) {
        h = ui_fnv(h, a[i].label, strlen(a[i].label));
        int k[3] = {a[i].on, a[i].grp, a[i].id}; h = ui_fnv(h, k, sizeof k);
    }
    int k[2] = {ui.ring, ui_act_page}; return ui_fnv(h, k, sizeof k);
}
static uint32_t ui_msg_hash(void) {
    char ctx[200] = ""; int carry = ui_carry_text(ctx, sizeof ctx);
    if (!carry && !(ui_fview()->context && ui_fview()->context(ctx, sizeof ctx))) ctx[0] = 0;
    uint32_t h = ui_fnv(2166136261u, ctx, strlen(ctx));
    h = ui_fnv(h, &carry, sizeof carry);
    return ui_fnv(h, toast_msg, strlen(toast_msg));
}
static uint32_t ui_ql_sig, ui_act_sig, ui_msg_sig;
static int ui_rows_sync(void) {   /* the rows that changed since they were drawn: drawn again; 1: any */
    uint32_t q = ui_ql_hash(), a = ui_act_hash(), m = ui_msg_hash();
    int drew = 0;
    if (m != ui_msg_sig) { ui_msg_sig = m; ui_draw_region(0, UI_MSG_Y, SW, UI_MSG_Y + UI_MSG_H); drew = 1; }
    if (a != ui_act_sig) { ui_act_sig = a; ui_draw_region(0, UI_ACT_Y, SW, UI_ACT_Y + UI_ACT_H); drew = 1; }
    if (q != ui_ql_sig) { ui_ql_sig = q; ui_draw_region(0, UI_QL_Y - 12, SW, UI_QL_Y + UI_QL_H); drew = 1; }
    return drew;
}
/* the playheads' rectangles as last drawn (per pane: x0, y0, x1, y1) */
static int ui_ph_have[2], ui_ph_r[2][4];
static int ui_ph_now(int p, int *r) {
    const struct viewdef *v = ui.view[p];
    return ui_pane_on(p) && v->ph_rect && ui_view_clear(v) && v->ph_rect(r);
}
static char ui_bar_shown[16];   /* the status bar's position as last drawn */
static void ui_frame_note(void) {
    playhead_text(ui_bar_shown, sizeof ui_bar_shown);
    for (int p = 0; p < 2; p++) ui_ph_have[p] = ui_ph_now(p, ui_ph_r[p]);
    ui_ql_sig = ui_ql_hash(); ui_act_sig = ui_act_hash(); ui_msg_sig = ui_msg_hash();
}
static int ui_draw_playhead(void) {   /* 1: drew something */
    ui_ph_dirty = 0;
    int drew = 0;
    for (int p = 0; p < 2; p++) {
        int r[4] = {0}, have = ui_ph_now(p, r), *o = ui_ph_r[p];
        int same = ui_ph_have[p] == have && (!have || !memcmp(r, o, sizeof r));
        if (same) {}   /* the same pixels */
        else if (ui_ph_have[p] && have && r[0] < o[2] + 2 && o[0] < r[2] + 2) {   /* overlapping or touching: one rectangle */
            ui_draw_region(r[0] < o[0] ? r[0] : o[0], r[1] < o[1] ? r[1] : o[1], r[2] > o[2] ? r[2] : o[2], r[3] > o[3] ? r[3] : o[3]);
            drew = 1;
        } else {
            if (ui_ph_have[p]) ui_draw_region(o[0], o[1], o[2], o[3]);
            if (have) ui_draw_region(r[0], r[1], r[2], r[3]);
            drew = 1;
        }
        ui_ph_have[p] = have; memcpy(o, r, sizeof r);
    }
    return ui_rows_sync() | drew;   /* the Q-Links that show the playhead (the Song's first) */
}
/* a view's own changes (viewdef damage): its pane's rectangles that changed, or the whole pane, and the frame's rows
 * that changed with them; anything else draws the whole frame (model_dirty) */
static void ui_dirty_view(const struct viewdef *v) {
    if (v->damage && v->pane != UI_OVERLAY && ui.view[v->pane] == v && ui_view_clear(v)) { if (!ui_pdirty[v->pane]) ui_pdirty[v->pane] = 1; }
    else model_dirty = 1;
}
static void ui_dirty_pane(const struct viewdef *v) {
    if (v->pane != UI_OVERLAY && ui.view[v->pane] == v && ui_view_clear(v)) ui_pdirty[v->pane] = 2;
    else model_dirty = 1;
}
#define UI_MAXDMG 24
static int ui_draw_dirty(void) {   /* 1: drew something */
    if (!ui_pdirty[0] && !ui_pdirty[1]) return 0;
    int drew = 0;
    for (int p = 0; p < 2; p++) {
        int how = ui_pdirty[p]; ui_pdirty[p] = 0;
        if (!how) continue;
        const struct viewdef *v = ui.view[p];
        if (!ui_pane_on(p) || !ui_view_clear(v)) { model_dirty = 1; return drew; }   /* covered meanwhile: the frame */
        int y0 = p == UI_UPPER ? UI_PANES_Y : ui_lower_y(), y1 = p == UI_UPPER ? UI_PANES_Y + ui_upper_h() : UI_PANES_Y + UI_PANES_H;
        int rl[UI_MAXDMG][4], n = v->damage ? v->damage(rl, UI_MAXDMG) : -1;   /* asked even for the whole pane: it notes */
        if (how == 2 || n < 0) { ui_draw_region(0, y0, SW, y1); drew = 1; continue; }
        for (int i = 0; i < n; i++) {
            int a = rl[i][1] < y0 ? y0 : rl[i][1], b = rl[i][3] > y1 ? y1 : rl[i][3];
            if (b > a) { ui_draw_region(rl[i][0], a, rl[i][2], b); drew = 1; }
        }
    }
    return ui_draw_playhead() | drew;   /* a playhead those rectangles drew where it is now leaves its old place too; and the rows */
}
static void ui_draw_bar_partial(void) {
    char b[16]; playhead_text(b, sizeof b);
    ui_bar_dirty = 0;
    if (!strcmp(b, ui_bar_shown) || ui_sheet()) return;
    snprintf(ui_bar_shown, sizeof ui_bar_shown, "%s", b);
    ui_hits_off = 1; ui_draw_bar(); ui_hits_off = 0;
}
/* a new Live image only: the graphic's rectangle, at most 30 times a second (the rest of the frame stays) */
static void ui_draw_visual(void) {
    if (ui_upper_h() <= 0 || ui.view[UI_UPPER] != &vw_devices || ui.help || ui.overlay || ui_sheet() || ui_legend_on()) { vis_dirty = 0; return; }
    int x, y, w, h;
    if (!pg_redraw_visual(&x, &y, &w, &h)) return;
    if (ui.focus != UI_UPPER) ui_dim(x, y, w, h);
}

/* ---- the MPC's own selection across Live's changes ----
 * A new structure may have tracks added, deleted or moved in Live (by the person at the Mac). Every track index the
 * MPC holds follows its track by id; what was on a deleted track ends (the clip it had open, a carry) and says so. */
static int remap_one(const int *map, int oldn, int *t) {   /* 1: the track went */
    if (*t < 0) return 0;
    int n = *t < oldn ? map[*t] : -1;
    *t = n;
    return n < 0;
}
static void tracks_remapped(const int *map, int oldn) {
    int was = tp.sel, gone = 0;
    if (was >= 0) {
        int keep = was < oldn ? map[was] : -1;
        if (keep < 0) {   /* the MPC's track was deleted in Live: the track now at its place (the next one that stays) */
            for (int o = was + 1; o < oldn && keep < 0; o++) keep = map[o];
            for (int o = was - 1; o >= 0 && keep < 0; o--) keep = map[o];
            if (keep < 0 && song.nt) keep = 0;
            gone = 1;
        }
        tp.sel = keep;
    }
    if (remap_one(map, oldn, &ta_sel_track)) ta_sel_start = -1;
    if (es.active) {
        int a = remap_one(map, oldn, &es.track), b = remap_one(map, oldn, &es.new_track);
        if (a || b) { es_cancel(); toast("Carry ended: its track was deleted in Live"); }
    }
    if (remap_one(map, oldn, &clipboard.track)) clipboard.valid = 0;
    if (pr.open && remap_one(map, oldn, &pr.track)) cl_clip_gone();   /* its track deleted: the clip with it */
    remap_one(map, oldn, &pr_stage.track);
    remap_one(map, oldn, &cv_track);
    remap_one(map, oldn, &io.track);
    remap_one(map, oldn, &recstate.track);
    remap_one(map, oldn, &cl_slot_track);
    remap_one(map, oldn, &sg_tap_track);
    remap_one(map, oldn, &ctx.track);
    am_remap(map, oldn);
    remap_one(map, oldn, &mx_t.track);
    remap_one(map, oldn, &ss_clip.track);
    if (sv.carry.on && remap_one(map, oldn, &sv.carry.track)) { sv.carry.on = 0; toast("Carry ended: its track was deleted in Live"); }
    remap_one(map, oldn, &sv.ed_track);
    sv.follow_track = -2;
    for (int i = 0; i < SS_TRACKS; i++) remap_one(map, oldn, &ss_tr[i].track);
    for (int i = 0; i < nseries; i++) if (remap_one(map, oldn, &series[i].track)) { series[i] = series[--nseries]; i--; }
    if (gone) toast("Track deleted in Live");
    if (tp.sel != was) { model_dirty = 1; sel_send(); }
}
/* AR <track> <0|1> [<name>|<name>...]: Live's arm of the track the MPC armed or disarmed, and the tracks Live's
 * Exclusive Arm disarmed for it: the message line says what happened in Live */
static void ar_line(char *l) {
    int track = -1, on = 0, f = 0;
    if (sscanf(l + 2, "%d %d %n", &track, &on, &f) < 2 || track < 0 || track >= song.nt) return;
    song.t[track].arm = !!on;
    char b[160], others[120] = "";
    if (f && l[2 + f]) {   /* the names, "a, b, c" */
        size_t k = 0;
        for (const char *c = l + 2 + f; *c && k + 3 < sizeof others; c++) {
            if (*c == '|') { others[k++] = ','; others[k++] = ' '; } else others[k++] = *c;
        }
        others[k] = 0;
    }
    if (on && others[0]) snprintf(b, sizeof b, "Armed %s \xC2\xB7 Exclusive Arm disarmed %s", song.t[track].name, others);
    else snprintf(b, sizeof b, "%s %s", on ? "Armed" : "Disarmed", song.t[track].name);
    toast(b);
    model_dirty = 1;
}
static void sel_apply(int track, int scene) {   /* an MPC action's result: select it, wherever the person was */
    if (track >= 0 && track < song.nt) { tp.sel = track; int v = vis_index_of(track); if (v >= 0) { ov_cursor = v; ov_follow_cursor = 1; } }
    if (scene >= 0) { ss.sel = scene; ss.sel_t = now_s(); }
    sel_sent_t = now_s();   /* the script has it already */
    model_dirty = 1;
}
static void sel_want_try(void) {
    if (sel_want_id < 0) return;
    if (now_s() - sel_want_t > 5) { sel_want_id = -1; return; }   /* never arrived: the person's selection stays */
    for (int n = 0; n < song.nt; n++)
        if (song.t[n].id == sel_want_id) { sel_apply(n, sel_want_scene); sel_want_id = -1; return; }
}
static void sl_line(char *l) {   /* SL <id> [<scene>]: what an MPC action made or moved is selected */
    int id = -1, scene = -1;
    if (sscanf(l + 2, "%d %d", &id, &scene) < 1 || id < 0) return;
    sel_want_id = id; sel_want_scene = scene; sel_want_t = now_s();
    sel_want_try();
}
static void cx_line(char *l) {   /* CX <command> <stale | gone | failed | sample | blocked | refused | end | near | there |
                                  * snapped>: Live did not do it */
    char op[32] = "", why[16] = "";
    if (sscanf(l + 2, "%31s %15s", op, why) < 1) return;
    if (!strncmp(op, "pr_", 3)) { pr_refused(why); return; }   /* the piano roll flags its own edits */
    toast(!strcmp(why, "stale") ? "Not done: Live's tracks changed, try again" :
          !strcmp(why, "gone") ? "Not done: deleted in Live" :
          !strcmp(why, "sample") ? "Not done: the sample ends there" :   /* clip_edit: unwarped audio's edge */
          !strcmp(why, "blocked") ? "Not done: a clip is in the way" :   /* clip_edit: unwarped audio grows later */
          !strcmp(why, "refused") ? "Not done: Live kept the clip's length" :
          !strcmp(why, "end") ? "Not done: Live did not go there" :   /* pos / play_at: Live refused the time */
          !strcmp(why, "near") ? "Not done: a locator is right there" :   /* cue_add: Live's Set would snap onto it */
          !strcmp(why, "there") ? "A locator is already there" :   /* cue_add while playing: on a locator's bar */
          !strcmp(why, "snapped") ? "Live's Set snapped onto a locator and removed it" :
          "Not done in Live");
    if (!strcmp(why, "stale")) model_dirty = 1;
}

static void ui_init(void) {
    settings_load();
    { static int loaded; if (!loaded) { loaded = 1; xh_load_all(); } }   /* the extensions (ext_host.c) */
    pads_shown_ok = 0;
    ui_leds(1);
    model_dirty = 1;
}

#ifdef LR_DEV
/* a known start (test hook 'R', the test host's reset): nothing held, no popup, help, legend, overlay or ring; Song in
 * the lower pane (its overview) with the focus, Devices above, Compact, no history */
static void ui_reset(void) {
    xs_reset(); xsl.open = 0; ct_new.on = 0; ct_point = 0; ct_list = 1;   /* no tool's session */
    for (int i = 0; i < UI_NKEYS; i++) {   /* keys with a held meaning let go */
        if (!ui_key_down[i]) continue;
        if (ui_keys[i].fn == k_mute) pads_track_hold(0);
        else if (ui_keys[i].fn == k_repeat) pads_repeat_hold(0);
        else if (ui_keys[i].shift_fn == k_session && pads_grid_held()) pads_grid_hold(0);
        ui_key_down[i] = 0;
    }
    for (int q = 0; q < 4; q++) if (qlink_touched >> q & 1) ui_qlink_touch(q, 0);
    qlink_touched = 0;
    ui.shift_key = ui.shift_latch = ui.shift_used = ui.shift_tap = ui.legend_pin = 0;
    pads_repeat_latch = 0; pads_level = PL_PADS; pads_repeat_send();
    uipk.on = uipk.full = uipk.nsusp = 0;
    ui.help = 0; ui.ring = -1; ui.nhist = 0;
    ui_set_overlay(NULL);
    ui_show(UI_UPPER, &vw_devices); ui_show(UI_LOWER, &vw_song);
    ui.focus = UI_LOWER; ui_full_saved = -1; ui_set_layout(UI_COMPACT, UI_UPPER);
    main_sub = MAIN_OVERVIEW; ta_mode = TA_SELECT; ta_sub = TS_MOVE;
    am_mode_set(0);
    ui_confirm_on = 1; uicf.open = 0; memset(&uier, 0, sizeof uier);
    model_dirty = 1;
}
#endif
/* leaving: no Q-Link touch (an automation gesture in Live), held pad or lit key stays behind */
static void ui_release_all(void) {
    for (int q = 0; q < 4; q++) if (qlink_touched >> q & 1) ui_qlink_touch(q, 0);
    qlink_touched = 0;
    pads_release_all();
    pads_repeat_held = pads_repeat_latch = 0; pads_repeat_send();   /* no repeat left running in lrhelper */
    for (int i = 0; i < UI_NKEYS; i++) panel_led(ui_keys[i].led, 0);
    panel_led(UI_SHIFT_IN, 0);
}
#ifdef LR_DEV
/* what is on screen, for the test hook 'Q' (state): key=value pairs, spaces in names as _, except the
 * track name, which comes last */
static const char *ui_word(char *b, size_t n, const char *s) {
    snprintf(b, n, "%s", s);
    for (char *c = b; *c; c++) if (*c == ' ') *c = '_';
    return b;
}
static int ui_state_text(char *b, size_t n) {
    const struct viewdef *f = ui_fview();
    char v[48], up[48], lo[48], ov[48];
    int r = snprintf(b, n, "Q sel=%d focus=%s view=%s upper=%s lower=%s overlay=%s help=%d detent=%d full=%s menu=%d sheet=%d peek=%d lane=%d meterpk=%ld name=%s",
                     tp.sel, ui.focus == UI_UPPER ? "upper" : "lower", ui_word(v, sizeof v, f->title ? f->title() : f->name),
                     ui_word(up, sizeof up, ui.view[UI_UPPER]->name), ui_word(lo, sizeof lo, ui.view[UI_LOWER]->name),
                     ui_word(ov, sizeof ov, ui.overlay ? ui.overlay->name : "-"), ui.help, ui.detent,
                     ui.detent != UI_FULL ? "-" : ui.full_pane == UI_UPPER ? "upper" : "lower", menu_open, ui_sheet() != NULL,
                     uipk.on ? 1 + uipk.full : 0, am_mode, mt_packets,
                     tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].name : "-");
    return r < 0 ? 0 : r >= (int)n ? (int)n - 1 : r;
}
#endif
