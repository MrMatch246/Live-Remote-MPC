/* autom.c: automation, what Live Remote knows and shows of it. Included by lrmpc.c after
 * overview.c (the song model) and before the views.
 *
 * Data (the script's automation.py):
 * - every track's automated parameters with Live's state (1 automated, 2 overridden): PB / PA / PE, PS;
 * - the parameter touched last on each track (AP): the one its lane shows, unless the lane is pinned;
 * - saved curves, exact as of the Set's last save (VH / VC, Live's breakpoints marked), asked for (ae) only when a lane
 *   shows them;
 * - what Live played while the MPC was connected (V) and the current values (VN).
 * A parameter is (track, pid): pid is its place in the track's flat list (mixer, then devices in Live's order).
 *
 * Automation Mode (Shift + Step Seq, the status bar's AUTO): a layer, like Live's A, over whatever is shown. In it the
 * Song's lanes draw each track's automation over its dimmed clips, the Track level one large lane with its parameter's
 * choice, and the Q-Link strip a small curve per slot. Toggling it never changes the view, level, focus or scroll.
 * Out of it the state marks stay everywhere (device page, Mixer, Q-Link strip): red automated, grey overridden. */

#define AM_MAX 2048          /* automated parameters of all tracks */
#define AM_CURVES 192        /* saved curves kept (least recently drawn go) */
#define AM_RED 0xFF5A4A      /* Live's automation red */
#define AM_GREY 0x9A9A9A     /* overridden */
struct am_par { int track, pid, state; uint32_t hash; char name[64]; };   /* name "Device|Parameter" */
static struct am_par am[AM_MAX]; static int nam;
static struct { int track, n, total; struct am_par p[512]; } am_stage = {-1, 0, 0};
static struct am_touch { int pid, state; uint32_t hash; char name[64]; } am_touched[MAX_TRACKS];
static struct { int on, pid; } am_pinned[MAX_TRACKS];
static int am_mode;          /* Automation Mode on */
static int am_gen;           /* counts arrivals (curves, values): what draws them compares it */
static int am_inited;
static void am_init(void) {
    if (am_inited) return;
    am_inited = 1;
    for (int i = 0; i < MAX_TRACKS; i++) { am_touched[i].pid = -1; am_pinned[i].on = 0; }
}
/* the entry of (track, pid) in the automated list, NULL: not automated (the list is sorted by track, then pid) */
static const struct am_par *am_find(int track, int pid) {
    int lo = 0, hi = nam - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        int c = am[m].track != track ? am[m].track - track : am[m].pid - pid;
        if (!c) return &am[m];
        if (c < 0) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}
