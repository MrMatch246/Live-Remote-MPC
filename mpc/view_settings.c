/* view_settings.c: Settings (Shift + Menu, the MPC's "Prefs"), over both panes like Home: Live Remote's own settings
 * and the state of its connection.
 *   Pads        Pad Colours (the melodic pads' scheme: Rainbow + Keys, Rainbow, Piano: pads.c pads_degree_rgb); Pads follow Key: the pads' In Key /
 *               Chromatic and the Clip view's Key as one switch (pads.c key_link_set), off by default. The pads'
 *               velocity is the MPC app's (its Preferences, Hardware: Pad Sensitivity, Pad Threshold, Pad Curve)
 *   Display     Colour Brightness (the lift of Live's colours and images on the MPC's screen)
 *   Selection   Follow Live: off (default), the MPC's selection is its own; on, the MPC and Live's window share one
 *               (one person at both: the MPC takes Live's selected track and device, and selects in Live)
 *   Editing     Confirm deleting: on (default), Erase on notes and Delete (Shift + Copy) ask first (ui.c ui_confirm);
 *               the sheet's "Don't ask again" turns it off. Leaving unapplied tools: Ask (default), Apply or Discard
 *               when a Transform / Generate result is left without Apply or Cancel (ext_host.c); the leave sheet's
 *               "Don't ask again" sets it to the answer
 *   Audio       Audio from Live (Link Audio), Channel, Buffer, Output (the MPC's outputs or paired Bluetooth headphones;
 *               a press or a tap on Bluetooth opens the Bluetooth page, view_bluetooth.c), its state
 *   Connection  Mac, Live, Helper, Script, Live's version;  Bluetooth: the headphones' state;  About: Live Remote's build
 * Hardware: the wheel walks the settings, a press steps the selected one on, the Q-Links turn the settings their
 * gold number names (Q-Link key: the next four). Touch: tap a row to select it, its arrows or switch to change it.
 * Kept in /data/liveremote/settings.conf (audio: audio.conf, as before), with the pads' layout (the Notes page) and
 * the Note Repeat rate. */

static const struct viewdef vw_bluetooth;   /* view_bluetooth.c */
enum { ST_PADCOL, ST_KEYLINK, ST_COLOUR, ST_FOLLOW, ST_AUDIO, ST_CHANNEL, ST_BUFFER, ST_OUTPUT, ST_BTVOL, ST_CONFIRM,
       ST_XLEAVE, ST_NEDIT };   /* as shown */
static const char *const st_label[ST_NEDIT] = {"Pad Colours", "Pads follow Key", "Colour Brightness", "Follow Live",
                                               "Audio from Live", "Channel", "Buffer", "Output", "Headphones Volume",
                                               "Confirm deleting", "Leaving unapplied tools"};
static const char *const st_xleave[3] = {"Ask", "Apply", "Discard"};
static int ui_confirm_on;   /* ui.c: Erase / Delete ask first */
#define ST_NBANK ((ST_NEDIT + 3) / 4)
#define ST_HIT_BTPAGE 100   /* a hit that opens the Bluetooth page */
/* Output's choices: the MPC's outputs (-1), then the paired headphones in lrbt's order */
static int settings_outputs(int *idx, int max) {
    int n = 0;
    idx[n++] = -1;
    for (int i = 0; i < bt.ndev && n < max; i++) if (bt_has(i, 'P') && bt_has(i, 'A')) idx[n++] = i;
    return n;
}
static int settings_output_at(void) {   /* the current output among the choices */
    int idx[BT_MAXDEV + 1], n = settings_outputs(idx, BT_MAXDEV + 1);
    if (!bt.out[0]) return 0;
    for (int k = 1; k < n; k++) if (!strcasecmp(bt.dev[idx[k]].addr, bt.out)) return k;
    return 0;
}
/* the headphones' state, for Settings and the Bluetooth page */
static const char *bt_state_text(char *b, size_t n, uint32_t *col) {
    uint32_t c = 0xE0A040;
    if (!bt_alive() || !bt.ok) snprintf(b, n, "Bluetooth not available");
    else if (!bt.out[0]) { snprintf(b, n, "Not in use"); c = PG_INACTIVE; }
    else if (bt_playing()) {
        if (bt.delay > 0) snprintf(b, n, "Playing, %d ms in the headphones", bt.delay); else snprintf(b, n, "Playing");
        c = 0xFFFFFF;
    }
    else if (!strcmp(bt.state, "idle")) { snprintf(b, n, "Audio from Live off"); c = PG_INACTIVE; }
    else if (!strcmp(bt.state, "streaming") && au.bt == 2) snprintf(b, n, "Not answering: MPC outputs");
    else if (!strcmp(bt.state, "streaming") || !strcmp(bt.state, "connected")) {
        snprintf(b, n, "Connected"); c = 0xE0A040;
    }
    else if (!strcmp(bt.state, "connecting")) snprintf(b, n, "Connecting");
    else if (!strcmp(bt.state, "off")) snprintf(b, n, "Switching Bluetooth on");
    else snprintf(b, n, "Not reachable: MPC outputs");
    if (col) *col = c;
    return b;
}
static struct {
    int sel, bank, touched, qacc[4], loaded;
    struct { int x, y, w, h, row, d; } hit[32]; int nhit;   /* arrows, switches and rows, from the last draw */
} settings_st = {0, 0, 0, {0}, 0, {{0}}, 0};

