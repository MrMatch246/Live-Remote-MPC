/* lrx.h: Live Remote's extension interface (LRX), ABI version 1.
 *
 * An extension is a shared object that lrmpc loads at start from /data/liveremote/ext/ (*.so, built for the MPC:
 * armv7 hard-float, glibc 2.31; extensions/build.sh builds one). It exports one function, lrx_entry, which returns its
 * manifest: a struct lrx_extension that names the extension, the ABI it was built for and its tools. A tool
 * contributes to one extension point and declares its parameters; Live Remote builds the whole UI for them (the
 * parameter cells on screen, the Q-Link banks, lists, toggles, buttons) and does every write to Live. A tool never
 * draws outside its point's UI, never owns a key and never talks to Live itself.
 *
 * Extension points:
 *   LRX_TRANSFORM  notes in, notes out: the selected notes of a MIDI clip (else all of them) are replaced by what
 *                  run() returns. Clip view: the Transform tab.
 *   LRX_GENERATE   notes out: written into an existing clip (its notes in the target range are replaced), into a new
 *                  clip in an empty Session slot, or into a new clip on a track's time range in the Arrangement.
 *                  Clip view: the Generate tab; Session: an empty slot; Song / Track level: a clip or a time range.
 *   LRX_PADS       a pad mode: pad presses in, notes and pad colours out (lrx_pad_ops).
 *   LRX_PERFORM    live MIDI between the pads and Live: notes in and out in real time, the tempo and the beat in
 *                  (lrx_perform_ops).
 *   LRX_PAGE       an extension's own page (a Home tile): the panes area, drawn by the extension through the canvas'
 *                  services (images, rectangles, text in the screen's font), with touch, the wheel, the action row
 *                  and the Q-Links (lrx_page_ops). A Generate tool can open its own page in place of the parameter
 *                  cells (LRX_T_OWN_PAGE): the apply flow stays the host's.
 * Transform, Generate and Page are built; Pads and Perform are defined and checked (docs/extensions.md).
 *
 * The apply flow is the host's: every parameter change, re-roll or button press runs the tool again and the result is
 * written into Live at once (audible), the clip's original kept; Apply keeps the result as one named undo step in
 * Live ("Transform: Strum"), Cancel restores the original exactly. A tool only computes.
 *
 * Rules for tools:
 *   - run() is a pure function of its inputs (context, parameter values, the seed, the notes) and the extension's
 *     own state: the same inputs give the same notes. Randomness comes from ctx->seed only (a re-roll is a new seed).
 *   - run() is called on lrmpc's main thread, on every parameter change: it must return within a few milliseconds
 *     for a few thousand notes. No blocking I/O, no threads, no network.
 *   - Memory the host passes is valid during the call only. Strings in the manifest must stay valid while the
 *     extension is loaded (static data).
 *   - Times are in beats (quarter notes), in the clip's own time (0 = the clip's content start, as Live's notes).
 *   - Text is plain ASCII: the MPC's screen font has no typographic marks.
 *
 * Compatibility: the host loads an extension whose `abi` equals LRX_ABI. Later versions of this header only add:
 * new fields at the end of a struct (whose `size` field tells the other side how much of it there is), new enum
 * values and new host services. A field is never removed, moved or changes its meaning within an ABI version.
 *
 * This header is part of Live Remote and under its licence (GPL-2.0-or-later); see docs/extensions.md for how
 * extensions are built, installed and what the host guarantees. */
#ifndef LRX_H
#define LRX_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LRX_ABI 1
#define LRX_ENTRY_NAME "lrx_entry"   /* the exported symbol: const struct lrx_extension *lrx_entry(const struct lrx_host *) */

/* ---- extension points ---- */
enum lrx_point { LRX_TRANSFORM = 1, LRX_GENERATE = 2, LRX_PADS = 3, LRX_PERFORM = 4, LRX_PAGE = 5 };

/* ---- notes: Live's MIDI note with every property Live keeps ---- */
typedef struct lrx_note {
    double start;      /* beats, clip time (may be negative: before the clip's start marker) */
    double dur;        /* beats, > 0 */
    int32_t pitch;     /* 0..127 (60 = C3 in Live's naming) */
    int32_t vel;       /* 1..127 */
    int32_t mute;      /* 1: the note is deactivated in Live */
    float prob;        /* Live's Chance, 0..1 */
    float vel_dev;     /* Live's Velocity Range, -127..127 */
    float rel_vel;     /* release velocity, 0..127 */
    int32_t src;       /* in: the note's index in the input; out: the input note it came from, or -1 (new) */
} lrx_note;

