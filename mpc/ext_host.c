/* ext_host.c: Live Remote's extensions (extensions/lrx.h), included by lrmpc.c before the Clip view.
 *
 * Loading: the built-in MIDI Tools (extensions/miditools, linked in, through the same interface) and every
 * /data/liveremote/ext/<name>.so whose manifest is valid for LRX_ABI. Tools of every point are validated; the
 * Transform and Generate tabs offer theirs, Pad mode, Perform and Page tools are not offered yet (docs/extensions.md). An extension that crashed or hung lrmpc while
 * one of its functions ran is named in /data/liveremote/ext/disabled and not loaded again until that line goes.
 *
 * State: per extension, small blobs under /data/liveremote/extdata/<extension id>/ (global/<key>, and set-<set key>/
 * <key> for the open Set). The Set's key comes from the script (SK <key> <previous key>): a hash of its file, so the
 * state follows the Set without ever being written into it; on a first save or a Save As (previous key named) a Set
 * that has no state yet takes the previous key's.
 * The tools' parameter values are remembered (extdata/params.conf) and come back the next time a tool opens.
 *
 * The session (xs): one tool's use on one target, the apply flow of docs/design.md "Extensions":
 *   - xs_open_target picks the target (the open clip, a new Session clip, a new Arrangement clip); xs_pick_tool
 *     begins the session with the script (xs_begin, xs_in: the ids of the notes the result replaces) and runs the tool;
 *   - every change (a parameter, Re-roll, a button, another tool) runs it again; the result is shown at once in the
 *     piano roll and sent to Live (xs_put, at most every XS_GAP seconds, the newest always), so it is heard at once;
 *   - Apply (wheel press, the action row) keeps it: xs_commit names Live's one undo step "Transform: <tool>";
 *     Cancel (-, the action row, Undo) restores the clip: xs_cancel;
 *   - leaving otherwise (another view, another track or tab, Exit, Power off, a command that makes another undo step:
 *     the script holds it and says XS held) asks Apply / Discard on a sheet, or does what Settings > Leaving
 *     unapplied tools says. lrmpc ending without a word (SIGTERM) does that setting's Apply, else Discard; lrmpc gone
 *     silent, the script ends the session by the same rule. */
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include "../extensions/lrx.h"

#define XH_MAXEXT 16
#define XH_MAXTOOLS 128
#define XH_MAXP 64
#define XH_MAXIN 4096
#define XH_MAXOUT 8192
#ifndef XH_EXT_DIR
#define XH_EXT_DIR "/data/liveremote/ext"
#endif
#ifndef XH_DATA_DIR
#define XH_DATA_DIR "/data/liveremote/extdata"
#endif

struct xh_ext { const lrx_extension *m; void *dl; char file[96]; int builtin; };
struct xh_tool { const lrx_tool *t; int ext; double v[XH_MAXP]; };
static struct xh_ext xh_ext[XH_MAXEXT]; static int xh_next;
static struct xh_tool xh_tool[XH_MAXTOOLS]; static int xh_ntool;
static char xh_problem[8][120]; static int xh_nproblem;   /* extensions not loaded, and why (the tool lists show them) */
static volatile int xh_in_ext = -1;   /* the extension whose code runs now (the crash and hang guards name it) */
static char xh_set_key[24] = "", xh_set_prev[24] = "";

static void xh_problem_add(const char *file, const char *why) {
    if (xh_nproblem < 8) snprintf(xh_problem[xh_nproblem++], sizeof xh_problem[0], "%.60s: %s", file, why);
    fprintf(stderr, "extension %s: %s\n", file, why);
}
static const char *xh_dir(int data) {   /* the test host keeps everything in its own folder (LR_EXTDIR / LR_EXTDATA) */
    const char *e = getenv(data ? "LR_EXTDATA" : "LR_EXTDIR");
#ifdef LR_HOST
    return e;
#else
    return e && e[0] ? e : data ? XH_DATA_DIR : XH_EXT_DIR;
#endif
}

/* ---- the crash guard: a signal while an extension's code runs disables it for the next start ---- */
static void xh_disable_now(void) {   /* async-signal-safe: open / write / close only */
    int i = xh_in_ext; const char *d = xh_dir(0);
    if (i < 0 || i >= xh_next || xh_ext[i].builtin || !d) return;
    char p[160]; int n = 0;
    for (const char *s = d; *s && n < 120; s++) p[n++] = *s;
    for (const char *s = "/disabled"; *s; s++) p[n++] = *s;
    p[n] = 0;
    int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    const char *f = xh_ext[i].file; size_t l = 0; while (f[l]) l++;
    if (write(fd, f, l) < 0 || write(fd, "\n", 1) < 0) {}
    close(fd);
}
static void xh_hang_guard(void) { xh_disable_now(); }   /* the watchdog (lrmpc.c): a hang inside an extension */
static void xh_on_crash(int sig) {
    xh_disable_now();
    signal(sig, SIG_DFL);
    raise(sig);
}
static int xh_disabled(const char *file) {
    const char *d = xh_dir(0); if (!d) return 0;
    char p[200]; snprintf(p, sizeof p, "%s/disabled", d);
    FILE *f = fopen(p, "r"); if (!f) return 0;
    char ln[128]; int hit = 0;
    while (fgets(ln, sizeof ln, f)) { ln[strcspn(ln, "\r\n")] = 0; if (!strcmp(ln, file)) hit = 1; }
    fclose(f);
    return hit;
}

/* ---- host services (lrx_host) ---- */
static int xh_safe_name(const char *s) {   /* a file name part: letters, digits, . _ - */
    if (!s || !s[0] || strlen(s) > 64 || s[0] == '.') return 0;
    for (; *s; s++) if (!(isalnum((unsigned char)*s) || *s == '.' || *s == '_' || *s == '-')) return 0;
    return 1;
}
static int xh_state_path(int ext, int scope, const char *key, char *p, size_t n, int make) {
    const char *d = xh_dir(1);
    if (!d || ext < 0 || ext >= xh_next || !xh_safe_name(key)) return 0;
    if (scope == LRX_SET && !xh_set_key[0]) return 0;   /* no Set known yet */
    char dir[256];
    snprintf(dir, sizeof dir, "%s/%s", d, xh_ext[ext].m->id);
    if (make) { mkdir(d, 0755); mkdir(dir, 0755); }
    if (scope == LRX_SET) snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/set-%s", xh_set_key);
    else snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/global");
    if (make) mkdir(dir, 0755);
    snprintf(p, n, "%s/%s", dir, key);
    return 1;
}
static int32_t xh_state_read(void *h, int32_t scope, const char *key, void *buf, int32_t cap) {
    char p[400]; if (!xh_state_path((int)(intptr_t)h, scope, key, p, sizeof p, 0)) return 0;
    FILE *f = fopen(p, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0) n = 0;
    if (buf && cap > 0) { size_t r = fread(buf, 1, (size_t)(n < cap ? n : cap), f); (void)r; }
    fclose(f);
    return (int32_t)n;
}
static int32_t xh_state_write(void *h, int32_t scope, const char *key, const void *buf, int32_t n) {
    char p[400], tmp[410];
    if (n < 0 || n > 65536 || !xh_state_path((int)(intptr_t)h, scope, key, p, sizeof p, 1)) return -1;
    snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "wb"); if (!f) return -1;
    int ok = (n == 0 || fwrite(buf, 1, (size_t)n, f) == (size_t)n);
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, p) != 0) { unlink(tmp); return -1; }   /* whole or not at all */
    return 0;
}
static void xs_rerun(void);
static void xs_result(int32_t n);
static void xp_set_value(void *h, int32_t p, double v);   /* page.c: a page's host services */
static void xp_command(void *h, int32_t cmd);
static void xp_session_ended(void);
static void *xs_inst_of(int ti);   /* the open session's instance of tool ti, else NULL */
static void xh_set_params_load(struct xh_tool *t);
static void ui_offline_flash(void);   /* ui.c */
static void xh_changed(void *h) { (void)h; xs_rerun(); }
static void xh_log(void *h, const char *msg) { fprintf(stderr, "extension %s: %s\n", xh_ext[(int)(intptr_t)h].m->id, msg ? msg : ""); }
static void xh_message(void *h, const char *msg) { (void)h; if (msg) toast(msg); }
static lrx_host xh_hosts[XH_MAXEXT];   /* one per extension: h names it */

