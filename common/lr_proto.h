/* lr_proto.h: the UDP protocol between the computer's helper (helper/, inside the Live Remote app on macOS) and the MPC (lrmpc).
 *
 * Everything is UDP and stateless, so either side may vanish at any moment without the other blocking:
 *  - the MPC sends LR_HELLO twice a second to LR_PORT_BRIDGE (broadcast until it knows the Mac) and its commands for
 *    the LiveRemote script (LR_COMMAND); lrhelper relays the commands to the script on localhost 47807.
 *  - lrhelper answers each hello with an empty LR_MIDI packet to LR_PORT_MIDI (the MPC learns where the Mac is) and
 *    sends waveform peaks ('P') there; the script's state goes to the MPC's state port 47806 through lrhelper's relay.
 *  - Peaks are chunked (LR_PEAK_CHUNK) and UDP may lose a chunk: the MPC asks again for a waveform it needs and does
 *    not have whole (LR_WAVE_WANT to LR_PORT_BRIDGE); lrhelper sends that one again.
 *  - LR_PORT_MIDI carries this protocol only. lrmpc's test hooks (the test tools: keys, touches, screenshots, state
 *    queries) have their own port, LR_PORT_TEST, on the MPC's loopback only (reached through mpc/tools/udprelay.c), so a
 *    hook can never take a protocol packet for its own (a 'P' query once swallowed every waveform) and nothing on
 *    the network can press keys.
 * Multi-byte fields are little-endian (both ends are little-endian). */
#ifndef LR_PROTO_H
#define LR_PROTO_H
#include <stdint.h>

#define LR_PORT_MIDI 47801
#define LR_PORT_BRIDGE 47802
/* Mac-local relay: everything the Mac sends to the MPC (the script's state) goes through lrhelper, so only lrhelper
 * talks to the network. Datagram: u16 MPC port (little-endian) + payload. */
#define LR_PORT_RELAY 47805
#define LR_PORT_TEST 47809   /* lrmpc's test hooks, bound to the MPC's 127.0.0.1 */

#define LR_PEAK_CHUNK 1200   /* bytes of peaks per 'P' packet ('P' id u32, total u32, offset u32, bytes) */

enum { LR_MIDI = 'M', LR_HELLO = 'H', LR_COMMAND = 'C',   /* 'C' + text: relayed by lrhelper to the LiveRemote script (localhost:47807) */
       LR_WAVE_WANT = 'W' };   /* 'W' + u32 id: the MPC needs these peaks (again): lrhelper sends them if it has them */

/* MIDI: header then `len` bytes (lrhelper sends it empty) */
typedef struct {
    uint8_t type; /* LR_MIDI */
    uint8_t pad;
    uint16_t len;
} lr_midi_hdr;

typedef struct {
    uint8_t type; /* LR_HELLO */
    uint8_t version;
    uint16_t pad;
    uint32_t session; /* random per lrmpc start */
} lr_hello;

#define LR_VERSION 1
#endif
