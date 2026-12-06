/* view_user.c: Q-Links (Q-Link Edit, Shift + Sample Edit), the user bank: 16 slots, each any parameter of any track,
 * four at a time on the Q-Links, in the upper pane. The slots live in the Set (the script's userq.py).
 * Q-Link Edit: a slot takes the parameter touched last (on the device page, in the Mixer, or clicked in Live; the
 * top row names it): with Assign on, touch a Q-Link or tap a slot (hardware: the wheel picks a slot, a press puts
 * it there); Erase or Clear empties the selected slot. With Assign off the slots are played: the Q-Links and a drag
 * turn them (touch = an automation gesture). Shift + Sample Edit opens the page with Assign on; Home opens it to play.
 * The Q-Link key: the next four slots (Shift: back). */

#define UQ_N 16
static struct {
    struct { int state, steps, at, ap; double v, neutral; uint32_t col; char track[48], dev[48], name[48], value[48]; } s[UQ_N];
    char touched[160];
    int sel, assign, qacc[4];   /* the selected slot; Assign on; detents of list parameters */
    int drag, drag_y, drag_acc, moved, down_y;
    int x0, y0, w, h;
    double stream_t;
} uq = {.drag = -1};
static int uq_bank(void) { return uq.sel / 4; }

static void uq_line(char *l) {   /* UQ <slot> ... / UQT <name> (tab separated) */
    char *f[13]; int n = 0;
    for (char *p = l; p && n < 13; ) { f[n++] = p; p = strchr(p, '\t'); if (p) *p++ = 0; }
    if (!strcmp(f[0], "UQT")) { if (n >= 2) snprintf(uq.touched, sizeof uq.touched, "%s", strcmp(f[1], "-") ? f[1] : ""); model_dirty = 1; return; }
    if (n < 11) return;
    int i = atoi(f[1]);
    if (i < 0 || i >= UQ_N) return;
    uq.s[i].state = atoi(f[2]); uq.s[i].v = fin(atof(f[3])); uq.s[i].neutral = fin(atof(f[4]));
    uq.s[i].col = (uint32_t)strtoul(f[5], NULL, 16) & 0xFFFFFF;
    snprintf(uq.s[i].track, sizeof uq.s[i].track, "%s", f[6]); snprintf(uq.s[i].dev, sizeof uq.s[i].dev, "%s", f[7]);
    snprintf(uq.s[i].name, sizeof uq.s[i].name, "%s", f[8]); snprintf(uq.s[i].value, sizeof uq.s[i].value, "%s", f[9]);
    uq.s[i].steps = atoi(f[10]);
    uq.s[i].at = uq.s[i].ap = -1;   /* the parameter as autom.c names it (track:pid) */
    if (n >= 12 && sscanf(f[11], "%d:%d", &uq.s[i].at, &uq.s[i].ap) != 2) uq.s[i].at = uq.s[i].ap = -1;
    model_dirty = 1;
}

static void uq_assign_to(int i) {
    if (!uq.touched[0]) { ui_flash("Touch a parameter first"); return; }
    live_cmd("uq_assign %d", i);
    uq.sel = i; uq.assign = 0; model_dirty = 1;
}
static void uq_clear(int i) { live_cmd("uq_clear %d", i); uq.s[i].state = 0; model_dirty = 1; }