/* ---- the Set's key (SK <key> <previous key|->) ---- */
static void xh_copy_dir(const char *from, const char *to) {   /* the files of one folder (no subfolders) */
    DIR *d = opendir(from); if (!d) return;
    mkdir(to, 0755);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char a[512], b[512]; snprintf(a, sizeof a, "%s/%s", from, e->d_name); snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        FILE *fi = fopen(a, "rb"), *fo = fi ? fopen(b, "wb") : NULL;
        char buf[4096]; size_t r;
        while (fi && fo && (r = fread(buf, 1, sizeof buf, fi)) > 0) if (fwrite(buf, 1, r, fo) != r) break;
        if (fi) fclose(fi);
        if (fo) fclose(fo);
    }
    closedir(d);
}
static void xh_sk_line(const char *l) {   /* SK <key> <previous key|-> */
    char k[24] = "", p[24] = "";
    if (sscanf(l + 2, " %23s %23s", k, p) < 1 || !xh_safe_name(k)) return;
    if (!strcmp(k, xh_set_key)) return;
    snprintf(xh_set_key, sizeof xh_set_key, "%s", k);
    snprintf(xh_set_prev, sizeof xh_set_prev, "%s", xh_safe_name(p) ? p : "");
    const char *d = xh_dir(1);
    if (!d || !xh_set_prev[0]) return;
    for (int i = 0; i < xh_next; i++) {   /* the Set saved under a new file: its state comes along (copied, never lost) */
        char from[300], to[300]; struct stat st;
        snprintf(from, sizeof from, "%s/%s/set-%s", d, xh_ext[i].m->id, xh_set_prev);
        snprintf(to, sizeof to, "%s/%s/set-%s", d, xh_ext[i].m->id, xh_set_key);
        if (stat(from, &st) == 0 && stat(to, &st) != 0) xh_copy_dir(from, to);
    }
}

