/* The Live Remote helper: the computer's side of Live Remote, beside the LiveRemote script in Live.
 *
 * 1. Live's device visualisations and their animation. Live renders a device's visualisation only for Push and only
 *    while a receiver takes part in the frame sync of the Push2 script's real-time client.
 *    The helper is that receiver: per frame it waits for Live, reads the image of the
 *    channel the device page shows and sends it to the MPC when it changed.
 * 2. MIDI ports: "Live Remote" (pads and keys as notes into Live; Live: Track on for its input, the script arms the
 *    MPC's track implicitly) and the pair "Live Remote Devices" for the stock Push2 control surface, which Live only
 *    loads with ports set (it stays idle and isolated: the script answers its identity request; nothing is ever sent
 *    back on the pair, so nothing can loop). The MPC sends pad MIDI here (UDP 47820) on its own thread.
 * 3. The network for the LiveRemote script, so only this process talks to the network (one firewall entry; Live
 *    itself never does, apart from Link): the MPC's hello and commands (UDP 47802; commands go to the script on
 *    localhost 47807), the script's state for the MPC (localhost 47805: u16 MPC port + payload, relayed), waveform
 *    peaks and Max for Live panels the script asks for (localhost 47830, and on macOS the file channel: the script
 *    opens the audio file inside Live and hands the open file over, so the helper never needs a file permission of
 *    its own), and the plug-in preset index and its conversions (lrh_presets.c). The helper owns these ports: when one is taken (a second helper), it exits and is started again.
 * 4. Its status for the installer's checks (plat_status_path(), JSON, every 2 s): version, the MPC heard, the ports,
 *    Live running, the real-time receiver.
 *
 * Where: the LiveRemote script writes <state dir>/rt_state whenever something changes:
 *   client <client id>      the memory-mapped client file of Live's real-time channel
 *   image <channel name>    RTC_Image_<uuid>, the visualisation of the device on the page ("" none)
 *   mpc <ip>                where the MPC is
 *   meter <track> <name>    a track meter the MPC shows: RTC_Meter_<uuid> (live/LiveRemote/meters.py), any number
 * To the MPC (UDP to its state port 47806):
 *   'H' 1 <live>            hello, once a second (the MPC learns where to send its pads); live: 1 while a Live
 *                           process runs here (Live not answering is then a dialog, else Live has quit)
 *   'V' 1 | channel hash u32 | frame u16 | w u16 | h u16 | first pixel u32 | pixels u32 | runs: rgb565 u16, count u8
 *       one packet per stretch of pixels, each decodable alone (little endian; pixels row-major; the amount Live's
 *       image adds above Push's background in a screen blend: the MPC adds its background back). A frame is sent when
 *       it changed (only the changed stretch), at most 30 per second, and whole once a second so a lost packet heals.
 *   'M' 1 | seq u16 | count u8 | 0 | count x (track u16, left peak u16, left RMS u16, right peak u16, right RMS u16)
 *       the meters named in rt_state, after every frame Live rendered in which one changed (~50 / s; every 0.25 s
 *       when none did); levels linear, 32768 = 0 dBFS; track: the script's index (lrh_meters.c)
 * From the MPC (UDP 47820): pads, held notes, Note Repeat (lrh_pads.c).
 * Build: helper/build_mac.sh (inside the Live Remote app), helper/build_win.sh (the portable core for Windows). */
#include "lrh.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#ifndef _WIN32
#include <unistd.h>
#else
#include <process.h>
#define getpid _getpid
#endif

volatile int lrh_quit;
int lrh_verbose;
static void on_sig(int s) { (void)s; lrh_quit = 1; }

void lrh_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); fflush(stderr);
}

