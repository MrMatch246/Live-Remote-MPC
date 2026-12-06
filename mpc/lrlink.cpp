// lrlink: the MPC as a Link Audio peer. Joins the Link session, lists the audio channels the peers offer (Live: every
// track with an audio output, and Main) and plays one of them on the MPC's own sound card (44.1 kHz, its only rate).
// Runs beside lrmpc (started by lrmpc.sh), which drives it over localhost:
//   commands to 47812:  on | off | ch <channel name> | buf <ms> (0: automatic)
//   development builds only (LR_DEV, mpc/build_audio.sh --dev):
//                       cap <seconds>   capture for audio measurements (below)
//                       test buf <ms>   a buffer target that lrmpc's setting does not replace (0: back to it)
//                       test drop <n>   throw away every nth chunk, as if lost (0: off)
//   status to 47811, twice a second:
//     AU <on> <playing> <peers> <buffer ms> <lowest fill ms> <dropouts> <channel>
//     CH <channel name>   (one line per channel offered)
//     AS <key=value ...>  (receiver statistics; lrmpc shows target=, the buffer in use)
// Once a second the same statistics go to /tmp/lrlink.log, and as they happen: what Link offers under the wanted name
// ("link: peers <n> in|out | <name>=<channel id>@<peer>"), and every (un)subscribe with its reason.
// The channel is followed by its name, not its id: Live gives every channel a new id whenever its Link starts (Live
// restarted, killed and reopened, Link switched off and on), and a source made for an id no one offers stays silent.
//
// The path, from the network to the card:
//  - Link delivers chunks of 16-bit PCM with a sequence number. Each chunk is put at its place in a ring by that number,
//    so a lost chunk leaves a hole instead of shifting everything after it: the hole is concealed (the audio before it,
//    mirrored, fading out), and a chunk that arrives late, while its place has not been played yet, still goes in.
//    Every seam between concealed and real audio is crossfaded. (Over Wi-Fi a few chunks a second arrive after a later
//    one; appending them in arrival order would click at every such seam.)
//  - The card thread (realtime priority) resamples from the sender's rate (Live: 44.1/48/96 kHz) to 44.1 kHz with a
//    64-tap windowed-sinc interpolator. Its step carries a slow rate correction from a PI loop on the averaged buffer
//    fill, which absorbs both clocks' drift: a few hundred ppm at most, slewed, far below audible pitch change (no drops
//    or inserted samples).
//  - A buffer that runs dry fades out over one period and fades in again once refilled; a fill that has grown far past
//    the target (a long network stall that then delivered everything) is crossfaded back to the target. A new buffer
//    setting applies at once the same way (shorter: crossfaded jump; longer: fade out and refill).
//  - Output is 32-bit. Link Audio's PCM is 16-bit, so the sender has already clipped anything above 0 dBFS; what the
//    interpolator adds above full scale (inter-sample peaks) is caught by a lookahead peak limiter just under 0 dBFS that
//    does nothing below it.
//  - The buffer, automatic (buf 0, the default): every chunk's lateness is measured on arrival (its arrival time
//    against the earliest a chunk of its place has arrived, a floor that may rise 0.5 ms/s for the clocks' drift); the
//    largest of each 10 s is kept for 3 minutes, and the target is that largest + 35 ms (what the card thread keeps
//    before it calls the buffer dry: two periods with the resampler's taps, ~21 ms; and the period the fill is measured
//    in), 50..300 ms. It starts at 120 ms and comes down only once a minute has been measured; a larger lateness raises
//    it at once (a dropout: at least 10 ms more); it comes down only after 3 calm minutes. The target moves through the
//    rate loop (no jump and no refill: inaudible), and the backlog of a stall that ended in a dropout is skipped with a
//    crossfade (it would otherwise drain at 0.15 % for minutes).
// Bluetooth headphones (lrbt finds, pairs and connects them; a2dp.c): lrbt hands over the headphones' media socket
// ("bt <mtu> <config>" with the socket, on the abstract unix socket "lrlink-bt"; "bt stop" takes it back). The card
// thread then also encodes every period it plays (after the limiter) to SBC and sends it there, so the card's crystal
// paces the headphones too and switching between them needs no second clock. The MPC's outputs fade out once the
// headphones have played well for BT_MUTE_S, and fade in again at once when the socket stalls (out of range: the queue
// has not moved for a second) or dies (switched off; lrbt is told "gone"); a stall that clears hands back to the
// headphones the same way. The headphones' own buffer (their reported delay, lrbt) comes on top of this one.
// Live: Settings > Link > Audio on, Link on. Built on Ableton's Link SDK (GPLv2); SBC by BlueZ's libsbc (LGPL-2.1+).
//   lrlink [channel] [buffer ms]    standalone: start playing at once (for tests)
// Capture for analysis ("cap <s>"): /tmp/lrcap_in.bin, every chunk as received: f64 arrival s,
// u64 count, i64 ring position it went to (-1: not used), u32 frames, u32 rate, u32 channels, then frames*channels s16;
// /tmp/lrcap_out.raw, what went to the card (s32 stereo, 44.1 kHz); /tmp/lrcap_per.bin, per card period: i64 read
// position, f64 its fraction, f64 step, u32 flags (1 fade out, 2 jump, 4 fade in, 8 playing), u32 0.
#include <ableton/LinkAudio.hpp>

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sound/asound.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <thread>
#include <sys/un.h>
#include <unistd.h>

#include "a2dp.h"

#define DEV "/dev/snd/pcmC1D0p"
static const int RATE = 44100, CH = 2, PERIOD = 441, PERIODS = 4;   // 10 ms periods, 40 ms in the card

static double now_s() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