/* ---- validating and loading ---- */
static int xh_tool_ok(const lrx_tool *t, char *why, size_t n) {
    if (!t || t->size < offsetof(lrx_tool, pads)) { snprintf(why, n, "a tool's size is wrong"); return 0; }
    if (!t->id || !t->name || !t->id[0] || !t->name[0]) { snprintf(why, n, "a tool without id or name"); return 0; }
    if (t->point < LRX_TRANSFORM || t->point > LRX_PAGE) { snprintf(why, n, "%s: unknown point %d", t->id, t->point); return 0; }
    if ((t->point == LRX_TRANSFORM || t->point == LRX_GENERATE) && !t->run) { snprintf(why, n, "%s: no run()", t->id); return 0; }
    /* the points whose host is not built yet are checked now as they will be used (docs/extensions.md): an extension
     * that loads today loads the same way when they are offered; until then their tools are listed nowhere */
    if (t->point == LRX_PADS && (!t->pads || t->pads->size < sizeof(lrx_pad_ops) || !t->pads->pad || !t->pads->colors)) {
        snprintf(why, n, "%s: a pad mode needs pad() and colors()", t->id); return 0;
    }
    if (t->point == LRX_PERFORM && (!t->perform || t->perform->size < sizeof(lrx_perform_ops) || (!t->perform->midi_in && !t->perform->clock))) {
        snprintf(why, n, "%s: a perform tool needs midi_in() or clock()", t->id); return 0;
    }
    int has_page = t->size >= offsetof(lrx_tool, page) + sizeof t->page && t->page &&
                   t->page->size >= offsetof(lrx_page_ops, wheel) && t->page->draw;
    if ((t->point == LRX_PAGE || (t->flags & LRX_T_OWN_PAGE)) && !has_page) {
        snprintf(why, n, "%s: a page needs draw()", t->id); return 0;
    }
    if (t->nparams < 0 || t->nparams > XH_MAXP || (t->nparams && !t->params)) { snprintf(why, n, "%s: bad parameter list", t->id); return 0; }
    for (int i = 0; i < t->nparams; i++) {
        const lrx_param *p = &t->params[i];
        if (!p->id || !p->name) { snprintf(why, n, "%s: parameter %d unnamed", t->id, i); return 0; }
        if (p->kind < LRX_RANGE || p->kind > LRX_BUTTON) { snprintf(why, n, "%s.%s: unknown kind", t->id, p->id); return 0; }
        if (p->kind == LRX_LIST && (!p->items || p->nitems < 1)) { snprintf(why, n, "%s.%s: a list without items", t->id, p->id); return 0; }
        if (p->kind == LRX_RANGE && !(p->max > p->min)) { snprintf(why, n, "%s.%s: empty range", t->id, p->id); return 0; }
        for (int k = 0; k < i; k++) if (!strcmp(t->params[k].id, p->id)) { snprintf(why, n, "%s.%s: id twice", t->id, p->id); return 0; }
    }
    return 1;
}
static double xh_pmin(const lrx_param *p) { return p->kind == LRX_RANGE ? p->min : 0; }
static double xh_pmax(const lrx_param *p) { return p->kind == LRX_RANGE ? p->max : p->kind == LRX_LIST ? p->nitems - 1 : 1; }
static double xh_pclamp(const lrx_param *p, double v) {
    if (!isfinite(v)) v = p->def;
    double lo = xh_pmin(p), hi = xh_pmax(p);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    if (p->kind != LRX_RANGE) v = floor(v + 0.5);
    else if (p->step > 0) v = lo + floor((v - lo) / p->step + 0.5) * p->step;
    return v > hi ? hi : v;
}
static void xh_params_load(void);
static int xh_register(const lrx_extension *m, void *dl, const char *file, int builtin) {
    char why[120] = "";
    if (!m) snprintf(why, sizeof why, "no manifest");
    else if (m->abi != LRX_ABI) snprintf(why, sizeof why, "built for interface %u, this Live Remote has %d", m->abi, LRX_ABI);
    else if (m->size < offsetof(lrx_extension, unload)) snprintf(why, sizeof why, "manifest too small");
    else if (!xh_safe_name(m->id) || !m->name) snprintf(why, sizeof why, "no valid id or name");
    else if (m->ntools < 0 || m->ntools > 64 || (m->ntools && !m->tools)) snprintf(why, sizeof why, "bad tool list");
    for (int i = 0; !why[0] && i < xh_next; i++) if (!strcmp(xh_ext[i].m->id, m->id)) snprintf(why, sizeof why, "%s is loaded already", m->id);
    for (int i = 0; !why[0] && i < m->ntools; i++) xh_tool_ok(&m->tools[i], why, sizeof why);
    if (!why[0] && (xh_next >= XH_MAXEXT || xh_ntool + m->ntools > XH_MAXTOOLS)) snprintf(why, sizeof why, "too many extensions");
    if (why[0]) { xh_problem_add(file, why); return 0; }
    int e = xh_next++;
    xh_ext[e].m = m; xh_ext[e].dl = dl; xh_ext[e].builtin = builtin;
    snprintf(xh_ext[e].file, sizeof xh_ext[e].file, "%s", file);
    for (int i = 0; i < m->ntools; i++) {
        struct xh_tool *t = &xh_tool[xh_ntool++];
        t->t = &m->tools[i]; t->ext = e;
        for (int k = 0; k < t->t->nparams; k++) t->v[k] = xh_pclamp(&t->t->params[k], t->t->params[k].def);
    }
    fprintf(stderr, "extension %s %s: %d tools\n", m->id, m->version ? m->version : "", m->ntools);
    return 1;
}
static void xh_host_init(int e) {
    lrx_host *h = &xh_hosts[e];
    h->size = sizeof *h; h->abi = LRX_ABI; h->h = (void *)(intptr_t)e;
    h->state_read = xh_state_read; h->state_write = xh_state_write; h->changed = xh_changed; h->log = xh_log; h->message = xh_message;
    h->set_value = xp_set_value; h->command = xp_command;
}
const lrx_extension *lrx_builtin_miditools(const lrx_host *host);   /* extensions/miditools */
static int xh_cmp_file(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
static void xh_load_all(void) {
    signal(SIGSEGV, xh_on_crash); signal(SIGBUS, xh_on_crash); signal(SIGFPE, xh_on_crash); signal(SIGILL, xh_on_crash);
    xh_host_init(xh_next);
    xh_register(lrx_builtin_miditools(&xh_hosts[xh_next]), NULL, "MIDI Tools", 1);
    const char *dir = xh_dir(0);
    DIR *d = dir ? opendir(dir) : NULL;
    static char files[32][96]; int nf = 0;
    struct dirent *ent;
    while (d && (ent = readdir(d)) && nf < 32) {
        size_t l = strlen(ent->d_name);
        if (l > 3 && l < 90 && !strcmp(ent->d_name + l - 3, ".so")) snprintf(files[nf++], 96, "%s", ent->d_name);
    }
    if (d) closedir(d);
    qsort(files, (size_t)nf, sizeof files[0], xh_cmp_file);   /* a stable order: by file name */
    for (int i = 0; i < nf; i++) {
        if (xh_disabled(files[i])) { xh_problem_add(files[i], "disabled: it stopped Live Remote (ext/disabled)"); continue; }
        if (xh_next >= XH_MAXEXT) { xh_problem_add(files[i], "too many extensions"); break; }
        char p[300]; snprintf(p, sizeof p, "%s/%s", dir, files[i]);
        void *dl = dlopen(p, RTLD_NOW | RTLD_LOCAL);
        if (!dl) { const char *er = dlerror(); xh_problem_add(files[i], er ? er : "cannot be loaded"); continue; }
        lrx_entry_fn fn = (lrx_entry_fn)dlsym(dl, LRX_ENTRY_NAME);
        if (!fn) { xh_problem_add(files[i], "no " LRX_ENTRY_NAME); dlclose(dl); continue; }
        int e = xh_next;
        xh_host_init(e);
        snprintf(xh_ext[e].file, sizeof xh_ext[e].file, "%s", files[i]); xh_ext[e].builtin = 0;
        xh_in_ext = e;
        const lrx_extension *m = fn(&xh_hosts[e]);
        xh_in_ext = -1;
        if (!xh_register(m, dl, files[i], 0)) dlclose(dl);
    }
    xh_params_load();
}
static void xh_unload_all(void) {
    for (int i = 0; i < xh_next; i++) if (xh_ext[i].m->unload) { xh_in_ext = i; xh_ext[i].m->unload(); xh_in_ext = -1; }
}

/* ---- the tools' remembered values: extdata/params.conf, "<extension id>/<tool id>/<parameter id> <value>", and the
 * tool used last for each point, "last.<point>/<extension id>/<tool id> 1" (the lists open on it) ---- */
static int xh_last[LRX_PAGE + 1] = {-1, -1, -1, -1, -1, -1};
static void xh_params_load(void) {
    const char *d = xh_dir(1); if (!d) return;
    char p[300]; snprintf(p, sizeof p, "%s/params.conf", d);
    FILE *f = fopen(p, "r"); if (!f) return;
    char k[200]; double v;
    while (fscanf(f, "%199s %lf", k, &v) == 2) {
        int pt = -1, off = 0;
        if (sscanf(k, "last.%d/%n", &pt, &off) == 1 && off > 0 && pt >= 0 && pt <= LRX_PAGE) {
            for (int t = 0; t < xh_ntool; t++) {
                char id[200]; snprintf(id, sizeof id, "%s/%s", xh_ext[xh_tool[t].ext].m->id, xh_tool[t].t->id);
                if (!strcmp(k + off, id) && xh_tool[t].t->point == pt) xh_last[pt] = t;
            }
            continue;
        }
        for (int t = 0; t < xh_ntool; t++) {
            const char *eid = xh_ext[xh_tool[t].ext].m->id; size_t el = strlen(eid), tl = strlen(xh_tool[t].t->id);
            if (strncmp(k, eid, el) || k[el] != '/' || strncmp(k + el + 1, xh_tool[t].t->id, tl) || k[el + 1 + tl] != '/') continue;
            for (int i = 0; i < xh_tool[t].t->nparams; i++)
                if (!strcmp(k + el + tl + 2, xh_tool[t].t->params[i].id)) xh_tool[t].v[i] = xh_pclamp(&xh_tool[t].t->params[i], v);
        }
    }
    fclose(f);
}
static void xh_params_save(void) {
    const char *d = xh_dir(1); if (!d) return;
    mkdir(d, 0755);
    char p[300], tmp[310]; snprintf(p, sizeof p, "%s/params.conf", d); snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "w"); if (!f) return;
    for (int pt = 0; pt <= LRX_PAGE; pt++)
        if (xh_last[pt] >= 0 && xh_last[pt] < xh_ntool)
            fprintf(f, "last.%d/%s/%s 1\n", pt, xh_ext[xh_tool[xh_last[pt]].ext].m->id, xh_tool[xh_last[pt]].t->id);
    for (int t = 0; t < xh_ntool; t++)
        for (int i = 0; i < xh_tool[t].t->nparams; i++)
            if (xh_tool[t].t->params[i].kind != LRX_BUTTON && !(xh_tool[t].t->params[i].flags & LRX_P_PER_SET))
                fprintf(f, "%s/%s/%s %.6g\n", xh_ext[xh_tool[t].ext].m->id, xh_tool[t].t->id, xh_tool[t].t->params[i].id, xh_tool[t].v[i]);
    if (fclose(f) == 0) rename(tmp, p); else unlink(tmp);
}