/* ---- parameters: declared by the tool, the UI is the host's ---- */
enum lrx_kind {
    LRX_RANGE = 1,    /* a number from min to max (step: its resolution, 0 continuous) */
    LRX_LIST = 2,     /* one of items[0 .. nitems-1]; the value is the index */
    LRX_TOGGLE = 3,   /* 0 or 1 */
    LRX_BUTTON = 4    /* no value: a press calls the tool's button() */
};
enum lrx_param_flags {
    LRX_P_BIPOLAR = 1 << 0,   /* drawn from the middle (a centred range such as -100 .. 100 %) */
    LRX_P_EXP = 1 << 1,       /* a Q-Link turn moves it exponentially (times, rates) */
    LRX_P_NOTE = 1 << 2,      /* the value is a MIDI pitch: shown as a note name (C3) */
    LRX_P_BEATS = 1 << 3,     /* the value is a length in beats: shown as a note value (1/16, 1/8T, 1 bar) */
    LRX_P_HIDDEN = 1 << 4,    /* not shown now (a tool's mode hides what does not apply); see lrx_tool.visible */
    LRX_P_RESEED = 1 << 5,    /* a change of this parameter is a new roll (a fresh seed) */
    LRX_P_PER_SET = 1 << 6    /* the value belongs to the open Live Set: the host keeps it in the Set's state (never in
                                 the Set) and opens the tool with it in that Set (e.g. a drum note mapping) */
};
typedef struct lrx_param {
    const char *id;           /* stable identifier: stored values name it; never reused for another meaning */
    const char *name;         /* on screen and on the Q-Link strip (about 14 characters show) */
    int32_t kind;             /* enum lrx_kind */
    double min, max, def;     /* RANGE: the range and default; LIST: 0, nitems - 1, default index; TOGGLE: 0, 1, default */
    double step;              /* RANGE: resolution (1: whole numbers; 0: continuous); one Q-Link detent moves one step
                                 or 1/200 of the range, whichever is larger */
    const char *unit;         /* shown after the value ("%", "ms", "st", "beats"); NULL: none */
    const char *const *items; /* LIST: the entries' names */
    int32_t nitems;
    int32_t flags;            /* enum lrx_param_flags */
    const char *bank;         /* the Q-Link bank's name: parameters with the same bank, in order, share it (4 per bank;
                                 a fifth starts the next bank of that name); NULL: "Main" */
} lrx_param;

/* ---- what the host tells a Transform / Generate tool ---- */
enum lrx_target { LRX_CLIP = 0, LRX_NEW_SLOT = 1, LRX_NEW_RANGE = 2 };
typedef struct lrx_track_notes {     /* notes of another track in the target's time span (Generate's context) */
    const char *name;
    int32_t is_drum;
    const lrx_note *notes;           /* their times are relative to the target's range_start */
    int32_t n;
} lrx_track_notes;
typedef struct lrx_context {
    uint32_t size;                   /* sizeof(lrx_context) as the host has it */
    int32_t point;                   /* LRX_TRANSFORM or LRX_GENERATE */
    int32_t target;                  /* enum lrx_target: an existing clip, a new Session clip, a new Arrangement clip */
    /* the clip */
    double clip_length;              /* beats: the clip's length (Session: its loop; new clip: the target length) */
    double loop_start, loop_end;     /* beats, clip time: the clip's loop (unlooped: its start and end markers) */
    int32_t looping;
    double range_start, range_end;   /* the span the tool works on (clip time): Transform: the input notes' span,
                                        else the loop; Generate: the whole target (the loop of an existing clip) */
    double grid;                     /* beats: the piano roll's grid now (e.g. 0.25 = 1/16) */
    /* the Set */
    double tempo;                    /* BPM */
    int32_t sig_num, sig_den;        /* time signature */
    int32_t root;                    /* the Set's scale: root 0..11 (0 = C) */
    int32_t scale[12];               /* its intervals from the root, ascending, scale[0] = 0 */
    int32_t nscale;                  /* how many (0: no scale known: chromatic) */
    const char *scale_name;          /* Live's name ("Major", "Dorian", ...) */
    int32_t scale_mode;              /* Live's Scale Mode is on */
    /* the track */
    const char *track_name;
    uint32_t track_color;            /* 0xRRGGBB */
    int32_t is_drum;                 /* the track's first instrument is a Drum Rack */
    int32_t track_index;             /* its place among the Set's tracks (for state shared across tracks) */
    const lrx_track_notes *others;   /* Generate: other MIDI tracks' notes in the range (may be NULL) */
    int32_t nothers;
    /* the run */
    uint32_t seed;                   /* the roll: the same seed gives the same result; Re-roll gives a new one */
    const double *values;            /* the tool's parameter values, in the order of lrx_tool.params */
    int32_t nvalues;
} lrx_context;

