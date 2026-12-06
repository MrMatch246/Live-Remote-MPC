/* lrbt: Bluetooth headphones for Live Remote. Talks to BlueZ (bluetoothd, already running on the MPC) over D-Bus and
 * makes the MPC an A2DP source: it finds, pairs, connects and forgets headphones, and when the chosen headphones are
 * connected it acquires their media transport (an L2CAP socket) and hands the socket to lrlink, which then plays
 * Live's audio there (a2dp.c: SBC in RTP) instead of on the MPC's outputs. Runs beside lrlink (started by lrmpc.sh);
 * lrmpc's Settings drive it over localhost:
 *   commands to 47813:  out <addr> | out -        the output: these headphones, or the MPC's outputs (kept in bt.conf)
 *                       audio 0|1                 Audio from Live is off / on (off: the transport is released, and
 *                                                 AUDIO_OFF_S later the headphones are let go, free for a phone)
 *                       page 0|1                  Settings' Bluetooth page is open (the radio stays on meanwhile)
 *                       scan 0|1                  search for headphones (in bursts, ends by itself: SCAN_*)
 *                       pair <addr>               pair, trust, connect, and make them the output
 *                       confirm <addr> 0|1        the answer to a passkey to compare (BK ... confirm)
 *                       cancel <addr>             stop a pairing
 *                       vol <0..127>              the output's volume
 *                       forget <addr>             remove the pairing (and the output, when it is them)
 *   status to 47811, twice a second and at every change (lrmpc's audio port, beside lrlink's AU lines):
 *     BT <ok> <powered> <discovering> <out addr|-> <state> <delay ms> <bitpool> <pairing addr|-> <volume> <a|s>
 *          volume: the output's, 0..127 (-1 none); a: the headphones apply it (AVRCP), s: lrlink does (software)
 *          ok: BlueZ answers; state: none | off | idle (Audio from Live off) | connecting | retry | connected |
 *          streaming | lost
 *     BD <addr> <flags> <rssi> <name>   a device: P paired, C connected, A audio sink, O the output, S streaming,
 *                                       F found in this search
 *     BK <addr> <passkey> <kind>        a passkey for the screen while pairing: show | confirm | pin
 *     BM <n> <text>                     a message for the user (n counts up; lrmpc shows each n once)
 * With lrlink (abstract unix datagram sockets "lrlink-bt" and "lrbt"): "bt <write mtu> <config hex>" with the socket
 * (SCM_RIGHTS), "bt stop"; lrlink answers "gone <why>" when the socket died, "using" when it plays to it.
 *
 * The MPC app's Bluetooth stays as it was: the adapter's Powered, Pairable, Discoverable and its rfkill block are noted at start
 * (/tmp/lrbt.restore, so a crashed lrbt is restored by "lrbt restore", which lrmpc.sh runs at the end) and put back at
 * exit; pairings live in BlueZ's own store (/var/lib/bluetooth, on /data: kept across reboots), so headphones paired
 * here stay paired. The MPC app keeps Bluetooth off unless its Preferences switch it on (Hardware.BluetoothEnabled).
 * The radio is on only while it is used: an output is chosen, the Bluetooth page is open, or a pairing runs.
 *
 * Log: /tmp/lrbt.log. Built by mpc/build_audio.sh (needs only the MPC's libsystemd.so.0, loaded at run time). */
#define _GNU_SOURCE
#include "sdbus.h"
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "a2dp.h"
#include "btvol.h"

#define BLUEZ "org.bluez"
#define UUID_SRC "0000110a-0000-1000-8000-00805f9b34fb"
#define UUID_SNK "0000110b-0000-1000-8000-00805f9b34fb"
#define EP_PATH "/org/liveremote/a2dp/sbc"
#define AG_PATH "/org/liveremote/agent"
#define CONF "/data/liveremote/bt.conf"
#define RESTORE "/tmp/lrbt.restore"
/* A search is an inquiry in bursts. The BCM4345 shares one 2.4 GHz radio between Wi-Fi and Bluetooth, and an inquiry
 * takes it from Wi-Fi: a continuous one costs Link Audio about a chunk a second and, after a minute or so, the Wi-Fi
 * association itself (missed beacons take the MPC off the network until the search stops). So it runs SCAN_ON_S, rests SCAN_OFF_S (Wi-Fi catches up; found devices stay listed), SCAN_BURSTS times. */
#define SCAN_ON_S 10.24      /* one inquiry (8 x 1.28 s) */
#define SCAN_OFF_S 10.0
#define SCAN_BURSTS 4
#define IDLE_OFF_S 10.0      /* the radio goes back off this long after it was last needed */
#define AUDIO_OFF_S 5.0      /* Audio from Live off this long: the headphones are disconnected */

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static FILE *logf_;
static void lg(const char *fmt, ...) {
    if (!logf_) return;
    va_list ap; va_start(ap, fmt);
    fprintf(logf_, "%.1f ", now_s()); vfprintf(logf_, fmt, ap); fputc('\n', logf_); fflush(logf_);
    va_end(ap);
}

static sd_bus *bus;
static char adapter[64];             /* "/org/bluez/hci0" ("" while BlueZ has none) */
static int ad_powered, ad_discovering, ad_pairable;
static int bluez_ok;                 /* BlueZ answers and our endpoint and agent are registered */
static int orig_ok, orig_powered, orig_pairable, orig_discoverable, orig_blocked;
static double power_try;             /* the last time the radio was switched (at most every 2 s) */

/* the radio's kill switch: the MPC app blocks it (rfkill, soft) while its Bluetooth is off, and BlueZ cannot power a
 * blocked adapter. -1: no switch found */
static char rfk_path[96];
static int rfkill_find(void) {
    for (int i = 0; i < 16 && !rfk_path[0]; i++) {
        char p[96], v[32] = ""; snprintf(p, sizeof p, "/sys/class/rfkill/rfkill%d/type", i);
        FILE *f = fopen(p, "r"); if (!f) continue;
        if (fscanf(f, "%31s", v) == 1 && !strcmp(v, "bluetooth")) snprintf(rfk_path, sizeof rfk_path, "/sys/class/rfkill/rfkill%d/soft", i);
        fclose(f);
    }
    return rfk_path[0] ? 0 : -1;
}
static int rfkill_get(void) {
    if (!rfk_path[0] && rfkill_find() < 0) return -1;
    int v = -1; FILE *f = fopen(rfk_path, "r"); if (f) { if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); }
    return v;
}
static void rfkill_set(int blocked) {
    if (!rfk_path[0] && rfkill_find() < 0) return;
    FILE *f = fopen(rfk_path, "w"); if (f) { fprintf(f, "%d", blocked ? 1 : 0); fclose(f); }
}