/* ---- values as text ---- */
static void xh_note_value(double beats, char *b, size_t n) {   /* a length in beats as a note value: 1/16, 1/8T, 3/16, 2 bars */
    static const struct { double v; const char *s; } nv[] = {
        {16, "4 bars"}, {8, "2 bars"}, {4, "1 bar"}, {3, "3/4"}, {2, "1/2"}, {1.5, "3/8"}, {4.0 / 3, "1/2T"}, {1, "1/4"},
        {0.75, "3/16"}, {2.0 / 3, "1/4T"}, {0.5, "1/8"}, {0.375, "3/32"}, {1.0 / 3, "1/8T"}, {0.25, "1/16"},
        {1.0 / 6, "1/16T"}, {0.125, "1/32"}, {1.0 / 12, "1/32T"}, {0.0625, "1/64"}};
    for (size_t i = 0; i < sizeof nv / sizeof nv[0]; i++) if (fabs(beats - nv[i].v) < 1e-4) { snprintf(b, n, "%s", nv[i].s); return; }
    snprintf(b, n, "%.3g beats", beats);
}
static void xh_format(int ti, int p, double v, char *b, size_t n) {
    const struct xh_tool *t = &xh_tool[ti]; const lrx_param *pp = &t->t->params[p];
    if (t->t->format) {
        xh_in_ext = t->ext;
        int32_t r = t->t->format(xs_inst_of(ti), p, v, b, (int32_t)n);
        xh_in_ext = -1;
        if (r > 0) { b[n - 1] = 0; return; }
    }
    if (pp->kind == LRX_BUTTON) { snprintf(b, n, "Press"); return; }
    if (pp->kind == LRX_TOGGLE) { snprintf(b, n, "%s", v >= 0.5 ? "On" : "Off"); return; }
    if (pp->kind == LRX_LIST) { int i = bnd((int)lround(v), 0, pp->nitems - 1); snprintf(b, n, "%s", pp->items[i] ? pp->items[i] : "-"); return; }
    if (pp->flags & LRX_P_NOTE) { pr_note_name(bnd((int)lround(v), 0, 127), b, n); return; }
    if (pp->flags & LRX_P_BEATS) { xh_note_value(v, b, n); return; }
    const char *u = pp->unit ? pp->unit : "";
    int whole = pp->step >= 1 && fabs(pp->step - floor(pp->step)) < 1e-9;
    double span = pp->max - pp->min;
    if (whole) snprintf(b, n, "%s%d%s%s", (pp->flags & LRX_P_BIPOLAR) && v > 0 ? "+" : "", (int)lround(v), u[0] && strcmp(u, "%") ? " " : "", u);
    else snprintf(b, n, span >= 20 ? "%s%.0f%s%s" : span >= 2 ? "%s%.1f%s%s" : "%s%.2f%s%s", (pp->flags & LRX_P_BIPOLAR) && v > 0 ? "+" : "",
                  v, u[0] && strcmp(u, "%") ? " " : "", u);
}
static double xh_norm(int ti, int p, double v) {   /* 0..1 for the dial */
    const lrx_param *pp = &xh_tool[ti].t->params[p];
    double lo = xh_pmin(pp), hi = xh_pmax(pp);
    if (hi <= lo) return 0;
    if ((pp->flags & LRX_P_EXP) && lo > 0) return log(v / lo) / log(hi / lo);
    return (v - lo) / (hi - lo);
}

/* ---- the session ---- */
#define XS_GAP 0.10      /* at most one result to Live this often while values change (the newest always goes) */
#define XS_RESEND 0.8    /* a result, the begin or the end without an answer: sent again */
#define XS_GIVEUP 4.0    /* an end the script does not answer (nor says "ending"): the session is closed here anyway */
enum { XSL_ASK, XSL_APPLY, XSL_DISCARD };
static int xs_leave_policy = XSL_ASK;   /* Settings > Leaving unapplied tools (settings.conf tool_leave) */
static struct {
    int open;               /* a target is chosen (the Transform / Generate tab is on it) */
    int point;              /* LRX_TRANSFORM / LRX_GENERATE */
    int target;             /* lrx_target */
    int track, track_id;    /* the target's track */
    double start;           /* clip: its start (Session: -(scene + 1)); new range: where; new slot: the scene */
    double length;          /* a new clip's length */
    int tool;               /* the chosen tool (xh_tool index), -1: the list */
    void *inst;
    int begun;              /* xs_begin sent */
    int sid;
    lrx_note in[XH_MAXIN]; int in_id[XH_MAXIN]; int nin;
    lrx_note out[XH_MAXOUT]; int nout, failed;
    double range_start, range_end, clip_length, loop_start, loop_end; int looping;
    uint32_t seed;
    int seq, sent_seq, acked_seq; double sent_t, change_t;   /* seq: the newest result computed */
    double begin_t;
    int wrote;              /* a result went to Live: it changed */
    int ending;             /* 1 apply, 2 discard, 3 Keep + Next sent: waiting for XS done / next */
    int next_clip;          /* Keep + Next: the clip alone (else its time on every track) */
    int next_wait;          /* Keep + Next: the tool goes on on the duplicate once its notes are here (pr) */
    double next_t;
    double end_t, end_first_t;
    char name[96];
    int created_shown;      /* a new clip: the piano roll opened on it */
    char why[96];           /* the tool refused (run returned -1): its status */
} xs = {.tool = -1};
static int xs_sid_next;

static void *xs_inst_of(int ti) { return xs.open && xs.tool == ti ? xs.inst : NULL; }
static int xs_dirty_live(void) { return xs.open && (xs.wrote || xs.sent_seq > 0) && !xs.ending; }   /* Live has a result */
static const struct xh_tool *xs_t(void) { return xs.tool >= 0 && xs.tool < xh_ntool ? &xh_tool[xs.tool] : NULL; }
static void xs_name_now(void) {
    const struct xh_tool *t = xs_t();
    char sub[64] = "";
    if (t && t->t->title) { xh_in_ext = t->ext; int r = t->t->title(xs.inst, t->v, sub, sizeof sub); xh_in_ext = -1; if (r <= 0) sub[0] = 0; sub[sizeof sub - 1] = 0; }
    snprintf(xs.name, sizeof xs.name, "%s: %s", xs.point == LRX_GENERATE ? "Generate" : "Transform", sub[0] ? sub : t ? t->t->name : "Tool");
}
static void xs_tool_close(void) {
    const struct xh_tool *t = xs_t();
    if (t && xs.inst && t->t->destroy) { xh_in_ext = t->ext; t->t->destroy(xs.inst); xh_in_ext = -1; }
    xs.inst = NULL;
}
static void xs_reset(void) { xs_tool_close(); memset(&xs, 0, sizeof xs); xs.tool = -1; }
static void xs_changed(void);   /* cliptool.c: what the tab shows changed */