/* ---- what the host offers an extension ---- */
enum lrx_scope { LRX_GLOBAL = 0, LRX_SET = 1 };   /* state for every Set, or for the open Live Set only */
typedef struct lrx_host {
    uint32_t size;                   /* sizeof(lrx_host) as the host has it */
    uint32_t abi;                    /* LRX_ABI of the host */
    void *h;                         /* pass to every service */
    /* persistent state, per extension: a small named blob (up to 64 KB each), kept on the MPC across restarts.
     * LRX_SET is kept per Live Set (by its file; an unsaved Set's state moves with it when it is first saved) and
     * never written into the Set. read returns the size (0: none; more than cap: only cap bytes copied), write 0 / -1. */
    int32_t (*state_read)(void *h, int32_t scope, const char *key, void *buf, int32_t cap);
    int32_t (*state_write)(void *h, int32_t scope, const char *key, const void *buf, int32_t n);
    /* the tool's output changed by itself (its state changed outside run(): another track's progression): the host
     * runs the open tool again */
    void (*changed)(void *h);
    /* a line in lrmpc's log (development), never on screen */
    void (*log)(void *h, const char *msg);
    /* a short message on the MPC's message line (1.5 s) */
    void (*message)(void *h, const char *msg);
    /* a page's own tool (LRX_T_OWN_PAGE or LRX_PAGE): set one of its declared parameters (a Generate tool runs again) */
    void (*set_value)(void *h, int32_t param, double value);
    /* a page asks the host: enum lrx_command */
    void (*command)(void *h, int32_t cmd);
} lrx_host;
enum lrx_command {
    LRX_CMD_RUN = 1,       /* run the tool again: its state changed (a part chosen, a list picked) */
    LRX_CMD_REROLL = 2,    /* a new roll (a new seed), then run */
    LRX_CMD_APPLY = 3,     /* Apply the result (Generate) */
    LRX_CMD_CANCEL = 4,    /* Cancel: the clip as it was (Generate) */
    LRX_CMD_CLOSE = 5,     /* close the page (LRX_PAGE; a Generate page: as Cancel) */
    LRX_CMD_KEEP_NEXT = 6, /* Keep + Next (a Generate page's own button): Apply, then the clip's time again right
                              after it on every track (Session: its scene), and the session goes on in the clip's
                              copy with a new roll (lrx_tool.next) */
    LRX_CMD_KEEP_NEXT_CLIP = 7   /* Keep + Next with the clip alone duplicated (the other tracks stay as they are) */
};

/* ---- Pads, Perform, Page (ABI defined; see docs/extensions.md for the host's state) ---- */
typedef struct lrx_midi { int32_t status, d1, d2; double beat; } lrx_midi;   /* a MIDI message; beat: when (song beats) */
typedef struct lrx_pad_event {
    int32_t pad;                     /* 0..15, 0 = bottom left */
    int32_t kind;                    /* 0 press, 1 release, 2 aftertouch */
    int32_t value;                   /* press: velocity 1..127; aftertouch: pressure 0..127 */
    int32_t bank;                    /* Pad Bank A-D: 0..3 */
} lrx_pad_event;
typedef struct lrx_pad_ops {
    uint32_t size;
    /* a pad event: up to max MIDI messages out (to the selected track); returns how many */
    int32_t (*pad)(void *inst, const lrx_context *ctx, const lrx_pad_event *ev, lrx_midi *out, int32_t max);
    /* the 16 pads' colours (0xRRGGBB, 0 off), asked after every event and when the bank or the parameters change */
    void (*colors)(void *inst, const lrx_context *ctx, uint32_t rgb[16]);
} lrx_pad_ops;
typedef struct lrx_perform_ops {
    uint32_t size;
    /* MIDI from the pads on its way to Live: out replaces it (return how many; 0 swallows it) */
    int32_t (*midi_in)(void *inst, const lrx_midi *in, lrx_midi *out, int32_t max);
    /* the clock, every frame (about 60 Hz): Live's beat, tempo and play state; messages due before `until` go out */
    int32_t (*clock)(void *inst, double beat, double until, double tempo, int32_t playing, lrx_midi *out, int32_t max);
} lrx_perform_ops;
/* an image for lrx_canvas.image: LRX_IMG_ARGB32 (w * h words 0xAARRGGBB, row by row) or LRX_IMG_RLE (runs of 4 bytes:
 * colour as RGB565 little-endian, alpha 0..255, count 1..255; row by row, a run may cross rows) */
