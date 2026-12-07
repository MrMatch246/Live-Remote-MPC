/* plat_win.c: the helper's Windows layer (helper/core/plat.h). Status: the portable core builds against it and its
 * network, threads, places and Live detection are complete; MIDI, Live's real-time sync, audio decoding and pictures
 * are the parts that need a Windows machine to finish (helper/win/README.md has the plan and the findings). Each of
 * them fails cleanly here, so the helper runs with what works (the network relay for the script, which is all the
 * MPC needs for everything except the pads, device images, waveforms and Max panels). */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include "../core/lrh.h"

/* ---- time, threads, locks ---- */
double plat_now(void) {
    FILETIME ft; GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (double)(u.QuadPart - 116444736000000000ULL) / 1e7;   /* 100 ns since 1601 -> s since 1970 */
}
void plat_sleep_us(long us) {
    /* Sleep's granularity is the timer tick (1 - 15.6 ms); a waitable high-resolution timer gets close to us */
    HANDLE t = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!t) { Sleep((DWORD)((us + 999) / 1000)); return; }
    LARGE_INTEGER due; due.QuadPart = -(LONGLONG)us * 10;
    SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}
struct thread_arg { void *(*fn)(void *); void *arg; };
static DWORD WINAPI thread_main(LPVOID p) { struct thread_arg a = *(struct thread_arg *)p; free(p); a.fn(a.arg); return 0; }
int plat_thread(void *(*fn)(void *), void *arg) {
    struct thread_arg *a = malloc(sizeof *a);
    if (!a) return -1;
    a->fn = fn; a->arg = arg;
    HANDLE h = CreateThread(NULL, 0, thread_main, a, 0, NULL);
    if (!h) { free(a); return -1; }
    CloseHandle(h);
    return 0;
}
struct plat_lock { CRITICAL_SECTION cs; };
plat_lock *plat_lock_new(void) { plat_lock *l = calloc(1, sizeof *l); InitializeCriticalSection(&l->cs); return l; }
void plat_lock_take(plat_lock *l) { EnterCriticalSection(&l->cs); }
void plat_lock_give(plat_lock *l) { LeaveCriticalSection(&l->cs); }

/* ---- UDP ---- */
int plat_net_init(void) { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) ? -1 : 0; }
plat_sock plat_udp_bind(uint32_t addr, int port, int rcv_timeout_ms, int rcvbuf) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return -1;
    BOOL excl = TRUE;   /* Windows lets a second socket share a port unless the first one asks for it exclusively */
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(addr);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { closesocket(s); return -1; }
    if (rcv_timeout_ms > 0) { DWORD ms = (DWORD)rcv_timeout_ms; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms); }
    if (rcvbuf > 0) setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvbuf, sizeof rcvbuf);
    /* a datagram the other side refused (ICMP port unreachable) makes the next recv fail on Windows: ignore those */
    BOOL off = FALSE; DWORD n = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &n, NULL, NULL);
    return (plat_sock)s;
}
int plat_udp_send(plat_sock s, uint32_t addr, int port, const void *b, size_t n) {
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons((u_short)port); to.sin_addr.s_addr = htonl(addr);
    int r = sendto((SOCKET)s, (const char *)b, (int)n, 0, (struct sockaddr *)&to, sizeof to);
    return r == SOCKET_ERROR ? -WSAGetLastError() : 0;
}
long plat_udp_recv(plat_sock s, void *b, size_t n, uint32_t *from_addr, int *from_port) {
    struct sockaddr_in from; int fl = sizeof from;
    int r = recvfrom((SOCKET)s, (char *)b, (int)n, 0, (struct sockaddr *)&from, &fl);
    if (r == SOCKET_ERROR) return -1;
    if (from_addr) *from_addr = ntohl(from.sin_addr.s_addr);
    if (from_port) *from_port = ntohs(from.sin_port);
    return r;
}
int plat_ip_parse(const char *s, uint32_t *addr) {
    struct in_addr a;
    if (inet_pton(AF_INET, s, &a) != 1) return -1;
    *addr = ntohl(a.s_addr);
    return 0;
}
void plat_ip_str(uint32_t addr, char *out, size_t n) { struct in_addr a; a.s_addr = htonl(addr); inet_ntop(AF_INET, &a, out, n); }
int plat_err_busy(int err) { return err == WSAEWOULDBLOCK || err == WSAENOBUFS || err == WSAEINTR; }
const char *plat_errstr(int err) {
    static char b[256];
    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)err, 0, b, sizeof b, NULL))
        snprintf(b, sizeof b, "error %d", err);
    b[strcspn(b, "\r\n")] = 0;
    return b;
}

