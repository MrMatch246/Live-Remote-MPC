/* lrh_padapt.c: per-synth adapters of the plug-in presets, for synths whose own preset files hold the plug-in's state
 * in a plain form (the generic containers are lrh_pformat.c, the XferJson adapter lrh_pxj.c):
 *   .vital (Vital: JSON): the plug-in's state is the same JSON; its VST3 state: the JSON inside a VST2 bank after a
 *     "VstW" block, then the plug-in's own trailer (an empty private-data block and its marker); its AU state: the
 *     class info's "jucePluginState"
 *   .h2p (u-he Diva: text): the plug-in's state is the same text after a "#pgm=<file name>" line (VST3 only)
 *   Arturia's presets (files without extension, a text archive "22 serialization::archive ...", in a folder per
 *     plug-in): the plug-in's state is the file itself (VST3)
 *   Valhalla's .vpreset (XML, its root element named as the plug-in): the plug-in's state is the same XML in JUCE's
 *     binary-XML form ("VC2!", the length, the text and a NUL)
 * Each reads its metadata for the index and checks what it makes. Remove one: its functions here, its line in
 * lrh_presets.c's FAMS and ROOTS, its declarations in lrh.h. */
#include "lrh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int put_s(struct pp_buf *o, const char *s) { return pp_put(o, s, strlen(s)); }
static int put_be32(struct pp_buf *o, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; return pp_put(o, b, 4); }

/* ---- .vital ---- */
int pp_vital_meta(const char *head, size_t n, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd) {
    if (!n || head[0] != '{') return -1;
    pp_json_str(head, n, "author", author, na);
    pp_json_str(head, n, "preset_style", tags, nt);
    pp_json_str(head, n, "comments", desc, nd);
    return 0;
}
int pp_vital_vst3(const uint8_t *json, size_t n, const char *fxid, const char *version, struct pp_buf *o) {
    static const char trailer[] = "JUCEPrivateData";
    unsigned a = 0, b = 0, c = 0;
    sscanf(version ? version : "", "%u.%u.%u", &a, &b, &c);
    o->n = 0;
    uint32_t chunk = (uint32_t)n + 1 + 16 + (uint32_t)strlen(trailer);
    uint8_t zero[128] = {0};
    if (put_s(o, "VstW") || put_be32(o, 8) || put_be32(o, 1) || put_be32(o, 0)) return -1;
    if (put_s(o, "CcnK") || put_be32(o, 5 * 4 + 128 + 4 + chunk) || put_s(o, "FBCh") || put_be32(o, 2) || pp_put(o, fxid, 4) ||
        put_be32(o, (a & 255) << 16 | (b & 255) << 8 | (c & 255)) || put_be32(o, 0) || pp_put(o, zero, 128) || put_be32(o, chunk))
        return -1;
    return pp_put(o, json, n) || pp_put(o, zero, 17) || put_s(o, trailer) ? -1 : 0;
}
/* the macros Live shows ("Macro <k>") once the plug-in has the state: from the settings' macro controls */
static double num_after(const char *j, size_t n, const char *key) {
    char pat[96]; int pl = snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = pp_memmem(j, n, pat, (size_t)pl);
    if (!p) return NAN;
    char num[48]; size_t k = 0;
    for (const char *q = p + pl; q < j + n && k + 1 < sizeof num && (strchr("+-.eE ", *q) || (*q >= '0' && *q <= '9')); q++) num[k++] = *q;
    num[k] = 0;
    return k ? strtod(num, NULL) : NAN;
}
void pp_vital_expect(const char *json, size_t n, char *expect, size_t nexp) {
    size_t k = 0;
    if (nexp) expect[0] = 0;
    for (int m = 1; m <= 4; m++) {
        char key[32]; snprintf(key, sizeof key, "macro_control_%d", m);
        double v = num_after(json, n, key);
        if (isfinite(v) && k < nexp) k += (size_t)snprintf(expect + k, nexp - k, "Macro %d\t%.4f\n", m, v);
    }
    if (k >= nexp && nexp) expect[nexp - 1] = 0;
}
int pp_vital_check(const uint8_t *b, size_t n) {
    if (n < 2 || b[0] != '{' || b[n - 1] != '}') return -1;
    size_t l; return pp_json_raw((const char *)b, n, "settings", &l) ? 0 : -1;
}

