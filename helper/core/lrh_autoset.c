/* lrh_autoset.c: a saved Set's Arrangement automation, read here for the LiveRemote script (live/LiveRemote/autoset.py,
 * automation.py), outside Live: reading the .als inside Live's Python made Live's own thread wait
 * for the interpreter (a 10 MB Set took 10-20 s and raised the script's tick to 40 ms peaks); here it takes tens of
 * milliseconds and Live is not touched at all.
 *
 * Request: "asread\t<out path>\t<.als path>", on macOS with the file opened by Live handed over (the file channel,
 * SCM_RIGHTS: a helper may not open files in Documents without the user's permission, Live has it), elsewhere over
 * localhost 47830 (the path is opened here). The Set is inflated (zlib) and scanned once; what the
 * script needs is written to <out>.tmp, then renamed to <out> (the script waits for that name):
 *   LRAS 3   (the script refuses LRAS 1 and 2, which have no plug-in ranges / no plug-in formats)
 *   T <kind t|r|m>\t<name>                          a track (Live's order: tracks, returns, the main track)
 *   M <key>\t<hash>\t<f|s>\t<events>                its mixer's automated parameter; key vol | pan | tempo | send:<k>
 *   D <device id>\t<chain id | -1>\t<class>[\t<format>]   a device on the track (-1) or in a rack's chain; ids count per
 *                                                   track; format: a plug-in's (vst2, vst3, au)
 *   C <chain id>\t<device id>                        a rack's chain
 *   P <device id>\t<key>\t<hash>\t<f|s>\t<events>    a device's automated parameter; key pos:<k> (its place in the
 *                                                   device's own order) or name:<n>:<name>\x1f<short name>[\x1f<lo>,<hi>]
 *                                                   (plug-ins and Max devices: the n-th of that name; lo, hi: the range
 *                                                   its values are saved in: a plug-in's MidiControllerRange, a Max
 *                                                   parameter's MinValue / MaxValue)
 *   X <chain id>\t<cvol | cpan>\t<hash>\t<f|s>\t<events>   a chain's own volume / pan
 *   END
 * events: "<time>,<value>[,c1x,c1y,c2x,c2y]" space separated, sorted by time (the value before the first breakpoint
 * included); f: float events, s: bool / enum events (steps); hash: CRC-32 of the envelope's line (a changed curve, a
 * new hash). An envelope with only the value before the first breakpoint is no automation and is left out.
 * The rules are autoset.py read_set's, element by element (the script's tests compare the two on the same Sets). */
#include "lrh.h"
#include "../../third_party/zlib/zlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AS_INITIAL -1e6
#define AS_MAXD 128
#define AS_TAG 64

struct as_ev { double t, v, c[4]; int curve; };
struct as_env { char id[24]; int step, n, cap; struct as_ev *e; };
struct as_tgt { char id[24]; char kind; int owner; char key[640]; };   /* kind: M mixer, P device, X chain */
struct as_item { char kind; int id, parent; char cls[AS_TAG]; char fmt[8]; };   /* D / C in document order; fmt: a
                                                                                * plug-in device's format */
struct as_out { char *b; size_t n, cap; };

static void out_put(struct as_out *o, const char *s, size_t n) {
    if (o->n + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 1 << 16;
        while (cap < o->n + n + 1) cap *= 2;
        char *b = realloc(o->b, cap); if (!b) return;
        o->b = b; o->cap = cap;
    }
    memcpy(o->b + o->n, s, n); o->n += n; o->b[o->n] = 0;
}
static void out_str(struct as_out *o, const char *s) { out_put(o, s, strlen(s)); }

