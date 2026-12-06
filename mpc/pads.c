/* pads.c: the 16 pads, included by lrmpc.c before ui.c.
 *
 * Modes: Play, chosen by the selected track: Drum (its Drum Rack's 16 visible pads in their chain colours; Pad Bank
 * A-D = notes 36 / 52 / 68 / 84 upward) or Melody (in key like Push: rows a fourth apart, i.e. 3 scale steps; the
 * scale's degrees in a rainbow with the piano's black keys darker, or other schemes (Settings > Pad Colours), a
 * playing note white on every pad of it (pads_degree_rgb); Pad Bank A-D = the root's octave C1 / C2 / C3 / C4).
 * Track, while Track Mute is held: the pads are 16 tracks around the selected one, a tap mutes (Shift: solo); Track
 * Mute pressed without touching a pad mutes the selected track. Every pad is lit in every mode.
 * Steps, while the Clip view's notes are focused (Step Seq): the pads are 16 steps (sixteenths) of one pitch (the
 * last pad played, else the selected note's); a tap adds / removes the note, a held step selects its note so the
 * Q-Links edit it (position, pitch, length, velocity); Pad Bank A-D = bars 1-4; the step under the playhead is white.
 * Launch, while Grid (Shift + Main) is held or latched by a double press (or the Session's "Launch Pads"), whatever
 * the screen shows: a 4 x 4 window of the Session grid in Live's state colours (view_session.c), a tap launches /
 * stops / records like Live's button there, Pad Bank A-D = the 4 scenes of the selected scene's 16.
 *
 * Velocity (Play mode): the pads' own, as the panel sends it (its curve is the MPC app's: Preferences, Hardware: Pad
 * Sensitivity, Pad Threshold, Pad Curve), Full Level (127), Half Level (64) or 16 Levels (the 16 pads play the last
 * pad's note at Live's 16 velocity levels, 7 .. 127, as Live's VelocityLevels), one at a time like an MPC. Note Repeat (held; Shift: latched): lrhelper repeats every held pad's note on Live's beat grid at
 * the chosen rate (Push's rates, 1/4 .. 1/32T), the velocity following the pad's pressure; while Note Repeat is held
 * the Q-Link strip lends its Rate. Melody layout (Shift + 16 Levels, the Notes page): rows a fourth / a third apart
 * or sequential, in key or chromatic.
 * Live's own Note Repeat / Full Velocity / Velocity Levels (the script interface's note_repeat, full_velocity,
 * velocity_levels) act only on the input port of the control surface that owns it: the pads' "Live Remote" port is a
 * track input, owned by no control surface (Live's settings), so the MPC and lrhelper do it with Live's values.
 *
 * Notes go to lrhelper on the Mac (UDP 47820, its virtual MIDI port "Live Remote"; the script arms the selected track
 * implicitly). Every 0.5 s the held notes are sent too, so a lost note off is released there, and the repeat state. */

