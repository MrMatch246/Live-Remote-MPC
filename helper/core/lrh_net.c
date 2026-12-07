/* lrh_net.c: the helper's network. It is the only process of Live Remote on the network:
 *   LR_PORT_BRIDGE (47802, any address)  the MPC's hello (broadcast until it knows us) and its commands ('C' + text,
 *                                        relayed to the LiveRemote script on localhost 47807)
 *   LR_PORT_RELAY (47805, localhost)     the script's state for the MPC: u16 MPC port (little endian) + payload
 *   LRH_WAVE_PORT (47830, localhost)     the script's requests: waveforms (lrh_waves.c), Max panels (lrh_maxpanel.c),
 *                                        plug-in presets (lrh_presets.c)
 * Each hello is answered with an empty LR_MIDI packet to the MPC's LR_PORT_MIDI (the MPC learns where we are). The MPC's
 * LR_WAVE_WANT asks for a waveform's peaks again (one it shows and does not have whole). */
#include "lrh.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

volatile int lrh_waves_resend;
static plat_lock *lk;
static uint32_t mpc_addr; static int mpc_ok; static double mpc_t, mpc_first_t;   /* the MPC, from its hello */
static plat_sock out_sock = -1;     /* everything we send: to the MPC, and the commands to the script */
static long n_hello, n_cmd, n_relay, n_send_err; static int last_err;

static void note_send(int r) {
    if (r >= 0) return;
    plat_lock_take(lk); n_send_err++; last_err = -r; plat_lock_give(lk);
}
void lrh_net_to_mpc(uint16_t port, const void *b, size_t n) {
    plat_lock_take(lk);
    int ok = mpc_ok && plat_now() - mpc_t < 3; uint32_t a = mpc_addr;
    plat_lock_give(lk);
    if (ok) note_send(plat_udp_send(out_sock, a, port, b, n));
}
int lrh_net_to_mpc_bulk(uint16_t port, const void *b, size_t n) {   /* waits out a full send buffer (bulk threads only) */
    plat_lock_take(lk);
    int ok = mpc_ok && plat_now() - mpc_t < 3; uint32_t a = mpc_addr;
    plat_lock_give(lk);
    if (!ok) return -1;
    int r = 0;
    for (int tries = 0; tries < 50; tries++) {   /* up to ~100 ms: the Wi-Fi drains a socket buffer far sooner */
        r = plat_udp_send(out_sock, a, port, b, n);
        if (r >= 0 || !plat_err_busy(-r)) break;
        plat_sleep_us(2000);
    }
    note_send(r);
    return r;
}
void lrh_net_to_script(const void *b, size_t n) { plat_udp_send(out_sock, 0x7F000001u, LRH_CMD_PORT, b, n); }
int lrh_net_send_state(const void *b, size_t n) {   /* to the MPC the script names (rt_state), state port */
    uint32_t a;
    if (!lrh_st_mpc[0] || plat_ip_parse(lrh_st_mpc, &a)) return -1;
    int r = plat_udp_send(out_sock, a, LRH_STATE_PORT, b, n);
    note_send(r);
    return r;
}

