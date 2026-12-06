/* view_tempo.c: Tempo (Shift + Tap Tempo, the MPC's "Master"), the Song's settings in the upper pane, laid out on
 * the device page's Push columns:
 *   Tempo | Signature | Metronome | Length | Rec Quantize | Key | Scale
 * Length is the take's (rec.c); Rec Quantize is Live's Record Quantization, both ways (rec.c). There is no count-in
 * of the MPC's: a take starts as Live's Record does (Live's count-in is Live's). Record-ready lends length, mode and
 * Rec Quantize to the Q-Links too. Action row: Tap, Punch In, Punch Out, Scale Mode. The length is also a chip in
 * the status bar.
 * Hardware: the wheel changes the selected field (Shift: fine; on Signature the denominator), a press selects the
 * next field; the Q-Links turn the 4 columns in the gold frame, touching one selects it, the Q-Link key moves the
 * frame. Touch: tap a column to select it, drag it up / down to change it, tap a choice to pick it; in Large and
 * Full the beat lights below are a tap-tempo pad. */

enum { TF_TEMPO, TF_SIG, TF_METRO, TF_LENGTH, TF_RQ, TF_KEY, TF_SCALE, TF_N };
static const char *const tf_label[TF_N] = {"Tempo", "Signature", "Metronome", "Length", "Rec Quantize", "Key", "Scale"};
static const char *const tf_notes[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
/* the common scales, until the script has sent Live's own list (gpage.scales) */
#define NSCALES 12
static const char *scale_names[NSCALES] = {"Major", "Minor", "Dorian", "Mixolydian", "Lydian", "Phrygian", "Locrian",
                                           "Harmonic Minor", "Melodic Minor", "Major Pentatonic", "Minor Pentatonic", "Minor Blues"};
#define TF_VALUE 0x8CB4E6     /* the page's values (the device page draws them in the device's colour) */


static struct {
    int sel, bank, touched, qacc[4];
    int drag_field, drag_y, drag_acc, drag_den, drag_moved, down_x, down_y;
    double tap_t;             /* last tap: the pad flashes */
    int x0, y0, w, h;         /* where it was drawn */
    struct { int x, y, w, h, field, value; } choice[48]; int nchoice;   /* tappable choices, from the last draw */
} tf = {0, 0, 0, {0}, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, {{0}}, 0};

static int tf_colx(int c) { return tf.x0 + (int)((4 + 121 * c) * 4 / 3.0); }
static int tf_textx(int c) { return tf.x0 + (int)((14 + 121 * c) * 4 / 3.0); }
static int tf_colw(void) { return (int)(121 * 4 / 3.0); }
static int tf_hit_col(int x) { int c = (int)((x - tf.x0) * 3.0 / 4 - 4) / 121; return c < 0 ? 0 : c > 7 ? 7 : c; }   /* TF_N: the empty column */
static int tf_cols_bottom(void) { return tf.y0 + 186; }   /* the columns end here; below: the beat lights */
static int tf_graph(void) { return tf.h > 260; }   /* Large / Full: room for the beat lights */

/* ---- the values ---- */
static int tf_scale_count(void) { return gpage.nscales ? gpage.nscales : NSCALES; }
static const char *tf_scale_at(int i) { return gpage.nscales ? gpage.scales[i] : scale_names[i]; }
static int tf_scale_index(void) {
    for (int i = 0; i < tf_scale_count(); i++) if (!strcmp(tf_scale_at(i), pr_scale_name)) return i;
    return 0;
}
static void tf_length_text(char *b, size_t n, int bars) {
    if (!bars) snprintf(b, n, "Free"); else snprintf(b, n, "%d Bar%s", bars, bars == 1 ? "" : "s");
}
static void tf_value_text(int f, char *b, size_t n) {
    switch (f) {
    case TF_TEMPO: snprintf(b, n, "%.2f", tp.tempo); break;
    case TF_SIG: snprintf(b, n, "%d/%d", tp.num > 0 ? tp.num : 4, tp.den > 0 ? tp.den : 4); break;
    case TF_METRO: snprintf(b, n, "%s", tp.metro ? "On" : "Off"); break;
    case TF_LENGTH: tf_length_text(b, n, rec_lengths[recstate.length]); break;
    case TF_RQ: snprintf(b, n, "%s", rec_quants[rec_quantize() ? rec_quantize() : rec_rq_last]); break;
    case TF_KEY: snprintf(b, n, "%s", tf_notes[bnd(pr_root, 0, 11)]); break;
    case TF_SCALE: snprintf(b, n, "%s", pr_scale_name); break;
    }
}
static double tf_norm(int f) {   /* where the value sits in its range: the Q-Link strip's arc */
    switch (f) {
    case TF_TEMPO: return (tp.tempo - 20) / (300 - 20.0);
    case TF_SIG: return (bnd(tp.num, 1, 16) - 1) / 15.0;
    case TF_METRO: return tp.metro;
    case TF_LENGTH: return recstate.length / (double)(REC_NL - 1);
    case TF_RQ: return rec_quantize() / (double)(REC_NQ - 1);
    case TF_KEY: return bnd(pr_root, 0, 11) / 11.0;
    case TF_SCALE: return tf_scale_count() > 1 ? tf_scale_index() / (double)(tf_scale_count() - 1) : 0;
    }
    return 0;
}

/* d steps; fine: Shift (tempo 0.01 BPM, the signature's denominator) */
static void tf_change(int f, int d, int fine) {
    if (!d) return;
    switch (f) {
    case TF_TEMPO: {
        double t = fine ? tp.tempo + d * 0.01 : (d > 0 ? floor(tp.tempo + 1e-6) + d : ceil(tp.tempo - 1e-6) + d);
        tp.tempo = t < 20 ? 20 : t > 999 ? 999 : t;
        live_cmd("tempo %.3f", tp.tempo);
        break;
    }
    case TF_SIG: {
        int num = tp.num > 0 ? tp.num : 4, den = tp.den > 0 ? tp.den : 4;
        if (fine) { static const int dens[] = {1, 2, 4, 8, 16}; int k = 0; while (k < 4 && dens[k] != den) k++; den = dens[bnd(k + d, 0, 4)]; }
        else num = bnd(num + d, 1, 99);
        tp.num = num; tp.den = den;
        live_cmd("sig %d %d", num, den);
        break;
    }
    case TF_METRO: if ((d > 0) != tp.metro) { tp.metro = d > 0; live_cmd("metronome %d", tp.metro); } break;
    case TF_LENGTH: recstate.length = bnd(recstate.length + d, 0, REC_NL - 1); break;
    case TF_RQ: rec_set_quant(rec_quantize() + d); break;
    case TF_KEY: pr_root = ((bnd(pr_root, 0, 11) + d) % 12 + 12) % 12; live_cmd("scale_root %d", pr_root); break;
    case TF_SCALE: {
        int k = bnd(tf_scale_index() + d, 0, tf_scale_count() - 1);
        snprintf(pr_scale_name, sizeof pr_scale_name, "%s", tf_scale_at(k));
        live_cmd("scale_name %s", pr_scale_name);
        break;
    }
    }
    model_dirty = 1;
}
static void tf_pick(int f, int v) {   /* a tapped choice */
    switch (f) {
    case TF_METRO: tp.metro = v; live_cmd("metronome %d", v); break;
    case TF_LENGTH: recstate.length = bnd(v, 0, REC_NL - 1); break;
    case TF_RQ: rec_set_quant(v ? rec_rq_last : 0); break;
    case TF_KEY: pr_root = v; live_cmd("scale_root %d", v); break;
    }
    model_dirty = 1;
}
static void tf_select(int f) { tf.sel = bnd(f, 0, TF_N - 1); tf.bank = tf.sel / 4; model_dirty = 1; }
static void tf_tap(void) { live_cmd("tap"); tf.tap_t = now_s(); model_dirty = 1; }

/* ---- drawing ---- */
static void tf_add_choice(int x, int y, int w, int h, int f, int v) {
    if (tf.nchoice < 48) tf.choice[tf.nchoice++] = (typeof(tf.choice[0])){x, y, w, h, f, v};
}
/* a row of choices under the value, the current one lit (when they fit the column) */
static void tf_choices(int c, int y, const char *const *labels, const int *values, int n, int cur, uint32_t vcol) {
    int x = tf_textx(c), maxw = tf_colw() - 22, total = 0;
    for (int k = 0; k < n; k++) total += text_width(&font_light19, labels[k]) + 10;
    if (total - 10 > maxw) return;
    for (int k = 0; k < n; k++) {
        int w = text_width(&font_light19, labels[k]);
        text(&font_light19, x, y, labels[k], values[k] == cur ? vcol : PG_INACTIVE);
        tf_add_choice(x - 6, y - 10, w + 12, font_light19.height + 20, c, values[k]);
        x += w + 10;
    }
}
static void tf_draw_column(int c) {
    int x = tf_textx(c), maxw = tf_colw() - 22, sel = c == tf.sel;
    int lit = sel || (tf.touched && c >= tf.bank * 4 && c < tf.bank * 4 + 4 && (tf.touched >> (c - tf.bank * 4) & 1)) || c == tf.drag_field;
    uint32_t vcol = lit ? 0xFFFFFF : TF_VALUE;
    int ly = tf.y0 + 33, vy = tf.y0 + 80, cy = tf.y0 + 136;
    text_fit(&font_light19, x, ly, tf_label[c], sel ? 0xFFFFFF : PG_LABEL, maxw);
    if (sel) fill(x, ly + font_light19.height + 3, text_width(&font_light19, tf_label[c]) < maxw ? text_width(&font_light19, tf_label[c]) : maxw, 2, UI_ACCENT);
    char v[64]; tf_value_text(c, v, sizeof v);
    if (c == TF_RQ && !rec_quantize()) vcol = lit ? 0xB0B0B0 : PG_INACTIVE;   /* off: its value is kept, dimmed */
    if (text_width(&font_xlight37, v) <= maxw) text(&font_xlight37, x - 2, vy, v, vcol);
    else text_fit(&font_book19, x, vy + font_xlight37.ascent - font_book19.ascent, v, vcol, maxw);
    if (c == TF_TEMPO) {
        int w = text_width(&font_xlight37, v);
        if (w + 8 + text_width(&font_light19, "BPM") <= maxw) text(&font_light19, x + w + 6, vy + font_xlight37.ascent - font_light19.ascent, "BPM", vcol);
        if (recstate.running) text(&font_light19, x, cy, "Recording", UI_REC);
        else if (now_s() - tf.tap_t < 0.15) text(&font_light19, x, cy, "Tap", 0xFFFFFF);
    } else if (c == TF_SIG) {   /* the bar's beats; the current one lit while Live plays */
        int num = bnd(tp.num > 0 ? tp.num : 4, 1, 16), bw = (maxw - (num - 1) * 4) / num;
        double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bt = tp.den > 0 ? 4.0 / tp.den : 1;
        int beat = (int)floor(fmod(tp.pos, bl) / bt);
        if (bw > 22) bw = 22;
        for (int k = 0; k < num; k++) fill(x + k * (bw + 4), cy + 6, bw, 8, tp.playing && k == beat ? (k ? TF_VALUE : 0xFFFFFF) : 0x3A3C3A);
    } else if (c == TF_METRO) {
        static const char *const l[2] = {"Off", "On"}; static const int vv[2] = {0, 1};
        tf_choices(c, cy, l, vv, 2, tp.metro, vcol);
    } else if (c == TF_LENGTH) {
        static const char *const l[REC_NL] = {"Free", "1", "2", "4", "8", "16"}; static const int vv[REC_NL] = {0, 1, 2, 3, 4, 5};
        tf_choices(c, cy, l, vv, REC_NL, recstate.length, vcol);
    } else if (c == TF_RQ) {
        static const char *const l[2] = {"Off", "On"}; static const int vv[2] = {0, 1};
        tf_choices(c, cy, l, vv, 2, !!rec_quantize(), lit ? 0xFFFFFF : TF_VALUE);
    } else if (c == TF_KEY) {   /* the twelve notes as a keyboard row, the root lit */
        static const int black[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
        int kw = maxw / 12;
        for (int k = 0; k < 12; k++) {
            uint32_t col = k == pr_root ? vcol : black[k] ? 0x2E302E : 0x4A4E4A;
            fill(x + k * kw, cy + 6, kw - 2, 14, col);
            tf_add_choice(x + k * kw, cy - 10, kw, 40, c, k);
        }
    } else if (c == TF_SCALE) {   /* the scale's steps over the octave */
        int kw = maxw / 12, on[12] = {0};
        for (int k = 0; k < pr_niv && k < 12; k++) on[bnd(pr_iv[k], 0, 11)] = 1;
        for (int k = 0; k < 12; k++) circle(x + k * kw + kw / 2 - 1, cy + 13, 4, on[k] ? (k ? vcol : 0xFFFFFF) : 0x3A3C3A, 0);
    }
}
static void tf_draw_beats(int y, int h) {   /* Large / Full: the bar's beats, big; a tap-tempo pad */
    int num = bnd(tp.num > 0 ? tp.num : 4, 1, 16), gap = 12, x = tf_colx(0) + 4, w = tf.w - 2 * (x - tf.x0);
    int bw = (w - gap * (num - 1)) / num;
    double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bt = tp.den > 0 ? 4.0 / tp.den : 1;
    int beat = (int)floor(fmod(tp.pos, bl) / bt), flash = now_s() - tf.tap_t < 0.15;
    for (int k = 0; k < num; k++) {
        int on = tp.playing && k == beat;
        rbox(x + k * (bw + gap), y, bw, h, 8, flash ? 0x4A4E4A : on ? (k ? 0x3E5670 : 0x6A6C6A) : 0x262626);
        if (on) rframe(x + k * (bw + gap), y, bw, h, 8, 2, k ? TF_VALUE : 0xFFFFFF);
    }
    const char *t = "Tap";
    text(&font_light19, x + (w - text_width(&font_light19, t)) / 2, y + (h - font_light19.height) / 2, t, flash ? 0xFFFFFF : PG_LABEL);
}
/* what the page draws from the song's time alone (the beat lit while Live plays, the tap's flash): the frame learns of
 * a change from its tick, the page is drawn again then (not on every playhead move) */
static int tf_time_key(void) {
    double bl = tp.den > 0 ? tp.num * 4.0 / tp.den : 4, bt = tp.den > 0 ? 4.0 / tp.den : 1;
    int beat = tp.playing ? (int)floor(fmod(tp.pos, bl) / bt) : -1;
    return (beat + 2) * 2 + (now_s() - tf.tap_t < 0.15);
}
static int tf_time_drawn = -1;
static const struct viewdef vw_tempo;
static void tf_tick(double t) {
    (void)t;
    if (!ui_view_clear(&vw_tempo)) return;   /* covered or not on screen: the next whole draw shows it */
    int k = tf_time_key();
    if (k != tf_time_drawn) { tf_time_drawn = k; ui_dirty_pane(&vw_tempo); }
}
static void tf_draw(int x, int y, int w, int h, int focused) {
    (void)focused;
    tf.x0 = x; tf.y0 = y; tf.w = w; tf.h = h; tf.nchoice = 0;
    tf_time_drawn = tf_time_key();
    fill(x, y, w, h, PG_BG);
    /* the top row, as Push's device list: the groups the columns belong to */
    static const struct { int from, to; const char *name; } grp[] = {{0, 1, "Song"}, {2, 4, "Record"}, {5, 6, "Scale"}};
    for (size_t g = 0; g < sizeof grp / sizeof grp[0]; g++) {
        int gx = tf_colx(grp[g].from) + 4, gw = tf_colx(grp[g].to + 1) - tf_colx(grp[g].from) - 10;
        fill(gx, y + 1 + 23, gw, 1, 0x4A4E4A);
        text(&font_light19, tf_textx(grp[g].from), y + 1 + (24 - font_light19.height) / 2, grp[g].name, PG_LABEL);
    }
    for (int c = 0; c < TF_N; c++) tf_draw_column(c);
    int bottom = tf_cols_bottom() < y + h - 6 ? tf_cols_bottom() : y + h - 6;
    int fx = tf_colx(tf.bank * 4) + 2, fw = tf_colx(tf.bank * 4 + 4) - tf_colx(tf.bank * 4) - 6;   /* bank 2: 3 fields */
    rframe(fx, y + 33 - 7, fw, bottom - (y + 26), 6, 2, UI_ACCENT);
    if (tf_graph()) tf_draw_beats(tf_cols_bottom() + 14, y + h - tf_cols_bottom() - 28);
}

/* ---- input ---- */
static int tf_choice_at(int x, int y) {
    for (int i = tf.nchoice - 1; i >= 0; i--)
        if (x >= tf.choice[i].x && x < tf.choice[i].x + tf.choice[i].w && y >= tf.choice[i].y && y < tf.choice[i].y + tf.choice[i].h) return i;
    return -1;
}
static int tf_touch(int phase, int x, int y) {
    if (phase == 0) {
        tf.down_x = x; tf.down_y = y; tf.drag_moved = 0;
        if (tf_graph() && y > tf_cols_bottom()) { tf_tap(); tf.drag_field = -1; return 1; }   /* the pad: tap tempo */
        if (y < tf.y0 + 26) { tf.drag_field = -1; return 1; }
        int c = tf_hit_col(x);
        if (c >= TF_N) { tf.drag_field = -1; return 1; }
        tf_select(c);
        tf.drag_field = c; tf.drag_y = y; tf.drag_acc = 0;
        tf.drag_den = c == TF_SIG && x >= tf_textx(c) + 34;   /* the signature: the right half is the denominator */
        return 1;
    }
    if (tf.drag_field < 0) return 1;
    if (phase == 1) {   /* up = more: 3 px a step on the tempo, 18 px a step on a list */
        int per = tf.drag_field == TF_TEMPO ? 3 : 18;
        tf.drag_acc += tf.drag_y - y; tf.drag_y = y;
        if (abs(y - tf.down_y) > 12) tf.drag_moved = 1;
        int steps = tf.drag_acc / per;
        if (steps && tf.drag_moved) {
            if (tf.drag_field == TF_TEMPO) { tp.tempo = fmin(999, fmax(20, tp.tempo + steps * 0.1)); live_cmd("tempo %.3f", tp.tempo); model_dirty = 1; }
            else tf_change(tf.drag_field, steps, tf.drag_den);
            tf.drag_acc -= steps * per;
        }
        return 1;
    }
    if (!tf.drag_moved) {   /* a tap: a choice under the finger */
        int i = tf_choice_at(x, y);
        if (i >= 0) tf_pick(tf.choice[i].field, tf.choice[i].value);
        else if (tf.drag_field == TF_METRO) tf_change(TF_METRO, tp.metro ? -1 : 1, 0);
    }
    tf.drag_field = -1; model_dirty = 1;
    return 1;
}
static void tf_wheel(int d, int shift) { tf_change(tf.sel, d, shift); }
static void tf_press(void) { tf_select((tf.sel + 1) % TF_N); }
/* Erase + Q-Link: Live's defaults (120 BPM, 4/4, metronome off, Rec Quantize off, C Major), the take Free */
static int tf_qreset(int q) {
    int f = tf.bank * 4 + q;
    switch (f) {
    case TF_TEMPO: tp.tempo = 120; live_cmd("tempo %.3f", tp.tempo); break;
    case TF_SIG: tp.num = 4; tp.den = 4; live_cmd("sig 4 4"); break;
    case TF_METRO: if (tp.metro) { tp.metro = 0; live_cmd("metronome 0"); } break;
    case TF_LENGTH: recstate.length = 0; break;
    case TF_RQ: rec_set_quant(0); break;
    case TF_KEY: pr_root = 0; live_cmd("scale_root 0"); break;
    case TF_SCALE: snprintf(pr_scale_name, sizeof pr_scale_name, "Major"); live_cmd("scale_name Major"); break;
    default: return 0;
    }
    model_dirty = 1;
    return 1;
}
static void tf_qturn(int q, int d, int fine) {
    int f = tf.bank * 4 + q;
    if (f >= TF_N) return;
    if (f != tf.sel) tf_select(f);
    if (f == TF_TEMPO) {   /* 0.1 BPM a detent, fast turns 1 BPM; Shift 0.01 */
        double step = fine ? 0.01 : abs(d) >= 3 ? 1.0 : 0.1;
        tp.tempo = fmin(999, fmax(20, tp.tempo + d * step)); live_cmd("tempo %.3f", tp.tempo); model_dirty = 1;
        return;
    }
    int steps = detent_steps(&tf.qacc[q], d, 3);   /* a list moves one choice per 3 detents, so a slow turn never skips one */
    if (steps) tf_change(f, steps, fine);
}
static void tf_qtouch(int q, int on) {
    if (tf.bank * 4 + q >= TF_N) return;
    if (on) { tf.touched |= 1 << q; tf_select(tf.bank * 4 + q); tf.qacc[q] = 0; } else tf.touched &= ~(1 << q);
    model_dirty = 1;
}
static void tf_qlinks(struct uiql *q) {
    for (int i = 0; i < 4; i++) {
        int f = tf.bank * 4 + i;
        if (f >= TF_N) { q[i].valid = 0; continue; }
        q[i].valid = 1; q[i].col = TF_VALUE; q[i].neutral = 0;
        snprintf(q[i].name, sizeof q[i].name, "%s", tf_label[f]);
        tf_value_text(f, q[i].value, sizeof q[i].value);
        if (f == TF_TEMPO) snprintf(q[i].value + strlen(q[i].value), sizeof q[i].value - strlen(q[i].value), " BPM");
        if (f == TF_RQ && !rec_quantize()) snprintf(q[i].value, sizeof q[i].value, "Off");
        double v = tf_norm(f); q[i].v = v < 0 ? 0 : v > 1 ? 1 : v;
    }
}
static void tf_bank(int d) { tf.bank = d > 0 ? (tf.bank + 1) % 2 : (tf.bank + 1) % 2; tf.sel = bnd(tf.bank * 4 + tf.sel % 4, 0, TF_N - 1); model_dirty = 1; }
static void tf_bank_text(char *b, size_t n) {   /* the fields the bank reaches: 1-4, then 5-7 (three: Rec Quantize, Key, Scale) */
    int last = tf.bank * 4 + 4 < TF_N ? tf.bank * 4 + 4 : TF_N;
    snprintf(b, n, "Tempo  %d-%d", tf.bank * 4 + 1, last);
}
enum { TF_A_TAP, TF_A_PUNCH_IN, TF_A_PUNCH_OUT, TF_A_SCALE_MODE };
static int tf_actions(struct uiact *a, int max) {
    static const char *const l[4] = {"Tap", "Punch In", "Punch Out", "Scale Mode"};
    int on[4] = {now_s() - tf.tap_t < 0.15, tp.punch_in, tp.punch_out, pr_key}, n = 0;
    for (int i = 0; i < 4 && n < max; i++, n++) { a[n].id = i; a[n].arg = 0; a[n].on = on[i]; snprintf(a[n].label, sizeof a[n].label, "%s", l[i]); }
    return n;
}
static void tf_action(int id, int arg) {
    (void)arg;
    switch (id) {
    case TF_A_TAP: tf_tap(); break;
    case TF_A_PUNCH_IN: tp.punch_in = !tp.punch_in; live_cmd("punch_in %d", tp.punch_in); break;
    case TF_A_PUNCH_OUT: tp.punch_out = !tp.punch_out; live_cmd("punch_out %d", tp.punch_out); break;
    case TF_A_SCALE_MODE: pr_key = !pr_key; live_cmd("scale_mode %d", pr_key); break;
    }
    model_dirty = 1;
}

static const char *const tempo_help[] = {
    "=Tempo", "",
    "#On the screen", "",
    "Tap a field", "select it; tap a choice to set it (Metronome: a tap switches it)",
    "Drag a field", "up / down: change it (Signature: the right half is the beat unit)",
    "Beat lights", "Large and Full: tap the tempo on them",
    "#Wheel and keys", "",
    "Wheel", "change the selected field (Tempo: whole BPM, Shift: 0.01; Signature, Shift: the beat unit)",
    "Wheel press", "the next field",
    "Tap Tempo", "tap the tempo (in every view)",
    "#Fields", "",
    "Length", "of a take: Free (the default), 1, 2, 4, 8 or 16 bars; a fixed one shows in the status bar",
    "Rec Quantize", "Live's Record Quantization: Off or a grid (On: the last grid)",
    "Key, Scale", "the Set's scale: the pads and the piano roll's Key",
    "Record-ready", "while Rec waits, the Q-Links are the take's: Length, Mode (New, Overdub), Rec Quantize",
    "#Q-Links", "",
    "Q-Links", "Tempo, Signature, Metronome, Length; touching one selects its field",
    "Q-Link key", "Tempo 5-7: Rec Quantize, Key, Scale; again: 1-4",
    "Erase + Q-Link", "120 BPM, 4/4, Metronome off, Free, Rec Quantize off, C, Major",
    "#Action row", "",
    "Tap", "tap the tempo",
    "Punch In, Punch Out", "Live's punch in / out at the loop brace",
    "Scale Mode", "Live's scale highlighting in its clips",
    NULL};
static const struct viewdef vw_tempo = {
    .help = tempo_help,
    .name = "Tempo", .key = "Shift + Tap Tempo", .pane = UI_UPPER,
    .draw = tf_draw, .touch = tf_touch, .wheel = tf_wheel, .press = tf_press,
    .actions = tf_actions, .action = tf_action,
    .qlinks = tf_qlinks, .qturn = tf_qturn, .qreset = tf_qreset, .qtouch = tf_qtouch, .bank = tf_bank, .bank_text = tf_bank_text,
    .tick = tf_tick,
};
