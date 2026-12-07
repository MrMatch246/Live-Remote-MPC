/* menus.c: the long-press popup at the finger (included by lrmpc.c inside the touch section; ui.c draws it over
 * the frame and hands it every finger while it is open). It is never needed: every action in it is also in the
 * action row or on a key. It opens on
 *   - a track name in the Song's overview: colour, fold, duplicate, delete
 *   - a clip, or an empty spot of a lane: the clip's actions, or Paste, Locator and a new MIDI clip there
 *   - a Session slot (view_session.c): its clip's Copy and Copy to playhead, or Paste into the empty slot
 *   - a note in the piano roll: velocity, length, duplicate, delete
 * Colour opens the colour page (Live's first palette row); a tap outside closes. It never destroys: deleting
 * is Shift + Copy on the selection, at once and undoable, never a hold. */

enum { M_NONE, M_COLOR, M_CTX };
enum { ACT_TRACK_DUP, ACT_TRACK_DEL, ACT_TRACK_COLOR, ACT_TRACK_FOLD, ACT_NOTE_VEL, ACT_NOTE_LEN, ACT_NOTE_DUP,
       ACT_NOTE_DEL, ACT_CTX_MUTE, ACT_CTX_EDIT, ACT_CTX_DUP, ACT_CTX_COPY, ACT_CTX_PASTE, ACT_CTX_COLOR,
       ACT_CTX_DELETE, ACT_CTX_LOCATOR, ACT_CTX_NEWCLIP, ACT_SS_COPY, ACT_SS_TOARR, ACT_SS_PASTE };

/* clipboard: a clip copied from a popup, an arrangement clip (track, start) or a Session clip (session: track, scene);
 * Paste places a copy (one undo step): into the arrangement at a held place, after a held clip, or into an empty
 * Session slot. It names its source: a source moved or deleted since is not pasted. */
static struct { int valid, session, track, scene, midi; double start, len; } clipboard;
/* the popup's target: a track name (trk), a note (piano roll), a clip, an empty spot (track + beat), or a Session
 * slot (ss_track >= 0: ss_track, ss_scene; ss_clip: it holds a clip) */
static struct { int track, clip, x, y, note, trk, ss_track, ss_scene, ss_clip; double beat; } ctx = {.ss_track = -1};
/* the Session's (view_session.c) */
static const char *ss_slot_name(int track, int scene);
static const char *ss_scene_name(int idx);
static double ss_clip_len_of(int track, int scene);   /* the clip's length in beats (its loop when looped); <0 unknown */
static int ss_clip_midi_of(int track, int scene);
/* a place of the arrangement: [a, b) free of clips on the track */
static int arr_free(int track, double a, double b) {
    for (int k = 0; k < song.nc; k++) {
        const struct m_clip *c = &song.c[k];
        if (c->track == track && c->end > c->start && c->start < b - 1e-6 && c->end > a + 1e-6) return 0;
    }
    return 1;
}
/* a new MIDI clip at a place of the arrangement: 4 bars, else 2, else 1 when the longer one would cover a clip; when
 * even a bar would, up to the next clip */
static double new_clip_len(int track, double at) {
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4;
    for (int bars = 4; bars >= 1; bars /= 2) if (arr_free(track, at, at + bars * bar)) return bars * bar;
    double next = 1e12;
    for (int k = 0; k < song.nc; k++)
        if (song.c[k].track == track && song.c[k].start >= at - 1e-6 && song.c[k].start < next) next = song.c[k].start;
    return next - at >= 0.25 && next < at + bar ? next - at : bar;
}
/* a Session clip copied to the arrangement at the playhead on its own track: whether that covers a clip there */
static int ss_toarr_covers(int track, int scene) {
    double len = ss_clip_len_of(track, scene);
    return !arr_free(track, tp.pos, tp.pos + (len > 0 ? len : 1e-3));
}
struct mitem { const char *label; int arg, flags; };

/* the first row of Live's clip / track colour palette (Live snaps any colour to its palette) */
static const uint32_t palette16[16] = {
    0xFF94A6, 0xFFA529, 0xCC9927, 0xF7F47C, 0xBFFB00, 0x1AFF2F, 0x25FFA8, 0x5CFFE8,
    0x8BC5FF, 0x5480E4, 0x92A7FF, 0xD86CE4, 0xE553A0, 0xFF3636, 0xAAAAAA, 0xFFFFFF,
};