/* ---- .h2p: the meta block's fields, "/\*@Meta", then "<Field>:" lines each followed by its value in quotes ---- */
int pp_h2p_meta(const char *t, size_t n, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd) {
    const char *p = t, *e = t + n;
    if (na) author[0] = 0;
    if (nt) tags[0] = 0;
    if (nd) desc[0] = 0;
    if (n < 7 || memcmp(t, "/*@Meta", 7)) return pp_memmem(t, n, "#cm=", 4) || pp_memmem(t, n, "#AM=", 4) ? 0 : -1;
    char field[48] = "";
    size_t tk = 0;
    while (p < e) {
        const char *nl = memchr(p, '\n', (size_t)(e - p)), *le2 = nl ? nl : e;
        size_t l = (size_t)(le2 - p);
        while (l && (p[l - 1] == '\r' || p[l - 1] == ' ')) l--;
        if (l >= 2 && p[0] == '*' && p[1] == '/') break;
        if (l && p[l - 1] == ':' && l < sizeof field) { memcpy(field, p, l - 1); field[l - 1] = 0; }
        else if (l >= 2 && p[0] == '\'' && field[0]) {
            char v[256]; size_t vl = l - 1 > sizeof v - 1 ? sizeof v - 1 : l - 1;
            memcpy(v, p + 1, vl); v[vl] = 0;
            char *q = strrchr(v, '\''); if (q) *q = 0;
            for (char *s = v; (s = strstr(s, "\\r\\n")); ) { s[0] = ' '; memmove(s + 1, s + 4, strlen(s + 4) + 1); }
            for (char *s = v; *s; s++) if (*s == '\t' || (unsigned char)*s < 32) *s = ' ';
            if (!strcmp(field, "Author")) snprintf(author, na, "%s", v);
            else if (!strcmp(field, "Description")) snprintf(desc, nd, "%s", v);
            else if (!strcmp(field, "Categories") || !strcmp(field, "Features") || !strcmp(field, "Character")) {
                if (tk < nt) tk += (size_t)snprintf(tags + tk, nt - tk, "%s%s", tk ? ", " : "", v);
                if (tk >= nt && nt) { tk = nt - 1; tags[tk] = 0; }
            }
            field[0] = 0;
        }
        p = nl ? nl + 1 : e;
    }
    return 0;
}
int pp_h2p_state(const char *file_name, const uint8_t *t, size_t n, struct pp_buf *o) {
    o->n = 0;
    return put_s(o, "#pgm=") || put_s(o, file_name) || put_s(o, "\n") || pp_put(o, t, n) ? -1 : 0;
}
int pp_h2p_check(const uint8_t *b, size_t n) {
    return n > 16 && !memcmp(b, "#pgm=", 5) && pp_memmem(b, n, "#AM=", 4) && pp_memmem(b, n, "#cm=", 4) ? 0 : -1;
}

