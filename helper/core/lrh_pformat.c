/* lrh_pformat.c: plug-in preset files and the plug-in states made from them (pure functions over buffers; the index
 * and the requests are lrh_presets.c). Live loads a plug-in preset from a VST3 preset file (.vstpreset: the plug-in's
 * component and controller states) or an Audio Unit preset (.aupreset: the plug-in's class info, a property list).
 * The standard containers other hosts use are read here, for any plug-in:
 *   VST2 program and bank files (.fxp / .fxb, "CcnK"): a program's or a bank's opaque chunk ("FPCh" / "FBCh": the
 *     plug-in's own state) or parameter values ("FxCk" / "FxBk": a bank's first program)
 *   NKS presets (.nksf / .nksfx, a RIFF "NIKS" file): "NISI" the metadata (name, author, vendor, bank chain, types,
 *     modes, characters), "PLID" the plug-in (its VST2 id, or its VST3 class id), "PCHK" the plug-in's state chunk;
 *     NISI and PLID are MessagePack maps
 * A plug-in's state from such a chunk is written the ways plug-ins read it, as VST3 or AU states (which of them a
 * plug-in takes is found out by loading, presets.py): the chunk as the VST3 component state; the chunk inside a VST2
 * bank after a "VstW" header (VST3 plug-ins that load their VST2 states); the chunk as an AU class info's
 * "jucePluginState" or "vstdata". */
#include "lrh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const void *pp_memmem(const void *h, size_t hn, const void *n, size_t nn) {
    if (!nn) return h;
    for (const uint8_t *p = h, *e = (const uint8_t *)h + hn; p + nn <= e; p++) {
        p = memchr(p, *(const uint8_t *)n, (size_t)(e - p));
        if (!p || p + nn > e) return NULL;
        if (!memcmp(p, n, nn)) return p;
    }
    return NULL;
}

/* ---- buffers ---- */
int pp_put(struct pp_buf *o, const void *p, size_t n) {
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 4096;
        while (cap < o->n + n) cap *= 2;
        uint8_t *b = realloc(o->b, cap);
        if (!b) return -1;
        o->b = b; o->cap = cap;
    }
    if (n) memcpy(o->b + o->n, p, n);
    o->n += n;
    return 0;
}
static int put_s(struct pp_buf *o, const char *s) { return pp_put(o, s, strlen(s)); }
static int put_be32(struct pp_buf *o, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; return pp_put(o, b, 4); }
static int put_le(struct pp_buf *o, uint64_t v, int n) { uint8_t b[8]; for (int i = 0; i < n; i++) b[i] = (uint8_t)(v >> (8 * i)); return pp_put(o, b, (size_t)n); }
void pp_free(struct pp_buf *o) { free(o->b); o->b = NULL; o->n = o->cap = 0; }
static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
static uint64_t le(const uint8_t *b, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = (v << 8) | b[i]; return v; }

/* ---- JSON: top-level values of a flat object (what preset headers need) ---- */
static const char *js_skip_ws(const char *p, const char *e) { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; return p; }
static const char *js_skip_str(const char *p, const char *e) {   /* p at '"': past the closing quote, NULL if open */
    for (p++; p < e; p++) { if (*p == '\\') p++; else if (*p == '"') return p + 1; }
    return NULL;
}
static const char *js_skip_value(const char *p, const char *e) {
    p = js_skip_ws(p, e);
    if (p >= e) return NULL;
    if (*p == '"') return js_skip_str(p, e);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        for (; p < e; p++) {
            if (*p == '"') { p = js_skip_str(p, e); if (!p) return NULL; p--; }
            else if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
        }
        return NULL;
    }
    while (p < e && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}
/* the raw text of a top-level key's value (from its first character), its length in *len; NULL: not there. A
 * truncated object (the head of a big file) still finds keys before the cut. */
