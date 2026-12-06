/* view_home.c: Home (Menu), over both panes: every view as a tile with the key that opens it (ui.c's view list,
 * so new views appear by themselves), then Help, Exit Live Remote and Power off. The view name in the status bar opens
 * it too. Hardware: the wheel walks the tiles, a press opens one, - closes Home. Touch: tap a tile.
 * Home is a launcher, not a step of the history: leaving it through a tile, - returns to where Home was opened.
 * Exit and Power off ask first (a sheet: Cancel / Exit or Power off, the wheel and a press or a tap). Exit: lrmpc ends
 * and lrmpc.sh brings the MPC app back. Power off: lrmpc ends with LR_EXIT_POWEROFF and lrmpc.sh switches the MPC off
 * the way the MPC app's own Shut down does (poweroff: systemd stops every service and unmounts every drive, the PMIC
 * cuts the power). The MPC's Power key opens the same sheet, as it opens the MPC app's "shut down?" question; Cancel
 * then returns to where it was pressed. */

enum { HOME_QUIT_EXIT = 1, HOME_QUIT_POWEROFF };
#define LR_EXIT_POWEROFF 10   /* lrmpc's exit code for Power off: lrmpc.sh powers the MPC off (keep the two alike) */
static const struct viewdef vw_home;
static int home_quit;   /* Exit or Power off confirmed (HOME_QUIT_*): lr_frame returns 1 */
static struct { int sel, confirm, csel, down, by_key; } home = {0, 0, 0, -1, 0};   /* confirm: HOME_EXIT / HOME_POWER */
enum { HOME_HELP = 1000, HOME_EXIT, HOME_POWER, HOME_PAGE = 2000 };   /* HOME_PAGE + k: an extension's page (page.c) */
static int home_pages(int *ti, int max) {   /* the LRX_PAGE tools, in the extensions' order */
    int n = 0;
    for (int i = 0; i < xh_ntool && n < max; i++) if (xh_tool[i].t->point == LRX_PAGE) ti[n++] = i;
    return n;
}
static int home_count(void) { int ti[8]; return ui_nviews() + home_pages(ti, 8) + 3; }
static int home_item(int i) {
    int ti[8], np = home_pages(ti, 8), n = ui_nviews();
    if (i < n) return i;
    if (i < n + np) return HOME_PAGE + ti[i - n];
    i -= np;
    return i == n ? HOME_HELP : i == n + 1 ? HOME_EXIT : HOME_POWER;
}
static struct { int x, y, w, h; } home_rect[24];

