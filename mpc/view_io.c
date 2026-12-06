/* view_io.c: Track I/O (Shift + Track Mix, red label Pad Mix) in the upper pane: where the selected track's audio
 * comes from and goes to, as Live's I/O section: input type and channel, monitoring, output type and
 * channel, arm. Data: views.c's io (IO / IT / IC / OT / OC lines of the selected track); set with io / monitor / arm.
 *
 * Five fields in two halves (Input | Output) and Monitor below the input. A field's choices open as tiles: over the
 * page in Compact, below the fields in Large and Full (there the focused field's choices are always in view).
 * Hardware: wheel = field, wheel press = into its choices (wheel = choice, press = take it, - = out); Q-Links =
 * input type, input channel, output type, output channel (a step per few detents, taken at once); the action row
 * has Monitor In / Auto / Off and Arm. Touch: tap a field (Compact: opens its choices), tap a choice, drag the
 * choices to scroll, tap a Monitor segment or Arm. */

#define IO_FIELDS 5                  /* input type, input channel, output type, output channel, monitor */
#define IO_MON 4
#define IO_FIELD_Y 40
#define IO_FIELD_H 64
#define IO_ROW2_Y 116
#define IO_ROW2_H 44
#define IO_LIST_Y 176                /* the choices below the fields (Large, Full) */
#define IO_TILE_H 46
#define IO_COLS 4
static const char *const io_names[IO_FIELDS] = {"Input Type", "Input Channel", "Output Type", "Output Channel", "Monitor"};
static const char *const io_tags[4] = {"it", "ic", "ot", "oc"};
static const char *const io_mon[3] = {"In", "Auto", "Off"};
static int io_field, io_open, io_cursor, io_scroll, io_y = 52, io_h = 213, io_qacc[4];   /* io_y, io_h: the pane */

static int io_valid(void) { return io.track >= 0 && io.track == tp.sel && io.track < song.nt; }
static int io_count(int k) { return !io_valid() ? 0 : k == IO_MON ? (io.mon >= 0 ? 3 : 0) : io.f[k].n; }
static int io_cur(int k) { return k == IO_MON ? io.mon : io.f[k].cur; }
static const char *io_choice(int k, int i) { return k == IO_MON ? io_mon[i] : io.f[k].name[i]; }
static int io_editable(int k) { return io_count(k) > 1; }
static int io_inline(void) { return io_h >= IO_LIST_Y + IO_TILE_H * 2; }   /* Large, Full: the choices below the fields */
static int io_list_top(void) { return io_inline() ? IO_LIST_Y + 34 : 44; }   /* relative to the pane */
static int io_list_rows(void) { int r = (io_h - io_list_top() - 6) / IO_TILE_H; return r < 1 ? 1 : r; }

static void io_set(int k, int i) {
    if (!io_valid() || i < 0 || i >= io_count(k) || i == io_cur(k)) return;
    if (k == IO_MON) { io.mon = i; live_cmd("monitor %d %d", io.track, i); }
    else { io.f[k].cur = i; live_cmd("io %d %s %d", io.track, io_tags[k], i); }
    model_dirty = 1;
}
static void io_scroll_to(int i) {   /* keep the choice i in view */
    int row = i / IO_COLS, rows = io_list_rows();
    if (row < io_scroll) io_scroll = row;
    if (row >= io_scroll + rows) io_scroll = row - rows + 1;
    int max = (io_count(io_field) + IO_COLS - 1) / IO_COLS - rows;
    if (io_scroll > max) io_scroll = max;
    if (io_scroll < 0) io_scroll = 0;
}
static void io_focus(int k) {
    io_field = k; io_cursor = io_cur(k) < 0 ? 0 : io_cur(k); io_scroll = 0; io_scroll_to(io_cursor);
    model_dirty = 1;
}
static void io_open_field(int k) {
    if (!io_editable(k)) return;
    io_focus(k); io_open = 1;
}