// ---- ALSA, by ioctl (no libasound on the MPC) ----
static int pcm = -1;
static snd_interval *iv(snd_pcm_hw_params *p, int n) { return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; }
static snd_mask *mk(snd_pcm_hw_params *p, int n) { return &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK]; }
static bool open_pcm() {
    pcm = open(DEV, O_RDWR);
    if (pcm < 0) { perror(DEV); return false; }
    snd_pcm_hw_params p; memset(&p, 0, sizeof p);
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++) memset(mk(&p, n), 0xff, sizeof(snd_mask));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) { iv(&p, n)->min = 0; iv(&p, n)->max = UINT_MAX; }
    p.rmask = ~0u; p.info = ~0u;
    auto set_mask = [&](int n, unsigned v) { snd_mask *m = mk(&p, n); memset(m, 0, sizeof *m); m->bits[v / 32] = 1u << (v % 32); };
    auto set_iv = [&](int n, unsigned v) { iv(&p, n)->min = iv(&p, n)->max = v; iv(&p, n)->integer = 1; };
    set_mask(SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    set_mask(SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S32_LE);
    set_iv(SNDRV_PCM_HW_PARAM_CHANNELS, CH); set_iv(SNDRV_PCM_HW_PARAM_RATE, RATE);
    set_iv(SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD); set_iv(SNDRV_PCM_HW_PARAM_PERIODS, PERIODS);
    if (ioctl(pcm, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) { perror("hw_params"); return false; }
    snd_pcm_sw_params sw; memset(&sw, 0, sizeof sw);
    sw.period_step = 1; sw.avail_min = PERIOD; sw.start_threshold = PERIOD * (PERIODS - 1); sw.stop_threshold = PERIOD * PERIODS;
    sw.boundary = PERIOD * PERIODS; while (sw.boundary * 2 <= (snd_pcm_uframes_t)INT_MAX - PERIOD * PERIODS) sw.boundary *= 2;
    if (ioctl(pcm, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) { perror("sw_params"); return false; }
    return ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE) == 0;
}

// ---- statistics: written by the Link thread (rx_*) and the card thread (pl_*), taken by the control thread ----
static std::atomic<long> rx_chunks{0}, rx_frames{0}, rx_lost{0}, rx_late_in{0}, rx_late_out{0}, rx_dup{0}, rx_resync{0},
    rx_clip{0}, rx_peak{0}, rx_gap_us{0};
static std::atomic<long> pl_underruns{0}, pl_xruns{0}, pl_jumps{0}, pl_limited{0}, pl_fill_min{LONG_MAX}, pl_fill_max{0},
    pl_ppm{0}, pl_gain_min{1000}, pl_peak{0};
static void at_max(std::atomic<long> &a, long v) { long o = a.load(); while (v > o && !a.compare_exchange_weak(o, v)) {} }
static void at_min(std::atomic<long> &a, long v) { long o = a.load(); while (v < o && !a.compare_exchange_weak(o, v)) {} }

// ---- capture (cap <s>): buffers allocated by the control thread, filled by the Link and card threads ----
static std::atomic<char *> cap_in{nullptr}; static std::atomic<size_t> cap_in_len{0}; static size_t cap_in_size;
static std::atomic<int32_t *> cap_out{nullptr}; static std::atomic<size_t> cap_out_len{0}; static size_t cap_out_size;
struct PerRec { int64_t ri; double rf, step; uint32_t flags, pad; };
static std::atomic<PerRec *> cap_per{nullptr};
static void cap_chunk(double t, const ableton::LinkAudioSource::BufferHandle &b, int64_t pos) {
    char *cp = cap_in.load();
    if (!cp) return;
    const auto &in = b.info;
    size_t need = 36 + in.numFrames * in.numChannels * 2, at = cap_in_len.load();
    if (at + need > cap_in_size) return;
    uint32_t h[3] = {(uint32_t)in.numFrames, in.sampleRate, (uint32_t)in.numChannels};
    memcpy(cp + at, &t, 8); memcpy(cp + at + 8, &in.count, 8); memcpy(cp + at + 16, &pos, 8); memcpy(cp + at + 24, h, 12);
    memcpy(cp + at + 36, b.samples, in.numFrames * in.numChannels * 2);
    cap_in_len = at + need;
}

// ---- the ring: stereo float frames at the sender's rate, addressed by an ever-growing frame position ----
static const int64_t RING = 1 << 18, RMASK = RING - 1;   // 5.5 s at 48 kHz
static float ring[RING * 2];
static std::atomic<int64_t> g_wr{0};          // end of the written audio (real or concealed)
static std::atomic<int64_t> g_rd{0};          // oldest position the card thread may still read
static std::atomic<int64_t> g_epoch_pos{0};   // where the current stream starts
static std::atomic<uint32_t> g_epoch{0};      // bumped for a new stream (another channel, another rate)
static std::atomic<uint32_t> g_rate{0};
static std::atomic<uint32_t> g_want_epoch{0};   // a channel switch: the Link thread starts a new stream at its next chunk

// Writer (Link thread): places chunks by sequence number. Real audio is kept in `raw`, concealment in `cnc`; what is
// played (`ring`) is rendered from them per chunk, so when a late chunk fills a hole the seams around it are rendered
// again (a crossfade that was needed while a neighbour was missing is taken out once it is there).
static const int XF = 128;           // crossfade at every seam between concealed and real audio (frames, at most a chunk)
static const int NSLOT = 256;        // chunks remembered, so a late one finds its place
static const int64_t SAFE = 2048;    // a place is changed only this far ahead of the card thread
static float raw[RING * 2], cnc[RING * 2];
// conc_all: the chunk's place was concealed (cnc holds audio for all of it); conc_head: cnc holds the first XF frames
// (the chunk right after a hole, which the concealment runs into)
static struct Slot { uint64_t count; int64_t pos; int frames; bool real, conc_all, conc_head; } slots[NSLOT];
static struct { uint32_t epoch = ~0u, rate = 0; bool have = false; uint64_t expect = 0; int64_t wpos = 0; int last = 0; double t_last = 0; } W;

static inline float &R(int64_t pos, int c) { return ring[(pos & RMASK) * 2 + c]; }
static inline float hann_w(int j, int n) { return 0.5f - 0.5f * cosf((float)M_PI * (j + 0.5f) / n); }   // 0 -> 1

// Conceal [pos, pos + len): the audio before pos, mirrored back and forth (continuous at pos), held for ~5 ms and
// then faded out over ~25 ms.
static void conceal(int64_t pos, int64_t len) {
    int64_t P = std::min<int64_t>(1024, pos - g_epoch_pos.load());
    for (int64_t j = 0; j < len; j++) {
        float g = j < 256 ? 1.f : j < 256 + 1200 ? 0.5f + 0.5f * cosf((float)M_PI * (j - 256) / 1200) : 0.f;
        for (int c = 0; c < 2; c++) {
            float v = 0;
            if (P > 0) { int64_t o = j % (2 * P); v = R(o < P ? pos - 1 - o : pos - P + (o - P), c); }
            int64_t i = ((pos + j) & RMASK) * 2 + c;
            cnc[i] = ring[i] = v * g;
        }
    }
}

static void store_raw(int64_t pos, int n, const int16_t *s, int nch) {
    for (int f = 0; f < n; f++) {
        int64_t i = ((pos + f) & RMASK) * 2;
        raw[i] = s[f * nch] * (1.f / 32768); raw[i + 1] = nch > 1 ? s[f * nch + 1] * (1.f / 32768) : raw[i];
    }
}

// What is played for real chunk `count`: its audio, faded in from the concealment after a missing chunk and out into
// it before one (where there is concealment to fade to).
static void render(uint64_t count) {
    const Slot &sl = slots[count % NSLOT];
    if (sl.count != count || !sl.real) return;
    const Slot &pv = slots[(count - 1) % NSLOT], &nx = slots[(count + 1) % NSLOT];
    int n = sl.frames, x = std::min(XF, n);
    bool fin = pv.count == count - 1 && !pv.real && (sl.conc_all || sl.conc_head);
    bool fout = nx.count == count + 1 && !nx.real && sl.conc_all;
    for (int f = 0; f < n; f++) {
        float w = 1;
        if (fin && f < x) w *= hann_w(f, x);
        if (fout && f >= n - x) w *= 1 - hann_w(f - (n - x), x);
        int64_t i = ((sl.pos + f) & RMASK) * 2;
        ring[i] = raw[i] * w + cnc[i] * (1 - w); ring[i + 1] = raw[i + 1] * w + cnc[i + 1] * (1 - w);
    }
}
static void rerender(uint64_t count) {   // a neighbour changed: only where the card thread is not reading yet
    const Slot &sl = slots[count % NSLOT];
    if (sl.count == count && sl.real && sl.pos >= g_rd.load() + SAFE) render(count);
}
static Slot &new_slot(uint64_t count, int64_t pos, int n, bool real) {
    Slot &s = slots[count % NSLOT];
    s.count = count; s.pos = pos; s.frames = n; s.real = real; s.conc_all = !real; s.conc_head = false;
    return s;
}

// ---- lateness (Link thread) -> the automatic buffer (control thread) ----
static std::atomic<long> jit_blk_us{0};        // the largest lateness since the control thread last took it
static struct { double floor = 0, t = 0; bool have = false; uint32_t epoch = ~0u; } J;
static void lateness(double t, int64_t pos, uint32_t rate) {
    if (!rate) return;
    if (J.epoch != W.epoch) { J.have = false; J.epoch = W.epoch; }
    double o = t - (double)(pos - g_epoch_pos.load()) / rate;   // arrival against the stream's own clock
    if (!J.have || o < J.floor) { J.floor = o; J.have = true; J.t = t; return; }
    J.floor += 0.0005 * (t - J.t); J.t = t;                     // the floor may rise with the clocks' drift
    if (o < J.floor) { J.floor = o; return; }
    at_max(jit_blk_us, (long)((o - J.floor) * 1e6));
}

static std::atomic<int> test_drop{0};
static std::atomic<double> g_chunk_t{0};   // when the last chunk arrived (Link thread -> control thread)
static_assert(std::atomic<double>::is_always_lock_free, "g_chunk_t must be lock-free");
static void on_chunk(const ableton::LinkAudioSource::BufferHandle &b) {
    const auto &in = b.info;
    static long nth = 0;
    if (int td = test_drop.load(); td > 0 && ++nth % td == 0) return;
    int n = (int)in.numFrames, nch = (int)in.numChannels;
    if (n <= 0 || n > 8192 || nch < 1 || in.sampleRate == 0) return;
    double t = now_s();
    // statistics of what arrived
    long peak = 0, clip = 0;
    for (int i = 0; i < n * nch; i++) { int v = b.samples[i]; v = v < 0 ? -v : v; if (v > peak) peak = v; if (v >= 32767) clip++; }
    rx_chunks++; rx_frames += n; rx_clip += clip; at_max(rx_peak, peak);
    if (W.t_last > 0) at_max(rx_gap_us, (long)((t - W.t_last) * 1e6));
    W.t_last = t; g_chunk_t.store(t, std::memory_order_relaxed);
    // a new stream: another channel, the first chunk, or another rate. It starts well past the old one, so the card
    // thread can still fade out what it was playing.
    uint32_t want = g_want_epoch.load();
    if (W.epoch != want || in.sampleRate != W.rate) {
        W.epoch = want; W.rate = in.sampleRate; W.have = false;
        int64_t start = g_wr.load() + RING / 4;
        W.wpos = start;
        for (auto &s : slots) s.count = ~0ull;
        g_epoch_pos = start; g_wr = start; g_rate = in.sampleRate;
        g_epoch.fetch_add(1);
    }
    if (!W.have) { W.have = true; W.expect = in.count; }
    int64_t d = (int64_t)(in.count - W.expect);
    if (d > 0 && d <= 64) {                         // chunks missing: conceal their place, keep it for late arrivals
        int len = W.last > 0 ? W.last : n;
        conceal(W.wpos, d * len + XF);
        for (int64_t k = 0; k < d; k++) new_slot(W.expect + k, W.wpos + k * len, len, false);
        rx_lost += d;
        W.wpos += d * len;
        lateness(t, W.wpos, in.sampleRate);
        cap_chunk(t, b, W.wpos);
        store_raw(W.wpos, n, b.samples, nch);
        new_slot(in.count, W.wpos, n, true).conc_head = true;
        render(in.count);
        W.wpos += n; W.expect = in.count + 1;
    } else if (d < 0 && d > -NSLOT) {              // late, or twice
        Slot &s = slots[in.count % NSLOT];
        if (s.count == in.count) lateness(t, s.pos, in.sampleRate);
        if (s.count != in.count || s.frames != n) { rx_late_out++; cap_chunk(t, b, -1); }
        else if (s.real) { rx_dup++; cap_chunk(t, b, -1); }
        else if (s.pos < g_rd.load() + SAFE) { rx_late_out++; cap_chunk(t, b, -1); }   // its place is (about to be) played already
        else {
            cap_chunk(t, b, s.pos);
            store_raw(s.pos, n, b.samples, nch);
            s.real = true;
            render(in.count); rerender(in.count - 1); rerender(in.count + 1);
            rx_late_in++;
        }
        W.last = n;
        return;
    } else {                                        // in order (or the sender restarted its count / a very long gap: carry on)
        if (d != 0) { rx_resync++; W.expect = in.count; J.have = false; }
        lateness(t, W.wpos, in.sampleRate);
        cap_chunk(t, b, W.wpos);
        store_raw(W.wpos, n, b.samples, nch);
        new_slot(in.count, W.wpos, n, true);
        render(in.count);
        W.wpos += n; W.expect++;
    }
    W.last = n;
    g_wr.store(W.wpos, std::memory_order_release);
}

// ---- resampler: 64-tap Kaiser-windowed sinc, 256 phases (linearly interpolated) ----
static const int TAPS = 64, HALF = TAPS / 2, NPH = 256;
static float taps[NPH + 1][TAPS];
static double bessel_i0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; }
static void build_taps(uint32_t src) {
    double fc = 0.5 * std::min(1.0, (double)RATE / src);   // cutoff at the lower Nyquist, in cycles per source sample
    const double beta = 8.0, i0b = bessel_i0(beta);
    for (int p = 0; p <= NPH; p++) {
        double frac = (double)p / NPH, sum = 0;
        for (int k = 0; k < TAPS; k++) {
            double t = (k - (HALF - 1)) - frac;   // taps sit at i0 - 31 .. i0 + 32
            double x = t / HALF, w = std::fabs(x) >= 1 ? 0 : bessel_i0(beta * std::sqrt(1 - x * x)) / i0b;
            double sinc = t == 0 ? 2 * fc : std::sin(2 * M_PI * fc * t) / (M_PI * t);
            taps[p][k] = (float)(sinc * w); sum += sinc * w;
        }
        for (int k = 0; k < TAPS; k++) taps[p][k] = (float)(taps[p][k] / sum);   // unity gain at DC in every phase
    }
}
// One stereo frame at position i0 + frac.
static inline void interp(int64_t i0, double frac, float &l, float &r) {
    double ph = frac * NPH; int p = (int)ph; float q = (float)(ph - p);
    const float *a = taps[p], *b = taps[p + 1];
    float sl = 0, sr = 0;
    int64_t base = i0 - (HALF - 1);
    for (int k = 0; k < TAPS; k++) {
        float h = a[k] + (b[k] - a[k]) * q;
        const float *x = &ring[((base + k) & RMASK) * 2];
        sl += x[0] * h; sr += x[1] * h;
    }
    l = sl; r = sr;
}

