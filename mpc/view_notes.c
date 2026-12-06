/* view_notes.c: Notes (Shift + 16 Levels, the MPC's red label), the pads' melody layout and the Set's scale, in the
 * upper pane on the device page's Push columns, two for each field:
 *   Key | Scale | Layout | Notes
 * Key and Scale are the Set's (Live's root_note / scale_name, the same fields as the Tempo page's); Layout (rows a
 * fourth / a third apart, or sequential) and Notes (in key / chromatic) are the pads' own (pads.c, kept in
 * settings.conf). Hardware: the Q-Links turn the four fields, the wheel the selected one (a press: the next);
 * touch: tap a field to select it, drag it up / down, tap a choice. Action row: Scale Mode (Live's highlighting). */

enum { NF_KEY, NF_SCALE, NF_LAYOUT, NF_NOTES, NF_N };
static const char *const nf_label[NF_N] = {"Key", "Scale", "Layout", "Notes"};
static void settings_save(void);   /* view_settings.c */
static struct {
    int sel, touched, qacc[4], drag, drag_y, drag_acc, moved, down_y;
    int x0, y0, w, h;
    struct { int x, y, w, h, field, value; } choice[24]; int nchoice;
} nf = {0, 0, {0}, -1, 0, 0, 0, 0, 0, 0, 0, 0, {{0}}, 0};

static int nf_colx(int c) { return nf.x0 + (int)((4 + 242 * c) * 4 / 3.0); }
static int nf_textx(int c) { return nf.x0 + (int)((14 + 242 * c) * 4 / 3.0); }
static int nf_colw(void) { return (int)(242 * 4 / 3.0); }

static void nf_value_text(int f, char *b, size_t n) {
    switch (f) {
    case NF_KEY: snprintf(b, n, "%s", tf_notes[bnd(pr_root, 0, 11)]); break;
    case NF_SCALE: snprintf(b, n, "%s", pr_scale_name); break;
    case NF_LAYOUT: snprintf(b, n, "%s", pads_layout_names[bnd(pads_layout, 0, PLY_N - 1)]); break;
    case NF_NOTES: snprintf(b, n, "%s", pads_chromatic() ? "Chromatic" : "In Key"); break;
    }
}
static double nf_norm(int f) {
    switch (f) {
    case NF_KEY: return bnd(pr_root, 0, 11) / 11.0;
    case NF_SCALE: return tf_scale_count() > 1 ? tf_scale_index() / (double)(tf_scale_count() - 1) : 0;
    case NF_LAYOUT: return pads_layout / (double)(PLY_N - 1);
    case NF_NOTES: return pads_chromatic();
    }
    return 0;
}
static void nf_set(int f, int v) {   /* a value by index */
    switch (f) {
    case NF_KEY: pr_root = ((v % 12) + 12) % 12; live_cmd("scale_root %d", pr_root); break;
    case NF_SCALE: {
        int k = bnd(v, 0, tf_scale_count() - 1);
        snprintf(pr_scale_name, sizeof pr_scale_name, "%s", tf_scale_at(k));
        live_cmd("scale_name %s", pr_scale_name);
        break;
    }
    case NF_LAYOUT: pads_release_all(); pads_layout = bnd(v, 0, PLY_N - 1); settings_save(); break;
    case NF_NOTES: pads_key_set(!v); break;   /* linked (Settings): the piano roll's Key too */
    }
    model_dirty = 1;
}
static void nf_change(int f, int d) {
    if (!d) return;
    int cur = f == NF_KEY ? bnd(pr_root, 0, 11) : f == NF_SCALE ? tf_scale_index() : f == NF_LAYOUT ? pads_layout : pads_chromatic();
    if (f == NF_KEY) nf_set(f, cur + d);
    else if (f == NF_NOTES) nf_set(f, bnd(cur + d, 0, 1));
    else nf_set(f, cur + d);
}