/* the attributes of the element being read */
struct as_attr { const char *k, *v; int kn, vn; };
static int as_attrs(const char *p, const char *end, struct as_attr *a, int max) {
    int n = 0;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        const char *k = p;
        while (p < end && *p != '=' && *p != ' ' && *p != '>' && *p != '/') p++;
        if (p >= end || *p != '=') break;
        int kn = (int)(p - k); p++;
        if (p >= end || (*p != '"' && *p != '\'')) break;
        char q = *p++; const char *v = p;
        while (p < end && *p != q) p++;
        if (n < max) { a[n].k = k; a[n].kn = kn; a[n].v = v; a[n].vn = (int)(p - v); n++; }
        p++;
    }
    return n;
}
static int as_get(const struct as_attr *a, int n, const char *k, char *out, size_t cap) {   /* decoded; 0: none */
    size_t kl = strlen(k);
    for (int i = 0; i < n; i++) {
        if ((size_t)a[i].kn != kl || memcmp(a[i].k, k, kl)) continue;
        size_t o = 0;
        for (int j = 0; j < a[i].vn && o + 5 < cap; j++) {
            const char *c = a[i].v + j;
            if (*c != '&') { out[o++] = *c; continue; }
            const char *e = memchr(c, ';', (size_t)(a[i].vn - j)); if (!e) { out[o++] = *c; continue; }
            int len = (int)(e - c);
            unsigned long cp = 0;
            if (len == 4 && !memcmp(c, "&amp", 4)) cp = '&';
            else if (len == 3 && !memcmp(c, "&lt", 3)) cp = '<';
            else if (len == 3 && !memcmp(c, "&gt", 3)) cp = '>';
            else if (len == 5 && !memcmp(c, "&quot", 5)) cp = '"';
            else if (len == 5 && !memcmp(c, "&apos", 5)) cp = '\'';
            else if (len > 2 && c[1] == '#') cp = c[2] == 'x' ? strtoul(c + 3, NULL, 16) : strtoul(c + 2, NULL, 10);
            else { out[o++] = *c; continue; }
            if (cp < 0x80) out[o++] = (char)cp;   /* UTF-8 */
            else if (cp < 0x800) { out[o++] = (char)(0xC0 | cp >> 6); out[o++] = (char)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { out[o++] = (char)(0xE0 | cp >> 12); out[o++] = (char)(0x80 | (cp >> 6 & 63)); out[o++] = (char)(0x80 | (cp & 63)); }
            else { out[o++] = (char)(0xF0 | cp >> 18); out[o++] = (char)(0x80 | (cp >> 12 & 63)); out[o++] = (char)(0x80 | (cp >> 6 & 63)); out[o++] = (char)(0x80 | (cp & 63)); }
            j += len;
        }
        out[o] = 0;
        return 1;
    }
    return 0;
}
static double as_num(const char *s) {   /* autoset._num: a number, true / false, else 0 */
    char *e; double v = strtod(s, &e);
    if (e != s) return v;
    if (!strcmp(s, "true")) return 1;
    return 0;
}
static void as_clean(char *s) { for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' '; }

/* one track being read */
struct as_track {
    char kind; char name[256];
    struct as_env *env; int nenv, capenv;
    struct as_tgt *tgt; int ntgt, captgt;
    struct as_item *item; int nitem, capitem;
};
static void *grow(void *p, int *cap, int need, size_t sz) {
    if (need <= *cap) return p;
    int c = *cap ? *cap * 2 : 16; while (c < need) c *= 2;
    void *q = realloc(p, (size_t)c * sz); if (!q) return NULL;
    *cap = c; return q;
}

static void as_events(struct as_out *o, const struct as_env *e) {
    char b[200];
    for (int i = 0; i < e->n; i++) {
        const struct as_ev *v = &e->e[i];
        if (v->curve) snprintf(b, sizeof b, "%s%.17g,%.17g,%.17g,%.17g,%.17g,%.17g", i ? " " : "", v->t, v->v, v->c[0], v->c[1], v->c[2], v->c[3]);
        else snprintf(b, sizeof b, "%s%.17g,%.17g", i ? " " : "", v->t, v->v);
        out_str(o, b);
    }
}
static void as_track_end(struct as_out *o, struct as_track *t) {
    char b[512];
    snprintf(b, sizeof b, "T %c\t%s\n", t->kind, t->name); out_str(o, b);
    /* the envelope of a target, sorted (stable, as Python's sorted), NULL: none or only the value before the start */
    #define ENV_OF(tid, ev) do { ev = NULL; for (int q = 0; q < t->nenv; q++) if (!strcmp(t->env[q].id, tid)) ev = &t->env[q]; } while (0)
    /* devices and chains in document order, then each automated target (in document order, as the script's dict) */
    for (int i = 0; i < t->nitem; i++) {
        const struct as_item *it = &t->item[i];
        if (it->kind == 'D') snprintf(b, sizeof b, "D %d\t%d\t%s%s%s\n", it->id, it->parent, it->cls, it->fmt[0] ? "\t" : "", it->fmt);
        else snprintf(b, sizeof b, "C %d\t%d\n", it->id, it->parent);
        out_str(o, b);
    }
    for (int i = 0; i < t->ntgt; i++) {
        const struct as_tgt *g = &t->tgt[i];
        int dup = 0;   /* a second target with the same id: the first place counts (the script's dict) */
        for (int k = 0; k < i && !dup; k++) dup = !strcmp(t->tgt[k].id, g->id);
        if (dup) continue;
        struct as_env *ev; ENV_OF(g->id, ev);
        if (!ev) continue;
        int real = 0; for (int k = 0; k < ev->n; k++) if (ev->e[k].t > AS_INITIAL) real = 1;
        if (!real) continue;
        for (int k = 1; k < ev->n; k++)   /* stable insertion sort: the Set's events are in order already */
            for (int m = k; m > 0 && ev->e[m - 1].t > ev->e[m].t; m--) { struct as_ev x = ev->e[m]; ev->e[m] = ev->e[m - 1]; ev->e[m - 1] = x; }
        struct as_out line = {0};
        as_events(&line, ev);
        uLong h = crc32(0L, (const Bytef *)(line.b ? line.b : ""), (uInt)line.n);
        h = (h & 0x7FFFFFFFu) ? (h & 0x7FFFFFFFu) : 1;
        if (g->kind == 'M') snprintf(b, sizeof b, "M %s\t%lu\t%c\t", g->key, h, ev->step ? 's' : 'f');
        else snprintf(b, sizeof b, "%c %d\t%s\t%lu\t%c\t", g->kind, g->owner, g->key, h, ev->step ? 's' : 'f');
        out_str(o, b); if (line.b) out_put(o, line.b, line.n); out_str(o, "\n");
        free(line.b);
    }
    #undef ENV_OF
    for (int i = 0; i < t->nenv; i++) free(t->env[i].e);
    free(t->env); free(t->tgt); free(t->item);
    memset(t, 0, sizeof *t);
}

/* the scan: autoset.read_set's rules on the inflated XML */
static int as_scan(const char *x, size_t len, struct as_out *o) {
    char stack[AS_MAXD][AS_TAG]; int d = 0;
    struct as_track t; memset(&t, 0, sizeof t);
    int in_track = 0, track_depth = 0, send_k = -1;
    struct as_dev { int id, depth, nparams, ncounts, item; struct { uLong h; int n; } counts[2048]; } *devs = calloc(32, sizeof *devs);
    int ndev = 0, devid = 0;
    if (!devs) return -1;
    struct { int id, depth; } chains[32]; int nchain = 0, chainid = 0;
    struct as_env *env = NULL;   /* the envelope being read */
    int pn_depth = -1; char pn_name[256] = "", pn_short[256] = "";   /* a plug-in / Max parameter being read */
    int pn_max = 0, pn_has[2] = {0, 0}; double pn_rng[2] = {0, 0};   /* a Max one; its saved range (lo, hi) */
    struct as_attr at[12];
    const char *p = x, *end = x + len;
    out_str(o, "LRAS 3\n");
    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;
        const char *gt = memchr(lt, '>', (size_t)(end - lt));
        if (!gt) break;
        p = gt + 1;
        if (lt[1] == '?' || lt[1] == '!') continue;
        if (lt[1] == '/') {   /* an end tag */
            if (d <= 0) continue;
            if (in_track) {
                if (env && !strcmp(stack[d - 1], "AutomationEnvelope")) env = NULL;
                else if (pn_depth >= 0 && d == pn_depth) pn_depth = -1;
                else if (ndev && devs[ndev - 1].depth == d) ndev--;
                else if (nchain && chains[nchain - 1].depth == d) nchain--;
                else if (d == track_depth) { as_track_end(o, &t); in_track = 0; ndev = nchain = 0; env = NULL; pn_depth = -1; }
            }
            d--;
            continue;
        }
        /* a start tag (self-closing: start and end) */
        const char *nm = lt + 1, *ne = nm;
        while (ne < gt && *ne != ' ' && *ne != '/' && *ne != '>' && *ne != '\t' && *ne != '\n') ne++;
        int self = gt[-1] == '/';
        if (d >= AS_MAXD) { free(devs); return -1; }
        int nl = (int)(ne - nm); if (nl >= AS_TAG) nl = AS_TAG - 1;
        memcpy(stack[d], nm, (size_t)nl); stack[d][nl] = 0; d++;
        const char *tag = stack[d - 1];
        int na = -1;
#define ATTRS() (na < 0 ? (na = as_attrs(ne, self ? gt - 1 : gt, at, 12)) : na)
        if (!in_track) {
            char k = 0;
            if (d == 4 && !strcmp(stack[1], "LiveSet") && !strcmp(stack[2], "Tracks"))
                k = !strcmp(tag, "MidiTrack") || !strcmp(tag, "AudioTrack") || !strcmp(tag, "GroupTrack") ? 't' : !strcmp(tag, "ReturnTrack") ? 'r' : 0;
            else if (d == 3 && !strcmp(stack[1], "LiveSet") && (!strcmp(tag, "MainTrack") || !strcmp(tag, "MasterTrack"))) k = 'm';
            if (k) { in_track = 1; track_depth = d; memset(&t, 0, sizeof t); t.kind = k; ndev = nchain = 0; devid = chainid = 0; send_k = -1; env = NULL; pn_depth = -1; }
        } else {
            int rl = d - track_depth;   /* rel = stack[track_depth .. d-1] */
            const char *r0 = rl > 0 ? stack[track_depth] : "", *r1 = rl > 1 ? stack[track_depth + 1] : "", *r2 = rl > 2 ? stack[track_depth + 2] : "";
            const char *parent = d >= 2 ? stack[d - 2] : "";
            if (!strcmp(tag, "EffectiveName") && rl == 2 && !strcmp(r0, "Name")) {
                ATTRS(); if (!as_get(at, na, "Value", t.name, sizeof t.name)) t.name[0] = 0; as_clean(t.name);
            } else if (!strcmp(tag, "AutomationEnvelope") && rl == 3 && !strcmp(r0, "AutomationEnvelopes")) {
                struct as_env *ne2 = grow(t.env, &t.capenv, t.nenv + 1, sizeof *t.env); if (!ne2) { free(devs); return -1; }
                t.env = ne2; env = &t.env[t.nenv++]; memset(env, 0, sizeof *env); strcpy(env->id, "?");
            } else if (env) {
                if (!strcmp(tag, "PointeeId")) { ATTRS(); if (!as_get(at, na, "Value", env->id, sizeof env->id)) strcpy(env->id, "?"); }
                else if (!strcmp(tag, "FloatEvent") || !strcmp(tag, "BoolEvent") || !strcmp(tag, "EnumEvent")) {
                    ATTRS();
                    char v[64];
                    struct as_ev e; memset(&e, 0, sizeof e);
                    e.t = as_get(at, na, "Time", v, sizeof v) ? as_num(v) : 0;
                    e.v = as_get(at, na, "Value", v, sizeof v) ? as_num(v) : 0;
                    if (as_get(at, na, "CurveControl1X", v, sizeof v)) {
                        static const char *const ck[4] = {"CurveControl1X", "CurveControl1Y", "CurveControl2X", "CurveControl2Y"};
                        e.curve = 1;
                        for (int c = 0; c < 4; c++) e.c[c] = as_get(at, na, ck[c], v, sizeof v) ? as_num(v) : 0;
                    }
                    if (strcmp(tag, "FloatEvent")) env->step = 1;
                    struct as_ev *ee = grow(env->e, &env->cap, env->n + 1, sizeof *env->e); if (!ee) { free(devs); return -1; }
                    env->e = ee; env->e[env->n++] = e;
                }
            } else if (!strcmp(tag, "TrackSendHolder") && rl == 4 && !strcmp(r0, "DeviceChain") && !strcmp(r1, "Mixer") && !strcmp(r2, "Sends")) {
                send_k++;
            } else if (!strcmp(parent, "Devices")) {   /* a device: in the innermost open chain, else on the track */
                int in_chain = nchain && (!ndev || chains[nchain - 1].depth > devs[ndev - 1].depth);
                struct as_item *ni = grow(t.item, &t.capitem, t.nitem + 1, sizeof *t.item); if (!ni) { free(devs); return -1; }
                t.item = ni; struct as_item *it = &t.item[t.nitem++];
                it->kind = 'D'; it->id = devid; it->parent = in_chain ? chains[nchain - 1].id : -1;
                snprintf(it->cls, sizeof it->cls, "%s", tag); it->fmt[0] = 0;
                if (ndev < 32) { devs[ndev].id = devid; devs[ndev].depth = d; devs[ndev].nparams = 0; devs[ndev].ncounts = 0; devs[ndev].item = t.nitem - 1; ndev++; }
                devid++;
            } else if (!strcmp(parent, "PluginDesc") && ndev && devs[ndev - 1].depth == d - 2 &&
                       (!strcmp(tag, "VstPluginInfo") || !strcmp(tag, "Vst3PluginInfo") || !strcmp(tag, "AuPluginInfo"))) {
                /* a plug-in device's format (autoset.py PLUGIN_INFO) */
                snprintf(t.item[devs[ndev - 1].item].fmt, sizeof t.item[0].fmt, "%s", !strcmp(tag, "Vst3PluginInfo") ? "vst3" : !strcmp(tag, "VstPluginInfo") ? "vst2" : "au");
            } else if ((!strcmp(parent, "Branches") || !strcmp(parent, "ReturnBranches")) && ndev && devs[ndev - 1].depth == d - 2) {
                struct as_item *ni = grow(t.item, &t.capitem, t.nitem + 1, sizeof *t.item); if (!ni) { free(devs); return -1; }
                t.item = ni; struct as_item *it = &t.item[t.nitem++];
                it->kind = 'C'; it->id = chainid; it->parent = devs[ndev - 1].id; it->cls[0] = 0; it->fmt[0] = 0;
                if (nchain < 32) { chains[nchain].id = chainid; chains[nchain].depth = d; nchain++; }
                chainid++;
            } else if (!strcmp(tag, "PluginFloatParameter") || !strcmp(tag, "PluginEnumParameter") ||
                       (!strncmp(tag, "MxD", 3) && strlen(tag) >= 9 && !strcmp(tag + strlen(tag) - 9, "Parameter"))) {
                pn_depth = d; pn_name[0] = pn_short[0] = 0;
                pn_max = !strncmp(tag, "MxD", 3); pn_has[0] = pn_has[1] = 0;
            } else if (pn_depth >= 0 && (!strcmp(tag, "ParameterName") || !strcmp(tag, "Name")) && d == pn_depth + 1) {
                ATTRS(); if (!as_get(at, na, "Value", pn_name, sizeof pn_name)) pn_name[0] = 0;
            } else if (pn_depth >= 0 && !strcmp(tag, "ShortName") && d == pn_depth + 1) {
                ATTRS(); if (!as_get(at, na, "Value", pn_short, sizeof pn_short)) pn_short[0] = 0;
            } else if (pn_depth >= 0 && pn_max && (!strcmp(tag, "MinValue") || !strcmp(tag, "MaxValue")) && d == pn_depth + 1) {
                char v[64]; int k = !strcmp(tag, "MaxValue");   /* a Max parameter's own range */
                ATTRS(); pn_rng[k] = as_get(at, na, "Value", v, sizeof v) ? as_num(v) : 0; pn_has[k] = 1;
            } else if (pn_depth >= 0 && !pn_max && (!strcmp(tag, "Min") || !strcmp(tag, "Max")) && !strcmp(parent, "MidiControllerRange")) {
                char v[64]; int k = !strcmp(tag, "Max");   /* a plug-in's saved range */
                ATTRS(); pn_rng[k] = as_get(at, na, "Value", v, sizeof v) ? as_num(v) : 0; pn_has[k] = 1;
            } else if (!strcmp(tag, "AutomationTarget")) {
                char tid[24]; ATTRS(); if (!as_get(at, na, "Id", tid, sizeof tid)) strcpy(tid, "None");
                const char *owner = parent;
                int dd = ndev ? devs[ndev - 1].depth : 0, cd = nchain ? chains[nchain - 1].depth : 0;
                struct as_tgt g; memset(&g, 0, sizeof g); snprintf(g.id, sizeof g.id, "%s", tid);
                int add = 0;
                if (ndev && dd > cd) {   /* the innermost open device's own parameter */
                    int k = devs[ndev - 1].nparams++;
                    g.kind = 'P'; g.owner = devs[ndev - 1].id; add = 1;
                    if (pn_depth >= 0) {
                        int c = 0, found = -1;   /* the n-th of this name on the device (names by their CRC-32) */
                        struct as_dev *dv = &devs[ndev - 1];
                        uLong h = crc32(0L, (const Bytef *)pn_name, (uInt)strlen(pn_name));
                        for (int q = 0; q < dv->ncounts; q++) if (dv->counts[q].h == h) found = q;
                        if (found >= 0) c = dv->counts[found].n++;
                        else if (dv->ncounts < 2048) { found = dv->ncounts++; dv->counts[found].h = h; dv->counts[found].n = 1; }
                        char nmc[256], shc[256]; snprintf(nmc, sizeof nmc, "%s", pn_name); snprintf(shc, sizeof shc, "%s", pn_short); as_clean(nmc); as_clean(shc);
                        if (pn_has[0] && pn_has[1] && pn_rng[1] > pn_rng[0])
                            snprintf(g.key, sizeof g.key, "name:%d:%s\x1f%s\x1f%.17g,%.17g", c, nmc, shc, pn_rng[0], pn_rng[1]);
                        else snprintf(g.key, sizeof g.key, "name:%d:%s\x1f%s", c, nmc, shc);
                    } else snprintf(g.key, sizeof g.key, "pos:%d", k);
                } else if (nchain && cd > dd) {   /* a chain's own mixer */
                    int mixer = 0; for (int q = cd; q < d; q++) if (!strcmp(stack[q], "MixerDevice")) mixer = 1;
                    if (mixer && (!strcmp(owner, "Volume") || !strcmp(owner, "Panorama"))) {
                        g.kind = 'X'; g.owner = chains[nchain - 1].id; snprintf(g.key, sizeof g.key, "%s", !strcmp(owner, "Volume") ? "cvol" : "cpan"); add = 1;
                    }
                } else if (rl >= 2 && !strcmp(r0, "DeviceChain") && !strcmp(r1, "Mixer")) {
                    g.kind = 'M'; add = 1;
                    if (!strcmp(owner, "Volume")) snprintf(g.key, sizeof g.key, "vol");
                    else if (!strcmp(owner, "Pan")) snprintf(g.key, sizeof g.key, "pan");
                    else if (!strcmp(owner, "Tempo") && t.kind == 'm') snprintf(g.key, sizeof g.key, "tempo");
                    else if (!strcmp(owner, "Send") && send_k >= 0) snprintf(g.key, sizeof g.key, "send:%d", send_k);
                    else add = 0;
                }
                if (add) {
                    struct as_tgt *ng = grow(t.tgt, &t.captgt, t.ntgt + 1, sizeof *t.tgt); if (!ng) { free(devs); return -1; }
                    t.tgt = ng; t.tgt[t.ntgt++] = g;
                }
            }
        }
#undef ATTRS
        if (self) {   /* as its end tag */
            if (in_track) {
                if (env && !strcmp(stack[d - 1], "AutomationEnvelope")) env = NULL;
                else if (pn_depth >= 0 && d == pn_depth) pn_depth = -1;
                else if (ndev && devs[ndev - 1].depth == d) ndev--;
                else if (nchain && chains[nchain - 1].depth == d) nchain--;
                else if (d == track_depth) { as_track_end(o, &t); in_track = 0; ndev = nchain = 0; env = NULL; pn_depth = -1; }
            }
            d--;
        }
    }
    if (in_track) as_track_end(o, &t);   /* (a cut file: the script refuses it without END) */
    else out_str(o, "END\n");
    free(devs);
    return 0;
}