/* ---- drawing: four columns, as the device page's (two Push columns each) ---- */
static int uq_colx(int c) { return uq.x0 + (int)((4 + 242 * c) * 4 / 3.0); }
static void uq_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    uq.x0 = x; uq.y0 = y; uq.w = w; uq.h = h;
    fill(x, y, w, h, PG_BG);
    /* the top row: what Assign would put in a slot */
    char top[200];
    if (uq.assign) snprintf(top, sizeof top, "Assign: %s", uq.touched[0] ? uq.touched : "-");
    else snprintf(top, sizeof top, "%s", uq.touched[0] ? uq.touched : "");
    text_fit(&font_light19, x + 18, y + 1 + (24 - font_light19.height) / 2, top, uq.assign ? UI_ACCENT : PG_LABEL, w - 36);
    fill(x + 14, y + 24, w - 28, 1, 0x4A4E4A);
    int b = uq_bank(), bottom = y + h - 6 < y + 186 ? y + h - 6 : y + 186;
    for (int c = 0; c < 4; c++) {
        int i = b * 4 + c, cx = uq_colx(c), tx = cx + 14, cw = (int)(242 * 4 / 3.0) - 26;
        int sel = i == uq.sel, lit = sel || (qlink_touched >> c & 1) || uq.drag == c;
        uint32_t col = uq.s[i].col ? pg_lift(uq.s[i].col) : TF_VALUE, vcol = lit ? 0xFFFFFF : col;
        char head[100];
        if (uq.s[i].state) snprintf(head, sizeof head, "%s / %s", uq.s[i].track, uq.s[i].dev); else snprintf(head, sizeof head, "Q-Link %d", i + 1);
        text_fit(&font_light19, tx, y + 33, head, PG_LABEL, cw);
        if (sel) fill(tx, y + 33 + font_light19.height + 3, cw < 80 ? cw : 80, 2, UI_ACCENT);
        if (uq.s[i].state == 0) { text(&font_light19, tx, y + 90, "Empty", PG_INACTIVE); continue; }
        text_fit(&font_book19, tx, y + 64, uq.s[i].name, uq.s[i].state == 2 ? PG_INACTIVE : 0xFFFFFF, cw);
        if (uq.s[i].state == 2) { text(&font_light19, tx, y + 104, "Missing", PG_INACTIVE); continue; }
        int r = 26;
        pg_dial(tx + r + 2, y + 128 + r / 2, r, uq.s[i].v, uq.s[i].neutral, vcol, 1);
        text_fit(&font_xlight37, tx + 2 * r + 18, y + 108, uq.s[i].value, vcol, cw - 2 * r - 20);
    }
    uint32_t fc = uq.assign ? 0xFFFFFF : UI_ACCENT;
    rframe(uq_colx(0) + 2, y + 33 - 7, x + w - 6 - (uq_colx(0) + 2), bottom - (y + 26), 6, 2, fc);
}