/* a plug-in's presets (view_browser.c): Auto Load, the preset the cursor rests on loads; off, a preset loads on a press
 * only (a sound changed in the plug-in is not overwritten by walking the list, a heavy plug-in does not load at each step) */
static int pp_autoload = 0;

static void settings_save(void) {
#ifdef LR_HOST
    return;
#endif
    FILE *f = fopen("/data/liveremote/settings.conf", "w");
    if (f) {
        fprintf(f, "colour %.2f\npad_layout %d\npad_chromatic %d\nkey_view %d\nkey_link %d\npad_colours %d\nrepeat_rate %d\n"
                "follow_live %d\nconfirm_delete %d\ntool_leave %d\npreset_autoload %d\n", gamma_now, pads_layout, pads_chrom, pr_keyv,
                key_link, pads_scheme, pads_repeat_rate, follow_live, ui_confirm_on, xs_leave_policy, pp_autoload);
        fclose(f);
    }
}
static void settings_load(void) {   /* at start (ui_init): LR_GAMMA still wins, for tests on the device */
    settings_st.loaded = 1;
#ifdef LR_HOST
    return;
#endif
    FILE *f = fopen("/data/liveremote/settings.conf", "r");
    if (!f) return;
    char k[32]; double v; int pc = -1, kv = -2, kl = -1;
    while (fscanf(f, "%31s %lf", k, &v) == 2) {
        /* pad_sensitivity (Live Remote's curve until): ignored, dropped at the next save */
        if (!strcmp(k, "colour") && !getenv("LR_GAMMA") && v >= 0.4 && v <= 1.0) gamma_now = v;
        else if (!strcmp(k, "pad_layout")) pads_layout = bnd((int)v, 0, PLY_N - 1);   /* the Notes page (pads.c) */
        else if (!strcmp(k, "pad_chromatic")) pc = !!(int)v;   /* the pads' In Key / Chromatic */
        else if (!strcmp(k, "key_view")) kv = bnd((int)v, -1, 1);   /* the piano roll's Key */
        else if (!strcmp(k, "key_link")) kl = !!(int)v;
        else if (!strcmp(k, "pad_colours")) pads_scheme = bnd((int)v, 0, PCS_N - 1);
        else if (!strcmp(k, "repeat_rate")) pads_repeat_rate = bnd((int)v, 0, 7);
        else if (!strcmp(k, "follow_live")) follow_live = !!(int)v;
        else if (!strcmp(k, "confirm_delete")) ui_confirm_on = !!(int)v;
        else if (!strcmp(k, "tool_leave")) xs_leave_policy = bnd((int)v, XSL_ASK, XSL_DISCARD);
        else if (!strcmp(k, "preset_autoload")) pp_autoload = !!(int)v;
    }
    fclose(f);
    /* the Key states: key_link with both states; a file with key_view alone gives that state to both, linked off; a
     * file with pad_chromatic alone leaves the piano roll following Live */
    if (kl >= 0) { pads_chrom = pc > 0; pr_keyv = kv >= -1 ? kv : -1; key_link = kl; }
    else if (kv >= -1 && pc < 0) { pads_chrom = kv == 0; pr_keyv = kv; }
    else { pads_chrom = pc > 0; pr_keyv = -1; }
}
static int settings_colour_level(void) { return bnd((int)lround((1.0 - gamma_now) * 10) + 1, 1, 7); }   /* 1 (gamma 1.0) .. 7 (0.4) */