static int am_state(int track, int pid) { const struct am_par *p = am_find(track, pid); return p ? p->state : 0; }
static void am_track_replace(int track, const struct am_par *p, int n) {   /* one track's list, kept sorted */
    int a = 0; while (a < nam && am[a].track < track) a++;
    int b = a; while (b < nam && am[b].track == track) b++;
    if (nam - (b - a) + n > AM_MAX) n = AM_MAX - (nam - (b - a));
    if (n < 0) n = 0;
    memmove(&am[a + n], &am[b], sizeof am[0] * (size_t)(nam - b));
    memcpy(&am[a], p, sizeof am[0] * (size_t)n);
    nam += n - (b - a);
}
/* current values (VN): (track, pid) -> value 0..1, open addressing */
#define AM_VALS 4096
static struct { int track, pid; float v; } am_vals[AM_VALS];
static int am_vals_used;
static unsigned am_vh(int track, int pid) { return ((unsigned)track * 2654435761u ^ (unsigned)pid * 40503u) % AM_VALS; }
static float am_value(int track, int pid) {   /* -1: not known */
    if (!am_vals_used) return -1;
    for (unsigned k = am_vh(track, pid), n = 0; n < AM_VALS; k = (k + 1) % AM_VALS, n++) {
        if (!am_vals[k].track) return -1;
        if (am_vals[k].track == track + 1 && am_vals[k].pid == pid) return am_vals[k].v;
    }
    return -1;
}
static int am_state(int track, int pid);
/* a current value; 1: it changed and a lane draws it (overridden, not automated: an automation's own values are not) */
static int am_value_set(int track, int pid, float v) {
    unsigned k = am_vh(track, pid);
    for (unsigned n = 0; n < AM_VALS; k = (k + 1) % AM_VALS, n++) {
        if (am_vals[k].track == track + 1 && am_vals[k].pid == pid) {
            if (am_vals[k].v == v) return 0;
            am_vals[k].v = v; am_gen++;
            return am_state(track, pid) != 1;
        }
        if (!am_vals[k].track) {
            if (am_vals_used > AM_VALS * 3 / 4) return 0;
            am_vals[k].track = track + 1; am_vals[k].pid = pid; am_vals[k].v = v; am_vals_used++; am_gen++;
            return 1;
        }
    }
    return 0;
}
/* ---- saved curves (VH / VC) ---- */
struct am_curve { int track, pid, n, got, ok; uint32_t hash; double asked, used, ok_t; float *t, *v; uint8_t *have; };
/* have[i]: bit 0 the point came, bit 1 it is one of Live's breakpoints (the others are a curved segment's pieces) */
#define AM_HAVE 1
#define AM_BP 2
static struct am_curve am_curves[AM_CURVES];
static struct am_curve *am_curve_slot(int track, int pid, int create) {
    int lru = 0;
    for (int i = 0; i < AM_CURVES; i++) {
        if (am_curves[i].hash && am_curves[i].track == track && am_curves[i].pid == pid) return &am_curves[i];
        if (am_curves[i].used < am_curves[lru].used) lru = i;
    }
    if (!create) return NULL;
    struct am_curve *c = &am_curves[lru];
    free(c->t); free(c->v); free(c->have);
    memset(c, 0, sizeof *c);
    c->track = track; c->pid = pid;
    return c;
}
/* the saved curve of (track, pid) when it is all here; asks for it (again after 2 s) when not */
static const struct am_curve *am_curve(int track, int pid, uint32_t hash) {
    if (!hash) return NULL;
    struct am_curve *c = am_curve_slot(track, pid, 0);
    double t = now_s();
    if (c && c->hash == hash) {
        c->used = t;
        if (c->n > 0 && c->got >= c->n) return c;
    }
    if (!c || c->hash != hash || t - c->asked > 2) {
        if (!c) { c = am_curve_slot(track, pid, 1); c->hash = hash; c->n = -1; }
        else if (c->hash != hash) { free(c->t); free(c->v); free(c->have); c->t = c->v = NULL; c->have = NULL; c->hash = hash; c->n = -1; c->got = 0; }
        c->asked = t; c->used = t;
        live_cmd("ae %d %d %u", track, pid, hash);
    }
    return NULL;
}
static void am_vh_line(char *l) {   /* VH <track> <pid> <hash> <n> <ok> */
    int track, pid, n, ok; unsigned hash;
    if (sscanf(l + 3, "%d %d %u %d %d", &track, &pid, &hash, &n, &ok) != 5 || track < 0 || track >= MAX_TRACKS || n < 0 || n > 100000) return;
    struct am_curve *c = am_curve_slot(track, pid, 0);
    if (!c || c->hash != hash || !hash) return;   /* not asked for (or another version since) */
    free(c->t); free(c->v); free(c->have);
    c->n = n; c->got = 0; c->ok = ok; c->ok_t = tp.pos;
    c->t = calloc((size_t)(n ? n : 1), sizeof(float)); c->v = calloc((size_t)(n ? n : 1), sizeof(float));
    c->have = calloc((size_t)(n ? n : 1), 1);
    if (!c->t || !c->v || !c->have) { free(c->t); free(c->v); free(c->have); c->t = c->v = NULL; c->have = NULL; c->n = -1; return; }
    if (!n) model_dirty = 1;
}
static void am_vc_line(char *l) {   /* VC <track> <pid> <hash> <i0> <t>:<v>[b] ... (b: a breakpoint) */
    int track, pid, i0, f, g; unsigned hash; float t, v;
    if (sscanf(l + 3, "%d %d %u %d %n", &track, &pid, &hash, &i0, &f) < 4) return;
    struct am_curve *c = am_curve_slot(track, pid, 0);
    if (!c || c->hash != hash || c->n <= 0 || i0 < 0) return;
    char *q = l + 3 + f;
    for (int i = i0; i < c->n && sscanf(q, "%f:%f%n", &t, &v, &g) == 2; i++, q += g) {
        c->t[i] = (float)fin(t); c->v[i] = (float)fin(v);
        if (!c->have[i]) c->got++;
        c->have[i] = AM_HAVE | (q[g] == 'b' ? AM_BP : 0);
        if (q[g] == 'b') g++;
    }
    if (c->got >= c->n) { model_dirty = 1; am_gen++; }
}
static double am_curve_at(const struct am_curve *c, double t) {   /* the polyline's value at song time t */
    if (!c || c->n <= 0) return -1;
    if (t <= c->t[0]) return c->v[0];
    int lo = 0, hi = c->n - 1;
    if (t >= c->t[hi]) return c->v[hi];
    while (hi - lo > 1) { int m = (lo + hi) / 2; if (c->t[m] <= t) lo = m; else hi = m; }
    double dt = c->t[hi] - c->t[lo];
    return dt > 0 ? c->v[lo] + (c->v[hi] - c->v[lo]) * (t - c->t[lo]) / dt : c->v[hi];
}

