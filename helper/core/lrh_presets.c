/* lrh_presets.c: the plug-in preset index for the LiveRemote script (live/LiveRemote/presets.py), and the preset files
 * it loads into a plug-in.
 *
 * Live loads a plug-in's state from a VST3 preset (.vstpreset) or an Audio Unit preset (.aupreset). The helper reads
 * the preset folders (on its own thread, never Live's), lists every preset with its folder, author, tags and
 * description, and turns the one the MPC picks into the file Live loads (lrh_pformat.c). Sources, for any plug-in:
 *   - VST3 and Audio Unit presets in the standard preset folders (/Library/Audio/Presets and the user's): by the class
 *     id (VST3) or the codes (AU) inside them; loaded as they are ("file")
 *   - VST2 program and bank files (.fxp / .fxb) there and in the library folders a plug-in names (Nexus), and the NKS
 *     presets the NKS database lists (Komplete Kontrol's, read with the system's sqlite3, plat_nks_files): by the
 *     plug-in's VST2 id or name in them. Their chunk is a VST2 state ("chunk": which form the VST3 or AU version takes
 *     is found out by loading, presets.py); parameter programs ("params") are set through Live's parameters
 * and the per-synth adapters (FAMS: lrh_pxj.c, lrh_padapt.c) for synths whose own files hold the state plainly:
 *   XferJson (Xfer Records), .vital (Vital), .h2p (u-he Diva), Valhalla's .vpreset (XML: the plug-in's state is the
 *   same XML in binary-XML form, by the plug-in it names); and Arturia's preset files (each plug-in's folder under
 *   /Library/Arturia/Presets: the file is the plug-in's state), checked by loading like VST2 states
 * Plug-ins are named as Live names them: VST3 and VST2 from Live's own plug-in list (PluginScanDb.txt in the newest
 * Live preferences folder: class id, name, vendor, version, a VST2's id), Audio Units from their components'
 * Info.plist. A file's plug-in: its VST3 class id, its AU codes, or for a VST2 id the VST3 version of the plug-in (the
 * VST2 of that id by name, else the VST3 whose class id holds the id, as VST3 versions of VST2 plug-ins do); an AU
 * of the same name joins it.
 *
 * Files, in <state dir>/presets (the script reads them; each written to .tmp and renamed):
 *   plugins.txt   "LRPP 1", then per plug-in with presets:
 *                 P <key> <VST3 name> <AU name> <vendor> <class id|-> <AU codes, hex|-> <VST2 0|1> <presets> <VST3 version> <AU version>
 *   <key>.txt     "LRPI 1 <key> <presets>", then F <id> <parent> <name> (folders, parents first; 0 is the top) and
 *                 E <folder> <formats: 1 VST3, 2 AU> <kind> <name> <author> <tags> <description> <path>, sorted;
 *                 kind: file, chunk, params, arturia, or an adapter's (xj, vital, h2p, juxml)
 *   ratings.txt   "LRPR 1", then R <stars 0..5> <favourite 0|1> <path>: what the plug-ins' own browsers keep (below)
 *   conv/<seq>.vstpreset | conv/<seq>.aupreset, then conv/<seq>.ok ("ok", then "expect <parameter> <value 0..1>"
 *                 lines: what Live should show once the plug-in has the state; for params "param <index> <value>")
 *                 or conv/<seq>.err (the reason)
 * Requests (localhost 47830, the waveform port):
 *   ppconv <seq>\t<key>\t<vst3|au>\t<route>\t<path>   make the preset file for this entry of the index (one at a
 *                 time); route: file, the adapter's, chunk (the chunk as the component state), vst2bank (the chunk in
 *                 a VST2 bank after "VstW"), juce / vstdata (the AU class info key), params, arturia (the file),
 *                 juxml (a .vpreset in binary-XML form: in a VST2 bank, or the AU's "jucePluginState")
 *   ppscan        look for changes now (the MPC opened a preset list)
 * The folders are looked at every PP_CHECK seconds (each folder's time stamp, the NKS database's); a change reads them
 * again, a file's metadata kept by its size and time. The ratings' sources likewise, on their own (a star given in a
 * plug-in changes no preset folder). Every conversion is checked before it is handed over: a file
 * that would load garbage is refused with its reason. */
#include "lrh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PP_CHECK 15.0
#define PP_MAX_FILE (64 << 20)
#define PP_HEAD 16384

enum { PK_VST3 = 1, PK_AU, PK_FXP, PK_NKS, PK_XJ, PK_VITAL, PK_H2P, PK_ALAB, PK_VPRESET };
#define B(k) (1 << (k))
static const struct fam {   /* the adapters */
    const char *key; int kind; const char *route;
    const char *cid, *au, *fxid;   /* VST3 class id, AU codes (type, subtype, manufacturer), the plug-in's VST2 id */
    int fmts;                      /* 1 VST3, 2 AU: the preset files it can be turned into */
} FAMS[] = {
    {"xfer-json", PK_XJ, "xj", "56534558667350736572756D20320000", "aumuXf2XXFER", NULL, 3},
    {"vital", PK_VITAL, "vital", "56535456697461766974616C00000000", "aumuVitaTyte", "Vita", 3},
    {"uhe-diva", PK_H2P, "h2p", "D39D5B69D6AF42FA1234567844695661", NULL, NULL, 1},
};
#define NFAMS (int)(sizeof FAMS / sizeof FAMS[0])
static const struct root { const char *path; int kinds; int strip; } ROOTS[] = {   /* strip: leading folders not shown */
    {"/Library/Audio/Presets", B(PK_VST3) | B(PK_AU) | B(PK_FXP) | B(PK_NKS) | B(PK_VPRESET), 2},
    {"~/Library/Audio/Presets", B(PK_VST3) | B(PK_AU) | B(PK_FXP) | B(PK_NKS) | B(PK_VPRESET), 2},
    {"/Library/Application Support/Valhalla DSP, LLC", B(PK_VPRESET), 1},
    {"@nexus", B(PK_FXP), 0},                                   /* the library folder the plug-in's settings name */
    {"/Library/Audio/Presets/Xfer Records/*/Presets", B(PK_XJ), 0},
    {"~/Library/Audio/Presets/Xfer Records/*/Presets", B(PK_XJ), 0},
    {"@vital", B(PK_VITAL), 0},
    {"/Library/Audio/Presets/u-he/Diva", B(PK_H2P), 0},
    {"~/Library/Audio/Presets/u-he/Diva", B(PK_H2P), 0},
    {"/Library/Arturia/Presets/*", B(PK_ALAB), 0},             /* one folder per plug-in, named as the plug-in */
};
#define NROOTS (int)(sizeof ROOTS / sizeof ROOTS[0])
static const char *const KIND_NAME[] = {"", "file", "file", "chunk", "chunk", "xj", "vital", "h2p", "arturia", "juxml"};

/* ---- the index ---- */
struct ent {
    char *path, *rel, *name, *author, *tags, *desc;   /* rel: the folders shown, '/' between them */
    int kind, fam, fmts, params; char id[33];          /* id: a VST3 class id, AU codes, or a VST2 id (fxp, NKS) */
    char *pname;                                       /* NKS: the plug-in's name in it ("" none) */
    int64_t size, mtime;
};
struct plug {
    char key[48], name3[96], nameau[96], vendor[96], cid[33], au[13], ver3[32], verau[32];
    int vst2, fam, fx;   /* fam: FAMS index, -1 generic; fx: an effect */
    struct ent **e; int n, cap;
};
struct live_plug { char fmt; char cid[33]; char name[96], vendor[96], version[32]; int fx; };   /* fx: an effect */
struct au_comp { char codes[13]; char name[96], vendor[96], version[32]; };
static struct {
    plat_lock *lk;
    struct ent *e; int n, cap;      /* every file found (the last scan) */
    struct plug *p; int np;
    struct live_plug *lp; int nlp;
    struct au_comp *au; int nau;
    uint32_t sig;                   /* the folders' time stamps when last read */
    volatile int scan_now;
    long converted, failed;
} ix;
static plat_lock *conv_lk;
static int skip_asking;   /* a first pass: the places where the system would ask the user first are left for the second */
extern int lrh_pp_sync;