static void settings_change(int row, int d) {
    if (!d) return;
    switch (row) {
    case ST_COLOUR: {
        double g = 1.0 - (bnd(settings_colour_level() + d, 1, 7) - 1) / 10.0;
        gamma_now = g; settings_save();
        break;
    }
    case ST_AUDIO: if ((d > 0) != au_want.on) au_switch(d > 0); break;
    case ST_CHANNEL:
        if (au.nch) {
            int cur = -1;
            for (int k = 0; k < au.nch; k++) if (!strcmp(au.chs[k], au_want.ch)) cur = k;
            cur = cur < 0 ? 0 : bnd(cur + d, 0, au.nch - 1);
            snprintf(au_want.ch, sizeof au_want.ch, "%s", au.chs[cur]); au_cmd("ch %s", au_want.ch); au_save();
        }
        break;
    case ST_BUFFER: {   /* Automatic, then 40 .. 300 ms in 20 ms steps */
        int step = au_want.buf <= 0 ? 0 : (bnd(au_want.buf, 40, 300) - 20) / 20;   /* 0 automatic, 1 = 40 ms .. 14 = 300 ms */
        step = bnd(step + d, 0, 14);
        au_want.buf = step ? 20 + 20 * step : 0; au_cmd("buf %d", au_want.buf); au_save(); break;
    }
    case ST_OUTPUT: {
        int idx[BT_MAXDEV + 1], n = settings_outputs(idx, BT_MAXDEV + 1), k = bnd(settings_output_at() + d, 0, n - 1);
        if (k == settings_output_at()) break;
        if (k == 0) { bt_cmd("out -"); bt.out[0] = 0; }
        else { bt_cmd("out %s", bt.dev[idx[k]].addr); snprintf(bt.out, sizeof bt.out, "%s", bt.dev[idx[k]].addr); snprintf(bt.state, sizeof bt.state, "connecting"); }
        break;
    }
    case ST_BTVOL: bt_vol_change(d); break;   /* (the MPC's outputs: the hardware volume knob) */
    case ST_FOLLOW: if ((d > 0) != follow_live) { follow_set(d > 0); settings_save(); } break;
    case ST_CONFIRM: if ((d > 0) != ui_confirm_on) { ui_confirm_on = d > 0; settings_save(); } break;
    case ST_XLEAVE: { int v = bnd(xs_leave_policy + d, XSL_ASK, XSL_DISCARD); if (v != xs_leave_policy) { xs_leave_policy = v; settings_save(); } break; }
    case ST_KEYLINK: key_link_set(d > 0); break;
    case ST_PADCOL: pads_scheme = bnd(pads_scheme + d, 0, PCS_N - 1); settings_save(); break;
    }
    model_dirty = 1;
}
static void settings_value(int row, char *b, size_t n) {
    switch (row) {
    case ST_COLOUR: snprintf(b, n, "%d", settings_colour_level()); break;
    case ST_AUDIO: snprintf(b, n, "%s", au_want.on ? "On" : "Off"); break;
    case ST_CHANNEL: snprintf(b, n, "%s", au_want.ch); break;
    case ST_BUFFER:
        if (au_want.buf > 0) snprintf(b, n, "%d ms", au_want.buf);
        else if (au.target > 0 && au.playing) snprintf(b, n, "Auto (%d ms)", au.target);
        else snprintf(b, n, "Auto");
        break;
    case ST_FOLLOW: snprintf(b, n, "%s", follow_live ? "On" : "Off"); break;
    case ST_CONFIRM: snprintf(b, n, "%s", ui_confirm_on ? "On" : "Off"); break;
    case ST_XLEAVE: snprintf(b, n, "%s", st_xleave[bnd(xs_leave_policy, 0, 2)]); break;
    case ST_OUTPUT: snprintf(b, n, "%s", bt.out[0] ? bt_name(bt.out) : "MPC outputs"); break;
    case ST_BTVOL: if (bt.out[0] && bt.vol >= 0) btvol_text(bt.vol, bt.volmode, b, n); else snprintf(b, n, "Volume knob"); break;
    case ST_KEYLINK: snprintf(b, n, "%s", key_link ? "On" : "Off"); break;
    case ST_PADCOL: snprintf(b, n, "%s", pads_scheme_names[bnd(pads_scheme, 0, PCS_N - 1)]); break;
    }
}
static double settings_norm(int row) {
    switch (row) {
    case ST_COLOUR: return (settings_colour_level() - 1) / 6.0;
    case ST_AUDIO: return au_want.on;
    case ST_CHANNEL: { for (int k = 0; k < au.nch; k++) if (!strcmp(au.chs[k], au_want.ch)) return au.nch > 1 ? k / (double)(au.nch - 1) : 0; return 0; }
    case ST_BUFFER: return au_want.buf <= 0 ? 0 : (au_want.buf - 20) / 280.0;
    case ST_FOLLOW: return follow_live;
    case ST_CONFIRM: return ui_confirm_on;
    case ST_XLEAVE: return xs_leave_policy / 2.0;
    case ST_BTVOL: return bt.out[0] && bt.vol >= 0 ? bt.vol / (double)BTVOL_MAX : 0;
    case ST_OUTPUT: { int idx[BT_MAXDEV + 1], n = settings_outputs(idx, BT_MAXDEV + 1); return n > 1 ? settings_output_at() / (double)(n - 1) : 0; }
    case ST_KEYLINK: return key_link;
    case ST_PADCOL: return pads_scheme / (double)(PCS_N - 1);
    }
    return 0;
}