static int menu_open;                 /* M_* (also while it slides in or out) */
static struct mitem mi[16]; static int mn; static char mtitle[96];
static int color_for_clip;            /* colour page: clip (1) or track (0) */
static int color_track = -1; static double color_start;   /* its subject: the popup's track, or clip (track, start) */
static int menu_down_item = -1;
static double menu_reveal;            /* 0 hidden .. 1 fully open */
static int anim_on; static double anim_from, anim_to, anim_t0, anim_dur;

/* ---- what the popup holds ---- */
static void add(const char *l, int arg, int flags) { if (mn < 16) mi[mn++] = (struct mitem){l, arg, flags}; }
static void menu_build(int m) {
    lr_stage = "menu build";
    mn = 0; mtitle[0] = 0;
    if (m == M_COLOR) { snprintf(mtitle, sizeof mtitle, "%s colour", color_for_clip ? "Clip" : "Track"); return; }
    if (ctx.trk) {   /* a track name held in the overview */
        const struct m_track *tr = ctx.track >= 0 && ctx.track < song.nt ? &song.t[ctx.track] : NULL;
        snprintf(mtitle, sizeof mtitle, "%s", tr ? tr->name : "Track");
        add("Colour", ACT_TRACK_COLOR, 0);
        if (tr && tr->kind == 'g') add(tr->fold ? "Unfold" : "Fold", ACT_TRACK_FOLD, 0);
        add("Duplicate", ACT_TRACK_DUP, 0);
    } else if (ctx.ss_track >= 0) {   /* a Session slot */
        const char *nm = ss_slot_name(ctx.ss_track, ctx.ss_scene);
        if (ctx.ss_clip) {
            snprintf(mtitle, sizeof mtitle, "%s", nm[0] ? nm : ss_clip_midi_of(ctx.ss_track, ctx.ss_scene) ? "MIDI clip" : "Clip");
            add("Copy", ACT_SS_COPY, 0);
            /* the label says it: placed over what is there (Live's own placement), no question */
            add(ss_toarr_covers(ctx.ss_track, ctx.ss_scene) ? "Overwrite at playhead" : "Copy to playhead", ACT_SS_TOARR, 0);
        } else {
            const char *sn = ss_scene_name(ctx.ss_scene);
            const char *tn = ctx.ss_track < song.nt ? song.t[ctx.ss_track].name : "";
            if (sn[0]) snprintf(mtitle, sizeof mtitle, "%s \xc2\xb7 %s", tn, sn);
            else snprintf(mtitle, sizeof mtitle, "%s \xc2\xb7 Scene %d", tn, ctx.ss_scene + 1);
            if (clipboard.valid) add("Paste", ACT_SS_PASTE, 0);
        }
    } else if (ctx.note >= 0) {
        snprintf(mtitle, sizeof mtitle, "%s", pr_note_title());
        add("Velocity", ACT_NOTE_VEL, 0);
        add("Length", ACT_NOTE_LEN, 0);
        add("Duplicate", ACT_NOTE_DUP, 0);
    } else if (ctx.clip >= 0 && ctx.clip < song.nc) {
        const struct m_clip *cc = &song.c[ctx.clip];
        snprintf(mtitle, sizeof mtitle, "%s", cc->name[0] ? cc->name : cc->midi ? "MIDI clip" : "Audio clip");
        add(cc->muted ? "Activate" : "Deactivate", ACT_CTX_MUTE, 0);
        add("Edit", ACT_CTX_EDIT, 0);
        add("Duplicate", ACT_CTX_DUP, 0);
        add("Copy", ACT_CTX_COPY, 0);
        if (clipboard.valid) add("Paste after", ACT_CTX_PASTE, 0);
        add("Colour", ACT_CTX_COLOR, 0);
    } else {
        char b[16]; bbs(ctx.beat, b, sizeof b);
        snprintf(mtitle, sizeof mtitle, "%s", b);
        if (clipboard.valid) add("Paste", ACT_CTX_PASTE, 0);
        add("Locator", ACT_CTX_LOCATOR, 0);
        add("MIDI Clip", ACT_CTX_NEWCLIP, 0);
    }
}
static int item_icon(const struct mitem *it) {   /* -1: text only */
    switch (it->arg) {
    case ACT_TRACK_DUP: case ACT_NOTE_DUP: case ACT_CTX_DUP: return ICON_DUPLICATE;
    case ACT_TRACK_DEL: case ACT_NOTE_DEL: case ACT_CTX_DELETE: return ICON_DELETE;
    case ACT_TRACK_COLOR: case ACT_CTX_COLOR: return ICON_COLOR;
    case ACT_TRACK_FOLD: return ICON_GROUP;
    case ACT_NOTE_VEL: return ICON_VELOCITY;
    case ACT_NOTE_LEN: return ICON_LENGTH;
    case ACT_CTX_MUTE: return ICON_MUTE;
    case ACT_CTX_EDIT: return ICON_DRAW;
    case ACT_CTX_COPY: case ACT_SS_COPY: case ACT_SS_TOARR: return ICON_COPY;
    case ACT_CTX_PASTE: case ACT_SS_PASTE: return ICON_PASTE;
    case ACT_CTX_LOCATOR: return ICON_LOCATOR;
    case ACT_CTX_NEWCLIP: return ICON_PIANO;
    }
    return -1;
}