/* ---- devices ---- */
#define NDEV 48
static struct dev {
    int used; char path[80], addr[18], name[64], icon[32];
    uint32_t cls; int paired, trusted, connected, sink, rssi, found;
} devs[NDEV];
static struct dev *dev_by_path(const char *p) {
    for (int i = 0; i < NDEV; i++) if (devs[i].used && !strcmp(devs[i].path, p)) return &devs[i];
    return NULL;
}
static struct dev *dev_by_addr(const char *a) {
    for (int i = 0; i < NDEV; i++) if (devs[i].used && !strcasecmp(devs[i].addr, a)) return &devs[i];
    return NULL;
}
static struct dev *dev_add(const char *p) {
    struct dev *d = dev_by_path(p);
    if (d) return d;
    for (int i = 0; i < NDEV; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) return NULL;
    memset(d, 0, sizeof *d); d->used = 1; d->rssi = -999; snprintf(d->path, sizeof d->path, "%s", p);
    const char *u = strstr(p, "/dev_");   /* dev_AA_BB_.. -> AA:BB:.. until Address arrives */
    if (u) { snprintf(d->addr, sizeof d->addr, "%s", u + 5); for (char *c = d->addr; *c; c++) if (*c == '_') *c = ':'; }
    return d;
}
static int dev_audio(const struct dev *d) {   /* worth listing: audio sink by its services, class or icon */
    return d->sink || ((d->cls >> 8) & 0x1F) == 0x04 || !strncmp(d->icon, "audio-", 6);
}

/* ---- media transports (one per connected sink; the output's is streamed) ---- */
#define NTP 4
static struct tp { int used; char path[96], dev[80], state[16]; uint8_t cfg[4]; int delay, has_vol, vol; } tps[NTP];
static struct tp *tp_by_path(const char *p) { for (int i = 0; i < NTP; i++) if (tps[i].used && !strcmp(tps[i].path, p)) return &tps[i]; return NULL; }
static struct tp *tp_by_dev(const char *d) { for (int i = 0; i < NTP; i++) if (tps[i].used && !strcmp(tps[i].dev, d)) return &tps[i]; return NULL; }

/* ---- what is wanted, and where it stands ---- */
static char out_addr[18];            /* the output ("" the MPC's outputs) */
static int audio_on, page_open, scan_want;   /* audio_on: lrmpc says it every second */
static double audio_off_t = -1e9;            /* when Audio from Live went off */
static double scan_t0, need_t = -1e9;   /* scan_t0: when the search started */
static char pair_addr[18]; static sd_bus_slot *pair_slot;
static sd_bus_message *confirm_msg; static char key_addr[18], key_kind[8]; static unsigned key_pass;
static char streaming_tp[96];        /* the transport whose socket lrlink has ("" none) */
static int lrlink_using;             /* lrlink said "using" */
static sd_bus_slot *acq_slot, *conn_slot;
static double next_connect, connect_backoff = 3, next_acquire;
static int lost;                     /* the output's headphones went away while playing (until they come back) */
static int bitpool_cfg;
/* ---- volume, per headphones, 0..127 as AVRCP has it ----
 * Headphones with AVRCP absolute volume (the transport's Volume property) apply it themselves: setting it here and
 * their own buttons stay in step, as with a phone, and the value is pushed to them when they start playing. Others get
 * it in software: lrlink scales the audio before the encoder by (v / 127)^3 (a 60 dB range), ramped per period. */
#define NVOL 16
static struct { char addr[18]; int v; } vols[NVOL];
static double vol_save_t = -1;        /* a change to keep in bt.conf (saved once it has rested 2 s) */
static int vol_known(const char *addr) { for (int i = 0; i < NVOL; i++) if (vols[i].addr[0] && !strcasecmp(vols[i].addr, addr)) return 1; return 0; }
static int vol_get(const char *addr) { for (int i = 0; i < NVOL; i++) if (vols[i].addr[0] && !strcasecmp(vols[i].addr, addr)) return vols[i].v; return 80; }
static void vol_put(const char *addr, int v) {
    int k = -1;
    for (int i = 0; i < NVOL; i++) if (vols[i].addr[0] && !strcasecmp(vols[i].addr, addr)) k = i;
    for (int i = 0; i < NVOL && k < 0; i++) if (!vols[i].addr[0]) k = i;
    if (k < 0) k = 0;
    snprintf(vols[k].addr, sizeof vols[k].addr, "%s", addr); vols[k].v = v;
}
static int msg_n; static char msg_text[120];
static int dirty;

static void message(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(msg_text, sizeof msg_text, fmt, ap); va_end(ap);
    msg_n++; dirty = 1; lg("message: %s", msg_text);
}

static void conf_save(void) {   /* bt.conf: "output <addr>|-", then "volume <addr> <0..127>" per headphones */
    FILE *f = fopen(CONF, "w");
    if (!f) return;
    fprintf(f, "output %s\n", out_addr[0] ? out_addr : "-");
    for (int i = 0; i < NVOL; i++) if (vols[i].addr[0]) fprintf(f, "volume %s %d\n", vols[i].addr, vols[i].v);
    fclose(f);
}
static void conf_load(void) {
    FILE *f = fopen(CONF, "r"); char l[96], k[16], v[32]; int n;
    if (!f) return;
    while (fgets(l, sizeof l, f)) {
        if (sscanf(l, "%15s %31s %d", k, v, &n) == 3 && !strcmp(k, "volume")) vol_put(v, n < 0 ? 0 : n > 127 ? 127 : n);
        else if (sscanf(l, "%15s %31s", k, v) == 2 && !strcmp(k, "output")) snprintf(out_addr, sizeof out_addr, "%s", strcmp(v, "-") ? v : "");
    }
    fclose(f);
}

/* ---- D-Bus helpers ---- */
static int set_prop_b(const char *path, const char *iface, const char *name, int v) {
    sd_bus_error e = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "Set", &e, NULL, "ssv", iface, name, "b", v);
    if (r < 0) lg("set %s %s.%s=%d: %s", path, iface, name, v, e.message ? e.message : strerror(-r));
    sd_bus_error_free(&e);
    return r;
}
static int call_simple(const char *path, const char *iface, const char *member) {
    sd_bus_error e = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, BLUEZ, path, iface, member, &e, NULL, "");
    if (r < 0) lg("%s.%s %s: %s", iface, member, path, e.message ? e.message : strerror(-r));
    sd_bus_error_free(&e);
    return r;
}

