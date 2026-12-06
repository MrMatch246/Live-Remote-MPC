/* viewdef.h: what a view is. Included by lrmpc.c before the view files and ui.c.
 *
 * The frame (ui.c) owns the status bar, the panes, the divider, the action row, the Q-Link strip, Shift, history and
 * the keys; a view owns what is inside its pane and answers the focused-view inputs below. A view lives in its own
 * file (view_<name>.c), defines one `static const struct viewdef vw_<name>` and is listed in ui.c's ui_view_list.
 * Every callback may be NULL (the input then does nothing in that view). */

/* the frame's colours, for views too (ui.c defines the same) */
#define UI_BG 0x1E1E1E
#define UI_BAR 0x161616
#define UI_LINE 0x333333
#define UI_TEXT 0xE6E6E6
#define UI_DIM 0x8A8C8A
#define UI_ACCENT 0xC8A040   /* the Q-Link gold: what the hardware reaches */
#define UI_REC 0xE5483A

/* the frame's rows (ui.c): the status bar, under it the message line (toasts and the focused view's context: which
 * clip is open, what is carried), then the panes */
#define UI_BAR_H 52
#define UI_MSG_H 24
enum { UI_UPPER, UI_LOWER, UI_OVERLAY };   /* UI_OVERLAY: over both panes (Home, Settings); the focused view while open */
/* a Q-Link (or the wheel) stepping through a list: per detents make one step, the rest is kept for the next turn; a
 * turn back starts afresh, so the first step back takes per detents like any other (never per + what was left) */
static int detent_steps(int *acc, int d, int per) {
    if ((d > 0 && *acc < 0) || (d < 0 && *acc > 0)) *acc = 0;
    *acc += d;
    int s = *acc / per;
    *acc -= s * per;
    return s;
}
struct uiact { int id, arg; char label[40]; int on, grp; };   /* an action-row button; on: lit (a state that is on); grp:
                                                                 neighbours with the same grp > 0 are one container */
struct uiql { int valid; char name[48], value[48]; double v, neutral; uint32_t col;   /* a Q-Link strip slot */
             int aset, at, ap;   /* aset: the parameter is (track at, pid ap) of autom.c: its automation state and curve */
             int astate; };      /* else its automation state when the view knows it (0 none, 1 automated, 2 overridden) */

