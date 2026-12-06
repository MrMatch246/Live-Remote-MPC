/* rec.c: recording the MPC way, included by lrmpc.c before
 * ui.c.
 *
 * Rec = record-ready (the Rec key blinks, the status bar says REC READY). While ready the Q-Link strip lends the
 * take's settings: length (free / 1 / 2 / 4 / 8 / 16 bars), mode (new: an empty place / overdub: into what is there)
 * and Rec Quantize, which is Live's Record Quantization itself (tp.rq from the transport line; a change here writes
 * Live's, a change in Live shows here). Play starts the take at the playhead's bar, Play Start at the song's start;
 * Rec again (or -) leaves record-ready. The script runs the take with Live's own Arrangement Record (recording.py):
 * no count-in of the MPC's (Live's own count-in applies as Live decides), no arm changes, Live's result untouched.
 * When it ends the take is selected and shown in the Track level; a refused take (RX) is a flash.
 *
 * Shift + Overdub: an automation pass. Live's Arrangement Record writes
 * automation and nothing else: the script sets No Input on the armed tracks, the MPC's track and Live's selected
 * track (and on any track armed during the pass) and gives each its input back after, with Automation Arm, overdub and
 * the record settings (recording.py AutoPass). Playing: a punch-in where Live is; stopped: from the playhead shown.
 * Shift + Overdub again (or Rec) punches out, playback goes on; Stop ends it too. Arrangement only: refused while the
 * Session view is shown. The status bar says REC AUTO, the
 * message line how many inputs the pass holds and gives back; the pads play nothing meanwhile. */

/* length: an index of rec_lengths. Free at every start, so a long take never needs a setting changed first; a fixed
 * length is set for the session on the Tempo page or the strip while record-ready, and never kept across starts.
 * autop: the running recording is an automation pass (not a take) */
static struct { int ready, running, length, mode, track, autop; double start, t; } recstate = {0, 0, 0, 0, -1, 0, 0, 0};
static const int rec_lengths[] = {0, 1, 2, 4, 8, 16};
static const char *const rec_quants[] = {"Off", "1/4", "1/8", "1/8T", "1/8+T", "1/16", "1/16T", "1/16+T", "1/32"};
#define REC_NL 6
enum { REC_NEW, REC_OVERDUB, REC_NMODES };
static const char *const rec_modes[REC_NMODES] = {"New", "Overdub"};
#define REC_NQ 9

/* Rec Quantize = Live's Record Quantization (S line, field 20). The last grid that was on (TC's On/Off returns to it)
 * is the MPC's memory; a value set here holds against an older S line for a moment (UDP: the echo comes later). */
static int rec_rq_last = 5;   /* 1/16 */
static int rec_rq_pending = -1; static double rec_rq_pending_t;
static int rec_quantize(void) { return bnd(tp.rq, 0, REC_NQ - 1); }
static void rec_rq_seen(void) {   /* the S line brought Live's value */
    if (rec_rq_pending >= 0) {
        if (tp.rq == rec_rq_pending || now_s() - rec_rq_pending_t > 0.6) rec_rq_pending = -1;
        else tp.rq = rec_rq_pending;
    }
    if (tp.rq > 0 && tp.rq < REC_NQ) rec_rq_last = tp.rq;
}
static void rec_set_quant(int q) {   /* the MPC changes Live's Record Quantization */
    q = bnd(q, 0, REC_NQ - 1);
    if (q) rec_rq_last = q;
    if (q == rec_quantize()) return;
    tp.rq = q; rec_rq_pending = q; rec_rq_pending_t = now_s();
    live_cmd("rec_quant %d", q);
    model_dirty = 1;
}
static void rec_rq_toggle(void) { rec_set_quant(rec_quantize() ? 0 : rec_rq_last); }

static void rec_toggle(void) {
    if (recstate.running && recstate.autop) { live_cmd("rec_auto_end"); recstate.running = 0; model_dirty = 1; return; }   /* punch out */
    if (recstate.running) { live_cmd("play 0"); return; }   /* Rec during a take: stop it */
    recstate.ready = !recstate.ready;
    model_dirty = 1;
}
enum { REC_FROM_PLAYHEAD, REC_FROM_SONG_START, REC_FROM_LOOP_START };
static int rec_session_shown(void);   /* ui.c: the Session view is shown (Session: no automation pass) */
static int rec_pass(void) { return recstate.running && recstate.autop; }   /* the pads play nothing meanwhile (pads.c) */
/* Shift + Overdub: an automation pass starts (Arrangement, from the playhead shown; playing: where Live is) or, running,
 * punches out. Not while a take records or record-ready is on (Rec's own flow), not in the Session view. */
static void rec_pass_toggle(void) {
    if (rec_pass()) { live_cmd("rec_auto_end"); recstate.running = recstate.autop = 0; model_dirty = 1; return; }
    if (rec_session_shown()) { toast("Automation pass: Arrangement only (Song view)"); return; }
    if (recstate.running) { toast("A take is recording"); return; }
    if (tp.rec) { toast("Live is recording"); return; }
    pads_release_all();
    live_cmd("rec_auto %.4f", tp.pos);
    recstate.ready = 0; recstate.running = 1; recstate.autop = 1; recstate.t = now_s();
    model_dirty = 1;
}
/* leaving Live Remote (Exit, Power off): a running automation pass punches out now, every input back, rather than at
 * the script's 4 s silence (which still covers a lost MPC). A take goes on: it is Live's own recording, which Live ends
 * at its length or its Stop. */
