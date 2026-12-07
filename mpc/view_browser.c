/* view_browser.c: the Browser (Browse) and Swap (Shift + Program Edit) in the upper pane.
 *
 * Our own browser over Live's (LiveRemote script, browser.py, which also explains the lines): a sidebar with the
 * search field, Live's Collections, Recents, the categories in Live's order and the user's folders; then up to three
 * columns of the path, the next folder's content shown as soon as a folder is selected. Push's browser look x 4/3.
 * The MPC owns the cursor and asks the script for windows of a listing, so the wheel never waits for the network;
 * missing rows are drawn as placeholders until they arrive (a lost reply is asked for again).
 *   Hardware: wheel = entry (Shift: a page), + = into, - = out, wheel press = open what holds more (a folder, a device
 *   with presets) / load a leaf (commit), Q-Link 1
 *   = preview volume, Q-Link 2 = jump by initial; Shift + - / + = previous / next preset or sample, from any view.
 *   Touch: tap = select (and preview), double tap = as the wheel press, a vertical drag scrolls a column (a list
 *   has no range to select), the search field opens the keyboard.
 * Search: while typing, the keyboard and the results take the whole height (the frame's Full layout, given back on
 * Done), the results stay tappable. Hardware typing: the wheel walks the keys (Shift: up / down a row), the press
 * types, - deletes a character (on an empty query: closes), + is Done.
 * Swap: the selected device (for a Drum Rack: the selected pad's Simpler) is Live's hotswap target; the browser opens
 * on its presets (a Simpler: its sample's folder), loading replaces it.
 * Presets (the device page's Presets, Swap on a plug-in): the Browser on a plug-in's own preset library (the script's
 * presets.py: BRP and the roots pp.<n>, the plug-in's folders, Authors, Tags). A preset loads into the device when the
 * cursor rests on it (Auto Load) and at once on a press; the script loads one at a time, the newest pick wins. The
 * chip names the plug-in and the preset it has, the list marks that preset. */

#define BR_ROW 29          /* Push's list row (20 px with spacing) x 4/3 */
#define BR_HEAD 34         /* column titles; the search field in the sidebar */
#define BR_SIDE_W 240
#define BR_LEVELS 12
#define BR_RING 128        /* entries kept per listing (a window around what is shown) */
#define BR_NLIST 10
#define BR_GOLD 0xC8A040
#define BR_SEL 0x4A4E4A    /* the selected row of the focused column (Push's dial grey) */
#define BR_PATH 0x2E302E   /* the selected rows of the columns on the way there */
#define BR_TXT 0xC4C6C4
#define BR_DIMTXT 0x7A7C7A
#define BR_LINE 0x333333
#define BR_FIELD 0x2A2C2A
#define BR_PP_REST 0.35    /* seconds the cursor rests on a preset before it loads (Auto Load) */

struct br_ent { int index, flags; char kind, name[96], target[96], where[72]; };
struct br_list {
    char path[96]; unsigned ver; int total, have, nlet, let_at[28]; double used, asked;
    struct br_ent e[BR_RING];
};
static struct br_list br_lists[BR_NLIST];
static const struct viewdef vw_browser;   /* below */

static struct {
    int shown;                              /* in its pane (br_on sent) */
    int nroot; struct { char key[32], name[48]; int col; } root[40];
    int sel[BR_LEVELS], top[BR_LEVELS], follow[BR_LEVELS];
    int depth;                              /* the focused column: 0 the sidebar (0 = search, 1.. the roots) */
    int from_search, res_sel;               /* a folder opened from the results: - at that depth returns to them */
    char query[64]; int qseq, qshown;       /* the query; the results listing "?<qshown>" on screen */
    int kbd, kcur, khw;                     /* keyboard open; hardware cursor (khw: shown once the wheel is used) */
    int swap; char swap_name[64];
    int preview;                            /* preview on selection */
    double vol; char vol_text[24];
    int indexed, building;
    char go_path[96]; int go_index, go_pending;
    double on_at;
    char pv_sent[96]; int pv_dirty; double pv_at;
    int qacc;
    int pp;                                 /* a plug-in's presets (pp_open sent); Auto Load (pp_autoload): a resting cursor loads */
    char pp_state[8], pp_plugin[64], pp_preset[96], pp_sent[200];
    /* touch: one finger */
    int t_on, t_col, t_key, t_field, t_moved, t_y0, t_top0; double t_last; int t_last_level, t_last_index;
} br = {.preview = 1, .t_last_level = -1};

/* what the last draw showed: columns (for touch) and the windows the tick makes sure are there */
static struct { int level, x, w, wide; } br_cols[5];
static int br_ncols, br_list_y, br_rows, br_side_rows;
static struct { char path[96]; int from, n; } br_vis[5];
static int br_nvis;

/* ---- listings ---- */
static struct br_list *br_find(const char *path, int make) {
    struct br_list *old = &br_lists[0];
    for (int i = 0; i < BR_NLIST; i++) {
        if (br_lists[i].path[0] && !strcmp(br_lists[i].path, path)) { br_lists[i].used = now_s(); return &br_lists[i]; }
        if (br_lists[i].used < old->used) old = &br_lists[i];
    }
    if (!make) return NULL;
    memset(old, 0, sizeof *old);
    for (int i = 0; i < BR_RING; i++) old->e[i].index = -1;
    snprintf(old->path, sizeof old->path, "%s", path);
    old->used = now_s(); old->asked = -1e9;
    return old;
}
static struct br_ent *br_ent_at(struct br_list *L, int i) {
    if (!L || i < 0 || (L->have && i >= L->total)) return NULL;
    struct br_ent *e = &L->e[i % BR_RING];
    return e->index == i ? e : NULL;
}
static void br_clear(struct br_list *L) { for (int i = 0; i < BR_RING; i++) L->e[i].index = -1; }

/* the listing a column shows: level 1.. (level 0 is the sidebar, local) */
static int br_level_path(int k, char *b, size_t n) {
    if (k < 1 || k >= BR_LEVELS || br.sel[0] < 0 || br.sel[0] > br.nroot) return 0;
    if (br.sel[0] == 0) {   /* search: one column of results */
        if (k != 1 || !br.qshown) return 0;
        snprintf(b, n, "?%d", br.qshown);
        return 1;
    }
    int o = snprintf(b, n, "%s", br.root[br.sel[0] - 1].key);
    for (int j = 1; j < k && o < (int)n; j++) o += snprintf(b + o, n - (size_t)o, "/%d", br.sel[j]);
    return 1;
}
static struct br_list *br_level_list(int k) { char p[96]; return br_level_path(k, p, sizeof p) ? br_find(p, 0) : NULL; }
static int br_count(int k) {
    if (k == 0) return br.nroot + 1;
    struct br_list *L = br_level_list(k);
    return L && L->have ? L->total : 0;
}
static struct br_ent *br_entry(int k, int i) { return k >= 1 ? br_ent_at(br_level_list(k), i) : NULL; }
static struct br_ent *br_cur(void) { return br_entry(br.depth, br.sel[br.depth]); }
static void br_ent_path(int k, const struct br_ent *e, char *b, size_t n) {   /* what a command names */
    if (e->target[0]) { snprintf(b, n, "%s", e->target); return; }
    char p[96]; if (!br_level_path(k, p, sizeof p)) p[0] = 0;
    snprintf(b, n, "%s/%d", p, e->index);
}
static int br_has_children(int k, int i) {   /* the sidebar's roots always; an entry when Live says so */
    if (k == 0) return i > 0;
    struct br_ent *e = br_entry(k, i);
    return e && (e->flags & 1);
}