/* ---- drawing ---- */
static void io_field_rect(int k, int *x, int *y, int *w, int *h) {
    if (k == IO_MON) { *x = 8; *y = IO_ROW2_Y; *w = 624; *h = IO_ROW2_H; return; }
    *x = 8 + k * 316 + (k >= 2 ? 8 : 0); *y = IO_FIELD_Y; *w = 304; *h = IO_FIELD_H;
}
static void io_arm_rect(int *x, int *y, int *w, int *h) { *x = 656; *y = IO_ROW2_Y; *w = 120; *h = IO_ROW2_H; }
static void io_chevron(int x, int y, uint32_t c) { line_aa(x - 6, y - 3, x, y + 3, c); line_aa(x, y + 3, x + 6, y - 3, c); }
static void io_draw_choices(int x0, int y0, int top) {   /* the focused field's choices as tiles from pane row top */
    int k = io_field, n = io_count(k), cur = io_cur(k), rows = io_list_rows(), tw = (SW - 16) / IO_COLS;
    uint32_t tc = pg_lift(song.t[io.track].color);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < IO_COLS; c++) {
            int i = (io_scroll + r) * IO_COLS + c;
            if (i >= n) break;
            int x = x0 + 8 + c * tw, y = y0 + top + r * IO_TILE_H, on = i == cur;
            rbox(x + 3, y + 3, tw - 6, IO_TILE_H - 6, 6, on ? 0x3A3C3A : 0x262826);
            if (on) fill(x + 3, y + 8, 4, IO_TILE_H - 16, tc);
            if (io_open && i == io_cursor) rframe(x + 1, y + 1, tw - 2, IO_TILE_H - 2, 8, 2, MX_GOLD);
            text_fit(&font_light19, x + 16, y + (IO_TILE_H - font_light19.height) / 2, io_choice(k, i), on ? 0xFFFFFF : 0xD0D2D0, tw - 30);
        }
    int total = (n + IO_COLS - 1) / IO_COLS;
    if (total > rows) {   /* where the window is in the list */
        int th = rows * IO_TILE_H, bh = th * rows / total, by = th * io_scroll / total;
        fill(x0 + SW - 5, y0 + top + by, 3, bh, 0x5A5C5A);
    }
}
static void io_draw(int x0, int y0, int w, int h, int focused) {
    (void)w; (void)focused;
    io_y = y0; io_h = h;
    fill(x0, y0, SW, h, PG_BG);
    if (!io_valid()) return;
    uint32_t tc = pg_lift(song.t[io.track].color);
    if (io_open && !io_inline() && io_field != IO_MON) {   /* Compact: the choices over the page (Monitor's are its segments) */
        text(&font_light19, x0 + 16, y0 + 10, io_names[io_field], PG_LABEL);
        int cw = 44, cx = x0 + SW - cw - 8;
        rframe(cx, y0 + 6, cw, 30, 5, 1, MX_OFF);   /* close: the touch twin of - */
        line_aa(cx + 15, y0 + 14, cx + 29, y0 + 28, MX_TEXT); line_aa(cx + 29, y0 + 14, cx + 15, y0 + 28, MX_TEXT);
        io_draw_choices(x0, y0, io_list_top());
        return;
    }
    text(&font_light19, x0 + 16, y0 + 10, "Input", PG_LABEL);
    text(&font_light19, x0 + 664, y0 + 10, "Output", PG_LABEL);
    for (int k = 0; k < 4; k++) {
        int x, y, fw, fh; io_field_rect(k, &x, &y, &fw, &fh);
        int n = io_count(k), c = io_cur(k), ed = io_editable(k);
        rbox(x0 + x, y0 + y, fw, fh, 6, n ? 0x262826 : 0x222222);
        if (k == io_field) rframe(x0 + x - 2, y0 + y - 2, fw + 4, fh + 4, 8, 2, io_open ? MX_GOLD : 0x6A6C6A);
        text(&font_light19, x0 + x + 14, y0 + y + 6, k % 2 ? "Channel" : "Type", PG_LABEL);
        text_fit(&font_book19, x0 + x + 14, y0 + y + 32, n && c >= 0 && c < n ? io.f[k].name[c] : "-", n ? 0xFFFFFF : PG_INACTIVE, fw - 52);
        if (ed) io_chevron(x0 + x + fw - 22, y0 + y + fh / 2, PG_LABEL);
    }
    if (io.mon >= 0) {   /* Monitor: In / Auto / Off */
        int x, y, fw, fh; io_field_rect(IO_MON, &x, &y, &fw, &fh);
        if (io_field == IO_MON) rframe(x0 + x - 2, y0 + y - 2, fw + 4, fh + 4, 8, 2, io_open ? MX_GOLD : 0x6A6C6A);
        text(&font_light19, x0 + x + 8, y0 + y + (fh - font_light19.height) / 2, "Monitor", PG_LABEL);
        for (int m = 0; m < 3; m++) {
            int sx = x0 + x + 120 + m * 168, on = io.mon == m;
            if (on) rbox(sx, y0 + y + 4, 160, fh - 8, 5, tc); else rframe(sx, y0 + y + 4, 160, fh - 8, 5, 1, MX_OFF);
            if (io_open && io_field == IO_MON && m == io_cursor) rframe(sx - 3, y0 + y + 1, 166, fh - 2, 7, 2, MX_GOLD);
            text(&font_light19, sx + (160 - text_width(&font_light19, io_mon[m])) / 2, y0 + y + (fh - font_light19.height) / 2, io_mon[m], on ? PG_BG : PG_LABEL);
        }
    }
    if (io.arm >= 0) {
        int x, y, aw, ah; io_arm_rect(&x, &y, &aw, &ah);
        if (io.arm) rbox(x0 + x, y0 + y + 4, aw, ah - 8, 5, MX_REC); else rframe(x0 + x, y0 + y + 4, aw, ah - 8, 5, 1, MX_OFF);
        circle(x0 + x + 26, y0 + y + ah / 2, 6, io.arm ? PG_BG : PG_LABEL, 0);
        text(&font_light19, x0 + x + 44, y0 + y + (ah - font_light19.height) / 2, "Arm", io.arm ? PG_BG : PG_LABEL);
    }
    if (io_inline() && io_field != IO_MON && io_count(io_field)) {   /* Large, Full: the focused field's choices */
        fill(x0 + 8, y0 + IO_LIST_Y, SW - 16, 1, 0x333333);
        text(&font_light19, x0 + 16, y0 + IO_LIST_Y + 6, io_names[io_field], PG_LABEL);
        io_draw_choices(x0, y0, io_list_top());
    }
}