/* reads one property's variant (the message is at the 'v') */
static void read_variant(sd_bus_message *m, const char *key, struct dev *d, struct tp *t, int is_adapter) {
    char type; const char *contents;
    if (sd_bus_message_peek_type(m, &type, &contents) <= 0 || type != 'v') { sd_bus_message_skip(m, "v"); return; }
    if (sd_bus_message_enter_container(m, 'v', contents) < 0) return;
    if (!strcmp(contents, "s") || !strcmp(contents, "o")) {
        const char *s = NULL; sd_bus_message_read(m, contents, &s); if (!s) s = "";
        if (d && !strcmp(key, "Address")) snprintf(d->addr, sizeof d->addr, "%s", s);
        else if (d && !strcmp(key, "Alias")) snprintf(d->name, sizeof d->name, "%s", s);
        else if (d && !strcmp(key, "Icon")) snprintf(d->icon, sizeof d->icon, "%s", s);
        else if (t && !strcmp(key, "State")) snprintf(t->state, sizeof t->state, "%s", s);
        else if (t && !strcmp(key, "Device")) snprintf(t->dev, sizeof t->dev, "%s", s);
    } else if (!strcmp(contents, "b")) {
        int b = 0; sd_bus_message_read(m, "b", &b);
        if (d && !strcmp(key, "Paired")) d->paired = b;
        else if (d && !strcmp(key, "Trusted")) d->trusted = b;
        else if (d && !strcmp(key, "Connected")) d->connected = b;
        else if (is_adapter && !strcmp(key, "Powered")) ad_powered = b;
        else if (is_adapter && !strcmp(key, "Discovering")) ad_discovering = b;
        else if (is_adapter && !strcmp(key, "Pairable")) ad_pairable = b;
    } else if (!strcmp(contents, "u")) {
        uint32_t u = 0; sd_bus_message_read(m, "u", &u);
        if (d && !strcmp(key, "Class")) d->cls = u;
    } else if (!strcmp(contents, "n")) {
        int16_t n = 0; sd_bus_message_read(m, "n", &n);
        if (d && !strcmp(key, "RSSI")) d->rssi = n;
    } else if (!strcmp(contents, "q")) {
        uint16_t q = 0; sd_bus_message_read(m, "q", &q);
        if (t && !strcmp(key, "Delay")) t->delay = q;
        else if (t && !strcmp(key, "Volume")) { t->has_vol = 1; t->vol = q > 127 ? 127 : q; }
    } else if (!strcmp(contents, "as")) {
        if (sd_bus_message_enter_container(m, 'a', "s") >= 0) {
            const char *s; int sink = 0;
            while (sd_bus_message_read(m, "s", &s) > 0) if (!strcasecmp(s, UUID_SNK)) sink = 1;
            sd_bus_message_exit_container(m);
            if (d && !strcmp(key, "UUIDs")) d->sink = sink;
        }
    } else if (!strcmp(contents, "ay")) {
        const void *p; size_t n;
        if (sd_bus_message_read_array(m, 'y', &p, &n) >= 0 && t && !strcmp(key, "Configuration") && n == 4) memcpy(t->cfg, p, 4);
    } else sd_bus_message_skip(m, contents);
    sd_bus_message_exit_container(m);
}
/* a{sv} at the message's position */
static void read_props(sd_bus_message *m, struct dev *d, struct tp *t, int is_adapter) {
    if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = NULL;
        sd_bus_message_read(m, "s", &key);
        if (key && d && !strcmp(key, "RSSI") && !d->found) { d->found = 1; }
        read_variant(m, key ? key : "", d, t, is_adapter);
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    dirty = 1;
}
/* a{sa{sv}}: an object's interfaces */
static void read_ifaces(sd_bus_message *m, const char *path) {
    if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0) return;
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
        const char *iface = NULL;
        sd_bus_message_read(m, "s", &iface);
        if (iface && !strcmp(iface, "org.bluez.Adapter1")) {
            if (!adapter[0]) snprintf(adapter, sizeof adapter, "%s", path);
            if (!strcmp(adapter, path)) read_props(m, NULL, NULL, 1); else sd_bus_message_skip(m, "a{sv}");
        } else if (iface && !strcmp(iface, "org.bluez.Device1")) {
            struct dev *d = dev_add(path);
            if (d) read_props(m, d, NULL, 0); else sd_bus_message_skip(m, "a{sv}");
        } else if (iface && !strcmp(iface, "org.bluez.MediaTransport1")) {
            struct tp *t = tp_by_path(path);
            if (!t) for (int i = 0; i < NTP; i++) if (!tps[i].used) { t = &tps[i]; memset(t, 0, sizeof *t); t->used = 1; snprintf(t->path, sizeof t->path, "%s", path); break; }
            if (t) read_props(m, NULL, t, 0); else sd_bus_message_skip(m, "a{sv}");
        } else sd_bus_message_skip(m, "a{sv}");
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
}

/* ---- lrlink ---- */
static int lsock = -1;
static void lrlink_send(const char *text, int fd) {
    struct sockaddr_un to; memset(&to, 0, sizeof to); to.sun_family = AF_UNIX;
    const char *name = "lrlink-bt"; memcpy(to.sun_path + 1, name, strlen(name));
    struct iovec io = {(void *)text, strlen(text)};
    char cbuf[CMSG_SPACE(sizeof(int))]; memset(cbuf, 0, sizeof cbuf);
    struct msghdr mh; memset(&mh, 0, sizeof mh);
    mh.msg_name = &to; mh.msg_namelen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(name));
    mh.msg_iov = &io; mh.msg_iovlen = 1;
    if (fd >= 0) {
        mh.msg_control = cbuf; mh.msg_controllen = sizeof cbuf;
        struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof fd);
    }
    if (sendmsg(lsock, &mh, MSG_DONTWAIT) < 0) lg("to lrlink \"%s\": %s", text, strerror(errno));
}
static void stream_stop(const char *why) {   /* lrlink lets go of the socket, the transport is released */
    if (!streaming_tp[0]) return;
    lg("stream stop (%s)", why);
    lrlink_send("bt stop", -1);
    if (tp_by_path(streaming_tp)) call_simple(streaming_tp, "org.bluez.MediaTransport1", "Release");
    streaming_tp[0] = 0; lrlink_using = 0; dirty = 1;
}

/* the output's volume to where it acts: the headphones (AVRCP) or lrlink's gain */
static void vol_apply(struct tp *t) {
    if (!out_addr[0]) return;
    if (t && t->has_vol && !vol_known(out_addr)) { vol_put(out_addr, t->vol); vol_save_t = now_s(); }   /* new: theirs */
    int v = vol_get(out_addr);
    if (t && t->has_vol) {
        if (t->vol != v) {
            sd_bus_error e = SD_BUS_ERROR_NULL;
            if (sd_bus_call_method(bus, BLUEZ, t->path, "org.freedesktop.DBus.Properties", "Set", &e, NULL, "ssv",
                                   "org.bluez.MediaTransport1", "Volume", "q", v) < 0) lg("set Volume %d: %s", v, e.message ? e.message : "?");
            else t->vol = v;
            sd_bus_error_free(&e);
        }
        lrlink_send("bt gain 1", -1);
    } else {
        double g = btvol_gain(v);
        char c[48]; snprintf(c, sizeof c, "bt gain %.6f", g); lrlink_send(c, -1);
    }
}
static int on_acquired(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    acq_slot = sd_bus_slot_unref(acq_slot);
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (err) { lg("Acquire: %s", err->message ? err->message : err->name); next_acquire = now_s() + 2; return 1; }
    int fd = -1; uint16_t rmtu = 0, wmtu = 0;
    if (sd_bus_message_read(m, "hqq", &fd, &rmtu, &wmtu) < 0 || fd < 0) { next_acquire = now_s() + 2; return 1; }
    int own = fcntl(fd, F_DUPFD_CLOEXEC, 3);   /* the message owns fd */
    struct tp *t = NULL;
    for (int i = 0; i < NTP; i++) if (tps[i].used && !strcmp(tps[i].path, streaming_tp)) t = &tps[i];
    if (!t || own < 0) { if (own >= 0) close(own); return 1; }
    char cmd[64]; snprintf(cmd, sizeof cmd, "bt %u %02x%02x%02x%02x", wmtu, t->cfg[0], t->cfg[1], t->cfg[2], t->cfg[3]);
    lg("acquired %s: fd mtu %u/%u config %02x%02x%02x%02x delay %.1f ms", t->path, rmtu, wmtu, t->cfg[0], t->cfg[1], t->cfg[2], t->cfg[3], t->delay / 10.0);
    lrlink_send(cmd, own);
    close(own);
    bitpool_cfg = t->cfg[3];
    vol_apply(t);   /* the volume kept for them, pushed as a phone does */
    dirty = 1;
    return 1;
}
static void acquire(struct tp *t) {
    if (acq_slot) return;
    snprintf(streaming_tp, sizeof streaming_tp, "%s", t->path);
    lrlink_using = 0;
    const char *method = !strcmp(t->state, "pending") ? "TryAcquire" : "Acquire";
    lg("%s %s (state %s)", method, t->path, t->state);
    if (sd_bus_call_method_async(bus, &acq_slot, BLUEZ, t->path, "org.bluez.MediaTransport1", method, on_acquired, NULL, "") < 0) {
        streaming_tp[0] = 0; next_acquire = now_s() + 2;
    }
}