/* the whole job: inflate (gzip), scan, write <out>.tmp, rename */
int lrh_autoset_read(const char *als, int fd, const char *out) {   /* fd >= 0: the file, opened (and closed here) */
#ifdef __APPLE__
    if (fd < 0 && !getenv("LRH_AUTOSET_PATHS")) return -1;   /* never by path inside the app (lrh_as_path_allowed); the
                                                                 command-line test tool sets this for its own files */
#endif
    FILE *f = fd >= 0 ? fdopen(fd, "rb") : fopen(als, "rb");
    if (!f) return -1;
    z_stream z; memset(&z, 0, sizeof z);
    if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) { fclose(f); return -1; }
    size_t cap = 1 << 22, n = 0; char *x = malloc(cap);
    unsigned char in[1 << 16]; int r = Z_OK;
    while (x && r != Z_STREAM_END) {
        if (!z.avail_in) { z.avail_in = (uInt)fread(in, 1, sizeof in, f); z.next_in = in; if (!z.avail_in) break; }
        if (n + (1 << 16) > cap) { char *y = realloc(x, cap * 2); if (!y) { free(x); x = NULL; break; } x = y; cap *= 2; }
        z.next_out = (Bytef *)x + n; z.avail_out = (uInt)(cap - n);
        r = inflate(&z, Z_NO_FLUSH);
        n = cap - z.avail_out;
        if (r != Z_OK && r != Z_STREAM_END) break;
    }
    inflateEnd(&z); fclose(f);
    if (!x || r != Z_STREAM_END) { free(x); return -1; }   /* a Set being written: the script asks again */
    struct as_out o = {0};
    int ok = as_scan(x, n, &o);
    free(x);
    if (ok || !o.b) { free(o.b); return -1; }
    char tmp[4200]; snprintf(tmp, sizeof tmp, "%s.tmp", out);
    FILE *w = fopen(tmp, "wb");
    if (!w) { free(o.b); return -1; }
    int good = fwrite(o.b, 1, o.n, w) == o.n;
    good &= fclose(w) == 0;
    free(o.b);
    if (!good || rename(tmp, out)) { remove(tmp); return -1; }
    return 0;
}