static int ci_cmp(const char *a, const char *b, size_t n) {   /* ASCII letters without case, n characters at most */
    for (size_t i = 0; i < n; i++) {
        int c = (unsigned char)a[i], d = (unsigned char)b[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (d >= 'A' && d <= 'Z') d += 32;
        if (c != d || !c) return c - d;
    }
    return 0;
}
static char *dupstr(const char *s) { size_t n = strlen(s ? s : "") + 1; char *d = malloc(n); if (d) memcpy(d, s ? s : "", n); return d; }
static void clean(char *s) { for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' '; }
static uint8_t *read_file(const char *path, size_t max, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = malloc(max + 1);
    size_t got = b ? fread(b, 1, max, f) : 0;
    fclose(f);
    if (!b) return NULL;
    b[got] = 0; *n = got;
    return b;
}
static uint8_t *read_whole(const char *path, size_t *n) {
    int64_t size;
    if (plat_file_info(path, &size, NULL, NULL) || size > PP_MAX_FILE) return NULL;
    return read_file(path, (size_t)size, n);
}
const char *lrh_pp_sysroot = "";   /* the tests: a folder standing in for the system's root */
static void expand(const char *p, char *out, size_t n) {
    if (p[0] == '~') snprintf(out, n, "%s%s", plat_home(), p + 1);
    else snprintf(out, n, "%s%s", lrh_pp_sysroot, p);
}
static int ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    if (a < b) return 0;
    for (size_t i = 0; i < b; i++) { char c = s[a - b + i], d = suf[i]; if (c >= 'A' && c <= 'Z') c += 32; if (d >= 'A' && d <= 'Z') d += 32; if (c != d) return 0; }
    return 1;
}

/* ---- the plug-ins: Live's list, the Audio Units ---- */
static int csv_split(char *l, char **f, int max) {   /* a CSV line in place: quoted fields keep commas */
    int n = 0;
    while (*l && n < max) {
        if (*l == '"') {
            char *s = ++l, *o = l;
            while (*l && !(*l == '"' && l[1] != '"')) { if (*l == '"') l++; *o++ = *l++; }
            if (*l == '"') l++;
            *o = 0; f[n++] = s;
            if (*l == ',') l++;
        } else {
            f[n++] = l;
            while (*l && *l != ',') l++;
            if (*l == ',') *l++ = 0;
        }
    }
    return n;
}
static void read_live_plugins(void) {
    char base[1024], best[1200] = ""; int64_t best_t = -1;
    snprintf(base, sizeof base, "%s/Library/Preferences/Ableton", plat_home());
    plat_dir *d = plat_dir_open(base);
    const char *nm; int isd, isl;
    while (d && (nm = plat_dir_next(d, &isd, &isl))) {
        if (strncmp(nm, "Live ", 5)) continue;
        char f[1200]; int64_t t;
        snprintf(f, sizeof f, "%s/%s/PluginScanDb.txt", base, nm);
        if (!plat_file_info(f, NULL, &t, NULL) && t > best_t) { best_t = t; snprintf(best, sizeof best, "%s", f); }
    }
    plat_dir_close(d);
    free(ix.lp); ix.lp = NULL; ix.nlp = 0;
    size_t n; char *t = best[0] ? (char *)read_whole(best, &n) : NULL;
    if (!t) return;
    int in = 0, cap = 0;
    for (char *l = t, *nl; l && *l; l = nl) {
        nl = strchr(l, '\n'); if (nl) *nl++ = 0;
        size_t ll = strlen(l); if (ll && l[ll - 1] == '\r') l[ll - 1] = 0;
        if (strstr(l, "information about all plugins")) { in = strstr(l, " start") != NULL; continue; }
        if (!in || strncmp(l, "PluginId", 8) == 0) continue;
        char *f[16]; int k = csv_split(l, f, 16);
        if (k < 6) continue;
        struct live_plug p; memset(&p, 0, sizeof p);
        p.fx = strstr(f[2], ":audiofx:") != NULL || strstr(f[2], ":midifx:") != NULL;
        if (!strncmp(f[2], "device:vst3:", 12)) {
            const char *c = strrchr(f[2], ':') + 1; int j = 0;
            for (; *c && j < 32; c++) if (*c != '-') p.cid[j++] = (char)(*c >= 'a' && *c <= 'f' ? *c - 32 : *c);
            p.cid[j] = 0; p.fmt = '3';
        } else if (!strncmp(f[2], "device:vst:", 11)) {   /* a VST2: its id in decimal */
            const char *c = strrchr(f[2], ':') + 1; int j = 0;
            for (; *c >= '0' && *c <= '9' && j < 32; c++) p.cid[j++] = *c;
            p.cid[j] = 0; p.fmt = '2';
        }
        else continue;
        snprintf(p.name, sizeof p.name, "%s", f[3]); snprintf(p.vendor, sizeof p.vendor, "%s", f[4]);
        snprintf(p.version, sizeof p.version, "%s", f[5]);
        clean(p.name); clean(p.vendor); clean(p.version);
        if (ix.nlp == cap) { cap = cap ? cap * 2 : 512; struct live_plug *g = realloc(ix.lp, (size_t)cap * sizeof *g); if (!g) break; ix.lp = g; }
        ix.lp[ix.nlp++] = p;
    }
    free(t);
}
static void xml_text(const char *s, const char *e, char *out, size_t n) {   /* element text, the five entities */
    size_t k = 0;
    for (; s < e && k + 1 < n; s++) {
        if (*s == '&') {
            static const char *const ent[5][2] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}};
            int hit = 0;
            for (int i = 0; i < 5; i++) if (!strncmp(s, ent[i][0], strlen(ent[i][0]))) { out[k++] = ent[i][1][0]; s += strlen(ent[i][0]) - 1; hit = 1; break; }
            if (hit) continue;
        }
        out[k++] = *s;
    }
    out[k] = 0;
}
static int plist_value(const char *s, const char *e, const char *key, char *out, size_t n) {   /* <key>k</key><string>v */
    char k[64]; snprintf(k, sizeof k, "<key>%s</key>", key);
    const char *p = pp_memmem(s, (size_t)(e - s), k, strlen(k));
    if (!p) return -1;
    p += strlen(k);
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p + 8 > e || strncmp(p, "<string>", 8)) return -1;
    p += 8;
    const char *q = pp_memmem(p, (size_t)(e - p), "</string>", 9);
    if (!q) return -1;
    xml_text(p, q, out, n);
    return 0;
}
static void read_components(void) {
    free(ix.au); ix.au = NULL; ix.nau = 0;
    int cap = 0;
    const char *dirs[2] = {"/Library/Audio/Plug-Ins/Components", "~/Library/Audio/Plug-Ins/Components"};
    for (int di = 0; di < 2; di++) {
        char dir[1024]; expand(dirs[di], dir, sizeof dir);
        plat_dir *d = plat_dir_open(dir);
        const char *nm; int isd, isl;
        while (d && (nm = plat_dir_next(d, &isd, &isl))) {
            if (!ends_with(nm, ".component")) continue;
            char f[2048]; size_t n;
            snprintf(f, sizeof f, "%s/%s/Contents/Info.plist", dir, nm);
            char *t = (char *)read_file(f, 1 << 20, &n);
            if (!t) continue;
            char ver[32] = "";
            plist_value(t, t + n, "CFBundleShortVersionString", ver, sizeof ver);
            const char *p = strstr(t, "<key>AudioComponents</key>"), *e = t + n;
            const char *arr_end = p ? strstr(p, "</array>") : NULL;
            while (p && (p = strstr(p, "<dict>")) && (!arr_end || p < arr_end)) {
                const char *q = p + 6;   /* the matching end: dictionaries nest (resourceUsage) */
                for (int depth = 1; q && depth; ) {
                    const char *o = strstr(q, "<dict>"), *c = strstr(q, "</dict>");
                    if (!c) { q = NULL; break; }
                    if (o && o < c) { depth++; q = o + 6; } else { depth--; q = depth ? c + 7 : c; }
                }
                if (!q) break;
                char name[192], type[8], sub[8], man[8];
                if (!plist_value(p, q, "name", name, sizeof name) && !plist_value(p, q, "type", type, sizeof type) &&
                    !plist_value(p, q, "subtype", sub, sizeof sub) && !plist_value(p, q, "manufacturer", man, sizeof man) &&
                    strlen(type) == 4 && strlen(sub) == 4 && strlen(man) == 4) {
                    struct au_comp c; memset(&c, 0, sizeof c);
                    snprintf(c.codes, sizeof c.codes, "%s%s%s", type, sub, man);
                    char *colon = strstr(name, ": ");
                    if (colon) { *colon = 0; snprintf(c.vendor, sizeof c.vendor, "%s", name); snprintf(c.name, sizeof c.name, "%s", colon + 2); }
                    else snprintf(c.name, sizeof c.name, "%s", name);
                    snprintf(c.version, sizeof c.version, "%s", ver);
                    clean(c.name); clean(c.vendor);
                    if (ix.nau == cap) { cap = cap ? cap * 2 : 256; struct au_comp *g = realloc(ix.au, (size_t)cap * sizeof *g); if (!g) break; ix.au = g; }
                    ix.au[ix.nau++] = c;
                }
                p = q + 7;
                if (p >= e) break;
            }
            free(t);
        }
        plat_dir_close(d);
    }
}
static const struct live_plug *live_by_cid(const char *cid) {
    for (int i = 0; i < ix.nlp; i++) if (ix.lp[i].fmt == '3' && !strcmp(ix.lp[i].cid, cid)) return &ix.lp[i];
    return NULL;
}
static const struct au_comp *au_by_codes(const char *codes) {
    for (int i = 0; i < ix.nau; i++) if (!strcmp(ix.au[i].codes, codes)) return &ix.au[i];
    return NULL;
}