/* ---- input ---- */
static struct { int on, x0, y0, scroll0, moved; } io_t;
static int io_tile_at(int x, int ry) {   /* the choice under a point (pane row ry), -1 none */
    int top = io_list_top(), tw = (SW - 16) / IO_COLS;
    if (ry < top || ry >= top + io_list_rows() * IO_TILE_H || x < 8 || x >= 8 + IO_COLS * tw) return -1;
    int i = (io_scroll + (ry - top) / IO_TILE_H) * IO_COLS + (x - 8) / tw;
    return i < io_count(io_field) ? i : -1;
}
static int io_touch(int phase, int x, int y) {
    int ry = y - io_y;
    if (phase == 0) { io_t = (typeof(io_t)){1, x, y, io_scroll, 0}; return io_valid(); }
    if (!io_t.on) return 0;
    if (phase == 1) {   /* a vertical drag on the choices scrolls them, a row at a time */
        if (abs(y - io_t.y0) > 12 || abs(x - io_t.x0) > 12) io_t.moved = 1;
        if (io_t.moved && (io_open || io_inline()) && io_t.y0 - io_y >= io_list_top()) {
            int total = (io_count(io_field) + IO_COLS - 1) / IO_COLS, max = total - io_list_rows();
            io_scroll = bnd(io_t.scroll0 + (io_t.y0 - y) / IO_TILE_H, 0, max < 0 ? 0 : max);
        }
        return 1;
    }
    io_t.on = 0;
    if (io_t.moved || !io_valid()) return 1;
    if (io_open && !io_inline() && io_field != IO_MON) {   /* Compact: the choices are the page */
        if (ry < 40) { if (x >= SW - 60) io_open = 0; return 1; }
        int i = io_tile_at(x, ry);
        if (i >= 0) { io_set(io_field, i); io_open = 0; }
        return 1;
    }
    for (int k = 0; k < 4; k++) {
        int fx, fy, fw, fh; io_field_rect(k, &fx, &fy, &fw, &fh);
        if (x >= fx && x < fx + fw && ry >= fy && ry < fy + fh) {
            if (io_inline()) { io_focus(k); io_open = 0; } else io_open_field(k);
            return 1;
        }
    }
    if (io.mon >= 0 && ry >= IO_ROW2_Y && ry < IO_ROW2_Y + IO_ROW2_H && x >= 128 && x < 128 + 3 * 168) {
        io_set(IO_MON, (x - 128) / 168); io_open = 0; return 1;
    }
    int ax, ay, aw, ah; io_arm_rect(&ax, &ay, &aw, &ah);
    if (io.arm >= 0 && x >= ax && x < ax + aw && ry >= ay && ry < ay + ah) { io.arm = !io.arm; live_cmd("arm %d %d", io.track, io.arm); return 1; }
    if (io_inline() && io_field != IO_MON) {
        int i = io_tile_at(x, ry);
        if (i >= 0) { io_set(io_field, i); io_cursor = i; io_open = 0; }
    }
    return 1;
}
static void io_wheel(int d, int shift) {
    if (!io_valid()) return;
    if (io_open) {
        io_cursor = bnd(io_cursor + d * (shift ? IO_COLS : 1), 0, io_count(io_field) - 1);
        io_scroll_to(io_cursor);
    } else {   /* the next field that can be changed */
        int k = io_field;
        for (int step = 0; step < IO_FIELDS; step++) {
            k += d > 0 ? 1 : -1;
            if (k < 0 || k >= IO_FIELDS) return;
            if (io_editable(k)) { io_focus(k); return; }
        }
    }
    model_dirty = 1;
}
static void io_press(void) {
    if (!io_valid()) return;
    if (io_open) { io_set(io_field, io_cursor); io_open = 0; }
    else io_open_field(io_field);
    model_dirty = 1;
}
static int io_back(void) { if (io_open) { io_open = 0; return 1; } return 0; }

