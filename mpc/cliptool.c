/* cliptool.c: the Clip view's Transform and Generate tabs (extensions, ext_host.c), included by lrmpc.c before
 * view_clip.c.
 *
 * A tab shows the tools of its point as a list (grouped by extension), the wheel walks it, a press or a tap picks one.
 * With a tool picked, the pane is its panel above the piano roll: the tool's name and state on the left, its
 * parameters as cells (the Q-Link bank framed in gold, the next bank beside it), the clip below as Live has it with
 * the result (the piano roll only scrolls and zooms here). Every change is heard at once (ext_host.c).
 *   Wheel: the point's other tools (the result changes with them); Shift + wheel: the Q-Link bank.
 *   Wheel press: Apply. -: Cancel (the clip as it was). Q-Links: the bank's four parameters (Shift: fine; a touch on a
 *   button presses it); Q-Link key: the next bank. Erase + Q-Link: the parameter's default.
 *   Action row: Notes, Transform, Generate, Clip (the tabs), Tools (the list), Re-roll (tools that roll dice), Apply,
 *   Cancel.
 *   Touch: drag a cell up / down to turn it; tap a list, switch or button cell to step, switch or press it; tap the
 *   tool's name for the list.
 * A new clip (Generate from an empty Session slot, or from a time range in the Song) is made by the first result and
 * shown here; Cancel deletes it and goes back. */

static int xh_owns_page(int ti);      /* page.c */
static void xp_open_session(void);
static int ct_point;          /* the tab's point (LRX_TRANSFORM / LRX_GENERATE), 0: no tool tab */
static int ct_list = 1;       /* the tool list is shown (else the chosen tool's panel) */
static int ct_sel;            /* the list's wheel entry (an xh_tool index) */
static int ct_bank;           /* the Q-Link bank (index into ct_banks) */
static int ct_qacc[4];        /* Q-Link detents not yet a step (lists, switches) */
static int ct_dirty = 1;
static struct { int on, target, track; double start, length; } ct_new;   /* the tab's target is a new clip */
static struct pr_note xs_base[PR_MAX]; static int xs_nbase;   /* the clip's notes the result does not replace */
#define CT_PANEL_H 150
#define CT_LEFT_W 268

/* ---- the result in the piano roll: the untouched notes and the tool's (drawn at once, before Live has them) ---- */
static void xs_take_base(void) {   /* when the session begins: the notes the result leaves alone */
    xs_nbase = 0;
    if (xs.target != LRX_CLIP) return;
    for (int i = 0; i < pr.n && xs_nbase < PR_MAX; i++) {
        int taken = 0;
        for (int k = 0; k < xs.nin && !taken; k++) if (xs.in_id[k] == pr.nt[i].id) taken = 1;
        if (!taken) { xs_base[xs_nbase] = pr.nt[i]; xs_base[xs_nbase].sel = 0; xs_nbase++; }
    }
}
static int xs_owns_pr(void) { return xs.open && xs.begun && pr.open && pr.track == xs.track; }
static void xs_show_result(void) {
    if (!xs_owns_pr()) return;
    int n = 0;
    for (int i = 0; i < xs_nbase && n < PR_MAX; i++) pr.nt[n++] = xs_base[i];
    for (int i = 0; i < xs.nout && n < PR_MAX; i++) {
        const lrx_note *o = &xs.out[i];
        struct pr_note *p = &pr.nt[n++];
        *p = (struct pr_note){-3, o->pitch, o->vel, xs.point == LRX_TRANSFORM, o->mute, o->start, o->dur, o->pitch, o->vel, o->start, o->dur};
        p->props = 1; p->prob = o->prob; p->vdev = o->vel_dev; p->rvel = o->rel_vel;
    }
    pr.n = n; pr_cur = -1;
    if (xs.nout && pr_fitted) {   /* a result out of sight (another part, another range of pitches): rows on it */
        int lo = 127, hi = 0, seen = 0, top = pr_ri(pr_top), bottom = top - pr_rows() + 1;
        for (int i = 0; i < xs.nout; i++) {
            int r = pr_ri(xs.out[i].pitch);
            if (xs.out[i].pitch < lo) lo = xs.out[i].pitch;
            if (xs.out[i].pitch > hi) hi = xs.out[i].pitch;
            if (r <= top && r >= bottom) seen = 1;
        }
        if (!seen) { pr_build_rows(); pr_set_top_row((pr_ri(lo) + pr_ri(hi)) / 2 + pr_rows() / 2); }
    }
    pr_changed();
}
static void xs_changed(void) { ct_dirty = 1; xs_show_result(); ui_dirty_view(&vw_clip); model_dirty = 1; }