/* ---- reading the folders ---- */
struct prev { struct ent **e; int n; };   /* the last scan's entries by path: metadata kept by size and time */
static int ent_path_cmp(const void *a, const void *b) { return strcmp((*(struct ent *const *)a)->path, (*(struct ent *const *)b)->path); }
static const struct ent *prev_find(const struct prev *pv, const char *path) {
    int lo = 0, hi = pv->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(pv->e[m]->path, path);
        if (!c) return pv->e[m];
        if (c < 0) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}
static void nexus_root(char *out, size_t n) {   /* reFX Nexus: its settings name the library folder */
    char cfg[1024], dir[900] = ""; size_t len;
    out[0] = 0;
    char users[900]; snprintf(users, sizeof users, "%s", plat_home());   /* the shared folder beside the home folders */
    char *slash = strrchr(users, '/'); if (slash) *slash = 0;
    snprintf(cfg, sizeof cfg, "%s/Shared/reFX/nexus/settings.json", users);
    char *t = (char *)read_file(cfg, 1 << 20, &len);
    if (t) { pp_json_str(t, len, "library_folder", dir, sizeof dir); free(t); }
    if (dir[0]) snprintf(out, n, "%s/Presets", dir);
}
static void vital_root(char *out, size_t n) {   /* Vital's data folder: its settings name it when moved */
    char cfg[1024]; size_t len;
    snprintf(cfg, sizeof cfg, "%s/Library/Application Support/vital/Vital.config", plat_home());
    char *t = (char *)read_file(cfg, 65536, &len), dir[900] = "";
    if (t) { pp_json_str(t, len, "data_directory", dir, sizeof dir); free(t); }
    if (dir[0]) snprintf(out, n, "%s", dir);
    else snprintf(out, n, "%s/Music/Vital", plat_home());
}
struct ents { struct ent *e; int n, cap; };
static void free_ent(struct ent *e) { free(e->path); free(e->rel); free(e->name); free(e->author); free(e->tags); free(e->desc); free(e->pname); }
static int add_ent(struct ents *a, struct ent *e) {
    if (a->n == a->cap) {
        int cap = a->cap ? a->cap * 2 : 4096;
        struct ent *g = realloc(a->e, (size_t)cap * sizeof *g);
        if (!g) return -1;
        a->e = g; a->cap = cap;
    }
    a->e[a->n++] = *e;
    return 0;
}
static int kind_of(const char *fname, int kinds) {   /* what a file can be, by its name (XferJson, Analog Lab: content) */
    if (ends_with(fname, ".fxp") || ends_with(fname, ".fxb")) return kinds & B(PK_FXP) ? PK_FXP : 0;
    if (ends_with(fname, ".nksf") || ends_with(fname, ".nksfx")) return kinds & B(PK_NKS) ? PK_NKS : 0;
    if (ends_with(fname, ".vital")) return kinds & B(PK_VITAL) ? PK_VITAL : 0;
    if (ends_with(fname, ".h2p")) return kinds & B(PK_H2P) ? PK_H2P : 0;
    if (ends_with(fname, ".vstpreset")) return kinds & B(PK_VST3) ? PK_VST3 : 0;
    if (ends_with(fname, ".aupreset")) return kinds & B(PK_AU) ? PK_AU : 0;
    if (ends_with(fname, ".vpreset")) return kinds & B(PK_VPRESET) ? PK_VPRESET : 0;
    if (kinds & B(PK_XJ)) return PK_XJ;
    if ((kinds & B(PK_ALAB)) && !strchr(fname, '.')) return PK_ALAB;
    return 0;
}
static int fam_of(int kind) { for (int f = 0; f < NFAMS; f++) if (FAMS[f].kind == kind) return f; return -1; }
/* what a file is and its metadata; 0 = taken */
static int read_entry(const char *path, const char *fname, int kinds, struct ent *e) {
    int kind = kind_of(fname, kinds);
    if (!kind) return -1;
    size_t n; uint8_t *h = read_file(path, PP_HEAD, &n);
    if (!h) return -1;
    char name[256] = "", author[128] = "", tags[256] = "", desc[256] = "", pname[96] = "", bank[160] = "";
    int ok = -1, fam = -1, params = 0; e->id[0] = 0;
    struct pp_vst2 v; struct pp_nks k;
    switch (kind) {
    case PK_FXP:   /* a program or bank of any plug-in: its VST2 id */
        if (!pp_vst2_read(h, n, &v) || (n == PP_HEAD && !memcmp(h, "CcnK", 4))) {
            if (n == PP_HEAD) {   /* a big chunk: the head is enough for the kind (the file is read whole to load) */
                free(h); h = read_whole(path, &n);
                if (!h || pp_vst2_read(h, n, &v)) break;
            }
            memcpy(e->id, v.magic, 4); e->id[4] = 0;
            params = v.kind == 'p' || v.kind == 'P' ? (int)v.nparams : 0;
            ok = 0;
        }
        break;
    case PK_NKS:
        if (!pp_nks_read(h, n, &k) || n == PP_HEAD) {
            if (pp_nks_read(h, n, &k)) { free(h); h = read_whole(path, &n); if (!h || pp_nks_read(h, n, &k)) break; }
            if (!k.magic[0] && !k.uid[0] && !k.plugin[0]) break;
            snprintf(e->id, sizeof e->id, "%s", k.uid[0] ? k.uid : k.magic);
            snprintf(name, sizeof name, "%s", k.name); snprintf(author, sizeof author, "%s", k.author);
            snprintf(tags, sizeof tags, "%s", k.tags); snprintf(desc, sizeof desc, "%s", k.desc);
            snprintf(pname, sizeof pname, "%s", k.plugin);
            const char *slash = strchr(k.bank, '/');   /* the bank chain after the product's own name */
            snprintf(bank, sizeof bank, "%s", slash ? slash + 1 : "");
            ok = 0;
        }
        break;
    case PK_XJ:
        if (!pp_xj_meta(h, n, name, sizeof name, author, sizeof author, tags, sizeof tags, desc, sizeof desc)) { fam = fam_of(kind); ok = 0; }
        break;
    case PK_VITAL:
        if (!pp_vital_meta((const char *)h, n, author, sizeof author, tags, sizeof tags, desc, sizeof desc)) { fam = fam_of(kind); ok = 0; }
        break;
    case PK_H2P:
        if (!pp_h2p_meta((const char *)h, n, author, sizeof author, tags, sizeof tags, desc, sizeof desc)) { fam = fam_of(kind); ok = 0; }
        break;
    case PK_ALAB:   /* (its plug-in: the folder it is under, walk_root) */
        if (!pp_alab_meta((const char *)h, n, name, sizeof name, bank, sizeof bank, author, sizeof author, tags, sizeof tags, desc, sizeof desc)) {
            ok = 0; bank[0] = 0;
        }
        break;
    case PK_VPRESET:
        if (!pp_vpreset_meta((const char *)h, n, pname, sizeof pname, name, sizeof name)) ok = 0;
        break;
    case PK_VST3:
        if (n >= 48 && !memcmp(h, "VST3", 4)) {
            memcpy(e->id, h + 8, 32); e->id[32] = 0;
            for (char *c = e->id; *c; c++) if (*c >= 'a' && *c <= 'f') *c -= 32;
            ok = 0;
        }
        break;
    case PK_AU:
        if (!pp_aupreset_codes((const char *)h, e->id)) ok = 0;
        break;
    }
    free(h);
    if (ok) return -1;
    if (!name[0]) {   /* the file's name without its extension */
        snprintf(name, sizeof name, "%s", fname);
        char *dot = strrchr(name, '.');
        if (dot && dot != name) *dot = 0;
    }
    clean(name); clean(author); clean(tags); clean(desc); clean(pname);
    e->kind = kind; e->fam = fam; e->params = params;
    e->fmts = fam >= 0 ? FAMS[fam].fmts : kind == PK_VST3 || kind == PK_ALAB ? 1 : kind == PK_AU ? 2 : 3;
    e->name = dupstr(name); e->author = dupstr(author); e->tags = dupstr(tags); e->desc = dupstr(desc); e->pname = dupstr(pname);
    e->rel = bank[0] ? dupstr(bank) : NULL;   /* (an NKS bank chain: the folders shown) */
    return 0;
}
static void walk(const char *dir, const char *rel, int kinds, int strip, int depth, const struct prev *pv, struct ents *out, uint32_t *sig) {
    if (depth > 12 || (skip_asking && depth == 0 && plat_asks_permission(dir))) return;
    int64_t mt = 0;
    plat_file_info(dir, NULL, &mt, NULL);
    *sig = (*sig ^ (uint32_t)mt ^ (uint32_t)(mt >> 32)) * 16777619u;
    plat_dir *d = plat_dir_open(dir);
    const char *nm; int isd, isl;
    while (d && (nm = plat_dir_next(d, &isd, &isl))) {
        if (nm[0] == '.' || isl) continue;   /* hidden files; links (a folder linked in twice) */
        char path[2048];
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        if (isd) {
            if (!strcmp(nm, "Live Remote")) continue;
            char r[1024];
            if (strip > 0) r[0] = 0;
            else if (!strcmp(nm, "Presets")) snprintf(r, sizeof r, "%s", rel);   /* a folder level that says nothing */
            else snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", nm);
            walk(path, r, kinds, strip > 0 ? strip - 1 : 0, depth + 1, pv, out, sig);
            continue;
        }
        if (!pv || !kind_of(nm, kinds)) continue;   /* only the time stamps; a file of no kind looked for */
        int64_t size, mtime;
        if (plat_file_info(path, &size, &mtime, NULL)) continue;
        struct ent e; memset(&e, 0, sizeof e);
        const struct ent *old = prev_find(pv, path);
        if (old && old->size == size && old->mtime == mtime) {
            e = *old;
            e.name = dupstr(old->name); e.author = dupstr(old->author); e.tags = dupstr(old->tags); e.desc = dupstr(old->desc);
            e.pname = dupstr(old->pname); e.rel = old->kind == PK_NKS ? dupstr(old->rel) : NULL;
        } else if (read_entry(path, nm, kinds, &e)) continue;
        if (!e.rel || !e.rel[0]) { free(e.rel); e.rel = dupstr(rel); }
        e.path = dupstr(path); e.size = size; e.mtime = mtime;
        if (add_ent(out, &e)) free_ent(&e);
    }
    plat_dir_close(d);
}
/* each root's real folders ("*": every folder at that level) */
static void for_roots(void (*fn)(const char *dir, const struct root *r, void *arg), void *arg) {
    for (int i = 0; i < NROOTS; i++) {
        char p[1024];
        if (!strcmp(ROOTS[i].path, "@vital")) vital_root(p, sizeof p);
        else if (!strcmp(ROOTS[i].path, "@nexus")) { nexus_root(p, sizeof p); if (!p[0]) continue; }
        else expand(ROOTS[i].path, p, sizeof p);
        size_t pl = strlen(p);
        if (pl > 2 && !strcmp(p + pl - 2, "/*")) strcat(p, "/");   /* a last "*": every folder there */
        char *star = strstr(p, "/*/");
        if (!star) { fn(p, &ROOTS[i], arg); continue; }
        *star = 0;
        if (skip_asking && plat_asks_permission(p)) continue;   /* (listing it would already ask) */
        plat_dir *d = plat_dir_open(p);
        const char *nm; int isd, isl;
        while (d && (nm = plat_dir_next(d, &isd, &isl))) {
            if (!isd || isl || nm[0] == '.') continue;
            char q[2048]; snprintf(q, sizeof q, "%s/%s%s%s", p, nm, star[3] ? "/" : "", star + 3);
            fn(q, &ROOTS[i], arg);
        }
        plat_dir_close(d);
    }
}
struct walk_arg { const struct prev *pv; struct ents out; uint32_t sig; };
static void walk_root(const char *dir, const struct root *r, void *arg) {
    struct walk_arg *a = arg;
    int first = a->out.n;
    walk(dir, "", r->kinds, r->strip, 0, a->pv, &a->out, &a->sig);
    if (r->kinds & B(PK_ALAB)) {   /* Arturia's: the plug-in is the folder's name */
        const char *nm = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
        for (int i = first; i < a->out.n; i++) if (a->out.e[i].kind == PK_ALAB) { free(a->out.e[i].pname); a->out.e[i].pname = dupstr(nm); }
    }
}
/* the NKS database's presets: files, not folders (it lists them; their folders hold the instruments' samples too) */
static void nks_file(const char *path, int is_dir, void *arg) {
    struct walk_arg *a = arg;
    if (skip_asking && plat_asks_permission(path)) return;
    if (is_dir) { walk(path, "", B(PK_NKS), 0, 0, a->pv, &a->out, &a->sig); return; }
    const char *nm = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    int64_t size, mtime;
    if (!kind_of(nm, B(PK_NKS)) || plat_file_info(path, &size, &mtime, NULL)) return;
    struct ent e; memset(&e, 0, sizeof e);
    const struct ent *old = prev_find(a->pv, path);
    if (old && old->size == size && old->mtime == mtime) {
        e = *old;
        e.name = dupstr(old->name); e.author = dupstr(old->author); e.tags = dupstr(old->tags); e.desc = dupstr(old->desc);
        e.pname = dupstr(old->pname); e.rel = dupstr(old->rel);
    } else if (read_entry(path, nm, B(PK_NKS), &e)) return;
    if (!e.rel || !e.rel[0]) { free(e.rel); e.rel = dupstr("NKS"); }
    e.path = dupstr(path); e.size = size; e.mtime = mtime;
    if (add_ent(&a->out, &e)) free_ent(&e);
}
static uint32_t nks_stamp(void) {   /* the NKS database's time stamp */
    char db[1200]; int64_t mt = 0;
    snprintf(db, sizeof db, "%s/Library/Application Support/Native Instruments/Komplete Kontrol/komplete.db3", plat_home());
    plat_file_info(db, NULL, &mt, NULL);
    return (uint32_t)(mt ^ (mt >> 32));
}
static uint32_t signature(void) {   /* the folders' time stamps */
    struct walk_arg a = {NULL, {0}, 2166136261u};
    for_roots(walk_root, &a);
    return a.sig ^ nks_stamp();
}

