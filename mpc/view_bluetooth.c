/* view_bluetooth.c: Bluetooth (Settings: a press on Output, or a tap on Bluetooth), over both panes like Settings:
 * headphones for Live's audio. lrbt does the work (pairing, connecting, the radio; lrmpc.c bt_*), lrlink plays there.
 *   Left   My Headphones (paired), Found (this search's headphones and speakers, not paired yet), then Search Again.
 *   Right  where Live's audio plays now and what to do.
 * A press or a tap on a found device pairs it and makes it the output; on paired headphones it opens a sheet: Use for
 * Audio (or Use the MPC's Outputs, when they are the output), Forget, Cancel. While a pairing asks for it, a sheet shows
 * the passkey: compared (both show the same number: Pair / Cancel) or typed on the device (Cancel). Opening the page
 * searches for a minute; - closes a sheet, then the page. The radio is on while the page is open and while headphones
 * are the output; otherwise it is off, as the MPC app keeps it. */

static const struct viewdef vw_bluetooth;
enum { BTS_NONE, BTS_DEVICE };
static struct {
    char sel_addr[18];   /* the selected row's device ("" the Search row) */
    int sheet, ssel, down; char sheet_addr[18];
    struct { int x, y, w, h, item; } hit[40]; int nhit;
    uint32_t drawn_key; int drawn_ok;
} btv = {"", 0, 0, -1, "", {{0}}, 0, 0, 0};

/* the rows: paired headphones, then found ones, then Search (-1) */
static int btv_items(int *it, int max) {
    int n = 0;
    for (int i = 0; i < bt.ndev && n < max - 1; i++) if (bt_has(i, 'P') && bt_has(i, 'A')) it[n++] = i;
    for (int i = 0; i < bt.ndev && n < max - 1; i++) if (!bt_has(i, 'P') && bt_has(i, 'A') && bt_has(i, 'F')) it[n++] = i;
    it[n++] = -1;
    return n;
}
static int btv_npaired(void) { int n = 0; for (int i = 0; i < bt.ndev; i++) if (bt_has(i, 'P') && bt_has(i, 'A')) n++; return n; }
static int btv_sel(const int *it, int n) {   /* the selected row (it follows its device as the list changes) */
    for (int k = 0; k < n; k++) if (it[k] >= 0 && !strcasecmp(bt.dev[it[k]].addr, btv.sel_addr)) return k;
    if (btv.sel_addr[0]) return 0;
    return n - 1;
}
static void btv_select(const int *it, int k) {
    if (it[k] >= 0) snprintf(btv.sel_addr, sizeof btv.sel_addr, "%s", bt.dev[it[k]].addr); else btv.sel_addr[0] = 0;
}

/* the passkey of a pairing in progress, when it asks for the screen */
static int btv_key_sheet(void) { return bt.key_addr[0] && (!strcmp(bt.key_kind, "confirm") || !strcmp(bt.key_kind, "show")); }
static int btv_sheet_open(void) { return btv_key_sheet() || btv.sheet != BTS_NONE; }
static int btv_sheet_buttons(char labels[][24]) {
    if (btv_key_sheet()) {
        if (!strcmp(bt.key_kind, "confirm")) { snprintf(labels[0], 24, "Cancel"); snprintf(labels[1], 24, "Pair"); return 2; }
        snprintf(labels[0], 24, "Cancel"); return 1;
    }
    snprintf(labels[0], 24, "Cancel"); snprintf(labels[1], 24, "Forget");
    snprintf(labels[2], 24, "%s", !strcasecmp(btv.sheet_addr, bt.out) ? "Use the MPC's Outputs" : "Use for Audio");
    return 3;
}
static void btv_answer(int b) {
    if (btv_key_sheet()) {
        if (!strcmp(bt.key_kind, "confirm") && b == 1) bt_cmd("confirm %s 1", bt.key_addr);
        else bt_cmd("cancel %s", bt.key_addr);
        bt.key_addr[0] = 0;   /* (lrbt's next status confirms) */
    } else if (btv.sheet == BTS_DEVICE) {
        if (b == 1) bt_cmd("forget %s", btv.sheet_addr);
        else if (b == 2 && !strcasecmp(btv.sheet_addr, bt.out)) { bt_cmd("out -"); bt.out[0] = 0; }
        else if (b == 2) { bt_cmd("out %s", btv.sheet_addr); snprintf(bt.out, sizeof bt.out, "%s", btv.sheet_addr); snprintf(bt.state, sizeof bt.state, "connecting"); }
        btv.sheet = BTS_NONE;
    }
    btv.ssel = 0;
    model_dirty = 1;
}
/* a row's press or tap: pair a found device, the sheet for a paired one, search again */
static void btv_activate(int d) {
    if (d < 0) { bt_cmd("scan 1"); bt.searching = 1; model_dirty = 1; return; }
    if (bt_has(d, 'P')) { btv.sheet = BTS_DEVICE; snprintf(btv.sheet_addr, sizeof btv.sheet_addr, "%s", bt.dev[d].addr); btv.ssel = 2; }
    else if (!bt.pairing[0]) { bt_cmd("pair %s", bt.dev[d].addr); snprintf(bt.pairing, sizeof bt.pairing, "%s", bt.dev[d].addr); }
    model_dirty = 1;
}

