/* addlist.c: the Add list (+): what the focused view can add, one fixed-order list per view, never
 * changing with the selection, so a hand learns it. Song and Track: MIDI Track, Audio Track, Return Track (a new
 * track goes right after the MPC's track and becomes it; the script answers TA <index>). Included by lrmpc.c after
 * ui.c, which hands it every input while it is open (as Live's dialog sheet, but not modal for the other keys).
 *   Hardware: the wheel walks the entries, wheel press or + adds, - closes; any other key closes it and does its own.
 *   Touch: tap an entry; a tap outside closes. */

struct addl_item { const char *label; int id, icon; };
static struct {
    int open, sel, n, down;
    const struct addl_item *items;
    void (*fire)(int id);
    char title[32];
    int x, y, w, h;
} addl = {0, 0, 0, -1, NULL, NULL, "", 0, 0, 0, 0};

#define ADDL_ROW 56
#define ADDL_HDR 40
#define ADDL_W 320

static int addl_open(void) { return addl.open; }
static void addl_close(void) { if (addl.open) { addl.open = 0; addl.down = -1; model_dirty = 1; } }
static void addl_show(const char *title, const struct addl_item *items, int n, void (*fire)(int id)) {
    addl.items = items; addl.n = n; addl.fire = fire; addl.sel = 0; addl.down = -1; addl.open = 1;
    snprintf(addl.title, sizeof addl.title, "%s", title);
    addl.w = ADDL_W; addl.h = ADDL_HDR + n * ADDL_ROW + 12;
    addl.x = SW - addl.w - 16; addl.y = UI_ACT_Y - addl.h - 8;   /* above the action row, on the + key's side */
    if (addl.y < UI_PANES_Y + 4) addl.y = UI_PANES_Y + 4;
    model_dirty = 1;
}
static void addl_fire_sel(int i) {
    if (i < 0 || i >= addl.n) return;
    if (song_stale()) { ui_offline_flash(); return; }   /* Live is not answering: the list stays, nothing is promised */
    void (*f)(int) = addl.fire; int id = addl.items[i].id;
    addl_close();
    if (f) f(id);
}
static void addl_draw(int x0, int y0, int w0, int h0, int focused) {
    (void)x0; (void)y0; (void)w0; (void)h0; (void)focused;
    if (!addl.open) return;
    int x = addl.x, y = addl.y;
    rbox(x, y, addl.w, addl.h, 14, 0x1C1C1C);
    rframe(x, y, addl.w, addl.h, 14, 2, 0x4A4A4A);
    text_fit(&font_small, x + 22, y + (ADDL_HDR - font_small.height) / 2 + 2, addl.title, 0x9A9A9A, addl.w - 44);
    for (int i = 0; i < addl.n; i++) {
        int ix = x + 12, iy = y + ADDL_HDR + i * ADDL_ROW + 6, iw = addl.w - 24, ih = ADDL_ROW - 12;
        rbox(ix, iy, iw, ih, 10, i == addl.down ? 0x4A4A4A : 0x262626);
        if (i == addl.sel) rframe(ix - 3, iy - 3, iw + 6, ih + 6, 12, 2, UI_ACCENT);   /* the wheel's entry */
        if (addl.items[i].icon >= 0) draw_icon(addl.items[i].icon, ix + 12, iy + (ih - 26) / 2, 26, 0xDADADA);
        text_fit(&font_small, ix + 50, iy + (ih - font_small.height) / 2, addl.items[i].label, 0xDADADA, iw - 60);
    }
}
static int addl_item_at(int x, int y) {
    if (x < addl.x || x >= addl.x + addl.w) return -1;
    int i = (y - addl.y - ADDL_HDR) / ADDL_ROW;
    return y >= addl.y + ADDL_HDR && i >= 0 && i < addl.n ? i : -1;
}
static int addl_touch(int phase, int x, int y) {
    int i = addl_item_at(x, y);
    if (phase == 0) {
        if (x < addl.x || x >= addl.x + addl.w || y < addl.y || y >= addl.y + addl.h) { addl_close(); return 1; }   /* outside */
        addl.down = i; if (i >= 0) addl.sel = i;
        model_dirty = 1;
        return 1;
    }
    if (phase == 2) {
        int d = addl.down; addl.down = -1; model_dirty = 1;
        if (d >= 0 && d == i) addl_fire_sel(i);
    }
    return 1;
}
static void addl_wheel(int d, int shift) { (void)shift; addl.sel = bnd(addl.sel + (d > 0 ? 1 : -1), 0, addl.n - 1); model_dirty = 1; }
static void addl_press(void) { addl_fire_sel(addl.sel); }
static int addl_back(void) { addl_close(); return 1; }
static void addl_add(void) { addl_fire_sel(addl.sel); }   /* + in a list: enter */
static const struct viewdef vw_addlist = {
    .name = "Add", .key = "+", .pane = UI_OVERLAY,
    .draw = addl_draw, .touch = addl_touch, .wheel = addl_wheel, .press = addl_press, .back = addl_back, .add = addl_add,
};

/* the new track becomes the MPC's selection by SL <id> (the script's mpc_select; ui.c sl_line), not by position */

/* Song and Track: the Add list */
enum { ADDL_MIDI, ADDL_AUDIO, ADDL_RETURN };
static const struct addl_item sg_add_items[] = {
    {"MIDI Track", ADDL_MIDI, ICON_PIANO}, {"Audio Track", ADDL_AUDIO, ICON_WAVE}, {"Return Track", ADDL_RETURN, ICON_MIXER},
};
static void sg_add_fire(int id) {
    switch (id) {
    case ADDL_MIDI: live_cmd("track_add midi %d", tp.sel); toast("New MIDI track"); break;
    case ADDL_AUDIO: live_cmd("track_add audio %d", tp.sel); toast("New audio track"); break;
    case ADDL_RETURN: live_cmd("track_add return"); toast("New return track"); break;
    }
}
static void sg_add(void) { addl_show("Add", sg_add_items, 3, sg_add_fire); }