/* ---- the plug-ins and their files ---- */
static struct plug *plug_for(const char *key) {
    for (int i = 0; i < ix.np; i++) if (!strcmp(ix.p[i].key, key)) return &ix.p[i];
    struct plug *g = realloc(ix.p, (size_t)(ix.np + 1) * sizeof *g);
    if (!g) return NULL;
    ix.p = g;
    struct plug *p = &ix.p[ix.np++];
    memset(p, 0, sizeof *p);
    snprintf(p->key, sizeof p->key, "%s", key);
    p->fam = -1;
    return p;
}
static void plug_add(struct plug *p, struct ent *e) {
    if (p->n == p->cap) { int cap = p->cap ? p->cap * 2 : 256; struct ent **g = realloc(p->e, (size_t)cap * sizeof *g); if (!g) return; p->e = g; p->cap = cap; }
    p->e[p->n++] = e;
}
static const struct au_comp *au_by_name(const char *name) {
    for (int i = 0; i < ix.nau; i++) if (!strcmp(ix.au[i].name, name)) return &ix.au[i];
    return NULL;
}
static void plug_identity(struct plug *p, const char *cid, const char *au) {
    if (cid && cid[0]) {
        snprintf(p->cid, sizeof p->cid, "%s", cid);
        const struct live_plug *l = live_by_cid(cid);
        if (l) {
            snprintf(p->name3, sizeof p->name3, "%s", l->name); snprintf(p->vendor, sizeof p->vendor, "%s", l->vendor);
            snprintf(p->ver3, sizeof p->ver3, "%s", l->version);
            p->fx = l->fx;
            for (int i = 0; i < ix.nlp; i++) if (ix.lp[i].fmt == '2' && !strcmp(ix.lp[i].name, l->name)) p->vst2 = 1;
            if (!au || !au[0]) {   /* the Audio Unit of the same plug-in */
                const struct au_comp *c = au_by_name(l->name);
                if (c) au = c->codes;
            }
        }
    }
    if (au && au[0]) {
        snprintf(p->au, sizeof p->au, "%s", au);
        const struct au_comp *c = au_by_codes(au);
        if (c) {
            snprintf(p->nameau, sizeof p->nameau, "%s", c->name); snprintf(p->verau, sizeof p->verau, "%s", c->version);
            if (!p->vendor[0]) snprintf(p->vendor, sizeof p->vendor, "%s", c->vendor);
        }
    }
}
static int ent_order(const void *a, const void *b) {   /* by folder, then name; case does not count */
    const struct ent *x = *(struct ent *const *)a, *y = *(struct ent *const *)b;
    int c = ci_cmp(x->rel, y->rel, (size_t)-1);
    return c ? c : ci_cmp(x->name, y->name, (size_t)-1);
}
static const struct live_plug *live_by_name(const char *name) {
    for (int i = 0; i < ix.nlp; i++) if (ix.lp[i].fmt == '3' && !strcmp(ix.lp[i].name, name)) return &ix.lp[i];
    return NULL;
}
/* the VST3 plug-in of a VST2 id (fxp, NKS): its name in the file, the VST2 of that id by name, else the VST3 whose
 * class id holds the id's four bytes */
