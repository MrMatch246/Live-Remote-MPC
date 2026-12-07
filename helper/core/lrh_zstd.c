/* lrh_zstd.c: Zstandard frames (RFC 8878) for the plug-in presets (lrh_pformat.c): a decoder of single frames without
 * a dictionary, and a writer that stores data in raw blocks (a valid frame every decoder reads; the presets it is used
 * for are small and only passed on to the plug-in, which keeps its own compressed copy).
 *
 * The decoder follows the RFC section by section: the frame header, raw / RLE / compressed blocks; in a compressed
 * block the literals (raw, RLE, or Huffman-coded in one or four streams, the tree described by FSE-coded or direct
 * weights, or the previous block's tree) and the sequences (literal length, offset and match length codes, each by a
 * predefined, RLE, FSE-described or repeated table; repeat offsets). The content checksum is not checked: the callers
 * check what they decode (a CBOR map read whole). Every read is bounds-checked; damaged input gives -1. */
#include "lrh.h"
#include <stdlib.h>
#include <string.h>

#define ZS_MAX_BLOCK (128 * 1024)
#define ZS_MAX_OUT (64u << 20)   /* the largest frame content accepted */

/* ---- bits ---- */
static int zs_highbit(uint32_t v) { int n = -1; while (v) { v >>= 1; n++; } return n; }
static uint64_t zs_le(const uint8_t *b, size_t n, long pos, int nbytes) {   /* bytes pos.. as little endian, 0 outside */
    uint64_t v = 0;
    for (int i = nbytes - 1; i >= 0; i--) { long k = pos + i; v = (v << 8) | (k >= 0 && (size_t)k < n ? b[k] : 0); }
    return v;
}
/* n bits (<= 32) starting at bit `bit` of the little-endian integer b[0..len) (bits below 0 read as 0) */
static uint32_t zs_bits(const uint8_t *b, size_t len, long bit, int n) {
    if (n <= 0) return 0;
    long byte = bit >= 0 ? bit / 8 : -((-bit + 7) / 8);
    int sh = (int)(bit - byte * 8);
    uint64_t v = zs_le(b, len, byte, 8) >> sh;
    return (uint32_t)(v & ((n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1)));
}

/* a stream read from its end: the last byte's highest set bit marks where the bits begin */
struct zs_bwd { const uint8_t *b; size_t n; long pos; };
static int zs_bwd_init(struct zs_bwd *s, const uint8_t *b, size_t n) {
    if (!n || !b[n - 1]) return -1;
    s->b = b; s->n = n; s->pos = (long)(n - 1) * 8 + zs_highbit(b[n - 1]);
    return 0;
}
static uint32_t zs_read(struct zs_bwd *s, int nb) { s->pos -= nb; return zs_bits(s->b, s->n, s->pos, nb); }
static uint32_t zs_peek(struct zs_bwd *s, int nb) { return zs_bits(s->b, s->n, s->pos - nb, nb); }

/* ---- FSE ---- */
#define ZS_FSE_MAX_LOG 9
struct zs_fse { int log; struct { uint8_t sym, bits; uint16_t base; } t[1 << ZS_FSE_MAX_LOG]; };
static int zs_fse_build(struct zs_fse *f, const int16_t *norm, int nsym, int log) {
    if (log > ZS_FSE_MAX_LOG || nsym > 256) return -1;
    int size = 1 << log, high = size - 1;
    uint16_t next[256];
    f->log = log;
    for (int s = 0; s < nsym; s++) {
        if (norm[s] == -1) { f->t[high--].sym = (uint8_t)s; next[s] = 1; }
        else next[s] = (uint16_t)norm[s];
    }
    int step = (size >> 1) + (size >> 3) + 3, mask = size - 1, pos = 0;
    for (int s = 0; s < nsym; s++)
        for (int i = 0; i < norm[s]; i++) {
            f->t[pos].sym = (uint8_t)s;
            do pos = (pos + step) & mask; while (pos > high);
        }
    if (pos) return -1;   /* the counts did not fill the table */
    for (int u = 0; u < size; u++) {
        int x = next[f->t[u].sym]++;
        int nb = log - zs_highbit((uint32_t)x);
        f->t[u].bits = (uint8_t)nb;
        f->t[u].base = (uint16_t)((x << nb) - size);
    }
    return 0;
}
/* a table description (normalized counts) at b; returns the bytes it took, -1 damaged */
static long zs_fse_read(struct zs_fse *f, const uint8_t *b, size_t n, int max_sym, int max_log) {
    int16_t norm[256]; memset(norm, 0, sizeof norm);
    long bit = 0;
    int log = (int)zs_bits(b, n, bit, 4) + 5; bit += 4;
    if (log > max_log) return -1;
    int remaining = (1 << log) + 1, threshold = 1 << log, nb = log + 1, sym = 0, prev0 = 0;
    while (remaining > 1 && sym <= max_sym) {
        if (prev0) {
            int rep;
            do {
                rep = (int)zs_bits(b, n, bit, 2); bit += 2;
                for (int i = 0; i < rep && sym <= max_sym; i++) norm[sym++] = 0;
            } while (rep == 3);
            prev0 = 0;
            if (sym > max_sym) break;
        }
        int max = (2 * threshold - 1) - remaining, count;
        uint32_t v = zs_bits(b, n, bit, nb);
        if ((int)(v & (uint32_t)(threshold - 1)) < max) { count = (int)(v & (uint32_t)(threshold - 1)); bit += nb - 1; }
        else { count = (int)(v & (uint32_t)(2 * threshold - 1)); if (count >= threshold) count -= max; bit += nb; }
        count--;
        remaining -= count < 0 ? -count : count;
        norm[sym++] = (int16_t)count;
        prev0 = !count;
        while (remaining < threshold && threshold > 1) { nb--; threshold >>= 1; }
    }
    if (remaining != 1 || (size_t)((bit + 7) / 8) > n) return -1;
    if (zs_fse_build(f, norm, sym, log)) return -1;
    return (bit + 7) / 8;
}
static void zs_fse_rle(struct zs_fse *f, uint8_t sym) { f->log = 0; f->t[0].sym = sym; f->t[0].bits = 0; f->t[0].base = 0; }