struct as_job { char out[4100], als[4100]; int fd; };
static void *as_thread(void *arg) {
    struct as_job *j = arg;
    if (lrh_autoset_read(j->als, j->fd, j->out)) lrh_log("autoset: could not read %s", j->als);
    free(j);
    return NULL;
}
/* On macOS the helper never opens a Set by its path: a Set lives in Documents, Music or on another volume, and an
 * open from here would raise macOS's permission prompt for the helper (and a pending prompt for the helper
 * holds Live's own file opening at start until it is answered). Only the file Live hands over is read there;
 * a request without one is refused, and the script reads the Set itself (automation.py). Elsewhere: the path. */
int lrh_as_path_allowed(int fd) {
#ifdef __APPLE__
    return fd >= 0;
#else
    (void)fd;
    return 1;
#endif
}
int lrh_as_request(const char *buf, int fd) {   /* "asread\t<out>\t<als>"; 1 when it was one (then fd is ours) */
    if (strncmp(buf, "asread\t", 7)) return 0;
    if (!lrh_as_path_allowed(fd)) { lrh_log("autoset: a Set without its file handed over is not read (macOS)"); return 1; }
    const char *a = buf + 7, *tab = strchr(a, '\t');
    if (!tab) { if (fd >= 0) plat_fd_close(fd); return 1; }
    struct as_job *j = calloc(1, sizeof *j);
    if (!j) { if (fd >= 0) plat_fd_close(fd); return 1; }
    j->fd = fd;
    snprintf(j->out, sizeof j->out, "%.*s", (int)(tab - a), a);
    snprintf(j->als, sizeof j->als, "%s", tab + 1);
    size_t l = strlen(j->als); while (l && (j->als[l - 1] == '\n' || j->als[l - 1] == '\r')) j->als[--l] = 0;
    if (plat_thread(as_thread, j)) { if (fd >= 0) plat_fd_close(fd); free(j); }
    return 1;
}