enum lrx_image_format { LRX_IMG_ARGB32 = 1, LRX_IMG_RLE = 2 };
typedef struct lrx_image { int32_t w, h, format, size; const void *data; } lrx_image;
enum lrx_align { LRX_LEFT = 0, LRX_CENTRE = 1, LRX_RIGHT = 2, LRX_VCENTRE = 4 };
typedef struct lrx_canvas {
    uint32_t *px;                    /* 0x00RRGGBB, row by row (the region's top left); writing it directly is allowed */
    int32_t w, h, stride;            /* stride in pixels */
    /* text in the screen font: size 0 small (19 px), 1 large (37 px); returns the width drawn */
    int32_t (*text)(void *ctx, struct lrx_canvas *c, int32_t x, int32_t y, int32_t size, uint32_t rgb, const char *s);
    void *ctx;                       /* pass to the functions */
    uint32_t size;                   /* sizeof(lrx_canvas) as the host has it: the fields below are there when it covers them */
    /* a rectangle, blended by the colour's alpha (0xAARRGGBB; alpha 0 is opaque) */
    void (*fill)(void *ctx, struct lrx_canvas *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb);
    /* an image at (x, y), blended by its alpha, clipped to the region */
    void (*image)(void *ctx, struct lrx_canvas *c, int32_t x, int32_t y, const lrx_image *img);
    /* text in a box: px the font's size (the nearest the screen has), weight 0 light, 1 regular, 2 bold, align
     * enum lrx_align; cut to the box's width. Returns the width drawn */
    int32_t (*text_box)(void *ctx, struct lrx_canvas *c, int32_t x, int32_t y, int32_t w, int32_t h, int32_t px,
                        int32_t weight, int32_t align, uint32_t rgb, const char *s);
    const double *values;            /* the tool's parameter values now */
    int32_t nvalues;
} lrx_canvas;
typedef struct lrx_page_ops {
    uint32_t size;
    void (*draw)(void *inst, lrx_canvas *c);   /* the whole region, when it was shown, after an input or needs_draw */
    int32_t (*needs_draw)(void *inst);         /* 1: something changed by itself */
    int32_t (*touch)(void *inst, int32_t phase, int32_t x, int32_t y);   /* 0 down, 1 move, 2 up; region coordinates */
    void (*tick)(void *inst, double now);      /* every frame while shown */
    /* optional: the wheel (1: used) and its press (1: used; else a Generate page: Apply) */
    int32_t (*wheel)(void *inst, int32_t d, int32_t shift);
    int32_t (*press)(void *inst);
    /* optional: the page's own buttons on the action row (tabs, modes): labels and which are lit; the host adds Apply,
     * Cancel (Generate) and Re-roll (LRX_T_RANDOM) after them */
    int32_t (*actions)(void *inst, char (*labels)[32], int32_t *lit, int32_t max);
    void (*action)(void *inst, int32_t i);
    /* optional: the Q-Links. banks: how many (the Q-Link key steps through them); slot: what Q-Link q of bank b is
     * (name, value text, 0..1 for the arc; 0: empty); turn: d detents (fine: Shift); bank_name: for the strip */
    int32_t (*banks)(void *inst);
    int32_t (*slot)(void *inst, int32_t bank, int32_t q, char *name, int32_t ncap, char *value, int32_t vcap, double *norm);
    void (*turn)(void *inst, int32_t bank, int32_t q, int32_t d, int32_t fine);
    int32_t (*bank_name)(void *inst, int32_t bank, char *b, int32_t cap);
} lrx_page_ops;

