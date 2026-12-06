/* a2dp.c: the A2DP source's media path (a2dp.h). SBC by BlueZ's libsbc (third_party/sbc, LGPL-2.1-or-later). */
#include "a2dp.h"
#include <errno.h>
#include <math.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL   /* (macOS, for the host test) */
#define MSG_NOSIGNAL 0
#endif

static double mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static int frame_samples(const struct a2dp *a) {   /* per channel */
    static const int blocks[4] = {4, 8, 12, 16};
    return blocks[a->sbc.blocks & 3] * (a->sbc.subbands == SBC_SB_8 ? 8 : 4);
}

static void plan_packets(struct a2dp *a) {   /* how many frames fit a packet at the current bitpool */
    a->sbc.bitpool = (uint8_t)a->bp;
    int fl = (int)sbc_get_frame_length(&a->sbc);
    int n = fl > 0 ? (a->mtu - 13) / fl : 1;
    a->frames_max = n < 1 ? 1 : n > 15 ? 15 : n;
}

int a2dp_open(struct a2dp *a, int fd, int write_mtu, const uint8_t cfg[4]) {
    memset(a, 0, sizeof *a);
    a->fd = fd; a->mtu = write_mtu > (int)sizeof a->pkt ? (int)sizeof a->pkt : write_mtu;
    if (a->mtu < 64) return -1;
    if (sbc_init_a2dp(&a->sbc, 0, cfg, 4) < 0) return -1;
    a->sbc_ok = 1;
    a->sbc.endian = SBC_LE;
    a->bp_max = cfg[3]; a->bp_min = cfg[2] > 24 ? cfg[2] : 24; if (a->bp_min > a->bp_max) a->bp_min = a->bp_max;
    a->bp = a->bp_max;
    plan_packets(a);
    /* the queue is measured on a Bluetooth socket only: there TIOCOUTQ is the send buffer's free space (on other
     * sockets, e.g. the host test's, it is what is queued) */
    struct sockaddr_storage ss; socklen_t sl = sizeof ss;
    int bt = getsockname(fd, (struct sockaddr *)&ss, &sl) == 0 && ss.ss_family == 31;   /* AF_BLUETOOTH */
    sl = sizeof a->sndbuf;
    if (!bt || getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &a->sndbuf, &sl) < 0) a->sndbuf = 0;
    a->truesize = 0;
    a->healthy = 1;
    a->t_now = a->t_moved = mono_s(); a->t_bad = a->t_drop = -1e9;
    a->seq = (uint16_t)((long long)(a->t_now * 1000) & 0xFFFF); a->ts = 0;
    return 0;
}

void a2dp_close(struct a2dp *a) {
    if (a->sbc_ok) sbc_finish(&a->sbc);
    a->sbc_ok = 0;
    if (a->fd >= 0) close(a->fd);
    a->fd = -1;
}

static int queued_bytes(struct a2dp *a) {
    int free_b = 0;
    if (!a->sndbuf || ioctl(a->fd, TIOCOUTQ, &free_b) < 0) return -1;
    int q = a->sndbuf - free_b;
    return q < 0 ? 0 : q;
}