/* ---- Arturia presets: a text archive, length-prefixed strings ("<length> <text>") after its header ---- */
static const char ALAB_MAGIC[] = "22 serialization::archive ";
/* the next length-prefixed string after p, NULL when the text does not hold one there */
static const char *al_str(const char *p, const char *e, char *out, size_t no) {
    while (p < e && *p == ' ') p++;
    char *end; long l = strtol(p, &end, 10);
    if (end == p || l < 0 || end >= e || *end != ' ' || l > e - end - 1) return NULL;
    size_t c = (size_t)l < no ? (size_t)l : no - 1;
    memcpy(out, end + 1, c); out[c] = 0;
    for (char *s = out; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
    return end + 1 + l;
}
static const char *al_skip_nums(const char *p, const char *e, int k) {   /* k plain numbers */
    for (int i = 0; i < k && p; i++) {
        while (p < e && *p == ' ') p++;
        const char *s = p;
        while (p < e && *p != ' ') p++;
        if (p == s) return NULL;
    }
    return p;
}
/* name, bank, designer, the characteristics as tags, the description */
int pp_alab_meta(const char *t, size_t n, char *name, size_t nn, char *bank, size_t nb, char *author, size_t na, char *tags, size_t nt, char *desc, size_t nd) {
    const char *e = t + n, *p;
    if (n < sizeof ALAB_MAGIC || memcmp(t, ALAB_MAGIC, sizeof ALAB_MAGIC - 1)) return -1;
    p = al_skip_nums(t + sizeof ALAB_MAGIC - 1, e, 5);   /* the archive's version and the class header */
    if (!p || !(p = al_str(p, e, name, nn)) || !(p = al_str(p, e, bank, nb))) return -1;
    p = al_skip_nums(p, e, 1);
    if (!p || !(p = al_str(p, e, author, na))) return 0;
    if (nd) desc[0] = 0;
    if (nt) tags[0] = 0;
    const char *c = pp_memmem(t, n, "15 Characteristics ", 19);   /* "Characteristics,a|b;Genres,c|d;Styles,e;" */
    if (c && (c = al_str(c + 19, e, tags, nt))) {
        for (char *s = tags; *s; s++) if (*s == '|' || *s == ';') *s = ',';
        char out[512] = ""; size_t k = 0;   /* without the group names */
        for (char *tok = strtok(tags, ","); tok; tok = strtok(NULL, ",")) {
            if (!strcmp(tok, "Characteristics") || !strcmp(tok, "Genres") || !strcmp(tok, "Styles") || !*tok) continue;
            k += (size_t)snprintf(out + k, k < sizeof out ? sizeof out - k : 0, "%s%s", k ? ", " : "", tok);
        }
        snprintf(tags, nt, "%s", out);
    }
    return 0;
}
int pp_alab_check(const uint8_t *b, size_t n) {
    char name[128], bank[128], a[64], t[64], d[64];
    return pp_alab_meta((const char *)b, n, name, sizeof name, bank, sizeof bank, a, sizeof a, t, sizeof t, d, sizeof d) || !name[0] ? -1 : 0;
}

/* ---- Valhalla .vpreset ---- */
int pp_vpreset_meta(const char *t, size_t n, char *plugin, size_t np, char *name, size_t nn) {
    const char *p = t, *e = t + n;
    if (np) plugin[0] = 0;
    if (nn) name[0] = 0;
    while (p < e && (p = memchr(p, '<', (size_t)(e - p))) && p + 1 < e && (p[1] == '?' || p[1] == '!')) p++;
    if (!p || p + 1 >= e) return -1;
    size_t k = 0;
    for (p++; p < e && k + 1 < np && (*p == '_' || *p == '-' || (*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'z')); p++) plugin[k++] = *p;
    plugin[k] = 0;
    const char *a = pp_memmem(p, (size_t)(e - p), "presetName=\"", 12);
    if (a) {
        a += 12;
        const char *q = memchr(a, '"', (size_t)(e - a));
        size_t l = q ? (size_t)(q - a) : 0;
        if (l >= nn) l = nn - 1;
        memcpy(name, a, l); name[l] = 0;
    }
    return k ? 0 : -1;
}
int pp_vpreset_blob(const uint8_t *b, size_t n, struct pp_buf *o) {   /* JUCE's binary-XML form of the document */
    char pl[64], nm[16];
    while (n && (b[n - 1] == 0 || b[n - 1] == '\n' || b[n - 1] == '\r' || b[n - 1] == ' ')) n--;
    if (pp_vpreset_meta((const char *)b, n, pl, sizeof pl, nm, sizeof nm) || n > 0x7FFFFFF0u) return -1;
    uint8_t h[8] = {'V', 'C', '2', '!', (uint8_t)(n + 1), (uint8_t)((n + 1) >> 8), (uint8_t)((n + 1) >> 16), (uint8_t)((n + 1) >> 24)};
    o->n = 0;
    return pp_put(o, h, 8) || pp_put(o, b, n) || pp_put(o, "", 1) ? -1 : 0;
}