/* ---- the parameters: what is shown, and the Q-Link banks (consecutive shown parameters with one bank name, 4 each) ---- */
static int ct_vis[XH_MAXP], ct_nvis;
static int ct_banks[XH_MAXP][4], ct_bank_n[XH_MAXP], ct_nbanks;
static void ct_layout(void) {
    const struct xh_tool *t = xs_t();
    ct_nvis = 0; ct_nbanks = 0;
    if (!t) return;
    const char *cur = NULL;
    for (int i = 0; i < t->t->nparams; i++) {
        if (!xs_param_visible(i)) continue;
        ct_vis[ct_nvis++] = i;
        const char *b = t->t->params[i].bank ? t->t->params[i].bank : "Main";
        if (!ct_nbanks || !cur || strcmp(cur, b) || ct_bank_n[ct_nbanks - 1] == 4) { ct_bank_n[ct_nbanks] = 0; ct_nbanks++; cur = b; }
        ct_banks[ct_nbanks - 1][ct_bank_n[ct_nbanks - 1]++] = i;
    }
    if (ct_bank >= ct_nbanks) ct_bank = ct_nbanks ? ct_nbanks - 1 : 0;
}
static int ct_qparam(int q) { ct_layout(); return ct_bank < ct_nbanks && q < ct_bank_n[ct_bank] ? ct_banks[ct_bank][q] : -1; }
static const char *ct_bank_name(int b) {
    const struct xh_tool *t = xs_t();
    if (!t || b >= ct_nbanks) return "";
    const char *n = t->t->params[ct_banks[b][0]].bank;
    return n ? n : "Main";
}

/* ---- opening and leaving the tab ---- */
static void cl_tool_shown(int point) { ct_point = point; ct_dirty = 1; }
static int ct_tools_first(int point) { for (int i = 0; i < xh_ntool; i++) if (xh_tool[i].t->point == point) return i; return -1; }
static int ct_tools_step(int from, int d) {   /* the point's next / previous tool in list order */
    for (int i = from + d; i >= 0 && i < xh_ntool; i += d) if (xh_tool[i].t->point == ct_point) return i;
    return from;
}
static void ct_enter_tab(int point) {   /* the tab chosen: its list, on the tool used last if it is this point's */
    cl_tool_shown(point);
    ct_list = !(xs.open && xs.tool >= 0 && xs.point == point);
    if (ct_sel < 0 || ct_sel >= xh_ntool || xh_tool[ct_sel].t->point != point)   /* the tool used last, else the first */
        ct_sel = xh_last[point] >= 0 && xh_tool[xh_last[point]].t->point == point ? xh_last[point] : ct_tools_first(point);
}
static int ct_pick(int ti) {   /* a tool from the list: the session begins (or goes on with another tool) */
    if (ti < 0 || ti >= xh_ntool) return 0;
    if (!xs.open) {
        int ok = ct_new.on ? xs_open_new(ct_point, ct_new.target, ct_new.track, ct_new.start, ct_new.length) : xs_open_clip(ct_point);
        if (!ok) return 0;
        if (!ct_new.on && !pr.loaded) { xs_reset(); ui_flash("The clip's notes are not here yet"); return 0; }
    }
    int was_begun = xs.begun;
    xs_pick_tool(ti);
    if (xs.tool != ti) { if (!was_begun && !xs.begun) xs_reset(); return 0; }
    if (!was_begun) pr_fitted = 0;   /* the piano roll fits the clip again under the panel */
    ct_list = 0; ct_bank = 0; memset(ct_qacc, 0, sizeof ct_qacc); ct_sel = ti;
    ct_dirty = 1;
    if (xh_owns_page(ti)) xp_open_session();   /* its own page (page.c) in place of the cells */
    return 1;
}
static void pr_open_new(int track, int target, double start, double length);
static void ct_follow_clip(int track, double start) {   /* Keep + Next: the piano roll on the duplicate (the tool goes on) */
    ct_new.on = 0; ct_dirty = 1;
    pr_open_at(track, start);
}
/* the Clip view after a session: back to the notes; a new clip that was discarded is gone: back where it came from */
static const struct viewdef vw_clip;
static void cl_tab_notes(void);
static void settings_arrow(int cx, int cy, int dir, uint32_t c);   /* view_settings.c */
static void cl_tool_ended(int keep) {
    int was_new = ct_new.on;
    ct_new.on = 0; ct_list = 1; ct_dirty = 1;
    if (pr.open) { char e[] = "PRE"; pr_line(e); }   /* Live's notes as they are now (held back while the tool ran) */
    if (was_new && !keep) {   /* (the Notes tab first: - from there leaves the view) */
        cl_tab_notes();
        if (pr.open) pr_close();
        if (ui_focused_is(&vw_clip)) ui_back();
        return;
    }
    cl_tab_notes();
}

