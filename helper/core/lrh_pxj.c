/* lrh_pxj.c: the one per-synth adapter of the plug-in presets: XferJson preset files (Xfer Records' wavetable synth,
 * version 2). The container: "XferJson\0", the JSON header's length (u64), the JSON header (name, author, tags,
 * description, versions), the CBOR body's length (u32), a kind (u32) and the CBOR map of the sound, Zstandard-
 * compressed. The plug-in's own processor and controller states use the same container: the processor's map without
 * the keys only the editor and the preset browser read (the controller keeps them), each with its own header
 * (component, versions, the MD5 of the compressed payload). Remove this adapter: this file, its line in
 * lrh_presets.c's ADAPTERS, its declarations in lrh.h and its name in the build scripts. */
#include "lrh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int put_s(struct pp_buf *o, const char *s) { return pp_put(o, s, strlen(s)); }
static int put_le(struct pp_buf *o, uint64_t v, int n) { uint8_t b[8]; for (int i = 0; i < n; i++) b[i] = (uint8_t)(v >> (8 * i)); return pp_put(o, b, (size_t)n); }
static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
static uint64_t le(const uint8_t *b, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = (v << 8) | b[i]; return v; }

/* ---- MD5 (RFC 1321) ---- */
static uint32_t rol(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
void pp_md5(const void *data, size_t n, uint8_t out[16]) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8,
        0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
        0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87,
        0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039,
        0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
        0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9,
                              14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15,
                              21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    const uint8_t *p = data;
    size_t total = n + 9, blocks = (total + 63) / 64;
    for (size_t blk = 0; blk < blocks; blk++) {
        uint8_t chunk[64];
        for (int i = 0; i < 64; i++) {
            size_t k = blk * 64 + (size_t)i;
            chunk[i] = k < n ? p[k] : k == n ? 0x80 : 0;
        }
        if (blk == blocks - 1) for (int i = 0; i < 8; i++) chunk[56 + i] = (uint8_t)(((uint64_t)n * 8) >> (8 * i));
        uint32_t w[16];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)le(chunk + 4 * i, 4);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; i++) {
            uint32_t f; int g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = (7 * i) % 16; }
            uint32_t t = d; d = c; c = b;
            b = b + rol(a + f + K[i] + w[g], R[i]);
            a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    }
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(h[i / 4] >> (8 * (i % 4)));
}

