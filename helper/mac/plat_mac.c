/* plat_mac.c: the helper's macOS layer (helper/core/plat.h).
 * Runs inside the Live Remote app (Contents/MacOS/Live Remote Helper), started by launchd as the app's agent
 * (SMAppService), so the app is what macOS shows and asks about (Local Network: once). */
#include "../core/lrh.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <CoreMIDI/CoreMIDI.h>
#include <AudioToolbox/AudioToolbox.h>
#include <ImageIO/ImageIO.h>
#include <CoreGraphics/CoreGraphics.h>
#include <mach/mach_time.h>
#include <math.h>

/* ---- time, threads, locks ---- */
double plat_now(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }
void plat_sleep_us(long us) { struct timespec ts = {us / 1000000, (us % 1000000) * 1000}; nanosleep(&ts, NULL); }
int plat_thread(void *(*fn)(void *), void *arg) {
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg)) return -1;
    pthread_detach(t);
    return 0;
}
struct plat_lock { pthread_mutex_t m; };
plat_lock *plat_lock_new(void) { plat_lock *l = calloc(1, sizeof *l); pthread_mutex_init(&l->m, NULL); return l; }
void plat_lock_take(plat_lock *l) { pthread_mutex_lock(&l->m); }
void plat_lock_give(plat_lock *l) { pthread_mutex_unlock(&l->m); }

/* ---- UDP ---- */
int plat_net_init(void) { return 0; }
plat_sock plat_udp_bind(uint32_t addr, int port, int rcv_timeout_ms, int rcvbuf) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(addr);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    if (rcv_timeout_ms > 0) { struct timeval tv = {rcv_timeout_ms / 1000, (rcv_timeout_ms % 1000) * 1000}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); }
    if (rcvbuf > 0) setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    return s;
}
int plat_udp_send(plat_sock s, uint32_t addr, int port, const void *b, size_t n) {
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port); to.sin_addr.s_addr = htonl(addr);
    /* never blocks: a full buffer drops a packet (the next refresh heals); the first send of a new binary can wait on
     * a firewall's question otherwise */
    ssize_t r = sendto((int)s, b, n, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof to);
    return r < 0 ? -errno : 0;
}
long plat_udp_recv(plat_sock s, void *b, size_t n, uint32_t *from_addr, int *from_port) {
    struct sockaddr_in from; socklen_t fl = sizeof from;
    ssize_t r = recvfrom((int)s, b, n, 0, (struct sockaddr *)&from, &fl);
    if (r < 0) return -1;
    if (from_addr) *from_addr = ntohl(from.sin_addr.s_addr);
    if (from_port) *from_port = ntohs(from.sin_port);
    return (long)r;
}
int plat_ip_parse(const char *s, uint32_t *addr) {
    struct in_addr a;
    if (inet_pton(AF_INET, s, &a) != 1) return -1;
    *addr = ntohl(a.s_addr);
    return 0;
}
void plat_ip_str(uint32_t addr, char *out, size_t n) { struct in_addr a = {htonl(addr)}; inet_ntop(AF_INET, &a, out, (socklen_t)n); }
const char *plat_errstr(int err) { return strerror(err); }
int plat_err_busy(int err) { return err == EAGAIN || err == EWOULDBLOCK || err == ENOBUFS || err == EINTR; }