/* the notes of the open clip the tool works on: Transform the selected ones (else all), Generate those in the range */
static int xs_collect_input(void) {
    xs.nin = 0;
    if (xs.target != LRX_CLIP) return 1;
    int nsel = pr_nsel();
    for (int i = 0; i < pr.n && xs.nin < XH_MAXIN; i++) {
        const struct pr_note *n = &pr.nt[i];
        if (n->id < 0) return 0;   /* an edit still on its way to Live: its id is not known yet */
        int take = xs.point == LRX_TRANSFORM ? (!nsel || n->sel) : n->start >= xs.range_start - 1e-6 && n->start < xs.range_end - 1e-6;
        if (!take) continue;
        lrx_note *o = &xs.in[xs.nin];
        o->start = n->start; o->dur = n->dur; o->pitch = n->pitch; o->vel = n->vel; o->mute = n->mute;
        o->prob = n->props ? n->prob : 1; o->vel_dev = n->props ? n->vdev : 0; o->rel_vel = n->props ? n->rvel : 64;
        o->src = xs.nin;
        xs.in_id[xs.nin++] = n->id;
    }
    return 1;
}
static void xs_ranges(void) {
    if (xs.target == LRX_CLIP) {
        xs.clip_length = pr.length; xs.looping = pr.looping;
        xs.loop_start = pr.looping ? pr.loop_start : pr.start_marker;
        xs.loop_end = pr.looping ? pr.loop_end : pr.start_marker + pr.length;
    } else {
        xs.clip_length = xs.length; xs.looping = 1; xs.loop_start = 0; xs.loop_end = xs.length;
    }
    xs.range_start = xs.loop_start; xs.range_end = xs.loop_end;
    if (xs.point == LRX_TRANSFORM && xs.target == LRX_CLIP && pr_nsel()) {   /* the selected notes' span */
        double a = 1e9, b = -1e9;
        for (int i = 0; i < pr.n; i++) if (pr.nt[i].sel) { if (pr.nt[i].start < a) a = pr.nt[i].start; if (pr.nt[i].start + pr.nt[i].dur > b) b = pr.nt[i].start + pr.nt[i].dur; }
        if (b > a) { xs.range_start = a; xs.range_end = b; }
    }
}
static int xs_is_drum(void) { return xs.track == tp.sel && pd.have; }
/* run the tool on the input; the result is xs.out (and drawn at once) */
static void xs_context(lrx_context *cp);
static void xs_run(void) {
    const struct xh_tool *t = xs_t();
    if (!t || xs.next_wait) return;   /* (Keep + Next: the duplicate's notes first) */
    lrx_context c; xs_context(&c);
    lrx_note in[XH_MAXIN]; memcpy(in, xs.in, sizeof in[0] * (size_t)xs.nin);   /* the tool gets a copy: the input stays */
    xh_in_ext = t->ext; lr_stage = "extension";
    int32_t n = t->t->run(xs.inst, &c, in, xs.nin, xs.out, XH_MAXOUT);
    xh_in_ext = -1;
    xs_result(n);
}
static void xs_context(lrx_context *cp) {   /* what the tool is told: the clip, the Set, the track, the run */
    const struct xh_tool *t = xs_t();
    lrx_context c; memset(&c, 0, sizeof c);
    c.size = sizeof c; c.point = xs.point; c.target = xs.target;
    c.clip_length = xs.clip_length; c.loop_start = xs.loop_start; c.loop_end = xs.loop_end; c.looping = xs.looping;
    c.range_start = xs.range_start; c.range_end = xs.range_end;
    double g = pr_grid(); c.grid = g < 0.125 ? 0.125 : g > 1 ? 1 : g;
    c.tempo = tp.tempo; c.sig_num = tp.num; c.sig_den = tp.den;
    c.root = pr_root; c.nscale = pr_niv; for (int i = 0; i < pr_niv && i < 12; i++) c.scale[i] = pr_iv[i];
    c.scale_name = pr_scale_name; c.scale_mode = pr_key;
    if (xs.track >= 0 && xs.track < song.nt) { c.track_name = song.t[xs.track].name; c.track_color = song.t[xs.track].color; }
    else c.track_name = "";
    c.is_drum = xs_is_drum(); c.track_index = xs.track;
    c.seed = xs.seed; c.values = t ? t->v : NULL; c.nvalues = t ? t->t->nparams : 0;
    *cp = c;
}
static void xs_result(int32_t n) {   /* run()'s answer: checked, kept, drawn */
    const struct xh_tool *t = xs_t();
    if (n < 0 && !xs.wrote && !xs.sent_seq) {   /* nothing made yet (a page has not chosen): nothing goes to Live */
        xs.failed = 1; xs.nout = 0; xs.why[0] = 0;
        xs_name_now(); xs_changed();
        return;
    }
    xs.failed = n < 0;
    xs.why[0] = 0;
    if (n < 0) {
        n = 0;
        if (t->t->status) { xh_in_ext = t->ext; t->t->status(xs.inst, t->v, xs.why, sizeof xs.why); xh_in_ext = -1; xs.why[sizeof xs.why - 1] = 0; }
        if (!xs.why[0]) snprintf(xs.why, sizeof xs.why, "Nothing to do here");
        memcpy(xs.out, xs.in, sizeof xs.in[0] * (size_t)xs.nin); n = xs.nin;   /* refused: the clip stays as it is */
    }
    if (n > XH_MAXOUT) n = XH_MAXOUT;
    int k = 0;   /* what Live takes: whole notes, in range */
    for (int i = 0; i < n; i++) {
        lrx_note o = xs.out[i];
        if (!isfinite(o.start) || !isfinite(o.dur) || o.dur <= 0 || o.pitch < 0 || o.pitch > 127) continue;
        if (o.start < -1e5 || o.start > 1e5) continue;
        if (o.dur < 1.0 / 256) o.dur = 1.0 / 256;
        o.vel = o.vel < 1 ? 1 : o.vel > 127 ? 127 : o.vel;
        o.prob = isfinite(o.prob) ? (o.prob < 0 ? 0 : o.prob > 1 ? 1 : o.prob) : 1;
        o.vel_dev = isfinite(o.vel_dev) ? (o.vel_dev < -127 ? -127 : o.vel_dev > 127 ? 127 : o.vel_dev) : 0;
        o.rel_vel = isfinite(o.rel_vel) ? (o.rel_vel < 0 ? 0 : o.rel_vel > 127 ? 127 : o.rel_vel) : 64;
        xs.out[k++] = o;
    }
    xs.nout = k;
    xs.seq++; xs.change_t = now_s();
    xs_name_now();
    xs_changed();
}
static void xs_rerun(void) { if (xs.open && xs.tool >= 0 && !xs.ending) xs_run(); }

/* ---- to the script ---- */
static void xs_send_begin(void) {
    static const char *const pol[3] = {"ask", "apply", "discard"};
    const char *p = pol[bnd(xs_leave_policy, 0, 2)];
    if (xs.target == LRX_CLIP) live_cmd("xs_begin %d %d clip %.4f 0 %s", xs.sid, xs.track, xs.start, p);
    else if (xs.target == LRX_NEW_SLOT) live_cmd("xs_begin %d %d slot %d %.4f %s", xs.sid, xs.track, (int)xs.start, xs.length, p);
    else live_cmd("xs_begin %d %d range %.4f %.4f %s", xs.sid, xs.track, xs.start, xs.length, p);
    /* the ids the result replaces, in parts that fit a packet */
    int per = 150, parts = xs.nin ? (xs.nin + per - 1) / per : 1;
    for (int k = 0; k < parts; k++) {
        char b[1300]; int len = 0;
        for (int i = k * per; i < xs.nin && i < (k + 1) * per; i++) len += snprintf(b + len, sizeof b - (size_t)len, " %d", xs.in_id[i]);
        live_cmd("xs_in %d %d %d%s", xs.sid, k, parts, len ? b : " -");
    }
}
static int xs_note_text(const lrx_note *o, char *b, size_t n) {
    return snprintf(b, n, " %d:%.4f:%.4f:%d:%d:%.3f:%.1f:%.1f", o->pitch, o->start, o->dur, o->vel, o->mute ? 1 : 0, o->prob, o->vel_dev, o->rel_vel);
}
static void xs_send_result(void) {
    /* parts of at most ~1100 bytes of notes: count them first, then send */
    char nb[80]; int parts = 1, len = 0;
    for (int i = 0; i < xs.nout; i++) { int l = xs_note_text(&xs.out[i], nb, sizeof nb); if (len + l > 1100) { parts++; len = 0; } len += l; }
    char b[1200]; int k = 0; len = 0; b[0] = 0;
    for (int i = 0; i < xs.nout; i++) {
        int l = xs_note_text(&xs.out[i], nb, sizeof nb);
        if (len + l > 1100) { live_cmd("xs_put %d %d %d %d%s", xs.sid, xs.seq, k++, parts, b); len = 0; b[0] = 0; }
        memcpy(b + len, nb, (size_t)l + 1); len += l;
    }
    live_cmd("xs_put %d %d %d %d%s", xs.sid, xs.seq, k, parts, len ? b : " -");
    xs.sent_seq = xs.seq; xs.sent_t = now_s();
}