/* ---- Huffman ---- */
#define ZS_HUF_MAX 11
struct zs_huf { int bits; struct { uint8_t sym, nb; } t[1 << ZS_HUF_MAX]; };
static long zs_huf_read(struct zs_huf *h, const uint8_t *b, size_t n) {   /* the tree description; bytes taken */
    if (!n) return -1;
    uint8_t w[256]; int nw = 0; long used;
    int hb = b[0];
    if (hb >= 128) {   /* direct: 4 bits a weight */
        nw = hb - 127; used = 1 + (nw + 1) / 2;
        if ((size_t)used > n) return -1;
        for (int i = 0; i < nw; i++) w[i] = (uint8_t)((b[1 + i / 2] >> (i % 2 ? 0 : 4)) & 15);
    } else {           /* FSE-coded weights, two interleaved states */
        used = 1 + hb;
        if ((size_t)used > n || !hb) return -1;
        struct zs_fse *f = malloc(sizeof *f);
        if (!f) return -1;
        long tl = zs_fse_read(f, b + 1, (size_t)hb, 255, 6);
        struct zs_bwd s;
        if (tl < 0 || zs_bwd_init(&s, b + 1 + tl, (size_t)(hb - tl))) { free(f); return -1; }
        uint32_t s1 = zs_read(&s, f->log), s2 = zs_read(&s, f->log);
        for (;;) {
            if (nw > 254) { free(f); return -1; }
            w[nw++] = f->t[s1].sym; s1 = f->t[s1].base + zs_read(&s, f->t[s1].bits);
            if (s.pos < 0) { w[nw++] = f->t[s2].sym; break; }
            if (nw > 254) { free(f); return -1; }
            w[nw++] = f->t[s2].sym; s2 = f->t[s2].base + zs_read(&s, f->t[s2].bits);
            if (s.pos < 0) { w[nw++] = f->t[s1].sym; break; }
        }
        free(f);
    }
    uint32_t total = 0;
    for (int i = 0; i < nw; i++) { if (w[i] > ZS_HUF_MAX) return -1; if (w[i]) total += 1u << (w[i] - 1); }
    if (!total || nw > 255) return -1;
    int bits = zs_highbit(total) + 1;
    uint32_t left = (1u << bits) - total;
    if (bits > ZS_HUF_MAX || (left & (left - 1))) return -1;
    w[nw++] = (uint8_t)(zs_highbit(left) + 1);   /* the last symbol's weight: what fills the tree */
    uint32_t rank[ZS_HUF_MAX + 2] = {0}, start[ZS_HUF_MAX + 2] = {0}, next = 0;
    for (int i = 0; i < nw; i++) rank[w[i]]++;
    for (int k = 1; k <= bits; k++) { start[k] = next; next += rank[k] << (k - 1); }
    h->bits = bits;
    for (int i = 0; i < nw; i++) {
        if (!w[i]) continue;
        uint32_t len = 1u << (w[i] - 1);
        for (uint32_t k = 0; k < len; k++) { h->t[start[w[i]] + k].sym = (uint8_t)i; h->t[start[w[i]] + k].nb = (uint8_t)(bits + 1 - w[i]); }
        start[w[i]] += len;
    }
    return used;
}
static int zs_huf_stream(const struct zs_huf *h, const uint8_t *b, size_t n, uint8_t *out, size_t count) {
    struct zs_bwd s;
    if (zs_bwd_init(&s, b, n)) return -1;
    for (size_t i = 0; i < count; i++) {
        uint32_t k = zs_peek(&s, h->bits);
        out[i] = h->t[k].sym; s.pos -= h->t[k].nb;
        if (s.pos < 0) return -1;
    }
    return s.pos == 0 ? 0 : -1;
}