/* ---- geometry: final position of the panel and its items ---- */
#define MENU_TOP (UI_BAR_H + UI_MSG_H)   /* below the frame's status bar and message line (viewdef.h) */
#define HDR 40
#define CTX_ROW 56
static void menu_panel(int m, int *x, int *y, int *w, int *h) {
    switch (m) {
    case M_COLOR: *w = 8 * 110 + 40; *h = HDR + 2 * 110 + 30; *x = (SW - *w) / 2; *y = MENU_TOP + 60; break;
    case M_CTX:   /* beside the finger, kept on screen */
        *w = 300; *h = HDR + mn * CTX_ROW + 12;
        for (int i = 0; i < mn; i++) {   /* as wide as its longest entry needs (icon, text, margins) */
            int need = text_width(&font_small, mi[i].label) + 84;
            if (need > *w) *w = need > SW / 2 ? SW / 2 : need;
        }
        *x = ctx.x + 24; if (*x + *w > SW - 8) *x = ctx.x - 24 - *w; if (*x < 8) *x = 8;
        *y = ctx.y - HDR - CTX_ROW / 2; if (*y + *h > SH - 8) *y = SH - 8 - *h; if (*y < MENU_TOP + 4) *y = MENU_TOP + 4;
        break;
    default: *x = *y = *w = *h = 0;
    }
}
static void menu_item_rect(int m, int i, int *x, int *y, int *w, int *h) {
    int px, py, pw, ph; menu_panel(m, &px, &py, &pw, &ph);
    if (m == M_COLOR) { *w = *h = 110; *x = px + 20 + (i % 8) * 110; *y = py + HDR + (i / 8) * 110; return; }
    *x = px + 6; *w = pw - 12; *h = CTX_ROW; *y = py + HDR + i * CTX_ROW;
}

/* ---- drawing at the current reveal (it slides down into place), clipped to the final panel ---- */
static void menu_draw_item(int i, int down, int moy) {
    const struct mitem *it = &mi[i];
    int x, y, w, h; menu_item_rect(menu_open, i, &x, &y, &w, &h);
    x += 6; y += moy + 6; w -= 12; h -= 12;
    rbox(x, y, w, h, 10, down ? 0x4A4A4A : 0x262626);
    int ic = item_icon(it);
    uint32_t tc = 0xDADADA;
    if (ic >= 0) draw_icon(ic, x + 12, y + (h - 26) / 2, 26, tc);
    text_fit(&font_small, x + 50, y + (h - font_small.height) / 2, it->label, tc, w - 60);
}
static void menu_draw(void) {
    if (!menu_open) return;
    int px, py, pw, ph; menu_panel(menu_open, &px, &py, &pw, &ph);
    double r = menu_reveal < 0 ? 0 : menu_reveal > 1 ? 1 : menu_reveal;
    int moy = -(int)((1 - r) * ph), cy1 = py + (int)(r * ph);   /* only the revealed part */
    if (cy1 <= py) return;
    clip_set(px, py, px + pw, cy1);
    if (menu_open == M_CTX) { rbox(px, py + moy, pw, ph, 14, 0x1C1C1C); rframe(px, py + moy, pw, ph, 14, 2, 0x4A4A4A); }
    else { fill(px, py + moy, pw, ph, 0x161616); fill(px, py + moy + ph - 2, pw, 2, 0x3A3A3A); }
    if (mtitle[0]) text_fit(&font_small, px + 22, py + moy + (HDR - font_small.height) / 2 + 2, mtitle, 0x9A9A9A, pw - 44);
    if (menu_open == M_COLOR) {
        for (int i = 0; i < 16; i++) {
            int x, y, w, h; menu_item_rect(M_COLOR, i, &x, &y, &w, &h);
            rbox(x + 6, y + moy + 6, w - 12, h - 12, 14, menu_down_item == i ? 0xFFFFFF : 0x2A2A2A);
            rbox(x + 10, y + moy + 10, w - 20, h - 20, 11, palette16[i]);
        }
    } else for (int i = 0; i < mn; i++) menu_draw_item(i, i == menu_down_item, moy);
    clip_reset();
}