struct viewdef {
    const char *name, *key;      /* in the view switcher: its name and the key that opens it */
    int pane;                    /* UI_UPPER (device page, mixer, browser), UI_LOWER (Song, Track, Clip, Session) or UI_OVERLAY */
    int launcher;                /* Home: leaving it through a view does not make it a step of the history */
    void (*draw)(int x, int y, int w, int h, int focused);
    int (*touch)(int phase, int x, int y);   /* 0 down, 1 move, 2 up; down returns 1 when the view takes the finger */
    int legacy_touch;            /* lrmpc's own touch path (slots, pinch, band select, long press) instead: the Song's
                                    arrangement, the Clip view's piano roll; the view sets lower_y / pr_vy0 in draw */
    void (*wheel)(int d, int shift);
    void (*press)(void);         /* wheel press: open / commit (15.3) */
    void (*step)(int d);         /* Next Seq (+1) / XYFX (-1): the view's next / previous (Session: scene); NULL: locator */
    int (*actions)(struct uiact *a, int max);   /* the view's own action-row buttons (the frame adds Layout) */
    void (*action)(int id, int arg);
    void (*qlinks)(struct uiql *q);             /* the 4 slots of the current bank */
    void (*qturn)(int q, int d, int fine);      /* a Q-Link turned d detents (fine: Shift held) */
    void (*qtouch)(int q, int on);              /* touched / released: automation gesture */
    void (*bank)(int d);                        /* Q-Link key (+1) / Shift + Q-Link key (-1) */
    void (*bank_text)(char *b, size_t n);       /* which bank, for the strip ("" none) */
    void (*enter)(void), (*leave)(void);        /* it becomes / stops being shown in its pane */
    int (*back)(void);                          /* -: 1 when the view used it (closing its own level / carry) */
    void (*add)(void);                          /* + : the view's Add */
    void (*copy)(void), (*erase)(void), (*del)(void);   /* Copy, Erase, Shift + Copy (Delete) */
    int (*qreset)(int q);                       /* Erase + Q-Link q on one of the view's own slots (not a Live
                                                   parameter): its default; 1 done, 0 it has none */
    void (*shift_press)(void);                  /* reserved; Shift + wheel press is the action row */
    void (*tick)(double t);                     /* every frame while shown in its pane */
    const char *(*title)(void);                 /* the status bar's name for it now (its level), NULL: name */
    int (*context)(char *b, size_t n);          /* the message line's left: what it has open or selected ("Bass 1 ·
                                                   Bass Loop 3 · bar 9–13"); 0: nothing to say */
    const char *const *help;                    /* Help's "This view": pairs (control, what it does: touch and
                                                   hardware), NULL-ended; plain ASCII (the fonts lack typography). A
                                                   term "=..." titles the page, "#..." is a heading over what follows */
    const char *const *(*help_now)(void);       /* the pairs for its current level / tab / state (NULL: help) */
    /* drawing less (the MPC's CPU): */
    int (*ph_rect)(int *r);                     /* the playhead's rectangle as draw draws it now (x0, y0, x1, y1), 0:
                                                   none on screen. A view with it moves its playhead by redrawing only
                                                   the columns it leaves and enters (ui_draw_playhead) */
    int (*damage)(int (*r)[4], int max);        /* the rectangles of its pane that changed since it was last drawn whole
                                                   or last asked (up to max; -1: the whole pane), and from now on what
                                                   is drawn is the current state. A view with it says what changed with
                                                   ui_dirty_view instead of model_dirty, and its inputs change nothing
                                                   outside its pane but the message line, action row and Q-Links */
};

/* Help's pairs for a view's state, put together from NULL-ended parts (a view's help_now): out holds 2 * max + 1 */
static const char *const *help_join(const char **out, int max, const char *const *const *parts) {
    int n = 0;
    for (int p = 0; parts[p]; p++)
        for (int i = 0; parts[p][i] && n < 2 * max; i += 2) { out[n++] = parts[p][i]; out[n++] = parts[p][i + 1]; }
    out[n] = NULL;
    return out;
}

static int ui_region_on;   /* ui.c: a region redraw is drawing (ui_draw_region); a view's damage state stays as it is */

/* frame services for views (ui.c) */
static void ui_go(const struct viewdef *v);      /* open in its pane, focus it, remember where we came from */
static void ui_replace(const struct viewdef *v); /* in its pane in place of what is there: no history step, focus kept */
static int ui_focused_is(const struct viewdef *v);
static void ui_full_height(int on);             /* the whole panes area for a moment (1) / the layout back (0) */
static void ui_flash(const char *msg);          /* a refused action: a short message in the status bar */
static int ui_nviews(void);                     /* the views of the switcher / Home, in order */
static const struct viewdef *ui_view_at(int i);
static int ui_view_shown(const struct viewdef *v);   /* 2: the focused pane's view (under an overlay too), 1: in a pane */
static void ui_back(void);                      /* -, as the key */
static int ui_overlay_is(const struct viewdef *v);   /* it is open over both panes (Home, Settings) */
static void ui_help_open(void);
static void ui_dirty_view(const struct viewdef *v);   /* its pane changed: its damage (else the whole frame) is drawn */
static void ui_dirty_pane(const struct viewdef *v);   /* its pane changed: the pane is drawn again (not the frame) */
static int ui_view_clear(const struct viewdef *v);    /* in its pane, on screen, nothing covers it */
/* Erase / Delete ask first (Settings > Confirm deleting): the question, the key that asked (a second
 * press confirms) and what to do then; asks only when the setting is on, else does it at once */
enum { UIC_ERASE, UIC_DELETE };
static void ui_confirm(const char *question, int key, void (*fn)(void));