/* ---- lines from the script ---- */
static int br_root_index(const char *key) { for (int i = 0; i < br.nroot; i++) if (!strcmp(br.root[i].key, key)) return i; return -1; }
static int br_goto(const char *path, int index) {   /* show the listing `path` with `index` selected */
    char p[96]; snprintf(p, sizeof p, "%s", path);
    char *f[BR_LEVELS]; int n = pg_split(p, f, BR_LEVELS - 1, '/');
    int r = br_root_index(f[0]);
    if (r < 0) return 0;
    memset(br.sel, 0, sizeof br.sel); memset(br.top, 0, sizeof br.top);
    br.sel[0] = r + 1;
    for (int j = 1; j < n; j++) br.sel[j] = atoi(f[j]) < 0 ? 0 : atoi(f[j]);
    br.depth = n; br.sel[n] = index < 0 ? 0 : index;
    for (int j = 0; j < BR_LEVELS; j++) br.follow[j] = 1;
    br.from_search = 0; br.pv_dirty = !br.pp; br.pv_at = now_s();   /* (a plug-in's presets: shown, not loaded) */
    model_dirty = 1;
    return 1;
}
static int ui_view_shown(const struct viewdef *v);   /* ui.c */
static void ui_back(void);
static void br_forget(int pp) {   /* the listings of one kind (a plug-in's presets, or Live's) and the search results */
    for (int i = 0; i < BR_NLIST; i++)
        if (br_lists[i].path[0] && (br_lists[i].path[0] == '?' || (strncmp(br_lists[i].path, "pp.", 3) == 0) == pp)) br_lists[i].path[0] = 0;
}
static void br_pp_end(int close_view) {   /* leave a plug-in's presets: Live's browser again (or the Browser closes) */
    if (!br.pp) return;
    br.pp = 0; br.nroot = 0; br.pp_sent[0] = 0;
    br_forget(1);
    memset(br.sel, 0, sizeof br.sel); memset(br.top, 0, sizeof br.top); br.depth = 0; br.query[0] = 0; br.qshown = 0;
    live_cmd("pp_close");
    if (close_view && ui_focused_is(&vw_browser)) ui_back();
    model_dirty = 1;
}
static void br_line(char *l) {
    char *f[48]; int n = pg_split(l, f, 48, '\t');
    if (ui_view_shown(&vw_browser)) model_dirty = 1;   /* hidden: what it keeps is drawn when it opens */
    if (!strcmp(f[0], "BRR")) {
        if (n > 1 && (strncmp(f[1], "pp.", 3) == 0) != (br.pp != 0)) return;   /* the other list's roots, still on their way */
        char cur[32] = ""; if (br.sel[0] > 0 && br.sel[0] <= br.nroot) snprintf(cur, sizeof cur, "%s", br.root[br.sel[0] - 1].key);
        br.nroot = 0;
        for (int i = 1; i < n && br.nroot < 40; i++) {
            char *g[3]; int m = pg_split(f[i], g, 3, PG_SEP);
            if (m < 2 || !g[0][0]) continue;
            pg_copy(br.root[br.nroot].key, sizeof br.root[0].key, g[0]);
            pg_copy(br.root[br.nroot].name, sizeof br.root[0].name, g[1]);
            br.root[br.nroot].col = m > 2 ? atoi(g[2]) : -1;
            br.nroot++;
        }
        if (cur[0]) { int r = br_root_index(cur); br.sel[0] = r >= 0 ? r + 1 : bnd(br.sel[0], 0, br.nroot); }
        if (br.go_pending && br_goto(br.go_path, br.go_index)) br.go_pending = 0;
    } else if (!strcmp(f[0], "BRX") && n >= 6) {
        br.indexed = atoi(f[1]); br.building = atoi(f[2]);
        br.vol = fin(atof(f[3])); br.vol = br.vol < 0 ? 0 : br.vol > 1 ? 1 : br.vol;
        pg_copy(br.vol_text, sizeof br.vol_text, f[4]);
        if (br.swap && strcmp(f[5], "-")) pg_copy(br.swap_name, sizeof br.swap_name, f[5]);
    } else if (!strcmp(f[0], "BRL") && n >= 4) {
        struct br_list *L = br_find(f[1], 1);
        unsigned ver = (unsigned)strtoul(f[2], NULL, 16);
        if (!L->have || ver != L->ver) br_clear(L);
        L->ver = ver; L->have = 1; L->total = atoi(f[3]) < 0 ? 0 : atoi(f[3]); L->asked = -1e9;
        L->nlet = 0;
        if (n > 4) for (char *p = strtok(f[4], " "); p && L->nlet < 28; p = strtok(NULL, " ")) L->let_at[L->nlet++] = atoi(p);
        if (f[1][0] == '?') {   /* the results of a newer query replace those on screen */
            int seq = atoi(f[1] + 1);
            if (seq == br.qseq && seq != br.qshown) { br.qshown = seq; br.sel[1] = br.top[1] = 0; br.pv_dirty = 1; br.pv_at = now_s(); }
        }
    } else if (!strcmp(f[0], "BRE") && n >= 7) {
        struct br_list *L = br_find(f[1], 0);
        if (!L) return;
        unsigned ver = (unsigned)strtoul(f[2], NULL, 16);
        if (L->have && ver != L->ver) return;   /* from an older version of the listing */
        L->ver = ver;
        int i = atoi(f[3]);
        if (i < 0 || (L->have && i >= L->total)) return;
        struct br_ent *e = &L->e[i % BR_RING];
        e->index = i; e->kind = f[4][0]; e->flags = atoi(f[5]);
        pg_copy(e->name, sizeof e->name, f[6]);
        pg_copy(e->target, sizeof e->target, n > 7 ? f[7] : "");
        pg_copy(e->where, sizeof e->where, n > 8 ? f[8] : "");
    } else if (!strcmp(f[0], "BRG") && n >= 3) {
        if (!br_goto(f[1], atoi(f[2]))) { pg_copy(br.go_path, sizeof br.go_path, f[1]); br.go_index = atoi(f[2]); br.go_pending = 1; }
    } else if (!strcmp(f[0], "BRT") && n >= 2) toast(f[1]);
    else if (!strcmp(f[0], "BRP") && n >= 3) {   /* BRP <state> <plugin> <preset> <message> */
        if (!br.pp) return;
        pg_copy(br.pp_state, sizeof br.pp_state, f[1]); pg_copy(br.pp_plugin, sizeof br.pp_plugin, f[2]);
        pg_copy(br.pp_preset, sizeof br.pp_preset, n > 3 ? f[3] : "");
        if (strcmp(f[1], "ok") && strcmp(f[1], "busy")) {   /* nothing to browse: why, and the Browser goes */
            toast(n > 4 && f[4][0] ? f[4] : "No presets");
            br_pp_end(1);
        }
        model_dirty = 1;
    }
}

