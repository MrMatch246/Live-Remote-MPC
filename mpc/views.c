/* views.c: the Clip view's audio editor (view_clip.c's Audio tab: waveform, warp markers, loop, start / end) and the
 * selected track's routing from Live (view_io.c draws it). Included by lrmpc.c after pianoroll.c. */

/* the selected track's routing: input / output type and channel (IT IC OT OC), monitoring, arm */
#define IO_MAX 96
static struct { int track, mon, arm; struct { int cur, n; char name[IO_MAX][40]; } f[4]; } io = {-1, -1, -1};
static void io_line(char *l) {
    if (l[1] == 'O') { sscanf(l + 3, "%d %d %d", &io.track, &io.mon, &io.arm); return; }
    int k = l[0] == 'I' ? (l[1] == 'T' ? 0 : 1) : (l[1] == 'T' ? 2 : 3), f = 0;
    if (sscanf(l + 3, "%d %n", &io.f[k].cur, &f) < 1) return;
    io.f[k].n = 0;
    for (char *q = l + 3 + f; *q && io.f[k].n < IO_MAX;) {
        char *e = strchr(q, '|'); int len = e ? (int)(e - q) : (int)strlen(q);
        snprintf(io.f[k].name[io.f[k].n++], sizeof io.f[k].name[0], "%.*s", len, q);
        if (!e) break;
        q = e + 1;
    }
    model_dirty = 1;   /* Track I/O (view_io.c) */
}

/* ---- Clip ---- */
static void cv_changed(void);   /* what the audio editor shows changed: its damage is drawn (view_clip.c) */
static int cv_track = -1; static double cv_start = -1;   /* the clip shown */
static int cv_marker = -1, cv_carry; static double cv_move;   /* selected warp marker, carried move (placed by a press) */
static struct m_clip *cv_clip(void) {
    for (int k = 0; k < song.nc; k++) if (song.c[k].track == cv_track && song.c[k].start == cv_start) return &song.c[k];
    return NULL;
}
static struct m_audio *cv_audio(void) {
    for (int k = 0; k < naudio; k++) if (audio[k].track == cv_track && audio[k].start == cv_start) return &audio[k];
    return NULL;
}
static void cv_pick(void) {   /* the selected audio clip, else the selected track's audio clip nearest the playhead */
    struct m_clip *c = ta_selected_clip();
    if (c && (c->track != tp.sel || c->midi)) c = NULL;   /* a clip on another track, or a MIDI one, does not count */
    double best = 1e18;
    if (!c) for (int k = 0; k < song.nc; k++) {
        if (song.c[k].track != tp.sel || song.c[k].midi) continue;
        double d = tp.pos < song.c[k].start ? song.c[k].start - tp.pos : tp.pos >= song.c[k].end ? tp.pos - song.c[k].end + 1e-9 : 0;
        if (d < best) { best = d; c = &song.c[k]; }
    }
    cv_track = c ? c->track : -1; cv_start = c ? c->start : -1; cv_marker = -1; cv_carry = 0; cv_move = 0;
}
/* the clip's own time per song beat: beats (warped), seconds at the tempo (unwarped: Live keeps its markers in seconds) */
static double cv_rate(void) {
    struct m_audio *au = cv_audio();
    return au && !au->warping ? 60.0 / (tp.tempo > 0 ? tp.tempo : 120) : 1.0;
}
/* the song's beat of clip time t (the ruler in the song's bars, the start marker on the clip's place) */
static double cv_song(const struct m_clip *c, double t) { return c->start + (t - c->start_marker) / cv_rate(); }
static void cv_range(struct m_clip *c, double *a, double *b) {   /* clip time shown: start marker .. end, with the loop */
    *a = c->start_marker; *b = c->start_marker + (c->end - c->start) * cv_rate();
    if (c->looping) { if (c->loop_start < *a) *a = c->loop_start; if (c->loop_end > *b) *b = c->loop_end; }
    double m = (*b - *a) * 0.06; *a -= m; *b += m;   /* the clip's own region; the rest of a long recording stays off screen */
}
static void cv_commit(void) {   /* the carried warp marker goes to Live */
    struct m_audio *au = cv_audio();
    if (au && cv_marker >= 0 && cv_marker < au->nm && fabs(cv_move) > 1e-6)
        live_cmd("warp_move %d %.4f %.5f %.5f", cv_track, cv_start, au->bt[cv_marker], cv_move);
    cv_move = 0; cv_carry = 0; cv_changed();
}
/* Audio clips: the waveform with Live's warp markers (the Clip tab edits the loop and start / end). A tap or the wheel
 * picks a marker, a drag carries it (to the grid), the wheel press picks it up and places it, Erase deletes it, Add
 * adds one. A carried marker goes to Live when it is placed or the finger lifts. */