static void nf_add_choice(int x, int y, int w, int h, int f, int v) {
    if (nf.nchoice < 24) nf.choice[nf.nchoice++] = (typeof(nf.choice[0])){x, y, w, h, f, v};
}
static void nf_draw_column(int c) {
    int x = nf_textx(c), maxw = nf_colw() - 22, sel = c == nf.sel;
    int lit = sel || (nf.touched >> c & 1) || c == nf.drag;
    uint32_t vcol = lit ? 0xFFFFFF : TF_VALUE;
    int ly = nf.y0 + 33, vy = nf.y0 + 80, cy = nf.y0 + 136;
    text_fit(&font_light19, x, ly, nf_label[c], sel ? 0xFFFFFF : PG_LABEL, maxw);
    if (sel) fill(x, ly + font_light19.height + 3, text_width(&font_light19, nf_label[c]) < maxw ? text_width(&font_light19, nf_label[c]) : maxw, 2, UI_ACCENT);
    char v[64]; nf_value_text(c, v, sizeof v);
    if (text_width(&font_xlight37, v) <= maxw) text(&font_xlight37, x - 2, vy, v, vcol);
    else text_fit(&font_book19, x, vy + font_xlight37.ascent - font_book19.ascent, v, vcol, maxw);
    if (c == NF_KEY) {   /* the twelve notes, the root lit; each a choice */
        static const int black[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
        int kw = (maxw < 240 ? maxw : 240) / 12;
        for (int k = 0; k < 12; k++) {
            fill(x + k * kw, cy + 6, kw - 2, 14, k == pr_root ? vcol : black[k] ? 0x2E302E : 0x4A4E4A);
            nf_add_choice(x + k * kw, cy - 10, kw, 40, c, k);
        }
    } else if (c == NF_SCALE) {   /* the scale's steps over the octave */
        int kw = (maxw < 240 ? maxw : 240) / 12, on[12] = {0};
        for (int k = 0; k < pr_niv && k < 12; k++) on[bnd(pr_iv[k], 0, 11)] = 1;
        for (int k = 0; k < 12; k++) circle(x + k * kw + kw / 2 - 1, cy + 13, 4, on[k] ? (k ? vcol : 0xFFFFFF) : 0x3A3C3A, 0);
    } else {   /* the choices, the current one lit */
        const char *const *l = c == NF_LAYOUT ? pads_layout_names : (const char *const[]){"In Key", "Chromatic"};
        int n = c == NF_LAYOUT ? PLY_N : 2, cur = c == NF_LAYOUT ? pads_layout : pads_chromatic(), cx = x;
        for (int k = 0; k < n; k++) {
            int w = text_width(&font_light19, l[k]);
            if (cx + w > x + maxw) break;
            text(&font_light19, cx, cy, l[k], k == cur ? vcol : PG_INACTIVE);
            nf_add_choice(cx - 6, cy - 10, w + 12, font_light19.height + 20, c, k);
            cx += w + 12;
        }
    }
}
static void nf_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    nf.x0 = x; nf.y0 = y; nf.w = w; nf.h = h; nf.nchoice = 0;
    fill(x, y, w, h, PG_BG);
    static const struct { int from, to; const char *name; } grp[] = {{0, 1, "Scale"}, {2, 3, "Pads"}};
    for (size_t g = 0; g < sizeof grp / sizeof grp[0]; g++) {
        int gx = nf_colx(grp[g].from) + 4, gw = nf_colx(grp[g].to + 1) - nf_colx(grp[g].from) - 10;
        fill(gx, y + 1 + 23, gw, 1, 0x4A4E4A);
        text(&font_light19, nf_textx(grp[g].from), y + 1 + (24 - font_light19.height) / 2, grp[g].name, PG_LABEL);
    }
    for (int c = 0; c < NF_N; c++) nf_draw_column(c);
    int bottom = y + 186 < y + h - 6 ? y + 186 : y + h - 6;
    rframe(nf_colx(0) + 2, y + 33 - 7, x + w - 6 - (nf_colx(0) + 2), bottom - (y + 26), 6, 2, UI_ACCENT);
}
static int nf_touch(int phase, int x, int y) {
    if (phase == 0) {
        nf.down_y = y; nf.moved = 0; nf.drag = -1;
        if (y < nf.y0 + 26) return 1;
        int c = bnd((int)((x - nf.x0) * 3.0 / 4 - 4) / 242, 0, NF_N - 1);
        nf.sel = c; nf.drag = c; nf.drag_y = y; nf.drag_acc = 0; model_dirty = 1;
        return 1;
    }
    if (nf.drag < 0) return 1;
    if (phase == 1) {   /* up = more, 18 px a step */
        nf.drag_acc += nf.drag_y - y; nf.drag_y = y;
        if (abs(y - nf.down_y) > 12) nf.moved = 1;
        int steps = nf.drag_acc / 18;
        if (steps && nf.moved) { nf_change(nf.drag, steps); nf.drag_acc -= steps * 18; }
        return 1;
    }
    if (!nf.moved)
        for (int i = nf.nchoice - 1; i >= 0; i--)
            if (x >= nf.choice[i].x && x < nf.choice[i].x + nf.choice[i].w && y >= nf.choice[i].y && y < nf.choice[i].y + nf.choice[i].h) {
                nf_set(nf.choice[i].field, nf.choice[i].value); break;
            }
    nf.drag = -1; model_dirty = 1;
    return 1;
}
static void nf_wheel(int d, int shift) { (void)shift; nf_change(nf.sel, d); }
static void nf_press(void) { nf.sel = (nf.sel + 1) % NF_N; model_dirty = 1; }
static void nf_qturn(int q, int d, int fine) {
    (void)fine;
    if (q != nf.sel) { nf.sel = q; model_dirty = 1; }
    int steps = detent_steps(&nf.qacc[q], d, 3);
    if (steps) nf_change(q, steps);
}
static void nf_qtouch(int q, int on) {
    if (on) { nf.touched |= 1 << q; nf.sel = q; nf.qacc[q] = 0; } else nf.touched &= ~(1 << q);
    model_dirty = 1;
}
static void nf_qlinks(struct uiql *q) {
    for (int i = 0; i < NF_N; i++) {
        q[i].valid = 1; q[i].col = TF_VALUE; q[i].neutral = 0;
        snprintf(q[i].name, sizeof q[i].name, "%s", nf_label[i]);
        nf_value_text(i, q[i].value, sizeof q[i].value);
        q[i].v = nf_norm(i);
    }
}
static int nf_actions(struct uiact *a, int max) {
    if (max < 1) return 0;
    a[0].id = 0; a[0].arg = 0; a[0].on = pr_key; snprintf(a[0].label, sizeof a[0].label, "Scale Mode");
    return 1;
}
static void nf_action(int id, int arg) {
    (void)id; (void)arg;
    pr_key = !pr_key; live_cmd("scale_mode %d", pr_key); model_dirty = 1;
}
static const char *const nf_help[] = {
    "=Notes: the pads' notes", "",
    "Tap a field", "select it; tap a choice to set it; drag up / down to change it",
    "Wheel", "change the selected field",
    "Wheel press", "the next field",
    "Q-Links", "Key, Scale, Layout, Notes",
    "Key, Scale", "the Set's scale (Live's): the pads and the piano roll's Key",
    "Layout", "the pads' rows a fourth (4ths) or a third (3rds) apart, or Sequential",
    "Notes", "In Key or Chromatic (with Settings > Pads follow Key one switch with the Clip view's Key)",
    "Pad Bank A-D", "the octave (a Drum Rack: which 16 of its pads)",
    "Pad response", "velocity, threshold and curve are the MPC app's: Menu > Preferences, Hardware",
    "Scale Mode", "Live's scale highlighting in its clips",
    NULL};
static const struct viewdef vw_notes = {
    .help = nf_help,
    .name = "Notes", .key = "Shift + 16 Levels", .pane = UI_UPPER,
    .draw = nf_draw, .touch = nf_touch, .wheel = nf_wheel, .press = nf_press,
    .actions = nf_actions, .action = nf_action,
    .qlinks = nf_qlinks, .qturn = nf_qturn, .qtouch = nf_qtouch,
};
