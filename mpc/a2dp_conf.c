/* a2dp_conf.c: the SBC configuration this A2DP source offers and picks (a2dp.h); lrbt needs only this part. */
#include "a2dp.h"

/* 44.1 kHz; every channel mode; every block length; 4 and 8 subbands; both allocations; bitpool 2..53. One rate only:
 * lrlink's audio is 44.1 kHz (the MPC's card), and every A2DP sink must take it. The maximum 53 (A2DP's "high quality"
 * for joint stereo, 328 kbit/s) keeps a sink that configures the stream itself (its own reconnect) from choosing
 * more than the shared radio carries well. */
const uint8_t a2dp_caps[4] = {0x2F, 0xFF, 2, 53};

int a2dp_select(const uint8_t *c, int len, uint8_t out[4]) {
    if (len < 4 || !(c[0] & 0x20)) return -1;
    uint8_t mode = c[0] & 0x01 ? 0x01 : c[0] & 0x02 ? 0x02 : c[0] & 0x04 ? 0x04 : c[0] & 0x08 ? 0x08 : 0;
    uint8_t blk = c[1] & 0x10 ? 0x10 : c[1] & 0x20 ? 0x20 : c[1] & 0x40 ? 0x40 : c[1] & 0x80 ? 0x80 : 0;
    uint8_t sb = c[1] & 0x04 ? 0x04 : c[1] & 0x08 ? 0x08 : 0;
    uint8_t am = c[1] & 0x01 ? 0x01 : c[1] & 0x02 ? 0x02 : 0;
    if (!mode || !blk || !sb || !am) return -1;
    int lo = c[2] < 2 ? 2 : c[2], hi = c[3] < 53 ? c[3] : 53;
    if (hi < lo) return -1;
    /* dual channel and stereo spend the bitpool per channel: the same quality needs about half of it */
    if (mode == 0x04 || mode == 0x08) hi = hi < 35 ? hi : 35;
    if (hi < lo) hi = lo;
    out[0] = 0x20 | mode; out[1] = blk | sb | am; out[2] = (uint8_t)lo; out[3] = (uint8_t)hi;
    return 0;
}
