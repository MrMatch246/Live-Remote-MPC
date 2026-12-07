/* page.c: an extension's own page (extensions/lrx.h, LRX_PAGE and LRX_T_OWN_PAGE), included by lrmpc.c after the Clip
 * view. The page is a view over both panes (as Home or Settings): the extension draws the whole region through the
 * canvas' services (images, rectangles, text in the screen's fonts) and gets its fingers, the wheel and its press,
 * its own buttons on the action row and the Q-Links (its own banks). Everything else stays the frame's: the status bar,
 * the message line, the keys; an extension never changes the hardware mapping outside its page.
 *
 * Two kinds:
 *   - a Generate (or Transform) tool with LRX_T_OWN_PAGE: the page is its session's (ext_host.c xs): it opens when the
 *     tool is picked, its changes are written into Live at once as always; the wheel press (when the page does not use
 *     it) is Apply, - is Cancel, the action row adds Re-roll, Apply and Cancel after the page's own buttons; the session's
 *     end (Apply, Cancel, the leave sheet) closes it. A Generate page may offer Keep + Next on its own
 *     (LRX_CMD_KEEP_NEXT[_CLIP]): Apply, the clip's time (or the clip alone) again right after it, and the page goes
 *     on in the clip's copy with a new roll (ext_host.c);
 *   - an LRX_PAGE tool: a tile on Home opens it; its parameters are its own (remembered), - closes it. */

static struct {
    int open;          /* the page view is up */
    int tool;          /* xh_tool index */
    int standalone;    /* an LRX_PAGE tool (no session); else the open session's page */
    void *inst;        /* a standalone page's instance (a session's is xs.inst) */
    int bank, qacc[4];
    int rx, ry, rw, rh;   /* the region as the frame last gave it (the panes area) */
} xp = {.tool = -1, .rw = SW, .rh = 584};
static const struct viewdef vw_xpage;

#define XP_HAS(o, f) ((o) && (o)->size >= offsetof(lrx_page_ops, f) + sizeof((o)->f) && (o)->f)
static const lrx_page_ops *xp_ops_of(int ti) {
    if (ti < 0 || ti >= xh_ntool) return NULL;
    const lrx_tool *t = xh_tool[ti].t;
    return t->size >= offsetof(lrx_tool, page) + sizeof t->page ? t->page : NULL;
}
static const lrx_page_ops *xp_ops(void) { return xp.open ? xp_ops_of(xp.tool) : NULL; }
static void *xp_inst(void) { return xp.standalone ? xp.inst : xs.inst; }
static int xh_owns_page(int ti) {   /* a Transform / Generate tool that opens its own page */
    const lrx_page_ops *o = xp_ops_of(ti);
    return o && o->draw && (xh_tool[ti].t->flags & LRX_T_OWN_PAGE);
}
#define XP_CALL_BEGIN do { xh_in_ext = xh_tool[xp.tool].ext; lr_stage = "extension page"; } while (0)
#define XP_CALL_END do { xh_in_ext = -1; } while (0)

