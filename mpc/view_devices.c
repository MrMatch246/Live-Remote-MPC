/* view_devices.c: Devices (Program Edit), the device page in the upper pane: Push 3's page (devview.c) with Live's
 * graphics (devvis.c). Q-Links: the 4 columns in the gold frame; the Q-Link key moves the frame to the other half,
 * then to the next of Ableton's banks. Action row: the banks, the device's options (Push's upper buttons), Presets (a
 * plug-in's own preset library, view_browser.c), Panel, On, Move. */

/* ---- drawing less (the MPC's CPU): the page's damage ----
 * What the page showed when it was last drawn whole or last asked: the frame (the pane, the layout, the device's
 * colour, the Q-Links' half, the graphic's rectangle, a Max panel), the device list, the track list, each of the 8
 * parameters (name, value, dial or list, touched, automated) and the graphic's inputs (every parameter of the device,
 * the bank, the device's state, Simpler's sample, the tempo). A changed frame is the whole pane; otherwise each part
 * that changed is its own rectangle (a parameter: its name, value and dial; the graphic: its rectangle; Live's image
 * alone goes its own way, ui_draw_visual). The region redraw then presents only the pixels that changed. */
static uint32_t dv_fnv(uint32_t h, const void *p, size_t n) {   /* FNV-1a over 32-bit words (some 100 kB per ask) */
    const uint8_t *b = p; size_t i = 0;
    for (; i + 4 <= n; i += 4) { uint32_t w; memcpy(&w, b + i, 4); h = (h ^ w) * 16777619u; }
    for (; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
static void dv_slot_rect(int c, int *r) {   /* what pg_draw_param draws for column c, from the layout */
    const struct pg_slot *s = &pgl.s[c];
    int bottom;
    if (s->style == PG_SMALL) bottom = s->vy + font_light19.height + 2;
    else {
        bottom = s->vy + PG_VALUE_H + 2;
        int d = s->dcy + s->dr + 7, l = s->ey + s->erows * PG_ENTRY_H + 4;
        if (d > bottom) bottom = d;
        if (l > bottom) bottom = l;
    }
    r[0] = s->x - 2; r[1] = s->ly - 4; r[2] = s->x + s->w + 2; r[3] = bottom;
}
struct dv_look { uint32_t frame, chain, tracks, vis, slot[PG_COLS]; int slot_r[PG_COLS][4], vis_r[4], have_vis; };
static struct dv_look dv_seen; static int dv_seen_ok;
static void dv_look_now(struct dv_look *k) {
    memset(k, 0, sizeof *k);
    if (pg_have) pg_layout();
    uint32_t dcol = pg_device_color();
    int any = 0;
    for (int c = 0; c < PG_COLS; c++) any |= xpar[c].valid && xpar[c].name[0];
    k->have_vis = pg_have && !mp_ready() && pg_graph_rect(&k->vis_r[0], &k->vis_r[1], &k->vis_r[2], &k->vis_r[3]);
    {
        struct { int x, y, w, h, have, mp, mpoff, qbank, any, vis, gr[4]; uint32_t dcol; } f;
        memset(&f, 0, sizeof f);
        f.x = dvx0; f.y = dvy0; f.w = dvw; f.h = dvh; f.have = pg_have; f.mp = mp_ready(); f.mpoff = mp.off; f.qbank = qbank;
        f.any = any; f.vis = k->have_vis; memcpy(f.gr, k->vis_r, sizeof f.gr); f.dcol = dcol;
        k->frame = dv_fnv(dv_fnv(2166136261u, &f, sizeof f), &pgl, sizeof pgl);
    }
    uint32_t h = dv_fnv(2166136261u, &xnlist, sizeof xnlist);
    h = dv_fnv(h, xlist, sizeof xlist[0] * (size_t)(xnlist < PG_COLS ? xnlist : PG_COLS));
    h = dv_fnv(h, xsel, sizeof xsel);
    k->chain = dv_fnv(h, &dcol, sizeof dcol);
    int ids[PG_COLS], n = pg_track_window(ids);
    h = dv_fnv(2166136261u, &tp.sel, sizeof tp.sel);
    for (int i = 0; i < n; i++) {
        const struct m_track *t = &song.t[ids[i]];
        int a[3] = {ids[i], t->kind, (int)t->color}; h = dv_fnv(h, a, sizeof a); h = dv_fnv(h, t->name, strlen(t->name));
    }
    k->tracks = h;
    for (int c = 0; c < PG_COLS; c++) {
        int touched = c == pg_touch_col || (pg_qlink_touch && c >= qbank * 4 && c < qbank * 4 + 4 && (pg_qlink_touch >> (c - qbank * 4) & 1));
        int a[3] = {touched, xdev.active, (int)dcol};
        h = dv_fnv(dv_fnv(2166136261u, &xpar[c], sizeof xpar[c]), a, sizeof a);
        k->slot[c] = dv_fnv(h, &pgl.s[c], sizeof pgl.s[c]);
        if (pg_have) dv_slot_rect(c, k->slot_r[c]);
    }
    if (k->have_vis) {   /* everything a graphic reads */
        h = dv_fnv(2166136261u, (const void *)&xnall, sizeof xnall);
        h = dv_fnv(h, xall, sizeof xall[0] * (size_t)xnall);
        h = dv_fnv(h, xpar, sizeof xpar);
        h = dv_fnv(h, &xbank, sizeof xbank);
        h = dv_fnv(h, xstate, sizeof xstate[0] * (size_t)nxstate);
        h = dv_fnv(h, &xwave, sizeof xwave);
        h = dv_fnv(h, &xdev, sizeof xdev);
        h = dv_fnv(h, xvis_channel, sizeof xvis_channel);
        h = dv_fnv(h, xshrink, sizeof xshrink);
        vis_fn fn = vis_find(); h = dv_fnv(h, &fn, sizeof fn);
        const struct m_wave *wv = xwave.valid ? wave_find(xwave.fid) : NULL;
        uint32_t w[2] = {wv ? wv->n : 0, wv ? wv->missing : 0}; h = dv_fnv(h, w, sizeof w);
        struct { double tempo; int cur, lw, lh; uint32_t dcol; } o = {tp.tempo, limg_current(), limg.w, limg.h, dcol};
        k->vis = dv_fnv(h, &o, sizeof o);
    }
}
static void dv_snapshot(void) { dv_look_now(&dv_seen); dv_seen_ok = 1; }
static int dv_damage(int (*rl)[4], int max) {   /* -1: the whole pane */
    struct dv_look k; dv_look_now(&k);
    int whole = !dv_seen_ok || !pg_have || k.frame != dv_seen.frame || mp_ready(), n = 0;
    if (!whole) {
        const int box[4] = {dvx0, dvy0, dvx0 + dvw, dvy0 + dvh};
        if (k.chain != dv_seen.chain) rects_add(rl, &n, max, box, dvx0, dvy0, dvx0 + dvw, pg_area_y0());
        if (k.tracks != dv_seen.tracks) rects_add(rl, &n, max, box, dvx0, pg_tracks_y() - 3, dvx0 + dvw, dvy0 + dvh);
        for (int c = 0; c < PG_COLS; c++) if (k.slot[c] != dv_seen.slot[c]) {
            const int *a = dv_seen.slot_r[c], *b = k.slot_r[c];
            rects_add(rl, &n, max, box, a[0], a[1], a[2], a[3]);
            rects_add(rl, &n, max, box, b[0], b[1], b[2], b[3]);
        }
        if (k.have_vis && k.vis != dv_seen.vis)
            rects_add(rl, &n, max, box, k.vis_r[0], k.vis_r[1], k.vis_r[0] + k.vis_r[2], k.vis_r[1] + k.vis_r[3]);
    }
    dv_seen = k; dv_seen_ok = 1;
    return whole ? -1 : n;
}
static void dv_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    pg_draw(x, y, w, h);
    if (!ui_region_on) dv_snapshot();   /* what a whole draw left: later changes are drawn as its damage */
}
static int dv_back_to = -1;   /* stepped back into this bank's second half: confirmed once its parameters are here */
static int dv_half_used(void);
static void dv_tick(double t) {
    (void)t; mp_tick();
    if (dv_back_to >= 0 && xbank.index == dv_back_to && xpar[0].valid) {
        if (qbank == 1 && !dv_half_used()) { qbank = 0; pg_changed(); }
        dv_back_to = -1;
    }
}
static int dv_touch(int phase, int x, int y) {
    if (phase == 0) return pg_touch_down(x, y);
    if (phase == 1) pg_touch_move(x, y); else pg_touch_up();
    return 1;
}
static void dv_wheel(int d, int shift) { (void)shift; pg_wheel(d); }
/* the Q-Link key: the next 4 parameters, through every bank and round again (Shift: back); a half without
 * parameters is passed over */
static int dv_half_used(void) { for (int c = 4; c < PG_COLS; c++) if (xpar[c].valid && xpar[c].name[0]) return 1; return 0; }
static void dv_bank(int d) {
    if (!pg_have) return;
    int n = xbank.count > 0 ? xbank.count : 1, b = xbank.index;
    if (d > 0) {
        if (qbank == 0 && dv_half_used()) qbank = 1;
        else { qbank = 0; b = (b + 1) % n; }
    } else {
        if (qbank == 1) qbank = 0;
        else { b = (b + n - 1) % n; qbank = 1; }   /* the previous bank's second half (passed over when it has none) */
    }
    dv_back_to = d < 0 && b != xbank.index ? b : -1;
    if (d < 0 && b == xbank.index && qbank == 1 && !dv_half_used()) qbank = 0;   /* one bank only */
    if (b != xbank.index) live_cmd("xb %d", b);
    pg_changed();
}
static void dv_bank_text(char *b, size_t n) {
    if (pg_have && xdev.name[0]) snprintf(b, n, "%s  %d-%d", xbank.count ? pg_bank_name() : "", qbank * 4 + 1, qbank * 4 + 4);
    else b[0] = 0;
}
static void brw_presets(void);   /* view_browser.c: the Browser on a plug-in's own presets */
enum { DV_BANK, DV_OPTION, DV_ONOFF, DV_MOVE, DV_PANEL, DV_PRESETS };
static int dv_on(void) { int i = vpar_i("Device On"); return i < 0 || xall[i].value > 0.5; }
static int dv_actions(struct uiact *a, int max) {
    int n = 0;
    if (!pg_have) return 0;
    for (int b = 0; b < xbank.count && b < 8 && n < max; b++, n++) {
        a[n].id = DV_BANK; a[n].arg = b; a[n].on = b == xbank.index;
        snprintf(a[n].label, sizeof a[n].label, "%s", xbank.names[b][0] ? xbank.names[b] : "Bank");
    }
    for (int o = 0; o < 7 && n < max; o++) {   /* Push's option buttons: the current choice is the label */
        if (!xopt[o].nchoices) continue;
        int cur = bnd(xopt[o].active_idx, 0, xopt[o].nchoices - 1);
        a[n].id = DV_OPTION; a[n].arg = o; a[n].on = xopt[o].active;
        snprintf(a[n].label, sizeof a[n].label, "%s", xopt[o].choices[cur]);
        n++;
    }
    if (pg_presets_offered() && n < max) {   /* a plug-in's own presets (the Browser on them) */
        a[n].id = DV_PRESETS; a[n].arg = 0; a[n].on = 0; snprintf(a[n].label, sizeof a[n].label, "Presets"); n++;
    }
    if (mp_available() && n < max) {   /* a Max device's own panel, or Ableton's banks (maxpanel.c) */
        a[n].id = DV_PANEL; a[n].arg = 0; a[n].on = !mp.off; snprintf(a[n].label, sizeof a[n].label, "Panel"); n++;
    }
    if (vpar_i("Device On") >= 0 && n < max) { a[n].id = DV_ONOFF; a[n].arg = 0; a[n].on = dv_on(); snprintf(a[n].label, sizeof a[n].label, "On"); n++; }
    for (int d = -1; d <= 1 && n + 1 < max; d += 2) {   /* the device's place in its chain (also: drag its chip) */
        if (!xdev.name[0] || !pg_dev_state(d < 0 ? "move_left" : "move_right", 0)) continue;   /* only a move Live takes */
        a[n].id = DV_MOVE; a[n].arg = d; a[n].on = 0;
        snprintf(a[n].label, sizeof a[n].label, "%s", d < 0 ? "Move <" : "Move >"); n++;
    }
    return n;
}
static void dv_action(int id, int arg) {
    switch (id) {
    case DV_BANK: live_cmd("xb %d", arg); qbank = 0; break;
    case DV_OPTION: live_cmd("xo %d", arg); break;
    case DV_ONOFF: live_cmd("xon"); break;
    case DV_MOVE: live_cmd("xmv %d", arg); break;
    case DV_PANEL: mp.off = !mp.off; pg_changed(); break;
    case DV_PRESETS: brw_presets(); break;
    }
}
/* the message line: the device and the plug-in preset it has (Live's window cannot show it) */
static int dv_context(char *b, size_t n) {
    const char *pn = pg_preset_name();
    if (!pg_have || !xdev.name[0] || !pn[0]) return 0;
    snprintf(b, n, "%s \xC2\xB7 Preset %s", xdev.name, pn);
    return 1;
}
static void dv_qlinks(struct uiql *q) {
    if (!pg_have) return;
    uint32_t dcol = pg_device_color();
    for (int i = 0; i < 4; i++) {
        const struct xpar *p = &xpar[qbank * 4 + i];
        if (!p->valid || !p->name[0]) continue;
        q[i].valid = 1; q[i].col = dcol;
        snprintf(q[i].name, sizeof q[i].name, "%s", p->name);
        if (p->nitems > 0) {
            int cur = (int)lround(p->value - p->min);
            snprintf(q[i].value, sizeof q[i].value, "%s", cur >= 0 && cur < p->nitems ? p->items[cur] : p->disp);
        } else snprintf(q[i].value, sizeof q[i].value, "%s%s%s", p->disp, p->unit[0] ? " " : "", p->unit);
        q[i].v = p->max > p->min ? (p->value - p->min) / (p->max - p->min) : 0;
        q[i].neutral = p->min <= 0 && p->max >= 0 && p->max > p->min ? -p->min / (p->max - p->min) : 0;
        q[i].astate = p->flags & 2 ? (p->flags & 4 ? 2 : 1) : 0;
        if (p->at >= 0) { q[i].aset = 1; q[i].at = p->at; q[i].ap = p->ap; }
    }
}
static void dv_qturn(int q, int d, int fine) { (void)fine; pg_qlink(q, d); }
/* Shift + Copy: the MPC's device on its track is deleted (Live's delete_device, one named undo step), after the confirm
 * sheet (Settings > Confirm deleting) */
static char dv_del_id[40];
static void dv_del_do(void) {
    if (!pg_have || strcmp(xdev.id, dv_del_id)) { ui_flash("Not done: the device changed"); return; }
    live_cmd("xdel %s", xdev.id);
}
static void dv_del(void) {
    if (!pg_have || !xdev.id[0]) { ui_flash("No device"); return; }
    snprintf(dv_del_id, sizeof dv_del_id, "%s", xdev.id);
    char q[160]; snprintf(q, sizeof q, "Delete device %.60s?", xdev.name);
    ui_confirm(q, UIC_DELETE, dv_del_do);
}
static void dv_qtouch(int q, int on) { pg_qlink_touch_set(q, on); }

/* Help; "Wheel", "Shift + Copy", ... are what Help's Keys page shows for those keys */
static const char *const dv_help[] = {
    "=Devices", "",
    "#On the screen", "",
    "Tap a device", "the top row: select it; the arrow: the next device",
    "Drag the device", "the selected one sideways: move it in the chain",
    "Drag a column", "up / down: turn that parameter; held, Live writes automation (Live's touch)",
    "Tap a list entry", "choose it",
    "Tap a track", "the bottom row: select that track",
    "Panel", "a Max device's own panel: drag a dial or slider, tap a button, tab or menu",
    "Dots", "red: automated, grey: overridden (Re-Enable in the status bar)",
    "#Wheel and keys", "",
    "Wheel", "the next / previous device",
    "Wheel press", "nothing here (on / off: the On button)",
    "Shift + Copy", "delete the device (asks first)",
    "Shift + Program Edit", "Swap: the Browser on this device's presets (a plug-in: its Presets)",
    "Shift + -", "the device's previous preset or sample (a plug-in: in its own presets)",
    "Shift + +", "the device's next preset or sample (a plug-in: in its own presets)",
    "Erase + Q-Link", "the parameter to Live's default (a list or a switch has none)",
    "#Q-Links", "",
    "Q-Links", "the four parameters in the gold frame",
    "Q-Link key", "the next four, through every bank and round again (Shift: back)",
    "Automation Mode", "a touched parameter is what its track's lane shows",
    "#Action row", "",
    "Banks", "Ableton's banks of the device",
    "Options", "the device's switches, named by their choice",
    "Panel", "a Max device: its own panel or the banks",
    "Presets", "a plug-in: its own preset library (the Browser on it); the loaded preset shows in the device row",
    "On", "the device on / off",
    "Move <, Move >", "move it in the chain",
    NULL};
static const struct viewdef vw_devices = {
    .help = dv_help,
    .name = "Devices", .key = "Program Edit", .pane = UI_UPPER,
    .draw = dv_draw, .touch = dv_touch, .wheel = dv_wheel,
    .actions = dv_actions, .action = dv_action,
    .qlinks = dv_qlinks, .qturn = dv_qturn, .qtouch = dv_qtouch, .del = dv_del, .bank = dv_bank, .bank_text = dv_bank_text,
    .tick = dv_tick, .damage = dv_damage, .context = dv_context,
};