/* ---- navigation ---- */
static void br_select(int k, int i) {
    if (k < 0 || k >= BR_LEVELS) return;
    int n = br_count(k);   /* a listing still on its way: entered, its first entry selected */
    i = n > 0 ? bnd(i, 0, n - 1) : 0;
    if (br.sel[k] != i) {
        br.sel[k] = i;
        for (int j = k + 1; j < BR_LEVELS; j++) br.sel[j] = br.top[j] = 0;
        if (k < br.from_search) br.from_search = 0;
    }
    br.depth = k; br.follow[k] = 1;
    br.pv_dirty = 1; br.pv_at = now_s();
    model_dirty = 1;
}
static void br_kbd(int on, int hw) {
    if (on == br.kbd) return;
    br.kbd = on; br.khw = hw;
    ui_full_height(on);
    if (!on && br.sel[0] == 0) { if (br_count(1) > 0) br_select(1, 0); else br.depth = 0; }
    model_dirty = 1;
}
static void br_set_query(const char *q) {
    if (!strcmp(q, br.query)) return;
    snprintf(br.query, sizeof br.query, "%s", q);
    br.qseq++;
    live_cmd("br_search %d %s", br.qseq, br.query);
    if (!br.query[0]) br.qshown = 0;
    br.sel[0] = 0; br.depth = 0; br.sel[1] = br.top[1] = 0; br.from_search = 0;
    model_dirty = 1;
}
static void br_load(void) {
    struct br_ent *e = br_cur();
    if (!e || !(e->flags & 2)) return;
    char p[128]; br_ent_path(br.depth, e, p, sizeof p);
    if (br.pp) {   /* a plug-in preset: into the device (the script loads one at a time) */
        live_cmd("pp_load %s %s", p, e->name);
        snprintf(br.pp_sent, sizeof br.pp_sent, "%s %s", p, e->name);
        br.pv_dirty = 0;
        return;
    }
    live_cmd("br_load %s %s", p, e->name);
}
static void br_load_new(void) {   /* into a new track of the right kind, after the MPC's track (it becomes the MPC's) */
    struct br_ent *e = br_cur();
    if (!e || !(e->flags & 2)) return;
    char p[128]; br_ent_path(br.depth, e, p, sizeof p);
    live_cmd("br_load_new %d %s %s", tp.sel, p, e->name);
}
static void br_into(void) {
    int k = br.depth;
    if (k == 0) {
        if (br.sel[0] == 0) { if (br.query[0] && br_count(1) > 0) br_select(1, br.sel[1]); else br_kbd(1, 1); }
        else if (br_count(1) >= 0) br_select(1, br.sel[1]);
        return;
    }
    struct br_ent *e = br_cur();
    if (!e || !(e->flags & 1) || k + 1 >= BR_LEVELS) return;
    if (e->target[0]) {   /* a folder found by search: open it where it is, - comes back to the results */
        int rs = br.sel[1];
        char t[96]; snprintf(t, sizeof t, "%s", e->target);
        if (br_goto(t, 0)) { br.from_search = br.depth; br.res_sel = rs; }
        return;
    }
    br_select(k + 1, br.sel[k + 1]);
}
static int br_out(void) {   /* -: 1 when it went out of a column */
    if (br.depth > 0 && br.from_search && br.depth == br.from_search) {
        memset(br.sel, 0, sizeof br.sel); memset(br.top, 0, sizeof br.top);
        br.from_search = 0; br.sel[0] = 0;
        br_select(1, br.res_sel);
        return 1;
    }
    if (br.depth == 0) return 0;
    br.depth--; br.follow[br.depth] = 1;
    br.pv_dirty = 1; br.pv_at = now_s();
    model_dirty = 1;
    return 1;
}
static void br_activate(void) {   /* wheel press / double tap: open what holds more, load what is a leaf. An entry that
                                      is both (a device with its presets, as Meld) opens: its default loads by the action
                                      row's Load (Shift + wheel press), never by passing through it */
    if (br.depth == 0) { if (br.sel[0] == 0) br_kbd(1, 1); else br_into(); return; }
    struct br_ent *e = br_cur();
    if (!e) return;
    if (e->flags & 1) br_into(); else if (e->flags & 2) br_load();
}