/* ---- drawing ---- */
#define ST_ROW 46
#define ST_INFO 40   /* a row that only shows (Connection, State, About) */
#define ST_HEAD 38
static void settings_hit(int x, int y, int w, int h, int row, int d) {
    if (settings_st.nhit < 32) settings_st.hit[settings_st.nhit++] = (typeof(settings_st.hit[0])){x, y, w, h, row, d};
}
static int settings_head(int x, int y, int w, const char *name) {
    text(&font_book19, x, y + 10, name, 0xFFFFFF);
    fill(x, y + ST_HEAD - 4, w, 1, UI_LINE);
    return y + ST_HEAD;
}
static void settings_arrow(int cx, int cy, int dir, uint32_t c) {   /* < or > */
    line_aa(cx + 4 * dir * -1, cy - 7, cx + 4 * dir, cy, c); line_aa(cx + 4 * dir, cy, cx + 4 * dir * -1, cy + 7, c);
}
/* an editable row: label, value with arrows (or a switch); selected: lit and framed; the Q-Link that turns it */
static int settings_row(int x, int y, int w, int row) {
    int sel = row == settings_st.sel, cy = y + ST_ROW / 2;
    int in_bank = row / 4 == settings_st.bank, lit = sel || (in_bank && (settings_st.touched >> (row % 4) & 1));
    if (sel) rbox(x - 10, y + 2, w + 20, ST_ROW - 4, 6, 0x2A2A2A);
    if (in_bank) {   /* the Q-Link's number in gold */
        char q[4]; snprintf(q, sizeof q, "%d", row % 4 + 1);
        rframe(x - 6, cy - 11, 22, 22, 4, 1, UI_ACCENT);
        text(&font_light19, x + 5 - text_width(&font_light19, q) / 2, cy - font_light19.height / 2, q, UI_ACCENT);
    }
    text_fit(&font_light19, x + 28, cy - font_light19.height / 2, st_label[row], lit ? 0xFFFFFF : 0xC8C8C8, w / 2);
    settings_hit(x - 10, y, w + 20, ST_ROW, row, 0);
    char v[64]; settings_value(row, v, sizeof v);
    uint32_t vc = lit ? 0xFFFFFF : TF_VALUE;
    if (row == ST_AUDIO || row == ST_FOLLOW || row == ST_KEYLINK || row == ST_CONFIRM) {   /* a switch */
        int sw = 56, sx = x + w - sw, on = row == ST_AUDIO ? au_want.on : row == ST_FOLLOW ? follow_live : row == ST_CONFIRM ? ui_confirm_on : key_link;
        rbox(sx, cy - 13, sw, 26, 13, on ? TF_VALUE : 0x3A3C3A);
        circle(on ? sx + sw - 13 : sx + 13, cy, 9, on ? 0x1E1E1E : 0x8A8C8A, 0);
        settings_hit(sx - 10, y, sw + 20, ST_ROW, row, on ? -1 : 1);
        return y + ST_ROW;
    }
    if (row == ST_BTVOL && !(bt.out[0] && bt.vol >= 0)) {   /* the MPC's outputs: their volume is the hardware knob */
        int vw = text_width(&font_light19, v); if (vw > 200) vw = 200;
        text_fit(&font_light19, x + w - vw, cy - font_light19.height / 2, v, PG_INACTIVE, 200);
        return y + ST_ROW;
    }
    int ax = x + w - 20;   /* > at the right, the value, < before it */
    int vw = text_width(&font_light19, v); if (vw > 200) vw = 200;
    settings_arrow(ax, cy, 1, 0xC8C8C8); settings_hit(ax - 20, y, 40, ST_ROW, row, 1);
    text_fit(&font_light19, ax - 24 - vw, cy - font_light19.height / 2, v, vc, 200);
    settings_arrow(ax - 44 - vw, cy, -1, 0xC8C8C8); settings_hit(ax - 64 - vw, y, 40, ST_ROW, row, -1);
    return y + ST_ROW;
}
static int settings_info(int x, int y, int w, const char *label, const char *value, uint32_t vc) {
    int cy = y + ST_INFO / 2;
    text_fit(&font_light19, x + 28, cy - font_light19.height / 2, label, 0xC8C8C8, w / 2);
    int vw = text_width(&font_light19, value); if (vw > w / 2) vw = w / 2;
    text_fit(&font_light19, x + w - vw, cy - font_light19.height / 2, value, vc, w / 2);
    return y + ST_INFO;
}
/* what the page shows that changes on its own (lrlink's status twice a second, the connection, time running out): its
 * inputs, the time-based ones as what they decide; the frame is drawn when they change (settings_tick) */
