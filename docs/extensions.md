# Live Remote extensions

Extensions add tools to Live Remote: code that runs on the MPC, inside `lrmpc`, and contributes to an **extension
point** (Transform, Generate, Pad mode, Perform, Page). An extension declares what it offers; Live Remote builds the
whole UI for it (screen, Q-Link banks, lists, switches, buttons) and does every write to Live, as one named undo step.
An extension never owns a key, never changes the hardware mapping and never talks to Live itself.

The interface is the C header [`extensions/lrx.h`](../extensions/lrx.h) (**LRX**, ABI version 1). Live Remote's own
MIDI Tools ([`extensions/miditools`](../extensions/miditools/miditools.c)) are built through it like any other
extension.

## 1. Building and installing
- An extension is a shared object for the MPC (armv7 hard-float, glibc 2.31) that exports one function:
  ```c
  const lrx_extension *lrx_entry(const lrx_host *host);
  ```
- Build it with `extensions/build.sh OUT.so SOURCE...` (C or C++; the zig toolchain of `mpc/build.sh`; C++ is linked
  with its standard library statically, so nothing beyond glibc is needed on the MPC).
- Install: copy `OUT.so` to `/data/liveremote/ext/` on the MPC and start Live Remote again. Extensions load in the
  order of their file names, after the built-in MIDI Tools.
- What did not load (a wrong ABI version, a manifest that does not validate, a missing symbol) is listed under the
  tools in the Transform and Generate tabs, with the reason.
- An extension that crashed or hung `lrmpc` while its code ran is named in `/data/liveremote/ext/disabled` and is not
  loaded again until its line is removed.

## 2. The manifest
`lrx_entry` returns a static `lrx_extension`:

| Field | Meaning |
|---|---|
| `abi` | `LRX_ABI` of the header the extension was built with; the host loads only its own version |
| `size` | `sizeof(lrx_extension)` |
| `id` | unique and stable, reverse-domain style (`org.example.tools`); its state is kept under it |
| `name`, `version`, `author` | shown as the heading of its tools |
| `tools`, `ntools` | its tools (up to 64) |
| `unload` | optional, called once before `lrmpc` ends |

Each **tool** (`lrx_tool`) names its extension point, its parameters and its functions:

| Field | Meaning |
|---|---|
| `id`, `name`, `info` | stable id; the list's and the undo step's name ("Transform: Strum"); one line under it |
| `point` | `LRX_TRANSFORM`, `LRX_GENERATE`, `LRX_PADS`, `LRX_PERFORM` or `LRX_PAGE` |
| `flags` | `LRX_T_RANDOM` (uses the seed: the host offers Re-roll), `LRX_T_NEEDS_NOTES`, `LRX_T_OWN_PAGE` (its own page in place of the cells) |
| `params`, `nparams` | its parameters, declared (below); up to 64 |
| `create`, `destroy` | optional: an instance per use of the tool |
| `run` | Transform / Generate: compute the notes |
| `format` | optional: a value as text |
| `button` | optional: a button parameter pressed (may set other values; returns 1 to run again) |
| `visible` | optional: whether a parameter is shown now (a mode hides what does not apply) |
| `title` | optional: the undo step's name after the point ("Melody Gen: Bass") |
| `status` | optional: one line of state under the tool's name ("Progression 2 of 5") |
| `pads`, `perform`, `page` | the other points' functions |
| `applied` | optional: the result was applied, with the notes as written (a tool may keep a history); not called on Cancel |
| `next` | optional (a Generate page): Keep + Next goes on in a duplicate: set up the next roll (the seed is new already) |

## 3. Parameters
Declared, never drawn by the extension (`lrx_param`): `id` (stable: stored values name it), `name`, `kind`, `min`,
`max`, `def`, `step`, `unit`, `items` / `nitems` (lists), `flags`, `bank`.

| Kind | Value | On the MPC |
|---|---|---|
| `LRX_RANGE` | `min` .. `max`, resolution `step` | a dial; a Q-Link turns it (one detent: one step or 1/200 of the range); a drag on the cell |
| `LRX_LIST` | the index of `items` | the entry between arrows; three Q-Link detents a step; a tap steps it |
| `LRX_TOGGLE` | 0 / 1 | a switch; a tap |
| `LRX_BUTTON` | none | a button; a tap, or a touch on its Q-Link, calls `button()` |

