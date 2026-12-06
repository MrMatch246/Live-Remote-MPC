/* dialog.c: the G lines (live/LiveRemote/globalpage.py: Live's scales, versions, dialogs) and the sheet: Live's dialogs over
 * everything. Included by lrmpc.c before the other pages, which read gpage.
 *
 * Two cases, both a modal sheet the frame (ui.c) draws last and gives every input to:
 *   - a dialog the script can see (GD / GB): Live's message and Live's buttons; touch a button, or the wheel walks
 *     them (the safe one first: Cancel where there is one) and a press answers.
 *   - Live stopped answering while the Mac helper still says hello and Live's process runs: a modal dialog in Live
 *     the script cannot see stops its loop, so neither its message nor its buttons can reach the MPC. The sheet says
 *     Live is waiting on the Mac; Hide puts it away until Live answers again. Live quit: no sheet, only the
 *     connection chip.
 * Also the shared sheet drawing (the Exit confirmation on Home uses it). */

static struct {
    char scales[64][28]; int nscales;               /* GS: Live's scales, in Live's order */
    char script_ver[48], live_ver[16];              /* GV: the script's version (the installer's, or a checksum), Live's */
} gpage = {{{0}}, 0, "", ""};
static struct {
    int n, sel, sel_set; char msg[600], labels[4][24];   /* sel_set: the wheel's button is decided (default or chosen) */
    double t, pressed_t;    /* last GD with a dialog; when the MPC answered it */
    int wait_hidden;        /* the "Live is not answering" sheet put away until Live answers again */
} dlg;
static double helper_last;   /* the Mac helper's last hello (lrmpc.c rx_state) */
static int helper_live = 1;  /* the helper's word: a Live process runs on the Mac (no: Live quit, nothing is waiting) */

static void g3_line(char *l) {   /* G?: globalpage.py */
    int f = 0;
    switch (l[1]) {
    case 'S': {
        if (l[2] != ' ') break;
        char *s = l + 3; int n = 0;
        while (*s && n < 64) {
            char *bar = strchr(s, '|'); if (bar) *bar = 0;
            snprintf(gpage.scales[n++], sizeof gpage.scales[0], "%s", s);
            if (!bar) break;
            s = bar + 1;
        }
        gpage.nscales = n;
        break;
    }
    case 'V': sscanf(l + 2, " %47s %15s", gpage.script_ver, gpage.live_ver); break;
    case 'W': {   /* GW: the answer to Save (Shift + Browse) */
        char b[96];
        if (!strncmp(l + 2, " saved ", 7)) snprintf(b, sizeof b, "Saved: %.80s", l + 9);
        else if (!strcmp(l + 2, " untitled")) snprintf(b, sizeof b, "Not saved: the Set has no file yet");
        else snprintf(b, sizeof b, "Not saved");
        toast(b);
        break;
    }
    case 'D': {
        int n = 0;
        if (sscanf(l + 2, " %d %n", &n, &f) < 1) break;
        n = bnd(n, 0, 4);
        if (!n) { if (dlg.n) model_dirty = 1; dlg.n = 0; break; }
        char m[600]; int k = 0;
        for (const char *s = l + 2 + f; *s && k < (int)sizeof m - 1; s++) {   /* "\n" back to a line break */
            if (s[0] == '\\' && s[1] == 'n') { m[k++] = '\n'; s++; } else m[k++] = *s;
        }
        m[k] = 0;
        if (n != dlg.n || strcmp(m, dlg.msg)) {   /* a new dialog: nothing chosen yet */
            snprintf(dlg.msg, sizeof dlg.msg, "%s", m); dlg.n = n; dlg.pressed_t = 0;
            dlg.sel = 0; dlg.sel_set = 0;
            for (int i = 0; i < 4; i++) snprintf(dlg.labels[i], sizeof dlg.labels[i], "%s", i == n - 1 && n > 1 ? "Cancel" : i ? "" : "OK");
            model_dirty = 1;
        }
        dlg.t = now_s();
        break;
    }
    case 'B': {
        if (l[2] != ' ') break;
        char *s = l + 3;
        for (int i = 0; i < 4 && s; i++) {
            char *bar = strchr(s, '|'); if (bar) *bar = 0;
            if (strcmp(dlg.labels[i], s)) { snprintf(dlg.labels[i], sizeof dlg.labels[i], "%s", s); model_dirty = 1; }
            s = bar ? bar + 1 : NULL;
        }
        if (!dlg.sel_set) {   /* the safe answer first */
            dlg.sel = 0;
            for (int i = 0; i < dlg.n; i++) if (!strcmp(dlg.labels[i], "Cancel")) dlg.sel = i;
            dlg.sel_set = 1;
        }
        break;
    }
    }
}

