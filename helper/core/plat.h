/* plat.h: what the Live Remote helper needs from its platform. The core (helper/core) is plain C11 and portable;
 * each platform implements this interface once: helper/mac/plat_mac.c (macOS: CoreMIDI, ExtAudioFile, ImageIO,
 * pthread sync of Live's real-time channel) and helper/win/plat_win.c (Windows: Winsock, the rest planned in
 * helper/win/README.md). */
#ifndef LRH_PLAT_H
#define LRH_PLAT_H
#include <stddef.h>
#include <stdint.h>

/* ---- time, threads, locks ---- */
double plat_now(void);                                  /* seconds, wall clock */
void plat_sleep_us(long us);
int plat_thread(void *(*fn)(void *), void *arg);        /* detached; 0 = started */
typedef struct plat_lock plat_lock;
plat_lock *plat_lock_new(void);
void plat_lock_take(plat_lock *l);
void plat_lock_give(plat_lock *l);

/* ---- UDP (IPv4; addresses and ports in host order) ---- */
typedef intptr_t plat_sock;                             /* -1: none */
int plat_net_init(void);
plat_sock plat_udp_bind(uint32_t addr, int port, int rcv_timeout_ms, int rcvbuf);   /* port 0: any; -1 when taken */
int plat_udp_send(plat_sock s, uint32_t addr, int port, const void *b, size_t n);  /* never blocks; <0: errno-like */
long plat_udp_recv(plat_sock s, void *b, size_t n, uint32_t *from_addr, int *from_port);  /* <0: timeout / error */
int plat_ip_parse(const char *s, uint32_t *addr);       /* 0 = ok */
void plat_ip_str(uint32_t addr, char *out, size_t n);
const char *plat_errstr(int err);                       /* a send error, in words */
int plat_err_busy(int err);                             /* a send error that means "buffer full, try again" */

/* ---- places ---- */
const char *plat_version(void);     /* the installed Live Remote's version (the app's, not compiled in: an update
                                     * that leaves the helper's code alone leaves its signature alone) */
void plat_log_open(void);           /* stderr to the helper's log when not run from a terminal */
const char *plat_state_dir(void);    /* where the LiveRemote script writes rt_state (~/.config/live-remote) */
const char *plat_status_path(void);  /* the helper's status for the installer's checks (JSON) */
const char *plat_config_path(void);  /* the installer's settings (JSON: "mpc": "<ip>") */

/* ---- Live ---- */
int plat_live_running(void);         /* a Live 12 process runs on this computer */

/* ---- MIDI: the pads' port "Live Remote" (into Live) and the Push2 slot's pair "Live Remote Devices" ---- */
int plat_midi_open(void);            /* 0 = the ports exist */
void plat_midi_send(const uint8_t *b, int n);           /* into Live on "Live Remote" */

/* ---- Live's real-time channel: the client file and its frame sync ---- */
typedef struct {
    uint8_t *base; size_t len;       /* the mapped client file */
    uint64_t ident;                  /* the file's identity (inode): Live re-creates it under the same name */
} plat_rt_map;
int plat_rt_map_client(const char *client, plat_rt_map *m);   /* 0 = mapped */
int plat_rt_client_ident(const char *client, uint64_t *ident); /* 0 = the file exists */
void plat_rt_unmap(plat_rt_map *m);
/* the sync object (RTSync) inside the mapped file; its layout is the platform's (boost.interprocess primitives) */
int plat_rt_join(plat_rt_map *m);                       /* tell Live a receiver is here; 0 = joined */
int plat_rt_wait_frame(plat_rt_map *m, int *leave);     /* one frame: 1 rendered, 0 timeout; *leave: Live asks us to go */
void plat_rt_leave(plat_rt_map *m);                     /* tell Live the receiver left */

/* ---- audio files: decoded to interleaved float ---- */
typedef struct plat_audio plat_audio;
typedef struct { double rate; int channels; int64_t frames; } plat_audio_info;
/* open by path, or (fd >= 0) by a file descriptor Live opened for us (no file permission of our own needed); the fd
 * is owned by the decoder from here on */
plat_audio *plat_audio_open(const char *path, int fd, plat_audio_info *info);
long plat_audio_read(plat_audio *a, float *pcm, uint32_t frames);   /* frames read; 0 at the end, <0 error */
void plat_audio_close(plat_audio *a);
void plat_fd_close(int fd);

/* ---- file descriptors from the LiveRemote script (macOS: a Unix socket with SCM_RIGHTS) ---- */
typedef void (*plat_fd_fn)(const char *text, int fd);  /* one request line and the file it names (fd -1: none) */
int plat_fd_channel_start(plat_fd_fn fn);               /* 0 = listening; platforms without it return -1 */

/* ---- folders (the plug-in preset index): one level at a time ---- */
typedef struct plat_dir plat_dir;
plat_dir *plat_dir_open(const char *path);              /* NULL: not a folder or not readable */
const char *plat_dir_next(plat_dir *d, int *is_dir, int *is_link);   /* the next name ("." and ".." left out), NULL
                                                                      * at the end; is_link: a symbolic link */
void plat_dir_close(plat_dir *d);
int plat_file_info(const char *path, int64_t *size, int64_t *mtime_ns, int *is_dir);   /* 0 = it exists */
int plat_mkdir(const char *path);                       /* 0 = made or already there */
const char *plat_home(void);                            /* the user's home folder */
int plat_asks_permission(const char *path);             /* reading there may make the system ask the user first
                                                        * (macOS: other volumes, Documents, Desktop, Downloads) */
int plat_nks_files(void (*fn)(const char *path, int is_dir, void *arg), void *arg);   /* the NKS presets (and folders
                                                        * of them) the NKS database lists */
int plat_nks_favourites(void (*fn)(const char *path, void *arg), void *arg);   /* the NKS presets marked as
                                                        * favourites in Native Instruments' browsers */
int plat_sqlite_rows(const char *db, const char *attach, const char *sql, void (*fn)(char *line, void *arg), void *arg);
                                                        /* rows (tab-separated) of a query on a copy of db and its log
                                                         * (never the file itself); attach: read in place as "k"; -1:
                                                         * cannot be read */
void plat_real_path(const char *path, char *out, size_t n);   /* links resolved (the path when it does not exist) */

/* ---- pictures (Max for Live panels): decode, place in the box, scale; premultiplied RGBA ---- */
int plat_image_render(const char *path, long off, long len, const char *mode, double box_w, double box_h, double scale,
                      double max_bytes, uint32_t *w, uint32_t *h, float *used_scale, uint8_t **rgba);
#endif