static void io_qlinks(struct uiql *q) {
    if (!io_valid()) return;
    for (int k = 0; k < 4; k++) {
        int n = io_count(k), c = io_cur(k);
        if (!n) continue;
        q[k].valid = 1; q[k].col = pg_lift(song.t[io.track].color);
        snprintf(q[k].name, sizeof q[k].name, "%s", io_names[k]);
        snprintf(q[k].value, sizeof q[k].value, "%s", c >= 0 && c < n ? io.f[k].name[c] : "-");
        q[k].v = n > 1 && c >= 0 ? (double)c / (n - 1) : 0;
    }
}
static void io_qturn(int q, int d, int fine) {   /* a choice per 4 units (Shift: 8), taken at once */
    if (!io_editable(q)) return;
    int per = fine ? 8 : 4;
    int steps = detent_steps(&io_qacc[q], d, per);
    if (!steps) return;
    int c = io_cur(q) < 0 ? 0 : io_cur(q);
    io_set(q, bnd(c + steps, 0, io_count(q) - 1));
    if (q == io_field) { io_cursor = io_cur(q); io_scroll_to(io_cursor); }
}
static void io_qtouch(int q, int on) { if (q >= 0 && q < 4 && !on) io_qacc[q] = 0; }

enum { IOA_MON, IOA_ARM };
static int io_actions(struct uiact *a, int max) {
    int n = 0;
    if (!io_valid()) return 0;
    for (int m = 0; io.mon >= 0 && m < 3 && n < max; m++, n++) {
        a[n].id = IOA_MON; a[n].arg = m; a[n].on = io.mon == m;
        snprintf(a[n].label, sizeof a[n].label, "Monitor %s", io_mon[m]);
    }
    if (io.arm >= 0 && n < max) { a[n].id = IOA_ARM; a[n].arg = 0; a[n].on = io.arm > 0; snprintf(a[n].label, sizeof a[n].label, "Arm"); n++; }
    return n;
}
static void io_action(int id, int arg) {
    if (!io_valid()) return;
    if (id == IOA_MON) io_set(IO_MON, arg);
    else if (id == IOA_ARM) { io.arm = !io.arm; live_cmd("arm %d %d", io.track, io.arm); }
}
static void io_enter(void) { io_open = 0; if (!io_editable(io_field)) io_field = 0; }

static const char *const io_help[] = {
    "=Track I/O", "",
    "#On the screen", "",
    "Tap a field", "its choices (Compact: over the page, X closes; Large, Full: below it); tap one to take it",
    "Drag the choices", "scroll them",
    "Tap Monitor, Arm", "Live's monitoring; the track's arm",
    "#Wheel and keys", "",
    "Wheel", "the field: input type, channel, output type, channel, monitor (those with a choice)",
    "Shift + wheel", "in the choices: by a row",
    "Wheel press", "the field's choices; again: take the one marked",
    "-", "close the choices, else back",
    "#Q-Links", "",
    "Q-Links", "Input Type, Input Channel, Output Type, Output Channel, a choice per turn",
    "#Action row", "",
    "Monitor In, Auto, Off", "Live's monitoring of the track",
    "Arm", "the track's arm (tracks that have one)",
    NULL};
static const struct viewdef vw_io = {
    .help = io_help,
    .name = "Track I/O", .key = "Pad Mix", .pane = UI_UPPER,
    .draw = io_draw, .touch = io_touch, .wheel = io_wheel, .press = io_press, .back = io_back,
    .actions = io_actions, .action = io_action,
    .qlinks = io_qlinks, .qturn = io_qturn, .qtouch = io_qtouch, .enter = io_enter,
};

/* the Track Mix key (ui.c's key table): Mixer; Shift (Pad Mix): Track I/O */
static void k_mixer(void) { ui_go(&vw_mixer); }
static void k_io(void) { ui_go(&vw_io); }