static uint32_t settings_live_key(void) {
    struct { int on, playing, peers, buf, low, drops, nch, target, alive, have, stale, linkoff, link, active, mac, helper;
             uint32_t addr; } k;
    memset(&k, 0, sizeof k);
    k.on = au.on; k.playing = au.playing; k.peers = au.peers; k.buf = au.buf; k.low = au.low; k.drops = au.drops; k.nch = au.nch;
    k.target = au.target; k.alive = au.last && now_s() - au.last < 2; k.have = have_structure; k.stale = song_stale();
    k.linkoff = au_link_off(); k.link = live_link; k.active = au_active(); k.mac = mac_known; k.addr = mac.sin_addr.s_addr;
    k.helper = helper_last > 0 && now_s() - helper_last < 3;
    uint32_t h = 2166136261u;
    const uint8_t *b = (const uint8_t *)&k;
    for (size_t i = 0; i < sizeof k; i++) h = (h ^ b[i]) * 16777619u;
    for (const char *c = au.ch; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < au.nch; i++) { for (const char *c = au.chs[i]; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u; h = (h ^ 0xFF) * 16777619u; }
    for (const char *c = gpage.script_ver; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (const char *c = gpage.live_ver; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    {   /* the headphones */
        char b[96]; bt_state_text(b, sizeof b, NULL);
        for (const char *c = b; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        for (const char *c = bt.out; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        h = (h ^ (uint32_t)(bt.vol + 1)) * 16777619u; h = (h ^ (uint8_t)bt.volmode) * 16777619u;
        for (int i = 0; i < bt.ndev; i++) { for (const char *c = bt.dev[i].name; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u; h = (h ^ (uint8_t)bt.dev[i].flags[0]) * 16777619u; }
    }
    return h;
}
static uint32_t settings_drawn_key; static int settings_drawn_ok;
static const struct viewdef vw_settings;
static void settings_tick(double t) {   /* the overlay's tick (lrmpc.c), while it is open */
    (void)t;
    if (!settings_drawn_ok) return;
    if (settings_live_key() != settings_drawn_key) model_dirty = 1;
}
static void settings_draw(int x0, int y0, int w, int h, int focused) {
    (void)focused; (void)h;
    if (!ui_region_on) { settings_drawn_key = settings_live_key(); settings_drawn_ok = 1; }
    fill(x0, y0, w, h, 0x161616);
    settings_st.nhit = 0;
    int cw = (w - 3 * 40) / 2, lx = x0 + 40, rx = lx + cw + 40, y = y0 + 16;
    char b[96];
    y = settings_head(lx, y, cw, "Pads");
    y = settings_row(lx, y, cw, ST_PADCOL);
    y = settings_row(lx, y, cw, ST_KEYLINK) + 8;
    y = settings_head(lx, y, cw, "Display");
    y = settings_row(lx, y, cw, ST_COLOUR) + 8;
    y = settings_head(lx, y, cw, "Selection");
    y = settings_row(lx, y, cw, ST_FOLLOW) + 8;
    y = settings_head(lx, y, cw, "Connection");
    char ip[32] = "Searching"; if (mac_known) inet_ntop(AF_INET, &mac.sin_addr, ip, sizeof ip);
    y = settings_info(lx, y, cw, "Mac", ip, mac_known ? 0xFFFFFF : 0xE0A040);
    const char *ls = !have_structure ? "Waiting" : song_stale() ? "Not answering" : "Connected";
    y = settings_info(lx, y, cw, "Live", ls, have_structure && !song_stale() ? 0xFFFFFF : 0xE0A040);
    int helper = helper_last > 0 && now_s() - helper_last < 3;
    y = settings_info(lx, y, cw, "Helper", helper ? "Running" : "Not running", helper ? 0xFFFFFF : 0xE0A040);
    y = settings_info(lx, y, cw, "Live Remote Script", gpage.script_ver[0] ? gpage.script_ver : "Not reported", gpage.script_ver[0] ? 0xFFFFFF : PG_INACTIVE);
    y = settings_info(lx, y, cw, "Ableton Live", gpage.live_ver[0] && strcmp(gpage.live_ver, "-") ? gpage.live_ver : "Not reported", gpage.live_ver[0] ? 0xFFFFFF : PG_INACTIVE) + 8;
    y = y0 + 16;
    y = settings_head(rx, y, cw, "Audio from Live");
    y = settings_row(rx, y, cw, ST_AUDIO);
    y = settings_row(rx, y, cw, ST_CHANNEL);
    y = settings_row(rx, y, cw, ST_BUFFER);
    y = settings_row(rx, y, cw, ST_OUTPUT);
    {   /* what the audio is doing */
        int alive = au.last && now_s() - au.last < 2; uint32_t c = 0xE0A040;
        if (!au_want.on) { snprintf(b, sizeof b, "Off"); c = PG_INACTIVE; }
        else if (!have_structure || song_stale()) snprintf(b, sizeof b, "Waiting for Live");
        else if (au_link_off()) snprintf(b, sizeof b, "Link off in Live");   /* Live kept it off after the MPC's switch */
        else if (live_link != 1) snprintf(b, sizeof b, "Switching Link on");
        else if (!alive) snprintf(b, sizeof b, "Starting");
        else if (!au_active() || !au.on) snprintf(b, sizeof b, "Joining Live's Link");
        else if (!au.peers) snprintf(b, sizeof b, "No Link peer");
        else if (!au.playing && strcmp(au.ch, au_want.ch)) snprintf(b, sizeof b, "\"%s\" not offered", au_want.ch);
        else if (!au.playing) snprintf(b, sizeof b, "Filling the buffer");
        else { snprintf(b, sizeof b, "Playing   lowest %d ms   %d dropout%s", au.low < 0 ? 0 : au.low, au.drops, au.drops == 1 ? "" : "s"); c = 0xA0A0A0; }
        y = settings_info(rx, y, cw, "State", b, c);
    }
    y += 8;
    {   /* Bluetooth: the headphones' state; the heading's button opens the Bluetooth page */
        text(&font_book19, rx, y + 10, "Bluetooth", 0xFFFFFF);
        const char *bl = "Devices"; int bw = text_width(&font_light19, bl) + 44, bx = rx + cw - bw;
        rframe(bx, y + 2, bw, 30, 6, 1, 0x5A5C5A);
        text(&font_light19, bx + 14, y + 17 - font_light19.height / 2, bl, 0xFFFFFF);
        settings_arrow(bx + bw - 16, y + 17, 1, 0xC8C8C8);
        settings_hit(rx - 10, y, cw + 20, ST_HEAD, ST_HIT_BTPAGE, 1);
        fill(rx, y + ST_HEAD - 4, cw, 1, UI_LINE);
        y += ST_HEAD;
        uint32_t c; bt_state_text(b, sizeof b, &c);
        y = settings_info(rx, y, cw, bt.out[0] ? bt_name(bt.out) : "Headphones", b, c);
        settings_hit(rx - 10, y - ST_INFO, cw + 20, ST_INFO, ST_HIT_BTPAGE, 1);
        y = settings_row(rx, y, cw, ST_BTVOL) + 8;
    }
    y = settings_head(rx, y, cw, "Editing");
    y = settings_row(rx, y, cw, ST_CONFIRM);
    y = settings_row(rx, y, cw, ST_XLEAVE) + 8;
    {   /* About: the build, at the column's foot */
        char ab[96]; snprintf(ab, sizeof ab, "Live Remote %s", LR_BUILD);
        int aw = text_width(&font_light19, ab); if (aw > cw) aw = cw;
        text_fit(&font_light19, rx + cw - aw, y0 + h - font_light19.height - 10, ab, PG_INACTIVE, cw);
    }
}

/* ---- input ---- */
static int settings_down = -1;
static int settings_hit_at(int x, int y) {
    for (int i = settings_st.nhit - 1; i >= 0; i--)
        if (x >= settings_st.hit[i].x && x < settings_st.hit[i].x + settings_st.hit[i].w && y >= settings_st.hit[i].y && y < settings_st.hit[i].y + settings_st.hit[i].h) return i;
    return -1;
}
static int settings_touch(int phase, int x, int y) {
    int i = settings_hit_at(x, y);
    if (phase == 0) {
        settings_down = i;
        if (i >= 0 && settings_st.hit[i].row < ST_NEDIT) { settings_st.sel = settings_st.hit[i].row; settings_st.bank = settings_st.sel / 4; model_dirty = 1; }
        return 1;
    }
    if (phase == 2 && i >= 0 && i == settings_down && settings_st.hit[i].row == ST_HIT_BTPAGE) { settings_down = -1; ui_go(&vw_bluetooth); return 1; }
    if (phase == 2 && i >= 0 && i == settings_down && settings_st.hit[i].d) settings_change(settings_st.hit[i].row, settings_st.hit[i].d);
    if (phase == 2) settings_down = -1;
    return 1;
}
static void settings_wheel(int d, int shift) { (void)shift; settings_st.sel = bnd(settings_st.sel + (d > 0 ? 1 : -1), 0, ST_NEDIT - 1); settings_st.bank = settings_st.sel / 4; model_dirty = 1; }
static void settings_press(void) {   /* the selected setting one step on (round) */
    int r = settings_st.sel;
    if (r == ST_AUDIO) settings_change(r, au_want.on ? -1 : 1);
    else if (r == ST_FOLLOW) settings_change(r, follow_live ? -1 : 1);
    else if (r == ST_CONFIRM) settings_change(r, ui_confirm_on ? -1 : 1);
    else if (r == ST_XLEAVE) settings_change(r, xs_leave_policy == XSL_DISCARD ? -2 : 1);
    else if (r == ST_KEYLINK) settings_change(r, key_link ? -1 : 1);
    else if (r == ST_PADCOL) settings_change(r, pads_scheme == PCS_N - 1 ? -(PCS_N - 1) : 1);
    else if (r == ST_COLOUR) settings_change(r, settings_colour_level() == 7 ? -6 : 1);
    else if (r == ST_BUFFER) settings_change(r, au_want.buf >= 300 ? -14 : 1);
    else if (r == ST_OUTPUT) ui_go(&vw_bluetooth);
    else if (r == ST_BTVOL) settings_change(r, bt.vol >= BTVOL_MAX ? -BTVOL_MAX : 1);   /* the headphones: chosen, paired and forgotten there */
    else settings_change(r, 1);
}
/* Erase + Q-Link: a setting's default (Rainbow + Keys, linked off, brightness 4 (gamma 0.7), Follow Live off, Confirm
 * deleting on, buffer Automatic, the MPC's outputs); Audio, Channel and the headphones' volume have none */
static int settings_qreset(int q) {
    int r = settings_st.bank * 4 + q;
    switch (r) {
    case ST_PADCOL: pads_scheme = 0; settings_save(); break;
    case ST_KEYLINK: key_link_set(0); break;
    case ST_COLOUR: gamma_now = 0.7; settings_save(); break;
    case ST_FOLLOW: settings_change(r, follow_live ? -1 : 0); break;
    case ST_CONFIRM: settings_change(r, ui_confirm_on ? 0 : 1); break;
    case ST_XLEAVE: settings_change(r, -xs_leave_policy); break;
    case ST_BUFFER: au_want.buf = 0; au_cmd("buf 0"); au_save(); break;
    case ST_OUTPUT: if (bt.out[0]) settings_change(r, -settings_output_at()); break;
    default: return 0;
    }
    model_dirty = 1;
    return 1;
}
static void settings_qturn(int q, int d, int fine) {
    (void)fine;
    int r = settings_st.bank * 4 + q;
    if (r >= ST_NEDIT) return;
    settings_st.sel = r;
    int steps = detent_steps(&settings_st.qacc[q], d, 3);
    if (steps) settings_change(r, steps);
    model_dirty = 1;
}
static void settings_qtouch(int q, int on) {
    if (on) { settings_st.touched |= 1 << q; if (settings_st.bank * 4 + q < ST_NEDIT) settings_st.sel = settings_st.bank * 4 + q; settings_st.qacc[q] = 0; }
    else settings_st.touched &= ~(1 << q);
    model_dirty = 1;
}
static void settings_qlinks(struct uiql *q) {
    for (int i = 0; i < 4; i++) {
        int r = settings_st.bank * 4 + i;
        if (r >= ST_NEDIT) continue;
        q[i].valid = 1; q[i].col = TF_VALUE;
        snprintf(q[i].name, sizeof q[i].name, "%s", st_label[r]);
        settings_value(r, q[i].value, sizeof q[i].value);
        q[i].v = settings_norm(r);
    }
}
static void settings_bank(int d) { settings_st.bank = (settings_st.bank + (d < 0 ? ST_NBANK - 1 : 1)) % ST_NBANK; settings_st.sel = bnd(settings_st.bank * 4, 0, ST_NEDIT - 1); model_dirty = 1; }
static void settings_bank_text(char *b, size_t n) {
    int a = settings_st.bank * 4 + 1, z = settings_st.bank * 4 + 4 < ST_NEDIT ? settings_st.bank * 4 + 4 : ST_NEDIT;
    if (a == z) snprintf(b, n, "Settings  %d", a); else snprintf(b, n, "Settings  %d-%d", a, z);
}

static const char *const settings_help[] = {
    "=Settings", "",
    "#Using it", "",
    "Wheel", "the row",
    "Wheel press", "a switch: on / off; a list: the next value; Output: the Bluetooth page",
    "Tap", "a row's arrows or switch; Devices or the headphones' row: the Bluetooth page",
    "Q-Links", "the rows with gold numbers",
    "Q-Link key", "rows 1-4, 5-8, 9-11 (Shift: back)",
    "Erase + Q-Link", "the row's default",
    "#Pads, Display, Selection", "",
    "Pad Colours", "the melodic pads: Rainbow + Keys (a piano's black keys darker), Rainbow, Piano",
    "Pads follow Key", "on: the pads' In Key / Chromatic and the Clip view's Key are one switch",
    "Pad response", "velocity, threshold and curve are the MPC app's: Menu > Preferences, Hardware",
    "Colour Brightness", "how bright Live's colours look on the MPC (1-7)",
    "Follow Live", "on: the MPC and Live's window share one selected track",
    "Connection", "the Mac's address, Live, the helper, the script's and Live's versions",
    "#Audio from Live", "",
    "Audio from Live", "Live's audio on the MPC, over Link Audio",
    "Channel", "which of Live's audio channels",
    "Buffer", "Auto, or 40-300 ms: longer is safer over Wi-Fi, shorter plays earlier",
    "Output", "the MPC's outputs or paired Bluetooth headphones",
    "State", "what the audio does now: playing (the lowest buffer, dropouts) or why not",
    "#Bluetooth, Editing, About", "",
    "Devices", "the Bluetooth page: pair, choose and forget headphones",
    "Headphones Volume", "Bluetooth headphones only, kept in step with their own buttons; the MPC's outputs: its volume knob",
    "Confirm deleting", "on: Erase on notes and Delete of clips, tracks, devices and scenes ask first",
    "Leaving unapplied tools", "a Transform / Generate result left without Apply or Cancel: Ask, Apply or Discard",
    "About", "this Live Remote's build, at the foot of the page",
    NULL};
static const struct viewdef vw_settings = {
    .help = settings_help,
    .name = "Settings", .key = "Shift + Menu", .pane = UI_OVERLAY,
    .draw = settings_draw, .touch = settings_touch, .wheel = settings_wheel, .press = settings_press,
    .qlinks = settings_qlinks, .qturn = settings_qturn, .qreset = settings_qreset, .qtouch = settings_qtouch, .bank = settings_bank, .bank_text = settings_bank_text,
    .tick = settings_tick,
};