/* ---- CBOR (RFC 8949): the item lengths a map needs ---- */
static int cb_head(const uint8_t *b, size_t n, size_t *at, int *mt, uint64_t *arg, int *indef) {
    if (*at >= n) return -1;
    uint8_t ib = b[(*at)++];
    int ai = ib & 31; *mt = ib >> 5; *indef = 0;
    if (ai < 24) { *arg = (uint64_t)ai; return 0; }
    if (ai == 31) { *indef = 1; *arg = 0; return 0; }
    int k = ai == 24 ? 1 : ai == 25 ? 2 : ai == 26 ? 4 : ai == 27 ? 8 : -1;
    if (k < 0 || *at + (size_t)k > n) return -1;
    uint64_t v = 0;
    for (int i = 0; i < k; i++) v = (v << 8) | b[*at + (size_t)i];
    *at += (size_t)k; *arg = v;
    return 0;
}
static int cb_skip(const uint8_t *b, size_t n, size_t *at, int depth) {
    int mt, indef; uint64_t arg;
    if (depth > 64 || cb_head(b, n, at, &mt, &arg, &indef)) return -1;
    switch (mt) {
    case 0: case 1: return 0;
    case 2: case 3:
        if (indef) { while (*at < n && b[*at] != 0xFF) if (cb_skip(b, n, at, depth + 1)) return -1; if (*at >= n) return -1; (*at)++; return 0; }
        if (arg > n - *at) return -1;
        *at += (size_t)arg; return 0;
    case 4: case 5:
        if (indef) { while (*at < n && b[*at] != 0xFF) if (cb_skip(b, n, at, depth + 1)) return -1; if (*at >= n) return -1; (*at)++; return 0; }
        for (uint64_t i = 0; i < arg * (mt == 5 ? 2 : 1); i++) if (cb_skip(b, n, at, depth + 1)) return -1;
        return 0;
    case 6: return cb_skip(b, n, at, depth + 1);
    default: return indef ? -1 : 0;   /* simple values and floats: the head held them */
    }
}
struct cb_item { const uint8_t *k; size_t kn; const uint8_t *v; size_t vn; };   /* a text key, the value's bytes */
static int cb_map(const uint8_t *b, size_t n, struct cb_item *it, int max, size_t *end) {   /* a map with text keys */
    size_t at = 0; int mt, indef; uint64_t cnt;
    if (cb_head(b, n, &at, &mt, &cnt, &indef) || mt != 5) return -1;
    int k = 0;
    for (uint64_t i = 0; indef ? (at < n && b[at] != 0xFF) : i < cnt; i++) {
        uint64_t kl; int kmt, kin;
        if (cb_head(b, n, &at, &kmt, &kl, &kin) || kmt != 3 || kin || kl > n - at || k >= max) return -1;
        it[k].k = b + at; it[k].kn = (size_t)kl; at += (size_t)kl;
        size_t vs = at;
        if (cb_skip(b, n, &at, 0)) return -1;
        it[k].v = b + vs; it[k].vn = at - vs; k++;
    }
    if (indef) { if (at >= n) return -1; at++; }
    if (end) *end = at;
    return k;
}
static int cb_key_is(const struct cb_item *i, const char *s) { return i->kn == strlen(s) && !memcmp(i->k, s, i->kn); }
static int cb_put_head(struct pp_buf *o, int mt, uint64_t v) {
    uint8_t h[9]; int n;
    if (v < 24) { h[0] = (uint8_t)(mt << 5 | (int)v); n = 1; }
    else if (v < 256) { h[0] = (uint8_t)(mt << 5 | 24); h[1] = (uint8_t)v; n = 2; }
    else if (v < 65536) { h[0] = (uint8_t)(mt << 5 | 25); h[1] = (uint8_t)(v >> 8); h[2] = (uint8_t)v; n = 3; }
    else { h[0] = (uint8_t)(mt << 5 | 26); for (int i = 0; i < 4; i++) h[1 + i] = (uint8_t)(v >> (24 - 8 * i)); n = 5; }
    return pp_put(o, h, (size_t)n);
}
static int cb_put_text(struct pp_buf *o, const char *s) { return cb_put_head(o, 3, strlen(s)) | pp_put(o, s, strlen(s)); }
static int cb_put_f32(struct pp_buf *o, float f) { uint32_t u; memcpy(&u, &f, 4); uint8_t b[5] = {0xFA, (uint8_t)(u >> 24), (uint8_t)(u >> 16), (uint8_t)(u >> 8), (uint8_t)u}; return pp_put(o, b, 5); }
static double cb_num(const uint8_t *b, size_t n) {   /* a number value, NAN otherwise */
    size_t at = 0; int mt, indef; uint64_t arg;
    if (!n) return NAN;
    if (b[0] == 0xFA && n >= 5) { uint32_t u = be32(b + 1); float f; memcpy(&f, &u, 4); return f; }
    if (b[0] == 0xFB && n >= 9) { uint64_t u = ((uint64_t)be32(b + 1) << 32) | be32(b + 5); double d; memcpy(&d, &u, 8); return d; }
    if (cb_head(b, n, &at, &mt, &arg, &indef)) return NAN;
    return mt == 0 ? (double)arg : mt == 1 ? -1.0 - (double)arg : NAN;
}