#define PADS_PORT 47820
static int ui_shift_now(void);   /* ui.c */
static void settings_save(void);
static struct { int have, scroll; struct { int note, flags; uint32_t col; } p[16]; } pd;   /* the Drum Rack */
static int pads_bank = 1;                 /* Melody: root octave C1 + bank (a Drum Rack keeps its own window) */
static int pads_held_note[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static int pads_track_mode, pads_track_used;
enum { PL_PADS, PL_FULL, PL_HALF, PL_16 };
static int pads_level;                    /* the velocity mode: the pads' own, Full / Half Level, 16 Levels */
static int pads_16_note = -1;             /* 16 Levels: the note the pads play (the last pad played when it came on) */
static int pads_last_note = -1;           /* the last note a pad played (Play mode) */
static int pads_16_level(int i) { return 8 * (i + 1) - 1; }   /* Live's 16 velocity levels: 7 .. 127 */
/* Note Repeat: Push's rates (beats), as lrhelper has them; held key, latch */
static const char *const pads_rate_names[8] = {"1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
static int pads_repeat_held, pads_repeat_latch, pads_repeat_rate = 4;
static int pads_repeat(void) { return pads_repeat_held || pads_repeat_latch; }
/* the melody layout (the Notes page): rows a fourth / a third apart or sequential; in key or chromatic */
enum { PLY_4THS, PLY_3RDS, PLY_SEQ, PLY_N };
static const char *const pads_layout_names[PLY_N] = {"4ths", "3rds", "Sequential"};
static int pads_layout = PLY_4THS;
static int pads_step_pitch = -1;          /* Steps: the pitch the steps are of */
static const struct viewdef vw_clip;       /* view_clip.c */
/* In Key / Chromatic (the Notes page) and the piano roll's Key (the Clip view's action row, pr_keyv in lrmpc.c) are two
 * states; Settings > Pads follow Key links them: then the pads take the piano roll's Key (following Live's Scale Mode
 * with it while Key is not set on the MPC) and either switch sets both. In Key needs a scale: without one (Live sends
 * none) the pads fall back to every semitone, as the piano roll shows every row. */
static int pads_chrom;                    /* the pads' own: 0 In Key, 1 Chromatic (settings.conf pad_chromatic) */
static int key_link;                      /* Settings > Pads follow Key (settings.conf key_link), off by default */
static int pads_chromatic(void) { return (key_link ? !pr_key_on() : pads_chrom) || pr_niv <= 0; }
static void pads_release_all(void);
static void key_view_set(int on) {   /* the Clip view's Key */
    pr_keyv = !!on; pr_build_rows();
    if (key_link) { pads_release_all(); pads_chrom = !on; }
    settings_save(); model_dirty = 1;
}
static void pads_key_set(int in_key) {   /* the Notes page's In Key / Chromatic */
    pads_release_all(); pads_chrom = !in_key;
    if (key_link) { pr_keyv = !!in_key; pr_build_rows(); }
    settings_save(); model_dirty = 1;
}
static void key_link_set(int on) {   /* linking: the pads take the piano roll's Key; unlinking: they keep what they show */
    on = !!on; if (on == key_link) return;
    pads_release_all();
    pads_chrom = !pr_key_on();
    key_link = on; settings_save(); model_dirty = 1;
}
static int pads_steps(void) { return pr_is_open() && ui_focused_is(&vw_clip); }
static int pads_step_bar;                 /* Steps: the bar the 16 steps show (Pad Bank A-D in Steps) */
static double pads_step_t(int i) { return pr.loop_start + (pads_step_bar * 16 + i) * 0.25; }   /* clip time of step i */
static int pads_step_note(int i) {   /* the note on step i, -1 none */
    double a = pads_step_t(i);
    for (int k = 0; k < pr.n; k++) if (pr.nt[k].pitch == pads_step_pitch && pr.nt[k].start >= a - 1e-4 && pr.nt[k].start < a + 0.25 - 1e-4) return k;
    return -1;
}
static int pads_step_pitch_now(void) {
    if (pads_step_pitch >= 0) return pads_step_pitch;
    for (int k = 0; k < pr.n; k++) if (pr.nt[k].sel) return pr.nt[k].pitch;
    return pd.have ? 36 : 60;
}
static struct sockaddr_in helper_addr; static int helper_ok;
static uint32_t pads_shown[16]; static int pads_shown_ok;
static int pads_launch_held, pads_launch_latched, pads_launch_bank;   /* Launch: Grid held / latched; its Pad Bank */
static double pads_grid_up_t = -10, pads_grid_down_t = -10;
static int pads_launch(void) { return pads_launch_held || pads_launch_latched; }
static uint32_t ss_pad_color(int i);   /* view_session.c: the grid's window */
static void ss_pad_press(int i);
static void ss_tick(double t);

static void pd_line(char *l) {   /* PD - | PD <row> <note>:<rrggbb|->:<flags> x 16 */
    char *f[18]; int n = 0;
    for (char *p = strtok(l, " "); p && n < 18; p = strtok(NULL, " ")) f[n++] = p;
    if (n < 2 || !strcmp(f[1], "-")) { if (pd.have) model_dirty = 1; pd.have = 0; return; }
    pd.scroll = bnd(atoi(f[1]), 0, 28);
    for (int i = 0; i < 16; i++) {
        pd.p[i].note = -1; pd.p[i].col = 0; pd.p[i].flags = 0;
        if (i + 2 >= n) continue;
        char *a = f[i + 2], *b = strchr(a, ':'), *c = b ? strchr(b + 1, ':') : NULL;
        if (!b || !c) continue;
        pd.p[i].note = bnd(atoi(a), 0, 127);
        pd.p[i].col = b[1] == '-' ? 0 : (uint32_t)strtoul(b + 1, NULL, 16) & 0xFFFFFF;
        pd.p[i].flags = atoi(c + 1);
    }
    pd.have = 1;
    model_dirty = 1;   /* the Pad Bank keys follow the rack's window */
}

/* ---- layouts ---- */
static int pads_melody_note(int i) {   /* rows a fourth (3 scale steps) / a third (2) apart or sequential (4) */
    int row = i / 4, col = i % 4, n = pr_niv > 0 ? pr_niv : 7;
    static const int major[7] = {0, 2, 4, 5, 7, 9, 11};
    int note;
    if (pads_chromatic()) {   /* every semitone: a fourth = 5, a third = 4, sequential = 4 */
        static const int semis[PLY_N] = {5, 4, 4};
        note = 24 + 12 * pads_bank + (pr_root % 12) + row * semis[bnd(pads_layout, 0, PLY_N - 1)] + col;
    } else {
        static const int steps[PLY_N] = {3, 2, 4};
        int deg = row * steps[bnd(pads_layout, 0, PLY_N - 1)] + col;
        int iv = pr_niv > 0 ? pr_iv[deg % n] : major[deg % n];
        note = 24 + 12 * pads_bank + (pr_root % 12) + 12 * (deg / n) + iv;
    }
    return note < 0 || note > 127 ? -1 : note;
}
static int pads_note(int i) {
    if (pads_level == PL_16 && pads_16_note >= 0) return pads_16_note;
    return pd.have ? pd.p[i].note : pads_melody_note(i);
}
static int pads_track_window(int *ids) {   /* 16 tracks (and groups) around the selected one, as the Song lists them */
    int all[MAX_TRACKS], n = 0, sel = 0;
    for (int i = 0; i < song.nt; i++) if (song.t[i].kind == 't' || song.t[i].kind == 'g') { if (i == tp.sel) sel = n; all[n++] = i; }
    int first = sel - 4; if (first > n - 16) first = n - 16; if (first < 0) first = 0;
    int k = 0; for (int i = first; i < n && k < 16; i++) ids[k++] = all[i];
    return k;
}
/* Melody colours, Settings > Pads > Pad Colours (pads_scheme, settings.conf pad_colours):
 *   Rainbow + Keys (default): the hue by scale degree, the root red and strongest; the scale's natural notes (a piano's
 *     white keys) at the degrees' lightness, its accidentals (black keys) the same hue darker and less saturated;
 *     outside the scale (Chromatic) a dim greyish tint of the hue between the neighbouring degrees.
 *   Rainbow: the hue by scale degree alone: the root lighter, outside the scale very dark.
 *   Piano: the root in the track's colour, natural notes amber, accidentals blue, outside the scale a dim blue grey.
 * Degree k of an n-note scale has the hue k / n round the wheel from the root's red, so 5- to 8-note scales spread
 * evenly and each degree keeps its colour in every key. The colours are OKLCH's (perceptually even hue steps at one
 * lightness, the most chroma the LEDs can show there, or a share of it): OKLab gives linear light and the pads' LEDs
 * are linear in their drive (no gamma), so the drive is OKLab's linear RGB as it is. A playing
 * note is white in every scheme, on every pad that plays it. */
enum { PCS_RAINBOW_KEYS, PCS_RAINBOW, PCS_PIANO, PCS_N };
static const char *const pads_scheme_names[PCS_N] = {"Rainbow + Keys", "Rainbow", "Piano"};
static int pads_scheme = PCS_RAINBOW_KEYS;
#define PADS_ROOT_H 29.0     /* OKLCH hue of red */
#define PADS_DEG_L 0.62      /* the degrees' (natural notes') lightness (OKLab L) */
#define PADS_ROOT_L 0.72     /* the root's: the brightest, still red */
#define PADS_ACC_L 0.50      /* Rainbow + Keys: an accidental's lightness and share of chroma */
#define PADS_ACC_C 0.75
#define PADS_OUT_L 0.38      /* Rainbow + Keys: outside the scale, a dim greyish tint */
#define PADS_OUT_C 0.35
#define PADS_OFF_L 0.24      /* Rainbow: outside the scale, very dark */
#define PADS_PIANO_NAT_H 75.0   /* Piano: natural notes amber, accidentals blue, outside a dim blue grey */
#define PADS_PIANO_NAT_L 0.66
#define PADS_PIANO_ACC_H 265.0
#define PADS_PIANO_ACC_L 0.47
#define PADS_PIANO_OUT_L 0.40
#define PADS_PLAYING 0xFFFFFF
static int pads_oklch_lin(double L, double C, double h, double *o) {   /* 1: inside the gamut; o: linear RGB */
    double a = C * cos(h * M_PI / 180), b = C * sin(h * M_PI / 180);
    double l = L + 0.3963377774 * a + 0.2158037573 * b, m = L - 0.1055613458 * a - 0.0638541728 * b, s = L - 0.0894841775 * a - 1.2914855480 * b;
    l = l * l * l; m = m * m * m; s = s * s * s;
    o[0] = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    o[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    o[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    return o[0] >= -1e-6 && o[0] <= 1 + 1e-6 && o[1] >= -1e-6 && o[1] <= 1 + 1e-6 && o[2] >= -1e-6 && o[2] <= 1 + 1e-6;
}
static uint32_t pads_hue_drive_c(double h, double L, double cf) {   /* hue h (degrees) at lightness L, cf x most chroma */
    double lo = 0, hi = 0.4, c[3];
    for (int i = 0; i < 24; i++) { double mid = (lo + hi) / 2; if (pads_oklch_lin(L, mid, h, c)) lo = mid; else hi = mid; }
    pads_oklch_lin(L, lo * cf, h, c);
    uint32_t o = 0;
    for (int i = 0; i < 3; i++) o = o << 8 | (uint32_t)lround((c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i]) * 255);
    return o;
}
static uint32_t pads_hue_drive(double h, double L) { return pads_hue_drive_c(h, L, 1); }
static const int pads_major[7] = {0, 2, 4, 5, 7, 9, 11};
static uint32_t pads_degree_rgb(int note) {   /* the melodic colour of a note (not playing), in the chosen scheme */
    const int *iv = pr_niv > 0 ? pr_iv : pads_major; int n = pr_niv > 0 ? pr_niv : 7;
    int d = ((note - pr_root) % 12 + 12) % 12, below = 0, deg = -1;
    static const int black[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};   /* C# D# F# G# A#: a piano's black keys */
    int acc = black[(note % 12 + 12) % 12];
    for (int k = 0; k < n; k++) { if (iv[k] == d) deg = k; if (iv[k] < d) below = k; }
    if (pads_scheme == PCS_PIANO) {
        if (deg == 0) return tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].color : 0x40C0FF;
        if (deg < 0) return pads_hue_drive_c(PADS_PIANO_ACC_H, PADS_PIANO_OUT_L, PADS_OUT_C);
        return acc ? pads_hue_drive(PADS_PIANO_ACC_H, PADS_PIANO_ACC_L) : pads_hue_drive(PADS_PIANO_NAT_H, PADS_PIANO_NAT_L);
    }
    if (deg == 0) return pads_hue_drive(PADS_ROOT_H, PADS_ROOT_L);
    if (deg > 0) {
        double h = PADS_ROOT_H + 360.0 * deg / n;
        return pads_scheme == PCS_RAINBOW_KEYS && acc ? pads_hue_drive_c(h, PADS_ACC_L, PADS_ACC_C) : pads_hue_drive(h, PADS_DEG_L);
    }
    double h = PADS_ROOT_H + 360.0 * (below + 0.5) / n;   /* outside the scale: between its neighbouring degrees */
    return pads_scheme == PCS_RAINBOW ? pads_hue_drive(h, PADS_OFF_L) : pads_hue_drive_c(h, PADS_OUT_L, PADS_OUT_C);
}
static uint32_t pads_scale(uint32_t c, int num, int den) {
    return ((c >> 16 & 255) * num / den) << 16 | ((c >> 8 & 255) * num / den) << 8 | (c & 255) * num / den;
}
static uint32_t pads_color(int i) {
    if (pads_launch() && !pads_track_mode) return ss_pad_color(i);
    if (pads_steps()) {
        pads_step_pitch = pads_step_pitch_now();
        uint32_t tc = tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].color : 0x40C0FF;
        double len = pr.looping ? pr.loop_end - pr.loop_start : pr.length, rel = tp.pos - pr.clip_start;
        if (len > 0 && tp.playing) {
            double ph = fmod(rel - (pr.looping ? 0 : 0), len); if (ph < 0) ph += len;
            if (fabs(pr.loop_start + ph - pads_step_t(i)) < 0.125 || (pr.loop_start + ph >= pads_step_t(i) && pr.loop_start + ph < pads_step_t(i) + 0.25)) return 0xFFFFFF;
        }
        int k = pads_step_note(i);
        if (k >= 0) return pr.nt[k].sel ? 0xFFFFFF : tc;
        return i % 4 == 0 ? 0x1A1A1A : 0x0A0A0A;
    }
    if (pads_track_mode) {
        int ids[16], n = pads_track_window(ids);
        if (i >= n) return 0;
        const struct m_track *t = &song.t[ids[i]];
        if (ids[i] == tp.sel) return 0xFFFFFF;
        return t->mute ? pads_scale(t->color, 1, 10) : t->color;
    }
    int held = pads_held_note[i] >= 0;
    if (pads_level == PL_16 && pads_16_note >= 0) {   /* the note's colour, dim (7) to full (127) */
        if (held) return 0xFFFFFF;
        uint32_t c = 0;
        for (int k = 0; k < 16 && pd.have; k++) if (pd.p[k].note == pads_16_note) c = pd.p[k].col;
        if (!c) c = tp.sel >= 0 && tp.sel < song.nt ? song.t[tp.sel].color : 0x40C0FF;
        return pads_scale(c, 2 + i, 17);
    }
    if (pd.have) {
        if (pd.p[i].note < 0) return 0;
        if (held) return 0xFFFFFF;
        if (!(pd.p[i].flags & 1)) return 0x0C0C0C;                                     /* empty pad: barely lit */
        uint32_t c = pd.p[i].col ? pd.p[i].col : 0x808080;
        return pd.p[i].flags & 2 ? pads_scale(c, 1, 8) : c;
    }
    int note = pads_melody_note(i);
    if (note < 0) return 0;
    for (int k = 0; k < 16; k++) if (pads_held_note[k] == note) return PADS_PLAYING;   /* every pad of a playing note */
    return pads_degree_rgb(note);
}
/* a pad's colour as the screen shows it (Help's panel): the LEDs are linear in their drive, the screen is not (sRGB),
 * so a dim drive looks brighter on a pad than the same value on the screen; this is what the pad looks like */
static uint32_t pads_screen_rgb(uint32_t c) {
    uint32_t o = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
        double d = (c >> sh & 255) / 255.0, v = d <= 0.0031308 ? 12.92 * d : 1.055 * pow(d, 1 / 2.4) - 0.055;
        o |= (uint32_t)lround(v * 255) << sh;
    }
    return o;
}