/* ---- the state the script writes ---- */
char lrh_st_client[128], lrh_st_image[96], lrh_st_mpc[64];
int lrh_read_state(void) {   /* 1: changed (the file is tiny: read and compared every time) */
    char path[1024]; snprintf(path, sizeof path, "%s/rt_state", plat_state_dir());
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char c[128] = "", im[96] = "", ip[64] = "", line[256], meters[1200] = "";
    size_t ml = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "client ", 7)) snprintf(c, sizeof c, "%s", line + 7);
        else if (!strncmp(line, "image ", 6)) snprintf(im, sizeof im, "%s", line + 6);
        else if (!strncmp(line, "mpc ", 4)) snprintf(ip, sizeof ip, "%s", line + 4);
        else if (!strncmp(line, "meter ", 6) && ml + strlen(line) + 2 < sizeof meters)
            ml += (size_t)snprintf(meters + ml, sizeof meters - ml, "%s;", line + 6);
    }
    fclose(f);
    int ch = strcmp(c, lrh_st_client) || strcmp(im, lrh_st_image) || strcmp(ip, lrh_st_mpc);
    strcpy(lrh_st_client, c); strcpy(lrh_st_image, im); strcpy(lrh_st_mpc, ip);
    if (ch && lrh_verbose) lrh_log("state: client %s image %s mpc %s", lrh_st_client, lrh_st_image[0] ? lrh_st_image : "-", lrh_st_mpc);
    int mch = lrh_meters_set(meters);
    if (mch && lrh_verbose) lrh_log("state: meters %s", meters[0] ? meters : "-");
    return ch ? 1 : mch ? 2 : 0;
}

/* ---- the client file and its sync ---- */
static plat_rt_map rt; static char map_client[128];
static double map_t; static int sync_joined;
static char left_client[128]; static uint64_t left_ident;   /* a client file Live told us to leave (it is quitting) */
static const char *rt_status = "idle";
/* A new client file is set up by Live (its mutex and conditions initialised in place) while the Push2 script starts;
 * touching it earlier can freeze Live (its main thread waits forever on its real-time thread). So the
 * sync is joined 5 s after the file appeared. */
static int sync_ready(void) {
    if (sync_joined) return 1;
    if (plat_now() - map_t < 5.0) return 0;
    if (plat_rt_join(&rt)) return 0;
    sync_joined = 1; rt_status = "joined";
    return 1;
}
static void unmap(void) {
    if (!rt.base) return;
    if (sync_joined) plat_rt_leave(&rt);
    plat_rt_unmap(&rt); map_client[0] = 0; sync_joined = 0; rt_status = "idle";
}
/* Live re-creates the client file under the same name when the Push2 script starts again (a Set load, a restart of
 * Live with the same client): a mapping of the old file then never sees a frame. So the file under the name is
 * checked once a second and remapped when it is a new one. */
static int client_replaced(void) {
    static double last;
    if (!rt.base || plat_now() - last < 1.0) return 0;
    last = plat_now();
    uint64_t id;
    return plat_rt_client_ident(lrh_st_client, &id) == 0 && id != rt.ident;
}
static int open_client(void) {
    if (rt.base && !strcmp(map_client, lrh_st_client) && !client_replaced()) return 1;
    unmap();
    if (!lrh_st_client[0]) return 0;
    uint64_t id;
    if (plat_rt_client_ident(lrh_st_client, &id)) return 0;
    if (!strcmp(left_client, lrh_st_client) && id == left_ident) return 0;   /* Live is closing this one */
    if (plat_rt_map_client(lrh_st_client, &rt)) return 0;
    map_t = plat_now(); sync_joined = 0; rt_status = "mapped";
    snprintf(map_client, sizeof map_client, "%s", lrh_st_client);
    if (lrh_verbose) lrh_log("client %s mapped (%zu bytes)", lrh_st_client, rt.len);
    return 1;
}

/* ---- the status for the installer ---- */
static int midi_ok;
static void write_status(long frames_total) {
    char net[1024]; lrh_net_status(net, sizeof net);
    char tmp[1100], body[2048];
    long pads = 0, notes = 0, wfd = 0, wpath = 0, wfail = 0, wasked = 0, wresent = 0, pplug = 0, ppre = 0, pconv = 0, pfail = 0;
    lrh_pads_status(&pads, &notes); lrh_waves_status(&wfd, &wpath, &wfail, &wasked, &wresent);
    lrh_pp_status(&pplug, &ppre, &pconv, &pfail);
    snprintf(body, sizeof body,
             "{\"version\": \"%s\", \"pid\": %d, \"time\": %.0f, \"midi\": %s, \"live_running\": %s, "
             "\"realtime\": \"%s\", \"frames\": %ld, \"pad_packets\": %ld, \"notes\": %ld, "
             "\"waves_from_live\": %ld, \"waves_by_path\": %ld, \"waves_failed\": %ld, \"waves_asked\": %ld, \"waves_resent\": %ld, "
             "\"preset_plugins\": %ld, \"presets\": %ld, \"presets_converted\": %ld, \"presets_failed\": %ld, %s}\n",
             plat_version(), (int)getpid(), plat_now(), midi_ok ? "true" : "false", plat_live_running() ? "true" : "false",
             rt_status, frames_total, pads, notes, wfd, wpath, wfail, wasked, wresent, pplug, ppre, pconv, pfail, net);
    snprintf(tmp, sizeof tmp, "%s.tmp", plat_status_path());
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fputs(body, f);
    if (fclose(f) == 0) rename(tmp, plat_status_path());
}