/* ---- places ---- */
static const char *support_file(const char *name, char *buf, size_t n) {
    const char *home = getenv("HOME");
    snprintf(buf, n, "%s/Library/Application Support/LiveRemote", home ? home : "/tmp");
    mkdir(buf, 0755);
    size_t l = strlen(buf);
    snprintf(buf + l, n - l, "/%s", name);
    return buf;
}
const char *plat_version(void) {
    static char v[128];
    if (v[0]) return v;
    CFBundleRef b = CFBundleGetMainBundle();
    CFTypeRef s = b ? CFBundleGetValueForInfoDictionaryKey(b, CFSTR("CFBundleShortVersionString")) : NULL;
    if (!s || CFGetTypeID(s) != CFStringGetTypeID() || !CFStringGetCString(s, v, sizeof v, kCFStringEncodingUTF8))
        snprintf(v, sizeof v, "%s", LRH_VERSION);
    return v;
}
void plat_log_open(void) {   /* ~/Library/Logs/LiveRemote/helper.log, kept small: a fresh one when over 1 MB */
    if (isatty(2)) return;
    const char *home = getenv("HOME");
    char d[1024], f[1100], old[1100];
    snprintf(d, sizeof d, "%s/Library/Logs/LiveRemote", home ? home : "/tmp");
    mkdir(d, 0755);
    snprintf(f, sizeof f, "%s/helper.log", d); snprintf(old, sizeof old, "%s/helper.old.log", d);
    struct stat sb;
    if (stat(f, &sb) == 0 && sb.st_size > (1 << 20)) rename(f, old);
    if (freopen(f, "a", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
}
const char *plat_state_dir(void) {
    static char p[1024];
    if (!p[0]) { const char *home = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/live-remote", home ? home : "/tmp"); }
    return p;
}
const char *plat_status_path(void) { static char p[1024]; return p[0] ? p : support_file("helper-status.json", p, sizeof p); }
const char *plat_config_path(void) { static char p[1024]; return p[0] ? p : support_file("settings.json", p, sizeof p); }

/* ---- Live ---- */
int plat_live_running(void) {   /* a Live.app's main binary is running (any Live 12 edition) */
    static pid_t pids[4096];
    int n = proc_listallpids(pids, sizeof pids);
    for (int i = 0; i < n; i++) {
        char path[PROC_PIDPATHINFO_MAXSIZE];
        if (pids[i] <= 0 || proc_pidpath(pids[i], path, sizeof path) <= 0) continue;
        size_t l = strlen(path);
        if (l > 20 && !strcmp(path + l - 20, "/Contents/MacOS/Live") && strstr(path, "Ableton Live")) return 1;
    }
    return 0;
}

/* ---- MIDI ---- */
static MIDIClientRef midi_client;
static MIDIEndpointRef pads_src, dev_src, dev_dst;
static void dev_read(const MIDIPacketList *pl, void *a, void *b) { (void)pl; (void)a; (void)b; }   /* Push2's output: dropped */
int plat_midi_open(void) {
    if (MIDIClientCreate(CFSTR("Live Remote"), NULL, NULL, &midi_client)) return -1;
    if (MIDISourceCreate(midi_client, CFSTR("Live Remote"), &pads_src)) return -1;
    /* one identity per port across restarts of this helper: otherwise every restart is a new port to CoreMIDI and
     * Live stays bound to the old one (notes go nowhere until Live is restarted) */
    MIDIObjectSetIntegerProperty(pads_src, kMIDIPropertyUniqueID, (SInt32)0x4C52504D);   /* "LRPM" */
    /* the stock Push2 surface's ports (Live loads it only with both set): nothing is ever sent on the source, and
     * what Live sends to the destination is dropped, so nothing can loop */
    if (MIDISourceCreate(midi_client, CFSTR("Live Remote Devices"), &dev_src) == 0)
        MIDIObjectSetIntegerProperty(dev_src, kMIDIPropertyUniqueID, (SInt32)0x4C524449);   /* "LRDI" */
    if (MIDIDestinationCreate(midi_client, CFSTR("Live Remote Devices"), dev_read, NULL, &dev_dst) == 0)
        MIDIObjectSetIntegerProperty(dev_dst, kMIDIPropertyUniqueID, (SInt32)0x4C52444F);   /* "LRDO" */
    return 0;
}
void plat_midi_send(const uint8_t *b, int n) {
    Byte buf[256]; MIDIPacketList *pl = (MIDIPacketList *)buf;
    MIDIPacket *p = MIDIPacketListInit(pl);
    p = MIDIPacketListAdd(pl, sizeof buf, p, mach_absolute_time(), (ByteCount)n, b);   /* stamped now, like a driver */
    if (p) MIDIReceived(pads_src, pl);
}

/* ---- Live's real-time channel: the client file in $TMPDIR, RTSync at offset 304 (pthread mutex +0x00, condition
 * the receiver waits on +0x40, condition the sender waits on +0x70, notification bytes +0xa0..0xa3, receiver-gone
 * +0xa4, receiver-waiting +0xa5) ---- */
#define RTSYNC 304
static void client_path(const char *client, char *path, size_t n) {
    const char *tmp = getenv("TMPDIR");
    snprintf(path, n, "%s/%s", tmp ? tmp : "/tmp", client);
}
int plat_rt_client_ident(const char *client, uint64_t *ident) {
    char path[1024]; client_path(client, path, sizeof path);
    struct stat sb;
    if (stat(path, &sb)) return -1;
    *ident = (uint64_t)sb.st_ino;
    return 0;
}
int plat_rt_map_client(const char *client, plat_rt_map *m) {
    char path[1024]; client_path(client, path, sizeof path);
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;
    struct stat sb; fstat(fd, &sb);
    void *p = sb.st_size > RTSYNC + 0x100 ? mmap(NULL, (size_t)sb.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (p == MAP_FAILED) return -1;
    m->base = p; m->len = (size_t)sb.st_size; m->ident = (uint64_t)sb.st_ino;
    return 0;
}
void plat_rt_unmap(plat_rt_map *m) { if (m->base) munmap(m->base, m->len); m->base = NULL; m->len = 0; }
int plat_rt_join(plat_rt_map *m) {
    uint8_t *s = m->base + RTSYNC;
    if (pthread_mutex_lock((pthread_mutex_t *)s)) return -1;
    s[0xa4] = 0; s[0xa5] = 0;   /* a receiver is here */
    pthread_mutex_unlock((pthread_mutex_t *)s);
    return 0;
}
void plat_rt_leave(plat_rt_map *m) {
    uint8_t *s = m->base + RTSYNC;
    pthread_mutex_lock((pthread_mutex_t *)s); s[0xa4] = 1; pthread_cond_broadcast((pthread_cond_t *)(s + 0x70)); pthread_mutex_unlock((pthread_mutex_t *)s);
}
/* Live's notification byte +0xa0 asks the receiver to go: Live is quitting (or ending the client) and joins its sync
 * thread only once the receiver has left: a receiver that stays makes Live hang at quit. */
int plat_rt_wait_frame(plat_rt_map *m, int *leave) {
    uint8_t *s = m->base + RTSYNC;
    pthread_mutex_t *mx = (pthread_mutex_t *)s;
    if (pthread_mutex_lock(mx)) return 0;
    s[0xa5] = 1;
    pthread_cond_broadcast((pthread_cond_t *)(s + 0x70));
    struct timeval tv; gettimeofday(&tv, NULL);
    struct timespec ts = {tv.tv_sec, (tv.tv_usec + 100000) * 1000L};
    while (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    int r = pthread_cond_timedwait((pthread_cond_t *)(s + 0x40), mx, &ts);
    s[0xa5] = 0;
    if (s[0xa0] == 1) *leave = 1;
    pthread_mutex_unlock(mx);
    return r == 0;
}

/* ---- audio files ---- */
struct plat_audio { ExtAudioFileRef ext; AudioFileID afid; int fd; int ch; };
static OSStatus fd_read(void *c, SInt64 pos, UInt32 n, void *buf, UInt32 *got) {
    ssize_t r = pread(((struct plat_audio *)c)->fd, buf, n, pos);
    if (r < 0) { *got = 0; return kAudioFilePositionError; }
    *got = (UInt32)r;
    return noErr;
}
static SInt64 fd_size(void *c) { struct stat sb; return fstat(((struct plat_audio *)c)->fd, &sb) ? 0 : sb.st_size; }
static AudioFileTypeID type_hint(const char *path) {
    const char *e = strrchr(path, '.');
    if (!e) return 0;
    static const struct { const char *ext; AudioFileTypeID t; } map[] = {
        {".wav", kAudioFileWAVEType}, {".wave", kAudioFileWAVEType}, {".aif", kAudioFileAIFFType}, {".aiff", kAudioFileAIFFType},
        {".aifc", kAudioFileAIFCType}, {".mp3", kAudioFileMP3Type}, {".m4a", kAudioFileM4AType}, {".mp4", kAudioFileMPEG4Type},
        {".aac", kAudioFileAAC_ADTSType}, {".caf", kAudioFileCAFType}, {".flac", kAudioFileFLACType}};
    for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (!strcasecmp(e, map[i].ext)) return map[i].t;
    return 0;
}
plat_audio *plat_audio_open(const char *path, int fd, plat_audio_info *info) {
    plat_audio *a = calloc(1, sizeof *a);
    if (!a) { if (fd >= 0) close(fd); return NULL; }
    a->fd = fd;
    OSStatus e;
    if (fd >= 0) {   /* the file Live opened: read through the descriptor, no path is opened here */
        e = AudioFileOpenWithCallbacks(a, fd_read, NULL, fd_size, NULL, type_hint(path), &a->afid);
        if (e) e = AudioFileOpenWithCallbacks(a, fd_read, NULL, fd_size, NULL, 0, &a->afid);
        if (!e) e = ExtAudioFileWrapAudioFileID(a->afid, false, &a->ext);
    } else {
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
        e = ExtAudioFileOpenURL(url, &a->ext);
        CFRelease(url);
    }
    if (e || !a->ext) { plat_audio_close(a); return NULL; }
    AudioStreamBasicDescription in; UInt32 sz = sizeof in;
    ExtAudioFileGetProperty(a->ext, kExtAudioFileProperty_FileDataFormat, &sz, &in);
    SInt64 frames = 0; sz = sizeof frames;
    ExtAudioFileGetProperty(a->ext, kExtAudioFileProperty_FileLengthFrames, &sz, &frames);
    AudioStreamBasicDescription cl = {0};
    cl.mSampleRate = in.mSampleRate; cl.mFormatID = kAudioFormatLinearPCM;
    cl.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    cl.mChannelsPerFrame = in.mChannelsPerFrame ? in.mChannelsPerFrame : 1;
    cl.mBitsPerChannel = 32; cl.mBytesPerFrame = cl.mBytesPerPacket = 4 * cl.mChannelsPerFrame; cl.mFramesPerPacket = 1;
    if (ExtAudioFileSetProperty(a->ext, kExtAudioFileProperty_ClientDataFormat, sizeof cl, &cl)) { plat_audio_close(a); return NULL; }
    a->ch = (int)cl.mChannelsPerFrame;
    info->rate = in.mSampleRate; info->channels = a->ch; info->frames = frames;
    return a;
}
long plat_audio_read(plat_audio *a, float *pcm, uint32_t frames) {
    AudioBufferList bl; bl.mNumberBuffers = 1; bl.mBuffers[0].mNumberChannels = (UInt32)a->ch;
    bl.mBuffers[0].mDataByteSize = frames * 4 * (UInt32)a->ch; bl.mBuffers[0].mData = pcm;
    UInt32 got = frames;
    if (ExtAudioFileRead(a->ext, &got, &bl)) return -1;
    return (long)got;
}
void plat_audio_close(plat_audio *a) {
    if (!a) return;
    if (a->ext) ExtAudioFileDispose(a->ext);
    if (a->afid) AudioFileClose(a->afid);
    if (a->fd >= 0) close(a->fd);
    free(a);
}
void plat_fd_close(int fd) { if (fd >= 0) close(fd); }

/* ---- the file channel: a Unix datagram socket the script sends "wave ..." lines on, each with the file Live opened
 * (SCM_RIGHTS). macOS asks the user before a background helper reads files in Documents, Desktop, Music or on another
 * volume; a file opened by Live needs no permission of ours. ---- */
static plat_fd_fn fd_fn;
static int fd_sock = -1;
static void *fd_loop(void *arg) {
    (void)arg;
    while (!lrh_quit) {
        char text[4200]; char cbuf[CMSG_SPACE(sizeof(int))];
        struct iovec iov = {text, sizeof text - 1};
        struct msghdr mh; memset(&mh, 0, sizeof mh);
        mh.msg_iov = &iov; mh.msg_iovlen = 1; mh.msg_control = cbuf; mh.msg_controllen = sizeof cbuf;
        ssize_t r = recvmsg(fd_sock, &mh, 0);
        if (r < 0) { if (errno != EAGAIN && errno != EINTR) plat_sleep_us(100000); continue; }
        int fd = -1;
        for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
        text[r] = 0;
        fd_fn(text, fd);
    }
    return NULL;
}
int plat_fd_channel_start(plat_fd_fn fn) {
    char path[1024]; support_file("files.sock", path, sizeof path);
    struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a.sun_path) return -1;
    strcpy(a.sun_path, path);
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    unlink(path);   /* a stale one: this helper owns the UDP ports, so no other helper runs */
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    chmod(path, 0600);
    struct timeval tv = {1, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    fd_sock = s; fd_fn = fn;
    return plat_thread(fd_loop, NULL);
}

/* ---- pictures ---- */
static CGImageRef decode(const char *path, long off, long len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (len <= 0) { fseek(f, 0, SEEK_END); len = ftell(f) - off; }
    if (len <= 0 || len > (64 << 20) || fseek(f, off, SEEK_SET)) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)len);
    size_t got = b ? fread(b, 1, (size_t)len, f) : 0;
    fclose(f);
    if (got != (size_t)len) { free(b); return NULL; }
    CFDataRef d = CFDataCreate(NULL, b, len); free(b);
    CGImageSourceRef src = CGImageSourceCreateWithData(d, NULL); CFRelease(d);
    if (!src) return NULL;
    CGImageRef img = CGImageSourceGetCount(src) ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
    CFRelease(src);
    return img;
}
int plat_image_render(const char *path, long off, long len, const char *mode, double bw, double bh, double scale,
                      double max_bytes, uint32_t *w_out, uint32_t *h_out, float *s_out, uint8_t **rgba) {
    CGImageRef img = decode(path, off, len);
    if (!img) return -1;
    double nw = (double)CGImageGetWidth(img), nh = (double)CGImageGetHeight(img);
    double dw = nw, dh = nh;                            /* the picture's rectangle in device px */
    double cw = nw, ch = nh;                            /* the part of it shown (none: cut to the box) */
    if (!strcmp(mode, "fill")) { dw = cw = bw; dh = ch = bh; }
    else if (!strcmp(mode, "fit")) { double s = bw / nw < bh / nh ? bw / nw : bh / nh; dw = cw = nw * s; dh = ch = nh * s; }
    else if (!strcmp(mode, "none")) { cw = nw < bw ? nw : bw; ch = nh < bh ? nh : bh; }
    /* pixels per device px: the MPC's largest panel, never more than the picture has */
    double s = scale, sx = nw / dw, sy = nh / dh;
    if (s > sx) s = sx;
    if (s > sy) s = sy;
    if (s <= 0) s = 1;
    if (cw * s * ch * s * 4 > max_bytes) s = sqrt(max_bytes / 4.0 / (cw * ch));
    int pw = (int)ceil(cw * s - 1e-6), ph = (int)ceil(ch * s - 1e-6);
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    uint8_t *px = calloc((size_t)pw * ph, 4);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef cx = px ? CGBitmapContextCreate(px, pw, ph, 8, (size_t)pw * 4, cs, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big) : NULL;
    CGColorSpaceRelease(cs);
    if (!cx) { free(px); CGImageRelease(img); return -1; }
    CGContextSetInterpolationQuality(cx, kCGInterpolationHigh);
    /* CoreGraphics counts y from the bottom: the picture's top left at the context's top left */
    CGContextDrawImage(cx, CGRectMake(0, ph - dh * s, dw * s, dh * s), img);
    CGContextRelease(cx); CGImageRelease(img);
    *w_out = (uint32_t)pw; *h_out = (uint32_t)ph; *s_out = (float)s; *rgba = px;
    return 0;
}

/* ---- folders ---- */
struct plat_dir { DIR *d; char path[1024]; };
plat_dir *plat_dir_open(const char *path) {
    DIR *d = opendir(path);
    if (!d) return NULL;
    plat_dir *p = calloc(1, sizeof *p);
    if (!p) { closedir(d); return NULL; }
    p->d = d; snprintf(p->path, sizeof p->path, "%s", path);
    return p;
}
const char *plat_dir_next(plat_dir *d, int *is_dir, int *is_link) {
    struct dirent *e;
    while ((e = readdir(d->d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        *is_link = e->d_type == DT_LNK; *is_dir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN) {   /* some file systems do not say: ask */
            char full[2048]; struct stat sb;
            snprintf(full, sizeof full, "%s/%s", d->path, e->d_name);
            if (lstat(full, &sb) == 0) { *is_link = S_ISLNK(sb.st_mode); *is_dir = S_ISDIR(sb.st_mode); }
        }
        return e->d_name;
    }
    return NULL;
}
void plat_dir_close(plat_dir *d) { if (d) { closedir(d->d); free(d); } }
int plat_file_info(const char *path, int64_t *size, int64_t *mtime_ns, int *is_dir) {
    struct stat sb;
    if (stat(path, &sb)) return -1;
    if (size) *size = (int64_t)sb.st_size;
    if (mtime_ns) *mtime_ns = (int64_t)sb.st_mtimespec.tv_sec * 1000000000 + sb.st_mtimespec.tv_nsec;
    if (is_dir) *is_dir = S_ISDIR(sb.st_mode);
    return 0;
}
int plat_mkdir(const char *path) { return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1; }
const char *plat_home(void) { const char *h = getenv("HOME"); return h ? h : "/tmp"; }

/* the NKS presets Komplete Kontrol's database lists (its own files and every vendor's it found) and its content folders
 * it has not read yet (fn gets those as folders), read with the system's sqlite3 (immutable: never a lock on a database
 * another program uses); its paths are "Volume:a:b:name" */
static int nks_path(const char *hfs, char *path, size_t np) {   /* "Volume:a:b:name" -> /Volumes/Volume/a/b/name */
    const char *colon = strchr(hfs, ':');   /* the volume, then the folders */
    if (!colon) return 0;
    size_t o = (size_t)snprintf(path, np, "/Volumes/%.*s/", (int)(colon - hfs), hfs);
    if (o >= np) return 0;
    for (const char *s = colon + 1; *s && o + 1 < np; s++) path[o++] = *s == ':' ? '/' : *s == '/' ? ':' : *s;
    while (o > 1 && path[o - 1] == '/') o--;
    path[o] = 0;
    return 1;
}
static void nks_query(const char *uri, const char *sql, int is_dir, void (*fn)(const char *, int, void *), void *arg, int *n) {
    char cmd[2400];
    snprintf(cmd, sizeof cmd, "/usr/bin/sqlite3 -readonly -noheader 'file:%s?immutable=1' \"%s\" 2>/dev/null", uri, sql);
    FILE *f = popen(cmd, "r");
    if (!f) return;
    char line[3000], path[3200];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!nks_path(line, path, sizeof path)) continue;
        fn(path, is_dir, arg); (*n)++;
    }
    pclose(f);
}
static int sql_uri(const char *path, char *uri, size_t n) {   /* a file: URI's path (spaces escaped); 0: a quote in it */
    size_t k = 0;
    for (const char *s = path; *s && k + 4 < n; s++) k += (size_t)(*s == ' ' ? snprintf(uri + k, n - k, "%%20") : *s == '%' ? snprintf(uri + k, n - k, "%%25") : snprintf(uri + k, n - k, "%c", *s));
    uri[k < n ? k : n - 1] = 0;
    return !strchr(uri, '\'') && !strchr(uri, '"') && !strchr(uri, '`') && !strchr(uri, '$') && !strchr(uri, '\\');
}
static const char *nks_db(char *db, size_t n) {
    snprintf(db, n, "%s/Library/Application Support/Native Instruments/Komplete Kontrol/komplete.db3", plat_home());
    return db;
}
int plat_nks_files(void (*fn)(const char *path, int is_dir, void *arg), void *arg) {
    char db[1200], uri[1600];
    nks_db(db, sizeof db);
    if (access(db, R_OK) || access("/usr/bin/sqlite3", X_OK)) return 0;
    if (!sql_uri(db, uri, sizeof uri)) return 0;
    int n = 0;
    nks_query(uri, "select file_name from k_sound_info where file_ext in ('nksf', 'nksfx')", 0, fn, arg, &n);
    nks_query(uri, "select p.path from k_content_path p where not exists "
                   "(select 1 from k_sound_info s where s.content_path_id = p.id)", 1, fn, arg, &n);
    return n;
}

/* a query on a copy of a database another program keeps open: the database and its write-ahead log are copied (the
 * newest changes are in the log) and the copy is read, so the original is never opened, never locked, never written.
 * attach: a database read in place as "k" (immutable: one that does not change while it is read), or NULL. */
static int copy_file(const char *from, const char *to) {
    FILE *a = fopen(from, "rb");
    if (!a) return -1;
    FILE *b = fopen(to, "wb");
    if (!b) { fclose(a); return -1; }
    char buf[65536]; size_t got; int bad = 0;
    while ((got = fread(buf, 1, sizeof buf, a)) > 0) if (fwrite(buf, 1, got, b) != got) { bad = 1; break; }
    bad |= ferror(a);
    fclose(a);
    if (fclose(b)) bad = 1;
    return bad ? -1 : 0;
}
int plat_sqlite_rows(const char *db, const char *attach, const char *sql, void (*fn)(char *line, void *arg), void *arg) {
    if (access(db, R_OK) || access("/usr/bin/sqlite3", X_OK) || strchr(sql, '"') || strchr(sql, '`') || strchr(sql, '$') || strchr(sql, '\\'))
        return -1;
    char dir[1200], copy[1300], from[1300], to[1400], cmd[6000], uri[1600] = "";
    snprintf(dir, sizeof dir, "%s/presets/rate", plat_state_dir());
    plat_mkdir(dir);
    snprintf(copy, sizeof copy, "%s/copy.db", dir);
    snprintf(to, sizeof to, "%s-wal", copy); remove(to);
    snprintf(to, sizeof to, "%s-shm", copy); remove(to);
    if (copy_file(db, copy)) { remove(copy); return -1; }
    snprintf(from, sizeof from, "%s-wal", db); snprintf(to, sizeof to, "%s-wal", copy);
    if (!access(from, R_OK) && copy_file(from, to)) remove(to);   /* (no log: the database alone is whole) */
    if (attach && (access(attach, R_OK) || !sql_uri(attach, uri, sizeof uri))) attach = NULL;
    if (attach) snprintf(cmd, sizeof cmd, "/usr/bin/sqlite3 -noheader -list -separator '\t' '%s' \"attach 'file:%s?immutable=1' as k; %s\" 2>/dev/null", copy, uri, sql);
    else snprintf(cmd, sizeof cmd, "/usr/bin/sqlite3 -noheader -list -separator '\t' '%s' \"%s\" 2>/dev/null", copy, sql);
    int n = -1;
    if (!strchr(copy, '\'')) {
        FILE *f = popen(cmd, "r");
        if (f) {
            char line[4096]; n = 0;
            while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; fn(line, arg); n++; }
            if (pclose(f)) n = n ? n : -1;
        }
    }
    remove(copy);
    snprintf(to, sizeof to, "%s-wal", copy); remove(to);
    snprintf(to, sizeof to, "%s-shm", copy); remove(to);
    return n;
}
/* the presets Native Instruments' browsers mark as favourites (Shared/favorites.db3, the ids the NKS database gives
 * its presets) */
struct nks_fav { void (*fn)(const char *, void *); void *arg; };
static void nks_fav_line(char *line, void *arg) {
    struct nks_fav *a = arg; char path[3200];
    if (nks_path(line, path, sizeof path)) a->fn(path, a->arg);
}
int plat_nks_favourites(void (*fn)(const char *path, void *arg), void *arg) {
    char fav[1200], db[1200];
    snprintf(fav, sizeof fav, "%s/Library/Application Support/Native Instruments/Shared/favorites.db3", plat_home());
    nks_db(db, sizeof db);
    if (access(db, R_OK)) return 0;
    struct nks_fav a = {fn, arg};
    return plat_sqlite_rows(fav, db, "select s.file_name from k.k_sound_info s join favorites f on f.id = s.favorite_id "
                                     "where s.file_ext in ('nksf', 'nksfx')", nks_fav_line, &a);
}
void plat_real_path(const char *path, char *out, size_t n) {
    char real[PATH_MAX];
    snprintf(out, n, "%s", realpath(path, real) ? real : path);
}

int plat_asks_permission(const char *path) {
    char real[PATH_MAX];
    if (!realpath(path, real)) snprintf(real, sizeof real, "%s", path);   /* (a link onto another volume counts as there) */
    if (!strncmp(real, "/Volumes/", 9)) return 1;
    static const char *const homes[] = {"Documents", "Desktop", "Downloads", "Library/Mobile Documents"};
    for (int i = 0; i < 4; i++) {
        char d[1200]; snprintf(d, sizeof d, "%s/%s", plat_home(), homes[i]);
        size_t l = strlen(d);
        if (!strncmp(real, d, l) && (real[l] == '/' || !real[l])) return 1;
    }
    return 0;
}