/* ---- opening: the target, then a tool ---- */
static void xs_take_base(void);   /* cliptool.c: the notes the result leaves alone, for the piano roll */
static int xs_open_clip(int point) {   /* the clip open in the piano roll */
    if (!pr.open || !pr.loaded) { ui_flash("No MIDI clip open"); return 0; }
    if (pr_pending() || pr_nexp) pr_commit();
    xs_reset();
    xs.open = 1; xs.point = point; xs.target = LRX_CLIP; xs.track = pr.track; xs.track_id = pr.track_id; xs.start = pr.clip_start;
    return 1;
}
static int xs_open_new(int point, int target, int track, double start, double length) {   /* a clip made at the first result */
    if (track < 0 || track >= song.nt || length <= 0) return 0;
    xs_reset();
    xs.open = 1; xs.point = point; xs.target = target; xs.track = track; xs.track_id = song.t[track].id;
    xs.start = start; xs.length = length;
    return 1;
}
static void xs_begin_now(void) {   /* the first tool chosen: the session starts with the script */
    if (xs.begun) return;
#ifdef LR_HOST
    xs.sid = 1000 + ++xs_sid_next;   /* the test host: known numbers */
#else
    xs.sid = (int)(((uint32_t)session * 7919u + (uint32_t)++xs_sid_next) & 0x3FFFFFFF);
#endif
    xs.begun = 1; xs.begin_t = now_s();
    xs_send_begin();
}
static void xs_pick_tool(int ti) {
    if (!xs.open || ti < 0 || ti >= xh_ntool || xh_tool[ti].t->point != xs.point || xs.ending) return;
    if (song_stale()) { ui_offline_flash(); return; }
    if (xs.tool == ti) return;
    if (!xs.begun) {
        xs_ranges();
        if (!xs_collect_input()) { ui_flash("Wait: edits on their way to Live"); return; }
        xs_take_base();
        const lrx_tool *tt = xh_tool[ti].t;
        if (xs.point == LRX_TRANSFORM && !xs.nin && (tt->flags & LRX_T_NEEDS_NOTES)) { ui_flash("No notes in the clip"); return; }
    }
    xs_tool_close();
    xs.tool = ti;
    xh_last[xs.point] = ti;
    xh_set_params_load(&xh_tool[ti]);   /* the values that belong to this Set */
    const struct xh_tool *t = &xh_tool[ti];
    if (t->t->create) { xh_in_ext = t->ext; xs.inst = t->t->create(&xh_hosts[t->ext], t->t); xh_in_ext = -1; }
#ifdef LR_HOST
    if (!xs.seed) xs.seed = 12345;
#else
    if (!xs.seed) xs.seed = (uint32_t)rand() * 2654435761u + 1;
#endif
    xs_begin_now();
    xs_run();
}
/* parameters kept per Set (LRX_P_PER_SET): in the extension's Set state, "param.<tool id>.<parameter id>" */
static void xh_param_key(const struct xh_tool *t, int p, char *b, size_t n) { snprintf(b, n, "param.%s.%s", t->t->id, t->t->params[p].id); }
static void xh_set_params_load(struct xh_tool *t) {
    for (int p = 0; p < t->t->nparams; p++) {
        if (!(t->t->params[p].flags & LRX_P_PER_SET)) continue;
        char k[160]; xh_param_key(t, p, k, sizeof k);
        double v; char kk[200]; snprintf(kk, sizeof kk, "%s", k);
        for (char *c = kk; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '.' || *c == '_' || *c == '-')) *c = '_';
        t->v[p] = xh_state_read((void *)(intptr_t)t->ext, LRX_SET, kk, &v, sizeof v) == (int32_t)sizeof v ? xh_pclamp(&t->t->params[p], v)
                                                                                                  : xh_pclamp(&t->t->params[p], t->t->params[p].def);
    }
}
static void xh_set_param_save(const struct xh_tool *t, int p) {
    char kk[200]; xh_param_key(t, p, kk, sizeof kk);
    for (char *c = kk; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '.' || *c == '_' || *c == '-')) *c = '_';
    xh_state_write((void *)(intptr_t)t->ext, LRX_SET, kk, &t->v[p], sizeof t->v[p]);
}
static void xs_param_set(int p, double v) {
    struct xh_tool *t = xs.tool >= 0 ? &xh_tool[xs.tool] : NULL;
    if (!t || p < 0 || p >= t->t->nparams || xs.ending) return;
    const lrx_param *pp = &t->t->params[p];
    double nv = xh_pclamp(pp, v);
    if (nv == t->v[p]) return;
    t->v[p] = nv;
    if (pp->flags & LRX_P_PER_SET) xh_set_param_save(t, p);
    if (pp->flags & LRX_P_RESEED) xs.seed = xs.seed * 1103515245u + 12345u;
    xs_run();
}
static void xs_button(int p) {
    struct xh_tool *t = xs.tool >= 0 ? &xh_tool[xs.tool] : NULL;
    if (!t || p < 0 || p >= t->t->nparams || !t->t->button || xs.ending) return;
    lrx_context c; xs_context(&c);
    double was[XH_MAXP]; memcpy(was, t->v, sizeof was);
    xh_in_ext = t->ext;
    int r = t->t->button(xs.inst, p, &c, t->v);
    xh_in_ext = -1;
    for (int i = 0; i < t->t->nparams; i++) {   /* (a button may set other values) */
        t->v[i] = xh_pclamp(&t->t->params[i], t->v[i]);
        if ((t->t->params[i].flags & LRX_P_PER_SET) && t->v[i] != was[i]) xh_set_param_save(t, i);
    }
    if (r) xs_run(); else xs_changed();
}
static void xs_reroll(void) { if (xs.tool < 0 || xs.ending) return; xs.seed = xs.seed * 1103515245u + 12345u; if (!xs.seed) xs.seed = 1; xs_run(); }
static int xs_param_visible(int p) {
    const struct xh_tool *t = xs_t();
    if (!t || p < 0 || p >= t->t->nparams) return 0;
    if (t->t->params[p].flags & LRX_P_HIDDEN) return 0;
    if (!t->t->visible) return 1;
    xh_in_ext = t->ext; int r = t->t->visible(xs.inst, p, t->v); xh_in_ext = -1;
    return r != 0;
}

/* ---- ending ---- */
static void cl_tool_ended(int applied);   /* cliptool.c: back to the notes (or out, a discarded new clip) */
static void cl_set_tab(int tab);          /* view_clip.c */
static void xs_finish_local(int applied) {
    if (xs.tool >= 0) xh_params_save();
    int created = xs.target != LRX_CLIP;
    xs_reset();
    xp_session_ended();   /* (page.c) a tool's own page closes with its session */
    cl_tool_ended(applied || !created ? 1 : 0);
}
static void xs_end(int apply) {   /* Apply (1) or Cancel (0) */
    if (!xs.open || xs.ending) return;
    if (!xs.begun || (!xs.wrote && xs.sent_seq == 0)) {   /* nothing went to Live: nothing to keep or undo */
        if (xs.begun) live_cmd("xs_cancel %d", xs.sid);
        xs_finish_local(0);
        return;
    }
    if (xs.sent_seq != xs.seq) xs_send_result();   /* the newest result first: Apply keeps what was heard last */
    xs.ending = apply ? 1 : 2; xs.end_t = xs.end_first_t = now_s();
    if (apply) live_cmd("xs_commit %d %d %s", xs.sid, xs.seq, xs.name);
    else {
        live_cmd("xs_cancel %d %s", xs.sid, xs.name);
    }
    xs_changed();
}