#define CV_RULER 30
static double cv_a, cv_b;   /* the clip time on screen (frozen while a finger carries a marker) */
static int cv_grab;          /* a finger holds the selected marker */
static double cv_grab_beat;  /* where the finger started (clip time) */
static double cv_ppb(void) { return SW / (cv_b - cv_a); }
static int cv_x(double t) { return (int)((t - cv_a) * cv_ppb()); }
static double cv_grid(void) {   /* 1/16 note, coarser when zoomed out; Shift: 1/64 */
    double g = ui_shift_now() ? 1.0 / 16 : 0.25; while (g * cv_ppb() < 14 && g < 4) g *= 2; return g;
}
/* the playhead's column in clip time (following the loop); 0: not in the clip or not on screen */
static int cv_ph_x(const struct m_clip *c, int *px) {
    if (!c || !(tp.pos >= c->start && tp.pos < c->end)) return 0;
    double t = c->start_marker + (tp.pos - c->start) * cv_rate();
    if (c->looping && t >= c->loop_end && c->loop_end > c->loop_start) t = c->loop_start + fmod(t - c->loop_end, c->loop_end - c->loop_start);
    double x = (t - cv_a) * cv_ppb();
    if (!(x > -1e6 && x < 1e6)) return 0;
    *px = (int)x;
    return *px >= 0 && *px < SW;
}
/* a warp marker as drawn: its column, width and colour (the selected one where it is carried to) */
struct cv_look { int x, w, col; };
static struct cv_look cv_marker_look(const struct m_audio *au, int k) {
    struct cv_look l;
    double bt = au->bt[k] + (k == cv_marker ? cv_move : 0), x = (bt - cv_a) * cv_ppb();
    int sel = k == cv_marker;
    l.x = (int)(x > 1e6 ? 1e6 : x < -1e6 ? -1e6 : x); l.w = sel ? 3 : 2;
    l.col = (int)(sel ? (cv_carry || cv_grab ? ACCENT : 0xFFFFFF) : 0xE0C060);
    return l;
}
static void cv_snapshot(void);
static void draw_clip_view(void) {
    int y0 = LOWER_Y, h = STATUS_Y - LOWER_Y;
    fill(0, y0, SW, h, 0x1E1E1E);
    struct m_clip *c = cv_clip();
    if (!c) { if (!ui_region_on) cv_snapshot(); return; }
    struct m_audio *au = cv_audio();
    if (!cv_grab) cv_range(c, &cv_a, &cv_b);
    double ppb = cv_ppb(), a = cv_a, b = cv_b;
    int wy = y0 + CV_RULER, wh = h - CV_RULER;
    /* ruler: the song's bars (clip time t is song beat cv_song(t)) */
    fill(0, y0, SW, CV_RULER, 0x161616);
    double rate = cv_rate(), bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, sa = cv_song(c, a), sbeat = cv_song(c, b);
    int step = 1; while (ppb * rate * bl * step < 60 && step < 65536) step *= 2;   /* bounded: a broken zoom must not hang */
    for (int bar = (int)floor(sa / bl) / step * step; bar * bl < sbeat; bar += step) {
        if (bar < 0) continue;
        int x = cv_x(c->start_marker + (bar * bl - c->start) * rate); if (x < 0) continue;
        char sb[12]; snprintf(sb, sizeof sb, "%d", bar + 1);
        fill(x, y0 + CV_RULER - 6, 1, 6, 0x5A5A5A); text(&font_small, x + 3, y0 + 3, sb, 0x8A8A8A);
    }
    /* the content over the whole clip time: a temporary clip that starts at the view's left edge */
    fill(0, wy, SW, wh, shade(c->color, 14));
    /* (the content is drawn in beats: an unwarped clip's seconds on screen are beats at the tempo) */
    struct m_clip tmp = *c; tmp.looping = 0; tmp.start_marker = a; tmp.end = tmp.start + (b - a) / rate;
    double keep = ta_start; ta_start = tmp.start;
    {   /* the grid (what drags snap to) */
        double gg = cv_grid();
        for (double gb = ceil(a / gg) * gg; gb < b; gb += gg) {
            int gx = cv_x(gb); fill(gx, wy, 1, wh, shade(c->color, fmod(gb, 4) < 1e-6 ? 40 : fmod(gb, 1) < 1e-6 ? 28 : 20));   /* quiet, in the clip's colour */
        }
    }
    content_ink = shade(c->color, 85);   /* bright on dark */
    draw_clip_content(&tmp, 0, SW, wy + 4, wh - 8, ppb * rate);
    content_ink = 0; ta_start = keep;
    if (c->looping) fill(cv_x(c->loop_start), y0 + 3, cv_x(c->loop_end) - cv_x(c->loop_start), 5, 0x9A9A9A);
    fill(cv_x(c->start_marker), wy, 2, wh, 0xFFFFFF);
    { int px; if (cv_ph_x(c, &px)) fill(px, y0, 2, h, 0xFFFFFF); }   /* the playhead, in clip time (following the loop) */
    if (au && au->warping) for (int k = 0; k < au->nm; k++) {   /* warp markers */
        struct cv_look l = cv_marker_look(au, k);
        fill(l.x - 1, wy, l.w, wh, (uint32_t)l.col);
        for (int j = 0; j < 9; j++) fill(l.x - 8 + j, wy + j, 17 - 2 * j, 1, (uint32_t)l.col);
    }
    if (!ui_region_on) cv_snapshot();   /* what a whole draw left: later changes are drawn as its damage */
}