Flags: `LRX_P_BIPOLAR` (drawn from the middle), `LRX_P_EXP` (exponential turns), `LRX_P_NOTE` (shown as a note name),
`LRX_P_BEATS` (shown as a note value: 1/16, 1/8T, 1 bar), `LRX_P_HIDDEN`, `LRX_P_RESEED` (a change is a new roll),
`LRX_P_PER_SET` (the value belongs to the open Set: kept in the Set's state, e.g. a drum note mapping).
Consecutive shown parameters with the same `bank` name share a Q-Link bank of four; Erase + a Q-Link sets the
default. The host remembers each tool's values on the MPC (`extdata/params.conf`; `LRX_P_PER_SET` ones in the Set's
state) and opens it with them next time.

## 4. Extension points

### Transform (built)
Notes in, notes out. The input is the selected notes of the open MIDI clip, else all of them; the result replaces
them. The context (`lrx_context`) carries the clip's length and loop, the span the tool works on (`range_start` ..
`range_end`: the selected notes' span, else the loop), the piano roll's grid, the tempo and time signature, the Set's
scale (root, intervals, name, whether Scale Mode is on), the track (name, colour, whether it holds a Drum Rack),
the seed and the parameter values.
- Every note carries all of Live's properties (`lrx_note`: start, duration, pitch, velocity, mute, chance, velocity
  range, release velocity) and `src`, the input note it came from (or -1).
- `run()` returns the number of notes written, or -1 when it cannot work on this input (`status()` then says why;
  the clip stays as it was).
- Where: the Clip view's Transform tab; the Song's and the Session's Transform on a selected MIDI clip.

### Generate (built)
Notes out, into a target: an existing clip (its notes in the target span are replaced: they are `run()`'s input), an
empty Session slot or a time range on a track in the Arrangement (a new clip is made there by the first result). The
context names the target (`target`) and its length; `others` may carry other tracks' notes in the span.
- Where: the Clip view's Generate tab; the Session (a clip, or an empty slot); the Song (a clip, or a time selection).

### Pad mode (defined; not offered yet)
`lrx_pad_ops`: `pad()` gets a pad's press, release or aftertouch with the Pad Bank and returns MIDI messages for the
selected track; `colors()` gives the 16 pads' colours. A pad mode will be chosen like the built-in ones (Drum,
Melody, Track, Launch) and keeps the keys' meanings.

### Perform (defined; not offered yet)
`lrx_perform_ops`: `midi_in()` sees the pads' MIDI on its way to Live and may replace it; `clock()` gets Live's beat,
tempo and play state every frame and returns messages due before `until` (an arpeggiator, a chord memory, a
repeater). Messages go to Live through the "Live Remote" MIDI port.

### Page (built)
An extension's own page over both panes (as Home or Settings), drawn entirely by the extension. `lrx_page_ops`:
- `draw(inst, canvas)`: the whole region (1280 x 584, the panes area), when it is shown, after an input, and when
  `needs_draw()` says something changed by itself; `tick()` runs every frame while shown.
- The canvas (`lrx_canvas`, its `size` covers the fields): `px` / `stride` (write pixels directly), `fill()` (a
  rectangle, blended by its alpha), `image()` (an `lrx_image`: ARGB32, or RLE runs of RGB565, alpha and count, which
  keeps converted artwork small), `text_box()` (text in the screen's fonts: the nearest size, light / regular / bold,
  left / centred / right, vertically centred, cut to the box) and `values` (the tool's parameter values).
- Input: `touch()` (region coordinates), `wheel()` and `press()` (1: used), `actions()` / `action()` (the page's own
  buttons on the action row: its tabs, its modes), and the Q-Links as the page's own banks: `banks()`, `slot()` (name,
  value text, position of the arc), `turn()`, `bank_name()`. The keys keep their meaning; nothing outside the page
  changes.