/* ---- which sheet ---- */
enum { DLG_NONE, DLG_LIVE, DLG_WAIT };
static int dlg_kind(void) {
    double t = now_s();
    if (!song_stale()) dlg.wait_hidden = 0;
    if (dlg.n && !song_stale() && t - dlg.t < 2.5 && !(dlg.pressed_t && t - dlg.pressed_t < 1.0)) return DLG_LIVE;
    if (have_structure && song_stale() && helper_last > 0 && t - helper_last < 3 && helper_live && !dlg.wait_hidden) return DLG_WAIT;
    return DLG_NONE;
}
static int dlg_open(void) { return dlg_kind() != DLG_NONE; }

/* ---- the sheet (shared) ---- */
#define SH_W 760
#define SH_BTN_H 52
static struct { int x, y, w, h; } sheet_btn[4];
static int sheet_nbtn;
static int sheet_wrap(const struct font *f, const char *s, char lines[][160], int max, int w) {   /* word wrap */
    int n = 0; char cur[160] = "";
    while (*s && n < max) {
        if (*s == '\n') { snprintf(lines[n++], 160, "%s", cur); cur[0] = 0; s++; continue; }
        const char *e = s; while (*e && *e != ' ' && *e != '\n') e++;
        char word[160]; snprintf(word, sizeof word, "%.*s", (int)(e - s), s);
        char t[320]; snprintf(t, sizeof t, "%s%s%s", cur, cur[0] ? " " : "", word);
        if (cur[0] && text_width(f, t) > w) { snprintf(lines[n++], 160, "%s", cur); snprintf(cur, sizeof cur, "%s", word); }
        else snprintf(cur, sizeof cur, "%.159s", t);
        s = *e == ' ' ? e + 1 : e;
    }
    if (cur[0] && n < max) snprintf(lines[n++], 160, "%s", cur);
    return n;
}
/* everything dimmed, a panel in the middle: title, text, buttons (sel: the wheel's; danger: that one is red) */
static void sheet_panel(const char *title, const char *body, char labels[][24], int n, int sel, int danger);
static void sheet_draw(const char *title, const char *body, char labels[][24], int n, int sel, int danger) {
    int k0 = clx0, k1 = cly0, k2 = clx1, k3 = cly1;   /* over the whole screen whatever a view clipped to */
    clip_reset();
    for (int y = cly0; y < cly1; y++) for (int x = clx0; x < clx1; x++) canvas[y][x] = blend(canvas[y][x], 0x000000, 170);
    mark(0, 0, SW, SH);
    sheet_panel(title, body, labels, n, sel, danger);
    clx0 = k0; cly0 = k1; clx1 = k2; cly1 = k3;
}
static void sheet_panel(const char *title, const char *body, char labels[][24], int n, int sel, int danger) {
    char lines[8][160]; int nl = body && body[0] ? sheet_wrap(&font_light19, body, lines, 8, SH_W - 64) : 0;
    int h = 32 + font_xlight37.height + 16 + nl * 28 + (nl ? 28 : 8) + SH_BTN_H + 28;
    int x = (SW - SH_W) / 2, y = (SH - h) / 2;
    rbox(x, y, SH_W, h, 10, 0x262626);
    rframe(x, y, SH_W, h, 10, 1, 0x3A3C3A);
    int ty = y + 28;
    text_fit(&font_xlight37, x + 32, ty, title, 0xFFFFFF, SH_W - 64); ty += font_xlight37.height + 16;
    for (int i = 0; i < nl; i++, ty += 28) text_fit(&font_light19, x + 32, ty, lines[i], 0xC8C8C8, SH_W - 64);
    int by = y + h - 28 - SH_BTN_H, gap = 12, bw = (SH_W - 64 - gap * (n - 1)) / (n ? n : 1);
    if (n == 1) { bw = 200; }
    int bx = n == 1 ? x + SH_W - 32 - bw : x + 32;
    sheet_nbtn = n;
    for (int i = 0; i < n; i++, bx += bw + gap) {
        uint32_t fg = i == danger ? 0xFF6B60 : 0xFFFFFF;
        rbox(bx, by, bw, SH_BTN_H, 6, i == sel ? 0x3A3C3A : 0x2E2E2E);
        if (i == sel) rframe(bx - 3, by - 3, bw + 6, SH_BTN_H + 6, 8, 2, 0xC8A040);
        int tw = text_width(&font_book19, labels[i]);
        text_fit(&font_book19, bx + (tw < bw - 16 ? (bw - tw) / 2 : 8), by + (SH_BTN_H - font_book19.height) / 2, labels[i], fg, bw - 16);
        sheet_btn[i].x = bx; sheet_btn[i].y = by; sheet_btn[i].w = bw; sheet_btn[i].h = SH_BTN_H;
    }
}
static int sheet_hit(int x, int y) {
    for (int i = 0; i < sheet_nbtn; i++)
        if (x >= sheet_btn[i].x - 6 && x < sheet_btn[i].x + sheet_btn[i].w + 6 && y >= sheet_btn[i].y - 8 && y < sheet_btn[i].y + sheet_btn[i].h + 8) return i;
    return -1;
}

