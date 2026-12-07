/* lrh.h: the Live Remote helper's core, shared by its parts (all portable C11 over plat.h).
 *   lrh_main.c     start, the frame loop for Live's device images, the status file
 *   lrh_net.c      the network: the MPC's hello and commands, the script's state relayed to the MPC
 *   lrh_pads.c     the pads into Live and Note Repeat on Live's beat grid
 *   lrh_rt.c       Live's real-time image: found in the client file, sent to the MPC as RGB565 runs
 *   lrh_meters.c   the track meters the MPC shows, from the same client file, every frame
 *   lrh_waves.c    waveform peaks of audio files for the MPC's clip views and Simpler
 *   lrh_maxpanel.c Max for Live panels packaged for the MPC
 *   lrh_presets.c  the plug-in preset index and the preset files Live loads into a plug-in (lrh_pformat.c: the
 *                  standard containers, lrh_pxj.c and lrh_padapt.c: per-synth adapters, lrh_zstd.c: Zstandard frames)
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

/* plug-in presets (lrh_presets.c): the index under <state dir>/presets, conversions the script asks for */
void lrh_pp_init(void);                             /* the scanner thread */
int lrh_pp_request(const char *line);               /* 1 when it was "ppconv" / "ppscan" */
void lrh_pp_status(long *plugins, long *presets, long *converted, long *failed);
void lrh_pp_scan(void);                             /* the tests: one scan on this thread */
extern int lrh_pp_sync;                             /* the tests: conversions on the requesting thread */
extern const char *lrh_pp_sysroot;                  /* the tests: a folder standing in for the system's root */
/* the formats (lrh_pformat.c) */
struct pp_buf { uint8_t *b; size_t n, cap; };
int pp_put(struct pp_buf *o, const void *p, size_t n);
void pp_free(struct pp_buf *o);
const void *pp_memmem(const void *h, size_t hn, const void *n, size_t nn);
void pp_md5(const void *p, size_t n, uint8_t out[16]);
const char *pp_json_raw(const char *j, size_t n, const char *key, size_t *len);
int pp_json_str(const char *j, size_t n, const char *key, char *out, size_t no);
int pp_json_strs(const char *j, size_t n, const char *key, char *out, size_t no);
int pp_vstpreset(struct pp_buf *o, const char *cid, const void *comp, size_t nc, const void *cont, size_t nt, const char *info);
int pp_vstpreset_read(const uint8_t *b, size_t n, char cid[33], const uint8_t **comp, size_t *nc, const uint8_t **cont, size_t *nt);
void pp_info_xml(struct pp_buf *o, const char *plugin, const char *vendor, const char *category);
int pp_aupreset(struct pp_buf *o, const char *codes, const char *name, const char *const *keys, const struct pp_buf *vals, int n);
int pp_aupreset_codes(const char *xml, char codes[13]);
struct pp_vst2 { char magic[5], kind, name[29]; uint32_t version, nparams; const uint8_t *chunk, *params; size_t nchunk; };
int pp_vst2_read(const uint8_t *b, size_t n, struct pp_vst2 *v);   /* kind: c / C a program's / bank's chunk, p / P values */
float pp_vst2_param(const struct pp_vst2 *v, uint32_t i);
int pp_vst2_bank_state(const uint8_t *chunk, size_t n, const char *magic, uint32_t version, struct pp_buf *o);
struct pp_nks { char magic[5], uid[33], name[128], author[96], vendor[96], plugin[96], bank[160], tags[256], desc[256];
                const uint8_t *chunk; size_t nchunk; };
int pp_nks_read(const uint8_t *b, size_t n, struct pp_nks *k);
/* the XferJson adapter (lrh_pxj.c) */
int pp_xj_meta(const uint8_t *b, size_t n, char *name, size_t nn, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd);
int pp_xj_states(const uint8_t *b, size_t n, const char *product_version, const char *path,
                 struct pp_buf *proc, struct pp_buf *ctl, char *expect, size_t nexp);
int pp_xj_check(const uint8_t *b, size_t n, const char *component);
/* the adapters of lrh_padapt.c */
int pp_vital_meta(const char *head, size_t n, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd);
int pp_vital_vst3(const uint8_t *json, size_t n, const char *fxid, const char *version, struct pp_buf *o);
void pp_vital_expect(const char *json, size_t n, char *expect, size_t nexp);
int pp_vital_check(const uint8_t *b, size_t n);
int pp_h2p_meta(const char *t, size_t n, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd);
int pp_h2p_state(const char *file_name, const uint8_t *t, size_t n, struct pp_buf *o);
int pp_h2p_check(const uint8_t *b, size_t n);
int pp_alab_meta(const char *t, size_t n, char *name, size_t nn, char *bank, size_t nb, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd);
int pp_alab_check(const uint8_t *b, size_t n);
int pp_vpreset_meta(const char *t, size_t n, char *plugin, size_t np, char *name, size_t nn);
int pp_vpreset_blob(const uint8_t *b, size_t n, struct pp_buf *o);
/* Zstandard frames (lrh_zstd.c) */
int lrh_zstd_decode(const uint8_t *b, size_t n, uint8_t **out, size_t *nout);   /* 0 = *out (malloc) holds the content */
int lrh_zstd_store(const uint8_t *b, size_t n, uint8_t **out, size_t *nout);    /* a frame of raw blocks */
#endif