static void rec_leave(void) {
    if (rec_pass()) { live_cmd("rec_auto_end"); recstate.running = recstate.autop = 0; }
    recstate.ready = 0;
}
static void rec_start(int from) {   /* Play / Play Start / Shift + Play Start while ready */
    double bar = tp.den > 0 ? tp.num * 4.0 / tp.den : 4;
    double start = from == REC_FROM_SONG_START ? 0 : from == REC_FROM_LOOP_START ? tp.loop_start : floor(tp.pos / bar + 1e-6) * bar;
    if (tp.sel < 0 || tp.sel >= song.nt || song.t[tp.sel].kind != 't') { toast("No track"); return; }
    recstate.track = tp.sel; recstate.start = start;
    live_cmd("rec_take %d %.4f %d %s", tp.sel, start, rec_lengths[recstate.length], recstate.mode == REC_OVERDUB ? "overdub" : "new");
    recstate.ready = 0; recstate.running = 1; recstate.autop = 0; recstate.t = now_s(); tp.rec = 1;
    model_dirty = 1;
}
/* a take that never started (the script refused it without word) or ended without word: no "running" state stays */
static void rec_tick(double t) {   /* (an automation pass's end comes as RA 0: this is for a lost line) */
    if (recstate.running && !tp.playing && !tp.armed && t - recstate.t > 3) { recstate.running = recstate.autop = 0; tp.rec = 0; model_dirty = 1; }
}
/* RA <1|0> <n>: an automation pass runs, the inputs of n tracks off / it ended, n inputs back: the message line says so */
static void ra_line(char *l) {
    int on = 0, n = 0;
    if (sscanf(l + 2, "%d %d", &on, &n) < 1) return;
    char b[120];
    if (on) {
        recstate.running = 1; recstate.autop = 1; recstate.ready = 0; recstate.t = now_s();
        if (n > 0) snprintf(b, sizeof b, "Automation only \xC2\xB7 inputs off on %d track%s", n, n == 1 ? "" : "s");
        else snprintf(b, sizeof b, "Automation only");
    } else {
        if (recstate.autop) recstate.running = 0;
        recstate.autop = 0;
        if (n > 0) snprintf(b, sizeof b, "Automation recorded \xC2\xB7 inputs back on %d track%s", n, n == 1 ? "" : "s");
        else snprintf(b, sizeof b, "Automation recorded");
    }
    toast(b);
    model_dirty = 1;
}
static void sg_open_track_at(double beat);   /* view_song.c: Track level, the selection in view */
static void rt_line(char *l) {   /* RT <0|1> <track> <start>: the script's take started / ended; RX <why>: refused */
    if (l[1] == 'X') {
        recstate.running = recstate.autop = 0; tp.rec = 0;
        toast(l[2] == ' ' && l[3] ? l + 3 : "Not recorded");
        model_dirty = 1;
        return;
    }
    int on = 0, track = -1; double start = 0;
    if (sscanf(l + 2, "%d %d %lf", &on, &track, &start) < 3) return;
    start = fin(start);
    recstate.running = on;
    if (!on) {   /* the take is selected and in view: Track level on it */
        tp.rec = 0;
        if (track >= 0 && track < song.nt) {
            ta_sel_track = track; ta_sel_start = start;
            sg_open_track_at(start);   /* the take in view (its clip may not be in the song state yet) */
        }
    }
    model_dirty = 1;
}

/* the Q-Link strip while ready */
static void rec_qlinks(struct uiql *q) {
    static const char *nm[3] = {"Length", "Mode", "Rec Quantize"};
    for (int i = 0; i < 3; i++) { q[i].valid = 1; q[i].col = 0xE5483A; snprintf(q[i].name, sizeof q[i].name, "%s", nm[i]); }
    int n = rec_lengths[recstate.length];
    if (n) snprintf(q[0].value, sizeof q[0].value, "%d bar%s", n, n > 1 ? "s" : ""); else snprintf(q[0].value, sizeof q[0].value, "Free");
    snprintf(q[1].value, sizeof q[1].value, "%s", rec_modes[recstate.mode]);
    snprintf(q[2].value, sizeof q[2].value, "%s", rec_quants[rec_quantize()]);
    q[0].v = recstate.length / (double)(REC_NL - 1); q[1].v = recstate.mode / (double)(REC_NMODES - 1); q[2].v = rec_quantize() / (double)(REC_NQ - 1);
}
static int rec_qreset(int q) {   /* Erase + Q-Link: Free, New, Rec Quantize off */
    if (q == 0) recstate.length = 0; else if (q == 1) recstate.mode = REC_NEW; else if (q == 2) rec_set_quant(0); else return 0;
    model_dirty = 1;
    return 1;
}
static void rec_qturn(int q, int d) {   /* lists step every 3 detents */
    static int acc[4];
    if (q < 0 || q > 2) return;
    int s = detent_steps(&acc[q], d, 3);
    if (!s) return;
    if (q == 0) recstate.length = bnd(recstate.length + s, 0, REC_NL - 1);
    else if (q == 1) recstate.mode = bnd(recstate.mode + s, 0, REC_NMODES - 1);
    else rec_set_quant(rec_quantize() + s);
    model_dirty = 1;
}