const char *pp_json_raw(const char *j, size_t n, const char *key, size_t *len) {
    const char *p = j, *e = j + n;
    p = js_skip_ws(p, e);
    if (p >= e || *p != '{') return NULL;
    p++;
    size_t kl = strlen(key);
    for (;;) {
        p = js_skip_ws(p, e);
        if (p >= e || *p != '"') return NULL;
        const char *ks = p + 1, *ke = js_skip_str(p, e);
        if (!ke) return NULL;
        p = js_skip_ws(ke, e);
        if (p >= e || *p != ':') return NULL;
        p = js_skip_ws(p + 1, e);
        const char *ve = js_skip_value(p, e);
        if (!ve) return NULL;
        if ((size_t)(ke - 1 - ks) == kl && !memcmp(ks, key, kl)) { *len = (size_t)(ve - p); return p; }
        p = js_skip_ws(ve, e);
        if (p < e && *p == ',') p++;
        else return NULL;
    }
}
static void put_utf8(char *o, size_t no, size_t *k, uint32_t c) {
    char b[4]; int n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 63)); b[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 63)); b[2] = (char)(0x80 | ((c >> 6) & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
    if (*k + (size_t)n < no) { memcpy(o + *k, b, (size_t)n); *k += (size_t)n; }
}
/* a JSON string token (with quotes) as UTF-8 text, control characters as spaces */
static void js_unescape(const char *p, size_t n, char *out, size_t no) {
    size_t k = 0;
    if (no) out[0] = 0;
    if (n < 2 || *p != '"') return;
    const char *e = p + n - 1;
    for (p++; p < e && k + 1 < no; p++) {
        uint32_t c = (unsigned char)*p;
        if (c == '\\' && p + 1 < e) {
            p++;
            switch (*p) {
            case 'n': case 'r': case 't': case 'b': case 'f': c = ' '; break;
            case 'u':
                if (p + 4 < e) {
                    char h[5] = {p[1], p[2], p[3], p[4], 0}; c = (uint32_t)strtoul(h, NULL, 16); p += 4;
                    if (c >= 0xD800 && c < 0xDC00 && p + 6 < e && p[1] == '\\' && p[2] == 'u') {
                        char l[5] = {p[3], p[4], p[5], p[6], 0}; uint32_t lo = (uint32_t)strtoul(l, NULL, 16);
                        if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                    }
                }
                break;
            default: c = (unsigned char)*p;
            }
            if (c < 32) c = ' ';
            put_utf8(out, no, &k, c);
        } else { if (c < 32) c = ' '; if (k + 1 < no) out[k++] = (char)c; }
    }
    out[k] = 0;
}
int pp_json_str(const char *j, size_t n, const char *key, char *out, size_t no) {
    size_t l; const char *v = pp_json_raw(j, n, key, &l);
    if (no) out[0] = 0;
    if (!v || *v != '"') return -1;
    js_unescape(v, l, out, no);
    return 0;
}
int pp_json_strs(const char *j, size_t n, const char *key, char *out, size_t no) {   /* an array of strings, ", " joined */
    size_t l; const char *v = pp_json_raw(j, n, key, &l), *e;
    if (no) out[0] = 0;
    if (!v || *v != '[') return -1;
    e = v + l;
    size_t k = 0;
    for (const char *p = v + 1; p < e;) {
        p = js_skip_ws(p, e);
        if (p >= e || *p != '"') break;
        const char *q = js_skip_str(p, e);
        if (!q) break;
        char item[128]; js_unescape(p, (size_t)(q - p), item, sizeof item);
        if (item[0]) k += (size_t)snprintf(out + k, k < no ? no - k : 0, "%s%s", k ? ", " : "", item);
        if (k >= no) { out[no - 1] = 0; break; }
        p = js_skip_ws(q, e);
        if (p < e && *p == ',') p++;
    }
    return 0;
}

/* ---- VST3 preset files (the VST 3 SDK's preset format) ---- */
int pp_vstpreset(struct pp_buf *o, const char *cid, const void *comp, size_t nc, const void *cont, size_t nt, const char *info) {
    o->n = 0;
    char id[33]; snprintf(id, sizeof id, "%-32s", cid);
    if (put_s(o, "VST3") || put_le(o, 1, 4) || pp_put(o, id, 32) || put_le(o, 0, 8)) return -1;
    struct { const char *tag; const void *p; size_t n; } ch[3] = {{"Comp", comp, nc}, {"Cont", cont, nt}, {"Info", info, info ? strlen(info) : 0}};
    size_t off[3];
    for (int i = 0; i < 3; i++) { off[i] = o->n; if ((i < 2 || info) && pp_put(o, ch[i].p, ch[i].n)) return -1; }
    size_t list = o->n; int cnt = info ? 3 : 2;
    if (put_s(o, "List") || put_le(o, (uint64_t)cnt, 4)) return -1;
    for (int i = 0; i < cnt; i++) if (put_s(o, ch[i].tag) || put_le(o, off[i], 8) || put_le(o, ch[i].n, 8)) return -1;
    for (int i = 0; i < 8; i++) o->b[40 + i] = (uint8_t)(list >> (8 * i));
    return 0;
}
int pp_vstpreset_read(const uint8_t *b, size_t n, char cid[33], const uint8_t **comp, size_t *nc, const uint8_t **cont, size_t *nt) {
    *comp = *cont = NULL; *nc = *nt = 0;
    if (n < 48 || memcmp(b, "VST3", 4)) return -1;
    memcpy(cid, b + 8, 32); cid[32] = 0;
    uint64_t list = le(b + 40, 8);
    if (list + 8 > n || memcmp(b + list, "List", 4)) return -1;
    uint32_t cnt = (uint32_t)le(b + list + 4, 4);
    if (cnt > 64 || list + 8 + (uint64_t)cnt * 20 > n) return -1;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *e = b + list + 8 + i * 20;
        uint64_t o = le(e + 4, 8), s = le(e + 12, 8);
        if (o > n || s > n - o) return -1;
        if (!memcmp(e, "Comp", 4)) { *comp = b + o; *nc = (size_t)s; }
        else if (!memcmp(e, "Cont", 4)) { *cont = b + o; *nt = (size_t)s; }
    }
    return *comp ? 0 : -1;
}
static void xml_esc(struct pp_buf *o, const char *s) {
    for (; *s; s++) {
        if (*s == '&') put_s(o, "&amp;"); else if (*s == '<') put_s(o, "&lt;"); else if (*s == '>') put_s(o, "&gt;");
        else if (*s == '"') put_s(o, "&quot;"); else if ((unsigned char)*s >= 32) pp_put(o, s, 1);
    }
}
void pp_info_xml(struct pp_buf *o, const char *plugin, const char *vendor) {   /* the preset file's meta info */
    o->n = 0;
    put_s(o, "<?xml version=\"1.0\" encoding=\"utf-8\"?><MetaInfo>");
    const char *k[4] = {"MediaType", "PlugInCategory", "PlugInName", "PlugInVendor"}, *v[4] = {"VstPreset", "Instrument|Synth", plugin, vendor};
    for (int i = 0; i < 4; i++) {
        if (!v[i] || !v[i][0]) continue;
        put_s(o, "<Attribute id=\""); put_s(o, k[i]); put_s(o, "\" value=\""); xml_esc(o, v[i]);
        put_s(o, "\" type=\"string\" flags=\"writeProtected\"></Attribute>");
    }
    put_s(o, "</MetaInfo>");
    pp_put(o, "", 1); o->n--;   /* NUL-terminated for the caller, not part of the data */
}