/* ---- sequences' codes ---- */
static const uint32_t LL_BASE[36] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40,
                                     48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
static const uint8_t LL_BITS[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10,
                                    11, 12, 13, 14, 15, 16};
static const uint32_t ML_BASE[53] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
                                     27, 28, 29, 30, 31, 32, 33, 34, 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259,
                                     515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
static const uint8_t ML_BITS[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                    0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const int16_t LL_DEF[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1,
                                   1, -1, -1, -1, -1};
static const int16_t ML_DEF[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                   1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
static const int16_t OF_DEF[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

/* ---- the frame ---- */
struct zs_ctx {
    uint8_t *out; size_t n, cap;
    struct zs_huf huf; int have_huf;
    struct zs_fse ll, of, ml; int have_ll, have_of, have_ml;
    uint32_t rep[3];
    uint8_t lit[ZS_MAX_BLOCK];
};
static int zs_room(struct zs_ctx *c, size_t more) {
    if (c->n + more <= c->cap) return 0;
    if (c->n + more > ZS_MAX_OUT) return -1;
    size_t cap = c->cap ? c->cap : 65536;
    while (cap < c->n + more) cap *= 2;
    uint8_t *o = realloc(c->out, cap);
    if (!o) return -1;
    c->out = o; c->cap = cap;
    return 0;
}
static long zs_literals(struct zs_ctx *c, const uint8_t *b, size_t n, size_t *nlit) {
    if (!n) return -1;
    int type = b[0] & 3, fmt = (b[0] >> 2) & 3;
    if (type < 2) {   /* raw, RLE */
        size_t size, hl;
        if (fmt == 0 || fmt == 2) { size = b[0] >> 3; hl = 1; }
        else if (fmt == 1) { if (n < 2) return -1; size = (b[0] >> 4) + ((size_t)b[1] << 4); hl = 2; }
        else { if (n < 3) return -1; size = (b[0] >> 4) + ((size_t)b[1] << 4) + ((size_t)b[2] << 12); hl = 3; }
        if (size > ZS_MAX_BLOCK) return -1;
        if (type == 0) { if (hl + size > n) return -1; memcpy(c->lit, b + hl, size); *nlit = size; return (long)(hl + size); }
        if (hl + 1 > n) return -1;
        memset(c->lit, b[hl], size); *nlit = size;
        return (long)(hl + 1);
    }
    size_t regen, comp, hl; int streams = fmt == 0 ? 1 : 4;
    if (fmt < 2) { if (n < 3) return -1; uint32_t h = (uint32_t)zs_le(b, n, 0, 3); regen = (h >> 4) & 0x3FF; comp = (h >> 14) & 0x3FF; hl = 3; }
    else if (fmt == 2) { if (n < 4) return -1; uint32_t h = (uint32_t)zs_le(b, n, 0, 4); regen = (h >> 4) & 0x3FFF; comp = (h >> 18) & 0x3FFF; hl = 4; }
    else { if (n < 5) return -1; uint64_t h = zs_le(b, n, 0, 5); regen = (size_t)((h >> 4) & 0x3FFFF); comp = (size_t)((h >> 22) & 0x3FFFF); hl = 5; }
    if (regen > ZS_MAX_BLOCK || hl + comp > n) return -1;
    const uint8_t *p = b + hl; size_t left = comp;
    if (type == 2) {
        long t = zs_huf_read(&c->huf, p, left);
        if (t < 0) return -1;
        c->have_huf = 1; p += t; left -= (size_t)t;
    } else if (!c->have_huf) return -1;
    if (streams == 1) { if (zs_huf_stream(&c->huf, p, left, c->lit, regen)) return -1; }
    else {
        if (left < 6) return -1;
        size_t s[4]; s[0] = p[0] | (size_t)p[1] << 8; s[1] = p[2] | (size_t)p[3] << 8; s[2] = p[4] | (size_t)p[5] << 8;
        if (s[0] + s[1] + s[2] + 6 > left) return -1;
        s[3] = left - 6 - s[0] - s[1] - s[2];
        size_t seg = (regen + 3) / 4, at = 0; const uint8_t *q = p + 6;
        for (int k = 0; k < 4; k++) {
            size_t cnt = k < 3 ? seg : regen - 3 * seg;
            if (k == 3 && 3 * seg > regen) return -1;
            if (zs_huf_stream(&c->huf, q, s[k], c->lit + at, cnt)) return -1;
            q += s[k]; at += cnt;
        }
    }
    *nlit = regen;
    return (long)(hl + comp);
}
static long zs_table(struct zs_fse *f, int *have, int mode, const uint8_t *b, size_t n, const int16_t *def, int ndef,
                     int deflog, int max_sym, int max_log) {
    switch (mode) {
    case 0: if (zs_fse_build(f, def, ndef, deflog)) return -1; *have = 1; return 0;
    case 1: if (!n || b[0] > max_sym) return -1; zs_fse_rle(f, b[0]); *have = 1; return 1;
    case 2: { long t = zs_fse_read(f, b, n, max_sym, max_log); if (t < 0) return -1; *have = 1; return t; }
    default: return *have ? 0 : -1;
    }
}
static int zs_sequences(struct zs_ctx *c, const uint8_t *b, size_t n, size_t nlit) {
    size_t at = 0, nseq;
    if (n < 1) return -1;
    if (b[0] < 128) { nseq = b[0]; at = 1; }
    else if (b[0] < 255) { if (n < 2) return -1; nseq = ((size_t)(b[0] - 128) << 8) + b[1]; at = 2; }
    else { if (n < 3) return -1; nseq = b[1] + ((size_t)b[2] << 8) + 0x7F00; at = 3; }
    if (!nseq) {   /* only literals */
        if (zs_room(c, nlit)) return -1;
        memcpy(c->out + c->n, c->lit, nlit); c->n += nlit;
        return 0;
    }
    if (at >= n) return -1;
    int modes = b[at++];
    if (modes & 3) return -1;   /* reserved bits */
    long t;
    if ((t = zs_table(&c->ll, &c->have_ll, (modes >> 6) & 3, b + at, n - at, LL_DEF, 36, 6, 35, 9)) < 0) return -1;
    at += (size_t)t;
    if ((t = zs_table(&c->of, &c->have_of, (modes >> 4) & 3, b + at, n - at, OF_DEF, 29, 5, 31, 8)) < 0) return -1;
    at += (size_t)t;
    if ((t = zs_table(&c->ml, &c->have_ml, (modes >> 2) & 3, b + at, n - at, ML_DEF, 53, 6, 52, 9)) < 0) return -1;
    at += (size_t)t;
    struct zs_bwd s;
    if (at >= n || zs_bwd_init(&s, b + at, n - at)) return -1;
    uint32_t sll = zs_read(&s, c->ll.log), sof = zs_read(&s, c->of.log), sml = zs_read(&s, c->ml.log);
    size_t lp = 0;
    for (size_t i = 0; i < nseq; i++) {
        int ofc = c->of.t[sof].sym, llc = c->ll.t[sll].sym, mlc = c->ml.t[sml].sym;
        if (ofc > 31 || llc > 35 || mlc > 52) return -1;
        uint32_t ofv = (1u << ofc) + zs_read(&s, ofc);
        uint32_t ml = ML_BASE[mlc] + zs_read(&s, ML_BITS[mlc]);
        uint32_t ll = LL_BASE[llc] + zs_read(&s, LL_BITS[llc]);
        uint32_t off;
        if (ofv > 3) { off = ofv - 3; c->rep[2] = c->rep[1]; c->rep[1] = c->rep[0]; c->rep[0] = off; }
        else {
            uint32_t k = ofv + (ll == 0);
            if (k == 1) off = c->rep[0];
            else if (k == 2) { off = c->rep[1]; c->rep[1] = c->rep[0]; c->rep[0] = off; }
            else if (k == 3) { off = c->rep[2]; c->rep[2] = c->rep[1]; c->rep[1] = c->rep[0]; c->rep[0] = off; }
            else { off = c->rep[0] - 1; c->rep[2] = c->rep[1]; c->rep[1] = c->rep[0]; c->rep[0] = off; }
        }
        if (i + 1 < nseq) {
            sll = c->ll.t[sll].base + zs_read(&s, c->ll.t[sll].bits);
            sml = c->ml.t[sml].base + zs_read(&s, c->ml.t[sml].bits);
            sof = c->of.t[sof].base + zs_read(&s, c->of.t[sof].bits);
        }
        if (s.pos < 0 || ll > nlit - lp || zs_room(c, (size_t)ll + ml)) return -1;
        memcpy(c->out + c->n, c->lit + lp, ll); c->n += ll; lp += ll;
        if (!off || off > c->n) return -1;
        uint8_t *d = c->out + c->n; const uint8_t *src = d - off;
        for (uint32_t k = 0; k < ml; k++) d[k] = src[k];   /* overlapping copies repeat */
        c->n += ml;
    }
    if (s.pos != 0) return -1;
    if (zs_room(c, nlit - lp)) return -1;
    memcpy(c->out + c->n, c->lit + lp, nlit - lp); c->n += nlit - lp;
    return 0;
}

int lrh_zstd_decode(const uint8_t *b, size_t n, uint8_t **out, size_t *nout) {
    *out = NULL; *nout = 0;
    if (n < 6 || zs_le(b, n, 0, 4) != 0xFD2FB528u) return -1;
    int fhd = b[4], fcs_flag = fhd >> 6, single = (fhd >> 5) & 1, cksum = (fhd >> 2) & 1, did = fhd & 3;
    if (fhd & 8) return -1;   /* reserved */
    size_t at = 5 + (single ? 0 : 1);
    at += did == 0 ? 0 : did == 1 ? 1 : did == 2 ? 2 : 4;
    int fcs_n = fcs_flag == 0 ? (single ? 1 : 0) : fcs_flag == 1 ? 2 : fcs_flag == 2 ? 4 : 8;
    if (at + (size_t)fcs_n > n) return -1;
    uint64_t fcs = fcs_n ? zs_le(b, n, (long)at, fcs_n) + (fcs_n == 2 ? 256 : 0) : 0;
    at += (size_t)fcs_n;
    if (did) return -1;   /* no dictionaries here */
    struct zs_ctx *c = calloc(1, sizeof *c);
    if (!c) return -1;
    c->rep[0] = 1; c->rep[1] = 4; c->rep[2] = 8;
    if (fcs_n && (fcs > ZS_MAX_OUT || zs_room(c, (size_t)fcs))) goto bad;
    for (;;) {
        if (at + 3 > n) goto bad;
        uint32_t h = (uint32_t)zs_le(b, n, (long)at, 3); at += 3;
        int last = h & 1, type = (h >> 1) & 3; size_t size = h >> 3;
        if (type == 0) {
            if (at + size > n || zs_room(c, size)) goto bad;
            memcpy(c->out + c->n, b + at, size); c->n += size; at += size;
        } else if (type == 1) {
            if (at + 1 > n || zs_room(c, size)) goto bad;
            memset(c->out + c->n, b[at], size); c->n += size; at += 1;
        } else if (type == 2) {
            if (size > ZS_MAX_BLOCK || at + size > n) goto bad;
            size_t nlit = 0;
            long t = zs_literals(c, b + at, size, &nlit);
            if (t < 0 || zs_sequences(c, b + at + t, size - (size_t)t, nlit)) goto bad;
            at += size;
        } else goto bad;
        if (last) break;
    }
    if (cksum && at + 4 > n) goto bad;
    if (fcs_n && c->n != fcs) goto bad;
    *out = c->out; *nout = c->n;
    free(c);
    return 0;
bad:
    free(c->out); free(c);
    return -1;
}

/* a frame storing data in raw blocks (content size given, no checksum) */
int lrh_zstd_store(const uint8_t *b, size_t n, uint8_t **out, size_t *nout) {
    size_t blocks = n ? (n + ZS_MAX_BLOCK - 1) / ZS_MAX_BLOCK : 1, size = 9 + blocks * 3 + n;
    uint8_t *o = malloc(size), *p = o;
    if (!o || n > 0xFFFFFFFFu) { free(o); return -1; }
    *p++ = 0x28; *p++ = 0xB5; *p++ = 0x2F; *p++ = 0xFD;
    *p++ = 0xA0;   /* 4-byte content size, single segment */
    for (int i = 0; i < 4; i++) *p++ = (uint8_t)(n >> (8 * i));
    size_t at = 0;
    for (size_t k = 0; k < blocks; k++) {
        size_t len = n - at < ZS_MAX_BLOCK ? n - at : ZS_MAX_BLOCK;
        uint32_t h = (uint32_t)(len << 3) | (k + 1 == blocks ? 1u : 0u);
        *p++ = (uint8_t)h; *p++ = (uint8_t)(h >> 8); *p++ = (uint8_t)(h >> 16);
        memcpy(p, b + at, len); p += len; at += len;
    }
    *out = o; *nout = (size_t)(p - o);
    return 0;
}