// ---- lookahead peak limiter (stereo linked); transparent below the ceiling ----
static const int LA = 64;                      // 1.45 ms lookahead
static const float CEIL = 0.9995f;             // just under full scale (-0.004 dBFS)
static struct { float dl[LA][2], need[LA], box[LA]; int i = 0; double boxsum = LA; float env = 1; } L;
static inline void limit(float &l, float &r) {
    float pk = std::max(std::fabs(l), std::fabs(r)), need = pk > CEIL ? CEIL / pk : 1.f;
    L.need[L.i] = need;
    float m = 1.f; for (int k = 0; k < LA; k++) m = std::min(m, L.need[k]);   // the lowest gain needed in the window
    L.boxsum += m - L.box[L.i]; L.box[L.i] = m;                               // smoothed by a box of the same length:
    if (L.i == 0) { L.boxsum = 0; for (int k = 0; k < LA; k++) L.boxsum += L.box[k]; }   // (no rounding drift)
    float g = (float)(L.boxsum / LA);   // every m in the box saw the sample now leaving the delay, so g <= its need
    L.env = std::min(g, L.env + (1 - L.env) * 0.0005f);                       // release ~50 ms
    L.dl[L.i][0] = l; L.dl[L.i][1] = r;
    L.i = (L.i + 1) % LA;
    l = L.dl[L.i][0] * L.env; r = L.dl[L.i][1] * L.env;                       // delayed by LA - 1
}