static int on_connected(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    conn_slot = sd_bus_slot_unref(conn_slot);
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (err) {
        lg("connect: %s", err->message ? err->message : err->name);
        next_connect = now_s() + connect_backoff;
        connect_backoff = connect_backoff * 2 > 30 ? 30 : connect_backoff * 2;
    } else { lg("connected"); connect_backoff = 3; }
    dirty = 1;
    return 1;
}

static int on_paired(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    pair_slot = sd_bus_slot_unref(pair_slot);
    const sd_bus_error *err = sd_bus_message_get_error(m);
    struct dev *d = dev_by_addr(pair_addr);
    const char *name = d && d->name[0] ? d->name : pair_addr;
    if (err && !(err->name && strstr(err->name, "AlreadyExists"))) {
        lg("pair %s: %s %s", pair_addr, err->name, err->message ? err->message : "");
        if (err->name && strstr(err->name, "AuthenticationCanceled")) message("Pairing with %s cancelled", name);
        else if (err->name && (strstr(err->name, "ConnectionAttemptFailed") || strstr(err->name, "AuthenticationTimeout") || strstr(err->name, "Timeout")))
            message("%s did not answer: put it into pairing mode", name);
        else message("Pairing with %s failed", name);
    } else {
        lg("paired %s", pair_addr);
        if (d) set_prop_b(d->path, "org.bluez.Device1", "Trusted", 1);
        snprintf(out_addr, sizeof out_addr, "%s", pair_addr); conf_save();
        next_connect = 0; connect_backoff = 3; lost = 0;
        message("Paired with %s", name);
    }
    pair_addr[0] = 0; key_addr[0] = 0;
    if (confirm_msg) confirm_msg = sd_bus_message_unref(confirm_msg);
    if (!orig_pairable) set_prop_b(adapter, "org.bluez.Adapter1", "Pairable", 0);
    dirty = 1;
    return 1;
}

/* ---- the endpoint (BlueZ calls it) ---- */
static int endpoint(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *mb = sd_bus_message_get_member(m);
    if (!mb || !sd_bus_message_is_method_call(m, "org.bluez.MediaEndpoint1", NULL)) return 0;
    if (!strcmp(mb, "SelectConfiguration")) {
        const void *caps; size_t n; uint8_t cfg[4];
        if (sd_bus_message_read_array(m, 'y', &caps, &n) < 0 || a2dp_select(caps, (int)n, cfg) < 0)
            return sd_bus_reply_method_errorf(m, "org.bluez.Error.InvalidArguments", "no usable SBC configuration");
        lg("select configuration -> %02x%02x%02x%02x", cfg[0], cfg[1], cfg[2], cfg[3]);
        sd_bus_message *r = NULL;
        sd_bus_message_new_method_return(m, &r);
        sd_bus_message_append_array(r, 'y', cfg, 4);
        sd_bus_send(bus, r, NULL); sd_bus_message_unref(r);
        return 1;
    }
    if (!strcmp(mb, "SetConfiguration")) {
        const char *path = NULL;
        sd_bus_message_read(m, "o", &path);
        struct tp *t = path ? tp_by_path(path) : NULL;
        if (path && !t) for (int i = 0; i < NTP; i++) if (!tps[i].used) { t = &tps[i]; memset(t, 0, sizeof *t); t->used = 1; snprintf(t->path, sizeof t->path, "%s", path); break; }
        if (t) read_props(m, NULL, t, 0);
        lg("set configuration %s dev %s %02x%02x%02x%02x", path ? path : "?", t ? t->dev : "?", t ? t->cfg[0] : 0, t ? t->cfg[1] : 0, t ? t->cfg[2] : 0, t ? t->cfg[3] : 0);
        next_acquire = 0; dirty = 1;
        return sd_bus_reply_method_return(m, "");
    }
    if (!strcmp(mb, "ClearConfiguration")) {
        const char *path = NULL; sd_bus_message_read(m, "o", &path);
        if (path && !strcmp(path, streaming_tp)) { lrlink_send("bt stop", -1); streaming_tp[0] = 0; lrlink_using = 0; }
        struct tp *t = path ? tp_by_path(path) : NULL; if (t) t->used = 0;
        lg("clear configuration %s", path ? path : "?");
        dirty = 1;
        return sd_bus_reply_method_return(m, "");
    }
    if (!strcmp(mb, "Release")) { lg("endpoint released by BlueZ"); bluez_ok = 0; return sd_bus_reply_method_return(m, ""); }
    return 0;
}

