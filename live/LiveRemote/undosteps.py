# undosteps: Undo / Redo that match what the user did on the MPC, with names.
#
# How Live groups changes (Live 12.4.16): everything a script changes goes into Live's current
# undo step until something commits it. song.begin_undo_step() commits the current step and starts a new one;
# end_undo_step() does not commit (what follows still joins). So a script that never begins a step lets every
# change pile into one step (six mixer and mute changes would be undone at once, named after one of them). Live's
# browser load (load_item) always makes a step of its own. Parameter gestures (begin_gesture / end_gesture) are for
# automation only: they do not separate undo steps.
#
# Ticks matter too (a tick = one update_display): changes made after a
# begin_undo_step in the same tick are committed at the end of that tick, and a second begin in a tick that already
# changed something after a begin does not commit (the two join). A begin..end bracket closed within its tick stays
# open for changes of later ticks. So the journal:
#   - starts every MPC step at the start of a tick's changes: at most one step boundary per tick (a command that
#     would start another step in the same tick waits for the next tick: __init__ queues it);
#   - a discrete action (a key toggle, a load, a clip or track edit): seal (begin + end, nothing inside: commits
#     whatever is pending), then the action; Live commits it at the end of the tick, alone;
#   - a continuous gesture (a Q-Link or touch turn, a note edit): begin, its first changes, end at the end of the
#     tick (the bracket stays open for the gesture's later changes, made in later ticks), seal when it ends: the
#     control released (touch), another gesture or action starts, or it rests IDLE seconds (a Q-Link without touch
#     sensing, the wheel).
# Each such step is an entry: its name and what it changed (a diff of two snapshots of what the script can see).
#
# Live's history is one, shared with the Mac. Live has no names or ids for its steps, so the name of an undo is
# decided after Live has undone it: the entry whose observed values went back from "after" to "before" is the step
# that was undone (entries above it were never real steps of Live's and go). None does: the step came from the Mac
# (or changed nothing the script can see): "(in Live)", with the change observed when there is one. Limits: a Mac
# edit made while an MPC gesture is still open can join its step (Live's own UI commits its own steps, so this
# needs a change during the gesture's few hundred milliseconds); a Mac step that changes exactly what an MPC step
# changed, in the same direction, is taken for it.
#
# One MPC Undo / Redo is exactly one Live step, always: a take's loop passes, a load into a new track, an automation
# pass are undone step by step as in Live. An entry that Live made in several steps (a take, a load into a new track)
# names each of its steps and stays until all of them are undone (redone). The one exception is Live's history never
# left with a track at No Input: an Undo / Redo that reaches an automation pass's input steps goes on past those pure
# input-routing steps in the same direction (recording.AutoPass.watch), no further.
#
# What an entry observes is scoped: each action reads only the keys it can change (a mute toggle that track's mute, a
# Q-Link turn that parameter, a note edit that clip's notes, a track add / delete the track list), through readers
# ({key: (label, value)}); an action the script has no readers for reads the whole Set (snapshot). An undo reads the
# keys of the latest entries around Live's step: the entry whose keys went back is the one undone; a change none of
# them explains is "(in Live)" (a Mac step, or one the script does not read).
#
# Lines:  UN <undo|redo> <text>    after an undo / redo: the entry's name, "(in Live): <change>", "(in Live)",
#                                  or "nothing to undo / redo"
#         UC <can undo> <can redo>
# Plain ASCII: the MPC's fonts have no typographic marks.
import time

IDLE = 0.5          # seconds without a change that end a gesture (no touch held; Live ticks ~0.1 s apart, jittery)
HELD_MAX = 8.0      # a touch held this long without a change ends too: its release may have been lost (UDP), and an
                    # open step would take every later edit with it (one MPC Undo undoing more than the last action)
MAX_ENTRIES = 64
CANDIDATES = 4      # entries whose keys an undo / redo reads (the latest of the stack: the step undone is one of them)
NOTE_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def _s(p):
    try:
        return p.str_for_value(p.value)
    except Exception:  # noqa: BLE001
        return "%.2f" % p.value