/* ---- places: %APPDATA%\LiveRemote; the script's state where Python's expanduser("~/.config/live-remote") is ---- */
static const char *env_dir(const char *var, const char *sub, char *buf, size_t n) {
    const char *base = getenv(var);
    snprintf(buf, n, "%s\\%s", base ? base : ".", sub);
    CreateDirectoryA(buf, NULL);
    return buf;
}
const char *plat_state_dir(void) {
    static char p[MAX_PATH * 2];
    if (!p[0]) { char c[MAX_PATH * 2]; env_dir("USERPROFILE", ".config", c, sizeof c); env_dir("USERPROFILE", ".config\\live-remote", p, sizeof p); }
    return p;
}
static const char *support(const char *name, char *buf, size_t n) {
    char d[MAX_PATH * 2]; env_dir("APPDATA", "LiveRemote", d, sizeof d);
    snprintf(buf, n, "%s\\%s", d, name);
    return buf;
}
const char *plat_version(void) {   /* VERSION beside the program (written by the installer) */
    static char v[128];
    if (v[0]) return v;
    char exe[MAX_PATH * 2]; DWORD n = GetModuleFileNameA(NULL, exe, sizeof exe);
    char *sl = n ? strrchr(exe, '\\') : NULL;
    snprintf(v, sizeof v, "%s", LRH_VERSION);
    if (sl) {
        strcpy(sl + 1, "VERSION");
        FILE *f = fopen(exe, "r");
        if (f) { if (fgets(v, sizeof v, f)) v[strcspn(v, "\r\n")] = 0; fclose(f); }
    }
    return v;
}
void plat_log_open(void) {
    char f[MAX_PATH * 2];
    if (_isatty(2)) return;
    support("helper.log", f, sizeof f);
    freopen(f, "a", stderr);
}
const char *plat_status_path(void) { static char p[MAX_PATH * 2]; return p[0] ? p : support("helper-status.json", p, sizeof p); }
const char *plat_config_path(void) { static char p[MAX_PATH * 2]; return p[0] ? p : support("settings.json", p, sizeof p); }

/* ---- Live: "Ableton Live 12 Suite.exe" and the other editions ---- */
int plat_live_running(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof pe;
    int found = 0;
    for (BOOL ok = Process32First(snap, &pe); ok && !found; ok = Process32Next(snap, &pe))
        if (!_strnicmp(pe.szExeFile, "Ableton Live 12", 15)) found = 1;
    CloseHandle(snap);
    return found;
}

/* ---- MIDI: Windows has no virtual ports in its classic API. Plan (README): Windows MIDI Services app-to-app
 * endpoints (Windows 11 25H2+, C++/WinRT, in plat_win_midi.cpp), else loopMIDI ports the user creates. ---- */
int plat_midi_open(void) { return -1; }
void plat_midi_send(const uint8_t *b, int n) { (void)b; (void)n; }

/* ---- Live's real-time channel: the client file is mapped like on macOS (boost.interprocess managed_mapped_file);
 * its sync uses boost's spin emulation on Windows (spin_mutex: u32 0/1; spin_condition: spin_mutex m_enter_mut,
 * u32 m_command (0 sleep, 1 notify one, 2 notify all), u32 m_num_waiters). The offsets inside Live's RTSync are
 * not known on Windows; so the receiver does not join (no device images, everything else works). ---- */
static void client_path(const char *client, char *path, size_t n) {
    char tmp[MAX_PATH]; DWORD l = GetTempPathA(sizeof tmp, tmp);
    snprintf(path, n, "%s%s", l ? tmp : ".\\", client);
}
int plat_rt_client_ident(const char *client, uint64_t *ident) {
    char path[MAX_PATH * 2]; client_path(client, path, sizeof path);
    HANDLE f = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    BY_HANDLE_FILE_INFORMATION fi; BOOL ok = GetFileInformationByHandle(f, &fi);
    CloseHandle(f);
    if (!ok) return -1;
    *ident = (uint64_t)fi.nFileIndexHigh << 32 | fi.nFileIndexLow;
    return 0;
}
int plat_rt_map_client(const char *client, plat_rt_map *m) {
    char path[MAX_PATH * 2]; client_path(client, path, sizeof path);
    HANDLE f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz; BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileSizeEx(f, &sz) || !GetFileInformationByHandle(f, &fi)) { CloseHandle(f); return -1; }
    HANDLE map = CreateFileMappingA(f, NULL, PAGE_READWRITE, 0, 0, NULL);
    CloseHandle(f);
    if (!map) return -1;
    void *p = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    CloseHandle(map);
    if (!p) return -1;
    m->base = p; m->len = (size_t)sz.QuadPart; m->ident = (uint64_t)fi.nFileIndexHigh << 32 | fi.nFileIndexLow;
    return 0;
}
void plat_rt_unmap(plat_rt_map *m) { if (m->base) UnmapViewOfFile(m->base); m->base = NULL; m->len = 0; }