/* ---- Audio Unit presets (an XML property list) ---- */
static void b64(struct pp_buf *o, const uint8_t *p, size_t n) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        char c[4] = {T[v >> 18], T[(v >> 12) & 63], i + 1 < n ? T[(v >> 6) & 63] : '=', i + 2 < n ? T[v & 63] : '='};
        pp_put(o, c, 4);
        if ((i / 3) % 17 == 16 && i + 3 < n) put_s(o, "\n\t");
    }
}
static int32_t fourcc(const char *s) { return (int32_t)((uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3]); }
/* codes: type, subtype, manufacturer (12 characters); keys / values: the data entries, in key order */
int pp_aupreset(struct pp_buf *o, const char *codes, const char *name, const char *const *keys, const struct pp_buf *vals, int n) {
    o->n = 0;
    if (strlen(codes) != 12) return -1;
    put_s(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
             "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n");
    for (int i = 0; i < n; i++) {
        put_s(o, "\t<key>"); xml_esc(o, keys[i]); put_s(o, "</key>\n\t<data>\n\t");
        b64(o, vals[i].b, vals[i].n); put_s(o, "\n\t</data>\n");
    }
    char b[160];
    snprintf(b, sizeof b, "\t<key>manufacturer</key>\n\t<integer>%d</integer>\n\t<key>name</key>\n\t<string>", (int)fourcc(codes + 8));
    put_s(o, b); xml_esc(o, name); put_s(o, "</string>\n");
    snprintf(b, sizeof b, "\t<key>subtype</key>\n\t<integer>%d</integer>\n\t<key>type</key>\n\t<integer>%d</integer>\n"
                          "\t<key>version</key>\n\t<integer>0</integer>\n</dict>\n</plist>\n", (int)fourcc(codes + 4), (int)fourcc(codes));
    return put_s(o, b);
}
/* the codes of an Audio Unit preset (XML): "tttssssmmmm" into codes[13]; its name; 0 = found */
static int xml_int(const char *t, const char *key, long *v) {
    char k[48]; snprintf(k, sizeof k, "<key>%s</key>", key);
    const char *p = strstr(t, k);
    if (!p) return -1;
    p = strstr(p + strlen(k), "<integer>");
    if (!p) return -1;
    *v = strtol(p + 9, NULL, 10);
    return 0;
}
int pp_aupreset_codes(const char *xml, char codes[13]) {
    long v[3]; const char *k[3] = {"type", "subtype", "manufacturer"};
    for (int i = 0; i < 3; i++) if (xml_int(xml, k[i], &v[i])) return -1;
    for (int i = 0; i < 3; i++) for (int c = 0; c < 4; c++) codes[i * 4 + c] = (char)((uint32_t)v[i] >> (24 - 8 * c));
    codes[12] = 0;
    return 0;
}