/* ---- output ---- */
static void pads_send(const uint8_t *b, int n) {
    static int fd = -1;
#ifdef LR_HOST   /* the tests read what would go to lrhelper */
    if (n >= 4 && b[0] == 'N') host_out("pnote", "%02x %d %d", b[1], b[2], b[3]);
    else if (n >= 4 && b[0] == 'R') host_out("rpt", "%d %d %d", b[1], b[2], b[3]);
    (void)fd; return;
#endif
    if (!helper_ok) return;
    if (fd < 0) { fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return; fcntl(fd, F_SETFL, O_NONBLOCK); }
    sendto(fd, b, (size_t)n, 0, (struct sockaddr *)&helper_addr, sizeof helper_addr);
}
static void pads_note_msg(int st, int note, int vel) {
    uint8_t m[4] = {'N', (uint8_t)st, (uint8_t)note, (uint8_t)vel};
    pads_send(m, 4);
}
static void pads_repeat_send(void) {   /* lrhelper's repeat: 'R' <on> <rate> <velocity follows pressure> */
    uint8_t m[4] = {'R', (uint8_t)pads_repeat(), (uint8_t)pads_repeat_rate, (uint8_t)(pads_level == PL_PADS)};
    pads_send(m, 4);
}
static void pads_release_all(void) {
    for (int i = 0; i < 16; i++) if (pads_held_note[i] >= 0) { pads_note_msg(0x80, pads_held_note[i], 0); pads_held_note[i] = -1; }
}