/* boost::interprocess spin primitives (sync/spin/mutex.hpp, condition.hpp), for the receiver once RTSync's layout
 * is known; kept here so the port starts from tested code (the macOS build runs them through the same unit tests). */
typedef struct { volatile LONG s; } spin_mutex;
typedef struct { spin_mutex enter; volatile LONG command; volatile LONG waiters; } spin_condition;
void lrh_spin_lock(spin_mutex *m) {
    for (int k = 0; InterlockedExchange(&m->s, 1) != 0; k++) { if (k < 32) YieldProcessor(); else if (k & 1) SwitchToThread(); else Sleep(0); }
}
void lrh_spin_unlock(spin_mutex *m) { InterlockedExchange(&m->s, 0); }
void lrh_spin_notify_all(spin_condition *c) {
    lrh_spin_lock(&c->enter);
    if (c->waiters == 0) { lrh_spin_unlock(&c->enter); return; }
    InterlockedExchange(&c->command, 2);   /* m_enter_mut stays locked: the waiters hand it back */
}
int plat_rt_join(plat_rt_map *m) { (void)m; return -1; }
void plat_rt_leave(plat_rt_map *m) { (void)m; }
int plat_rt_wait_frame(plat_rt_map *m, int *leave) { (void)m; (void)leave; plat_sleep_us(16000); return 0; }

/* ---- audio files (plan: Media Foundation's source reader, float PCM) and pictures (plan: WIC) ---- */
plat_audio *plat_audio_open(const char *path, int fd, plat_audio_info *info) { (void)path; (void)fd; (void)info; return NULL; }
long plat_audio_read(plat_audio *a, float *pcm, uint32_t frames) { (void)a; (void)pcm; (void)frames; return -1; }
void plat_audio_close(plat_audio *a) { (void)a; }
void plat_fd_close(int fd) { (void)fd; }
/* Windows asks no permission for reading the user's files: the script sends paths on the UDP port */
int plat_fd_channel_start(plat_fd_fn fn) { (void)fn; return -1; }
int plat_image_render(const char *path, long off, long len, const char *mode, double bw, double bh, double scale,
                      double max_bytes, uint32_t *w, uint32_t *h, float *s, uint8_t **rgba) {
    (void)path; (void)off; (void)len; (void)mode; (void)bw; (void)bh; (void)scale; (void)max_bytes; (void)w; (void)h; (void)s; (void)rgba;
    return -1;
}

/* ---- folders: the plug-in preset index is not built on Windows yet ---- */
plat_dir *plat_dir_open(const char *path) { (void)path; return NULL; }
const char *plat_dir_next(plat_dir *d, int *is_dir, int *is_link) { (void)d; *is_dir = *is_link = 0; return NULL; }
void plat_dir_close(plat_dir *d) { (void)d; }
int plat_file_info(const char *path, int64_t *size, int64_t *mtime_ns, int *is_dir) { (void)path; (void)size; (void)mtime_ns; (void)is_dir; return -1; }
int plat_mkdir(const char *path) { return CreateDirectoryA(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS ? 0 : -1; }
const char *plat_home(void) { const char *h = getenv("USERPROFILE"); return h ? h : "C:\\"; }
int plat_nks_files(void (*fn)(const char *path, int is_dir, void *arg), void *arg) { (void)fn; (void)arg; return 0; }
int plat_asks_permission(const char *path) { (void)path; return 0; }
int plat_sqlite_rows(const char *db, const char *attach, const char *sql, void (*fn)(char *line, void *arg), void *arg) {
    (void)db; (void)attach; (void)sql; (void)fn; (void)arg; return -1;
}
int plat_nks_favourites(void (*fn)(const char *path, void *arg), void *arg) { (void)fn; (void)arg; return 0; }
void plat_real_path(const char *path, char *out, size_t n) { snprintf(out, n, "%s", path); }
