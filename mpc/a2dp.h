/* a2dp.h: the A2DP source's media path: SBC encoding and the RTP packets written to a BlueZ media transport (the
 * L2CAP socket that MediaTransport1.Acquire hands out). Used by lrlink (Live's audio to Bluetooth headphones) and by
 * lrbt's test tone. Realtime-safe after a2dp_open: a2dp_feed never allocates, locks or blocks.
 *
 * Pacing: the caller's clock. a2dp_feed takes the audio as the caller plays it (lrlink: per sound card period, so the
 * card's crystal paces the headphones too; the sink absorbs the two clocks' drift, as it does for any phone). Each
 * packet carries as many SBC frames as the transport's MTU holds (at most 15, ~20 ms at bitpool 53).
 *
 * Congestion (the BCM43438 shares its 2.4 GHz radio with Wi-Fi, and the headphones may be out of range): the
 * socket's send queue is read before every packet (TIOCOUTQ: its free space). Past A2DP_QMAX_MS of queued audio a
 * packet is dropped rather than queued (the latency must not grow), and the bitpool steps down (fewer bits per frame;
 * every SBC frame carries its own bitpool, so the sink follows); after A2DP_UP_S calm seconds it steps back up. A
 * queue that has not moved for A2DP_STALL_MS is a stall: `healthy` goes 0 (lrlink then plays the MPC's outputs again)
 * until the queue has drained and kept moving for A2DP_HEAL_MS. A hang-up or reset is `dead`. */
#ifndef A2DP_H
#define A2DP_H
#include <stdint.h>
#include "../third_party/sbc/sbc/sbc.h"
#ifdef __cplusplus
extern "C" {
#endif

#define A2DP_RATE 44100
#define A2DP_QMAX_MS 120
#define A2DP_STALL_MS 1000
#define A2DP_HEAL_MS 2000
#define A2DP_UP_S 10
#define A2DP_FIFO 4096   /* stereo frames waiting to be encoded (one SBC frame is 128) */

struct a2dp {
    int fd, mtu;
    sbc_t sbc;
    int sbc_ok;
    int bp_max, bp_min, bp;            /* bitpool: negotiated maximum, the floor this side goes down to, in use */
    int16_t fifo[A2DP_FIFO * 2];
    int fifo_n;
    uint8_t pkt[2048];
    int pkt_len, pkt_frames;           /* the packet being filled: bytes (with the 13-byte header), SBC frames */
    int frames_max;                    /* SBC frames per packet */
    uint16_t seq;
    uint32_t ts;                       /* RTP timestamp: samples of the packet being filled */
    int sndbuf;                        /* the socket's send buffer (getsockopt): queued = sndbuf - TIOCOUTQ */
    int truesize;                      /* what one packet costs in the send buffer (measured on an empty queue) */
    double t_now, t_moved, t_bad, t_drop;   /* the caller's clock (s): last feed, queue last moved, last unhealthy, last drop */
    int last_q;
    uint32_t rng;                      /* the dither's generator */
    int healthy, dead;
    /* statistics (the caller reads and may reset them) */
    long packets, dropped, eagain, bp_down, bp_up, encode_us_max;
    int queue_ms;                      /* audio in the send queue at the last packet */
};

/* cfg: the 4-byte SBC configuration from SetConfiguration. 0 on success. */
int a2dp_open(struct a2dp *a, int fd, int write_mtu, const uint8_t cfg[4]);
/* n stereo frames, float -1..1, at A2DP_RATE; now: the caller's monotonic seconds */
void a2dp_feed(struct a2dp *a, const float *lr, int n, double now);
void a2dp_close(struct a2dp *a);   /* closes the fd too */
/* the SBC configuration this side picks from a sink's capabilities (SelectConfiguration): 44.1 kHz, joint stereo
 * (else stereo, dual, mono), 16 blocks, 8 subbands, loudness, bitpool up to 53 (A2DP's high quality). 0 on success,
 * -1 when the sink offers nothing usable (no 44.1 kHz). */
int a2dp_select(const uint8_t *caps, int len, uint8_t out[4]);
/* this side's capabilities (RegisterEndpoint) */
extern const uint8_t a2dp_caps[4];

#ifdef __cplusplus
}
#endif
#endif