/* ---- VST2 program and bank files ---- */
int pp_vst2_read(const uint8_t *b, size_t n, struct pp_vst2 *v) {
    memset(v, 0, sizeof *v);
    if (n < 56 || memcmp(b, "CcnK", 4)) return -1;
    memcpy(v->magic, b + 16, 4);
    v->version = be32(b + 20);
    if (!memcmp(b + 8, "FPCh", 4) || !memcmp(b + 8, "FxCk", 4)) {   /* a program: its name, its chunk or values */
        memcpy(v->name, b + 28, 28); v->name[28] = 0;
        v->nparams = be32(b + 24);
        if (b[8] == 'F' && b[9] == 'P') {
            if (n < 60) return -1;
            uint32_t cs = be32(b + 56);
            if (!cs || cs > n - 60) return -1;
            v->kind = 'c'; v->chunk = b + 60; v->nchunk = cs;
        } else {
            if (v->nparams > (n - 56) / 4 || !v->nparams) return -1;
            v->kind = 'p'; v->params = b + 56;
        }
        return 0;
    }
    if (n < 160) return -1;
    if (!memcmp(b + 8, "FBCh", 4)) {   /* a bank's chunk: the plug-in's whole state */
        uint32_t cs = be32(b + 156);
        if (!cs || cs > n - 160) return -1;
        v->kind = 'C'; v->chunk = b + 160; v->nchunk = cs;
        return 0;
    }
    if (!memcmp(b + 8, "FxBk", 4) && n >= 156 + 56) {   /* a bank of parameter programs: the first one */
        const uint8_t *q = b + 156;
        if (memcmp(q, "CcnK", 4) || memcmp(q + 8, "FxCk", 4)) return -1;
        v->nparams = be32(q + 24);
        if (!v->nparams || v->nparams > (n - 156 - 56) / 4) return -1;
        memcpy(v->name, q + 28, 28); v->name[28] = 0;
        v->kind = 'P'; v->params = q + 56;
        return 0;
    }
    return -1;
}
float pp_vst2_param(const struct pp_vst2 *v, uint32_t i) {
    uint32_t u = be32(v->params + 4 * i); float f; memcpy(&f, &u, 4);
    return f;
}
/* a VST3 plug-in's state as its VST2 version would load it: a "VstW" block (size 8, version 1, not bypassed), then a
 * VST2 bank holding the chunk */
int pp_vst2_bank_state(const uint8_t *chunk, size_t n, const char *magic, uint32_t version, struct pp_buf *o) {
    uint8_t zero[128] = {0};
    o->n = 0;
    if (n > 0x7FFFFFF0u) return -1;
    return put_s(o, "VstW") || put_be32(o, 8) || put_be32(o, 1) || put_be32(o, 0) ||
           put_s(o, "CcnK") || put_be32(o, (uint32_t)(5 * 4 + 128 + 4 + n)) || put_s(o, "FBCh") || put_be32(o, 2) ||
           pp_put(o, magic, 4) || put_be32(o, version) || put_be32(o, 0) || pp_put(o, zero, 128) || put_be32(o, (uint32_t)n) ||
           pp_put(o, chunk, n) ? -1 : 0;
}