static void home_pane_glyph(int x, int y, int pane, uint32_t c) {   /* where the view opens: upper / lower pane, or over both */
    rframe(x, y, 30, 22, 3, 1, c);
    if (pane == UI_UPPER) fill(x + 3, y + 3, 24, 7, c);
    else if (pane == UI_LOWER) fill(x + 3, y + 12, 24, 7, c);
    else fill(x + 3, y + 3, 24, 16, c);
}
static void home_draw(int x0, int y0, int w, int h, int focused) {
    (void)focused;
    fill(x0, y0, w, h, 0x161616);
    int n = home_count(), cols = 4, rows = (n + cols - 1) / cols, gap = 16, m = 24;
    int tw = (w - 2 * m - gap * (cols - 1)) / cols, th = (h - 2 * m - gap * (rows - 1)) / rows;
    if (th > 150) th = 150;
    for (int i = 0; i < n && i < 24; i++) {
        int x = x0 + m + (i % cols) * (tw + gap), y = y0 + m + (i / cols) * (th + gap), it = home_item(i);
        home_rect[i].x = x; home_rect[i].y = y; home_rect[i].w = tw; home_rect[i].h = th;
        const struct viewdef *v = it < HOME_HELP ? ui_view_at(it) : NULL;
        int page = it >= HOME_PAGE ? it - HOME_PAGE : -1;
        int shown = v ? ui_view_shown(v) : page >= 0 && xp.open && xp.standalone && xp.tool == page;
        rbox(x, y, tw, th, 8, shown ? 0x2A2C2A : 0x1E1E1E);
        if (i == home.sel) rframe(x - 3, y - 3, tw + 6, th + 6, 10, 2, UI_ACCENT);
        else rframe(x, y, tw, th, 8, 1, UI_LINE);
        const char *name = v ? v->name : page >= 0 ? xh_tool[page].t->name : it == HOME_HELP ? "Help" : it == HOME_EXIT ? "Exit Live Remote" : "Power off";
        const char *key = v ? v->key : page >= 0 ? xh_ext[xh_tool[page].ext].m->name : it == HOME_HELP ? "?" : it == HOME_POWER ? "Power" : "";
        uint32_t nc = it == HOME_EXIT || it == HOME_POWER ? 0xFF6B60 : 0xFFFFFF;
        if (text_width(&font_xlight37, name) <= tw - 32) text(&font_xlight37, x + 16, y + 18, name, nc);
        else text_fit(&font_book19, x + 16, y + 18 + font_xlight37.ascent - font_book19.ascent, name, nc, tw - 32);
        text_fit(&font_light19, x + 16, y + th - 16 - font_light19.height, key, UI_DIM, tw - 70);
        if (v || page >= 0) home_pane_glyph(x + tw - 46, y + th - 16 - 22, v ? v->pane : UI_OVERLAY, shown ? UI_TEXT : 0x505050);
    }
    if (home.confirm == HOME_EXIT) {
        char l[2][24] = {"Cancel", "Exit"};
        sheet_draw("Exit Live Remote", "", l, 2, home.csel, 1);
    }
    else if (home.confirm == HOME_POWER) {
        char l[2][24] = {"Cancel", "Power off"};
        sheet_draw("Power off the MPC", "Live Remote ends and the MPC shuts down and switches off, as with its own "
                   "Shut down. Live keeps running on the computer.", l, 2, home.csel, 1);
    }
}
static void home_leave(int how) {   /* Exit or Power off confirmed: Live lets go of what the MPC holds there, then lrmpc ends */
    rec_leave();         /* an automation pass punches out now and gives the inputs back (not 4 s later, on silence) */
    live_cmd("pads 0");   /* Live lets go of the track it armed for the pads */
#ifdef LR_HOST
    if (how == HOME_QUIT_POWEROFF) host_out("power", "off");
    else host_out("exit", "Live Remote");
#else
    home_quit = how;
#endif
}
static void home_confirmed(void) {   /* a tool's result not applied: Apply / Discard first (ext_host.c), then leave */
    int how = home.confirm == HOME_POWER ? HOME_QUIT_POWEROFF : HOME_QUIT_EXIT;
    xs_leave(home_leave, how);
}
static void home_cancel(void) {   /* the sheet closes; opened by the Power key, Home closes with it (back where it was) */
    int by_key = home.by_key;
    home.confirm = 0; home.by_key = 0;
    if (by_key && ui_overlay_is(&vw_home)) ui_back();
}
static void home_open(int i) {
    int it = home_item(i);
    if (it == HOME_EXIT || it == HOME_POWER) { home.confirm = it; home.csel = 0; home.by_key = 0; }
    else if (it == HOME_HELP) { ui_back(); ui_help_open(); }
    else if (it >= HOME_PAGE) xp_open_standalone(it - HOME_PAGE);
    else ui_go(ui_view_at(it));
    model_dirty = 1;
}
static int home_tile_at(int x, int y) {
    for (int i = 0; i < home_count() && i < 24; i++)
        if (x >= home_rect[i].x && x < home_rect[i].x + home_rect[i].w && y >= home_rect[i].y && y < home_rect[i].y + home_rect[i].h) return i;
    return -1;
}
static int home_touch(int phase, int x, int y) {
    if (home.confirm) {
        int b = sheet_hit(x, y);
        if (phase == 0) { home.down = b; if (b >= 0) home.csel = b; model_dirty = 1; }
        else if (phase == 2) {
            if (b >= 0 && b == home.down) { if (b == 1) { home_confirmed(); home.confirm = 0; } else home_cancel(); }
            home.down = -1; model_dirty = 1;
        }
        return 1;
    }
    int t = home_tile_at(x, y);
    if (phase == 0) { home.down = t; if (t >= 0) home.sel = t; model_dirty = 1; }
    else if (phase == 2) { if (t >= 0 && t == home.down) home_open(t); home.down = -1; }
    return 1;
}
static void home_wheel(int d, int shift) {
    (void)shift;
    if (home.confirm) home.csel = bnd(home.csel + (d > 0 ? 1 : -1), 0, 1);
    else home.sel = bnd(home.sel + (d > 0 ? 1 : -1), 0, home_count() - 1);
    model_dirty = 1;
}
static void home_press(void) {
    if (home.confirm) { if (home.csel == 1) { home_confirmed(); home.confirm = 0; } else home_cancel(); model_dirty = 1; }
    else home_open(home.sel);
}
static int home_back(void) {   /* -: the confirmation first */
    if (home.confirm) { int by_key = home.by_key; home.confirm = 0; home.by_key = 0; return !by_key; }   /* by the Power key: Home closes too */
    return 0;
}
static void home_enter(void) {   /* the cursor starts on what is shown */
    home.confirm = 0; home.by_key = 0;
    for (int i = 0; i < ui_nviews(); i++) if (ui_view_shown(ui_view_at(i)) == 2) home.sel = i;
}
/* the MPC's Power key (pressed, not held: held 6 s, az01-pwrbtn cuts the power at once, the MPC's emergency off): Home
 * with the Power off sheet, Cancel first, as the MPC app asks "Do you want to shut down your MPC?" */
static void home_power_key(void) {
    if (home.confirm == HOME_POWER && ui_overlay_is(&vw_home)) return;
    if (!ui_overlay_is(&vw_home)) { ui_go(&vw_home); home.by_key = 1; }
    for (int i = 0; i < home_count(); i++) if (home_item(i) == HOME_POWER) home.sel = i;
    home.confirm = HOME_POWER; home.csel = 0;
    model_dirty = 1;
}

static const char *const home_help[] = {
    "=Home", "",
    "Tap a tile", "open it (its key under the name)",
    "Wheel", "the tile",
    "Wheel press", "open it",
    "-", "back to where Home was opened (also Menu)",
    "View name", "the status bar's view name opens Home too",
    "Help", "this Help",
    "Exit Live Remote", "back to the MPC app (asks first; Cancel comes first)",
    "Power off", "switch the MPC off, as its own Shut down does (asks first)",
    "Power key", "the Power off question; Cancel returns. Held 6 s it cuts the power at once",
    NULL};
static const struct viewdef vw_home = {
    .help = home_help,
    .name = "Home", .key = "Menu", .pane = UI_OVERLAY, .launcher = 1,
    .draw = home_draw, .touch = home_touch, .wheel = home_wheel, .press = home_press, .back = home_back, .enter = home_enter,
};