int main(int argc, char **argv) {
    lrh_verbose = argc > 1 && !strcmp(argv[1], "-v");
    if (argc > 1 && !strcmp(argv[1], "--version")) { printf("%s\n", plat_version()); return 0; }
    plat_log_open();
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    if (plat_net_init()) { lrh_log("no network"); return 1; }
    if (lrh_net_start()) return 1;   /* a port is taken: another helper runs (launchd starts this one again later) */
    midi_ok = lrh_pads_start() == 0;
    lrh_pp_init();
    lrh_log("Live Remote helper %s started.", plat_version());
    double last_sent = 0, last_full = 0, last_state = 0, last_hello = 0, last_status = 0;
    long frames = 0, frames_total = 0, sent = 0, timeouts = 0, meter_pkts = 0; double stat_t = plat_now(), stall_since = 0;
    while (!lrh_quit) {
        double t = plat_now();
        if (lrh_verbose && t - stat_t > 5) {
            lrh_log("%.1f frames/s, %.1f timeouts/s, %.1f sent/s, %.1f meter packets/s", frames / (t - stat_t), timeouts / (t - stat_t),
                    sent / (t - stat_t), meter_pkts / (t - stat_t));
            frames = sent = timeouts = meter_pkts = 0; stat_t = t;
        }
        if (t - last_status > 2.0) { last_status = t; write_status(frames_total); }
        if (t - last_state > 0.25) {   /* the script's state file */
            last_state = t;
            if (lrh_read_state() == 1) lrh_rt_reset();
        }
        if (lrh_st_mpc[0] && t - last_hello > 1.0) {   /* the MPC learns where the pads go, and whether Live runs */
            uint8_t h[3] = {'H', 1, (uint8_t)plat_live_running()}; lrh_net_send_state(h, 3); last_hello = t;
        }
        if (!open_client() || !lrh_st_mpc[0]) { plat_sleep_us(200000); continue; }
        {   /* one round per display frame (60 Hz): the wait does not always block, so the loop paces itself */
            static double last_round;
            double gap = 1.0 / 60 - (plat_now() - last_round);
            if (gap > 0) plat_sleep_us((long)(gap * 1e6));
            last_round = plat_now();
        }
        if (!sync_ready()) { plat_sleep_us(100000); continue; }
        int leave = 0, rendered = plat_rt_wait_frame(&rt, &leave);
        if (leave) {
            snprintf(left_client, sizeof left_client, "%s", map_client); left_ident = rt.ident;
            lrh_log("Live asked the receiver to leave (quitting): left client %s", map_client);
            unmap(); continue;
        }
        if (!rendered) {   /* Live renders only for a waiting receiver */
            timeouts++;
            if (!lrh_st_image[0] && !lrh_meters_count()) { plat_sleep_us(50000); continue; }
            if (!stall_since) stall_since = t;   /* an image is expected but no frame comes: join the sync afresh */
            if (t - stall_since > 3.0) { if (lrh_verbose) lrh_log("no frames for 3 s: rejoining"); unmap(); stall_since = 0; }
            continue;
        }
        stall_since = 0;
        frames++; frames_total++; rt_status = "frames";
        if (lrh_meters_send(rt.base, rt.len)) meter_pkts++;
        if (!lrh_rt_find_image(rt.base, rt.len, lrh_st_image)) continue;
        int full = t - last_full > 1.0;
        if (!full && t - last_sent < 1.0 / 30) continue;
        if (lrh_rt_grab_and_send(rt.base, rt.len, full)) { last_sent = t; sent++; }
        if (full) last_full = t;
    }
    unmap();
    lrh_pads_all_off();
    remove(plat_status_path());
    return 0;
}