static const struct live_plug *live_by_vst2(const char *magic, const char *pname) {
    const struct live_plug *l = pname && pname[0] ? live_by_name(pname) : NULL;
    if (l || strlen(magic) != 4) return l;
    uint32_t id = (uint32_t)(uint8_t)magic[0] << 24 | (uint32_t)(uint8_t)magic[1] << 16 | (uint32_t)(uint8_t)magic[2] << 8 | (uint8_t)magic[3];
    char want[24]; snprintf(want, sizeof want, "%u", id);
    for (int i = 0; i < ix.nlp && !l; i++)
        if (ix.lp[i].fmt == '2' && !strcmp(ix.lp[i].cid, want)) l = live_by_name(ix.lp[i].name);
    if (l) return l;
    char hex[9]; for (int c = 0; c < 4; c++) snprintf(hex + 2 * c, 3, "%02X", (uint8_t)magic[c]);
    for (int i = 0; i < ix.nlp; i++)
        if (ix.lp[i].fmt == '3') for (int o = 0; o + 8 <= 32; o += 2) if (!memcmp(ix.lp[i].cid + o, hex, 8)) return &ix.lp[i];
    return NULL;
}
static struct plug *plug_of_cid(const char *cid) {   /* the adapter's entry when it is one of them, else the plug-in's */
    for (int f = 0; f < NFAMS; f++) if (!strcmp(FAMS[f].cid, cid)) return plug_for(FAMS[f].key);
    char key[48]; snprintf(key, sizeof key, "vst3-%s", cid);
    struct plug *p = plug_for(key);
    if (p && !p->cid[0]) plug_identity(p, cid, NULL);
    return p;
}
static void group(void) {
    for (int i = 0; i < ix.np; i++) free(ix.p[i].e);
    free(ix.p); ix.p = NULL; ix.np = 0;
    for (int f = 0; f < NFAMS; f++) {
        struct plug *p = plug_for(FAMS[f].key);
        if (!p) return;
        p->fam = f; plug_identity(p, FAMS[f].cid, FAMS[f].au);
    }
    for (int i = 0; i < ix.n; i++) {
        struct ent *e = &ix.e[i];
        struct plug *p = NULL;
        if (e->fam >= 0) p = plug_for(FAMS[e->fam].key);
        else if (e->kind == PK_VST3) p = plug_of_cid(e->id);
        else if (e->kind == PK_AU) {   /* its adapter, the VST3 of the same name, else an AU of its own */
            for (int f = 0; f < NFAMS && !p; f++) if (FAMS[f].au && !strcmp(FAMS[f].au, e->id)) p = plug_for(FAMS[f].key);
            const struct au_comp *c = p ? NULL : au_by_codes(e->id);
            const struct live_plug *l = c ? live_by_name(c->name) : NULL;
            if (l) p = plug_of_cid(l->cid);
            else if (!p) {
                char key[48]; snprintf(key, sizeof key, "au-");
                for (int c2 = 0; c2 < 12; c2++) snprintf(key + 3 + 2 * c2, 3, "%02x", (uint8_t)e->id[c2]);
                p = plug_for(key);
                if (p && !p->au[0]) plug_identity(p, NULL, e->id);
            }
        } else if (e->kind == PK_ALAB || e->kind == PK_VPRESET) {   /* the plug-in they name */
            const struct live_plug *l = live_by_name(e->pname);
            if (l) p = plug_of_cid(l->cid);
        } else {   /* a VST2 state (fxp, NKS); a plug-in with an adapter has its own library (not the same twice) */
            const struct live_plug *l = strlen(e->id) == 32 ? live_by_cid(e->id) : live_by_vst2(e->id, e->pname);
            if (l) p = plug_of_cid(l->cid);
            if (p && p->fam >= 0) p = NULL;
        }
        if (p) plug_add(p, e);
    }
    for (int i = 0; i < ix.np; i++) {   /* a plug-in with its vendor's own files: not its NKS and VST2 copies too */
        struct plug *p = &ix.p[i];
        int own = 0;
        for (int k = 0; k < p->n && !own; k++) own = p->e[k]->kind == PK_ALAB;
        if (!own) continue;
        int m = 0;
        for (int k = 0; k < p->n; k++) if (p->e[k]->kind != PK_NKS && p->e[k]->kind != PK_FXP) p->e[m++] = p->e[k];
        p->n = m;
    }
    for (int i = 0; i < ix.np; i++) qsort(ix.p[i].e, (size_t)ix.p[i].n, sizeof *ix.p[i].e, ent_order);
}

/* ---- writing the index ---- */
static void mkdirs(const char *path) {   /* the folder and the ones above it */
    char p[1200]; snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++) if (*s == '/' || *s == '\\') { char c = *s; *s = 0; plat_mkdir(p); *s = c; }
    plat_mkdir(p);
}
static void dir_of(char *out, size_t n, const char *sub) { snprintf(out, n, "%s/presets%s%s", plat_state_dir(), sub ? "/" : "", sub ? sub : ""); }
static FILE *open_tmp(const char *path, char *tmp, size_t n) { snprintf(tmp, n, "%s.tmp", path); return fopen(tmp, "w"); }
/* the new file in place of the old one, only when it differs (the script reads a file again when its time changes) */
static void replace_if_changed(const char *tmp, const char *path) {
    size_t a, b; uint8_t *x = read_whole(tmp, &a), *y = read_whole(path, &b);
    if (x && y && a == b && !memcmp(x, y, a)) remove(tmp);
    else rename(tmp, path);
    free(x); free(y);
}
static void write_plug(const struct plug *p) {
    char path[1200], tmp[1300];
    dir_of(path, sizeof path, NULL);
    snprintf(path + strlen(path), sizeof path - strlen(path), "/%s.txt", p->key);
    FILE *f = open_tmp(path, tmp, sizeof tmp);
    if (!f) return;
    fprintf(f, "LRPI 1\t%s\t%d\n", p->key, p->n);
    /* folders: each distinct path once, parents first (the entries are sorted by path) */
    char **seen = calloc((size_t)p->n * 4 + 8, sizeof *seen);
    int nseen = 0, *ids = calloc((size_t)p->n + 1, sizeof *ids);
    for (int i = 0; seen && ids && i < p->n; i++) {
        const char *rel = p->e[i]->rel;
        int parent = 0;
        if (!rel[0]) { ids[i] = 0; continue; }
        char part[1024]; size_t k = 0;
        for (const char *s = rel;; s++) {
            if (*s == '/' || !*s) {
                part[k] = 0;
                int found = -1;
                for (int q = nseen - 1; q >= 0; q--) if (!strcmp(seen[q], part)) { found = q + 1; break; }
                if (found < 0) {
                    seen[nseen++] = dupstr(part); found = nseen;
                    const char *leaf = strrchr(part, '/');
                    fprintf(f, "F\t%d\t%d\t%s\n", found, parent, leaf ? leaf + 1 : part);
                }
                parent = found;
                if (!*s) break;
            }
            if (k + 1 < sizeof part) part[k++] = *s;
        }
        ids[i] = parent;
    }
    for (int i = 0; ids && i < p->n; i++) {
        const struct ent *e = p->e[i];
        int fmts = e->fmts;
        if (e->kind == PK_FXP || e->kind == PK_NKS || e->kind == PK_VPRESET) fmts = (p->cid[0] ? 1 : 0) | (p->au[0] ? 2 : 0);   /* (tried by loading) */
        fprintf(f, "E\t%d\t%d\t%s\t%s\t%s\t%s\t%s\t%s\n", ids[i], fmts, e->params ? "params" : KIND_NAME[e->kind], e->name,
                e->author, e->tags, e->desc, e->path);
    }
    for (int q = 0; q < nseen; q++) free(seen[q]);
    free(seen); free(ids);
    fclose(f);
    replace_if_changed(tmp, path);
}
static void write_index(void) {
    char path[1200], tmp[1300];
    mkdirs(plat_state_dir());   /* (the script makes it too; the index may come first) */
    dir_of(path, sizeof path, NULL); plat_mkdir(path);
    dir_of(path, sizeof path, "conv"); plat_mkdir(path);
    for (int i = 0; i < ix.np; i++) if (ix.p[i].n && (ix.p[i].name3[0] || ix.p[i].nameau[0])) write_plug(&ix.p[i]);
    dir_of(path, sizeof path, "plugins.txt");
    FILE *f = open_tmp(path, tmp, sizeof tmp);
    if (!f) return;
    fprintf(f, "LRPP 1\n");
    for (int i = 0; i < ix.np; i++) {
        const struct plug *p = &ix.p[i];
        if (!p->n || !(p->name3[0] || p->nameau[0])) continue;   /* no presets, or not installed */
        char au[32] = "-";
        if (p->au[0]) for (int c = 0; c < 12; c++) snprintf(au + 2 * c, 3, "%02x", (uint8_t)p->au[c]);
        fprintf(f, "P\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%s\t%s\n", p->key, p->name3[0] ? p->name3 : "-", p->nameau[0] ? p->nameau : "-",
                p->vendor[0] ? p->vendor : "-", p->cid[0] ? p->cid : "-", au, p->vst2, p->n, p->ver3[0] ? p->ver3 : "-", p->verau[0] ? p->verau : "-");
    }
    fclose(f);
    replace_if_changed(tmp, path);
}
static void free_ents(struct ent *e, int n) {
    for (int i = 0; i < n; i++) free_ent(&e[i]);
    free(e);
}
static void scan(void) {   /* read on this thread; the index is swapped under the lock (conversions read it) */
    double t0 = plat_now();
    struct prev pv = {calloc((size_t)ix.n + 1, sizeof(struct ent *)), ix.n};
    if (!pv.e) return;
    for (int i = 0; i < ix.n; i++) pv.e[i] = &ix.e[i];   /* (only this thread changes ix.e) */
    qsort(pv.e, (size_t)pv.n, sizeof *pv.e, ent_path_cmp);
    struct walk_arg a = {&pv, {0}, 2166136261u};
    for_roots(walk_root, &a);
    uint32_t sig = a.sig ^ nks_stamp();   /* (signature()'s: the NKS folders count by the database's stamp) */
    plat_nks_files(nks_file, &a);
    free(pv.e);
    plat_lock_take(ix.lk);
    read_live_plugins(); read_components();
    struct ent *old = ix.e; int nold = ix.n;
    ix.e = a.out.e; ix.n = a.out.n; ix.cap = a.out.cap;
    ix.sig = sig;
    group();
    write_index();
    free_ents(old, nold);
    int np = 0; for (int i = 0; i < ix.np; i++) np += ix.p[i].n > 0;
    plat_lock_give(ix.lk);
    lrh_log("presets: %d files of %d plug-ins indexed in %.0f ms", ix.n, np, (plat_now() - t0) * 1000);
}
/* ---- ratings: the stars and favourites the plug-ins' own browsers keep (read, never written) ----
 * Serum 2: <its presets folder>/System/presets.db, UserData.rating (1-5 stars) by the preset's hash
 * Arturia: /Library/Arturia/Presets/db.db3, Preset_Id.favorite (the heart) and .rating by the file's path
 * NKS: the favourites of Native Instruments' browsers (plat_nks_favourites)
 * Vital: Vital.favorites (a JSON object of paths)
 * Nexus: likes.csv in its user folder ("<expansion>/<preset>": the preset's file in the library's Presets folder)
 * The databases are read on copies (plat_sqlite_rows): a plug-in that has one open is never locked out. */