/* ---- keyboard ---- */
enum { KB_CLEAR = 1, KB_DONE = 2, KB_BS = 8 };
static struct { char label[8]; char ch; int row; double x, w; int rx, ry, rw, rh; } br_kb[48];
static int br_nkb;
static void br_kb_init(void) {
    if (br_nkb) return;
    static const char *rows[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
    static const double off[] = {0, 0, 0.5, 1.0};
    for (int r = 0; r < 4; r++)
        for (int i = 0; rows[r][i]; i++) {
            char c = rows[r][i];
            br_kb[br_nkb].ch = c; br_kb[br_nkb].row = r; br_kb[br_nkb].x = off[r] + i; br_kb[br_nkb].w = 1;
            snprintf(br_kb[br_nkb].label, sizeof br_kb[0].label, "%c", c >= 'a' && c <= 'z' ? c - 32 : c);
            br_nkb++;
        }
    br_kb[br_nkb] = (typeof(br_kb[0])){"", KB_BS, 3, 8.0, 2.0, 0, 0, 0, 0}; br_nkb++;
    br_kb[br_nkb] = (typeof(br_kb[0])){"Clear", KB_CLEAR, 4, 0, 2.0, 0, 0, 0, 0}; br_nkb++;
    br_kb[br_nkb] = (typeof(br_kb[0])){"Space", ' ', 4, 2.0, 6.0, 0, 0, 0, 0}; br_nkb++;
    br_kb[br_nkb] = (typeof(br_kb[0])){"Done", KB_DONE, 4, 8.0, 2.0, 0, 0, 0, 0}; br_nkb++;
}
static void br_type(int k) {
    if (k < 0 || k >= br_nkb) return;
    char q[64]; snprintf(q, sizeof q, "%s", br.query);
    size_t n = strlen(q);
    switch (br_kb[k].ch) {
    case KB_DONE: br_kbd(0, 0); return;
    case KB_CLEAR: q[0] = 0; break;
    case KB_BS: if (n) q[n - 1] = 0; break;
    case ' ': if (n && q[n - 1] != ' ' && n < sizeof q - 1) { q[n] = ' '; q[n + 1] = 0; } break;
    default: if (n < 48) { q[n] = br_kb[k].ch; q[n + 1] = 0; } break;
    }
    br_set_query(q);
}
static void br_kb_move(int d, int rows) {
    br.khw = 1;
    if (!rows) { br.kcur = (br.kcur + d % br_nkb + br_nkb) % br_nkb; model_dirty = 1; return; }
    int r = br_kb[br.kcur].row + (d > 0 ? 1 : -1), best = -1;
    double cx = br_kb[br.kcur].x + br_kb[br.kcur].w / 2, bd = 1e9;
    if (r < 0 || r > 4) return;
    for (int i = 0; i < br_nkb; i++) {
        if (br_kb[i].row != r) continue;
        double dd = fabs(br_kb[i].x + br_kb[i].w / 2 - cx);
        if (dd < bd) { bd = dd; best = i; }
    }
    if (best >= 0) br.kcur = best;
    model_dirty = 1;
}

/* ---- drawing ---- */
static uint32_t br_label_col(int c) {   /* Live's colour labels as Push draws them */
    static const uint32_t m[7] = {0xFF0000, 0xFF7800, 0xC8C80D, 0x00DC4B, 0x006AFF, 0xB436B4, 0x505050};
    return c >= 0 && c < 7 ? m[c] : 0x505050;
}
static void br_glyph_search(int x, int cy, uint32_t c) { circle(x + 6, cy - 2, 6, c, 1.6); line_aa(x + 10.5, cy + 2.5, x + 15, cy + 7, c); line_aa(x + 11, cy + 2, x + 15.5, cy + 6.5, c); }
static void br_glyph_clock(int x, int cy, uint32_t c) { circle(x + 7, cy, 7, c, 1.5); line_aa(x + 7, cy, x + 7, cy - 4.5, c); line_aa(x + 7, cy, x + 10, cy + 1.5, c); }
static void br_glyph_place(int x, int cy, uint32_t c) {   /* a folder outline (Push's browser_folder at x 4/3) */
    rframe(x, cy - 4, 15, 10, 1, 1, c); fill(x, cy - 7, 7, 3, c);
}
static void br_glyph_arrow(int x, int cy, uint32_t c) {   /* Push's content arrow: a folder holds more */
    for (int i = 0; i < 9; i++) { int half = i < 4 ? i : 8 - i; fill(x, cy - 4 + i, half + 1, 1, c); }
}
/* a filled polygon, antialiased (4 x 4 samples a pixel): the rating glyphs */
static void br_poly(const double *px, const double *py, int n, uint32_t c) {
    double x0 = px[0], x1 = px[0], y0 = py[0], y1 = py[0];
    for (int i = 1; i < n; i++) { x0 = fmin(x0, px[i]); x1 = fmax(x1, px[i]); y0 = fmin(y0, py[i]); y1 = fmax(y1, py[i]); }
    for (int y = (int)y0; y <= (int)y1; y++) {
        if (y < cly0 || y >= cly1) continue;
        for (int x = (int)x0; x <= (int)x1; x++) {
            if (x < clx0 || x >= clx1) continue;
            int in = 0;
            for (int s = 0; s < 16; s++) {
                double sx = x + (s % 4 + 0.5) / 4, sy = y + (s / 4 + 0.5) / 4; int odd = 0;
                for (int i = 0, j = n - 1; i < n; j = i++)
                    if ((py[i] > sy) != (py[j] > sy) && sx < (px[j] - px[i]) * (sy - py[i]) / (py[j] - py[i]) + px[i]) odd ^= 1;
                in += odd;
            }
            if (in) canvas[y][x] = in == 16 ? c : blend(canvas[y][x], c, in * 255 / 16);
        }
    }
    mark((int)x0, (int)y0, (int)x1 + 1, (int)y1 + 1);
}
static void br_glyph_star(double cx, double cy, double r, uint32_t c) {   /* five points */
    double px[10], py[10];
    for (int i = 0; i < 10; i++) {
        double a = -M_PI / 2 + i * M_PI / 5, rr = i % 2 ? r * 0.45 : r;
        px[i] = cx + rr * cos(a); py[i] = cy + rr * sin(a);
    }
    br_poly(px, py, 10, c);
}
static void br_glyph_heart(double cx, double cy, double r, uint32_t c) {   /* two lobes over a point */
    double px[40], py[40]; int n = 0;
    for (int i = 0; i <= 18; i++) {   /* the outline: left lobe, right lobe, the point below */
        double t = M_PI * i / 18;
        px[n] = cx - r * 0.5 - r * 0.5 * cos(t); py[n] = cy - r * 0.25 - r * 0.5 * sin(t); n++;
    }
    for (int i = 0; i <= 18; i++) {
        double t = M_PI * i / 18;
        px[n] = cx + r * 0.5 - r * 0.5 * cos(t); py[n] = cy - r * 0.25 - r * 0.5 * sin(t); n++;
    }
    px[n] = cx; py[n] = cy + r * 0.85; n++;
    br_poly(px, py, n, c);
}
#define BR_STAR 14   /* a rating glyph's width */
static int br_rating_w(int flags) {   /* the width the stars and the heart take at a row's right end */
    int stars = (flags >> 4) & 7, w = stars * BR_STAR + (flags & 8 ? BR_STAR + 6 : 0);
    return w ? w + 8 : 0;
}
static void br_rating(int xr, int cy, int flags, uint32_t c) {   /* right-aligned at xr: the stars, then the heart */
    int stars = (flags >> 4) & 7, x = xr - br_rating_w(flags) + 8;
    for (int i = 0; i < stars; i++, x += BR_STAR) br_glyph_star(x + BR_STAR / 2.0, cy, 6.5, c);
    if (flags & 8) br_glyph_heart(x + 6 + BR_STAR / 2.0, cy, 9, 0xD05050);
}
static void br_where(int xr, int y, const char *w, uint32_t c) {   /* "Root > Folder" right-aligned, chevrons drawn */
    char b[72]; snprintf(b, sizeof b, "%s", w);
    char *seg[6]; int n = pg_split(b, seg, 6, PG_SEP), tw = 0;
    for (int i = 0; i < n; i++) tw += text_width(&font_light19, seg[i]) + (i ? 20 : 0);
    int x = xr - tw, cy = y + font_light19.height / 2 + 1;
    for (int i = 0; i < n; i++) {
        if (i) { line_aa(x + 7, cy - 4, x + 11, cy, c); line_aa(x + 11, cy, x + 7, cy + 4, c); x += 20; }
        text(&font_light19, x, y, seg[i], c); x += text_width(&font_light19, seg[i]);
    }
}
static void br_vis_add(int k, int from, int n) {   /* the tick makes sure these entries arrive */
    char p[96];
    if (br_nvis >= 5 || !br_level_path(k, p, sizeof p)) return;
    snprintf(br_vis[br_nvis].path, sizeof br_vis[0].path, "%s", p);
    br_vis[br_nvis].from = from; br_vis[br_nvis].n = n; br_nvis++;
}
static void br_scroll_fit(int k, int rows, int n) {   /* keep the selection in view after the wheel moved it */
    if (br.follow[k]) {
        if (br.sel[k] < br.top[k] + 1) br.top[k] = br.sel[k] - 1;
        if (br.sel[k] > br.top[k] + rows - 2) br.top[k] = br.sel[k] - rows + 2;
        br.follow[k] = 0;
    }
    br.top[k] = bnd(br.top[k], 0, n > rows ? n - rows : 0);
}
static void br_scrollbar(int x, int y, int h, int top, int rows, int n) {
    if (n <= rows || h <= 0) return;
    fill(x, y, 3, h, 0x262826);
    int th = h * rows / n < 16 ? 16 : h * rows / n, ty = y + (int)((double)(h - th) * top / (n - rows));
    rbox(x, ty, 3, th, 1, 0x5D5F5D);
}
/* one column of a listing; wide: search results with their location */
static void br_draw_column(int k, int x, int y, int w, int rows, int wide, int focused) {
    struct br_list *L = br_level_list(k);
    int n = L && L->have ? L->total : 0, here = k == br.depth;
    if (!L || !L->have) n = 0;
    br_scroll_fit(k, rows, n);
    br_vis_add(k, br.top[k], rows);
    if (L && L->have && !n) { text(&font_light19, x + 24, y + 3, k == 1 && br.sel[0] == 0 ? "No results" : "Empty", BR_DIMTXT); return; }
    br_scrollbar(x + w - 5, y, rows * BR_ROW, br.top[k], rows, n);   /* under a full name drawn across it */
    for (int r = 0; r < rows; r++) {
        int i = br.top[k] + r, ry = y + r * BR_ROW;
        if (L && L->have && i >= n) break;
        struct br_ent *e = br_ent_at(L, i);
        int sel = i == br.sel[k] && (k <= br.depth || here);
        if (!e) { rbox(x + 24, ry + 10, 70 + (i * 53 % 130), 9, 4, 0x2A2C2A); continue; }
        uint32_t tc = sel ? 0xFFFFFF : here ? BR_TXT : BR_DIMTXT;
        int rw = e->flags & 1 ? 0 : br_rating_w(e->flags);   /* a preset's stars and heart (its plug-in's browser) */
        int nw = text_width(&font_light19, e->name), avail = w - 36 - rw;
        int ww = 0;
        if (wide && e->where[0]) {   /* the location at the right, the name before it */
            char b[72]; snprintf(b, sizeof b, "%s", e->where);
            char *seg[6]; int ns = pg_split(b, seg, 6, PG_SEP);
            for (int s = 0; s < ns; s++) ww += text_width(&font_light19, seg[s]) + (s ? 20 : 0);
            avail = w - 36 - rw - ww - 32;
        }
        int bw = w - 8;
        if (sel && here && !(e->flags & 1) && !wide && !rw && nw > avail) bw = nw + 44;   /* the full name over the empty space */
        if (sel) rbox(x + 4, ry + 1, bw, BR_ROW - 2, 4, here && focused ? BR_SEL : BR_PATH);
        if (e->flags & 1) br_glyph_arrow(x + 12, ry + BR_ROW / 2, tc);
        else if (br.pp && e->kind == 'p' && br.pp_preset[0] && !strcmp(e->name, br.pp_preset))
            circle(x + 14, ry + BR_ROW / 2, 4, BR_GOLD, 0);   /* the preset the device has */
        text_fit(&font_light19, x + 24, ry + 3, e->name, tc, bw == w - 8 ? avail : bw - 28);
        if (wide && e->where[0]) br_where(x + w - 16 - rw, ry + 3, e->where, sel ? 0xB0B2B0 : 0x6A6C6A);
        if (rw) br_rating(x + w - 14, ry + BR_ROW / 2, e->flags, sel ? BR_GOLD : blend(BR_GOLD, 0, 60));
    }
}
static void br_draw_sidebar(int x, int y, int w, int h, int focused) {
    /* the search field: the sidebar's first entry, fixed at the top */
    int fsel = br.sel[0] == 0, fh = BR_HEAD - 6;
    rbox(x + 6, y + 3, w - 12, fh, 6, fsel && br.depth == 0 ? (focused ? BR_SEL : BR_PATH) : BR_FIELD);
    if (fsel && br.depth > 0) rframe(x + 6, y + 3, w - 12, fh, 6, 1, 0x5D5F5D);
    br_glyph_search(x + 16, y + 3 + fh / 2, br.query[0] ? 0xFFFFFF : BR_DIMTXT);
    text_fit(&font_light19, x + 40, y + 3 + (fh - font_light19.height) / 2, br.query[0] ? br.query : "Search",
             br.query[0] ? 0xFFFFFF : BR_DIMTXT, w - 56);
    int ly = y + BR_HEAD, rows = (h - BR_HEAD) / BR_ROW;
    br_side_rows = rows;
    /* the roots: index 1.. (top[0] counts from the first root) */
    if (br.follow[0] && br.sel[0] > 0) {
        if (br.sel[0] - 1 < br.top[0]) br.top[0] = br.sel[0] - 1;
        if (br.sel[0] - 1 > br.top[0] + rows - 1) br.top[0] = br.sel[0] - rows;
        br.follow[0] = 0;
    }
    br.top[0] = bnd(br.top[0], 0, br.nroot > rows ? br.nroot - rows : 0);
    for (int r = 0; r < rows; r++) {
        int i = br.top[0] + r, ry = ly + r * BR_ROW;
        if (i >= br.nroot) break;
        int sel = br.sel[0] == i + 1, here = br.depth == 0;
        uint32_t tc = sel ? 0xFFFFFF : here ? BR_TXT : BR_DIMTXT;
        if (sel) rbox(x + 4, ry + 1, w - 8, BR_ROW - 2, 4, here && focused ? BR_SEL : BR_PATH);
        const char *key = br.root[i].key;
        int cy = ry + BR_ROW / 2;
        if (br.root[i].col >= 0) circle(x + 20, cy, 5, br_label_col(br.root[i].col), 0);
        else if (!strcmp(key, "recents")) br_glyph_clock(x + 13, cy, tc);
        else if (!strcmp(key, "user_library") || !strcmp(key, "current_project") || !strncmp(key, "user_folders", 12))
            br_glyph_place(x + 13, cy, tc);
        text_fit(&font_light19, x + 38, ry + 3, br.root[i].name, tc, w - 50);
        if (!strcmp(key, "recents") && i + 1 < br.nroot && r + 1 < rows) fill(x + 12, ry + BR_ROW, w - 24, 1, BR_LINE);
        if (!strcmp(key, "current_project") && i + 1 < br.nroot && r + 1 < rows) fill(x + 12, ry + BR_ROW, w - 24, 1, BR_LINE);
    }
    if (!br.nroot) for (int r = 0; r < rows && r < 8; r++) rbox(x + 38, ly + r * BR_ROW + 10, 60 + (r * 41 % 90), 9, 4, 0x2A2C2A);
    br_scrollbar(x + w - 5, ly, rows * BR_ROW, br.top[0], rows, br.nroot);
}
#define BR_MAX_RESULTS 500   /* = browser.py MAX_RESULTS: a search stops there */
static const char *br_title(int k, char *b, size_t n) {   /* a column's title: the folder it lists */
    if (k == 1 && br.sel[0] == 0) {
        int c = br_count(1);
        const char *more = c >= BR_MAX_RESULTS ? "+" : "";   /* the script stops at its MAX_RESULTS */
        if (br.building) snprintf(b, n, "%d%s result%s  (indexing %d)", c, more, c == 1 ? "" : "s", br.indexed);
        else snprintf(b, n, "%d%s result%s", c, more, c == 1 ? "" : "s");
        return b;
    }
    if (k == 1) { snprintf(b, n, "%s", br.sel[0] > 0 && br.sel[0] <= br.nroot ? br.root[br.sel[0] - 1].name : ""); return b; }
    struct br_ent *e = br_entry(k - 1, br.sel[k - 1]);
    snprintf(b, n, "%s", e ? e->name : "");
    return b;
}
static void br_draw_swap_chip(int xr, int y) {
    if (!br.swap && !br.pp) return;
    char b[200];
    const char *label = br.pp ? "Presets" : "Swap";
    if (br.pp) snprintf(b, sizeof b, "%s%s%s%s", br.pp_plugin, br.pp_preset[0] ? ": " : "", br.pp_preset, !strcmp(br.pp_state, "busy") ? "  ..." : "");
    else snprintf(b, sizeof b, "%s", br.swap_name);
    int tw = text_width(&font_light19, b), lw = text_width(&font_book19, label), w = lw + tw + 36;
    if (w > 560) { w = 560; tw = w - lw - 36; }
    rframe(xr - w, y + 4, w, BR_HEAD - 8, 5, 1, BR_GOLD);
    text(&font_book19, xr - w + 12, y + 4 + (BR_HEAD - 8 - font_book19.height) / 2, label, BR_GOLD);
    text_fit(&font_light19, xr - w + 24 + lw, y + 4 + (BR_HEAD - 8 - font_light19.height) / 2, b, 0xFFFFFF, tw);
}
static void br_draw_keyboard(int x, int y, int w, int h, int focused) {
    /* the field across the top, the results, the keys at the bottom */
    int fh = 40;
    rbox(x + 8, y + 5, w - 16, fh, 6, BR_FIELD);
    br_glyph_search(x + 22, y + 5 + fh / 2, 0xFFFFFF);
    int ty = y + 5 + (fh - font_book19.height) / 2;
    text_fit(&font_book19, x + 50, ty, br.query, 0xFFFFFF, w - 330);
    int cx = x + 50 + text_width(&font_book19, br.query) + 2;
    fill(cx, y + 5 + 9, 2, fh - 18, focused ? BR_GOLD : BR_DIMTXT);   /* the caret */
    if (br.query[0]) { char b[64]; br_title(1, b, sizeof b); text(&font_light19, x + w - 24 - text_width(&font_light19, b), ty, b, BR_DIMTXT); }
    int pad = 10, gap = 8, avail = h - fh - 10 - 2 * BR_ROW - 2 * pad;
    int kh = (avail - 4 * gap) / 5; kh = kh > 52 ? 52 : kh < 22 ? 22 : kh;
    int kbh = 5 * kh + 4 * gap + 2 * pad, ky = y + h - kbh + pad;
    double u = (w - 2 * pad + gap) / 10.0;
    /* the results between the field and the keys */
    int ry = y + fh + 10, rows = (ky - pad - ry) / BR_ROW;
    br_ncols = 0;
    if (rows > 0 && br.qshown) {
        br_list_y = ry; br_rows = rows;
        br_cols[br_ncols++] = (typeof(br_cols[0])){1, x, w, 1};
        br_draw_column(1, x, ry, w, rows, 1, focused && !br.kbd);
    }
    fill(x, ky - pad, w, kbh, 0x161616);
    for (int i = 0; i < br_nkb; i++) {
        int kx = x + pad + (int)lround(br_kb[i].x * u), kw = (int)lround(br_kb[i].w * u) - gap, kyy = ky + br_kb[i].row * (kh + gap);
        br_kb[i].rx = kx; br_kb[i].ry = kyy; br_kb[i].rw = kw; br_kb[i].rh = kh;
        int down = br.t_on && br.t_key == i, done = br_kb[i].ch == KB_DONE;
        rbox(kx, kyy, kw, kh, 6, down ? 0x5A5E5A : done ? 0x3C3E3C : 0x2C2E2C);
        if (br_kb[i].ch == KB_BS) {   /* backspace: an arrow with a cross */
            int bx = kx + kw / 2 - 14, by = kyy + kh / 2;
            line_aa(bx, by, bx + 8, by - 8, 0xE6E6E6); line_aa(bx, by, bx + 8, by + 8, 0xE6E6E6);
            line_aa(bx + 8, by - 8, bx + 28, by - 8, 0xE6E6E6); line_aa(bx + 8, by + 8, bx + 28, by + 8, 0xE6E6E6);
            line_aa(bx + 28, by - 8, bx + 28, by + 8, 0xE6E6E6);
            line_aa(bx + 13, by - 4, bx + 21, by + 4, 0xE6E6E6); line_aa(bx + 21, by - 4, bx + 13, by + 4, 0xE6E6E6);
        } else {
            const struct font *ft = br_kb[i].label[1] ? &font_light19 : &font_book19;
            text(ft, kx + (kw - text_width(ft, br_kb[i].label)) / 2, kyy + (kh - ft->height) / 2, br_kb[i].label, done ? BR_GOLD : 0xE6E6E6);
        }
        if (br.khw && i == br.kcur && focused) rframe(kx - 3, kyy - 3, kw + 6, kh + 6, 8, 2, BR_GOLD);
    }
}
static void brw_draw(int x, int y, int w, int h, int focused) {
    br_kb_init();
    fill(x, y, w, h, PG_BG);
    br_nvis = 0; br_ncols = 0;
    if (br.kbd) { br_draw_keyboard(x, y, w, h, focused); return; }
    int rows = (h - BR_HEAD) / BR_ROW;
    if (rows < 1) return;
    br_list_y = y + BR_HEAD; br_rows = rows;
    br_draw_sidebar(x, y, BR_SIDE_W, h, focused);
    fill(x + BR_SIDE_W, y, 1, h, BR_LINE);
    int cx = x + BR_SIDE_W + 1, cw = w - BR_SIDE_W - 1;
    fill(cx, y + BR_HEAD - 1, cw, 1, BR_LINE);
    br_draw_swap_chip(x + w - 8, y);
    char t[128];
    if (br.sel[0] == 0) {   /* search: one wide column of results */
        if (!br.qshown) return;
        br_cols[br_ncols++] = (typeof(br_cols[0])){1, cx, cw, 1};
        if (!br.swap && !br.pp) text_fit(&font_light19, cx + 24, y + (BR_HEAD - font_light19.height) / 2, br_title(1, t, sizeof t), BR_DIMTXT, cw - 40);
        br_draw_column(1, cx, br_list_y, cw, rows, 1, focused);
        return;
    }
    /* the path: the focused column, the ones before it, the selected folder's content after it */
    int last = br.depth + (br.depth == 0 || br_has_children(br.depth, br.sel[br.depth]) ? 1 : 0);
    if (last >= BR_LEVELS) last = BR_LEVELS - 1;
    int first = last - 2 < 1 ? 1 : last - 2, colw = cw / 3;
    int title_w = br.swap || br.pp ? colw - 20 : colw - 40;
    for (int k = first; k <= last; k++) {
        int x0 = cx + (k - first) * colw;
        if (k > first) fill(x0, y + BR_HEAD, 1, h - BR_HEAD, BR_LINE);
        br_cols[br_ncols++] = (typeof(br_cols[0])){k, x0, k == last ? w - (x0 - x) : colw, 0};
        br_title(k, t, sizeof t);
        int tx = x0 + 24;
        if (k == first && first > 1) {   /* columns scrolled out on the left: a chevron says so */
            line_aa(x0 + 14, y + BR_HEAD / 2 - 5, x0 + 9, y + BR_HEAD / 2, BR_DIMTXT); line_aa(x0 + 9, y + BR_HEAD / 2, x0 + 14, y + BR_HEAD / 2 + 5, BR_DIMTXT);
        }
        if (!((br.swap || br.pp) && k == last && k - first == 2)) text_fit(&font_light19, tx, y + (BR_HEAD - font_light19.height) / 2, t, k == br.depth ? BR_TXT : BR_DIMTXT, title_w);
        br_draw_column(k, x0, br_list_y, k == last ? colw : colw, rows, 0, focused);
    }
}

/* ---- the tick: listings that are missing, the preview once the selection rests ---- */
static void br_want(const char *path, int from, int n) {
    struct br_list *L = br_find(path, 1);
    int miss = -1;
    if (!L->have) miss = from;
    else {
        if (from >= L->total) return;
        if (from + n > L->total) n = L->total - from;
        for (int i = from; i < from + n; i++) if (!br_ent_at(L, i)) { miss = i; break; }
    }
    if (miss < 0) return;
    double t = now_s();
    if (t - L->asked < 0.6) return;   /* asked: wait for it (a lost reply is asked for again) */
    L->asked = t;
    live_cmd("br_list %s %d %d", path, miss - 8 < 0 ? 0 : miss - 8, 64);
}
static void brw_tick(double t) {
    if (!br.shown) return;
    if (br.kbd && !ui_focused_is(&vw_browser)) {   /* the focus went elsewhere: the keyboard closes */
        br.kbd = 0; ui_full_height(0); model_dirty = 1; }
    if (!br.nroot && t - br.on_at > 1.5) { live_cmd("br_on 1"); br.on_at = t; }
    for (int i = 0; i < br_nvis; i++) br_want(br_vis[i].path, br_vis[i].from, br_vis[i].n);
    if (br.pp) {   /* a plug-in's presets: the preset the cursor rests on loads (Auto Load) */
        if (!br.pv_dirty || t - br.pv_at < BR_PP_REST) return;
        struct br_ent *e = br_cur();
        if (!e && br.depth >= 1 && t - br.pv_at < 2) return;   /* its row has not arrived yet */
        br.pv_dirty = 0;
        if (!pp_autoload || !e || e->kind != 'p' || !(e->flags & 2)) return;
        char p[128], key[200]; br_ent_path(br.depth, e, p, sizeof p);
        snprintf(key, sizeof key, "%s %s", p, e->name);
        if (!strcmp(key, br.pp_sent)) return;   /* already asked for */
        live_cmd("pp_load %s %s", p, e->name);
        snprintf(br.pp_sent, sizeof br.pp_sent, "%s", key);
        return;
    }
    if (br.pv_dirty && t - br.pv_at > 0.15) {   /* preview what the selection rests on */
        struct br_ent *e = br_cur();
        if (!e && br.depth >= 1 && t - br.pv_at < 2) return;   /* its row has not arrived yet */
        br.pv_dirty = 0;
        char p[128] = "-";
        if (br.preview && e && (e->flags & 4)) br_ent_path(br.depth, e, p, sizeof p);
        if (!strcmp(p, "-") && !br.pv_sent[0]) return;
        if (strcmp(p, br.pv_sent)) { live_cmd("br_preview %s", p); snprintf(br.pv_sent, sizeof br.pv_sent, "%s", strcmp(p, "-") ? p : ""); }
    }
}

/* ---- the focused view's inputs ---- */
static void brw_wheel(int d, int shift) {
    if (br.kbd) { br_kb_move(d, shift); return; }
    int k = br.depth, step = shift ? (k == 0 ? br_side_rows : br_rows) * (d > 0 ? 1 : -1) : d;
    br_select(k, br.sel[k] + step);
}
static void brw_press(void) {
    if (br.kbd) { br.khw = 1; br_type(br.kcur); return; }
    br_activate();
}
static void brw_add(void) {   /* +: into (on the keyboard: Done) */
    if (br.kbd) { br_kbd(0, 0); return; }
    br_into();
}
static int brw_back(void) {   /* -: out of a column (on the keyboard: delete a character, on an empty query close) */
    if (br.kbd) {
        if (br.query[0]) { char q[64]; snprintf(q, sizeof q, "%s", br.query); q[strlen(q) - 1] = 0; br_set_query(q); }
        else br_kbd(0, 0);
        return 1;
    }
    return br_out();
}
static int br_hit_col(int x) {
    for (int c = 0; c < br_ncols; c++) if (x >= br_cols[c].x && x < br_cols[c].x + br_cols[c].w) return c;
    return -1;
}
static int br_hit_key(int x, int y) {
    for (int i = 0; i < br_nkb; i++)
        if (x >= br_kb[i].rx - 4 && x < br_kb[i].rx + br_kb[i].rw + 4 && y >= br_kb[i].ry - 4 && y < br_kb[i].ry + br_kb[i].rh + 4) return i;
    return -1;
}
static void br_tap(int level, int i) {   /* select; the same entry again soon after: load / open */
    double t = now_s();
    int twice = level == br.t_last_level && i == br.t_last_index && t - br.t_last < 0.45;
    br.t_last = twice ? 0 : t; br.t_last_level = level; br.t_last_index = i;
    if (level == 0 && i == 0) { br.sel[0] = 0; br.depth = 0; br_kbd(1, 0); return; }
    br_select(level, i);
    if (twice) br_activate();
}
static int brw_touch(int phase, int x, int y) {
    if (phase == 0) {
        if (br.t_on) return 0;   /* one finger */
        br.t_on = 1; br.t_moved = 0; br.t_key = -1; br.t_col = -1; br.t_field = 0; br.t_y0 = y;
        if (br.kbd) { br.t_key = br_hit_key(x, y); if (br.t_key >= 0) { model_dirty = 1; return 1; } }
        if (!br.kbd && x < BR_SIDE_W) {   /* the sidebar (t_col -2) and its search field */
            if (y < br_list_y) br.t_field = 1;
            else { br.t_col = -2; br.t_top0 = br.top[0]; }
            return 1;
        }
        if (y >= br_list_y) { br.t_col = br_hit_col(x); if (br.t_col >= 0) br.t_top0 = br.top[br_cols[br.t_col].level]; }
        return 1;
    }
    if (phase == 1) {
        if (br.t_key >= 0 || br.t_col == -1) return 1;
        int dy = y - br.t_y0;
        if (!br.t_moved && abs(dy) > 12) br.t_moved = 1;
        if (br.t_moved) {   /* the column follows the finger */
            int lv = br.t_col == -2 ? 0 : br_cols[br.t_col].level;
            br.top[lv] = br.t_top0 - (int)lround((double)dy / BR_ROW);
            br.follow[lv] = 0;
            model_dirty = 1;
        }
        return 1;
    }
    br.t_on = 0;
    if (br.t_key >= 0) { int k = br_hit_key(x, y); if (k == br.t_key) { br.kcur = k; br_type(k); } br.t_key = -1; model_dirty = 1; return 1; }
    if (br.t_moved) return 1;
    if (br.t_field) { if (!br.kbd) br_tap(0, 0); return 1; }
    if (y < br_list_y) return 1;
    int row = (y - br_list_y) / BR_ROW;
    if (br.t_col == -2) { int i = br.top[0] + row + 1; if (row < br_side_rows && i <= br.nroot) br_tap(0, i); }
    else if (br.t_col >= 0 && row < br_rows) {
        int lv = br_cols[br.t_col].level, i = br.top[lv] + row;
        if (i < br_count(lv)) br_tap(lv, i);
    }
    return 1;
}
enum { BRW_LOAD, BRW_LOADNEW, BRW_SEARCH, BRW_PREVIEW, BRW_PREV, BRW_NEXT, BRW_DONE, BRW_AUTOLOAD, BRW_CLOSE };
static int brw_actions(struct uiact *a, int max) {
    int n = 0;
#define BRW_ADD(i, on_, lbl) do { if (n < max) { a[n].id = i; a[n].arg = 0; a[n].on = on_; snprintf(a[n].label, sizeof a[n].label, "%s", lbl); n++; } } while (0)
    if (br.kbd) { BRW_ADD(BRW_DONE, 0, "Done"); if (!br.pp) BRW_ADD(BRW_PREVIEW, br.preview, "Preview"); return n; }
    struct br_ent *e = br_cur();
    if (br.pp) {   /* a plug-in's presets */
        if (e && (e->flags & 2) && !(e->flags & 1)) BRW_ADD(BRW_LOAD, 0, "Load");
        BRW_ADD(BRW_SEARCH, 0, "Search");
        BRW_ADD(BRW_AUTOLOAD, pp_autoload, "Auto Load");
        BRW_ADD(BRW_PREV, 0, "Previous"); BRW_ADD(BRW_NEXT, 0, "Next");
        BRW_ADD(BRW_CLOSE, 0, "Close");
        return n;
    }
    if (e && (e->flags & 2)) BRW_ADD(BRW_LOAD, 0, br.swap ? "Replace" : "Load");
    if (e && (e->flags & 2) && !br.swap) BRW_ADD(BRW_LOADNEW, 0, "Load to New Track");
    BRW_ADD(BRW_SEARCH, 0, "Search");
    BRW_ADD(BRW_PREVIEW, br.preview, "Preview");
    if (br.swap) { BRW_ADD(BRW_PREV, 0, "Previous"); BRW_ADD(BRW_NEXT, 0, "Next"); }
#undef BRW_ADD
    return n;
}
static void brw_action(int id, int arg) {
    (void)arg;
    switch (id) {
    case BRW_LOAD: br_load(); break;
    case BRW_LOADNEW: br_load_new(); break;
    case BRW_SEARCH: br.sel[0] = 0; br.depth = 0; br_kbd(1, 0); break;
    case BRW_DONE: br_kbd(0, 0); break;
    case BRW_PREVIEW:
        br.preview = !br.preview;
        if (!br.preview && br.pv_sent[0]) { live_cmd("br_preview -"); br.pv_sent[0] = 0; }
        else { br.pv_dirty = 1; br.pv_at = now_s(); }
        break;
    case BRW_PREV: live_cmd("br_step -1"); break;
    case BRW_NEXT: live_cmd("br_step 1"); break;
    case BRW_AUTOLOAD: pp_autoload = !pp_autoload; settings_save(); if (pp_autoload) { br.pv_dirty = 1; br.pv_at = now_s(); } break;
    case BRW_CLOSE: br_pp_end(1); break;
    }
}
static void brw_qlinks(struct uiql *q) {
    q[0].valid = !br.pp; q[0].col = 0xE6E6E6; q[0].v = br.vol;   /* (a plug-in's presets have no preview) */
    snprintf(q[0].name, sizeof q[0].name, "Preview Volume");
    snprintf(q[0].value, sizeof q[0].value, "%s", br.vol_text[0] ? br.vol_text : "-");
    if (br.kbd) return;
    int k = br.depth, n = br_count(k);
    q[1].valid = 1; q[1].col = 0xE6E6E6; q[1].v = n > 1 ? (double)br.sel[k] / (n - 1) : 0;
    snprintf(q[1].name, sizeof q[1].name, "Jump");
    struct br_ent *e = br_cur();
    const char *nm = k == 0 ? (br.sel[0] > 0 ? br.root[br.sel[0] - 1].name : "Search") : e ? e->name : "";
    char c = nm[0] >= 'a' && nm[0] <= 'z' ? nm[0] - 32 : nm[0];
    if (c && !(c >= 'A' && c <= 'Z')) c = '#';
    snprintf(q[1].value, sizeof q[1].value, "%c", c ? c : '-');
}
static void br_jump(int d) {   /* to the next / previous initial (a sorted list), else a page */
    int k = br.depth;
    struct br_list *L = k >= 1 ? br_level_list(k) : NULL;
    if (!L || !L->nlet) { br_select(k, br.sel[k] + d * (k == 0 ? 1 : br_rows)); return; }
    int t = 0;
    while (t + 1 < L->nlet && L->let_at[t + 1] <= br.sel[k]) t++;
    if (d > 0) { if (t + 1 < L->nlet) br_select(k, L->let_at[t + 1]); }
    else br_select(k, br.sel[k] > L->let_at[t] ? L->let_at[t] : t > 0 ? L->let_at[t - 1] : 0);
}
static void brw_qturn(int q, int d, int fine) {
    if (q == 0 && !br.pp) {
        br.vol += d * (fine ? 0.002 : 0.01); br.vol = br.vol < 0 ? 0 : br.vol > 1 ? 1 : br.vol;
        live_cmd("br_vol %.4f", br.vol); model_dirty = 1;
    } else if (q == 1 && !br.kbd) {   /* a letter every 3 detents */
        br.qacc += d;
        while (br.qacc >= 3) { br_jump(1); br.qacc -= 3; }
        while (br.qacc <= -3) { br_jump(-1); br.qacc += 3; }
    }
}
static void brw_enter(void) {
    br.shown = 1; br.on_at = now_s();
    live_cmd("br_on 1");
    br.pv_sent[0] = 0;
}
static void brw_leave(void) {
    br.shown = 0; br_nvis = 0;
    if (br.kbd) br_kbd(0, 0);
    br.swap = 0; br.pv_sent[0] = 0;
    if (br.pp) { br.pp = 0; br.nroot = 0; br.pp_sent[0] = 0; br_forget(1); memset(br.sel, 0, sizeof br.sel); memset(br.top, 0, sizeof br.top); br.depth = 0; }
    live_cmd("br_on 0");   /* the script stops the preview, ends Swap and closes a plug-in's presets */
}
static const char *brw_title(void) { return br.kbd ? "Search" : br.pp ? "Presets" : br.swap ? "Swap" : "Browser"; }

/* ---- keys (ui.c's table): Browse, Shift + Program Edit (Swap), Shift + - / + from any view ---- */
static void brw_open(void) {
    if (br.swap) { br.swap = 0; live_cmd("br_swap 0"); model_dirty = 1; }
    br_pp_end(0);
    ui_go(&vw_browser);
}
/* the device page's Presets (and Swap on such a plug-in): the Browser on the plug-in's own presets */
static void brw_presets(void) {
    if (!pg_presets_offered()) { ui_flash("No presets"); return; }
    if (!strcmp(xpre.state, "format") || !strcmp(xpre.state, "off")) { toast(xpre.msg[0] ? xpre.msg : "No presets"); return; }
    if (br.kbd) br_kbd(0, 0);
    if (br.swap) { br.swap = 0; live_cmd("br_swap 0"); }
    if (!br.pp) {
        br.pp = 1; br.nroot = 0; br_forget(0); br_forget(1);
        memset(br.sel, 0, sizeof br.sel); memset(br.top, 0, sizeof br.top); br.depth = 0; br.sel[0] = 1;
        br.query[0] = 0; br.qshown = 0;
        for (int j = 0; j < BR_LEVELS; j++) br.follow[j] = 1;
    }
    snprintf(br.pp_plugin, sizeof br.pp_plugin, "%s", xpre.plugin); snprintf(br.pp_preset, sizeof br.pp_preset, "%s", xpre.preset);
    snprintf(br.pp_state, sizeof br.pp_state, "ok"); br.pp_sent[0] = 0; br.pv_dirty = 0;
    ui_go(&vw_browser);
    live_cmd("pp_open %s", xdev.id);
    model_dirty = 1;
}
static void brw_swap(void) {
    if (!pg_have || !xdev.name[0]) { ui_flash("No device"); return; }
    if (pg_presets_offered() && (!strcmp(xpre.state, "ok") || !strcmp(xpre.state, "ask"))) { brw_presets(); return; }
    br_pp_end(0);
    br.swap = 1; snprintf(br.swap_name, sizeof br.swap_name, "%s", xdev.name);
    ui_go(&vw_browser);
    live_cmd("br_swap 1");
    model_dirty = 1;
}
static void brw_prev(void) { live_cmd("br_step -1"); }
static void brw_next(void) { live_cmd("br_step 1"); }

/* Help's "This view": control, what it does (touch and hardware) */
static const char *const brw_help[] = {
    "=Browser", "",
    "#On the screen", "",
    "Tap", "select an entry (and preview it)",
    "Tap twice", "a folder or a device with presets: open it; else load it",
    "Drag a column", "scroll it",
    "Search", "the field or the button: a keyboard; the results stay tappable",
    "Collections, Recents", "Live's colour tags; what was loaded from here",
    "#Wheel and keys", "",
    "Wheel", "the list (Shift: a page)",
    "Wheel press", "a folder or a device with presets: open it; else load it",
    "+", "into the folder or the results",
    "-", "out of the folder (from a search's folder: back to the results)",
    "Shift + Program Edit", "Swap: the Browser on the selected device's presets",
    "Shift + -", "the selected device's previous preset or sample (in every view)",
    "Shift + +", "the selected device's next preset or sample (in every view)",
    "#The keyboard", "",
    "Keys", "tap, or the wheel to a key and a press (Shift + wheel: a row)",
    "- and +", "- deletes a letter (none left: closes), + or Done closes",
    "#Q-Links", "",
    "Q-Links", "Preview Volume (Shift: fine), Jump: the next / previous initial",
    "#Action row", "",
    "Load", "load the entry, also a device that holds presets (its default; Swap: Replace)",
    "Load to New Track", "load it into a new MIDI or audio track after the selected one",
    "Search", "the keyboard",
    "Preview", "preview on selection on / off",
    "Previous, Next", "Swap: the previous / next preset in place",
    NULL};

/* the Browser on a plug-in's own presets (the device page's Presets) */
static const char *const brw_pp_help[] = {
    "=Presets", "",
    "#On the screen", "",
    "Tap", "select a preset: it loads into the device when the selection rests (Auto Load)",
    "Tap twice", "a folder: open it; a preset: load it now",
    "Drag a column", "scroll it",
    "Search", "the field or the button: a keyboard; names, authors, tags and folders are searched",
    "Folders", "the plug-in's own folders, then Authors and Tags where its presets name them",
    "Chip", "the plug-in and the preset it has (the gold dot marks it in the list)",
    "#Wheel and keys", "",
    "Wheel", "the list (Shift: a page); a preset loads once the wheel rests",
    "Wheel press", "a folder: open it; a preset: load it now",
    "+", "into the folder or the results",
    "-", "out of the folder; from the top: back to the device page",
    "Shift + -", "the device's previous preset (in every view)",
    "Shift + +", "the device's next preset (in every view)",
    "Undo", "a loaded preset is one step: <track>: Preset <name>",
    "#Q-Links", "",
    "Q-Link 2", "Jump: the next / previous initial",
    "#Action row", "",
    "Load", "load the selected preset now",
    "Search", "the keyboard",
    "Auto Load", "a resting selection loads (on), or only a press loads (off)",
    "Previous, Next", "the previous / next preset of the device",
    "Close", "back to the device page",
    "#Formats", "",
    "VST3, Audio Unit", "their presets; VST2 programs and banks (.fxp, .fxb) and NKS presets where the plug-in takes them",
    "Checked once", "the first VST2 or NKS preset of a plug-in version: how the plug-in takes them (a moment)",
    "Own formats", "Serum 2, Vital, Diva (VST3), Valhalla; Arturia's files (checked once like VST2 presets)",
    "VST2", "not possible in Live: use the VST3 or AU version of the plug-in",
    NULL};
static const char *const *brw_help_now(void) { return br.pp ? brw_pp_help : brw_help; }

static const struct viewdef vw_browser = {
    .help = brw_help, .help_now = brw_help_now,
    .name = "Browser", .key = "Browse", .pane = UI_UPPER,
    .draw = brw_draw, .touch = brw_touch, .wheel = brw_wheel, .press = brw_press,
    .actions = brw_actions, .action = brw_action, .qlinks = brw_qlinks, .qturn = brw_qturn,
    .enter = brw_enter, .leave = brw_leave, .back = brw_back, .add = brw_add, .tick = brw_tick, .title = brw_title,
};