/* ---- XferJson containers ---- */
struct xj { const char *json; size_t njson; uint32_t raw_len, kind; const uint8_t *z; size_t nz; };
static int xj_parse(const uint8_t *b, size_t n, struct xj *x) {
    if (n < 25 || memcmp(b, "XferJson", 9)) return -1;
    uint64_t jl = le(b + 9, 8);
    if (jl > n - 25) return -1;
    x->json = (const char *)b + 17; x->njson = (size_t)jl;
    x->raw_len = (uint32_t)le(b + 17 + jl, 4); x->kind = (uint32_t)le(b + 21 + jl, 4);
    x->z = b + 25 + jl; x->nz = n - 25 - (size_t)jl;
    return 0;
}
int pp_xj_meta(const uint8_t *b, size_t n, char *name, size_t nn, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd) {
    struct xj x;
    if (xj_parse(b, n, &x)) {   /* the head of a big file: the JSON may be cut, keys before the cut still count */
        if (n < 17 || memcmp(b, "XferJson", 9)) return -1;
        x.json = (const char *)b + 17; x.njson = n - 17;
    }
    char ft[64];
    if (pp_json_str(x.json, x.njson, "fileType", ft, sizeof ft) || strlen(ft) < 6 || strcmp(ft + strlen(ft) - 6, "Preset")) return -1;
    pp_json_str(x.json, x.njson, "presetName", name, nn);
    pp_json_str(x.json, x.njson, "presetAuthor", author, na);
    pp_json_strs(x.json, x.njson, "tags", tags, nt);
    pp_json_str(x.json, x.njson, "presetDescription", desc, nd);
    return 0;
}
static int xj_build(struct pp_buf *o, const char *header, const struct pp_buf *raw, uint32_t kind) {
    uint8_t *z; size_t nz;
    if (lrh_zstd_store(raw->b, raw->n, &z, &nz)) return -1;
    uint8_t h[16]; pp_md5(z, nz, h);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    struct pp_buf j = {0};
    /* the header's keys in sorted order; "hash" goes between "component" and the rest */
    const char *rest = strchr(header, ',');
    char comp[64]; snprintf(comp, sizeof comp, "%.*s", rest ? (int)(rest - header) : 0, header);
    put_s(&j, comp); put_s(&j, ",\"hash\":\""); put_s(&j, hex); put_s(&j, "\""); put_s(&j, rest ? rest : "}");
    o->n = 0;
    int r = pp_put(o, "XferJson", 9) || put_le(o, j.n, 8) || pp_put(o, j.b, j.n) || put_le(o, raw->n, 4) || put_le(o, kind, 4) || pp_put(o, z, nz);
    free(z); pp_free(&j);
    return r ? -1 : 0;
}
/* keys of the preset that only the editor and the preset browser read: not in the processor's state */
static int xj_editor_key(const struct cb_item *i) {
    static const char *const K[] = {"ClipPlayer", "Filter", "GranularOsc", "MultiSampleOsc", "Osc", "SpectralOsc", "WTOsc",
                                    "arpBankDisplayName", "clipBankDisplayName", "fileType", "presetAuthor",
                                    "presetDescription", "presetName", NULL};
    for (int k = 0; K[k]; k++) if (cb_key_is(i, K[k])) return 1;
    return i->kn >= 3 && !memcmp(i->k + i->kn - 3, "GUI", 3);   /* the editor window's own state */
}
#define XJ_STATE_VERSION 10.0f   /* the state version the plug-in writes for itself (earlier ones are read too) */
/* a preset file -> the processor and controller states; expect: "<macro name>\t<value 0..1>\n" lines (the macros as
 * Live shows them once the plug-in has the state) */