// ---- Bluetooth: the socket is handed between the control thread (opens, closes) and the card thread (plays) ----
enum { BT_IDLE, BT_READY, BT_ACTIVE, BT_DONE };
static a2dp g_bt;                                  // owned by the card thread while ACTIVE, else by the control thread
static std::atomic<int> bt_state{BT_IDLE};
static std::atomic<bool> bt_stop_req{false};
static std::atomic<int> bt_out{0};                 // 0 no headphones, 1 playing there (the card muted), 2 stalled
static std::atomic<long> bt_dropped{0}, bt_packets{0}, bt_bitpool{0}, bt_queue_ms{0}, bt_enc_us{0}, bt_stalls{0};
static std::atomic<float> bt_volume{1.f};          // the headphones' software volume (lrbt: "bt gain", when they have no
                                                   // AVRCP volume of their own), ramped over a period: no zipper noise
static const double BT_MUTE_S = 0.3;               // the headphones play this long before the MPC's outputs fade out
#ifdef LR_DEV
static std::atomic<int> test_tone{0};              // "test tone 1": 440 Hz left, then 660 Hz right, a second each
#endif

// ---- the card thread ----
static std::atomic<int> target_ms{0}, test_ms{0};   // target 0: automatic (auto_ms)
static std::atomic<int> auto_ms{120};
static const int AUTO_MARGIN = 35, AUTO_MIN = 50, AUTO_MAX = 300;
static std::atomic<bool> g_on{false}, g_playing{false};
static void card_thread() {
    sched_param sp{}; sp.sched_priority = 70;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) fprintf(stderr, "lrlink: no realtime priority\n");
    for (int k = 0; k < LA; k++) { L.need[k] = L.box[k] = 1; }
    static int32_t out[PERIOD * CH];
    static float fo[2][PERIOD * 2];
    static float bto[PERIOD * 2];   // what the headphones get (the limited output)
    float card_gain = 1;            // the MPC's outputs: 0 while the headphones play
    double bt_good_since = -1;      // the headphones have played without a stall since then (-1: not)
    static float btf[PERIOD * 2];   // the period as the headphones get it (faded in at their start, out at their end)
    float bt_gain = 0, bt_vol = 1;
    int bt_was_out = 0;
    uint32_t epoch = ~0u, built = 0;
    bool started = false; int64_t ri = 0; double rf = 0;   // read position: integer + fraction
    int64_t stop_pos = 0;   // where the last dropout stopped: a restart waits for the target beyond it
    uint32_t cur_sr = 0;    // the rate of the stream being played (kept while it fades out)
    int cur_ms = 0;         // the target it was started with: a new one applies at once
    double fill_lp = 0, integ = 0, corr = 0, last_corr = 0;
    float gain = 0;   // fades in on start, out on a dropout
    int since_start = 1 << 30, over = 0;   // periods since the last (re)start; periods the fill has been far over the target
    for (;;) {
        uint32_t ep = g_epoch.load(), sr = g_rate.load();
        if (started) sr = cur_sr;
        int64_t wr = g_wr.load(std::memory_order_acquire), ep_pos = g_epoch_pos.load();
        bool automatic = !test_ms.load() && !target_ms.load();
        int ms = test_ms.load() ? test_ms.load() : automatic ? auto_ms.load() : target_ms.load();
        double tgt = std::min(ms * (double)sr / 1000.0, (double)RING / 4);
        bool fade_out = false, jump = false; int64_t ji = 0;
        if (ep != epoch) {   // a new stream: fade out what was playing (its audio is still in the ring)
            if (started) fade_out = true; else { epoch = ep; integ = 0; corr = 0; last_corr = 0; stop_pos = ep_pos; }
        }
        if (!g_on.load() && started) fade_out = true;
        if (!started && ep == epoch && sr && g_on.load()) {
            if (built != sr) { build_taps(sr); built = sr; }
            if (wr - std::max(ep_pos, stop_pos) >= tgt + HALF) {   // the buffer holds the target: start there
                started = true; ri = wr - (int64_t)tgt; rf = 0; fill_lp = tgt; gain = 0; cur_sr = sr; cur_ms = ms; since_start = 0; over = 0;
            }
        }
        if (started) {
            double step = (double)sr / RATE * (1 + corr);
            double fill = (double)(wr - ri) - rf;
            double need = PERIOD * step + HALF + 2;
            if (!fade_out && fill < need * 2) { fade_out = true; pl_underruns++; }   // running dry: out over this period
            if (!fade_out && (fill > tgt * 3 + sr * 0.3 || fill > RING / 2)) { jump = true; ji = wr - (int64_t)tgt; pl_jumps++; }
            if (!fade_out && ms != cur_ms) {
                if (automatic) cur_ms = ms;   // the automatic target: the rate loop moves there (inaudible)
                else {                        // the setting changed: a shorter one jumps ahead, a longer one refills
                    cur_ms = ms; fill_lp = tgt;
                    if (fill > tgt + need) { jump = true; ji = wr - (int64_t)tgt; } else fade_out = true;
                }
            }
            // a stall that ended in a dropout delivers its backlog right after the restart: skipped (crossfade) rather
            // than drained by the rate loop for minutes
            since_start++;
            over = fill_lp > tgt + std::max(sr * 0.03, tgt * 0.25) ? over + 1 : 0;
            if (!fade_out && !jump && since_start < 1000 && over > 50) { jump = true; ji = wr - (int64_t)tgt; fill_lp = tgt; over = 0; pl_jumps++; }
            at_min(pl_fill_min, (long)(fill * 1000 / sr)); at_max(pl_fill_max, (long)(fill * 1000 / sr));
            // rate correction: PI on the averaged fill (error in seconds); critically damped, ~50 s time constant
            const double dt = (double)PERIOD / RATE, kp = 0.02, ki = kp * kp / 4;
            fill_lp += (fill - fill_lp) * (dt / 2.0);
            double e = (fill_lp - tgt) / sr;
            integ += e * dt; integ = std::max(-0.1, std::min(0.1, integ));
            double c = kp * e + ki * integ; c = std::max(-0.0015, std::min(0.0015, c));
            const double slew = 200e-6 * dt;   // at most 200 ppm per second
            corr = std::max(last_corr - slew, std::min(last_corr + slew, c)); last_corr = corr;
            pl_ppm = (long)(corr * 1e6);
            g_rd.store(ri - HALF);
            if (PerRec *cp = cap_per.load(); cp && cap_out.load()) {
                size_t at = cap_out_len.load() / CH;
                if ((at + PERIOD) * CH <= cap_out_size)
                    cp[at / PERIOD] = PerRec{ri, rf, step, (fade_out ? 1u : 0u) | (jump ? 2u : 0u) | (gain < 1 ? 4u : 0u) | 8u, 0};
            }
            // render (and, for a jump, render the new place too and crossfade)
            int64_t pi[2] = {ri, ji}; double pf[2] = {rf, 0};
            for (int h = 0; h < (jump ? 2 : 1); h++) {
                for (int i = 0; i < PERIOD; i++) {
                    if (pi[h] + HALF >= wr) { fo[h][i * 2] = fo[h][i * 2 + 1] = 0; continue; }   // only when dry (faded out anyway)
                    interp(pi[h], pf[h], fo[h][i * 2], fo[h][i * 2 + 1]);
                    pf[h] += step; int64_t k = (int64_t)pf[h]; pi[h] += k; pf[h] -= k;
                }
            }
            for (int i = 0; i < PERIOD; i++) {
                float w = (i + 0.5f) / PERIOD;
                if (jump) { float wj = hann_w(i, PERIOD); for (int c2 = 0; c2 < 2; c2++) fo[0][i * 2 + c2] = fo[0][i * 2 + c2] * (1 - wj) + fo[1][i * 2 + c2] * wj; }
                float g = fade_out ? gain * (1 - w) : gain < 1 ? std::min(1.f, gain + w) : 1.f;   // fade in over one period
                fo[0][i * 2] *= g; fo[0][i * 2 + 1] *= g;
            }
            gain = fade_out ? 0.f : 1.f;
            if (jump) { ri = pi[1]; rf = pf[1]; } else { ri = pi[0]; rf = pf[0]; }
            if (fade_out) {
                started = false; stop_pos = ri;
                if (ep != epoch) { epoch = ep; integ = 0; corr = 0; last_corr = 0; stop_pos = ep_pos; }
            }
        } else {
            memset(fo[0], 0, sizeof fo[0]);
            g_rd.store(wr);
            if (PerRec *cp = cap_per.load(); cp && cap_out.load()) {
                size_t at = cap_out_len.load() / CH;
                if ((at + PERIOD) * CH <= cap_out_size) cp[at / PERIOD] = PerRec{0, 0, 0, 0, 0};
            }
        }
        g_playing = started;
#ifdef LR_DEV
        if (int tt = test_tone.load()) {   // the channel test: left 440 Hz, right 660 Hz, -12 dBFS, a second each
            static double ph = 0; static long n = 0;
            for (int i = 0; i < PERIOD; i++, n++) {
                bool right = (n / RATE) % 2; double f = right ? 660 : 440;
                ph += 2 * M_PI * f / RATE; if (ph > 2 * M_PI) ph -= 2 * M_PI;
                float v = 0.25f * (float)sin(ph) * (tt > 0 ? 1.f : 0.f);
                fo[0][i * 2] = right ? 0 : v; fo[0][i * 2 + 1] = right ? v : 0;
            }
        }
#endif
        long pk = 0, lim = 0; float gmin = 1;
        for (int i = 0; i < PERIOD; i++) {
            float l = fo[0][i * 2], r = fo[0][i * 2 + 1];
            limit(l, r);
            if (L.env < 0.9999f) { lim++; gmin = std::min(gmin, L.env); }
            l = std::max(-1.f, std::min(1.f, l)); r = std::max(-1.f, std::min(1.f, r));
            bto[i * 2] = l; bto[i * 2 + 1] = r;
            long a = (long)(std::max(std::fabs(l), std::fabs(r)) * 32768); if (a > pk) pk = a;
        }
        // the headphones: this period to them; the MPC's outputs muted while they play well
        double tnow = now_s();
        int bs = bt_state.load(std::memory_order_acquire);
        if (bs == BT_READY) {   // (the control thread may take it back at the same moment: whoever changes it first wins)
            int exp = BT_READY;
            if (bt_state.compare_exchange_strong(exp, BT_ACTIVE)) { bs = BT_ACTIVE; bt_good_since = tnow; bt_gain = 0; } else bs = exp;
        }
        if (bs == BT_ACTIVE) {
            // taken back: this period fades out on the headphones, then the socket is let go (no click there either)
            bool last = bt_stop_req.load();
            float to = last ? 0.f : 1.f;
            float vto = bt_volume.load(std::memory_order_relaxed);
            for (int i = 0; i < PERIOD; i++) {
                float k = (i + 1) / (float)PERIOD;
                float g = (bt_gain + (to - bt_gain) * k) * (bt_vol + (vto - bt_vol) * k);
                btf[i * 2] = bto[i * 2] * g; btf[i * 2 + 1] = bto[i * 2 + 1] * g;
            }
            bt_gain = to; bt_vol = vto;
            {
                a2dp_feed(&g_bt, btf, PERIOD, tnow);
                at_max(bt_enc_us, (long)((now_s() - tnow) * 1e6));
                if (g_bt.dead || last) { bt_state.store(BT_DONE, std::memory_order_release); bs = BT_DONE; bt_good_since = -1; }
                else if (!g_bt.healthy) { if (bt_good_since >= 0) bt_stalls++; bt_good_since = -1; }
                else if (bt_good_since < 0) bt_good_since = tnow;
                bt_dropped = g_bt.dropped; bt_packets = g_bt.packets; bt_bitpool = g_bt.bp; bt_queue_ms = g_bt.queue_ms;
            }
        }
        int bo = bs != BT_ACTIVE ? 0 : bt_good_since >= 0 ? 1 : 2;
        bool mute = bo == 1 && tnow - bt_good_since >= BT_MUTE_S;
        if (bo != bt_was_out) { bt_out = bo; bt_was_out = bo; }
        float cg_to = mute ? 0.f : 1.f;
        for (int i = 0; i < PERIOD; i++) {   // the outputs fade over one period (10 ms): no click either way
            float g = card_gain + (cg_to - card_gain) * (i + 1) / PERIOD;
            out[i * 2] = (int32_t)lrint(bto[i * 2] * g * 2147483647.0); out[i * 2 + 1] = (int32_t)lrint(bto[i * 2 + 1] * g * 2147483647.0);
        }
        card_gain = cg_to;
        pl_limited += lim; at_min(pl_gain_min, (long)(gmin * 1000)); at_max(pl_peak, pk);
        if (int32_t *co = cap_out.load()) {
            size_t at = cap_out_len.load();
            if (at + PERIOD * CH <= cap_out_size) { memcpy(co + at, out, sizeof out); cap_out_len = at + PERIOD * CH; }
        }
        // to the card; it sets the pace. An underrun (we were late) is counted and recovered.
        const int32_t *p = out; int left = PERIOD;
        while (left > 0) {
            snd_xferi x = {0, (void *)p, (snd_pcm_uframes_t)left};
            if (ioctl(pcm, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
                if (errno == EPIPE || errno == ESTRPIPE) pl_xruns++;
                ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE);
                continue;
            }
            p += x.result * CH; left -= (int)x.result;
        }
    }
}