/* ---- lines ---- */
static void am_list_line(char *l) {   /* PB <track> <n> / PA <track> <pid> <state> <hash> <device>|<name> / PE <track> / PS */
    am_init();
    int tr, pid, st, f, g; unsigned hash;
    if (l[1] == 'B' && sscanf(l + 3, "%d", &tr) == 1) { am_stage.track = tr; am_stage.n = 0; }
    else if (l[1] == 'A' && sscanf(l + 3, "%d %d %d %n", &tr, &pid, &st, &f) >= 3 && tr == am_stage.track && pid >= 0) {
        char *rest = l + 3 + f;
        hash = 0;
        if (sscanf(rest, "%u %n", &hash, &g) >= 1 && rest[0] >= '0' && rest[0] <= '9') rest += g; else hash = 0;   /* an older line: no hash */
        if (st && am_stage.n < (int)(sizeof am_stage.p / sizeof am_stage.p[0])) {
            struct am_par *p = &am_stage.p[am_stage.n++];
            p->track = tr; p->pid = pid; p->state = st; p->hash = hash;
            snprintf(p->name, sizeof p->name, "%s", rest);
        }
    } else if (l[1] == 'E' && sscanf(l + 3, "%d", &tr) == 1 && tr == am_stage.track && tr >= 0 && tr < MAX_TRACKS) {
        for (int i = 1; i < am_stage.n; i++)   /* sorted by pid (the script sends them so) */
            for (int k = i; k > 0 && am_stage.p[k - 1].pid > am_stage.p[k].pid; k--) { struct am_par x = am_stage.p[k]; am_stage.p[k] = am_stage.p[k - 1]; am_stage.p[k - 1] = x; }
        int a = 0; while (a < nam && am[a].track < tr) a++;
        int b = a; while (b < nam && am[b].track == tr) b++;
        int same = b - a == am_stage.n && !memcmp(&am[a], am_stage.p, sizeof am[0] * (size_t)am_stage.n);
        am_stage.track = -1;
        if (same) return;   /* resent as it was: nothing to draw */
        for (int i = 0; i < am_stage.n; i++) {   /* a new save of a curve: what was seen before it is in it */
            const struct am_par *o = am_find(tr, am_stage.p[i].pid);
            if (o && o->hash != am_stage.p[i].hash) { struct m_series *se = series_get(tr, am_stage.p[i].pid, 0); if (se) se->n = 0; }
        }
        am_track_replace(tr, am_stage.p, am_stage.n);
        for (int i = 0; i < am_stage.n; i++)   /* the touched one's state and curve follow the list */
            if (am_touched[tr].pid == am_stage.p[i].pid) { am_touched[tr].state = am_stage.p[i].state; am_touched[tr].hash = am_stage.p[i].hash; }
        if (am_touched[tr].pid >= 0 && !am_find(tr, am_touched[tr].pid)) am_touched[tr].state = 0;
        model_dirty = 1;
    } else if (l[1] == 'S' && sscanf(l + 3, "%d %n", &tr, &f) >= 1) {
        char *q = l + 3 + f;
        while (sscanf(q, "%d:%d%n", &pid, &st, &g) == 2) {
            for (int i = 0; i < nam; i++) if (am[i].track == tr && am[i].pid == pid) am[i].state = st;
            if (tr >= 0 && tr < MAX_TRACKS && am_touched[tr].pid == pid) am_touched[tr].state = st;
            q += g;
        }
        model_dirty = 1;
    }
}
/* AP <track> <pid> <state> <hash> <device>|<name>: touched on the MPC or in Live's window: the track's lane shows it
 * (unless pinned) */