static void send_packet(struct a2dp *a) {
    int fs = frame_samples(a);
    uint8_t *h = a->pkt;
    /* RTP (RFC 3550): V=2, payload type 96 (dynamic), sequence, timestamp in samples, SSRC 1; then the A2DP media
     * payload header: the number of SBC frames */
    h[0] = 0x80; h[1] = 96; h[2] = (uint8_t)(a->seq >> 8); h[3] = (uint8_t)a->seq;
    h[4] = (uint8_t)(a->ts >> 24); h[5] = (uint8_t)(a->ts >> 16); h[6] = (uint8_t)(a->ts >> 8); h[7] = (uint8_t)a->ts;
    h[8] = 0; h[9] = 0; h[10] = 0; h[11] = 1;
    h[12] = (uint8_t)(a->pkt_frames & 0x0F);
    int len = a->pkt_len, frames = a->pkt_frames;
    a->ts += (uint32_t)(frames * fs);
    a->pkt_len = 13; a->pkt_frames = 0;
    double pkt_ms = frames * fs * 1000.0 / A2DP_RATE;

    int q = queued_bytes(a);
    if (q >= 0) {
        if (q < a->last_q || q == 0) a->t_moved = a->t_now;
        a->last_q = q;
        int per = a->truesize > 0 ? a->truesize : len + 512;
        a->queue_ms = (int)(q / (double)per * pkt_ms + 0.5);
        if (q > 0 && a->t_now - a->t_moved > A2DP_STALL_MS / 1000.0) { a->healthy = 0; a->t_bad = a->t_now; }
        if (a->queue_ms + pkt_ms > A2DP_QMAX_MS) {   /* the queue is full: this packet is dropped */
            a->dropped++; a->t_drop = a->t_now;
            if (a->bp > a->bp_min) { a->bp = a->bp - 6 < a->bp_min ? a->bp_min : a->bp - 6; a->bp_down++; plan_packets(a); }
            return;
        }
    }
    ssize_t w = send(a->fd, a->pkt, (size_t)len, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (w < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) {
            a->eagain++; a->dropped++; a->t_drop = a->t_now;
            if (a->bp > a->bp_min) { a->bp = a->bp - 6 < a->bp_min ? a->bp_min : a->bp - 6; a->bp_down++; plan_packets(a); }
        } else if (errno != EINTR) { a->dead = 1; a->healthy = 0; }
        return;
    }
    a->packets++; a->seq++;
    if (q == 0 && a->truesize == 0) { int q1 = queued_bytes(a); if (q1 > 0) a->truesize = q1; }
    /* recovering: t_bad is renewed while the stall lasts, so this is A2DP_HEAL_MS of a queue that moves */
    if (!a->healthy && a->t_now - a->t_bad > A2DP_HEAL_MS / 1000.0) a->healthy = 1;
    /* calm for A2DP_UP_S: one bitpool step back up */
    if (a->bp < a->bp_max && a->t_now - a->t_drop > A2DP_UP_S) {
        a->bp = a->bp + 2 > a->bp_max ? a->bp_max : a->bp + 2; a->bp_up++; plan_packets(a); a->t_drop = a->t_now - A2DP_UP_S + 2;
    }
}

void a2dp_feed(struct a2dp *a, const float *lr, int n, double now) {
    if (a->fd < 0 || a->dead) return;
    a->t_now = now;
    if (a->pkt_len < 13) a->pkt_len = 13;
    int fs = frame_samples(a);
    for (int i = 0; i < n; i++) {
        if (a->fifo_n >= A2DP_FIFO) break;
        for (int c = 0; c < 2; c++) {
            /* to 16 bits with TPDF dither (two uniform +-0.5 LSB: a lowered volume stays free of truncation distortion) */
            a->rng = a->rng * 1664525u + 1013904223u; float r1 = (float)(a->rng >> 8) * (1.f / 16777216.f);
            a->rng = a->rng * 1664525u + 1013904223u; float r2 = (float)(a->rng >> 8) * (1.f / 16777216.f);
            float v = lr[i * 2 + c] * 32767.f + (r1 - r2);
            v = v > 32767.f ? 32767.f : v < -32768.f ? -32768.f : v;
            a->fifo[a->fifo_n * 2 + c] = (int16_t)lrintf(v);
        }
        a->fifo_n++;
    }
    int at = 0;
    while (a->fifo_n - at >= fs && !a->dead) {
        ssize_t written = 0;
        double t0 = mono_s();
        ssize_t used = sbc_encode(&a->sbc, &a->fifo[at * 2], (size_t)fs * 4, a->pkt + a->pkt_len,
                                  sizeof a->pkt - (size_t)a->pkt_len, &written);
        long us = (long)((mono_s() - t0) * 1e6); if (us > a->encode_us_max) a->encode_us_max = us;
        if (used <= 0 || written <= 0) { a->dead = 1; break; }
        at += fs;
        a->pkt_len += (int)written; a->pkt_frames++;
        int fl = (int)written;
        if (a->pkt_frames >= a->frames_max || a->pkt_len + fl > a->mtu) send_packet(a);
    }
    if (at) { memmove(a->fifo, &a->fifo[at * 2], (size_t)(a->fifo_n - at) * 4); a->fifo_n -= at; }
}