/* ---- MessagePack (what NKS metadata needs) ---- */
static int mp_head(const uint8_t *b, size_t n, size_t *at, int *type, uint64_t *len) {   /* type: m map, a array, s str,
                                                                                           * b bin, i int, f float, o other */
    if (*at >= n) return -1;
    uint8_t t = b[(*at)++];
    int k = 0;
    *len = 0;
    if (t <= 0x7F || t >= 0xE0) { *type = 'i'; *len = t <= 0x7F ? t : (uint64_t)(int64_t)(int8_t)t; return 0; }
    if ((t & 0xF0) == 0x80) { *type = 'm'; *len = t & 15; return 0; }
    if ((t & 0xF0) == 0x90) { *type = 'a'; *len = t & 15; return 0; }
    if ((t & 0xE0) == 0xA0) { *type = 's'; *len = t & 31; return 0; }
    switch (t) {
    case 0xC0: case 0xC2: case 0xC3: *type = 'o'; return 0;
    case 0xC4: case 0xD9: k = 1; break;
    case 0xC5: case 0xDA: case 0xDC: case 0xDE: k = 2; break;
    case 0xC6: case 0xDB: case 0xDD: case 0xDF: k = 4; break;
    case 0xCA: *type = 'f'; *len = 4; break;
    case 0xCB: *type = 'f'; *len = 8; break;
    case 0xCC: case 0xD0: *type = 'i'; k = 1; break;
    case 0xCD: case 0xD1: *type = 'i'; k = 2; break;
    case 0xCE: case 0xD2: *type = 'i'; k = 4; break;
    case 0xCF: case 0xD3: *type = 'i'; k = 8; break;
    default: return -1;   /* extension types: not in NKS metadata */
    }
    if (*type == 'f') { if (*len > n - *at) return -1; *at += (size_t)*len; *len = 0; return 0; }
    if ((size_t)k > n - *at) return -1;
    uint64_t v = 0;
    for (int i = 0; i < k; i++) v = (v << 8) | b[*at + (size_t)i];
    *at += (size_t)k;
    if (t == 0xC4 || t == 0xC5 || t == 0xC6) *type = 'b';
    else if (t == 0xD9 || t == 0xDA || t == 0xDB) *type = 's';
    else if (t == 0xDC || t == 0xDD) *type = 'a';
    else if (t == 0xDE || t == 0xDF) *type = 'm';
    else if (t >= 0xD0 && t <= 0xD3) { int bits = 8 * k; *type = 'i'; v = bits < 64 && (v >> (bits - 1)) ? v - ((uint64_t)1 << bits) : v; }
    *len = v;
    return 0;
}
static int mp_skip(const uint8_t *b, size_t n, size_t *at, int depth) {
    int t; uint64_t l;
    if (depth > 32 || mp_head(b, n, at, &t, &l)) return -1;
    if (t == 's' || t == 'b') { if (l > n - *at) return -1; *at += (size_t)l; return 0; }
    if (t == 'a' || t == 'm') for (uint64_t i = 0; i < l * (t == 'm' ? 2 : 1); i++) if (mp_skip(b, n, at, depth + 1)) return -1;
    return 0;
}
static int mp_str(const uint8_t *b, size_t n, size_t *at, char *out, size_t no) {   /* a string value; else skipped */
    size_t s = *at; int t; uint64_t l;
    if (no) out[0] = 0;
    if (mp_head(b, n, at, &t, &l)) return -1;
    if (t != 's') { *at = s; return mp_skip(b, n, at, 0) ? -1 : 1; }
    if (l > n - *at) return -1;
    size_t c = l < no ? (size_t)l : no - 1;
    memcpy(out, b + *at, c); out[c] = 0;
    for (size_t i = 0; i < c; i++) if (out[i] == '\t' || out[i] == '\n' || out[i] == '\r') out[i] = ' ';
    *at += (size_t)l;
    return 0;
}
/* strings of an array (arrays inside it too), "<sep>" joined after what out holds */
static int mp_strs(const uint8_t *b, size_t n, size_t *at, char *out, size_t no, const char *sep, int depth) {
    int t; uint64_t l; size_t s = *at;
    if (depth > 4 || mp_head(b, n, at, &t, &l)) return -1;
    if (t == 's') { *at = s; char v[160]; if (mp_str(b, n, at, v, sizeof v) < 0) return -1;
                    if (v[0] && !strstr(out, v)) { size_t k = strlen(out); snprintf(out + k, no - k, "%s%s", k ? sep : "", v); } return 0; }
    if (t != 'a') { *at = s; return mp_skip(b, n, at, 0); }
    for (uint64_t i = 0; i < l; i++) if (mp_strs(b, n, at, out, no, sep, depth + 1)) return -1;
    return 0;
}