/* ---- Q-Links and values ---- */
static void ct_turn(int p, int d, int fine, int *acc) {
    struct xh_tool *t = xs.tool >= 0 ? &xh_tool[xs.tool] : NULL;
    if (!t || p < 0) return;
    const lrx_param *pp = &t->t->params[p];
    double v = t->v[p];
    if (pp->kind == LRX_BUTTON) return;
    if (pp->kind != LRX_RANGE) {   /* lists and switches: 3 detents a step */
        int s = detent_steps(acc, d, fine ? 6 : 3);
        if (!s) return;
        xs_param_set(p, pp->kind == LRX_TOGGLE ? (s > 0) : v + s);
        return;
    }
    double span = pp->max - pp->min, st = pp->step > 0 ? pp->step : span / 200;
    if (pp->step > 0 && pp->step < span / 200) st = span / 200 < pp->step * 4 ? pp->step : pp->step * floor(span / 200 / pp->step);
    if (pp->flags & LRX_P_EXP && pp->min > 0 && v > 0) {
        double f = pow(pp->max / pp->min, (fine ? 0.25 : 1.0) / 120.0 * d);
        double nv = v * f;
        if (pp->step > 0 && fabs(nv - v) < pp->step) nv = v + (d > 0 ? pp->step : -pp->step);
        xs_param_set(p, nv);
        return;
    }
    if (fine && !(pp->step >= 1)) st /= 4;
    if (fine && pp->step >= 1) { int s = detent_steps(acc, d, 3); if (!s) return; d = s; }
    xs_param_set(p, v + st * d);
}
static void ct_qlinks(struct uiql *q) {
    const struct xh_tool *t = xs_t();
    if (ct_list || !t) return;
    uint32_t col = xs.track >= 0 && xs.track < song.nt ? song.t[xs.track].color : UI_ACCENT;
    for (int i = 0; i < 4; i++) {
        int p = ct_qparam(i);
        if (p < 0) continue;
        const lrx_param *pp = &t->t->params[p];
        q[i].valid = 1; q[i].col = col;
        snprintf(q[i].name, sizeof q[i].name, "%s", pp->name);
        xh_format(xs.tool, p, t->v[p], q[i].value, sizeof q[i].value);
        q[i].v = pp->kind == LRX_BUTTON ? 0 : xh_norm(xs.tool, p, t->v[p]);
        q[i].neutral = pp->flags & LRX_P_BIPOLAR ? 0.5 : 0;
    }
}
static void ct_qturn(int q, int d, int fine) { if (!ct_list) ct_turn(ct_qparam(q), d, fine, &ct_qacc[q & 3]); }
static void ct_qtouch(int q, int on) {   /* a touch on a button's Q-Link presses it */
    int p = ct_qparam(q);
    ct_qacc[q & 3] = 0;
    if (on && p >= 0 && xs_t()->t->params[p].kind == LRX_BUTTON) xs_button(p);
}
static int ct_qreset(int q) {
    int p = ct_qparam(q);
    const struct xh_tool *t = xs_t();
    if (ct_list || p < 0 || t->t->params[p].kind == LRX_BUTTON) return 0;
    xs_param_set(p, t->t->params[p].def);
    return 1;
}
static void ct_bank_step(int d) {
    ct_layout();
    if (ct_nbanks < 2) return;
    ct_bank = (ct_bank + (d > 0 ? 1 : ct_nbanks - 1)) % ct_nbanks;
    memset(ct_qacc, 0, sizeof ct_qacc); ct_dirty = 1; model_dirty = 1;
}
static void ct_bank_text(char *b, size_t n) {
    ct_layout();
    if (ct_list || !ct_nbanks) { b[0] = 0; return; }
    if (ct_nbanks == 1) snprintf(b, n, "%s", ct_bank_name(0));
    else snprintf(b, n, "%s  %d/%d", ct_bank_name(ct_bank), ct_bank + 1, ct_nbanks);
}