static std::string hex_id(const ableton::link_audio::Id &id) {
    char b[24]; int k = 0; for (auto byte : id) k += snprintf(b + k, sizeof b - k, "%02x", (unsigned)byte); return std::string(b, k);
}
static double db(long peak16) { return peak16 > 0 ? 20 * log10(peak16 / 32768.0) : -99; }

int main(int argc, char **argv) {
    std::string want = argc > 1 ? argv[1] : "Main";
    if (argc > 2) target_ms = atoi(argv[2]);
    g_on = argc > 1;   // standalone with a channel: play at once; under lrmpc: wait for "on"
    mlock(ring, sizeof ring); mlock(raw, sizeof raw); mlock(cnc, sizeof cnc); mlock(slots, sizeof slots); mlock(taps, sizeof taps);
    memset(ring, 0, sizeof ring);
    if (!open_pcm()) return 1;
    // a Link peer only while on: lrmpc says "on" once Live's Link is on, so this peer joins Live's session and takes
    // its tempo; a peer alone here when Live switches Link on would give Live this one's 120 instead
    ableton::LinkAudio link(120.0, "MPC");
    link.enable(g_on.load());
    link.enableLinkAudio(true);

    int cmd = socket(AF_INET, SOCK_DGRAM, 0), st = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in ca{}; ca.sin_family = AF_INET; ca.sin_port = htons(47812); ca.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(cmd, (sockaddr *)&ca, sizeof ca)) perror("bind 47812");
    sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_port = htons(47811); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    FILE *log = fopen("/tmp/lrlink.log", "w");
    // lrbt hands over the headphones' socket here
    int bts = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_un bta{}; bta.sun_family = AF_UNIX; memcpy(bta.sun_path + 1, "lrlink-bt", 9);
    if (bind(bts, (sockaddr *)&bta, (socklen_t)(offsetof(sockaddr_un, sun_path) + 10))) perror("bind @lrlink-bt");
    auto to_lrbt = [&](const char *text) {
        sockaddr_un to{}; to.sun_family = AF_UNIX; memcpy(to.sun_path + 1, "lrbt", 4);
        sendto(bts, text, strlen(text), MSG_DONTWAIT, (sockaddr *)&to, (socklen_t)(offsetof(sockaddr_un, sun_path) + 5));
    };
    // the card thread lets go of the socket (at its next period); then it is closed here
    auto bt_release = [&](const char *why) {
        int st = bt_state.load(std::memory_order_acquire);
        if (st == BT_IDLE) return;
        int exp = BT_READY;
        bt_state.compare_exchange_strong(exp, BT_DONE);   // not taken by the card thread yet: it never will be now
        bt_stop_req = true;
        for (int i = 0; i < 100 && bt_state.load(std::memory_order_acquire) != BT_DONE; i++) usleep(5000);
        if (bt_state.load() != BT_DONE) {   // the card thread is stuck (the card?): the socket stays open rather than freed under it
            if (log) { fprintf(log, "%.1f bluetooth: the card thread did not let go\n", now_s()); fflush(log); }
            return;
        }
        a2dp_close(&g_bt);
        bt_stop_req = false; bt_state.store(BT_IDLE, std::memory_order_release);
        if (log) { fprintf(log, "%.1f bluetooth: released (%s)\n", now_s(), why); fflush(log); }
    };
    bool bt_told = false;   // lrbt was told "using" for the current socket
    std::thread(card_thread).detach();

    std::unique_ptr<ableton::LinkAudioSource> source;
    std::string playing_name;
    long dropouts = 0, log_lines = 0, subs = 0, renews = 0;
    double sub_t = 0;   // when the current source was made
    double t_status = now_s(), t_log = t_status, cap_until = 0;
    long fill_min_500 = LONG_MAX;
    // the automatic buffer: the largest lateness of each 10 s, for 3 minutes
    const int NBLK = 18; long blk[NBLK] = {0}; int blk_i = 0, blk_seen = 0; double blk_t = now_s(); long drops_seen = 0, late_1s = 0;
    uint32_t blk_epoch = ~0u;
    for (;;) {
        pollfd pf[2] = {{cmd, POLLIN, 0}, {bts, POLLIN, 0}};
        poll(pf, 2, 50);
        char m[300]; ssize_t n;
        for (;;) {   // lrbt: "bt <write mtu> <config hex>" with the socket, or "bt stop"
            char mb[128]; iovec io{mb, sizeof mb - 1};
            alignas(cmsghdr) char cb[CMSG_SPACE(sizeof(int))];
            msghdr mh{}; mh.msg_iov = &io; mh.msg_iovlen = 1; mh.msg_control = cb; mh.msg_controllen = sizeof cb;
            ssize_t r = recvmsg(bts, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
            if (r <= 0) break;
            mb[r] = 0;
            int fd = -1;
            for (cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
                if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
            unsigned mtu = 0, cfg[4] = {0};
            if (fd >= 0 && sscanf(mb, "bt %u %2x%2x%2x%2x", &mtu, &cfg[0], &cfg[1], &cfg[2], &cfg[3]) == 5) {
                bt_release("another socket");
                uint8_t c8[4] = {(uint8_t)cfg[0], (uint8_t)cfg[1], (uint8_t)cfg[2], (uint8_t)cfg[3]};
                if (a2dp_open(&g_bt, fd, (int)mtu, c8) == 0) {
                    bt_dropped = 0; bt_packets = 0; bt_stalls = 0; bt_told = false;
                    bt_state.store(BT_READY, std::memory_order_release);
                    if (log) { fprintf(log, "%.1f bluetooth: socket, mtu %u, config %02x%02x%02x%02x, %d frames a packet\n", now_s(), mtu, cfg[0], cfg[1], cfg[2], cfg[3], g_bt.frames_max); fflush(log); }
                } else { a2dp_close(&g_bt); to_lrbt("gone unusable configuration"); }
            } else {
                if (fd >= 0) close(fd);
                if (!strncmp(mb, "bt stop", 7)) bt_release("lrbt");
                else if (!strncmp(mb, "bt gain ", 8)) { float g = (float)atof(mb + 8); bt_volume = g < 0 ? 0.f : g > 1 ? 1.f : g; }
            }
        }
        {   // the card thread found the socket dead (headphones off, gone): back to idle, lrbt is told
            int st = bt_state.load(std::memory_order_acquire);
            if (st == BT_DONE && !bt_stop_req.load()) {
                a2dp_close(&g_bt); bt_state.store(BT_IDLE, std::memory_order_release);
                to_lrbt("gone dead");
                if (log) { fprintf(log, "%.1f bluetooth: the socket died\n", now_s()); fflush(log); }
            }
            if (st == BT_ACTIVE && !bt_told) { to_lrbt("using"); bt_told = true; }
        }
        while ((n = recv(cmd, m, sizeof m - 1, MSG_DONTWAIT)) > 0) {   // lrmpc's commands
            m[n] = 0; while (n > 0 && (m[n - 1] == '\n' || m[n - 1] == ' ')) m[--n] = 0;
            if (!strcmp(m, "on")) { g_on = true; if (!link.isEnabled()) link.enable(true); }
            else if (!strcmp(m, "off")) { g_on = false; source.reset(); playing_name.clear(); if (link.isEnabled()) link.enable(false); }
            else if (!strncmp(m, "ch ", 3)) want = m + 3;
            else if (!strncmp(m, "buf ", 4)) { int b = atoi(m + 4); if (b == 0 || (b >= 20 && b <= 1000)) target_ms = b; }
#ifdef LR_DEV   // development only (mpc/build_audio.sh --dev): test settings and the capture for audio measurements
            else if (!strncmp(m, "test buf ", 9)) test_ms = std::max(0, std::min(1000, atoi(m + 9)));
            else if (!strncmp(m, "test drop ", 10)) test_drop = std::max(0, atoi(m + 10));
            else if (!strncmp(m, "test tone ", 10)) test_tone = atoi(m + 10);
            else if (!strncmp(m, "cap ", 4) && !cap_in.load()) {
                double s = std::max(1.0, std::min(30.0, atof(m + 4)));
                cap_in_size = (size_t)(s * 1.05 * (96000 * 4 + 1000 * 36)); cap_out_size = (size_t)(s * RATE) * CH;
                char *ci = (char *)malloc(cap_in_size); int32_t *co = (int32_t *)malloc(cap_out_size * 4);
                PerRec *cpr = (PerRec *)calloc(cap_out_size / CH / PERIOD + 1, sizeof(PerRec));
                if (ci && co && cpr) { cap_in_len = 0; cap_out_len = 0; cap_in = ci; cap_per = cpr; cap_out = co; cap_until = now_s() + s; }
                else { free(ci); free(co); free(cpr); }
            }
#endif
        }
        // The wanted channel, followed by its name. A channel's id lives as long as the sender's channel does: a Live
        // that restarted (or was killed and reopened) offers the same names under new ids, and a source keeps asking
        // for the id it was made with, which no one offers any more (no audio until Live Remote restarts).
        // So the subscription is kept while its id is offered under the wanted name, moves to the id that is offered
        // under it now otherwise, and is dropped while no peer offers the name. A source whose channel is offered
        // but which receives nothing (the sender forgot the subscription, e.g. its Link went off and on) is renewed.
        double tn = now_s();
        auto chans = link.channels();
        {   // what Link offers, logged as it changes
            std::string sig = "peers " + std::to_string(link.numPeers()) + (link.isEnabled() ? " in" : " out") + " |";
            for (const auto &c : chans) if (c.name == want) sig += " " + c.name + "=" + hex_id(c.id) + "@" + c.peerName;
            sig += " (" + std::to_string(chans.size()) + " channels)";
            static std::string last_sig;
            if (sig != last_sig && log) { fprintf(log, "%.1f link: %s\n", tn, sig.c_str()); fflush(log); last_sig = sig; }
        }
        auto unsubscribe = [&](const char *why) {
            if (!source) return;
            if (log) { fprintf(log, "%.1f unsubscribe %s %s: %s\n", tn, playing_name.c_str(), hex_id(source->id()).c_str(), why); fflush(log); }
            source.reset(); playing_name.clear();
        };
        if (!g_on.load()) unsubscribe("off");
        else {
            const ableton::LinkAudio::Channel *offered = nullptr;   // the wanted name under the subscribed id, or else the first offer
            for (const auto &c : chans)
                if (c.name == want) {
                    if (source && c.id == source->id()) { offered = &c; break; }
                    if (!offered) offered = &c;
                }
            bool current = offered && source && offered->id == source->id() && playing_name == want;
            double quiet = tn - std::max(sub_t, g_chunk_t.load());
            if (current && quiet > 2.0) { renews++; current = false; }   // offered, yet silent: ask again
            if (!offered) unsubscribe(source && playing_name == want ? "no longer offered" : "another channel wanted");
            else if (!current) {
                if (log) {
                    fprintf(log, "%.1f subscribe %s %s from %s (%s)\n", tn, want.c_str(), hex_id(offered->id).c_str(), offered->peerName.c_str(),
                            !source ? "new" : playing_name != want ? "another channel" : offered->id == source->id() ? "renewed: nothing received" : "its id changed");
                    fflush(log);
                }
                source.reset();
                g_want_epoch.fetch_add(1);
                source = std::make_unique<ableton::LinkAudioSource>(link, offered->id, [](ableton::LinkAudioSource::BufferHandle b) { on_chunk(b); });
                playing_name = want; sub_t = tn; subs++;
            }
        }
        double t = now_s();
        long fm = pl_fill_min.exchange(LONG_MAX);
        fill_min_500 = std::min(fill_min_500, fm);
        static long fmin_1s = LONG_MAX; fmin_1s = std::min(fmin_1s, fm);
#ifdef LR_DEV
        if (cap_in.load() && t >= cap_until) {   // capture done: write it out
            char *ci = cap_in.exchange(nullptr); int32_t *co = cap_out.exchange(nullptr); PerRec *cpr = cap_per.exchange(nullptr);
            usleep(100000);   // the other threads are past their last use of the buffers
            if (FILE *f = fopen("/tmp/lrcap_in.bin", "wb")) { fwrite(ci, 1, cap_in_len.load(), f); fclose(f); }
            if (FILE *f = fopen("/tmp/lrcap_out.raw", "wb")) { fwrite(co, 4, cap_out_len.load(), f); fclose(f); }
            if (FILE *f = fopen("/tmp/lrcap_per.bin", "wb")) { fwrite(cpr, sizeof(PerRec), cap_out_len.load() / CH / PERIOD, f); fclose(f); }
            free(ci); free(co); free(cpr);
            if (log) { fprintf(log, "capture written: %zu bytes in, %zu frames out\n", cap_in_len.load(), cap_out_len.load() / CH); fflush(log); }
        }
#endif
        late_1s = std::max(late_1s, jit_blk_us.load());
        if (g_epoch.load() != blk_epoch) { blk_epoch = g_epoch.load(); blk_seen = 0; }   // a new stream: measured afresh
        if (t - blk_t >= 10.0) { blk_i = (blk_i + 1) % NBLK; blk[blk_i] = 0; blk_t = t; if (g_playing.load()) blk_seen++; }
        blk[blk_i] = std::max(blk[blk_i], jit_blk_us.exchange(0));
        {
            long peak = 0; for (int k = 0; k < NBLK; k++) peak = std::max(peak, blk[k]);
            int need = std::max(AUTO_MIN, std::min(AUTO_MAX, (int)(peak / 1000) + AUTO_MARGIN));
            long dr = pl_underruns.load();
            if (dr > drops_seen) {   // a dropout: the network was worse than the target allowed for
                drops_seen = dr;
                need = std::min(AUTO_MAX, std::max(need, auto_ms.load() + 10));   // (the stall itself is in the window)
                blk[blk_i] = std::max(blk[blk_i], (long)(need - AUTO_MARGIN) * 1000);   // remembered as long as the window
            }
            if (need > auto_ms.load() || (need < auto_ms.load() - 5 && blk_seen >= 6)) auto_ms = need;   // down: after a minute
        }
        bool playing = source && g_playing.load();
        if (t - t_status >= 0.5) {   // status to lrmpc
            dropouts = pl_underruns.load();
            char s[8192]; int k = snprintf(s, sizeof s, "AU %d %d %zu %d %d %ld %s\n", g_on.load() ? 1 : 0, playing ? 1 : 0, link.numPeers(), target_ms.load(),
                                           fill_min_500 != LONG_MAX ? (int)fill_min_500 : -1, dropouts, playing_name.empty() ? "-" : playing_name.c_str());
            k += snprintf(s + k, sizeof s - k, "AS lost=%ld late=%ld xruns=%ld jumps=%ld ppm=%ld subs=%ld renews=%ld target=%d bt=%d btq=%ld btdrop=%ld btbp=%ld btstall=%ld\n",
                          rx_lost.load(), rx_late_out.load(), pl_xruns.load(), pl_jumps.load(), pl_ppm.load(), subs, renews,
                          test_ms.load() ? test_ms.load() : target_ms.load() ? target_ms.load() : auto_ms.load(),
                          bt_out.load(), bt_queue_ms.load(), bt_dropped.load(), bt_bitpool.load(), bt_stalls.load());
            for (const auto &c : link.channels()) if (k < (int)sizeof s - 80) k += snprintf(s + k, sizeof s - k, "CH %s\n", c.name.c_str());
            sendto(st, s, k, 0, (sockaddr *)&sa, sizeof sa);
            if (argc > 1) { fputs(s, stdout); fflush(stdout); }
            fill_min_500 = LONG_MAX; t_status = t;
        }
        if (t - t_log >= 1.0 && log) {   // statistics, once a second
            if (++log_lines > 20000) { log_lines = 0; fflush(log); ftruncate(fileno(log), 0); rewind(log); }
            fprintf(log, "%.1f rate %u chunks %ld frames %ld lost %ld late %ld/%ld dup %ld resync %ld maxgap %.1f ms | in peak %.2f dBFS clipped %ld"
                         " | fill %ld..%ld ms tgt %d corr %+ld ppm | dropouts %ld xruns %ld jumps %ld | out peak %.2f dBFS limited %ld min gain %.2f dB"
                         " | peers %zu subs %ld renews %ld | lateness %.1f ms auto %d | bt %d packets %ld dropped %ld stalls %ld queue %ld ms bitpool %ld send max %ld us\n",
                    t, g_rate.load(), rx_chunks.exchange(0), rx_frames.exchange(0), rx_lost.load(), rx_late_in.load(), rx_late_out.load(),
                    rx_dup.load(), rx_resync.load(), rx_gap_us.exchange(0) / 1000.0, db(rx_peak.exchange(0)), rx_clip.exchange(0),
                    fmin_1s == LONG_MAX ? -1 : fmin_1s, pl_fill_max.exchange(0), test_ms.load() ? test_ms.load() : target_ms.load() ? target_ms.load() : auto_ms.load(), pl_ppm.load(), pl_underruns.load(), pl_xruns.load(), pl_jumps.load(),
                    db(pl_peak.exchange(0)), pl_limited.exchange(0), 20 * log10(std::max(1L, pl_gain_min.exchange(1000)) / 1000.0),
                    link.numPeers(), subs, renews, late_1s / 1000.0, auto_ms.load(),
                    bt_out.load(), bt_packets.load(), bt_dropped.load(), bt_stalls.load(), bt_queue_ms.load(), bt_bitpool.load(), bt_enc_us.exchange(0));
            late_1s = 0;
            fflush(log);
            fmin_1s = LONG_MAX; t_log = t;
        }
    }
}