/* ---- the agent: pairing questions ---- */
static int agent(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *mb = sd_bus_message_get_member(m);
    if (!mb || !sd_bus_message_is_method_call(m, "org.bluez.Agent1", NULL)) return 0;
    const char *path = NULL;
    struct dev *d = NULL;
    if (strcmp(mb, "Release") && strcmp(mb, "Cancel")) { sd_bus_message_read(m, "o", &path); if (path) d = dev_by_path(path); }
    int ours = d && pair_addr[0] && !strcasecmp(d->addr, pair_addr);   /* the pairing the user started here */
    lg("agent %s %s%s", mb, path ? path : "", ours ? " (ours)" : "");
    if (!strcmp(mb, "RequestPinCode")) {   /* legacy pairing (Bluetooth 2.0 headphones): their fixed PIN is 0000 */
        if (!ours) return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "not pairing");
        snprintf(key_addr, sizeof key_addr, "%s", d->addr); snprintf(key_kind, sizeof key_kind, "pin"); key_pass = 0; dirty = 1;
        return sd_bus_reply_method_return(m, "s", "0000");
    }
    if (!strcmp(mb, "DisplayPinCode")) {
        const char *pin = NULL; sd_bus_message_read(m, "s", &pin);
        if (d) { snprintf(key_addr, sizeof key_addr, "%s", d->addr); snprintf(key_kind, sizeof key_kind, "show"); key_pass = pin ? (unsigned)atoi(pin) : 0; dirty = 1; }
        return sd_bus_reply_method_return(m, "");
    }
    if (!strcmp(mb, "DisplayPasskey")) {
        uint32_t pk = 0; uint16_t entered = 0; sd_bus_message_read(m, "uq", &pk, &entered);
        if (d) { snprintf(key_addr, sizeof key_addr, "%s", d->addr); snprintf(key_kind, sizeof key_kind, "show"); key_pass = pk; dirty = 1; }
        return sd_bus_reply_method_return(m, "");
    }
    if (!strcmp(mb, "RequestConfirmation")) {   /* numeric comparison: the user compares and answers on the MPC */
        uint32_t pk = 0; sd_bus_message_read(m, "u", &pk);
        if (!ours) return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "not pairing");
        if (confirm_msg) sd_bus_message_unref(confirm_msg);
        confirm_msg = sd_bus_message_ref(m);
        snprintf(key_addr, sizeof key_addr, "%s", d->addr); snprintf(key_kind, sizeof key_kind, "confirm"); key_pass = pk; dirty = 1;
        return 1;
    }
    if (!strcmp(mb, "RequestAuthorization"))   /* just-works pairing the device started: only while we pair with it */
        return ours ? sd_bus_reply_method_return(m, "") : sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "not pairing");
    if (!strcmp(mb, "AuthorizeService")) {
        const char *uuid = NULL; sd_bus_message_read(m, "s", &uuid);
        int ok = d && (d->paired || ours);
        return ok ? sd_bus_reply_method_return(m, "") : sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "not paired");
    }
    if (!strcmp(mb, "RequestPasskey")) return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "no keyboard");
    if (!strcmp(mb, "Cancel")) {
        if (confirm_msg) confirm_msg = sd_bus_message_unref(confirm_msg);
        key_addr[0] = 0; dirty = 1;
        return sd_bus_reply_method_return(m, "");
    }
    if (!strcmp(mb, "Release")) return sd_bus_reply_method_return(m, "");
    return 0;
}

/* ---- signals ---- */
static int on_props_changed(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *path = sd_bus_message_get_path(m), *iface = NULL;
    if (!path || sd_bus_message_read(m, "s", &iface) < 0 || !iface) return 0;
    if (!strcmp(iface, "org.bluez.Device1")) {
        struct dev *d = dev_add(path);
        int was = d ? d->connected : 0;
        if (d) read_props(m, d, NULL, 0);
        if (d && was != d->connected) {
            lg("%s %s", d->addr, d->connected ? "connected" : "disconnected");
            if (!strcasecmp(d->addr, out_addr)) {
                /* (lrmpc says it: it sees where the audio is, lrlink's side included) */
                if (!d->connected && streaming_tp[0]) lost = 1;
                if (d->connected) { connect_backoff = 3; lost = 0; }
                if (!d->connected) next_connect = now_s() + 2;
            }
        }
    } else if (!strcmp(iface, "org.bluez.Adapter1") && adapter[0] && !strcmp(path, adapter)) read_props(m, NULL, NULL, 1);
    else if (!strcmp(iface, "org.bluez.MediaTransport1")) {
        struct tp *t = tp_by_path(path);
        int had = t ? t->vol : -1, had_vol = t ? t->has_vol : 0;
        if (t) { read_props(m, NULL, t, 0); lg("transport %s state %s delay %.1f ms volume %d", path, t->state, t->delay / 10.0, t->has_vol ? t->vol : -1); }
        struct dev *o = out_addr[0] ? dev_by_addr(out_addr) : NULL;
        if (t && t->has_vol && o && !strcmp(t->dev, o->path)) {
            if (!had_vol) vol_apply(t);   /* AVRCP came up (after A2DP): from now on they apply the volume */
            else if (t->vol != had) {     /* their own buttons: kept for them */
                vol_put(out_addr, t->vol); vol_save_t = now_s();
            }
            dirty = 1;
        }
    }
    return 0;
}
static int on_added(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *path = NULL;
    if (sd_bus_message_read(m, "o", &path) < 0 || !path) return 0;
    read_ifaces(m, path);
    return 0;
}
static int on_removed(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *path = NULL;
    if (sd_bus_message_read(m, "o", &path) < 0 || !path) return 0;
    if (sd_bus_message_enter_container(m, 'a', "s") < 0) return 0;
    const char *iface;
    while (sd_bus_message_read(m, "s", &iface) > 0) {
        if (!strcmp(iface, "org.bluez.Device1")) { struct dev *d = dev_by_path(path); if (d) d->used = 0; }
        else if (!strcmp(iface, "org.bluez.MediaTransport1")) {
            struct tp *t = tp_by_path(path); if (t) t->used = 0;
            if (!strcmp(path, streaming_tp)) { lrlink_send("bt stop", -1); streaming_tp[0] = 0; lrlink_using = 0; }
        } else if (!strcmp(iface, "org.bluez.Adapter1") && !strcmp(path, adapter)) { adapter[0] = 0; bluez_ok = 0; }
    }
    sd_bus_message_exit_container(m);
    dirty = 1;
    return 0;
}