/* ---- the canvas' services: the region is the panes area ---- */
static int xp_x0(void) { return xp.rx; }
static int xp_y0(void) { return xp.ry ? xp.ry : UI_BAR_H + UI_MSG_H; }
static int xp_w(void) { return xp.rw; }
static int xp_h(void) { return xp.rh; }
static void xp_fill(void *ctx, lrx_canvas *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb) {
    (void)ctx;
    int a = (int)(argb >> 24), x1 = x + w, y1 = y + h;
    if (x < 0) x = 0; if (y < 0) y = 0; if (x1 > c->w) x1 = c->w; if (y1 > c->h) y1 = c->h;
    for (int yy = y; yy < y1; yy++) {
        uint32_t *row = c->px + (size_t)yy * (size_t)c->stride;
        for (int xx = x; xx < x1; xx++) row[xx] = a == 0 || a == 255 ? (argb & 0xFFFFFF) : blend(row[xx], argb & 0xFFFFFF, a);
    }
}
static void xp_pixel(lrx_canvas *c, int x, int y, uint32_t rgb, int a) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a == 0) return;
    uint32_t *p = c->px + (size_t)y * (size_t)c->stride + x;
    *p = a == 255 ? rgb : blend(*p, rgb, a);
}
static void xp_image(void *ctx, lrx_canvas *c, int32_t x, int32_t y, const lrx_image *img) {
    (void)ctx;
    if (!img || !img->data || img->w <= 0 || img->h <= 0) return;
    if (img->format == LRX_IMG_ARGB32) {
        const uint32_t *d = img->data;
        for (int j = 0; j < img->h; j++) {
            int yy = y + j; if (yy < 0 || yy >= c->h) continue;
            for (int i = 0; i < img->w; i++) { uint32_t p = d[(size_t)j * (size_t)img->w + i]; xp_pixel(c, x + i, yy, p & 0xFFFFFF, (int)(p >> 24)); }
        }
        return;
    }
    if (img->format != LRX_IMG_RLE) return;
    const uint8_t *d = img->data, *e = d + img->size;
    long pos = 0, total = (long)img->w * img->h;
    while (d + 4 <= e && pos < total) {
        uint16_t c565 = (uint16_t)(d[0] | d[1] << 8); int a = d[2], n = d[3]; d += 4;
        if (!n) continue;
        if (a) {
            uint32_t r = (c565 >> 11) & 31, g = (c565 >> 5) & 63, b = c565 & 31;
            uint32_t rgb = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
            for (int k = 0; k < n && pos + k < total; k++) {
                long p = pos + k; int px = x + (int)(p % img->w), py = y + (int)(p / img->w);
                xp_pixel(c, px, py, rgb, a);
            }
        }
        pos += n;
    }
}
static const struct font *xp_font(int px, int weight) {
    static const struct font *const light[] = {&font_light8, &font_light10, &font_light13, &font_light16, &font_light19,
                                               &font_light24, &font_light30, &font_xlight37};
    static const struct font *const regular[] = {&font_light8, &font_light10, &font_light13, &font_light16, &font_book19,
                                                 &font_small, &font_light30, &font_big};
    const struct font *const *set = weight >= 1 ? regular : light;
    const struct font *best = set[0];
    for (int i = 0; i < 8; i++) if (abs(set[i]->height - px) < abs(best->height - px)) best = set[i];
    return best;
}
static int32_t xp_text_box(void *ctx, lrx_canvas *c, int32_t x, int32_t y, int32_t w, int32_t h, int32_t px, int32_t weight,
                           int32_t align, uint32_t rgb, const char *s) {
    (void)ctx;
    if (!s || !s[0] || w <= 0) return 0;
    const struct font *f = xp_font(px, weight);
    int tw = text_width(f, s); if (tw > w) tw = w;
    int tx = (align & 3) == LRX_CENTRE ? x + (w - tw) / 2 : (align & 3) == LRX_RIGHT ? x + w - tw : x;
    int ty = align & LRX_VCENTRE ? y + (h - f->height) / 2 : y;
    int k0 = clx0, k1 = cly0, k2 = clx1, k3 = cly1;
    clip_set(xp_x0() + (x > 0 ? x : 0), xp_y0() + (y > 0 ? y : 0), xp_x0() + (x + w < c->w ? x + w : c->w), xp_y0() + (y + h < c->h ? y + h : c->h));
    text_fit(f, xp_x0() + tx, xp_y0() + ty, s, rgb & 0xFFFFFF, w);
    clx0 = k0; cly0 = k1; clx1 = k2; cly1 = k3;
    return tw;
}
static int32_t xp_text(void *ctx, lrx_canvas *c, int32_t x, int32_t y, int32_t size, uint32_t rgb, const char *s) {
    const struct font *f = size ? &font_xlight37 : &font_light19;
    return xp_text_box(ctx, c, x, y, c->w - x, f->height, f->height, 0, LRX_LEFT, rgb, s);
}

