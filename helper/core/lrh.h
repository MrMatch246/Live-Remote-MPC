/* lrh.h: the Live Remote helper's core, shared by its parts (all portable C11 over plat.h).
 *   lrh_main.c     start, the frame loop for Live's device images, the status file
 *   lrh_net.c      the network: the MPC's hello and commands, the script's state relayed to the MPC
 *   lrh_pads.c     the pads into Live and Note Repeat on Live's beat grid
 *   lrh_rt.c       Live's real-time image: found in the client file, sent to the MPC as RGB565 runs
 *   lrh_meters.c   the track meters the MPC shows, from the same client file, every frame
 *   lrh_waves.c    waveform peaks of audio files for the MPC's clip views and Simpler
 *   lrh_maxpanel.c Max for Live panels packaged for the MPC
 * The protocol is described at the top of lrh_main.c and in common/lr_proto.h. */
#ifndef LRH_H
#define LRH_H
#include <stdint.h>
#include <stddef.h>
#include "plat.h"
#include "../../common/lr_proto.h"

#ifndef LRH_VERSION
#define LRH_VERSION "dev"
#endif
#define LRH_STATE_PORT 47806   /* the MPC's state port (the script's lines, Live's images) */
#define LRH_PADS_PORT 47820    /* the pads, from the MPC */
#define LRH_CMD_PORT 47807     /* the LiveRemote script's command port on localhost */
#define LRH_WAVE_PORT 47830    /* the script's requests (waveforms, Max panels) on localhost */

extern volatile int lrh_quit;
extern int lrh_verbose;
void lrh_log(const char *fmt, ...);

/* the script's rt_state file */
extern char lrh_st_client[128], lrh_st_image[96], lrh_st_mpc[64];
int lrh_read_state(void);   /* 1: the client, image or MPC changed (2: only the meters) */

/* network (lrh_net.c) */
int lrh_net_start(void);                                        /* 0 = every port is ours */
void lrh_net_to_mpc(uint16_t port, const void *b, size_t n);    /* to the MPC that said hello (dropped when none) */
int lrh_net_to_mpc_bulk(uint16_t port, const void *b, size_t n); /* the same, waiting out a full send buffer (bulk
                                                                  * transfers on their own threads); <0: not sent */
int lrh_net_send_state(const void *b, size_t n);
void lrh_net_to_script(const void *b, size_t n);                 /* a command to the LiveRemote script (localhost) */                /* to the MPC's state port at the script's address */
void lrh_net_status(char *json, size_t n);                      /* the network's part of the status file */
extern volatile int lrh_waves_resend;                           /* a new MPC: send the waveforms again */

/* pads (lrh_pads.c) */
int lrh_pads_start(void);
void lrh_pads_clock_line(const char *line);                     /* the script's transport line (S ...) */
void lrh_pads_all_off(void);
void lrh_pads_status(long *packets, long *notes);       /* from the MPC, and notes into Live, so far */

/* Live's image (lrh_rt.c) */
void lrh_rt_reset(void);                                        /* the image changed: look it up again, send whole */
int lrh_rt_find_image(const uint8_t *map, size_t len, const char *name);
int lrh_rt_grab_and_send(const uint8_t *map, size_t len, int full);   /* 1 when something was sent */
/* the encoding, separate for the tests: RGBA (Live's) -> RGB565 of what it adds above the background */
void lrh_rt_to565(const uint8_t *rgba, long n, uint16_t *out);
size_t lrh_rt_runs(const uint16_t *px, long a, long b, uint8_t *out, size_t cap, long *next);

/* meters (lrh_meters.c): "track name;track name;..." from rt_state; sent after every rendered frame */
int lrh_meters_set(const char *spec);                           /* 1 when the set changed */
int lrh_meters_count(void);
int lrh_meters_send(const uint8_t *map, size_t len);            /* 1 when a packet went out */

/* waveforms (lrh_waves.c) and Max panels (lrh_maxpanel.c): requests on LRH_WAVE_PORT or the fd channel */
void lrh_waves_init(void);
int lrh_mxp_init(void);
void lrh_waves_request(const char *line, int fd);   /* "wave <id> [<frames>] <path>"; fd >= 0: the file, opened by Live */
void lrh_waves_resend_all(void);
void lrh_waves_want(uint32_t id);   /* the MPC asks for these peaks (again): sent if known and not being sent */
void lrh_waves_status(long *by_fd, long *by_path, long *failed, long *asked, long *resent);   /* waveforms read: from files Live
                                     * opened, by path, failed; the MPC's asks for one again, and those sent again */
int lrh_peaks(const char *path, int fd, uint32_t block_frames, uint8_t **out, uint32_t *n_out);
int lrh_mxp_request(const char *line);              /* 1 when it was a Max panel request */
/* a saved Set's automation for the script (lrh_autoset.c) */
int lrh_as_request(const char *line, int fd);       /* 1 when it was "asread" (fd: the Set opened by Live, -1: none) */
int lrh_autoset_read(const char *als, int fd, const char *out);   /* 0: <out> written */
int lrh_as_path_allowed(int fd);                    /* macOS: only a file handed over, never a path */
#endif