/* ---- input (from the panel: pad index 0 = PAD 1 bottom left, row-major upward) ---- */
static int rec_pass(void);   /* rec.c: an automation pass runs (the pads play nothing: Live records automation only) */
static void pads_input(int st, int i, int vel) {
    if (i < 0 || i >= 16) return;
    int on = st == 0x90 && vel > 0;
    if (pads_track_mode) {
        if (!on) return;
        int ids[16], n = pads_track_window(ids);
        if (i < n) {
            const struct m_track *t = &song.t[ids[i]];
            if (ui_shift_now()) live_cmd("solo %d %d", ids[i], !t->solo); else live_cmd("mute %d %d", ids[i], !t->mute);
        }
        pads_track_used = 1;
        return;
    }
    if (pads_launch()) { if (on) ss_pad_press(i); return; }
    if (pads_steps()) {   /* Steps: tap toggles the step's note; holding it selects the note for the Q-Links */
        if (!on || st == 0xA0) return;
        pads_step_pitch = pads_step_pitch_now();
        int k = pads_step_note(i);
        if (k >= 0) { pr_select_only(k); pr_erase(); }
        else pr_add_at(pads_step_pitch, pads_step_t(i), 0.25);
        model_dirty = 1;
        return;
    }
    if (st == 0xA0) { if (pads_held_note[i] >= 0 && pads_level == PL_PADS) pads_note_msg(0xA0, pads_held_note[i], bnd(vel, 1, 127)); return; }
    /* an automation pass: no note reaches Live (a Session pass overdubs the MPC's track on the MPC's own port); a
     * note held from before ends as usual */
    if (on && rec_pass()) return;
    if (on) {
        int note = pads_note(i);
        if (note < 0) return;
        if (pads_held_note[i] >= 0) pads_note_msg(0x80, pads_held_note[i], 0);
        pads_held_note[i] = note;
        pads_step_pitch = note;   /* Steps edit what was played last */
        if (pads_level != PL_16) pads_last_note = note;
        int v = pads_level == PL_FULL ? 127 : pads_level == PL_HALF ? 64 : pads_level == PL_16 ? pads_16_level(i) : bnd(vel, 1, 127);
        pads_note_msg(0x90, note, v);
    } else if (pads_held_note[i] >= 0) {
        pads_note_msg(0x80, pads_held_note[i], 0);
        pads_held_note[i] = -1;
    }
}
static void pads_bank_set(int b) {   /* Pad Bank A-D: Launch rows, Steps bar, else the octave / the rack's window */
    if (pads_launch()) { pads_launch_bank = b; model_dirty = 1; return; }
    if (pads_steps()) { pads_step_bar = b; model_dirty = 1; return; }
    pads_release_all();
    if (pd.have) live_cmd("drum_scroll %d", 9 + 4 * b);   /* the rack keeps its own window (Live's, as Push shows it) */
    else pads_bank = b;                                     /* the octave of the melody layout */
    model_dirty = 1;
}
/* Full Level / Half Level / 16 Levels: one at a time; the same key again: the pads' own velocity */
static void pads_level_set(int l) {
    pads_release_all();
    pads_level = pads_level == l ? PL_PADS : l;
    if (pads_level == PL_16) pads_16_note = pads_last_note >= 0 ? pads_last_note : pd.have ? pd.p[0].note : pads_melody_note(0);
    pads_repeat_send();
    model_dirty = 1;
}
static void pads_repeat_hold(int down) { pads_repeat_held = down; pads_repeat_send(); model_dirty = 1; }
static void pads_repeat_latch_toggle(void) { pads_repeat_latch = !pads_repeat_latch; pads_repeat_send(); model_dirty = 1; }
static int pads_repeat_reset(void) { pads_repeat_rate = 4; pads_repeat_send(); settings_save(); model_dirty = 1; return 1; }   /* 1/16 */
static void pads_repeat_rate_step(int d) { pads_repeat_rate = bnd(pads_repeat_rate + d, 0, 7); pads_repeat_send(); settings_save(); model_dirty = 1; }
/* Track Mute: held = Track mode at once; a tap (let go within the long-press time, no pad hit) mutes the track. A
 * hold without a pad only looked at the tracks: it changes nothing (hold never acts, the UX doc's rule) */