/* ---- opening and closing ---- */
static void xp_open_session(void) {   /* the open session's tool has its own page */
    xp.open = 1; xp.tool = xs.tool; xp.standalone = 0; xp.inst = NULL; xp.bank = 0; memset(xp.qacc, 0, sizeof xp.qacc);
    ui_go(&vw_xpage);
}
static void xp_open_standalone(int ti) {   /* an LRX_PAGE tool from Home */
    const lrx_page_ops *o = xp_ops_of(ti);
    if (!o) return;
    if (xp.open && xp.standalone && xp.tool == ti) { ui_go(&vw_xpage); return; }
    xp.open = 1; xp.tool = ti; xp.standalone = 1; xp.bank = 0; memset(xp.qacc, 0, sizeof xp.qacc);
    const lrx_tool *t = xh_tool[ti].t;
    xp.inst = NULL;
    if (t->create) { XP_CALL_BEGIN; xp.inst = t->create(&xh_hosts[xh_tool[ti].ext], t); XP_CALL_END; }
    xh_set_params_load(&xh_tool[ti]);
    ui_go(&vw_xpage);
}
static void xp_closed(void) {   /* the page is gone (its view left): a standalone page's instance with it */
    if (!xp.open) return;
    if (xp.standalone) {
        const lrx_tool *t = xh_tool[xp.tool].t;
        if (xp.inst && t->destroy) { XP_CALL_BEGIN; t->destroy(xp.inst); XP_CALL_END; }
        xh_params_save();
    }
    xp.open = 0; xp.inst = NULL; xp.tool = -1;
}
static void xp_session_ended(void) {   /* ext_host.c: the session ended (Apply, Cancel): its page closes */
    if (!xp.open || xp.standalone) return;
    xp.open = 0; xp.tool = -1;
    if (ui_overlay_is(&vw_xpage)) ui_back();
}

/* ---- host services a page uses (lrx_host.set_value / command) ---- */
static void xp_set_value(void *h, int32_t p, double v) {
    int e = (int)(intptr_t)h;
    if (xs.open && xs.tool >= 0 && xh_tool[xs.tool].ext == e) { xs_param_set(p, v); return; }
    if (xp.open && xp.standalone && xh_tool[xp.tool].ext == e) {
        struct xh_tool *t = &xh_tool[xp.tool];
        if (p < 0 || p >= t->t->nparams) return;
        t->v[p] = xh_pclamp(&t->t->params[p], v);
        if (t->t->params[p].flags & LRX_P_PER_SET) xh_set_param_save(t, p);
        model_dirty = 1;
    }
}
static void xp_command(void *h, int32_t cmd) {
    int e = (int)(intptr_t)h;
    int mine_session = xs.open && xs.tool >= 0 && xh_tool[xs.tool].ext == e;
    switch (cmd) {
    case LRX_CMD_RUN: if (mine_session) xs_rerun(); break;
    case LRX_CMD_REROLL: if (mine_session) xs_reroll(); break;
    case LRX_CMD_APPLY: if (mine_session) xs_end(1); break;
    case LRX_CMD_CANCEL: if (mine_session) xs_end(0); break;
    case LRX_CMD_KEEP_NEXT: case LRX_CMD_KEEP_NEXT_CLIP: if (mine_session) xs_keep_next(cmd == LRX_CMD_KEEP_NEXT_CLIP); break;
    case LRX_CMD_CLOSE:
        if (mine_session) xs_end(0);
        else if (xp.open && xp.standalone && xh_tool[xp.tool].ext == e && ui_overlay_is(&vw_xpage)) ui_back();
        break;
    }
    model_dirty = 1;
}