static void am_ap_line(char *l) {
    am_init();
    int tr, pid, st = 0, f = 0; unsigned hash = 0;
    if (sscanf(l + 3, "%d %d %n", &tr, &pid, &f) < 2 || tr < 0 || tr >= MAX_TRACKS || pid < 0) return;
    char *rest = l + 3 + f; int g = 0;
    if (sscanf(rest, "%d %u %n", &st, &hash, &g) >= 2) rest += g; else { st = am_state(tr, pid); hash = 0; rest = (char *)""; }
    struct am_touch *t = &am_touched[tr];
    t->pid = pid; t->state = st; t->hash = hash;
    snprintf(t->name, sizeof t->name, "%s", rest);
    if (am_mode) model_dirty = 1;
}
static void am_rz_line(char *l) {   /* RZ <1|0> <name>: a reset's answer */
    int ok = l[3] == '1';
    const char *name = l[4] == ' ' ? l + 5 : "";
    char b[96];
    if (ok) snprintf(b, sizeof b, "Reset: %s", name);
    else snprintf(b, sizeof b, "No default: %s", name[0] && strcmp(name, "-") ? name : "this parameter");
    toast(b);
}

/* ---- what a track shows ---- */
/* struct am_shown: overview.c */
/* a parameter has automation to show: automated or overridden in Live (its saved curve comes with that), or values
 * Live is writing now (a pass, a take with Auto Arm) before its state says so */
static int am_has_data(int track, int pid) {
    if (am_state(track, pid)) return 1;
    struct m_series *se = series_get(track, pid, 0);
    return tp.rec && se && se->n > 0;   /* while Live records (after it, Live's state says whether it stayed) */
}
/* the parameter a track's lane shows (never one without automation): pinned (Track level's choice,
 * shown even without automation), else the one touched last when it has automation, else the track's first automated
 * one (the mixer's first, as Live lists them), else one being written; pid -1: nothing to show */
static struct am_shown am_shown_of(int track) {
    am_init();
    struct am_shown s = {-1, 0, 0, ""};
    if (track < 0 || track >= MAX_TRACKS) return s;
    int pid = am_pinned[track].on ? am_pinned[track].pid : -1;
    if (pid < 0 && am_touched[track].pid >= 0 && am_has_data(track, am_touched[track].pid)) pid = am_touched[track].pid;
    if (pid < 0) for (int i = 0; i < nam; i++) if (am[i].track == track) { pid = am[i].pid; break; }
    if (pid < 0 && tp.rec) for (int i = 0; i < nseries; i++) if (series[i].track == track && series[i].n) { pid = series[i].pid; break; }
    if (pid < 0) return s;
    s.pid = pid;
    const struct am_par *p = am_find(track, pid);
    if (p) { s.state = p->state; s.hash = p->hash; s.name = p->name; }
    else if (am_touched[track].pid == pid) { s.state = am_touched[track].state; s.hash = am_touched[track].hash; s.name = am_touched[track].name[0] ? am_touched[track].name : "Parameter"; }
    else if (pid == 0) s.name = "Mixer|Track Volume";
    else s.name = "Parameter";
    return s;
}
/* the lane draws anything at all */
static int am_shows(int track, struct am_shown s) { return s.pid >= 0 && am_has_data(track, s.pid); }
static const char *am_param_name(const char *dev_name) { const char *b = strchr(dev_name, '|'); return b ? b + 1 : dev_name; }
/* the track's next / previous automated parameter, chosen for its lane (pinned); 0: none other */
static int am_step(int track, int d) {
    if (track < 0 || track >= MAX_TRACKS) return 0;
    struct am_shown s = am_shown_of(track);
    int ids[512], n = 0;
    for (int i = 0; i < nam && n < 512; i++) if (am[i].track == track) ids[n++] = am[i].pid;
    if (!n || (n == 1 && ids[0] == s.pid)) return 0;
    int k = -1;
    for (int i = 0; i < n; i++) if (ids[i] == s.pid) k = i;
    if (k < 0) k = d > 0 ? -1 : n;   /* the shown one is not automated: from the start / end */
    k = ((k + d) % n + n) % n;
    am_pinned[track].on = 1; am_pinned[track].pid = ids[k];
    model_dirty = 1;
    return 1;
}
static int am_pin_on(int track) { return track >= 0 && track < MAX_TRACKS && am_pinned[track].on; }
static void am_pin_toggle(int track) {
    if (track < 0 || track >= MAX_TRACKS) return;
    if (am_pinned[track].on) am_pinned[track].on = 0;
    else { int pid = am_shown_of(track).pid; if (pid < 0) return; am_pinned[track].on = 1; am_pinned[track].pid = pid; }
    model_dirty = 1;
}
static void am_forget_track(int track) {   /* a track that went (tracks_remapped): its lane's choices go too */
    if (track < 0 || track >= MAX_TRACKS) return;
    am_touched[track].pid = -1; am_pinned[track].on = 0;
}