static void menu_set_reveal(double r) {
    if (r < 0) r = 0;
    if (r > 1) r = 1;
    menu_reveal = r;
    model_dirty = 1;   /* the frame repaints itself with the popup on top (ui_draw) */
}
static void ctx_closed(void);
static void menu_close_now(void) {   /* gone at once */
    if (!menu_open) return;
    if (menu_open == M_CTX) ctx_closed();
    menu_open = 0; menu_down_item = -1; anim_on = 0; menu_reveal = 0;
    model_dirty = 1;
}
static void menu_animate(double to) {
    anim_from = menu_reveal; anim_to = to; anim_t0 = now_s();
    anim_dur = 0.06 + 0.16 * fabs(to - anim_from);
    anim_on = 1;
}
static void menu_show(int m) {   /* open with the slide */
    menu_open = m; menu_build(m); menu_down_item = -1; menu_reveal = 0; menu_animate(1);
}
static void menu_close(void) { if (menu_open) { menu_down_item = -1; menu_animate(0); } }

static void ctx_select_clip(void) {   /* the popup's clip becomes the MPC's selected clip (Live's own stays) */
    if (ctx.clip < 0) return;
    ta_sel_track = song.c[ctx.clip].track; ta_sel_start = song.c[ctx.clip].start;
}
static const struct viewdef vw_clip;   /* view_clip.c */
static void menu_act(int a) {
    int t = ctx.track;
    switch (a) {
    case ACT_TRACK_DUP: live_cmd("track_dup %d", t); break;
    case ACT_TRACK_DEL: live_cmd("track_delete %d", t); break;
    case ACT_TRACK_COLOR: color_for_clip = 0; color_track = t; menu_close_now(); menu_show(M_COLOR); return;
    case ACT_TRACK_FOLD: if (t >= 0 && t < song.nt) { song.t[t].fold = !song.t[t].fold; live_cmd("fold %d %d", t, song.t[t].fold); ov_build(); } break;
    case ACT_CTX_MUTE: if (ctx.clip >= 0) { struct m_clip *cc = &song.c[ctx.clip]; cc->muted = !cc->muted; live_cmd("clip_mute %d %.4f", cc->track, cc->start); } break;
    case ACT_CTX_EDIT: if (ctx.clip >= 0) { ctx_select_clip(); menu_close_now(); ui_go(&vw_clip); return; } break;   /* the Clip view opens the selected clip */
    case ACT_CTX_DUP: if (ctx.clip >= 0) live_cmd("clip_dup %d %.4f", song.c[ctx.clip].track, song.c[ctx.clip].start); break;
    case ACT_CTX_COPY:
        if (ctx.clip >= 0) {
            const struct m_clip *cc = &song.c[ctx.clip];
            clipboard.valid = 1; clipboard.session = 0; clipboard.track = cc->track; clipboard.start = cc->start;
            clipboard.len = cc->end - cc->start; clipboard.midi = cc->midi;
            toast("Copied: Paste places it (hold a place, a clip or an empty slot)");
        }
        break;
    case ACT_CTX_PASTE: {
        int dt = ctx.clip >= 0 ? song.c[ctx.clip].track : ctx.track;
        double pos = ctx.clip >= 0 ? song.c[ctx.clip].end : ctx.beat;
        if (!clipboard.valid || dt < 0) break;
        if (clipboard.session) live_cmd("clip_s2a %d %d %d %.4f", clipboard.track, clipboard.scene, dt, pos);
        else live_cmd("clip_paste %d %.4f %d %.4f", clipboard.track, clipboard.start, dt, pos);
        break;
    }
    case ACT_SS_COPY:
        clipboard.valid = 1; clipboard.session = 1; clipboard.track = ctx.ss_track; clipboard.scene = ctx.ss_scene;
        clipboard.start = 0; clipboard.len = ss_clip_len_of(ctx.ss_track, ctx.ss_scene);
        clipboard.midi = ss_clip_midi_of(ctx.ss_track, ctx.ss_scene);
        toast("Copied: Paste places it (hold a place, a clip or an empty slot)");
        break;
    case ACT_SS_TOARR:   /* at the playhead (where Play starts), on the clip's own track */
        live_cmd("clip_s2a %d %d %d %.4f", ctx.ss_track, ctx.ss_scene, ctx.ss_track, tp.pos);
        break;
    case ACT_SS_PASTE:
        if (!clipboard.valid) break;
        if (clipboard.session) live_cmd("gcdup %d %d %d %d", clipboard.track, clipboard.scene, ctx.ss_track, ctx.ss_scene);
        else live_cmd("clip_a2s %d %.4f %d %d", clipboard.track, clipboard.start, ctx.ss_track, ctx.ss_scene);
        break;
    case ACT_CTX_COLOR:   /* the popup's clip, wherever it is (the selection stays as it is) */
        if (ctx.clip >= 0) { color_track = song.c[ctx.clip].track; color_start = song.c[ctx.clip].start; }
        color_for_clip = 1; menu_close_now(); menu_show(M_COLOR); return;
    case ACT_CTX_DELETE: ctx_select_clip(); clip_delete(); break;
    case ACT_CTX_LOCATOR:   /* adds, never deletes; playing: at the playhead (Live's own Set), never a jump */
        live_cmd("cue_add %.4f", ctx.beat);
        if (tp.playing) toast("Locator at the playhead");
        break;
    case ACT_CTX_NEWCLIP: if (t >= 0) live_cmd("clip_new %d %.4f %.4f", t, ctx.beat, new_clip_len(t, ctx.beat)); break;
    case ACT_NOTE_VEL: pr_edit_mode(1); break;
    case ACT_NOTE_LEN: pr_edit_mode(0); break;
    case ACT_NOTE_DUP: pr_duplicate(); break;
    case ACT_NOTE_DEL: pr_erase(); break;
    }
    model_dirty = 1;
}