static void *mpc_loop(void *arg) {   /* the MPC's hello and commands */
    plat_sock s = (plat_sock)arg;
    uint8_t buf[1600];
    while (!lrh_quit) {
        uint32_t from; int fport;
        long r = plat_udp_recv(s, buf, sizeof buf, &from, &fport);
        if (r >= (long)sizeof(lr_hello) && buf[0] == LR_HELLO) {
            plat_lock_take(lk);
            int fresh = !mpc_ok || from != mpc_addr || plat_now() - mpc_t > 3;
            if (fresh) mpc_first_t = plat_now();
            mpc_addr = from; mpc_ok = 1; mpc_t = plat_now(); n_hello++;
            plat_lock_give(lk);
            lr_midi_hdr h = {LR_MIDI, 0, 0};   /* an empty MIDI packet: tells the MPC where we are */
            lrh_net_to_mpc(LR_PORT_MIDI, &h, sizeof h);
            if (fresh) { lrh_waves_resend = 1; char ip[32]; plat_ip_str(from, ip, sizeof ip); lrh_log("MPC here: %s", ip); }
        } else if (r >= 5 && buf[0] == LR_WAVE_WANT) {   /* the MPC misses (part of) a waveform */
            uint32_t id; memcpy(&id, buf + 1, 4);
            lrh_waves_want(id);
        } else if (r > 1 && buf[0] == LR_COMMAND) {   /* for the LiveRemote script, on localhost */
            plat_lock_take(lk); n_cmd++; plat_lock_give(lk);
            plat_udp_send(out_sock, 0x7F000001u, LRH_CMD_PORT, buf + 1, (size_t)r - 1);
        }
    }
    return NULL;
}
static void *relay_loop(void *arg) {   /* the script -> the MPC */
    plat_sock s = (plat_sock)arg;
    static uint8_t buf[65536];
    while (!lrh_quit) {
        long r = plat_udp_recv(s, buf, sizeof buf - 1, NULL, NULL);
        if (r < 3) continue;
        uint16_t port = (uint16_t)(buf[0] | buf[1] << 8);
        if (port != LRH_STATE_PORT) continue;   /* the MPC's state port only */
        lrh_net_to_mpc(port, buf + 2, (size_t)(r - 2));
        plat_lock_take(lk); n_relay++; plat_lock_give(lk);
        if (buf[2] == 'L') {   /* the transport line: Live's beat clock for Note Repeat */
            buf[r] = 0;
            for (char *l = (char *)buf + 3; l && *l;) {
                char *nl = strchr(l, '\n');
                if (l[0] == 'S' && l[1] == ' ') { if (nl) *nl = 0; lrh_pads_clock_line(l); break; }
                l = nl ? nl + 1 : NULL;
            }
        }
    }
    return NULL;
}
static void *wave_loop(void *arg) {   /* the script's requests without a file handed over (paths) */
    plat_sock s = (plat_sock)arg;
    char buf[4200];
    while (!lrh_quit) {
        long r = plat_udp_recv(s, buf, sizeof buf - 1, NULL, NULL);
        if (r > 0) { buf[r] = 0; if (!lrh_as_request(buf, -1) && !lrh_mxp_request(buf) && !lrh_pp_request(buf)) lrh_waves_request(buf, -1); }
        if (lrh_waves_resend) { lrh_waves_resend = 0; lrh_waves_resend_all(); }
    }
    return NULL;
}
static void fd_request(const char *text, int fd) {   /* the file channel: the script hands over a file Live opened */
    if (lrh_as_request(text, fd)) return;   /* it keeps the file */
    if (lrh_mxp_request(text) || lrh_pp_request(text)) { if (fd >= 0) plat_fd_close(fd); return; }
    lrh_waves_request(text, fd);
}

int lrh_net_start(void) {   /* the helper's ports, or it exits (launchd starts it again) */
    lk = plat_lock_new();
    lrh_waves_init(); lrh_mxp_init();
    out_sock = plat_udp_bind(0, 0, 0, 0);
    static const struct { uint32_t addr; int port; void *(*loop)(void *); int rcvbuf; } nets[] = {
        {0, LR_PORT_BRIDGE, mpc_loop, 0}, {0x7F000001u, LR_PORT_RELAY, relay_loop, 4 << 20}, {0x7F000001u, LRH_WAVE_PORT, wave_loop, 0}};
    plat_sock s[3];
    for (int k = 0; k < 3; k++)
        if ((s[k] = plat_udp_bind(nets[k].addr, nets[k].port, nets[k].loop == mpc_loop ? 0 : 1000, nets[k].rcvbuf)) < 0) {
            lrh_log("UDP port %d is taken: another helper?", nets[k].port);
            return -1;
        }
    for (int k = 0; k < 3; k++) plat_thread(nets[k].loop, (void *)s[k]);
    if (plat_fd_channel_start(fd_request) && lrh_verbose) lrh_log("no file channel: waveforms are read by path");
    return 0;
}

void lrh_net_status(char *json, size_t n) {
    plat_lock_take(lk);
    char ip[32] = ""; if (mpc_ok) plat_ip_str(mpc_addr, ip, sizeof ip);
    double ago = mpc_ok ? plat_now() - mpc_t : -1;
    snprintf(json, n, "\"mpc\": \"%s\", \"mpc_heard_ago\": %.1f, \"mpc_heard_for\": %.0f, \"script_mpc\": \"%s\", "
             "\"hellos\": %ld, \"commands\": %ld, \"relayed\": %ld, \"send_errors\": %ld, \"last_send_error\": \"%s\"",
             ip, ago, mpc_ok ? plat_now() - mpc_first_t : 0.0, lrh_st_mpc, n_hello, n_cmd, n_relay, n_send_err,
             last_err ? plat_errstr(last_err) : "");
    plat_lock_give(lk);
}