/* ---- the dialog view: the frame gives it every input while it is open ---- */
static void dlg_answer(int i) {
    if (dlg_kind() == DLG_WAIT) { dlg.wait_hidden = 1; model_dirty = 1; return; }
    if (i < 0 || i >= dlg.n) return;
    live_cmd("dialog %d", i);
    dlg.pressed_t = now_s(); model_dirty = 1;
}
static void dlg_draw(int x, int y, int w, int h, int focused) {
    (void)x; (void)y; (void)w; (void)h; (void)focused;
    if (dlg_kind() == DLG_WAIT) {
        char l[1][24] = {"Hide"};
        sheet_draw("Live is not answering", "", l, 1, 0, -1);
        return;
    }
    char first[160]; const char *body = "";
    const char *nl = strchr(dlg.msg, '\n');   /* Live's first line is the question, the rest its detail */
    if (nl && nl - dlg.msg < (int)sizeof first) { snprintf(first, sizeof first, "%.*s", (int)(nl - dlg.msg), dlg.msg); body = nl + 1; while (*body == '\n') body++; }
    else if (text_width(&font_xlight37, dlg.msg) <= SH_W - 64) snprintf(first, sizeof first, "%s", dlg.msg);
    else { snprintf(first, sizeof first, "Live"); body = dlg.msg; }
    sheet_draw(first, body, dlg.labels, dlg.n, dlg.sel, -1);
}
static int dlg_down = -1;
static int dlg_touch(int phase, int x, int y) {
    int b = sheet_hit(x, y);
    if (phase == 0) { dlg_down = b; if (b >= 0) { dlg.sel = b; dlg.sel_set = 1; } model_dirty = 1; return 1; }
    if (phase == 2) { if (b >= 0 && b == dlg_down) dlg_answer(b); dlg_down = -1; }
    return 1;
}
static void dlg_wheel(int d, int shift) {
    (void)shift;
    if (dlg_kind() == DLG_LIVE && dlg.n) { dlg.sel = bnd(dlg.sel + (d > 0 ? 1 : -1), 0, dlg.n - 1); dlg.sel_set = 1; model_dirty = 1; }
}
static void dlg_press(void) { dlg_answer(dlg_kind() == DLG_WAIT ? 0 : dlg.sel); }
static int dlg_back(void) { return 1; }   /* -: Live's question stays until it is answered */

static const struct viewdef vw_dialog = {
    .name = "Live", .key = "", .pane = UI_OVERLAY,
    .draw = dlg_draw, .touch = dlg_touch, .wheel = dlg_wheel, .press = dlg_press, .back = dlg_back,
};