/* ---- input ---- */
static int uq_turn_steps(int i, int q, int d) {   /* lists: one choice per 3 detents; else fast turns are coarser */
    if (uq.s[i].steps) return detent_steps(&uq.qacc[q], d, 3);
    return abs(d) >= 3 ? d * 2 : d;
}
static void uq_qturn(int q, int d, int fine) {
    int i = uq_bank() * 4 + q;
    if (uq.s[i].state != 1) return;
    int s = uq_turn_steps(i, q, d);
    if (s) live_cmd("uq_turn %d %d %d", i, s, fine);
}
static void uq_qtouch(int q, int on) {
    int i = uq_bank() * 4 + q;
    if (on && uq.assign) { uq_assign_to(i); return; }   /* Q-Link Edit: touch a Q-Link */
    if (on) { uq.sel = i; uq.qacc[q] = 0; }
    if (uq.s[i].state == 1) live_cmd("uq_touch %d %d", i, on);
    model_dirty = 1;
}
static void uq_qlinks(struct uiql *q) {
    for (int c = 0; c < 4; c++) {
        int i = uq_bank() * 4 + c;
        if (!uq.s[i].state) continue;
        q[c].valid = 1; q[c].col = uq.s[i].col ? pg_lift(uq.s[i].col) : TF_VALUE; q[c].v = uq.s[i].v; q[c].neutral = uq.s[i].neutral;
        snprintf(q[c].name, sizeof q[c].name, "%s", uq.s[i].name);
        snprintf(q[c].value, sizeof q[c].value, "%s", uq.s[i].state == 2 ? "Missing" : uq.s[i].value);
        if (uq.s[i].state == 1 && uq.s[i].at >= 0) { q[c].aset = 1; q[c].at = uq.s[i].at; q[c].ap = uq.s[i].ap; }
    }
}
static void uq_bank_step(int d) { uq.sel = ((uq_bank() + d + 4) % 4) * 4 + uq.sel % 4; model_dirty = 1; }
static void uq_bank_text(char *b, size_t n) { snprintf(b, n, "Q-Links  %d-%d", uq_bank() * 4 + 1, uq_bank() * 4 + 4); }
static void uq_wheel(int d, int shift) { (void)shift; uq.sel = bnd(uq.sel + (d > 0 ? 1 : -1), 0, UQ_N - 1); model_dirty = 1; }
static void uq_press(void) { if (uq.assign || uq.touched[0]) uq_assign_to(uq.sel); }
static void uq_erase(void) { if (uq.s[uq.sel].state) uq_clear(uq.sel); }
static int uq_touch(int phase, int x, int y) {
    if (phase == 0) {
        uq.down_y = y; uq.moved = 0; uq.drag = -1;
        if (y < uq.y0 + 26) return 1;
        int c = bnd((int)((x - uq.x0) * 3.0 / 4 - 4) / 242, 0, 3), i = uq_bank() * 4 + c;
        uq.drag = c; uq.drag_y = y; uq.drag_acc = 0; uq.sel = i; model_dirty = 1;
        if (!uq.assign && uq.s[i].state == 1) live_cmd("uq_touch %d 1", i);
        return 1;
    }
    if (uq.drag < 0) return 1;
    int i = uq_bank() * 4 + uq.drag;
    if (phase == 1) {   /* up = more: 3 px a step (a list: 18 px a choice) */
        int per = uq.s[i].steps ? 18 : 3;
        uq.drag_acc += uq.drag_y - y; uq.drag_y = y;
        if (abs(y - uq.down_y) > 12) uq.moved = 1;
        int s = uq.drag_acc / per;
        if (s && uq.moved && !uq.assign && uq.s[i].state == 1) { live_cmd("uq_turn %d %d 0", i, s); uq.drag_acc -= s * per; }
        return 1;
    }
    if (!uq.assign && uq.s[i].state == 1) live_cmd("uq_touch %d 0", i);
    else if (uq.assign && !uq.moved) uq_assign_to(i);   /* Q-Link Edit: tap a slot */
    uq.drag = -1; model_dirty = 1;
    return 1;
}
enum { UQA_ASSIGN, UQA_CLEAR };
static int uq_actions(struct uiact *a, int max) {
    int n = 0;
    if (n < max) { a[n].id = UQA_ASSIGN; a[n].arg = 0; a[n].on = uq.assign; snprintf(a[n].label, sizeof a[n].label, "Assign"); n++; }
    if (n < max && uq.s[uq.sel].state) { a[n].id = UQA_CLEAR; a[n].arg = 0; a[n].on = 0; snprintf(a[n].label, sizeof a[n].label, "Clear %d", uq.sel + 1); n++; }
    return n;
}
static void uq_action(int id, int arg) {
    (void)arg;
    if (id == UQA_ASSIGN) uq.assign = !uq.assign;
    else if (id == UQA_CLEAR) uq_clear(uq.sel);
    model_dirty = 1;
}
static void uq_enter(void) { live_cmd("uq 1"); uq.stream_t = now_s(); }
static void uq_leave(void) { live_cmd("uq 0"); uq.assign = 0; }
static void uq_tick(double t) { if (t - uq.stream_t > 2.0) { live_cmd("uq 1"); uq.stream_t = t; } }   /* a restarted script */
static int uq_back(void) { if (uq.assign) { uq.assign = 0; return 1; } return 0; }   /* -: Assign off first */
static const char *const uq_help[] = {
    "=Q-Links: your own", "",
    "Assign", "lit: touch a parameter (device page, Mixer, Live), then touch a Q-Link or tap a slot; one at a time",
    "Shift + Sample Edit", "this page with Assign on (Q-Link Edit)",
    "Drag a slot", "turn it",
    "Wheel", "the slot (1-16)",
    "Wheel press", "the parameter touched last into the selected slot",
    "Q-Links", "the four slots in the frame (Shift: fine)",
    "Q-Link key", "slots 1-4, 5-8, 9-12, 13-16 (Shift: back)",
    "Erase", "empty the selected slot (also Clear)",
    "Erase + Q-Link", "the parameter to Live's default",
    "-", "Assign off, else back",
    "Kept", "in the Set: saved with it",
    NULL};
static const struct viewdef vw_user = {
    .help = uq_help,
    .name = "Q-Links", .key = "Shift + Sample Edit", .pane = UI_UPPER,
    .draw = uq_draw, .touch = uq_touch, .wheel = uq_wheel, .press = uq_press,
    .actions = uq_actions, .action = uq_action,
    .qlinks = uq_qlinks, .qturn = uq_qturn, .qtouch = uq_qtouch, .bank = uq_bank_step, .bank_text = uq_bank_text,
    .enter = uq_enter, .leave = uq_leave, .tick = uq_tick, .back = uq_back, .erase = uq_erase,
};