static void restore_adapter(void);
/* BlueZ (re)appears: find the adapter, note what the MPC app left, register the endpoint and agent */
static int bluez_init(void) {
    memset(devs, 0, sizeof devs); memset(tps, 0, sizeof tps); adapter[0] = 0;
    sd_bus_error e = SD_BUS_ERROR_NULL; sd_bus_message *r = NULL;
    if (sd_bus_call_method(bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", &e, &r, "") < 0) {
        lg("GetManagedObjects: %s", e.message ? e.message : "?"); sd_bus_error_free(&e); return -1;
    }
    if (sd_bus_message_enter_container(r, 'a', "{oa{sa{sv}}}") >= 0) {
        while (sd_bus_message_enter_container(r, 'e', "oa{sa{sv}}") > 0) {
            const char *path = NULL; sd_bus_message_read(r, "o", &path);
            read_ifaces(r, path ? path : "");
            sd_bus_message_exit_container(r);
        }
        sd_bus_message_exit_container(r);
    }
    sd_bus_message_unref(r);
    for (int i = 0; i < NDEV; i++) devs[i].found = 0;
    if (!adapter[0]) { lg("no adapter"); return -1; }
    /* what the MPC app left: noted once per run of Live Remote (a restarted lrbt finds the file) */
    FILE *f = fopen(RESTORE, "r");
    if (f) { orig_ok = fscanf(f, "%d %d %d %d", &orig_powered, &orig_pairable, &orig_discoverable, &orig_blocked) == 4; fclose(f); }
    if (!orig_ok) {
        sd_bus_message *p = NULL; int disc = 0;
        if (sd_bus_call_method(bus, BLUEZ, adapter, "org.freedesktop.DBus.Properties", "Get", &e, &p, "ss", "org.bluez.Adapter1", "Discoverable") >= 0) {
            sd_bus_message_read(p, "v", "b", &disc); sd_bus_message_unref(p);
        }
        sd_bus_error_free(&e);
        orig_powered = ad_powered; orig_pairable = ad_pairable; orig_discoverable = disc; orig_blocked = rfkill_get() == 1; orig_ok = 1;
        f = fopen(RESTORE, "w"); if (f) { fprintf(f, "%d %d %d %d\n", orig_powered, orig_pairable, orig_discoverable, orig_blocked); fclose(f); }
    }
    lg("adapter %s powered %d pairable %d (the MPC app's: powered %d pairable %d discoverable %d blocked %d)", adapter, ad_powered, ad_pairable,
       orig_powered, orig_pairable, orig_discoverable, orig_blocked);
    /* the endpoint: an A2DP source of SBC, with delay reporting (the headphones say how late they play) */
    sd_bus_message *m = NULL;
    sd_bus_message_new_method_call(bus, &m, BLUEZ, adapter, "org.bluez.Media1", "RegisterEndpoint");
    sd_bus_message_append(m, "o", EP_PATH);
    sd_bus_message_open_container(m, 'a', "{sv}");
    sd_bus_message_append(m, "{sv}", "UUID", "s", UUID_SRC);
    sd_bus_message_append(m, "{sv}", "Codec", "y", 0);
    sd_bus_message_open_container(m, 'e', "sv"); sd_bus_message_append(m, "s", "Capabilities");
    sd_bus_message_open_container(m, 'v', "ay"); sd_bus_message_append_array(m, 'y', a2dp_caps, 4); sd_bus_message_close_container(m);
    sd_bus_message_close_container(m);
    sd_bus_message_append(m, "{sv}", "DelayReporting", "b", 1);
    sd_bus_message_close_container(m);
    int rr = sd_bus_call(bus, m, 0, &e, NULL);
    sd_bus_message_unref(m);
    if (rr < 0) { lg("RegisterEndpoint: %s", e.message ? e.message : "?"); sd_bus_error_free(&e); return -1; }
    /* the agent: a display and yes/no (passkeys shown on the MPC's screen, compared there) */
    if (sd_bus_call_method(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", &e, NULL, "os", AG_PATH, "DisplayYesNo") < 0)
        lg("RegisterAgent: %s", e.message ? e.message : "?");
    else if (sd_bus_call_method(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", &e, NULL, "o", AG_PATH) < 0)
        lg("RequestDefaultAgent: %s", e.message ? e.message : "?");
    sd_bus_error_free(&e);
    bluez_ok = 1; dirty = 1;
    lg("ready");
    return 0;
}

static int on_owner(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *name = NULL, *old = NULL, *nw = NULL;
    if (sd_bus_message_read(m, "sss", &name, &old, &nw) < 0 || !name || strcmp(name, BLUEZ)) return 0;
    lg("org.bluez owner: \"%s\" -> \"%s\"", old ? old : "", nw ? nw : "");
    if (streaming_tp[0]) { lrlink_send("bt stop", -1); streaming_tp[0] = 0; }
    bluez_ok = 0; adapter[0] = 0; dirty = 1;
    if (nw && *nw) { usleep(300000); bluez_init(); }
    return 0;
}

/* ---- the state machine, every 100 ms ---- */
static int radio_needed(void) { return (out_addr[0] && audio_on) || page_open || scan_want || pair_addr[0]; }
static void tick(double t) {
    if (vol_save_t > 0 && t - vol_save_t > 2) { conf_save(); vol_save_t = -1; }
    if (!bluez_ok || !adapter[0]) return;
    if (radio_needed()) need_t = t;
    int want_power = t - need_t < IDLE_OFF_S || orig_powered;
    if (want_power != ad_powered && t - power_try >= 2) {
        power_try = t;
        if (want_power) {
            if (rfkill_get() == 1) { lg("radio unblocked"); rfkill_set(0); usleep(200000); }
            lg("radio on"); set_prop_b(adapter, "org.bluez.Adapter1", "Powered", 1);
        } else {
            lg("radio off (not needed)"); set_prop_b(adapter, "org.bluez.Adapter1", "Powered", 0);
            if (orig_blocked) rfkill_set(1);
        }
    }
    if (!ad_powered) return;
    /* the search */
    double into = t - scan_t0, cyc = SCAN_ON_S + SCAN_OFF_S;
    if (scan_want && into > SCAN_BURSTS * cyc - SCAN_OFF_S) { scan_want = 0; dirty = 1; }
    int want_scan = scan_want && !pair_addr[0] && fmod(into, cyc) < SCAN_ON_S;
    if (want_scan && !ad_discovering) {
        sd_bus_error e = SD_BUS_ERROR_NULL; sd_bus_message *m = NULL;
        sd_bus_message_new_method_call(bus, &m, BLUEZ, adapter, "org.bluez.Adapter1", "SetDiscoveryFilter");
        sd_bus_message_open_container(m, 'a', "{sv}");
        sd_bus_message_append(m, "{sv}", "Transport", "s", "bredr");
        sd_bus_message_close_container(m);
        sd_bus_call(bus, m, 0, &e, NULL); sd_bus_message_unref(m); sd_bus_error_free(&e);
        if (call_simple(adapter, "org.bluez.Adapter1", "StartDiscovery") >= 0) { ad_discovering = 1; lg("search on"); }
        else scan_want = 0;
    } else if (!want_scan && ad_discovering) { call_simple(adapter, "org.bluez.Adapter1", "StopDiscovery"); ad_discovering = 0; lg("search off"); }
    /* the confirmation the user did not answer */
    /* the output */
    struct dev *o = out_addr[0] ? dev_by_addr(out_addr) : NULL;
    if (streaming_tp[0]) {   /* streaming something that is no longer wanted */
        struct tp *st = tp_by_path(streaming_tp);
        if (!st || !o || strcmp(st->dev, o->path) || !audio_on) stream_stop(!audio_on ? "audio off" : "output changed");
    }
    for (int i = 0; i < NDEV; i++) {   /* other headphones we connected: let go */
        struct dev *d = &devs[i];
        if (d->used && d->connected && d != o && d->sink && d->paired && !pair_addr[0] && tp_by_dev(d->path)) {
            lg("disconnect %s (not the output)", d->addr);
            call_simple(d->path, "org.bluez.Device1", "Disconnect");
            d->connected = 0;
        }
    }
    if (!o || pair_addr[0]) return;
    if (!audio_on) {   /* nothing to play: the headphones are let go a little later (free for a phone meanwhile) */
        if (o->connected && t - audio_off_t > AUDIO_OFF_S && !conn_slot) {
            lg("disconnect %s (Audio from Live off)", o->addr);
            call_simple(o->path, "org.bluez.Device1", "Disconnect");
            o->connected = 0;
        }
        return;
    }
    if (!o->connected) {
        if (!conn_slot && t >= next_connect) {
            lg("connect %s (backoff %.0f s)", o->addr, connect_backoff);
            next_connect = t + 1e9;   /* until the answer (on_connected) */
            if (sd_bus_call_method_async(bus, &conn_slot, BLUEZ, o->path, "org.bluez.Device1", "ConnectProfile", on_connected, NULL, "s", UUID_SNK) < 0)
                next_connect = t + connect_backoff;
        }
        return;
    }
    struct tp *tp = tp_by_dev(o->path);
    if (tp && audio_on && !streaming_tp[0] && t >= next_acquire) acquire(tp);
}

static void restore_adapter(void) {
    if (!orig_ok || !adapter[0]) return;
    sd_bus_error e = SD_BUS_ERROR_NULL;
    if (ad_discovering) call_simple(adapter, "org.bluez.Adapter1", "StopDiscovery");
    set_prop_b(adapter, "org.bluez.Adapter1", "Pairable", orig_pairable);
    if (ad_powered) set_prop_b(adapter, "org.bluez.Adapter1", "Discoverable", orig_discoverable);   /* (needs the radio on) */
    set_prop_b(adapter, "org.bluez.Adapter1", "Powered", orig_powered);
    if (orig_blocked) rfkill_set(1);
    sd_bus_error_free(&e);
    unlink(RESTORE);
    lg("adapter restored: powered %d pairable %d discoverable %d blocked %d", orig_powered, orig_pairable, orig_discoverable, orig_blocked);
}

static volatile sig_atomic_t quit;
static void on_sig(int s) { (void)s; quit = 1; }

static void shutdown_bt(void) {
    if (vol_save_t > 0) conf_save();
    stream_stop("exit");
    if (bluez_ok) {
        for (int i = 0; i < NDEV; i++)   /* headphones connected for Live Remote: disconnected cleanly */
            if (devs[i].used && devs[i].connected && devs[i].sink) call_simple(devs[i].path, "org.bluez.Device1", "Disconnect");
        sd_bus_error e = SD_BUS_ERROR_NULL;
        sd_bus_call_method(bus, BLUEZ, adapter, "org.bluez.Media1", "UnregisterEndpoint", &e, NULL, "o", EP_PATH); sd_bus_error_free(&e);
        sd_bus_call_method(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent", &e, NULL, "o", AG_PATH); sd_bus_error_free(&e);
    }
    restore_adapter();
}

/* ---- status to lrmpc ---- */
static int st_sock = -1;
static const char *out_state(void) {
    if (!out_addr[0]) return "none";
    if (!audio_on) return "idle";
    if (!bluez_ok || !ad_powered) return "off";
    struct dev *o = dev_by_addr(out_addr);
    if (!o || !o->connected) return !audio_on ? "idle" : lost ? "lost" : conn_slot ? "connecting" : "retry";
    if (streaming_tp[0] && lrlink_using) return "streaming";
    return "connected";
}
static void send_status(void) {
    char s[8192]; int k = 0;
    struct tp *stp = streaming_tp[0] ? tp_by_path(streaming_tp) : NULL;
    struct dev *od = out_addr[0] ? dev_by_addr(out_addr) : NULL;
    struct tp *otp = od ? tp_by_dev(od->path) : NULL;
    k += snprintf(s + k, sizeof s - k, "BT %d %d %d %s %s %d %d %s %d %c\n", bluez_ok, ad_powered, ad_discovering || scan_want,
                  out_addr[0] ? out_addr : "-", out_state(), stp ? stp->delay / 10 : -1, stp ? stp->cfg[3] : 0, pair_addr[0] ? pair_addr : "-",
                  out_addr[0] ? vol_get(out_addr) : -1, otp && otp->has_vol ? 'a' : 's');
    for (int i = 0; i < NDEV && k < (int)sizeof s - 160; i++) {
        struct dev *d = &devs[i];
        if (!d->used || !(d->paired || (d->found && dev_audio(d)))) continue;
        char fl[8]; int n = 0;
        if (d->paired) fl[n++] = 'P';
        if (d->connected) fl[n++] = 'C';
        if (dev_audio(d)) fl[n++] = 'A';
        if (!strcasecmp(d->addr, out_addr)) fl[n++] = 'O';
        if (stp && !strcmp(stp->dev, d->path) && lrlink_using) fl[n++] = 'S';
        if (d->found) fl[n++] = 'F';
        if (!n) fl[n++] = '-';
        fl[n] = 0;
        char nm[64]; snprintf(nm, sizeof nm, "%s", d->name[0] ? d->name : d->addr);
        for (char *c = nm; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        k += snprintf(s + k, sizeof s - k, "BD %s %s %d %s\n", d->addr, fl, d->rssi, nm);
    }
    if (key_addr[0]) k += snprintf(s + k, sizeof s - k, "BK %s %06u %s\n", key_addr, key_pass, key_kind);
    if (msg_n) k += snprintf(s + k, sizeof s - k, "BM %d %s\n", msg_n, msg_text);
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(47811); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(st_sock, s, (size_t)k, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
    static char last[8192];
    if (strcmp(last, s)) { memcpy(last, s, (size_t)k + 1); lg("status\n%s", s); }
}

static void command(char *c) {
    lg("command: %s", c);
    if (!strncmp(c, "out ", 4)) {
        const char *a = c + 4;
        if (!strcmp(a, "-")) { if (out_addr[0]) { out_addr[0] = 0; conf_save(); } }
        else if (strcasecmp(a, out_addr)) { snprintf(out_addr, sizeof out_addr, "%s", a); conf_save(); next_connect = 0; connect_backoff = 3; }
        lost = 0;
    } else if (!strncmp(c, "audio ", 6)) {
        int on = atoi(c + 6) != 0;
        if (on != audio_on) { audio_on = on; if (!on) audio_off_t = now_s(); else { next_connect = 0; connect_backoff = 3; } }
    }
    else if (!strncmp(c, "page ", 5)) page_open = atoi(c + 5) != 0;
    else if (!strncmp(c, "scan ", 5)) {
        int on = atoi(c + 5) != 0;
        if (on && !scan_want) scan_t0 = now_s();   /* (asked again while searching: the search goes on as it was) */
        scan_want = on;
        if (scan_want) for (int i = 0; i < NDEV; i++) devs[i].found = 0;
    } else if (!strncmp(c, "pair ", 5)) {
        struct dev *d = dev_by_addr(c + 5);
        if (!d || !bluez_ok || pair_slot) { message("Not found: search again"); return; }
        if (d->paired) { snprintf(out_addr, sizeof out_addr, "%s", d->addr); conf_save(); next_connect = 0; connect_backoff = 3; return; }
        snprintf(pair_addr, sizeof pair_addr, "%s", d->addr);
        stream_stop("pairing");
        if (ad_discovering) { call_simple(adapter, "org.bluez.Adapter1", "StopDiscovery"); ad_discovering = 0; }
        if (!ad_pairable) set_prop_b(adapter, "org.bluez.Adapter1", "Pairable", 1);
        sd_bus_message *m = NULL;
        sd_bus_message_new_method_call(bus, &m, BLUEZ, d->path, "org.bluez.Device1", "Pair");
        if (sd_bus_call_async(bus, &pair_slot, m, on_paired, NULL, 60 * 1000000ULL) < 0) { pair_addr[0] = 0; message("Pairing failed"); }
        sd_bus_message_unref(m);
        lg("pair %s", d->addr);
    } else if (!strncmp(c, "confirm ", 8)) {
        char a[18]; int yes = 0;
        if (sscanf(c + 8, "%17s %d", a, &yes) == 2 && confirm_msg && !strcasecmp(a, key_addr)) {
            if (yes) sd_bus_reply_method_return(confirm_msg, "");
            else sd_bus_reply_method_errorf(confirm_msg, "org.bluez.Error.Rejected", "the user said no");
            confirm_msg = sd_bus_message_unref(confirm_msg);
            key_addr[0] = 0;
        }
    } else if (!strncmp(c, "vol ", 4)) {
        if (!out_addr[0]) return;
        int v = atoi(c + 4); v = v < 0 ? 0 : v > 127 ? 127 : v;
        vol_put(out_addr, v); vol_save_t = now_s();
        struct dev *o = dev_by_addr(out_addr);
        struct tp *t = o ? tp_by_dev(o->path) : NULL;
        if (t && streaming_tp[0] && !strcmp(t->path, streaming_tp)) vol_apply(t);
        else if (t && t->has_vol) vol_apply(t);
    } else if (!strncmp(c, "cancel ", 7)) {
        struct dev *d = dev_by_addr(c + 7);
        if (confirm_msg) { sd_bus_reply_method_errorf(confirm_msg, "org.bluez.Error.Canceled", "cancelled"); confirm_msg = sd_bus_message_unref(confirm_msg); }
        if (d && pair_slot) call_simple(d->path, "org.bluez.Device1", "CancelPairing");
        key_addr[0] = 0;
    } else if (!strncmp(c, "forget ", 7)) {
        struct dev *d = dev_by_addr(c + 7);
        if (!strcasecmp(c + 7, out_addr)) { stream_stop("forget"); out_addr[0] = 0; conf_save(); }
        if (d && bluez_ok) {
            char name[64]; snprintf(name, sizeof name, "%s", d->name[0] ? d->name : d->addr);
            sd_bus_error e = SD_BUS_ERROR_NULL;
            if (sd_bus_call_method(bus, BLUEZ, adapter, "org.bluez.Adapter1", "RemoveDevice", &e, NULL, "o", d->path) >= 0) { d->used = 0; message("%s forgotten", name); }
            else lg("RemoveDevice: %s", e.message ? e.message : "?");
            sd_bus_error_free(&e);
        }
    }
    dirty = 1;
}

int main(int argc, char **argv) {
    int restore_only = argc > 1 && !strcmp(argv[1], "restore");
    logf_ = fopen(restore_only ? "/tmp/lrbt_restore.log" : "/tmp/lrbt.log", "a");
    if (sdbus_load() < 0) return 1;
    if (sd_bus_open_system(&bus) < 0) { lg("no system bus"); return 1; }
    if (restore_only) {   /* lrmpc.sh, at the end: put back what a crashed lrbt could not */
        FILE *f = fopen(RESTORE, "r");
        if (!f) return 0;
        orig_ok = fscanf(f, "%d %d %d %d", &orig_powered, &orig_pairable, &orig_discoverable, &orig_blocked) == 4; fclose(f);
        snprintf(adapter, sizeof adapter, "/org/bluez/hci0");
        ad_discovering = 1; ad_powered = 1;
        restore_adapter();
        return 0;
    }
    signal(SIGTERM, on_sig); signal(SIGINT, on_sig); signal(SIGPIPE, SIG_IGN);
    conf_load();
    sd_bus_add_object(bus, NULL, EP_PATH, endpoint, NULL);
    sd_bus_add_object(bus, NULL, AG_PATH, agent, NULL);
    sd_bus_add_match(bus, NULL, "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'", on_props_changed, NULL);
    sd_bus_add_match(bus, NULL, "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='InterfacesAdded'", on_added, NULL);
    sd_bus_add_match(bus, NULL, "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='InterfacesRemoved'", on_removed, NULL);
    sd_bus_add_match(bus, NULL, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'", on_owner, NULL);
    bluez_init();

    int cmd = socket(AF_INET, SOCK_DGRAM, 0); st_sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in ca; memset(&ca, 0, sizeof ca); ca.sin_family = AF_INET; ca.sin_port = htons(47813); ca.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(cmd, (struct sockaddr *)&ca, sizeof ca)) lg("bind 47813: %s", strerror(errno));
    lsock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un me; memset(&me, 0, sizeof me); me.sun_family = AF_UNIX; memcpy(me.sun_path + 1, "lrbt", 4);
    if (bind(lsock, (struct sockaddr *)&me, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 5))) lg("bind @lrbt: %s", strerror(errno));
    lrlink_send("bt stop", -1);   /* a socket of a previous lrbt that lrlink may still hold */

    double t_tick = 0, t_status = 0;
    while (!quit) {
        while (sd_bus_process(bus, NULL) > 0) {}
        double t = now_s();
        if (t - t_tick >= 0.1) { tick(t); t_tick = t; }
        if (t - t_status >= 0.5 || (dirty && t - t_status >= 0.05)) { send_status(); t_status = t; dirty = 0; }
        struct pollfd pf[3] = {{sd_bus_get_fd(bus), (short)sd_bus_get_events(bus), 0}, {cmd, POLLIN, 0}, {lsock, POLLIN, 0}};
        uint64_t usec = 0; int to = 100;
        if (sd_bus_get_timeout(bus, &usec) > 0 && usec != UINT64_MAX) {
            struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
            uint64_t nowu = (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
            int ms = usec > nowu ? (int)((usec - nowu) / 1000) : 0;
            if (ms < to) to = ms;
        }
        poll(pf, 3, to);
        char b[256]; ssize_t n;
        while ((n = recv(cmd, b, sizeof b - 1, MSG_DONTWAIT)) > 0) {
            b[n] = 0; while (n > 0 && (b[n - 1] == '\n' || b[n - 1] == ' ')) b[--n] = 0;
            command(b);
        }
        while ((n = recv(lsock, b, sizeof b - 1, MSG_DONTWAIT)) > 0) {   /* lrlink */
            b[n] = 0;
            lg("lrlink: %s", b);
            if (!strncmp(b, "using", 5)) { lrlink_using = 1; dirty = 1; }
            else if (!strncmp(b, "gone", 4) && streaming_tp[0]) {
                struct tp *st = tp_by_path(streaming_tp);
                if (st) call_simple(streaming_tp, "org.bluez.MediaTransport1", "Release");
                streaming_tp[0] = 0; lrlink_using = 0; next_acquire = now_s() + 2; dirty = 1;
            }
        }
    }
    lg("exit");
    shutdown_bt();
    sd_bus_flush(bus);
    return 0;
}