/* ---- drawing ---- */
static void btv_hit(int x, int y, int w, int h, int item) {
    if (btv.nhit < 40) { btv.hit[btv.nhit].x = x; btv.hit[btv.nhit].y = y; btv.hit[btv.nhit].w = w; btv.hit[btv.nhit].h = h; btv.hit[btv.nhit].item = item; btv.nhit++; }
}
static void btv_headphones(int x, int y, uint32_t c) {   /* a small headphones glyph: band and two cups */
    for (int a = 0; a <= 18; a++) {
        double t0 = M_PI + M_PI * a / 18.0, t1 = M_PI + M_PI * (a + 1) / 18.0;
        if (a < 18) line_aa(x + 11 + 10 * cos(t0), y + 13 + 11 * sin(t0), x + 11 + 10 * cos(t1), y + 13 + 11 * sin(t1), c);
    }
    rbox(x, y + 11, 6, 11, 2, c); rbox(x + 16, y + 11, 6, 11, 2, c);
}
static void btv_row(int x, int y, int w, int k, int d, int sel) {
    int cy = y + ST_ROW / 2;
    if (sel) rbox(x - 10, y + 2, w + 20, ST_ROW - 4, 6, 0x2A2A2A);
    btv_hit(x - 10, y, w + 20, ST_ROW, k);
    if (d < 0) {   /* Search Again */
        const char *l = bt.searching ? "Searching" : "Search Again";
        text_fit(&font_light19, x + 34, cy - font_light19.height / 2, l, bt.searching ? UI_DIM : 0xFFFFFF, w - 40);
        circle(x + 12, cy - 2, 7, bt.searching ? UI_DIM : 0xC8C8C8, 1.5); line_aa(x + 17, cy + 3, x + 22, cy + 8, bt.searching ? UI_DIM : 0xC8C8C8);
        return;
    }
    int out = !strcasecmp(bt.dev[d].addr, bt.out), pairing = !strcasecmp(bt.dev[d].addr, bt.pairing);
    btv_headphones(x + 1, cy - 12, out ? 0xFFFFFF : 0x8A8C8A);
    char st[64] = ""; uint32_t sc = UI_DIM;
    if (pairing) { snprintf(st, sizeof st, "Pairing"); sc = 0xE0A040; }
    else if (out) {
        if (bt_playing()) { snprintf(st, sizeof st, "Playing"); sc = 0xFFFFFF; }
        else if (!strcmp(bt.state, "idle")) snprintf(st, sizeof st, "Audio from Live off");
        else if (!strcmp(bt.state, "connecting") || !strcmp(bt.state, "off")) { snprintf(st, sizeof st, "Connecting"); sc = 0xE0A040; }
        else if (!strcmp(bt.state, "streaming") || !strcmp(bt.state, "connected")) { snprintf(st, sizeof st, au.bt == 2 ? "Not answering" : "Connected"); sc = 0xE0A040; }
        else { snprintf(st, sizeof st, "Not reachable"); sc = 0xE0A040; }
    } else if (bt_has(d, 'P')) snprintf(st, sizeof st, "Paired");
    else { snprintf(st, sizeof st, "Pair"); sc = UI_ACCENT; }
    int sw = text_width(&font_light19, st);
    text_fit(&font_light19, x + 34, cy - font_light19.height / 2, bt.dev[d].name, sel || out ? 0xFFFFFF : 0xC8C8C8, w - 34 - sw - 24);
    text(&font_light19, x + w - sw, cy - font_light19.height / 2, st, sc);
}
static uint32_t btv_key(void) {   /* what the page shows that changes on its own: drawn again when it changes */
    uint32_t h = 2166136261u;
    char b[96]; bt_state_text(b, sizeof b, NULL);
    int v[9] = {bt.searching, bt.ndev, bt_playing(), au.bt, btv_key_sheet(), (int)bt.key, bt.ok, bt_alive(), bt.vol};
    for (size_t i = 0; i < sizeof v; i++) h = (h ^ ((uint8_t *)v)[i]) * 16777619u;
    for (const char *c = b; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (const char *c = bt.pairing; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (const char *c = bt.out; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < bt.ndev; i++) {
        for (const char *c = bt.dev[i].name; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        for (const char *c = bt.dev[i].flags; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    }
    return h;
}
static void btv_tick(double t) {
    (void)t;
    if (btv.drawn_ok && btv_key() != btv.drawn_key) model_dirty = 1;
    if (btv.sheet == BTS_DEVICE && bt_find(btv.sheet_addr) < 0) { btv.sheet = BTS_NONE; model_dirty = 1; }   /* forgotten meanwhile */
}
static void btv_draw(int x0, int y0, int w, int h, int focused) {
    (void)focused;
    if (!ui_region_on) { btv.drawn_key = btv_key(); btv.drawn_ok = 1; }
    fill(x0, y0, w, h, 0x161616);
    btv.nhit = 0;
    int lw = (w - 3 * 40) * 3 / 5, rw = (w - 3 * 40) - lw, lx = x0 + 40, rx = lx + lw + 40, y = y0 + 16;
    int it[BT_MAXDEV + 1], n = btv_items(it, BT_MAXDEV + 1), sel = btv_sel(it, n), np = btv_npaired();
    /* left: the rows */
    y = settings_head(lx, y, lw, "My Headphones");
    if (!np) { text(&font_light19, lx + 34, y + ST_ROW / 2 - font_light19.height / 2, "None paired yet", UI_DIM); y += ST_ROW; }
    int k = 0;
    for (; k < n && it[k] >= 0 && bt_has(it[k], 'P'); k++) { if (y > y0 + h - ST_ROW) break; btv_row(lx, y, lw, k, it[k], k == sel); y += ST_ROW; }
    y += 8;
    y = settings_head(lx, y, lw, "Found");
    if (k < n && it[k] < 0 && bt.searching) {
        text_fit(&font_light19, lx + 34, y + ST_ROW / 2 - font_light19.height / 2, "Looking for headphones in pairing mode", UI_DIM, lw - 34);
        y += ST_ROW;
    } else if (k < n && it[k] < 0) {
        text(&font_light19, lx + 34, y + ST_ROW / 2 - font_light19.height / 2, "None found", UI_DIM);
        y += ST_ROW;
    }
    for (; k < n && it[k] >= 0; k++) { if (y > y0 + h - 2 * ST_ROW) break; btv_row(lx, y, lw, k, it[k], k == sel); y += ST_ROW; }
    btv_row(lx, y, lw, n - 1, -1, n - 1 == sel);
    /* right: where the audio plays, and how to pair */
    y = y0 + 16;
    y = settings_head(rx, y, rw, "Live's Audio");
    {
        uint32_t c; char b[96]; bt_state_text(b, sizeof b, &c);
        const char *where = bt.out[0] ? bt_name(bt.out) : "The MPC's outputs";
        text_fit(&font_xlight37, rx, y + 8, where, 0xFFFFFF, rw);
        y += font_xlight37.height + 18;
        if (bt.out[0]) { text_fit(&font_light19, rx, y, b, c, rw); y += 30; }
        if (bt.out[0] && bt.vol >= 0) {   /* the volume, Q-Link 1 */
            char v[16], l[64]; btvol_text(bt.vol, bt.volmode, v, sizeof v); snprintf(l, sizeof l, "Volume %s", v);
            text_fit(&font_light19, rx, y, l, 0xC8C8C8, rw); y += 30;
        }
        y += 16;
    }
    y = settings_head(rx, y, rw, "Pairing");
    static const char *guide =
        "Put the headphones into pairing mode: on most, hold the power or Bluetooth button until a light flashes. "
        "They appear under Found; choose them to pair. Once paired they connect by themselves whenever they are on.";
    char lines[8][160]; int nl = sheet_wrap(&font_light19, guide, lines, 8, rw);
    for (int i = 0; i < nl; i++, y += 28) text_fit(&font_light19, rx, y + 6, lines[i], 0xC8C8C8, rw);
    if (bt_alive() && !bt.ok) text_fit(&font_light19, rx, y + 20, "Bluetooth is not available on this MPC right now.", 0xE0A040, rw);
    /* a sheet over it all */
    if (btv_sheet_open()) {
        char labels[3][24]; int nb = btv_sheet_buttons(labels);
        char title[120], body[200] = "";
        if (btv_key_sheet()) {
            const char *nm = bt_name(bt.key_addr);
            char pk[16]; snprintf(pk, sizeof pk, "%03u %03u", bt.key / 1000, bt.key % 1000);
            if (!strcmp(bt.key_kind, "confirm")) {
                snprintf(title, sizeof title, "Pair with %s?", nm);
                snprintf(body, sizeof body, "Pair if %s shows %s.", nm, pk);
            } else {
                snprintf(title, sizeof title, "Type %s on %s", pk, nm);
                snprintf(body, sizeof body, "Then press Enter there.");
            }
        } else snprintf(title, sizeof title, "%s", bt_name(btv.sheet_addr));
        sheet_draw(title, body, labels, nb, bnd(btv.ssel, 0, nb - 1), btv_key_sheet() ? -1 : 1);
    }
}

/* ---- input ---- */
static int btv_touch(int phase, int x, int y) {
    if (btv_sheet_open()) {
        int b = sheet_hit(x, y);
        if (phase == 0) { btv.down = b; if (b >= 0) btv.ssel = b; model_dirty = 1; }
        if (phase == 2) { if (b >= 0 && b == btv.down) btv_answer(b); btv.down = -1; }
        return 1;
    }
    int i = -1;
    for (int k = btv.nhit - 1; k >= 0; k--)
        if (x >= btv.hit[k].x && x < btv.hit[k].x + btv.hit[k].w && y >= btv.hit[k].y && y < btv.hit[k].y + btv.hit[k].h) { i = k; break; }
    int it[BT_MAXDEV + 1], n = btv_items(it, BT_MAXDEV + 1);
    if (phase == 0) { btv.down = i; if (i >= 0 && btv.hit[i].item < n) { btv_select(it, btv.hit[i].item); model_dirty = 1; } return 1; }
    if (phase == 2 && i >= 0 && i == btv.down && btv.hit[i].item < n) btv_activate(it[btv.hit[i].item]);
    if (phase == 2) btv.down = -1;
    return 1;
}
static void btv_wheel(int d, int shift) {
    (void)shift;
    if (btv_sheet_open()) { char l[3][24]; btv.ssel = bnd(btv.ssel + (d > 0 ? 1 : -1), 0, btv_sheet_buttons(l) - 1); model_dirty = 1; return; }
    int it[BT_MAXDEV + 1], n = btv_items(it, BT_MAXDEV + 1);
    btv_select(it, bnd(btv_sel(it, n) + (d > 0 ? 1 : -1), 0, n - 1));
    model_dirty = 1;
}
static void btv_press(void) {
    if (btv_sheet_open()) { char l[3][24]; btv_answer(bnd(btv.ssel, 0, btv_sheet_buttons(l) - 1)); return; }
    int it[BT_MAXDEV + 1], n = btv_items(it, BT_MAXDEV + 1);
    btv_activate(it[btv_sel(it, n)]);
}
/* Q-Link 1: the headphones' volume (the MPC's outputs have the hardware knob) */
static int btv_qacc;
static void btv_qlinks(struct uiql *q) {
    if (!bt.out[0] || bt.vol < 0) return;
    q[0].valid = 1; q[0].col = TF_VALUE; snprintf(q[0].name, sizeof q[0].name, "Headphones Volume");
    btvol_text(bt.vol, bt.volmode, q[0].value, sizeof q[0].value); q[0].v = bt.vol / (double)BTVOL_MAX;
}
static void btv_qturn(int q, int d, int fine) {
    (void)fine;
    if (q != 0) return;
    int steps = detent_steps(&btv_qacc, d, 3);
    if (steps) bt_vol_change(steps);
}
static int btv_back(void) {   /* -: a sheet first (as its Cancel) */
    if (!btv_sheet_open()) return 0;
    btv_answer(0);
    return 1;
}
static void btv_enter(void) { bt_cmd("page 1"); bt_cmd("scan 1"); bt.searching = 1; btv.sheet = BTS_NONE; btv.drawn_ok = 0; }
static void btv_leave(void) { bt_cmd("scan 0"); bt_cmd("page 0"); btv.sheet = BTS_NONE; }

static const char *const btv_help[] = {
    "=Bluetooth", "",
    "Wheel", "the rows: My Headphones, Found, Search Again",
    "Wheel press", "what a tap on the row does",
    "Found", "a tap pairs them; they become the output",
    "My Headphones", "a tap: Use for Audio (or Use the MPC's Outputs), Forget, Cancel",
    "Search Again", "look again for headphones in pairing mode",
    "Pairing", "hold the headphones' power or Bluetooth button until a light flashes; they appear under Found",
    "Passkey", "a number on both: Pair only if they match; a number to type: type it on the headphones",
    "Out of reach", "the audio plays on the MPC's outputs until they are back; they reconnect by themselves",
    "Q-Links", "Q-Link 1: the headphones' volume (kept in step with their own buttons where they can)",
    "-", "closes a question, then the page",
    NULL};
static const struct viewdef vw_bluetooth = {
    .help = btv_help,
    .name = "Bluetooth", .key = "Settings: Output", .pane = UI_OVERLAY,
    .draw = btv_draw, .touch = btv_touch, .wheel = btv_wheel, .press = btv_press, .back = btv_back,
    .enter = btv_enter, .leave = btv_leave, .tick = btv_tick, .qlinks = btv_qlinks, .qturn = btv_qturn,
};