- Host services: `set_value()` (one of the tool's declared parameters) and `command()`: `LRX_CMD_RUN`,
  `LRX_CMD_REROLL`, `LRX_CMD_APPLY`, `LRX_CMD_CANCEL`, `LRX_CMD_CLOSE`, `LRX_CMD_KEEP_NEXT` and `LRX_CMD_KEEP_NEXT_CLIP` (section 5).
- **An `LRX_PAGE` tool** is a tile on Home; - closes its page.
- **A Transform / Generate tool with `LRX_T_OWN_PAGE`** opens its page in place of the parameter cells, from the
  same places (the Clip view's tab, the Session, the Song). The session is the same: `run()` may return -1 until the
  page has chosen what to make (nothing is written until then); when the page changes what it makes it asks the host
  to run again (`LRX_CMD_RUN`, or `LRX_CMD_REROLL` for a new roll), and the result is in Live at once. The action row
  adds Re-roll, Apply and Cancel after the page's own buttons; the wheel press (unless the page takes it) is Apply,
  - is Cancel, leaving the page otherwise asks Apply / Discard; the session's end closes the page.

### What "not offered yet" means
The host loads tools of Pad mode and Perform and checks them now as it will use them (a pad mode needs `pad()` and
`colors()`, a perform tool `midi_in()` or `clock()`; each ops struct's `size` covers its functions),
so an extension built against ABI 1 today loads the same way once they are offered. Until then their tools appear in
no list and none of their functions is called. Further point ideas are listed in design.md, section 19.

## 5. The apply flow (Transform, Generate)
The host owns it; a tool only computes.
1. A tool is picked: the clip as it is (or "no clip") is the original. The tool runs and its result is written into
   Live at once, so it is heard.
2. Every parameter change, Re-roll, button or other tool runs it again; the newest result goes to Live (at most every
   0.1 s while a Q-Link turns).
3. **Apply** keeps it as one step named "Transform: <tool>" / "Generate: <tool>" (or the tool's `title()`).
   **Cancel** takes it back: the notes come back exactly (their ids too), a new clip is deleted. Live keeps writes made
   seconds apart in steps of their own, so the script undoes the session's steps at its end and Apply writes the last
   result once; the MPC shows "Applied" / "Discarded" when that is done.
4. Leaving the tool otherwise asks Apply / Discard (or follows Settings > Leaving unapplied tools); see
   design.md, section 19.
5. **Keep + Next** (a Generate page's own button): Apply, then as a step of its own the clip's time again right after
   it, and the same tool, its page and its state go on in a new session on the clip's copy with a new seed; the
   tool's optional `next()` sets up rolls that are not the seed's (Melody Gen: new chords, a new groove).
   - `LRX_CMD_KEEP_NEXT`, the whole time ("Duplicate time"): every track's clips (and parts of clips) in the span are
     copied right after it, so what plays with the clip goes on with its copy. The span is the clip's, or the
     arrangement loop's when the loop covers the clip (the loop then moves on with it). Live's API cannot insert time:
     nothing later moves and nothing is overwritten; a track with a clip in that place keeps it and gets no copy, and
     the clip's own track must be free there (else: applied, no next clip, the page closes). Session: Live's
     Duplicate Scene ("Session: Duplicate scene"), the new scene right below.
   - `LRX_CMD_KEEP_NEXT_CLIP`, the clip alone ("<track>: Duplicate clip"): at the clip's end, never over another clip;
     a loop on exactly the clip moves on with it. Session: the next free slot below (a new scene right below when
     none is free).
   A playing Session clip hands over to its copy (its scene, or the clip). Undo takes back the copy's result, then
   the duplicate, then the kept result, each in turn.

## 6. State
`lrx_host` offers small persistent blobs per extension (up to 64 KB each), by key:
- `state_read(h, LRX_GLOBAL | LRX_SET, key, buf, cap)` returns the size (0: none);
- `state_write(h, scope, key, data, n)` writes it whole or not at all.

`LRX_GLOBAL` is shared by every Set; `LRX_SET` belongs to the open Live Set, kept on the MPC under a hash of the Set's
file (`/data/liveremote/extdata/<id>/set-<key>/`), never in the Set itself, so saving or not saving the Set is the
user's alone. A Set that is saved under a new file (a first save, Save As) takes the state it had. `changed(h)` tells
the host that a tool's output changed by itself (it runs the open tool again); `message(h, text)` shows a short
message on the MPC.

## 7. Rules
- `run()` is a pure function of its inputs and the extension's state: the same inputs give the same notes;
  randomness comes from `ctx->seed` only.
- It runs on `lrmpc`'s main thread on every change: return within a few milliseconds for a few thousand notes. No
  blocking I/O, threads, network or waiting.
- Memory the host passes is valid during the call; manifest strings must stay valid while loaded.
- Times are beats (quarter notes) in the clip's own time. Text is plain ASCII.
- Compatibility: within an ABI version, structs only grow at the end (their `size` says how much the other side
  has), enums only gain values, nothing changes meaning. An incompatible change is a new `LRX_ABI`.