/* long press: open the popup at the finger. In the overview anywhere on the lanes, at Track level on the selected
 * track's lane. Returns 1 when it opened. */
static int ctx_open(int x, int y) {
    lr_stage = "ctx open";
    int track = -1, clip = -1; double beat = 0;
    ctx.trk = 0; ctx.ss_track = -1;
    if ((main_sub == MAIN_OVERVIEW) && x < OV_NAMES && y >= OV_Y + OV_RULER) {   /* a track name: the track popup */
        int v = ov_scroll + (y - OV_Y - OV_RULER - 2) / ov_lane();
        if (v < 0 || v >= ov_nvis) return 0;
        track = ov_vis[v];
        sel_track(track); ov_cursor = v; model_dirty = 1;   /* the track's actions work on the selected track */
        ctx.track = track; ctx.clip = -1; ctx.beat = 0; ctx.x = x; ctx.y = y; ctx.note = -1; ctx.trk = 1;
        if (menu_open) menu_close_now();
        menu_show(M_CTX);
        return 1;
    }
    if (main_sub == MAIN_OVERVIEW) {
        if (!ov_hit(x, y, &track, &clip, &beat)) return 0;
        beat = floor(beat / 4 + 0.5) * 4;   /* the overview pastes on bars */
        if (beat < 0) beat = 0;
    } else {
        int ry0, main_h; ta_layout(&ry0, &main_h);
        if (y < ry0 + TA_NEIGH || y >= ry0 + TA_NEIGH + main_h) return 0;
        track = tp.sel; beat = ta_beat_at(x);
        for (int k = 0; k < song.nc; k++)
            if (song.c[k].track == track && beat >= song.c[k].start && beat < song.c[k].end) clip = k;
        beat = snap(beat, ta_grid()); if (beat < 0) beat = 0;
        if (clip >= 0 && !es.active) {   /* the menu's clip is the selected one, framed: as a tap, then its actions */
            ta_sel_track = song.c[clip].track; ta_sel_start = song.c[clip].start;
            model_dirty = 1;
        }
    }
    if (track < 0) return 0;
    ctx.track = track; ctx.clip = clip; ctx.beat = beat; ctx.x = x; ctx.y = y; ctx.note = -1;
    ov_ctx_clip = (main_sub == MAIN_OVERVIEW) ? clip : -1;
    if (menu_open) menu_close_now();
    menu_show(M_CTX);
    return 1;
}
static int ctx_open_note(int x, int y) {   /* long press on a note in the piano roll */
    int i = pr_long_press_take();
    if (i < 0) return 0;
    ctx.track = -1; ctx.clip = -1; ctx.note = i; ctx.trk = 0; ctx.x = x; ctx.y = y; ctx.ss_track = -1;
    if (menu_open) menu_close_now();
    menu_show(M_CTX);
    return 1;
}
/* long press on a Session slot (view_session.c): its clip's popup, or Paste into an empty slot (only when there is
 * something to paste). Returns 1 when it opened. */