/* ---- drawing ---- */
static struct { int x, y, w, h, p, kind; } ct_hit[64]; static int ct_nhit;   /* kind 0 a cell, 1 the tool's name, 2 a list entry */
static void ct_hit_add(int x, int y, int w, int h, int p, int kind) { if (ct_nhit < 64) ct_hit[ct_nhit++] = (typeof(ct_hit[0])){x, y, w, h, p, kind}; }
static int ct_scroll;   /* the list's scroll (pixels) */
static void ct_draw_list(int x, int y, int w, int h) {
    fill(x, y, w, h, THEME_BG);
    int cols = 4, gap = 10, tw = (w - 32 - gap * (cols - 1)) / cols, th = 64, head = 34;
    /* where everything goes (from the list's top): each extension's heading, then its tools four to a row */
    static int ty[XH_MAXTOOLS], tc[XH_MAXTOOLS], hy[XH_MAXEXT];
    int yo = 12;
    for (int e = 0; e < xh_next; e++) {
        hy[e] = -1;
        int k = 0;
        for (int i = 0; i < xh_ntool; i++) {
            if (xh_tool[i].ext != e || xh_tool[i].t->point != ct_point) continue;
            if (!k) { hy[e] = yo; yo += head; }
            else if (k % cols == 0) yo += th + gap;
            ty[i] = yo; tc[i] = k % cols; k++;
        }
        if (k) yo += th + gap + 6;
    }
    if (ct_sel >= 0 && ct_sel < xh_ntool && xh_tool[ct_sel].t->point == ct_point) {   /* the wheel's tool in view */
        int a = ty[ct_sel], hb = a;
        if (tc[ct_sel] == 0 && hy[xh_tool[ct_sel].ext] == a - head) hb = a - head;   /* with its heading */
        if (hb - ct_scroll < 0) ct_scroll = hb - 12;
        if (a + th + 12 - ct_scroll > h) ct_scroll = a + th + 12 - h;
        if (ct_tools_step(ct_sel, 1) == ct_sel && xh_nproblem) {   /* the last tool: what did not load in view too */
            int end = yo + xh_nproblem * 24 + 8;
            if (end - ct_scroll > h) ct_scroll = end - h;
            if (a - ct_scroll < 0) ct_scroll = a - 12;
        }
        if (ct_scroll < 0) ct_scroll = 0;
    }
    clip_set(x, y, x + w, y + h);
    for (int e = 0; e < xh_next; e++) {
        if (hy[e] < 0) continue;
        const lrx_extension *m = xh_ext[e].m;
        char b[120]; snprintf(b, sizeof b, "%s%s%s", m->name, m->version ? "  " : "", m->version ? m->version : "");
        text_fit(&font_light19, x + 16, y + hy[e] - ct_scroll + 8, b, PG_LABEL, w - 32);
    }
    for (int i = 0; i < xh_ntool; i++) {
        if (xh_tool[i].t->point != ct_point) continue;
        int tx = x + 16 + tc[i] * (tw + gap), yy = y + ty[i] - ct_scroll;
        if (yy + th < y || yy > y + h) continue;
        int chosen = xs.open && xs.tool == i;
        rbox(tx, yy, tw, th, 8, chosen ? 0x3A3C3A : 0x262626);
        if (i == ct_sel) rframe(tx - 3, yy - 3, tw + 6, th + 6, 10, 2, UI_ACCENT);
        text_fit(&font_book19, tx + 14, yy + 10, xh_tool[i].t->name, 0xFFFFFF, tw - 28);
        if (xh_tool[i].t->info) text_fit(&font_light13, tx + 14, yy + 38, xh_tool[i].t->info, 0x989A98, tw - 28);
        if (yy >= y && yy + th <= y + h) ct_hit_add(tx, yy, tw, th, i, 2);
    }
    int py = y + yo - ct_scroll;
    for (int i = 0; i < xh_nproblem; i++, py += 24)   /* what did not load, and why */
        if (py >= y && py < y + h - 20) text_fit(&font_light13, x + 16, py, xh_problem[i], 0xA07060, w - 32);
    clip_reset();
    if (ct_tools_first(ct_point) < 0) text(&font_light19, x + 16, y + 20, "No tools", PG_INACTIVE);
}
static void ct_switch_draw(int cx, int cy, int on, uint32_t col) {
    rbox(cx - 26, cy - 12, 52, 24, 12, on ? col : 0x3A3C3A);
    circle(on ? cx + 14 : cx - 14, cy, 8, on ? 0x1E1E1E : 0x8A8C8A, 0);
}
static void ct_draw_cell(int x, int y, int w, int h, int p, int in_bank, uint32_t col) {
    const struct xh_tool *t = xs_t();
    const lrx_param *pp = &t->t->params[p];
    char v[64]; xh_format(xs.tool, p, t->v[p], v, sizeof v);
    text_fit(&font_light19, x + 8, y + 6, pp->name, in_bank ? 0xFFFFFF : PG_LABEL, w - 16);
    int cy = y + 6 + font_light19.height + (h - font_light19.height - 12 - font_book19.height) / 2;
    if (pp->kind == LRX_RANGE) pg_dial(x + w / 2, cy, 18, xh_norm(xs.tool, p, t->v[p]), pp->flags & LRX_P_BIPOLAR ? 0.5 : 0, col, 1);
    else if (pp->kind == LRX_TOGGLE) ct_switch_draw(x + w / 2, cy, t->v[p] >= 0.5, col);
    else if (pp->kind == LRX_BUTTON) {
        rbox(x + 10, cy - 18, w - 20, 36, 6, 0x3A3C3A);
        int tw = text_width(&font_book19, pp->name);
        text_fit(&font_book19, x + (tw < w - 28 ? (w - tw) / 2 : 14), cy - font_book19.height / 2, pp->name, 0xFFFFFF, w - 28);
    } else {   /* a list: its entry between arrows */
        settings_arrow(x + 16, cy, -1, 0x8A8C8A); settings_arrow(x + w - 16, cy, 1, 0x8A8C8A);
    }
    if (pp->kind != LRX_BUTTON) text_fit(&font_book19, x + 8, y + h - font_book19.height - 6, v, in_bank ? col : 0xC8C8C8, w - 16);
    ct_hit_add(x, y, w, h, p, 0);
}
static void ct_draw_panel(int x, int y, int w, int h) {
    const struct xh_tool *t = xs_t();
    fill(x, y, w, h, 0x181818);
    fill(x, y + h - 1, w, 1, UI_LINE);
    if (!t) return;
    uint32_t col = xs.track >= 0 && xs.track < song.nt ? pg_lift(song.t[xs.track].color) : UI_ACCENT;
    /* left: the tool, its extension, its state */
    text_fit(&font_xlight37, x + 16, y + 10, t->t->name, 0xFFFFFF, CT_LEFT_W - 40);
    settings_arrow(x + CT_LEFT_W - 18, y + 10 + font_xlight37.height / 2, 1, 0x8A8C8A);
    ct_hit_add(x, y, CT_LEFT_W, 10 + font_xlight37.height + 6, -1, 1);
    text_fit(&font_light13, x + 16, y + 16 + font_xlight37.height, xh_ext[t->ext].m->name, 0x989A98, CT_LEFT_W - 24);
    char st[96] = "";
    if (xs.ending) snprintf(st, sizeof st, xs.ending == 2 ? "Discarding" : "Applying");
    else if (xs.failed) snprintf(st, sizeof st, "%s", xs.why);
    else if (t->t->status) { xh_in_ext = t->ext; if (t->t->status(xs.inst, t->v, st, sizeof st) <= 0) st[0] = 0; xh_in_ext = -1; st[sizeof st - 1] = 0; }
    if (!st[0] && xs.point == LRX_TRANSFORM) snprintf(st, sizeof st, "%d note%s in, %d out", xs.nin, xs.nin == 1 ? "" : "s", xs.nout);
    else if (!st[0]) snprintf(st, sizeof st, "%d note%s", xs.nout, xs.nout == 1 ? "" : "s");
    char lines[3][160]; int nl = sheet_wrap(&font_light19, st, lines, 3, CT_LEFT_W - 24);
    for (int i = 0; i < nl && y + 44 + font_xlight37.height + i * 22 < y + h - 18; i++)
        text_fit(&font_light19, x + 16, y + 40 + font_xlight37.height + i * 22, lines[i], xs.failed ? 0xE0A040 : 0xC8C8C8, CT_LEFT_W - 24);
    fill(x + CT_LEFT_W, y + 10, 1, h - 20, UI_LINE);
    /* right: two banks of cells, the Q-Links' framed in gold */
    ct_layout();
    int cx0 = x + CT_LEFT_W + 8, cw = (w - CT_LEFT_W - 16) / 8, ch = h - 20;
    int b0 = ct_bank - (ct_bank % 2);   /* the pair of banks that holds the Q-Links' one */
    for (int b = b0, slot = 0; b < ct_nbanks && b < b0 + 2; b++) {
        int bx = cx0 + slot * cw;
        for (int i = 0; i < ct_bank_n[b]; i++, slot++) ct_draw_cell(cx0 + slot * cw, y + 10, cw, ch, ct_banks[b][i], b == ct_bank, col);
        if (b == ct_bank) rframe(bx + 2, y + 6, ct_bank_n[b] * cw - 4, ch + 8, 6, 1, UI_ACCENT);
        slot = (b - b0 + 1) * 4;
    }
    if (!ct_nvis) text(&font_light19, cx0 + 8, y + 20, "No settings", PG_INACTIVE);
}
static int ct_panel_h(int h) { return h > 330 ? CT_PANEL_H : 128; }
static void ct_draw(int x, int y, int w, int h) {
    ct_nhit = 0;
    ct_dirty = 0;
    if (ct_list || !xs_t()) { ct_draw_list(x, y, w, h); return; }
    int ph = ct_panel_h(h);
    ct_draw_panel(x, y, w, ph);
    if (pr.open) { pr_vy0 = y + ph; pr_vy1 = y + h; pr_draw(); }
    else fill(x, y + ph, w, h - ph, THEME_BG);
}