/* ---- drawing ---- */
static void am_hatch(int x0, int y, int x1, int h, uint32_t c) {   /* "not as saved": diagonal stripes */
    if (x0 < clx0) x0 = clx0; if (x1 > clx1) x1 = clx1;
    int ya = y < cly0 ? cly0 : y, yb = y + h > cly1 ? cly1 : y + h;
    for (int yy = ya; yy < yb; yy++)
        for (int xx = x0; xx < x1; xx++)
            if (((xx + yy) & 7) == 0) canvas[yy][xx] = blend(canvas[yy][xx], c, 150);
    if (x1 > x0 && yb > ya) mark(x0, ya, x1, yb);
}
static void am_seg(double x0, double y0, double x1, double y1, uint32_t c, int thick) {   /* cut to the clip box */
    if (x1 < x0) { double t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    if (x1 < clx0 || x0 > clx1) return;
    if (x0 < clx0 - 2 && x1 > x0) { y0 += (y1 - y0) * (clx0 - 2 - x0) / (x1 - x0); x0 = clx0 - 2; }
    if (x1 > clx1 + 2 && x1 > x0) { y1 = y0 + (y1 - y0) * (clx1 + 2 - x0) / (x1 - x0); x1 = clx1 + 2; }
    line_aa(x0, y0, x1, y1, c);
    if (thick) line_aa(x0, y0 + 1, x1, y1 + 1, c);
}
/* the saved stretch from breakpoint i on (to i + 1; the last: to the end) may differ from what Live plays: the curve
 * disagreed at the playhead there (ok 0), or a value Live played there is far from it */
static int am_unsure(const struct am_curve *c, const struct m_series *se, int use_seen, int i) {
    double a = c->t[i], b = i + 1 < c->n ? c->t[i + 1] : 1e12;
    if (c->ok == 0 && c->ok_t >= a && c->ok_t <= b) return 1;
    if (use_seen) for (int k = 0; k < se->n; k++)
        if (se->t[k] >= a && se->t[k] <= b && fabs((i + 1 < c->n ? am_curve_at(c, se->t[k]) : c->v[i]) - se->v[k]) > 0.03) return 1;
    return 0;
}
/* a lane: the automation of (track, s) between song times t0 and t1 in the box x, y, w, h, the box's height its range,
 * drawn over what is under it (the clips, as Live's lane in the track's own row). Saved curve, what Live played since
 * (solid; it replaces the saved stretch it covers), stretches that may differ from the save hatched; no automation:
 * nothing. thick: Track level's lane (with Live's breakpoints). */
static void am_draw_lane(int track, struct am_shown s, int x, int y, int w, int h, double t0, double t1, int thick) {
    if (w < 4 || h < 4 || t1 <= t0) return;
    double ppb = w / (t1 - t0);
    int top = y + (thick ? 6 : 3), hh = h - (thick ? 12 : 6);
    if (hh < 2) hh = 2;
#define AM_Y(v) (top + (int)lround((1.0 - (v)) * hh))
#define AM_X(t) (x + (int)lround(((t) - t0) * ppb))
    if (!am_shows(track, s)) return;   /* no automation: nothing */
    float cur = am_value(track, s.pid);
    uint32_t col = s.state == 2 ? AM_GREY : AM_RED;
    const struct am_curve *c = am_curve(track, s.pid, s.hash);
    struct m_series *se = series_get(track, s.pid, 0);
    int use_seen = se && se->n && !(c && c->ok == 2);   /* ok 2: saved without its range (units unknown): never compared */
    /* a point seen far from the saved curve makes the saved stretch around it (between its breakpoints) unsure */
    if (c) {
        for (int i = 0; i + 1 < c->n; i++) {
            double a = c->t[i], b = c->t[i + 1];
            if (b < t0 || a > t1) continue;
            int xa = AM_X(a), xb = AM_X(b);
            if (am_unsure(c, se, use_seen, i)) { am_hatch(xa < x ? x : xa, top, xb > x + w ? x + w : xb, hh, 0x7A7A7A); continue; }
            am_seg(xa, AM_Y(c->v[i]), xb, AM_Y(c->v[i + 1]), col, thick);   /* what was seen there: drawn over it, below */
        }
        if (c->n > 0 && c->t[c->n - 1] < t1) {   /* after the last breakpoint: its value */
            int xa = AM_X(c->t[c->n - 1]); if (xa < x) xa = x;
            int yy = AM_Y(c->v[c->n - 1]);
            if (am_unsure(c, se, use_seen, c->n - 1)) am_hatch(xa, top, x + w, hh, 0x7A7A7A);
            else fill(xa, yy, x + w - xa, thick ? 2 : 1, col);
        }
        if (thick) {   /* Live's breakpoints: small rings on the curve, where they are apart enough to tell */
            int last = -100;
            for (int i = 0; i < c->n; i++) {
                if (!(c->have[i] & AM_BP) || c->t[i] < t0 || c->t[i] > t1) continue;
                int xx = AM_X(c->t[i]);
                if (xx - last < 7) continue;
                if (am_unsure(c, se, use_seen, i) && (i == 0 || am_unsure(c, se, use_seen, i - 1))) continue;   /* hatched around it */
                circle(xx, AM_Y(c->v[i]), 4.5, col, 1.6);
                last = xx;
            }
        }
    } else if (!s.hash || (am_curve_slot(track, s.pid, 0) && am_curve_slot(track, s.pid, 0)->n == 0)) {
        am_hatch(x, top, x + w, hh, 0x7A7A7A);   /* automated since the save: not known but where it was seen */
    }
    if (se && se->n && (use_seen || !c)) {   /* what Live played (or what a pass recorded) */
        int px = -1, py = 0; double pt = -1;
        for (int k = 0; k < se->n; k++) {
            int xx = AM_X(se->t[k]), yy = AM_Y(se->v[k]);
            if (px >= 0 && se->t[k] - pt < 2) am_seg(px, py, xx, yy, col, thick);
            else if (xx >= x && xx < x + w) fill(xx - 1, yy - 1, 3, 3, col);
            px = xx; py = yy; pt = se->t[k];
        }
    }
    if (s.state == 2 && cur >= 0) {   /* overridden: the value it is held at, dashed, as Live */
        int yy = AM_Y(cur);
        for (int xx = x; xx < x + w; xx += 10) fill(xx, yy, xx + 6 > x + w ? x + w - xx : 6, thick ? 2 : 1, 0xE0E0E0);
    }
#undef AM_X
#undef AM_Y
}
/* a lane's parameter name in the Song: a small label at the clip area's left edge (x, the row's top y, its height h),
 * a subtle dark backing so it reads over the clips, the curve and the hatching and hides little of them; red automated,
 * grey overridden */
static void am_lane_label(struct am_shown s, int x, int y, int h) {
    const char *pn = am_param_name(s.name);
    int tw = text_width(&font_light13, pn); if (tw > 160) tw = 160;
    int lh = font_light13.height + 2; if (lh > h) lh = h;
    int ly = h > 34 ? y + 2 : y + (h - lh) / 2;   /* a tall lane: at its top, as the Track level's */
    blend_fill(x, ly, tw + 10, lh, 0x121212, 185);
    text_fit(&font_light13, x + 5, ly + (lh - font_light13.height) / 2, pn, s.state == 1 ? 0xFFB8AC : 0xC8C8C8, tw);
}
/* the state mark of a control: red automated, grey overridden (Live's colours); nothing without automation */
static void am_mark(int cx, int cy, int state, int r) {
    if (state) circle(cx, cy, r, state == 2 ? AM_GREY : AM_RED, 0);
}
/* Live's Re-Enable Automation symbol (a turning arrow), size s */
static void am_reenable_icon(int cx, int cy, int s, uint32_t c) {
    double r = s / 2.0;
    for (int k = 0; k < 22; k++) {
        double a0 = 0.6 + k * 0.23, a1 = a0 + 0.23;
        line_aa(cx + r * cos(a0), cy - r * sin(a0), cx + r * cos(a1), cy - r * sin(a1), c);
    }
    double ax = cx + r * cos(0.6), ay = cy - r * sin(0.6);   /* the head at the start of the arc */
    line_aa(ax, ay, ax + 1, ay - 6, c); line_aa(ax, ay, ax - 6, ay - 2, c);
}
static void am_mode_set(int on) {
    am_init();
    if (am_mode == !!on) return;
    am_mode = !!on;
    model_dirty = 1;
}
/* a new structure: every track index follows its track (map: old -> new, -1 gone) */
static void am_remap(const int *map, int oldn) {
    am_init();
    int w = 0;
    for (int i = 0; i < nam; i++) {
        int n = am[i].track < oldn ? map[am[i].track] : -1;
        if (n >= 0) { am[w] = am[i]; am[w].track = n; w++; }
    }
    nam = w;
    for (int i = 1; i < nam; i++)
        for (int k = i; k > 0 && (am[k - 1].track > am[k].track || (am[k - 1].track == am[k].track && am[k - 1].pid > am[k].pid)); k--) {
            struct am_par x = am[k]; am[k] = am[k - 1]; am[k - 1] = x;
        }
    static struct am_touch tch[MAX_TRACKS]; static __typeof__(am_pinned) pin;
    memcpy(tch, am_touched, sizeof tch); memcpy(pin, am_pinned, sizeof pin);
    for (int i = 0; i < MAX_TRACKS; i++) { am_touched[i].pid = -1; am_pinned[i].on = 0; }
    for (int o = 0; o < oldn && o < MAX_TRACKS; o++) if (map[o] >= 0 && map[o] < MAX_TRACKS) { am_touched[map[o]] = tch[o]; am_pinned[map[o]] = pin[o]; }
    for (int i = 0; i < AM_CURVES; i++)
        if (am_curves[i].hash) {
            int n = am_curves[i].track < oldn ? map[am_curves[i].track] : -1;
            if (n >= 0) am_curves[i].track = n; else am_curves[i].hash = 0;
        }
    memset(am_vals, 0, sizeof am_vals); am_vals_used = 0;   /* VN comes again within a third of a second */
}
/* (track, pid) as a lane shows it: its state and saved curve from the list (or the touched entry) */
static struct am_shown am_shown_pid(int track, int pid) {
    am_init();
    struct am_shown s = {pid, 0, 0, "Parameter"};
    const struct am_par *p = am_find(track, pid);
    if (p) { s.state = p->state; s.hash = p->hash; s.name = p->name; }
    else if (track >= 0 && track < MAX_TRACKS && am_touched[track].pid == pid) { s.state = am_touched[track].state; s.hash = am_touched[track].hash; }
    return s;
}
/* a point Live played changes what a lane draws: no saved curve here, or it differs from it (ok 2: never) */
static int am_point_matters(int track, int pid, double t, float v) {
    struct am_curve *c = am_curve_slot(track, pid, 0);
    if (!c || c->n <= 0 || c->got < c->n) return 1;
    if (c->ok == 2) return 0;
    return fabs(am_curve_at(c, t) - v) > 0.03;
}
