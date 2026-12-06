/* lrh_pads.c: the pads into Live ("Live Remote" MIDI port) and Note Repeat.
 * From the MPC (UDP 47820):
 *   'N' <midi bytes>        pad messages (note on / off, poly pressure), channel 1
 *   'K' <note>...           the notes its pads hold, every 0.5 s: any other note still on here is released, and all
 *                           of them when nothing arrives for 1.5 s (a lost note off never hangs a note)
 *   'R' <on> <rate> <pressure>   Note Repeat (with every change and every 0.5 s): while on, every held note repeats
 *                           on Live's beat grid at rate 0-7 (Push's: 1/4 1/4T 1/8 1/8T 1/16 1/16T 1/32 1/32T), half
 *                           a step long; pressure 1: the pad's poly pressure sets the velocity of the next hits.
 *                           Live's grid comes from the script's transport line (S) as it is relayed to the MPC: the
 *                           song position and tempo, followed smoothly between lines; while Live stands still the
 *                           grid starts at the first pad pressed. Live's own note repeat (the script interface's)
 *                           only acts on the input port of a control surface, which "Live Remote" is not. */
#include "lrh.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static plat_lock *notes_lk, *clk_lk;
static uint8_t note_on[128];          /* notes this helper has on in Live */
static double pads_last;              /* when the MPC last sent anything */
static long pads_packets, notes_sent; /* for the status */
static void note_off(int k) { uint8_t m[3] = {0x80, (uint8_t)k, 0}; plat_midi_send(m, 3); note_on[k] = 0; }
static const double rep_rates[8] = {1.0, 2.0 / 3, 0.5, 1.0 / 3, 0.25, 1.0 / 6, 0.125, 1.0 / 12};
static struct {
    int on, rate, pressure;
    uint8_t held[128], vel[128];   /* the pads' held notes and the velocity of their next hit */
    double press_beat[128];        /* where on the grid a note was pressed (no extra hit right after it) */
    double off_beat[128];          /* a repeated hit ends here (-1: none) */
    double anchor;                 /* Live stands still: when the grid started (the first pad) */
    long last_step;
} rep = {.anchor = -1, .last_step = -1};
static struct { double pos, tempo, t; int playing, have; } clk = {0, 120, 0, 0, 0};

void lrh_pads_clock_line(const char *l) {   /* S <playing> <rec> <overdub> <loop> <loop start> <loop length> <pos> <tempo> ... */
    int playing, a, b, c; double ls, ll, pos, tempo;
    if (!clk_lk || sscanf(l + 2, "%d %d %d %d %lf %lf %lf %lf", &playing, &a, &b, &c, &ls, &ll, &pos, &tempo) != 8 || tempo <= 0) return;
    double t = plat_now();
    plat_lock_take(clk_lk);
    double est = clk.have && clk.playing ? clk.pos + (t - clk.t) * clk.tempo / 60 : pos;
    /* followed smoothly: a small difference (the script's tick jitter) is taken in part; a jump (loop, locate, start)
     * at once */
    clk.pos = playing && clk.playing && fabs(pos - est) < 0.1 ? est + (pos - est) * 0.2 : pos;
    clk.tempo = tempo; clk.t = t; clk.playing = playing; clk.have = 1;
    plat_lock_give(clk_lk);
}
static double clock_beat(double t, int *playing) {   /* Live's song position now, or the free grid while it stands */
    plat_lock_take(clk_lk);
    double tempo = clk.tempo, b;
    *playing = clk.playing;
    if (clk.playing) b = clk.pos + (t - clk.t) * tempo / 60;
    else b = rep.anchor >= 0 ? (t - rep.anchor) * tempo / 60 : 0;
    plat_lock_give(clk_lk);
    return b;
}
static int rep_any_held(void) { for (int k = 0; k < 128; k++) if (rep.held[k]) return 1; return 0; }
static void pads_packet(const uint8_t *b, int n) {
    plat_lock_take(notes_lk);
    pads_last = plat_now(); pads_packets++;
    if (b[0] == 'N') {
        for (int i = 1; i + 3 <= n; i += 3) {
            uint8_t st = b[i] & 0xF0, k = b[i + 1] & 127, v = b[i + 2] & 127;
            if (st != 0x90 && st != 0x80 && st != 0xA0) continue;
            if (st == 0x90 && v) {   /* a pad: its first hit at once; with repeat on, the grid goes on from here */
                int playing; double t = plat_now();
                if (!rep_any_held() && !clk.playing) rep.anchor = t;
                rep.held[k] = 1; rep.vel[k] = v; rep.press_beat[k] = clock_beat(t, &playing); rep.off_beat[k] = -1;
            } else if (st == 0x80 || (st == 0x90 && !v)) { rep.held[k] = 0; rep.off_beat[k] = -1; }
            else if (st == 0xA0 && rep.on && rep.pressure && v) rep.vel[k] = v;
            uint8_t m[3] = {st, k, v};
            plat_midi_send(m, 3); notes_sent++;
            if (st == 0x90) note_on[k] = v > 0; else if (st == 0x80) note_on[k] = 0;
        }
    } else if (b[0] == 'R' && n >= 4) {
        int on = b[1] != 0;
        if (on && !rep.on) rep.last_step = -1;
        rep.on = on; rep.rate = b[2] & 7; rep.pressure = b[3] != 0;
    } else if (b[0] == 'K') {   /* the MPC's held notes: release the rest */
        uint8_t held[128] = {0};
        for (int i = 1; i < n; i++) held[b[i] & 127] = 1;
        for (int k = 0; k < 128; k++) if (note_on[k] && !held[k]) note_off(k);
        for (int k = 0; k < 128; k++) if (!held[k]) rep.held[k] = 0;
    }
    plat_lock_give(notes_lk);
}
/* the repeat's clock: every millisecond, a crossed grid line hits every held note again (the one pressed less than
 * a third of a step before it excepted), and a hit ends half a step later */