/* ---- the view ---- */
static void xp_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    xp.rx = x; xp.ry = y; xp.rw = w; xp.rh = h;
    const lrx_page_ops *o = xp_ops();
    fill(xp_x0(), xp_y0(), xp_w(), xp_h(), 0x101010);
    if (!o) return;
    const struct xh_tool *t = &xh_tool[xp.tool];
    lrx_canvas c; memset(&c, 0, sizeof c);
    c.px = &canvas[xp_y0()][xp_x0()]; c.w = xp_w(); c.h = xp_h(); c.stride = SW;
    c.text = xp_text; c.ctx = NULL; c.size = sizeof c;
    c.fill = xp_fill; c.image = xp_image; c.text_box = xp_text_box;
    c.values = t->v; c.nvalues = t->t->nparams;
    int k0 = clx0, k1 = cly0, k2 = clx1, k3 = cly1;
    clip_set(xp_x0(), xp_y0(), xp_x0() + xp_w(), xp_y0() + xp_h());
    XP_CALL_BEGIN; o->draw(xp_inst(), &c); XP_CALL_END;
    clx0 = k0; cly0 = k1; clx1 = k2; cly1 = k3;
    mark(xp_x0(), xp_y0(), xp_x0() + xp_w(), xp_y0() + xp_h());
}
static int xp_touch(int phase, int x, int y) {
    const lrx_page_ops *o = xp_ops();
    if (!o || !XP_HAS(o, touch)) return 1;
    XP_CALL_BEGIN; o->touch(xp_inst(), phase, x - xp_x0(), y - xp_y0()); XP_CALL_END;
    model_dirty = 1;
    return 1;
}
static void xp_wheel(int d, int shift) {
    const lrx_page_ops *o = xp_ops();
    if (o && XP_HAS(o, wheel)) { XP_CALL_BEGIN; o->wheel(xp_inst(), d, shift); XP_CALL_END; }
    model_dirty = 1;
}
static void xp_press(void) {
    const lrx_page_ops *o = xp_ops();
    int used = 0;
    if (o && XP_HAS(o, press)) { XP_CALL_BEGIN; used = o->press(xp_inst()); XP_CALL_END; }
    if (!used && !xp.standalone) xs_end(1);   /* Apply */
    model_dirty = 1;
}
static int xp_back(void) {   /* -: Cancel (a session's page), else the page closes (the history) */
    if (xp.open && !xp.standalone && xs.open) { xs_end(0); return 1; }
    return 0;
}
static void xp_leave(void) {   /* another overlay or view in its place: a session's result is kept or discarded */
    if (xp.open && !xp.standalone && xs.open && !xs.ending) { xs_leave(NULL, 0); return; }
    xp_closed();
}
enum { XPA_PAGE = 1, XPA_APPLY, XPA_CANCEL, XPA_REROLL };
static int xp_actions(struct uiact *a, int max) {
    const lrx_page_ops *o = xp_ops();
    int n = 0;
    if (o && XP_HAS(o, actions)) {
        char labels[16][32]; int32_t lit[16]; memset(lit, 0, sizeof lit);
        XP_CALL_BEGIN; int k = o->actions(xp_inst(), labels, lit, 16); XP_CALL_END;
        for (int i = 0; i < k && i < 16 && n < max; i++, n++) {
            labels[i][31] = 0;
            a[n].id = XPA_PAGE; a[n].arg = i; a[n].on = lit[i] != 0; a[n].grp = 3;
            snprintf(a[n].label, sizeof a[n].label, "%s", labels[i]);
        }
    }
    if (!xp.standalone && xs.open) {
#define XPA_ADD(i, lbl) do { if (n < max) { a[n].id = i; a[n].arg = 0; a[n].on = 0; a[n].grp = 0; snprintf(a[n].label, sizeof a[n].label, "%s", lbl); n++; } } while (0)
        if (xp.tool >= 0 && (xh_tool[xp.tool].t->flags & LRX_T_RANDOM)) XPA_ADD(XPA_REROLL, "Re-roll");
        if (xs.begun) { XPA_ADD(XPA_APPLY, "Apply"); XPA_ADD(XPA_CANCEL, "Cancel"); }
#undef XPA_ADD
    }
    return n;
}
static void xp_action(int id, int arg) {
    const lrx_page_ops *o = xp_ops();
    switch (id) {
    case XPA_PAGE: if (o && XP_HAS(o, action)) { XP_CALL_BEGIN; o->action(xp_inst(), arg); XP_CALL_END; } break;
    case XPA_APPLY: xs_end(1); break;
    case XPA_CANCEL: xs_end(0); break;
    case XPA_REROLL: xs_reroll(); break;
    }
    model_dirty = 1;
}
static int xp_banks(void) {
    const lrx_page_ops *o = xp_ops();
    if (!o || !XP_HAS(o, banks)) return 0;
    XP_CALL_BEGIN; int n = o->banks(xp_inst()); XP_CALL_END;
    return n < 0 ? 0 : n;
}
static void xp_qlinks(struct uiql *q) {
    const lrx_page_ops *o = xp_ops();
    int nb = xp_banks();
    if (!o || !nb || !XP_HAS(o, slot)) return;
    if (xp.bank >= nb) xp.bank = nb - 1;
    uint32_t col = xs.open && xs.track >= 0 && xs.track < song.nt ? song.t[xs.track].color : UI_ACCENT;
    for (int i = 0; i < 4; i++) {
        double v = 0;
        XP_CALL_BEGIN;
        int ok = o->slot(xp_inst(), xp.bank, i, q[i].name, (int32_t)sizeof q[i].name, q[i].value, (int32_t)sizeof q[i].value, &v);
        XP_CALL_END;
        q[i].name[sizeof q[i].name - 1] = 0; q[i].value[sizeof q[i].value - 1] = 0;
        if (!ok) { q[i].valid = 0; continue; }
        q[i].valid = 1; q[i].col = col; q[i].v = v < 0 ? 0 : v > 1 ? 1 : v;
    }
}
static void xp_qturn(int q, int d, int fine) {
    const lrx_page_ops *o = xp_ops();
    if (!o || !XP_HAS(o, turn) || !xp_banks()) return;
    XP_CALL_BEGIN; o->turn(xp_inst(), xp.bank, q, d, fine); XP_CALL_END;
    model_dirty = 1;
}
static void xp_bank(int d) {
    int nb = xp_banks();
    if (nb > 1) xp.bank = (xp.bank + (d > 0 ? 1 : nb - 1)) % nb;
    model_dirty = 1;
}
static void xp_bank_text(char *b, size_t n) {
    const lrx_page_ops *o = xp_ops();
    b[0] = 0;
    int nb = xp_banks();
    if (!o || !nb) return;
    char name[48] = "";
    if (XP_HAS(o, bank_name)) { XP_CALL_BEGIN; o->bank_name(xp_inst(), xp.bank, name, sizeof name); XP_CALL_END; name[sizeof name - 1] = 0; }
    if (nb > 1) snprintf(b, n, "%s  %d/%d", name[0] ? name : "Bank", xp.bank + 1, nb);
    else snprintf(b, n, "%s", name);
}
static void xp_tick(double t) {
    const lrx_page_ops *o = xp_ops();
    if (!o) return;
    if (XP_HAS(o, tick)) { XP_CALL_BEGIN; o->tick(xp_inst(), t); XP_CALL_END; }
    if (XP_HAS(o, needs_draw)) { XP_CALL_BEGIN; int d = o->needs_draw(xp_inst()); XP_CALL_END; if (d) model_dirty = 1; }
}
static const char *xp_title(void) { return xp.open && xp.tool >= 0 ? xh_tool[xp.tool].t->name : "Page"; }
static const char *const xp_help[] = {
    "=An extension's page", "",
    "Touch, wheel", "as the page shows them",
    "Q-Links", "the page's own banks (Q-Link key: the next one)",
    "Action row", "the page's own buttons; Apply, Cancel and Re-roll for a tool that makes notes",
    "Wheel press", "a tool that makes notes: Apply (unless the page uses the press)",
    "-", "a tool that makes notes: Cancel (the clip as it was); else close the page",
    NULL};
static const struct viewdef vw_xpage = {
    .help = xp_help,
    .name = "Page", .key = "", .pane = UI_OVERLAY,
    .draw = xp_draw, .touch = xp_touch, .wheel = xp_wheel, .press = xp_press, .back = xp_back,
    .actions = xp_actions, .action = xp_action, .qlinks = xp_qlinks, .qturn = xp_qturn, .bank = xp_bank,
    .bank_text = xp_bank_text, .tick = xp_tick, .leave = xp_leave, .title = xp_title,
};