/* ---- a tool: one entry in an extension point's list ---- */
enum lrx_tool_flags {
    LRX_T_RANDOM = 1 << 0,      /* uses ctx->seed: the host offers Re-roll */
    LRX_T_NEEDS_NOTES = 1 << 1, /* Transform: refuses to open on a clip without notes */
    LRX_T_OWN_PAGE = 1 << 2     /* Transform / Generate: opens its own page (page) in place of the parameter cells; run()
                                   may return -1 until the page has chosen what to make (nothing is written then) */
};
typedef struct lrx_tool {
    uint32_t size;              /* sizeof(lrx_tool) as the extension has it */
    const char *id;             /* stable within the extension ("strum") */
    const char *name;           /* the list's and the undo step's name ("Strum": "Transform: Strum") */
    const char *info;           /* one line under the name in the list */
    int32_t point;              /* enum lrx_point */
    int32_t flags;              /* enum lrx_tool_flags */
    const lrx_param *params;
    int32_t nparams;            /* up to 64 */
    /* an instance per open use (NULL: run gets inst NULL). The host creates it when the tool is chosen and destroys
     * it when the tool is closed. */
    void *(*create)(const lrx_host *host, const struct lrx_tool *tool);
    void (*destroy)(void *inst);
    /* Transform / Generate: compute the notes. in: the input notes (Transform: the notes it replaces; Generate: the
     * target's existing notes in the range, which the result replaces). Write up to max_out notes to out; return how
     * many, or -1 when the tool cannot work on this input (the host shows `why` from status()). */
    int32_t (*run)(void *inst, const lrx_context *ctx, const lrx_note *in, int32_t nin, lrx_note *out, int32_t max_out);
    /* optional: the value as text (NULL or returning 0: the host's own formatting) */
    int32_t (*format)(void *inst, int32_t param, double value, char *buf, int32_t cap);
    /* optional: a BUTTON parameter pressed; values are writable (a button may set other parameters). 1: run again */
    int32_t (*button)(void *inst, int32_t param, const lrx_context *ctx, double *values);
    /* optional: whether a parameter is shown now (a mode hides the others); NULL: all */
    int32_t (*visible)(void *inst, int32_t param, const double *values);
    /* optional: the undo step's name after the point's ("Melody Gen: Bass"); 0 or NULL: the tool's name */
    int32_t (*title)(void *inst, const double *values, char *buf, int32_t cap);
    /* optional: one line of state under the parameters ("Progression 2 of 5: i VI III VII"); 0: none */
    int32_t (*status)(void *inst, const double *values, char *buf, int32_t cap);
    /* the other points */
    const lrx_pad_ops *pads;
    const lrx_perform_ops *perform;
    const lrx_page_ops *page;
    /* optional (Transform / Generate): the result was applied (Apply, or leaving with Apply); notes as written. A tool
     * may keep them (a history of what it made). Not called on Cancel. */
    void (*applied)(void *inst, const lrx_context *ctx, const lrx_note *notes, int32_t n);
    /* optional (Generate, a tool with its own page): Keep + Next (LRX_CMD_KEEP_NEXT). The result was applied (applied() was called), the
     * clip was duplicated right after itself and a new session begins on the duplicate with this instance. The seed
     * is already a new one; a tool whose parts are not rolled by the seed alone sets up the next roll here (values are
     * writable), then the host runs it. NULL: the new seed alone. */
    void (*next)(void *inst, const lrx_context *ctx, double *values);
} lrx_tool;

/* ---- the manifest ---- */
typedef struct lrx_extension {
    uint32_t abi;               /* LRX_ABI this extension was built against */
    uint32_t size;              /* sizeof(lrx_extension) */
    const char *id;             /* unique and stable, reverse domain style ("org.example.tools"): its state is kept
                                   under it */
    const char *name;           /* shown as the heading of its tools ("MIDI Tools") */
    const char *version;        /* "1.2.0" */
    const char *author;
    const lrx_tool *tools;
    int32_t ntools;             /* up to 64 */
    /* optional: called once before the host unloads it (lrmpc ends) */
    void (*unload)(void);
} lrx_extension;

typedef const lrx_extension *(*lrx_entry_fn)(const lrx_host *host);

#ifdef __cplusplus
}
#endif
#endif