#define PADS_TAP_S 0.45
static double pads_track_t0;
static void pads_track_hold(int down) {
    if (down) { pads_release_all(); pads_track_mode = 1; pads_track_used = 0; pads_track_t0 = now_s(); return; }
    pads_track_mode = 0;
    if (!pads_track_used && now_s() - pads_track_t0 < PADS_TAP_S && tp.sel >= 0 && tp.sel < song.nt) {
        if (ui_shift_now()) live_cmd("solo %d %d", tp.sel, !song.t[tp.sel].solo);
        else live_cmd("mute %d %d", tp.sel, !song.t[tp.sel].mute);
    }
}

static int pads_bank_shown(void) {   /* the lit Pad Bank key, -1 none */
    if (pads_launch()) return pads_launch_bank;
    if (pads_steps()) return pads_step_bar;
    if (pd.have) { int b = pd.scroll - 9; return b >= 0 && b % 4 == 0 && b / 4 < 4 ? b / 4 : -1; }   /* the rack's window as Live has it */
    return pads_bank;
}
static int pads_grid_held(void) { return pads_launch_held; }
static void pads_grid_hold(int down) {   /* Grid (Shift + Main): held = Launch; a double press latches, a press unlatches */
    double t = now_s();
    if (down) {
        pads_release_all();
        if (pads_launch_latched) { pads_launch_latched = 0; pads_grid_up_t = -10; }
        else if (t - pads_grid_up_t < 0.4) { pads_launch_latched = 1; pads_grid_up_t = -10; }
        else { pads_launch_held = 1; pads_grid_down_t = t; }
    } else if (pads_launch_held) {   /* only a short press counts as the first of a double press */
        pads_launch_held = 0;
        pads_grid_up_t = t - pads_grid_down_t < 0.4 ? t : -10;
    }
    model_dirty = 1;
}