def note_name(p):
    return "%s%d" % (NOTE_NAMES[p % 12], p // 12 - 2)   # Live's octave numbering (C3 = 60)


def bbs(beats):
    """a clip position as Live shows it: bar.beat.sixteenth from 1 (4/4)"""
    b = max(0.0, beats)
    return "%d.%d.%d" % (int(b // 4) + 1, int(b % 4) + 1, int(round((b % 1) * 4)) % 4 + 1)


def _clip_sig(c):
    return (round(c.start_time, 4), round(c.end_time, 4), c.name, c.color & 0xFFFFFF, bool(c.muted), bool(c.looping),
            round(c.loop_start, 4), round(c.loop_end, 4), round(c.start_marker, 4))


def notes_value(clip):
    """the notes of a clip as a hashable value: (pitch, start, duration, velocity, mute) in time order"""
    try:
        ns = clip.get_notes_extended(0, 128, -10000.0, 100000.0)
    except Exception:  # noqa: BLE001
        return ()
    return tuple(sorted((n.pitch, round(n.start_time, 4), round(n.duration, 4), int(n.velocity), bool(n.mute)) for n in ns))


def warp_value(clip):
    try:
        return tuple((round(m.beat_time, 4), round(m.sample_time, 5)) for m in clip.warp_markers)
    except Exception:  # noqa: BLE001
        return ()


def _devices_deep(container, depth=0):
    for d in getattr(container, "devices", []):
        yield d
        if depth < 3 and getattr(d, "can_have_chains", False):
            for ch in d.chains:
                for x in _devices_deep(ch, depth + 1):
                    yield x


def snapshot(song, extra=None, track=None):
    """{key: (label, shown value)}: what an undo step can change and the script can see. extra: more of it for the
    action at hand (the notes of the clip being edited, a parameter on another track)"""
    out = {("tempo",): ("Tempo", "%.2f BPM" % song.tempo),
           ("sig",): ("Time signature", "%d/%d" % (song.signature_numerator, song.signature_denominator)),
           ("loop",): ("Loop", "%s %.2f-%.2f" % ("on" if song.loop else "off", song.loop_start, song.loop_start + song.loop_length)),
           ("scenes",): ("Scenes", str(len(song.scenes))),
           ("tracks",): ("Tracks", tuple(t.name for t in list(song.tracks) + list(song.return_tracks)))}
    try:
        out[("scale",)] = ("Scale", "%s %s" % (NOTE_NAMES[int(song.root_note) % 12], song.scale_name))
    except Exception:  # noqa: BLE001 - before Live 12
        pass
    try:
        out[("cues",)] = ("Locators", tuple(round(q.time, 3) for q in song.cue_points))
    except Exception:  # noqa: BLE001
        pass
    for i, t in enumerate(list(song.tracks) + list(song.return_tracks)):
        n = t.name
        out[("color", i)] = ("%s: Colour" % n, "%06x" % (t.color & 0xFFFFFF))
        for attr, label in (("mute", "Mute"), ("solo", "Solo")):
            out[(attr, i)] = ("%s: %s" % (n, label), "on" if getattr(t, attr) else "off")
        if getattr(t, "can_be_armed", False):
            out[("arm", i)] = ("%s: Arm" % n, "on" if t.arm else "off")
        m = t.mixer_device
        out[("vol", i)] = ("%s: Volume" % n, _s(m.volume))
        out[("pan", i)] = ("%s: Pan" % n, _s(m.panning))
        for k, sp in enumerate(m.sends):
            out[("send", i, k)] = ("%s: Send %s" % (n, chr(65 + k)), _s(sp))
        out[("devices", i)] = ("%s: Devices" % n, tuple(d.name for d in t.devices))
        try:
            out[("clips", i)] = ("%s: Clips" % n, tuple(_clip_sig(c) for c in t.arrangement_clips))
        except Exception:  # noqa: BLE001 - return tracks have none
            pass
    t = track if track is not None else song.view.selected_track   # the MPC's track (its devices' parameters)
    seen = set()
    for d in _devices_deep(t):
        for pi, p in enumerate(d.parameters):
            k = ("param", id(d), pi)
            if k not in seen:
                seen.add(k)
                out[k] = ("%s: %s" % (d.name, p.name), _s(p))
    if extra:
        out.update(extra)
    return out


# ---- readers: what one action can change ({key: (label, value)}); keys name Live's objects by pointer ----
def _ptr(o):
    return getattr(o, "_live_ptr", None) or id(o)


def track_attr(t, attr, label):
    """a track's mute / solo / arm"""
    def read():
        return {(attr, _ptr(t)): ("%s: %s" % (t.name, label), "on" if getattr(t, attr) else "off")}
    return read


def track_color(t):
    def read():
        return {("color", _ptr(t)): ("%s: Colour" % t.name, "%06x" % (t.color & 0xFFFFFF))}
    return read


def track_clips(t):
    def read():
        try:
            return {("clips", _ptr(t)): ("%s: Clips" % t.name, tuple(_clip_sig(c) for c in t.arrangement_clips))}
        except Exception:  # noqa: BLE001 - a group or return track has none
            return {}
    return read


def track_devices(t):
    def read():
        return {("devices", _ptr(t)): ("%s: Devices" % t.name, tuple(d.name for d in t.devices))}
    return read


def track_routing(t):
    def read():
        out = []
        for a in ("input_routing_type", "input_routing_channel", "output_routing_type", "output_routing_channel"):
            try:
                out.append(getattr(t, a).display_name)
            except Exception:  # noqa: BLE001
                out.append(None)
        return {("routing", _ptr(t)): ("%s: Routing" % t.name, tuple(out))}
    return read


def device_params(d):
    """every parameter of one device (its On, its options as parameters)"""
    def read():
        return {("param", _ptr(p)): ("%s: %s" % (d.name, p.name), _s(p)) for p in d.parameters}
    return read


def param(p, label):
    """one parameter (a Q-Link or fader turn): keyed by the parameter"""
    def read():
        return {("param", _ptr(p)): (label, _s(p))} if p is not None else {}
    return read


def song_value(song, kind):
    """one of the Set's own values: tempo, sig, loop, scale, cues, tracks (the track list)"""
    def read():
        if kind == "tempo":
            return {("tempo",): ("Tempo", "%.2f BPM" % song.tempo)}
        if kind == "sig":
            return {("sig",): ("Time signature", "%d/%d" % (song.signature_numerator, song.signature_denominator))}
        if kind == "loop":
            return {("loop",): ("Loop", "%s %.2f-%.2f" % ("on" if song.loop else "off", song.loop_start,
                                                         song.loop_start + song.loop_length))}
        if kind == "scale":
            return {("scale",): ("Scale", "%s %s" % (NOTE_NAMES[int(song.root_note) % 12], song.scale_name))}
        if kind == "cues":
            return {("cues",): ("Locators", tuple(round(q.time, 3) for q in song.cue_points))}
        if kind == "tracks":
            return {("tracks",): ("Tracks", tuple(t.name for t in list(song.tracks) + list(song.return_tracks)))}
        return {}
    return read


def diff(before, after):
    """{key: (label, before, after)} of what changed (a key that went: after None; a new key: before None)"""
    out = {}
    for k, (label, v) in after.items():
        b = before.get(k)
        if b is None:
            out[k] = (label, None, v)
        elif b[1] != v:
            out[k] = (label, b[1], v)
    for k, (label, v) in before.items():
        if k not in after:
            out[k] = (label, v, None)
    return out


def _describe_notes(label, b, a):
    b, a = b or (), a or ()
    track = label.split(": Notes")[0]
    if len(a) > len(b):
        n = len(a) - len(b)
        return "%s: %s" % (track, "1 note added" if n == 1 else "%d notes added" % n)
    if len(a) < len(b):
        n = len(b) - len(a)
        return "%s: %s" % (track, "1 note deleted" if n == 1 else "%d notes deleted" % n)
    changed = [(x, y) for x, y in zip(b, a) if x != y]
    gone = [x for x in b if x not in a]
    new = [y for y in a if y not in b]
    if len(gone) == 1 and len(new) == 1:
        x, y = gone[0], new[0]
        if x[0] != y[0]:
            return "%s: Note %s to %s" % (track, note_name(x[0]), note_name(y[0]))
        if x[1] != y[1]:
            return "%s: Note %s moved to %s" % (track, note_name(x[0]), bbs(y[1]))
        if x[2] != y[2]:
            return "%s: Note %s length" % (track, note_name(x[0]))
        if x[3] != y[3]:
            return "%s: Note %s velocity %d to %d" % (track, note_name(x[0]), x[3], y[3])
        return "%s: Note %s" % (track, note_name(x[0]))
    return "%s: %d notes edited" % (track, max(len(gone), len(changed), 1))


def _describe_clips(label, b, a):
    b, a = b or (), a or ()
    track = label.split(": Clips")[0]
    if len(a) > len(b):
        return "%s: clip added" % track if len(a) - len(b) == 1 else "%s: %d clips added" % (track, len(a) - len(b))
    if len(a) < len(b):
        return "%s: clip deleted" % track if len(b) - len(a) == 1 else "%s: %d clips deleted" % (track, len(b) - len(a))
    return "%s: clip edited" % track


def _describe_list(label, b, a):
    b, a = list(b or ()), list(a or ())
    added = [x for x in a if x not in b]
    gone = [x for x in b if x not in a]
    if added and not gone:
        return "%s: %s added" % (label.split(":")[0], added[0]) if ":" in label else "%s added" % added[0]
    if gone and not added:
        return "%s: %s removed" % (label.split(":")[0], gone[0]) if ":" in label else "%s removed" % gone[0]
    if added and gone:
        return "%s: %s to %s" % (label.split(":")[0], gone[0], added[0]) if ":" in label else "%s to %s" % (gone[0], added[0])
    return "%s changed" % label


def describe_change(k, label, b, a):
    kind = k[0]
    if kind == "notes":
        return _describe_notes(label, b, a)
    if kind == "clips":
        return _describe_clips(label, b, a)
    if kind in ("devices", "tracks"):
        return _describe_list(label, b, a)
    if kind in ("cues", "warp", "tracknotes", "slots", "scenelist"):
        return "%s changed" % label
    if b is None:
        return "%s added" % label
    if a is None:
        return "%s removed" % label
    return "%s %s to %s" % (label, b, a)


def describe(before, after, prefer=None):
    """the change between two snapshots in words: the preferred key's when it changed, else the first change"""
    d = diff(before, after)
    if not d:
        return "(in Live)"
    k = prefer if prefer in d else next(iter(d))
    label, b, a = d[k]
    return describe_change(k, label, b, a)


def can_line(song):
    """UC <can undo> <can redo>: what the status bar's Undo / Redo can do now"""
    return "UC %d %d" % (bool(song.can_undo), bool(song.can_redo))


def reader_set(readers):
    """a list of readers from a reader, a list of them, or None"""
    if readers is None:
        return []
    return list(readers) if isinstance(readers, (list, tuple)) else [readers]


class Entry(object):
    """an MPC step: its name, its readers and what they saw change ({key: (label, before, after)}). multi: Live made it
    in several steps (a take's passes, a load into a new track): each Live step of it is named after it and it stays
    until all of them are undone (redone). blind: a step whose change the script cannot read (an automation pass's
    recording). walk(undo): after its step, Live's history is carried on by the walk (an automation pass's inputs)"""
    def __init__(self, name, change, readers=None, multi=False):
        self.name = name
        self.change = change
        self.readers = reader_set(readers)
        self.multi = multi
        self.blind = False
        self.walk = None
        self.keys = set(change)   # what its steps change (a walked entry: what its readers read)
        self.after_undo = None    # (undo) -> None: called once Live's step of it was undone (True) / redone (False)

    @property
    def parts(self):   # (tests, older callers) what it changed
        return [self.change] if self.change else []


class Journal(object):
    def __init__(self, song, log, clock=time.time):
        self._song = song
        self._log = log
        self._clock = clock
        self.undos, self.redos = [], []
        self._open = None     # the open gesture: dict(key, name, before, readers, prefer, t)
        self.held = set()     # controls held (touch): the open gesture does not end by itself
        self._held_t = 0.0    # when a touch began
        self.used = False     # this tick changed something: no other step may begin in it (see the top)
        self._bracket = False  # a gesture's first tick: its begin_undo_step waits for the end of the tick
        self.track = None      # () -> the MPC's selected track (the script sets it): whose device parameters are read
        self.settle = False    # set by an action whose result Live applies after the tick (an unwarped audio clip's
                               # new length, a tick or more later): its entry is made once Live shows it
        self._late = None      # (name, before, readers, prefer, multi, the reading at its end, time)
        self._undoing = None   # an undo / redo whose result Live shows only after the tick: (op, before, readers, time)
        self.out = []          # lines for the MPC made at the start of a tick (such an undo's name)
        self.reads = 0         # keys read (tests, measurements)
        self.pinned = None     # the key of a gesture that stays open until unpinned (an extension tool's session,
                               # xsession.py: every write of its results is one step, however long it lasts)

    # ---- Live's steps ----
    def seal(self):
        """commit Live's pending step: what follows is a step of its own"""
        try:
            self._song.begin_undo_step()
            self._song.end_undo_step()
        except Exception as e:  # noqa: BLE001
            self._log("undo seal: %r" % (e,))

    def _whole(self):
        """the reader of an action the script has no readers for: the whole Set (snapshot)"""
        return snapshot(self._song, None, self.track() if self.track is not None else None)

    def readers(self, readers):
        """the list of readers to use: none given (None): the whole Set"""
        return reader_set(readers) if readers is not None else [self._whole]

    def read(self, readers):
        """{key: (label, value)} of these readers (None: the whole Set)"""
        try:
            out = {}
            for r in self.readers(readers):
                try:
                    out.update(r() or {})
                except Exception:  # noqa: BLE001 - what it reads is gone: nothing
                    if r == self._whole:
                        raise
            self.reads += len(out)
            return out
        except Exception as e:  # noqa: BLE001
            self._log("undo read: %r" % (e,))
            return None

    def snap(self, readers=None):
        return self.read(readers)

    def _push(self, name, change, readers, prefer=None, multi=False):
        if not change:
            return None   # nothing changed that the script reads: Live made no step of it either
        if prefer is not None and prefer in change:
            change = dict(sorted(change.items(), key=lambda kv: kv[0] != prefer))
        if callable(name):
            name = name()
        if not name:
            k, (label, b, a) = next(iter(change.items()))
            name = describe_change(k, label, b, a)
        e = Entry(name, change, self.readers(readers), multi)
        self._append(e)
        return e

    def _append(self, e):
        self.undos.append(e)
        del self.undos[:-MAX_ENTRIES]
        self.redos = []   # a new step: Live's redo is gone too

    # ---- ticks ----
    def new_tick(self, now=None):
        """at the start of a tick, before its commands: a gesture that rests ends here; an action Live finished after
        its tick gets what Live made of it (so its undo is recognised and named)"""
        self.used = False
        if self._undoing is not None:
            op, before, readers, t0, quiet = self._undoing
            after = self.read(readers)
            late = self._clock() - t0
            if after is None or late > 1.5 or (diff(before, after) and (late > 0.35 or self._which(op == "undo", before, after) >= 0)):
                self._undoing = None   # (a change no entry explains waits a few ticks: Live may still be settling it)
                lines = self._named(op, before, after)
                if not quiet:
                    self.out.extend(lines)
        if self._late is not None:
            name, before, readers, prefer, multi, stale, t0 = self._late
            cur = self.read(readers)
            if cur is None or stale is None or diff(stale, cur) or self._clock() - t0 > 1.5:
                self._late = None
                self._finish(name, before, cur, readers, prefer, multi)
        self.tick(now)

    def _flush_late(self):
        if self._late is not None:
            name, before, readers, prefer, multi, _stale, _t0 = self._late
            self._late = None
            self._finish(name, before, self.read(readers), readers, prefer, multi)

    def end_tick(self):
        if self._bracket:
            self._bracket = False
            try:
                self._song.end_undo_step()
            except Exception as e:  # noqa: BLE001
                self._log("undo end: %r" % (e,))

    def starts_step(self, kind, key=None):
        """whether a command would begin a new Live step: then it must be the first change of its tick"""
        if kind == "action":
            return True
        if kind == "gesture":
            g = self._open
            return g is None or (g["key"] != key and not self.held)
        return kind == "undo"

    # ---- what the MPC does ----
    def action(self, name, run, extra=None, prefer=None, steps=None, quiet=False, after_undo=None):
        """a discrete action as one entry. extra: its readers (what it can change; None: the whole Set). steps: Live
        makes it in several steps (run(mark) calls mark() between them, e.g. after creating a track and before loading
        into it): one entry, each of its Live steps undone by one Undo. name: text, a callable (asked after the
        action) or None (the change observed). quiet: Live makes a step even when nothing the readers see changes
        (a plug-in's state loaded: its parameters may look the same): then a blind entry of that name. after_undo:
        called when its step is undone / redone (what the script keeps about it follows)."""
        self.close()
        self._flush_late()
        before = self.read(extra)
        self.seal()
        self.used = True
        self.settle = False
        try:
            return run(lambda: None) if steps else run()
        finally:
            if self.settle:
                self._late = (name, before, extra, prefer, bool(steps), self.read(extra), self._clock())
            else:
                after = self.read(extra)
                e = self._finish(name, before, after, extra, prefer, bool(steps))
                if e is None and quiet and before is not None and after is not None:
                    e = Entry(name() if callable(name) else name, {})
                    e.blind = True
                    self._append(e)
                if e is not None:
                    e.after_undo = after_undo
            self.settle = False

    def _finish(self, name, before, after, readers, prefer, multi=False):
        if before is None or after is None:
            return None
        return self._push(name, diff(before, after), readers, prefer, multi)

    def gesture(self, key, run, extra=None, name=None, prefer=None):
        """one change of a continuous gesture: joins the open one with the same key (or any, while a control is
        held), else ends that and opens a new one"""
        g = self._open
        if g is not None and g["key"] != key and not self.held:
            self.close()
            g = None
        if g is None:
            self._flush_late()
            before = self.read(extra)
            self.end_tick()
            try:
                self._song.begin_undo_step()   # commits what is pending; ended at the end of this tick
                self._bracket = True
            except Exception as e:  # noqa: BLE001
                self._log("undo begin: %r" % (e,))
            g = self._open = dict(key=key, name=name, before=before, readers=self.readers(extra), prefer=prefer,
                                  t=self._clock())
        elif g["key"] != key:   # two controls held together: one gesture, the earlier ones' too
            more = [r for r in self.readers(extra) if r not in g["readers"]]
            if more and g["before"] is not None:
                b = self.read(more)   # read before this change: what the later control's own keys were
                if b is not None:
                    g["before"].update(b)
            g["readers"] = g["readers"] + more
            g["prefer"] = None
        self.used = True
        g["t"] = self._clock()
        return run()

    def pin(self, key):
        """the open gesture (with this key) stays open: no rest, release or held time ends it, only close()"""
        if self._open is not None and self._open["key"] == key:
            self.pinned = key

    def unpin(self):
        self.pinned = None

    def hold(self, control, on):
        """a control touched / released (Q-Link touch, a finger on a fader): its gesture lasts while held"""
        if on:
            self.held.add(control)
            self._held_t = self._clock()
        else:
            self.held.discard(control)
            if not self.held and self._open is not None and self._open["key"] != self.pinned:
                self.close()   # (a pinned gesture, an extension tool's session, ends only by close())

    def close(self):
        """end the open gesture: its changes are one step"""
        g, self._open = self._open, None
        if g is None:
            return
        if self.pinned == g["key"]:
            self.pinned = None
        self.end_tick()
        self.seal()
        after = self.read(g["readers"])
        if g["before"] is None or after is None:
            return
        self._push(g["name"], diff(g["before"], after), g["readers"], g["prefer"])

    def tick(self, now=None):
        g = self._open
        now = now if now is not None else self._clock()
        if g is not None and self.pinned == g["key"]:
            return   # an extension tool's session: open until it is applied or cancelled
        if self.held and now - max(self._held_t, g["t"] if g is not None else 0.0) >= HELD_MAX:
            self.held.clear()   # a release that never came
        if g is not None and not self.held and now - g["t"] >= IDLE:
            self.close()

    def record(self, name, before, readers):
        """steps Live made on the MPC's behalf (a take: the clip made for it, then one step per recorded pass), as
        one entry (multi): before is the reading where the take began"""
        self.seal()
        after = self.read(readers)
        if before is None or after is None:
            return None
        return self._push(name, diff(before, after), readers, multi=True)

    def blind(self, name):
        """a step Live made whose change the script cannot read (an automation pass's recording: Live's arrangement
        automation has no API): an Undo / Redo that changes none of the keys read, while this entry is the latest, is
        this one"""
        self.close()
        self.seal()
        e = Entry(name, {})
        e.blind = True
        self._append(e)
        return e

    def walked(self, name, readers, walk):
        """steps a walk carries Live's history past (an automation pass's input steps: never a track left at No
        Input): an Undo / Redo that changes the readers' keys is this entry's, and walk(undo) carries it on"""
        e = Entry(name, {}, self.readers(readers))
        e.walk = walk
        e.keys = set(self.read(readers) or {})
        self.undos.append(e)
        del self.undos[:-MAX_ENTRIES]
        return e

    # ---- undo / redo ----
    @staticmethod
    def _moved(e, before, after, undo):
        """whether Live's step just done is one of this entry's"""
        if e.blind:
            return False
        if e.walk is not None or e.multi:   # any change of its keys
            return any(before.get(k) != after.get(k) for k in e.keys)
        frm, to = (2, 1) if undo else (1, 2)
        return any(before.get(k, (None, None))[1] == v[frm] and after.get(k, (None, None))[1] == v[to] and v[frm] != v[to]
                   for k, v in e.change.items())

    def run(self, op, quiet=False):
        """undo / redo exactly one Live step; the line naming it (quiet: none, also when it is named later: an
        extension tool's Cancel, which the MPC reports itself)"""
        self.close()
        self._flush_late()
        s = self._song
        if not (s.can_undo if op == "undo" else s.can_redo):
            return ["UN %s nothing to %s" % (op, op)]
        undo = op == "undo"
        self.used = True
        stack = self.undos if undo else self.redos
        if self._undoing is not None:   # the previous one's name first
            prev = self._undoing
            self._undoing = None
            lines = self._named(prev[0], prev[1], self.read(prev[2]))
            if not prev[4]:
                self.out.extend(lines)
        readers = []
        for e in stack[-CANDIDATES:]:
            for r in e.readers:
                if r not in readers:
                    readers.append(r)
        if not readers:
            readers = [lambda: {}]   # nothing to read (blind entries only): not the whole Set
        before = self.read(readers)
        (s.undo if undo else s.redo)()
        after = self.read(readers)
        if before is not None and after is not None and not (stack and self._quiet(stack[-1], after, undo)) and \
                (not diff(before, after) or self._which(undo, before, after) < 0):
            # Live shows (all of) it later: an unwarped clip's length, a clip's notes (its other keys may change at
            # once): named in a later tick, once an entry's keys went back (or it is "(in Live)" after all)
            self._undoing = (op, before, readers, self._clock(), quiet)
            return []
        lines = self._named(op, before, after)
        return [] if quiet else lines

    def _which(self, undo, before, after):
        """the index of the entry (of the latest CANDIDATES) whose keys went back, -1: none"""
        stack = self.undos if undo else self.redos
        for i in range(len(stack) - 1, max(-1, len(stack) - 1 - CANDIDATES), -1):
            if self._moved(stack[i], before, after, undo):
                return i
        return -1

    def _named(self, op, before, after):
        """the UN line of the one Live step just undone / redone (before / after: the candidates' keys around it)"""
        undo = op == "undo"
        stack, other = (self.undos, self.redos) if undo else (self.redos, self.undos)
        if before is None or after is None:
            return ["UN %s (in Live)" % op]
        idx = -1
        for i in range(len(stack) - 1, max(-1, len(stack) - 1 - CANDIDATES), -1):
            if self._moved(stack[i], before, after, undo):
                idx = i
                break
        changed = bool(diff(before, after))
        if idx < 0 and not changed and stack and self._quiet(stack[-1], after, undo):   # a step the script cannot see
            idx = len(stack) - 1   # of the latest entry (blind, or a take's quiet step)
        if idx < 0:
            return ["UN %s (in Live)" % op]
        e = stack[idx]
        del stack[idx + 1:]   # entries above it were never Live's steps (nothing changed, or already gone)
        if e.walk is not None:
            try:
                e.walk(undo)   # past the pure input steps, in the same direction
            except Exception as ex:  # noqa: BLE001
                self._log("undo walk: %r" % (ex,))
        if e.multi and not self._complete(e, undo):   # more of its Live steps left: it stays, and can be redone
            if e not in other:
                other.append(e)
            return ["UN %s %s" % (op, e.name)]
        if e.after_undo is not None:
            try:
                e.after_undo(undo)
            except Exception as ex:  # noqa: BLE001
                self._log("undo hook: %r" % (ex,))
        stack.remove(e)
        if e not in other:
            other.append(e)
        return ["UN %s %s" % (op, e.name)]

    @staticmethod
    def _quiet(e, now=None, undo=True):
        """an entry whose Live steps may change nothing the script reads: a blind one, or a take already undone
        (redone) in part (Live's step without visible change in it, a pass that recorded what was there): such a step
        of Live's is its. A take still whole is not (a Mac step after it comes first: "(in Live)")"""
        if e.blind:
            return True
        if not e.multi or now is None:
            return False
        i = 2 if undo else 1
        return any(now.get(k, (None, None))[1] != v[i] for k, v in e.change.items())

    def _complete(self, e, undo):
        """a multi entry's keys are back where it began (undo) / ended (redo)"""
        now = self.read(e.readers)
        if now is None:
            return True
        i = 1 if undo else 2
        return all(now.get(k, (None, None))[1] == v[i] for k, v in e.change.items())