int pp_xj_states(const uint8_t *b, size_t n, const char *product_version, const char *path,
                 struct pp_buf *proc, struct pp_buf *ctl, char *expect, size_t nexp) {
    struct xj x;
    if (expect && nexp) expect[0] = 0;
    if (xj_parse(b, n, &x)) return -1;
    uint8_t *raw; size_t nraw;
    if (lrh_zstd_decode(x.z, x.nz, &raw, &nraw)) return -1;
    if (nraw != x.raw_len) { free(raw); return -1; }
    static struct cb_item it[1024];   /* one conversion at a time (lrh_presets.c serialises them) */
    size_t end;
    int cnt = cb_map(raw, nraw, it, 1024, &end);
    if (cnt <= 0 || end != nraw) { free(raw); return -1; }
    struct pp_buf p = {0}, c = {0};
    int np = 0, nc = 0;
    for (int i = 0; i < cnt; i++) {
        int ver = cb_key_is(&it[i], "version") || cb_key_is(&it[i], "productVersion") || cb_key_is(&it[i], "component");
        if (!ver && !xj_editor_key(&it[i])) np++;
        if (!ver && !cb_key_is(&it[i], "fileType")) nc++;
    }
    cb_put_head(&p, 5, (uint64_t)np + 3);
    cb_put_head(&c, 5, (uint64_t)nc + 4 + (path ? 1 : 0));
    size_t ek = 0;
    for (int i = 0; i < cnt; i++) {
        int ver = cb_key_is(&it[i], "version") || cb_key_is(&it[i], "productVersion") || cb_key_is(&it[i], "component");
        if (ver) continue;
        struct pp_buf *dst[2] = {xj_editor_key(&it[i]) ? NULL : &p, cb_key_is(&it[i], "fileType") ? NULL : &c};
        for (int d = 0; d < 2; d++) if (dst[d]) { cb_put_head(dst[d], 3, it[i].kn); pp_put(dst[d], it[i].k, it[i].kn); pp_put(dst[d], it[i].v, it[i].vn); }
        if (expect && it[i].kn == 6 && !memcmp(it[i].k, "Macro", 5)) {   /* a macro: {name, plainParams: {kParamValue}} */
            struct cb_item m[16], pv[16];
            int nm = cb_map(it[i].v, it[i].vn, m, 16, NULL);
            char mname[64] = ""; double v = NAN;
            for (int k = 0; k < nm; k++) {
                if (cb_key_is(&m[k], "name")) {
                    size_t at = 0; int mt, in; uint64_t l;
                    if (!cb_head(m[k].v, m[k].vn, &at, &mt, &l, &in) && mt == 3 && !in && l < sizeof mname && l <= m[k].vn - at) { memcpy(mname, m[k].v + at, (size_t)l); mname[l] = 0; }
                } else if (cb_key_is(&m[k], "plainParams")) {
                    int npv = cb_map(m[k].v, m[k].vn, pv, 16, NULL);
                    for (int q = 0; q < npv; q++) if (cb_key_is(&pv[q], "kParamValue")) v = cb_num(pv[q].v, pv[q].vn);
                }
            }
            for (char *s = mname; *s; s++) if (*s == '\t' || *s == '\n') *s = ' ';
            if (mname[0] && isfinite(v) && ek < nexp) ek += (size_t)snprintf(expect + ek, nexp - ek, "%s\t%.4f\n", mname, v / 100.0);
            if (ek >= nexp) { ek = nexp - 1; expect[ek] = 0; }
        }
    }
    cb_put_text(&p, "component"); cb_put_text(&p, "processor");
    cb_put_text(&p, "version"); cb_put_f32(&p, XJ_STATE_VERSION);
    cb_put_text(&p, "productVersion"); cb_put_text(&p, product_version);
    cb_put_text(&c, "component"); cb_put_text(&c, "controller");
    cb_put_text(&c, "version"); cb_put_f32(&c, XJ_STATE_VERSION);
    cb_put_text(&c, "productVersion"); cb_put_text(&c, product_version);
    cb_put_text(&c, "presetHasBeenEdited"); pp_put(&c, "\xF4", 1);
    if (path) { cb_put_text(&c, "selectedPresetPath"); cb_put_text(&c, path); }
    free(raw);
    /* the headers: copied from the preset's (product, url, vendor; the controller also name, author, description) */
    struct pp_buf hp = {0}, hc = {0};
    const char *pk[] = {"presetAuthor", "presetDescription", "presetName", "product", "productVersion", "url", "vendor", "version"};
    for (int h = 0; h < 2; h++) {
        struct pp_buf *o = h ? &hc : &hp;
        put_s(o, h ? "{\"component\":\"controller\"" : "{\"component\":\"processor\"");
        for (int k = 0; k < 8; k++) {
            if (!h && !strncmp(pk[k], "preset", 6)) continue;
            char kv[80];
            if (!strcmp(pk[k], "productVersion")) {
                put_s(o, ",\"productVersion\":\""); put_s(o, product_version); put_s(o, "\"");
            } else if (!strcmp(pk[k], "version")) {
                snprintf(kv, sizeof kv, ",\"version\":%.1f", (double)XJ_STATE_VERSION); put_s(o, kv);
            } else {
                size_t l; const char *v = pp_json_raw(x.json, x.njson, pk[k], &l);
                if (!v) continue;
                snprintf(kv, sizeof kv, ",\"%s\":", pk[k]); put_s(o, kv); pp_put(o, v, l);
            }
        }
        put_s(o, "}"); pp_put(o, "", 1);
    }
    int r = xj_build(proc, (const char *)hp.b, &p, x.kind) || xj_build(ctl, (const char *)hc.b, &c, x.kind);
    pp_free(&p); pp_free(&c); pp_free(&hp); pp_free(&hc);
    return r ? -1 : 0;
}
/* a state made by pp_xj_states, checked whole: the header names the component, its hash is the payload's MD5, the
 * payload decodes to its size and is one CBOR map that holds "component" */
int pp_xj_check(const uint8_t *b, size_t n, const char *component) {
    struct xj x;
    if (xj_parse(b, n, &x)) return -1;
    char c[32]; if (pp_json_str(x.json, x.njson, "component", c, sizeof c) || strcmp(c, component)) return -1;
    char hash[40]; if (pp_json_str(x.json, x.njson, "hash", hash, sizeof hash)) return -1;
    uint8_t h[16]; pp_md5(x.z, x.nz, h);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    if (strcmp(hex, hash)) return -1;
    uint8_t *raw; size_t nraw;
    if (lrh_zstd_decode(x.z, x.nz, &raw, &nraw)) return -1;
    static struct cb_item it[1024];
    size_t end; int cnt = cb_map(raw, nraw, it, 1024, &end), ok = cnt > 0 && end == nraw && nraw == x.raw_len;
    int has = 0;
    for (int i = 0; ok && i < cnt; i++) has |= cb_key_is(&it[i], "component");
    free(raw);
    return ok && has ? 0 : -1;
}