#ifdef LR_DEV
/* the pads as lit, for the test hook 'P' (pads): mode, Pad Bank, then note:rrggbb per pad 0-15 */
static int pads_state_text(char *b, size_t n) {
    const char *m = pads_launch() ? "launch" : pads_track_mode ? "track" : pads_steps() ? "steps" : pd.have ? "drum" : "melody";
    static const char *const lv[4] = {"pads", "full", "half", "16"};
    int r = snprintf(b, n, "P mode=%s bank=%d full=%d level=%s repeat=%d rate=%s", m, pads_bank_shown(), pads_level == PL_FULL,
                     lv[bnd(pads_level, 0, 3)], pads_repeat(), pads_rate_names[pads_repeat_rate]);
    for (int i = 0; i < 16 && r > 0 && r < (int)n; i++)
        r += snprintf(b + r, n - (size_t)r, " %d:%06x", pads_note(i), (unsigned)(pads_shown[i] & 0xFFFFFF));
    return r < 0 ? 0 : r >= (int)n ? (int)n - 1 : r;
}
#endif

/* ---- every frame: lights (changed pads only), keep-alive, the script's pads on ---- */
static void pads_tick(double t) {
    static double last_k, last_on;
    ss_tick(t);
    if (t - last_on > 2.0) { live_cmd("pads 1"); last_on = t; }
    if (t - last_k > 0.5) {
        uint8_t k[17] = {'K'}; int n = 1;
        for (int i = 0; i < 16; i++) if (pads_held_note[i] >= 0) k[n++] = (uint8_t)pads_held_note[i];
        pads_send(k, n); pads_repeat_send(); last_k = t;
    }
    if (!panel_ready) return;   /* not the panel's host yet (lrmpc.c): the claim's answer paints them all */
    for (int i = 0; i < 16; i++) {
        uint32_t c = pads_color(i);
        if (!pads_shown_ok || c != pads_shown[i]) { pad_send(i, c); pads_shown[i] = c; }
    }
    pads_shown_ok = 1;
}