static void *repeat_thread(void *arg) {
    (void)arg;
    while (!lrh_quit) {
        plat_sleep_us(1000);
        plat_lock_take(notes_lk);
        if (!rep.on || !rep_any_held()) { rep.last_step = -1; plat_lock_give(notes_lk); continue; }
        int playing; double beat = clock_beat(plat_now(), &playing), r = rep_rates[rep.rate];
        long step = (long)floor(beat / r + 1e-9);
        for (int k = 0; k < 128; k++)   /* the end of a repeated hit */
            if (rep.off_beat[k] >= 0 && beat >= rep.off_beat[k]) { if (note_on[k]) note_off(k); rep.off_beat[k] = -1; }
        if (rep.last_step >= 0 && step != rep.last_step) {
            double line = step * r;
            for (int k = 0; k < 128; k++) {
                if (!rep.held[k] || (line - rep.press_beat[k] < r / 3 && line >= rep.press_beat[k] - 1e-9)) continue;
                if (note_on[k]) note_off(k);
                uint8_t m[3] = {0x90, (uint8_t)k, rep.vel[k] ? rep.vel[k] : 100};
                plat_midi_send(m, 3); note_on[k] = 1;
                rep.off_beat[k] = line + r / 2;
            }
        }
        rep.last_step = step;
        plat_lock_give(notes_lk);
    }
    return NULL;
}
static void *pads_thread(void *arg) {
    plat_sock s = (plat_sock)arg;
    uint8_t b[512];
    while (!lrh_quit) {
        long n = plat_udp_recv(s, b, sizeof b, NULL, NULL);
        if (n > 0) { pads_packet(b, (int)n); continue; }
        plat_lock_take(notes_lk);   /* silence: after 1.5 s every note goes off */
        if (pads_last > 0 && plat_now() - pads_last > 1.5) { for (int k = 0; k < 128; k++) if (note_on[k]) note_off(k); pads_last = 0; }
        plat_lock_give(notes_lk);
    }
    return NULL;
}
int lrh_pads_start(void) {
    notes_lk = plat_lock_new(); clk_lk = plat_lock_new();
    for (int k = 0; k < 128; k++) rep.off_beat[k] = -1;
    if (plat_midi_open()) { lrh_log("no MIDI ports"); return -1; }
    plat_sock s = plat_udp_bind(0, LRH_PADS_PORT, 250, 0);
    if (s < 0) { lrh_log("UDP port %d is taken", LRH_PADS_PORT); return -1; }
    plat_thread(pads_thread, (void *)s);
    plat_thread(repeat_thread, NULL);
    return 0;
}
void lrh_pads_all_off(void) {
    if (!notes_lk) return;
    plat_lock_take(notes_lk); for (int k = 0; k < 128; k++) if (note_on[k]) note_off(k); plat_lock_give(notes_lk);
}
void lrh_pads_status(long *packets, long *notes) { *packets = pads_packets; *notes = notes_sent; }