struct rate { char *path; int stars, fav; };
struct rates { struct rate *r; int n, cap; };
static uint32_t rate_sig = 1;   /* the sources' time stamps when last read (1: never) */
static void rate_add(struct rates *a, const char *path, int stars, int fav) {
    if (!path[0] || (stars <= 0 && !fav)) return;
    if (a->n == a->cap) { int cap = a->cap ? a->cap * 2 : 64; struct rate *g = realloc(a->r, (size_t)cap * sizeof *g); if (!g) return; a->r = g; a->cap = cap; }
    struct rate *r = &a->r[a->n];
    if (!(r->path = dupstr(path))) return;
    clean(r->path);
    r->stars = stars < 0 ? 0 : stars > 5 ? 5 : stars; r->fav = !!fav;
    a->n++;
}
static int rate_cmp(const void *a, const void *b) { return strcmp(((const struct rate *)a)->path, ((const struct rate *)b)->path); }
static void stamp(uint32_t *sig, const char *path) {
    int64_t mt = 0, size = 0;
    plat_file_info(path, &size, &mt, NULL);
    *sig = (*sig ^ (uint32_t)(mt ^ (mt >> 32)) ^ (uint32_t)size) * 16777619u;
}
static void stamp_db(uint32_t *sig, const char *db) { char w[1300]; stamp(sig, db); snprintf(w, sizeof w, "%s-wal", db); stamp(sig, w); }
static void serum_dirs(void (*fn)(const char *dir, void *arg), void *arg) {   /* each Xfer presets folder with a database */
    static const char *const roots[] = {"/Library/Audio/Presets/Xfer Records", "~/Library/Audio/Presets/Xfer Records"};
    for (int i = 0; i < 2; i++) {
        char p[1024]; expand(roots[i], p, sizeof p);
        plat_dir *d = plat_dir_open(p);
        const char *nm; int isd, isl;
        while (d && (nm = plat_dir_next(d, &isd, &isl))) {
            if (!isd || nm[0] == '.') continue;
            char q[2048], db[2100]; snprintf(q, sizeof q, "%s/%s", p, nm); snprintf(db, sizeof db, "%s/System/presets.db", q);
            if (!plat_file_info(db, NULL, NULL, NULL)) fn(q, arg);
        }
        plat_dir_close(d);
    }
}
static void arturia_db(char *dir, size_t nd, char *db, size_t ndb) { expand("/Library/Arturia/Presets", dir, nd); snprintf(db, ndb, "%s/db.db3", dir); }
static void nexus_user(char *out, size_t n) {   /* Nexus's user folder (likes.csv): its settings name it */
    char cfg[1024], users[900]; size_t len;
    snprintf(users, sizeof users, "%s", plat_home());
    char *slash = strrchr(users, '/'); if (slash) *slash = 0;
    snprintf(cfg, sizeof cfg, "%s/Shared/reFX/nexus/settings.json", users);
    out[0] = 0;
    char *t = (char *)read_file(cfg, 1 << 20, &len);
    if (t) { pp_json_str(t, len, "user_folder", out, n); free(t); }
    if (!out[0]) snprintf(out, n, "%s/Shared/reFX/nexus", users);
}
static void stamp_serum(const char *dir, void *arg) { char db[2100]; snprintf(db, sizeof db, "%s/System/presets.db", dir); stamp_db(arg, db); }
static uint32_t rate_signature(void) {
    uint32_t sig = 2166136261u;
    char a[1100], b[1200];
    serum_dirs(stamp_serum, &sig);
    arturia_db(a, sizeof a, b, sizeof b); stamp_db(&sig, b);
    snprintf(b, sizeof b, "%s/Library/Application Support/Native Instruments/Shared/favorites.db3", plat_home()); stamp_db(&sig, b);
    snprintf(b, sizeof b, "%s/Library/Application Support/Native Instruments/Komplete Kontrol/komplete.db3", plat_home()); stamp(&sig, b);
    snprintf(b, sizeof b, "%s/Library/Application Support/vital/Vital.favorites", plat_home()); stamp(&sig, b);
    nexus_user(a, sizeof a); snprintf(b, sizeof b, "%s/likes.csv", a); stamp(&sig, b);
    nexus_root(a, sizeof a); stamp(&sig, a);
    return sig == 1 ? 2 : sig;
}
struct serum_arg { struct rates *out; const char *dir; };
static void serum_line(char *line, void *arg) {   /* location, name, extension, stars */
    struct serum_arg *a = arg; char *f[4]; int n = 0;
    for (char *s = line; n < 4; ) { f[n++] = s; s = strchr(s, '\t'); if (!s) break; *s++ = 0; }
    if (n < 4) return;
    char path[3000], real[3000]; snprintf(path, sizeof path, "%s/Presets/%s/%s%s%s", a->dir, f[0], f[1], f[2][0] ? "." : "", f[2]);
    rate_add(a->out, path, atoi(f[3]), 0);
    plat_real_path(path, real, sizeof real);   /* a linked folder in it (Serum 1's presets, "S1 Presets"): the file is */
    if (strcmp(real, path)) rate_add(a->out, real, atoi(f[3]), 0);   /* indexed where it really is */
}
static void serum_rates(const char *dir, void *arg) {
    char db[2100]; snprintf(db, sizeof db, "%s/System/presets.db", dir);
    struct serum_arg a = {arg, dir};
    plat_sqlite_rows(db, NULL, "select l.location, p.name, ifnull(p.file_ext, ''), u.rating from Presets p join UserData u "
                               "on u.hash = p.hash join Locations l on l.location_id = p.location_id where u.rating > 0",
                     serum_line, &a);
}
struct arturia_arg { struct rates *out; const char *dir, *real; };
static void arturia_line(char *line, void *arg) {   /* path, stars, favourite: the path where the index has it */
    struct arturia_arg *a = arg; char *f[3]; int n = 0;
    for (char *s = line; n < 3; ) { f[n++] = s; s = strchr(s, '\t'); if (!s) break; *s++ = 0; }
    if (n < 3) return;
    size_t lr = strlen(a->real);
    char path[3000];
    if (!strncmp(f[0], a->real, lr) && f[0][lr] == '/') snprintf(path, sizeof path, "%s%s", a->dir, f[0] + lr);
    else snprintf(path, sizeof path, "%s", f[0]);
    rate_add(a->out, path, atoi(f[1]), atoi(f[2]) > 0);
}
static void nks_fav(const char *path, void *arg) { rate_add(arg, path, 0, 1); }
static void vital_rates(struct rates *out) {   /* {"<path>": 1, ...} */
    char p[1200]; size_t n;
    snprintf(p, sizeof p, "%s/Library/Application Support/vital/Vital.favorites", plat_home());
    char *t = (char *)read_file(p, 8 << 20, &n);
    if (!t) return;
    char key[2048];
    for (char *s = t; (s = strchr(s, '"')); ) {
        size_t k = 0; s++;
        for (; *s && *s != '"'; s++) {
            if (*s == '\\' && s[1]) { s++; if (*s == 'u') { s += 4; continue; } }   /* (\uXXXX: not in paths here) */
            if (k + 1 < sizeof key) key[k++] = *s;
        }
        key[k] = 0;
        if (*s) s++;
        while (*s == ' ' || *s == ':') s++;
        if (atoi(s) != 0 || !strncmp(s, "true", 4)) rate_add(out, key, 0, 1);
    }
    free(t);
}
static void nexus_rates(struct rates *out) {   /* likes.csv: "<folder>/<preset>"[,...] */
    char user[1024], lib[1024], p[1200]; size_t n;
    nexus_root(lib, sizeof lib);
    if (!lib[0]) return;
    nexus_user(user, sizeof user);
    snprintf(p, sizeof p, "%s/likes.csv", user);
    char *t = (char *)read_file(p, 4 << 20, &n);
    if (!t) return;
    for (char *l = strtok(t, "\r\n"); l; l = strtok(NULL, "\r\n")) {
        char *f[4];
        if (csv_split(l, f, 4) < 1 || !strchr(f[0], '/')) continue;
        char path[2400]; snprintf(path, sizeof path, "%s/%s.fxp", lib, f[0]);
        rate_add(out, path, 0, 1);
    }
    free(t);
}
static void write_rates(int force) {
    uint32_t sig = rate_signature();
    if (!force && sig == rate_sig) return;
    rate_sig = sig;
    struct rates r = {0};
    serum_dirs(serum_rates, &r);
    char dir[1100], db[1200], real[1200];
    arturia_db(dir, sizeof dir, db, sizeof db);
    plat_real_path(dir, real, sizeof real);
    struct arturia_arg aa = {&r, dir, real};
    plat_sqlite_rows(db, NULL, "select file_path, cast(round(rating) as int), favorite from Preset_Id where favorite > 0 or rating > 0",
                     arturia_line, &aa);
    plat_nks_favourites(nks_fav, &r);
    vital_rates(&r);
    nexus_rates(&r);
    if (r.n) qsort(r.r, (size_t)r.n, sizeof *r.r, rate_cmp);
    char path[1200], tmp[1300];
    dir_of(path, sizeof path, "ratings.txt");
    FILE *f = open_tmp(path, tmp, sizeof tmp);
    int nw = 0;
    if (f) fprintf(f, "LRPR 1\n");
    for (int i = 0; i < r.n; i++) {
        struct rate *x = &r.r[i];
        while (i + 1 < r.n && !strcmp(r.r[i + 1].path, x->path)) {   /* one line per preset: the most stars, any heart */
            i++; if (r.r[i].stars > x->stars) x->stars = r.r[i].stars; x->fav |= r.r[i].fav;
        }
        if (f) { fprintf(f, "R\t%d\t%d\t%s\n", x->stars, x->fav, x->path); nw++; }
    }
    for (int i = 0; i < r.n; i++) free(r.r[i].path);
    free(r.r);
    if (f) { fclose(f); replace_if_changed(tmp, path); }
    lrh_log("presets: %d rated or favourite presets", nw);
}
static void *scan_loop(void *arg) {
    (void)arg;
    plat_sleep_us(3000000);   /* Live and the helper start: the index can wait */
    skip_asking = 1;          /* first what can be read at once: other volumes, Documents, ... may wait for the user's */
    scan();                   /* answer to the system's question (the index is there meanwhile) */
    skip_asking = 0;
    scan();
    write_rates(1);
    double last = plat_now();
    while (!lrh_quit) {
        plat_sleep_us(250000);
        if (!ix.scan_now && plat_now() - last < PP_CHECK) continue;
        ix.scan_now = 0; last = plat_now();
        if (signature() != ix.sig) scan();
        write_rates(0);
    }
    return NULL;
}