/* ---- NKS presets ---- */
int pp_nks_read(const uint8_t *b, size_t n, struct pp_nks *k) {
    memset(k, 0, sizeof *k);
    if (n < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "NIKS", 4)) return -1;
    int have_plid = 0;
    for (size_t at = 12; at + 8 <= n;) {
        uint32_t len = (uint32_t)le(b + at + 4, 4);
        const uint8_t *d = b + at + 8;
        size_t avail = n - at - 8 < len ? n - at - 8 : len;   /* a head read: what is there */
        if (!memcmp(b + at, "PCHK", 4) && avail == len && len >= 4) { k->chunk = d + 4; k->nchunk = len - 4; }
        else if ((!memcmp(b + at, "NISI", 4) || !memcmp(b + at, "PLID", 4)) && avail == len && len > 4) {
            int plid = b[at] == 'P';
            size_t i = 4; int t; uint64_t cnt;
            if (mp_head(d, len, &i, &t, &cnt) || t != 'm') return -1;
            for (uint64_t e = 0; e < cnt; e++) {
                char key[32];
                if (mp_str(d, len, &i, key, sizeof key)) return -1;
                if (!plid && !strcmp(key, "name")) { if (mp_str(d, len, &i, k->name, sizeof k->name) < 0) return -1; }
                else if (!plid && !strcmp(key, "author")) { if (mp_str(d, len, &i, k->author, sizeof k->author) < 0) return -1; }
                else if (!plid && !strcmp(key, "vendor")) { if (mp_str(d, len, &i, k->vendor, sizeof k->vendor) < 0) return -1; }
                else if (!plid && !strcmp(key, "comment")) { if (mp_str(d, len, &i, k->desc, sizeof k->desc) < 0) return -1; }
                else if (!plid && !strcmp(key, "bankchain")) { if (mp_strs(d, len, &i, k->bank, sizeof k->bank, "/", 0)) return -1; }
                else if (!plid && (!strcmp(key, "types") || !strcmp(key, "modes") || !strcmp(key, "characters"))) {
                    if (mp_strs(d, len, &i, k->tags, sizeof k->tags, ", ", 0)) return -1;
                } else if (plid && !strcmp(key, "VST.magic")) {
                    int tt; uint64_t v;
                    if (mp_head(d, len, &i, &tt, &v)) return -1;
                    if (tt == 'i') for (int c = 0; c < 4; c++) k->magic[c] = (char)(v >> (24 - 8 * c));
                } else if (plid && !strcmp(key, "VST3.uid")) {   /* four 32-bit words */
                    int tt; uint64_t cntw, w;
                    if (mp_head(d, len, &i, &tt, &cntw)) return -1;
                    if (tt == 'a' && cntw == 4) {
                        for (int c = 0; c < 4; c++) { if (mp_head(d, len, &i, &tt, &w)) return -1; snprintf(k->uid + 8 * c, 9, "%08X", (uint32_t)w); }
                    } else for (uint64_t c = 0; c < cntw; c++) if (mp_skip(d, len, &i, 0)) return -1;
                } else if (plid && !strcmp(key, "pluginName")) { if (mp_str(d, len, &i, k->plugin, sizeof k->plugin) < 0) return -1; }
                else if (mp_skip(d, len, &i, 0)) return -1;
            }
            if (plid) have_plid = 1;
        }
        if (len > n) break;
        at += 8 + (size_t)len + (len & 1);
    }
    return have_plid || k->name[0] ? 0 : -1;
}