/* ---- Keep + Next (a Generate page): Apply, the clip's time again right after it on every track (or the clip alone;
 * the script places it: see xsession.py), and the same tool, its page and its state go on in the clip's copy with a
 * new roll ---- */
static void xs_keep_next(int clip_only) {
    if (!xs.open || xs.ending || xs.next_wait || xs.point != LRX_GENERATE) return;
    if (!xs.begun || (!xs.wrote && xs.sent_seq == 0)) { ui_flash("Nothing made yet to keep"); return; }
    if (xs.sent_seq != xs.seq) xs_send_result();
    xs.ending = 3; xs.next_clip = clip_only; xs.end_t = xs.end_first_t = now_s();
    live_cmd("xs_next %d %d %s %s", xs.sid, xs.seq, clip_only ? "clip" : "time", xs.name);
    xs_changed();
}
static void xs_applied_tool(void) {   /* the tool may keep what it made (a history) */
    const struct xh_tool *t = xs_t();
    if (t && t->t->size >= offsetof(lrx_tool, applied) + sizeof t->t->applied && t->t->applied) {
        lrx_context c; xs_context(&c);
        xh_in_ext = t->ext; t->t->applied(xs.inst, &c, xs.out, xs.nout); xh_in_ext = -1;
    }
}
static void ct_follow_clip(int track, double start);   /* cliptool.c: the Clip view on the duplicate */
static void xs_continue(double start) {   /* the session ended applied; the tool goes on on the duplicate at start */
    int ti = xs.tool, point = xs.point, track = xs.track; void *inst = xs.inst; uint32_t seed = xs.seed;
    if (ti < 0 || track < 0 || track >= song.nt) { xs_finish_local(1); return; }
    xh_params_save();
    xs.inst = NULL;   /* (the instance goes on: its page state, its settings) */
    xs_reset();
    xs.open = 1; xs.point = point; xs.target = LRX_CLIP; xs.track = track; xs.track_id = song.t[track].id; xs.start = start;
    xs.tool = ti; xs.inst = inst; xs.seed = seed; xs.next_wait = 1; xs.next_t = now_s();
    ct_follow_clip(track, start);
    xs_changed();
}
#define XS_NEXT_WAIT 8.0   /* the duplicate's notes not here by then: the session ends (applied) */
static void xs_next_tick(double t) {
    if (t - xs.next_t > XS_NEXT_WAIT) { toast("Applied; the new clip did not come"); xs_finish_local(1); return; }
    if (!pr.open || !pr.loaded || pr.track != xs.track || fabs(pr.clip_start - xs.start) > 1e-3 || pr_pending()) return;
    xs_ranges();
    if (!xs_collect_input()) return;
    xs_take_base();
    xs.next_wait = 0;
    xs.seed = xs.seed * 1103515245u + 12345u; if (!xs.seed) xs.seed = 1;   /* a new roll */
    struct xh_tool *tt = &xh_tool[xs.tool];
    if (tt->t->size >= offsetof(lrx_tool, next) + sizeof tt->t->next && tt->t->next) {
        lrx_context c; xs_context(&c);
        double was[XH_MAXP]; memcpy(was, tt->v, sizeof was);
        xh_in_ext = tt->ext; tt->t->next(xs.inst, &c, tt->v); xh_in_ext = -1;
        for (int i = 0; i < tt->t->nparams; i++) {
            tt->v[i] = xh_pclamp(&tt->t->params[i], tt->v[i]);
            if ((tt->t->params[i].flags & LRX_P_PER_SET) && tt->v[i] != was[i]) xh_set_param_save(tt, i);
        }
    }
    xs_begin_now();
    xs_run();
}

/* ---- the leave sheet: Apply / Discard, Don't ask again ---- */
static struct { int open, sel, dont, down; void (*then)(int); int arg; char title[120]; } xsl;
static void settings_save(void);
static void xs_leave_done(int apply) {
    void (*then)(int) = xsl.then; int arg = xsl.arg;
    if (xsl.dont) { xs_leave_policy = apply ? XSL_APPLY : XSL_DISCARD; settings_save(); }
    xsl.open = 0; xsl.then = NULL; model_dirty = 1;
    xs_end(apply);
    if (then) then(arg);
}
/* leaving the tool otherwise than by Apply / Cancel: the setting decides, or the sheet asks; then(arg) follows */
static void xs_leave(void (*then)(int), int arg) {
    if (xsl.open) { if (then) then(arg); return; }   /* asked already: the answer ends it */
    if (!xs.open || xs.ending) { if (then) then(arg); return; }
    if (!xs_dirty_live()) { xs_end(0); if (then) then(arg); return; }   /* only the list was open: nothing to keep */
    if (xs_leave_policy != XSL_ASK) { xs_end(xs_leave_policy == XSL_APPLY); if (then) then(arg); return; }
    xsl.open = 1; xsl.sel = 0; xsl.dont = 0; xsl.down = -1; xsl.then = then; xsl.arg = arg;
    snprintf(xsl.title, sizeof xsl.title, "Apply %s?", xs.name);
    model_dirty = 1;
}
static int xs_sheet_open(void) { return xsl.open; }
#define XSL_BOX_W 300
static int xsl_box_y;
static void xsl_draw(int x, int y, int w, int h, int focused) {
    (void)x; (void)y; (void)w; (void)h; (void)focused;
    int k0 = clx0, k1 = cly0, k2 = clx1, k3 = cly1;
    clip_reset();
    for (int yy = cly0; yy < cly1; yy++) for (int xx = clx0; xx < clx1; xx++) canvas[yy][xx] = blend(canvas[yy][xx], 0x000000, 170);
    mark(0, 0, SW, SH);
    static const char body[] = "Live plays the result. Apply keeps it as one undo step; Discard puts the clip back as it was.";
    char lines[3][160]; int nl = sheet_wrap(&font_light19, body, lines, 3, SH_W - 64);
    int ph = 32 + font_xlight37.height + 16 + nl * 28 + 16 + 40 + 24 + SH_BTN_H + 28, px = (SW - SH_W) / 2, py = (SH - ph) / 2;
    rbox(px, py, SH_W, ph, 10, 0x262626);
    rframe(px, py, SH_W, ph, 10, 1, 0x3A3C3A);
    text_fit(&font_xlight37, px + 32, py + 28, xsl.title, 0xFFFFFF, SH_W - 64);
    int ty = py + 28 + font_xlight37.height + 16;
    for (int i = 0; i < nl; i++, ty += 28) text_fit(&font_light19, px + 32, ty, lines[i], 0xC8C8C8, SH_W - 64);
    int bx = px + 32, by = ty + 16;
    xsl_box_y = by;
    if (xsl.sel == 2) rframe(bx - 8, by - 6, XSL_BOX_W, 40, 6, 2, UI_ACCENT);
    rframe(bx, by + 1, 26, 26, 4, 2, xsl.dont ? 0xFFFFFF : 0x8A8C8A);
    if (xsl.dont) for (int k = 0; k < 2; k++) { line_aa(bx + 6, by + 14 + k, bx + 11, by + 20 + k, 0xFFFFFF); line_aa(bx + 11, by + 20 + k, bx + 20, by + 8 + k, 0xFFFFFF); }
    text(&font_light19, bx + 38, by + 14 - font_light19.height / 2, "Don't ask again", xsl.sel == 2 ? 0xFFFFFF : 0xC8C8C8);
    static const char *lb[2] = {"Apply", "Discard"};
    int gap = 12, bw = (SH_W - 64 - gap) / 2, yb = py + ph - 28 - SH_BTN_H;
    sheet_nbtn = 2;
    for (int i = 0; i < 2; i++) {
        int xb = px + 32 + i * (bw + gap);
        rbox(xb, yb, bw, SH_BTN_H, 6, i == xsl.sel ? 0x3A3C3A : 0x2E2E2E);
        if (i == xsl.sel) rframe(xb - 3, yb - 3, bw + 6, SH_BTN_H + 6, 8, 2, UI_ACCENT);
        text(&font_book19, xb + (bw - text_width(&font_book19, lb[i])) / 2, yb + (SH_BTN_H - font_book19.height) / 2, lb[i], 0xFFFFFF);
        sheet_btn[i].x = xb; sheet_btn[i].y = yb; sheet_btn[i].w = bw; sheet_btn[i].h = SH_BTN_H;
    }
    clx0 = k0; cly0 = k1; clx1 = k2; cly1 = k3;
}
static int xsl_hit(int x, int y) {   /* 0 Apply, 1 Discard, 2 the box, -1 none */
    int b = sheet_hit(x, y);
    if (b >= 0) return b;
    int bx = sheet_btn[0].x, by = xsl_box_y;
    return x >= bx - 10 && x < bx + XSL_BOX_W && y >= by - 8 && y < by + 36 ? 2 : -1;
}
static int xsl_touch(int phase, int x, int y) {
    int b = xsl_hit(x, y);
    if (phase == 0) { xsl.down = b; if (b >= 0) xsl.sel = b; model_dirty = 1; return 1; }
    if (phase == 2) {
        if (b >= 0 && b == xsl.down) { if (b == 2) xsl.dont = !xsl.dont; else xs_leave_done(b == 0); }
        xsl.down = -1; model_dirty = 1;
    }
    return 1;
}
static void xsl_wheel(int d, int shift) { (void)shift; xsl.sel = bnd(xsl.sel + (d > 0 ? 1 : -1), 0, 2); model_dirty = 1; }
static void xsl_press(void) { if (xsl.sel == 2) { xsl.dont = !xsl.dont; model_dirty = 1; } else xs_leave_done(xsl.sel == 0); }
static int xsl_back(void) { xs_leave_done(0); return 1; }   /* -: Discard (put back) */
static const struct viewdef vw_xsleave = {
    .name = "Apply", .key = "", .pane = UI_OVERLAY,
    .draw = xsl_draw, .touch = xsl_touch, .wheel = xsl_wheel, .press = xsl_press, .back = xsl_back,
};