static int ctx_open_session(int x, int y, int track, int scene, int has_clip) {
    if (!has_clip && !clipboard.valid) return 0;
    ctx.track = -1; ctx.clip = -1; ctx.note = -1; ctx.trk = 0; ctx.x = x; ctx.y = y; ctx.beat = 0;
    ctx.ss_track = track; ctx.ss_scene = scene; ctx.ss_clip = has_clip;
    if (menu_open) menu_close_now();
    menu_show(M_CTX);
    return 1;
}
static void ctx_session_known(int track, int scene) {   /* the slot's clip details came (its length): the labels again */
    if (menu_open == M_CTX && ctx.ss_track == track && ctx.ss_scene == scene) { menu_build(M_CTX); model_dirty = 1; }
}
static void ctx_closed(void) { ctx.ss_track = -1; if (ov_ctx_clip >= 0) { ov_ctx_clip = -1; model_dirty = 1; } }

/* ---- touch: while the popup is open it takes every finger ---- */
static int menu_touch_down(int s, int x, int y) {
    slot[s].x0 = x; slot[s].y0 = y; slot[s].t0 = now_s();
    if (!menu_open) return 0;
    anim_on = 0;   /* a finger stops the slide where it is */
    int px, py, pw, ph; menu_panel(menu_open, &px, &py, &pw, &ph);
    slot[s].kind = T_NONE;
    if (x < px || x >= px + pw || y < py || y >= py + ph) { menu_close(); return 1; }   /* outside */
    slot[s].kind = T_MITEM; slot[s].arg = -1;
    int n = menu_open == M_COLOR ? 16 : mn;
    for (int i = 0; i < n; i++) {
        int ix, iy, iw, ih; menu_item_rect(menu_open, i, &ix, &iy, &iw, &ih);
        if (x < ix || x >= ix + iw || y < iy || y >= iy + ih) continue;
        slot[s].arg = i; menu_down_item = i;
    }
    if (menu_reveal < 1) menu_animate(1);   /* caught mid-slide: finish opening */
    model_dirty = 1;
    return 1;
}
static void menu_touch_up(int s) {
    if (slot[s].kind != T_MITEM || !menu_open) return;
    int i = slot[s].arg;
    menu_down_item = -1; model_dirty = 1;
    if (i < 0) return;
    if (menu_open == M_COLOR) {
        struct m_clip *c = NULL;   /* the subject the popup was opened on (not the selection, which may be elsewhere) */
        for (int k = 0; k < song.nc; k++) if (song.c[k].track == color_track && fabs(song.c[k].start - color_start) < 1e-4) c = &song.c[k];
        if (color_for_clip && c) { live_cmd("clip_color %d %.4f %d", c->track, c->start, (int)palette16[i]); c->color = palette16[i]; }
        else if (color_for_clip) toast("The clip is gone");
        else if (color_track >= 0 && color_track < song.nt) { live_cmd("track_color %d %d", color_track, (int)palette16[i]); song.t[color_track].color = palette16[i]; }
        menu_close(); return;
    }
    menu_act(mi[i].arg);
    if (menu_open == M_CTX) menu_close();   /* (the colour page stays: the action opened it) */
}
static void menu_tick(double t) {
    if (!menu_open) return;
    if (menu_open == M_CTX && ctx.ss_track >= 0 && ctx.ss_clip && mn >= 2) {   /* a Session clip's: what is under the
                                                                                 playhead changes (Live, the playhead) */
        const char *l = ss_toarr_covers(ctx.ss_track, ctx.ss_scene) ? "Overwrite at playhead" : "Copy to playhead";
        if (strcmp(mi[1].label, l)) { mi[1].label = l; model_dirty = 1; }
    }
    if (anim_on) {
        double p = (t - anim_t0) / anim_dur; if (p > 1) p = 1;
        double e = 1 - (1 - p) * (1 - p) * (1 - p);   /* ease out */
        menu_set_reveal(anim_from + (anim_to - anim_from) * e);
        if (p >= 1) { anim_on = 0; if (anim_to <= 0) { menu_close_now(); return; } }
    }
}