/* ---- input ---- */
static int ct_finger_p = -2, ct_finger_y, ct_finger_acc, ct_finger_moved, ct_finger_kind;
static int ct_hit_at(int x, int y, int *kind) {
    for (int i = ct_nhit - 1; i >= 0; i--)
        if (x >= ct_hit[i].x && x < ct_hit[i].x + ct_hit[i].w && y >= ct_hit[i].y && y < ct_hit[i].y + ct_hit[i].h) { *kind = ct_hit[i].kind; return ct_hit[i].p; }
    return -2;
}
static int ct_touch_down(int x, int y) {   /* 1: the panel or the list takes the finger */
    int kind = 0, p = ct_hit_at(x, y, &kind);
    int in_panel = !ct_list && xs_t() && y < pr_vy0;
    if (!ct_list && !in_panel) return 0;   /* the piano roll's (scroll, zoom) */
    ct_finger_p = p; ct_finger_kind = kind; ct_finger_y = y; ct_finger_acc = 0; ct_finger_moved = 0;
    return 1;
}
static void ct_touch_move(int x, int y) {
    (void)x;
    if (ct_finger_p < 0 || ct_finger_kind != 0) return;
    int dy = ct_finger_y - y; ct_finger_y = y;
    ct_finger_acc += dy;
    if (abs(ct_finger_acc) > 6) ct_finger_moved = 1;
    if (!ct_finger_moved) return;
    const lrx_param *pp = &xs_t()->t->params[ct_finger_p];
    if (pp->kind != LRX_RANGE) return;
    int steps = ct_finger_acc / 3;   /* 3 px a step, up = more */
    if (steps) { static int acc; ct_turn(ct_finger_p, steps, ui_shift_now(), &acc); ct_finger_acc -= steps * 3; }
}
static void ct_touch_up(int x, int y) {
    int kind = 0, p = ct_hit_at(x, y, &kind);
    if (!ct_finger_moved && p == ct_finger_p && kind == ct_finger_kind) {
        if (kind == 2) ct_pick(p);
        else if (kind == 1) { ct_list = 1; ct_sel = xs.tool; ct_dirty = 1; }
        else if (p >= 0 && xs_t()) {
            const struct xh_tool *t = xs_t(); const lrx_param *pp = &t->t->params[p];
            if (pp->kind == LRX_TOGGLE) xs_param_set(p, t->v[p] >= 0.5 ? 0 : 1);
            else if (pp->kind == LRX_BUTTON) xs_button(p);
            else if (pp->kind == LRX_LIST) {   /* a tap on the left half steps back, the right half on */
                int left = 0; for (int i = 0; i < ct_nhit; i++) if (ct_hit[i].p == p && ct_hit[i].kind == 0) left = x < ct_hit[i].x + ct_hit[i].w / 2;
                double v = t->v[p] + (left ? -1 : 1);
                if (v > pp->nitems - 1) v = 0;
                if (v < 0) v = pp->nitems - 1;
                xs_param_set(p, v);
            }
            for (int b = 0; b < ct_nbanks; b++) for (int i = 0; i < ct_bank_n[b]; i++) if (ct_banks[b][i] == p && b != ct_bank) { ct_bank = b; ct_dirty = 1; }
        }
    }
    ct_finger_p = -2;
    ct_dirty = 1; model_dirty = 1;
}
static void ct_wheel(int d, int shift) {
    if (ct_list) {   /* the list: the point's tools in order */
        int s = ct_sel < 0 ? ct_tools_first(ct_point) : ct_tools_step(ct_sel, d > 0 ? 1 : -1);
        if (s >= 0) ct_sel = s;
        ct_dirty = 1; model_dirty = 1;
        return;
    }
    if (shift) { ct_bank_step(d); return; }
    int s = ct_tools_step(xs.tool, d > 0 ? 1 : -1);   /* the next tool: heard at once */
    if (s != xs.tool) ct_pick(s);
}
static void ct_press(void) {
    if (ct_list) { ct_pick(ct_sel); return; }
    xs_end(1);   /* Apply */
}
static int ct_back(void) {   /* -: the list back to the tool; else Cancel (the clip as it was) */
    if (ct_list && xs.open && xs.tool >= 0) { ct_list = 0; ct_dirty = 1; return 1; }
    if (xs.open && xs.begun) { xs_end(0); return 1; }
    if (xs.open) xs_reset();
    if (ct_new.on) return 0;   /* a new clip not made yet: back where it came from */
    cl_tab_notes();
    return 1;
}