/* ---- from the script: XS <sid> ok <seq> | held | ending | done apply|discard | next <start>|- <why> | gone ---- */
static void xs_line(const char *l) {
    int sid; char what[16] = ""; int k = 0;
    if (sscanf(l + 2, " %d %15s %n", &sid, what, &k) < 2 || !xs.open || !xs.begun || sid != xs.sid) return;
    if (!strcmp(what, "ok")) {
        int seq = atoi(l + 2 + k);
        if (seq > xs.acked_seq) { xs.acked_seq = seq; xs.wrote = 1; xs_changed(); }
    } else if (!strcmp(what, "ending")) {   /* the script makes the session's history (its steps undone): it answers */
        if (xs.ending) xs.end_first_t = now_s();
    } else if (!strcmp(what, "held")) {
        if (!xs.ending) xs_leave(NULL, 0);   /* another edit waits for this one: Apply / Discard first */
    } else if (!strcmp(what, "done")) {
        int applied = !strncmp(l + 2 + k, "apply", 5);
        char b[120]; snprintf(b, sizeof b, applied ? "Applied: %.100s" : "Discarded: %.100s", xs.name);
        toast(b);
        if (applied) xs_applied_tool();
        xs_finish_local(applied);
    } else if (!strcmp(what, "next")) {   /* Keep + Next: applied; the duplicate's place, or why there is none */
        const char *r = l + 2 + k;
        char b[120];
        xs_applied_tool();
        if (r[0] == '-' && (r[1] == ' ' || !r[1])) {   /* (a Session start is negative: "-3.0000") */
            snprintf(b, sizeof b, "Applied. %s", strstr(r, "busy") ? "No next clip: a clip is in the way" : "No next clip: Live made none");
            toast(b);
            xs_finish_local(1);
        } else {
            snprintf(b, sizeof b, "Kept: %.100s", xs.name);
            toast(b);
            xs_continue(atof(r));
        }
    } else if (!strcmp(what, "stale")) {   /* the clip changed in Live meanwhile: read it again, the tool starts afresh */
        int point = xs.point;
        toast("The clip changed in Live: pick the tool again");
        xs_finish_local(0);
        if (pr.open) { live_cmd("pr_open %d %.4f", pr.track, pr.clip_start); pr.loaded = 0; }
        cl_set_tab(100 + point);   /* the tool's list again */
    } else if (!strcmp(what, "gone") || !strcmp(what, "failed")) {
        toast(what[0] == 'g' ? "Not done: the clip is gone" : xs.target != LRX_CLIP ? "Not done: Live makes no MIDI clip there" : "Not done: Live refused the notes");
        xs_finish_local(0);
    }
}
static void xs_tick(double t) {
    if (xs.open && xs.next_wait) { xs_next_tick(t); return; }
    if (!xs.open || !xs.begun) return;
    if (xs.ending) {
        if (t - xs.end_first_t > XS_GIVEUP) { toast("Live did not answer"); xs_finish_local(xs.ending != 2); return; }
        if (t - xs.end_t > XS_RESEND) {
            xs.end_t = t;
            if (xs.ending != 2) {
                if (xs.acked_seq < xs.seq) xs_send_result();
                if (xs.ending == 3) live_cmd("xs_next %d %d %s %s", xs.sid, xs.seq, xs.next_clip ? "clip" : "time", xs.name);
                else live_cmd("xs_commit %d %d %s", xs.sid, xs.seq, xs.name);
            }
            else live_cmd("xs_cancel %d %s", xs.sid, xs.name);
        }
        return;
    }
    if (xs.tool < 0) return;
    if (xs.seq > xs.sent_seq && t - xs.sent_t >= XS_GAP) xs_send_result();   /* the newest result, paced */
    else if (xs.sent_seq > xs.acked_seq && t - xs.sent_t > XS_RESEND) {   /* lost on the way: everything again */
        if (!xs.wrote) xs_send_begin();
        xs_send_result();
    }
}
/* lrmpc ends without a word (SIGTERM): never left half done */
static void xs_shutdown(void) {
    if (!xs.open || !xs.begun || (!xs.wrote && !xs.sent_seq)) return;
    int apply = xs.ending ? xs.ending != 2 : xs_leave_policy == XSL_APPLY;   /* (an answer given: sent once more) */
    for (int k = 0; k < 2; k++) {
        if (apply) live_cmd("xs_commit %d %d %s", xs.sid, xs.seq, xs.name); else live_cmd("xs_cancel %d %s", xs.sid, xs.name);
    }
}