/* ---- conversions ---- */
static void write_result(const char *seq, const char *ext, const char *text) {
    char path[1200], tmp[1300];
    dir_of(path, sizeof path, "conv");
    snprintf(path + strlen(path), sizeof path - strlen(path), "/%s.%s", seq, ext);
    FILE *f = open_tmp(path, tmp, sizeof tmp);
    if (!f) return;
    fputs(text, f);
    fclose(f);
    rename(tmp, path);
}
static int write_bytes(const char *path, const uint8_t *b, size_t n) {
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fwrite(b, 1, n, f) == n;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, path)) { remove(tmp); return -1; }
    return 0;
}
struct job { char seq[24], key[48], path[2048], route[12]; int au; };
/* the state chunk of a VST2 program, bank or NKS preset, and its VST2 id and version */
static int vst2_chunk(const struct ent *e, const uint8_t *b, size_t n, const uint8_t **c, size_t *nc, char magic[5], uint32_t *ver, struct pp_vst2 *v) {
    *ver = 0; magic[0] = 0;
    if (e->kind == PK_NKS) {
        struct pp_nks k;
        if (pp_nks_read(b, n, &k) || !k.chunk || !k.nchunk) return -1;
        *c = k.chunk; *nc = k.nchunk; snprintf(magic, 5, "%s", k.magic[0] ? k.magic : "????");
        return 0;
    }
    if (pp_vst2_read(b, n, v) || !v->chunk) return -1;
    *c = v->chunk; *nc = v->nchunk; memcpy(magic, v->magic, 4); magic[4] = 0;
    *ver = (uint32_t)(b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23]);
    return 0;
}
/* one preset file: what Live loads (written to out), what to expect, or the reason it cannot be made */
static int convert(const struct job *j, const struct plug *p, const struct ent *e, const char *out, char *expect, size_t nexp, char *err, size_t nerr) {
    size_t n; uint8_t *b = read_whole(e->path, &n);
    if (!b) { snprintf(err, nerr, "Cannot read the preset"); return -1; }
    struct pp_buf o = {0}, s1 = {0}, s2 = {0}, info = {0};
    const char *plugin = j->au ? p->nameau : p->name3;
    const char *fname = strrchr(e->path, '/') ? strrchr(e->path, '/') + 1 : e->path;
    const char *rt = j->route;
    int r = -1;
    pp_info_xml(&info, plugin, p->vendor, p->fx ? "Fx" : "Instrument");   /* (Live files the preset by it) */
    if ((j->au && (!(e->fmts & 2) || !p->au[0])) || (!j->au && (!(e->fmts & 1) || !p->cid[0]))) snprintf(err, nerr, "Not for this format");
    else if (!strcmp(rt, "file")) {
        if (e->kind != (j->au ? PK_AU : PK_VST3)) snprintf(err, nerr, "Not for this format");
        else r = pp_put(&o, b, n);
    } else if (!strcmp(rt, "params")) {   /* the values, for Live's parameters (presets.py sets them) */
        struct pp_vst2 v;
        if (pp_vst2_read(b, n, &v) || !v.params) snprintf(err, nerr, "Not a parameter program");
        else {
            size_t k = (size_t)snprintf(expect, nexp, "count\t%u\n", v.nparams);
            for (uint32_t i = 0; i < v.nparams && k < nexp; i++) k += (size_t)snprintf(expect + k, nexp - k, "param\t%u\t%.6f\n", i, (double)pp_vst2_param(&v, i));
            if (k >= nexp) snprintf(err, nerr, "Too many parameters");
            else r = 0;
        }
    } else if (!strcmp(rt, "chunk") || !strcmp(rt, "vst2bank") || !strcmp(rt, "juce") || !strcmp(rt, "vstdata")) {
        const uint8_t *c; size_t nc; char magic[5]; uint32_t ver; struct pp_vst2 v;
        if ((e->kind != PK_FXP && e->kind != PK_NKS) || vst2_chunk(e, b, n, &c, &nc, magic, &ver, &v)) snprintf(err, nerr, "No state in the preset");
        else if (j->au) {
            const char *keys[1] = {!strcmp(rt, "juce") ? "jucePluginState" : "vstdata"};
            pp_put(&s1, c, nc);
            r = strcmp(rt, "juce") && strcmp(rt, "vstdata") ? -1 : pp_aupreset(&o, p->au, e->name, keys, &s1, 1);
            if (r) snprintf(err, nerr, "Not for this format");
        } else if (!strcmp(rt, "chunk")) r = pp_vstpreset(&o, p->cid, c, nc, "", 0, (const char *)info.b);
        else if (!strcmp(rt, "vst2bank")) r = pp_vst2_bank_state(c, nc, magic, ver, &s1) || pp_vstpreset(&o, p->cid, s1.b, s1.n, "", 0, (const char *)info.b);
        else snprintf(err, nerr, "Not for this format");
    } else if (!strcmp(rt, "xj") && e->kind == PK_XJ) {
        const char *pv = j->au ? p->verau : p->ver3;
        if (!pv[0]) snprintf(err, nerr, "The plug-in's version is unknown");
        else if (pp_xj_states(b, n, pv, e->path, &s1, &s2, expect, nexp)) snprintf(err, nerr, "The preset could not be read");
        else if (pp_xj_check(s1.b, s1.n, "processor") || pp_xj_check(s2.b, s2.n, "controller")) snprintf(err, nerr, "The converted state failed its check");
        else if (j->au) {
            const char *keys[2] = {"Controller State", "Processor State"};
            struct pp_buf vals[2] = {s2, s1};
            r = pp_aupreset(&o, p->au, e->name, keys, vals, 2);
        } else r = pp_vstpreset(&o, p->cid, s1.b, s1.n, s2.b, s2.n, (const char *)info.b);
    } else if (!strcmp(rt, "vital") && e->kind == PK_VITAL) {
        size_t jn = n;
        while (jn && (b[jn - 1] == 0 || b[jn - 1] == '\n' || b[jn - 1] == '\r' || b[jn - 1] == ' ')) jn--;
        if (pp_vital_check(b, jn)) snprintf(err, nerr, "The preset could not be read");
        else if (j->au) {
            const char *keys[1] = {"jucePluginState"};
            pp_put(&s1, b, jn); pp_put(&s1, "", 1);
            r = pp_aupreset(&o, p->au, e->name, keys, &s1, 1);
        } else {
            pp_vital_expect((const char *)b, jn, expect, nexp);
            r = pp_vital_vst3(b, jn, FAMS[p->fam].fxid, p->ver3, &s1) || pp_vstpreset(&o, p->cid, s1.b, s1.n, "", 0, (const char *)info.b);
        }
    } else if (!strcmp(rt, "h2p") && e->kind == PK_H2P) {
        if (pp_h2p_state(fname, b, n, &s1) || pp_h2p_check(s1.b, s1.n)) snprintf(err, nerr, "The preset could not be read");
        else r = pp_vstpreset(&o, p->cid, s1.b, s1.n, s1.b, s1.n, (const char *)info.b);
    } else if (!strcmp(rt, "arturia") && e->kind == PK_ALAB) {
        if (pp_alab_check(b, n)) snprintf(err, nerr, "The preset could not be read");
        else r = pp_vstpreset(&o, p->cid, b, n, b, n, (const char *)info.b);
    } else if (!strcmp(rt, "juxml") && e->kind == PK_VPRESET) {
        char magic[5] = "????";   /* the VST2 id inside a VST2-compatible class id ("VST" + id + name) */
        if (!ci_cmp(p->cid, "565354", 6)) for (int c = 0; c < 4; c++) { unsigned v; sscanf(p->cid + 6 + 2 * c, "%2x", &v); magic[c] = (char)v; }
        if (pp_vpreset_blob(b, n, &s1)) snprintf(err, nerr, "The preset could not be read");
        else if (j->au) { const char *keys[1] = {"jucePluginState"}; r = pp_aupreset(&o, p->au, e->name, keys, &s1, 1); }
        else r = pp_vst2_bank_state(s1.b, s1.n, magic, 0, &s2) || pp_vstpreset(&o, p->cid, s2.b, s2.n, "", 0, (const char *)info.b);
    } else snprintf(err, nerr, "Not this preset's kind");
    if (!r && !j->au && strcmp(rt, "params")) {   /* the file as Live reads it */
        char cid[33]; const uint8_t *c, *t; size_t nc, nt;
        if (pp_vstpreset_read(o.b, o.n, cid, &c, &nc, &t, &nt) || ci_cmp(cid, p->cid, 32) || !nc) { r = -1; snprintf(err, nerr, "The preset file failed its check"); }
    }
    if (!r && strcmp(rt, "params") && write_bytes(out, o.b, o.n)) { r = -1; snprintf(err, nerr, "Cannot write the preset file"); }
    pp_free(&o); pp_free(&s1); pp_free(&s2); pp_free(&info); free(b);
    return r;
}
static void *conv_job(void *arg) {
    struct job *j = arg;
    char out[1400], expect[65536] = "", err[160] = "Not in the index";
    char *res = malloc(sizeof expect + 64);
    dir_of(out, sizeof out, "conv");
    snprintf(out + strlen(out), sizeof out - strlen(out), "/%s.%s", j->seq, j->au ? "aupreset" : "vstpreset");
    plat_lock_take(conv_lk);
    plat_lock_take(ix.lk);
    struct plug *p = NULL; struct ent *e = NULL;
    for (int i = 0; i < ix.np && !p; i++) if (!strcmp(ix.p[i].key, j->key)) p = &ix.p[i];
    for (int i = 0; p && i < p->n && !e; i++) if (!strcmp(p->e[i]->path, j->path)) e = p->e[i];
    int r = -1;
    if (p && e) r = convert(j, p, e, out, expect, sizeof expect, err, sizeof err);   /* (the index waits: one file) */
    plat_lock_give(ix.lk);
    plat_lock_give(conv_lk);
    if (r || !res) { ix.failed++; write_result(j->seq, "err", err); if (lrh_verbose) lrh_log("presets: %s: %s", j->path, err); }
    else {
        ix.converted++;
        size_t k = (size_t)snprintf(res, sizeof expect + 64, "ok\n");
        for (char *l = expect, *nl; *l && k < sizeof expect + 64; l = nl) {
            nl = strchr(l, '\n'); if (!nl) nl = l + strlen(l); else *nl++ = 0;
            k += (size_t)snprintf(res + k, sizeof expect + 64 - k, "%s%s\n", strncmp(l, "param\t", 6) && strncmp(l, "count\t", 6) ? "expect\t" : "", l);
        }
        write_result(j->seq, "ok", res);
    }
    free(res);
    free(j);
    return NULL;
}
int lrh_pp_request(const char *line) {
    if (!strncmp(line, "ppscan", 6)) { ix.scan_now = 1; return 1; }
    if (strncmp(line, "ppconv ", 7)) return 0;
    struct job *j = calloc(1, sizeof *j);
    if (!j) return 1;
    char fmt[8] = "";
    if (sscanf(line + 7, "%23[0-9]\t%47[^\t]\t%7[^\t]\t%11[^\t]\t%2047[^\n]", j->seq, j->key, fmt, j->route, j->path) != 5 ||
        (strcmp(fmt, "vst3") && strcmp(fmt, "au"))) {
        free(j);
        return 1;
    }
    j->au = !strcmp(fmt, "au");
    if (lrh_pp_sync) conv_job(j);
    else if (plat_thread(conv_job, j)) free(j);
    return 1;
}
int lrh_pp_sync;
void lrh_pp_scan(void) {
    if (!ix.lk) { ix.lk = plat_lock_new(); conv_lk = plat_lock_new(); }
    scan();
    write_rates(1);
}
void lrh_pp_status(long *plugins, long *presets, long *converted, long *failed) {
    long np = 0, ne = 0;
    if (ix.lk) {
        plat_lock_take(ix.lk);
        for (int i = 0; i < ix.np; i++) if (ix.p[i].n && (ix.p[i].name3[0] || ix.p[i].nameau[0])) { np++; ne += ix.p[i].n; }
        plat_lock_give(ix.lk);
    }
    *plugins = np; *presets = ne; *converted = ix.converted; *failed = ix.failed;
}
void lrh_pp_init(void) {
    ix.lk = plat_lock_new(); conv_lk = plat_lock_new();
    char d[1200];
    mkdirs(plat_state_dir());
    dir_of(d, sizeof d, NULL); plat_mkdir(d);
    dir_of(d, sizeof d, "conv"); plat_mkdir(d);
    plat_dir *dd = plat_dir_open(d);   /* conversions left from an earlier run */
    const char *nm; int isd, isl;
    while (dd && (nm = plat_dir_next(dd, &isd, &isl))) { char f[1400]; snprintf(f, sizeof f, "%s/%s", d, nm); if (!isd) remove(f); }
    plat_dir_close(dd);
    plat_thread(scan_loop, NULL);
}