/* ---- drawing less: the Clip view's damage in the Audio tab (view_clip.c) ----
 * What the audio editor showed when it was last drawn whole or last asked: the frame (the clip, its markers in Live,
 * the waveform's peaks, the zoom, the grid, the pane) and each warp marker's look. A changed frame is the whole pane;
 * a marker selected, carried or placed elsewhere locally is its old and its new column (with its handle). */
static uint32_t cv_fnv(uint32_t h, const void *p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u; return h; }
static struct cv_look cv_seen[MAX_MARKS];
static int cv_nseen, cv_seen_ok;
static uint32_t cv_seen_key;
static void cv_looks(struct cv_look *v, int *n, uint32_t *key) {   /* the editor as it would be drawn now */
    struct m_clip *c = cv_clip();
    struct m_audio *au = cv_audio();
    *n = 0;
    if (c && !cv_grab) cv_range(c, &cv_a, &cv_b);
    struct { double a, b, rate, grid; int y0, y1, num, den, have_c, have_au, have_wave; uint32_t wn, wmiss; const void *wv; } k;
    memset(&k, 0, sizeof k);
    k.a = cv_a; k.b = cv_b; k.y0 = LOWER_Y; k.y1 = STATUS_Y; k.num = tp.num; k.den = tp.den; k.have_c = c != NULL; k.have_au = au != NULL;
    if (c) { k.rate = cv_rate(); k.grid = cv_grid(); }
    const struct m_wave *wv = au ? wave_find(au->fid) : NULL;
    if (wv) { k.have_wave = 1; k.wn = wv->n; k.wmiss = wv->missing; k.wv = wv; }
    uint32_t h = cv_fnv(2166136261u, &k, sizeof k);
    if (c) {
        struct { double start, end, ls, le, sm; int track, looping, midi, muted; uint32_t color; } ck;
        memset(&ck, 0, sizeof ck);
        ck.start = c->start; ck.end = c->end; ck.ls = c->loop_start; ck.le = c->loop_end; ck.sm = c->start_marker;
        ck.track = c->track; ck.looping = c->looping; ck.midi = c->midi; ck.muted = c->muted; ck.color = c->color;
        h = cv_fnv(h, &ck, sizeof ck);
    }
    if (au) {
        int ak[2] = {au->warping, au->nm};
        h = cv_fnv(cv_fnv(cv_fnv(h, ak, sizeof ak), au->bt, sizeof au->bt[0] * (size_t)au->nm), au->st, sizeof au->st[0] * (size_t)au->nm);
        h = cv_fnv(h, &au->fid, sizeof au->fid);
        if (c && au->warping) for (int i = 0; i < au->nm; i++) v[(*n)++] = cv_marker_look(au, i);
    }
    *key = h;
}
static void cv_snapshot(void) { cv_looks(cv_seen, &cv_nseen, &cv_seen_key); cv_seen_ok = 1; }
static int cv_damage(int (*rl)[4], int max) {   /* -1: the whole pane */
    struct cv_look now[MAX_MARKS]; int nn; uint32_t key;
    cv_looks(now, &nn, &key);
    int whole = !cv_seen_ok || key != cv_seen_key || nn != cv_nseen, n = 0;
    if (!whole) {
        const int box[4] = {0, LOWER_Y, SW, STATUS_Y};
        for (int i = 0; i < nn; i++) {
            if (!memcmp(&now[i], &cv_seen[i], sizeof now[i])) continue;
            rects_add(rl, &n, max, box, cv_seen[i].x - 9, LOWER_Y + CV_RULER, cv_seen[i].x + 10, STATUS_Y);   /* column and handle */
            rects_add(rl, &n, max, box, now[i].x - 9, LOWER_Y + CV_RULER, now[i].x + 10, STATUS_Y);
        }
    }
    memcpy(cv_seen, now, sizeof now[0] * (size_t)nn); cv_nseen = nn; cv_seen_key = key; cv_seen_ok = 1;
    return whole ? -1 : n;
}
static int cv_ph_rect(int *r) {   /* the playhead's rectangle as draw_clip_view draws it now */
    struct m_clip *c = cv_clip();
    if (!c) return 0;
    if (!cv_grab) cv_range(c, &cv_a, &cv_b);
    int px;
    if (!cv_ph_x(c, &px)) return 0;
    r[0] = px; r[1] = LOWER_Y; r[2] = px + 2 > SW ? SW : px + 2; r[3] = STATUS_Y;
    return 1;
}
static int cv_wheel(int d, int shift) {
    struct m_audio *au = cv_audio();
    if (!cv_clip() || !au || !au->warping || !au->nm) return 1;
    if (cv_carry) cv_move += d * (shift ? 1.0 / 64 : 0.25);
    else { cv_marker += d; if (cv_marker < 0) cv_marker = 0; if (cv_marker >= au->nm) cv_marker = au->nm - 1; }
    cv_changed(); return 1;
}
static void cv_press(void) {
    if (cv_carry) cv_commit();
    else if (cv_marker >= 0) { cv_carry = 1; cv_move = 0; cv_changed(); }
}
static void cv_touch(int x, int y, int phase) {   /* 0 down, 1 move, 2 up */
    (void)y;
    struct m_clip *c = cv_clip(); struct m_audio *au = cv_audio();
    if (!c) return;
    if (phase == 0) {
        cv_grab = 0;
        cv_range(c, &cv_a, &cv_b);
        cv_grab_beat = cv_a + x / cv_ppb();
        if (!au || !au->warping) return;
        int best = -1, bd = 30;
        for (int k = 0; k < au->nm; k++) { int dx = abs(cv_x(au->bt[k]) - x); if (dx < bd) { bd = dx; best = k; } }
        if (cv_carry) cv_commit();
        cv_marker = best; cv_move = 0; cv_grab = best >= 0;
        cv_changed();
        return;
    }
    if (!cv_grab) return;
    if (phase == 1) {
        if (au && cv_marker >= 0 && cv_marker < au->nm) {   /* the marker lands on the grid */
            double raw = au->bt[cv_marker] + (cv_a + x / cv_ppb() - cv_grab_beat), g = cv_grid();
            cv_move = snap(raw, g) - au->bt[cv_marker]; cv_carry = fabs(cv_move) > 1e-9;
        }
        cv_changed();
        return;
    }
    if (cv_carry) cv_commit();
    cv_grab = 0; cv_changed();
}
static void cv_erase(void) {
    struct m_audio *au = cv_audio();
    if (!au || cv_marker < 0 || cv_marker >= au->nm) return;
    live_cmd("warp_del %d %.4f %.5f", cv_track, cv_start, au->bt[cv_marker]);
    cv_marker = -1; cv_carry = 0; cv_move = 0; cv_changed();
}
static void cv_add_marker(void) {   /* Add: halfway to the next marker, else at the playhead in the clip, else mid-view */
    struct m_clip *c = cv_clip(); struct m_audio *au = cv_audio(); if (!c) return;
    double a, b; cv_range(c, &a, &b);
    double t = tp.pos >= c->start && tp.pos < c->end ? c->start_marker + (tp.pos - c->start) : (a + b) / 2;
    if (au && cv_marker >= 0 && cv_marker + 1 < au->nm) t = (au->bt[cv_marker] + au->bt[cv_marker + 1]) / 2;
    if (au) for (int k = 0; k < au->nm; k++) if (fabs(au->bt[k] - snap(t, 0.25)) < 1e-3) t += 0.25;   /* never on a marker */
    t = snap(t, 0.25);
    if (!au || au->nm < 2 || t <= au->bt[0] || t >= au->bt[au->nm - 1]) return;   /* only between two markers */
    live_cmd("warp_add %d %.4f %.4f %.5f", cv_track, cv_start, t, audio_seconds(au, t));   /* keeps the sound where it is */
    if (au && cv_marker >= 0) cv_marker++;
}
