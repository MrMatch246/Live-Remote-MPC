# xsession: the script's half of an extension tool's apply flow (Transform / Generate, extensions/lrx.h).
#
# The MPC computes the notes (its extensions run there); the script writes them into Live. One session at a time:
#   xs_begin <sid> <track> clip <start> 0 <policy>          an existing clip (arrangement start, or -(scene + 1))
#   xs_begin <sid> <track> slot <scene> <length> <policy>   a new clip in an empty Session slot, made at the first write
#   xs_begin <sid> <track> range <start> <length> <policy>  a new clip in the arrangement, made at the first write
#                                                    policy (ask, apply, discard): how the session ends if the MPC goes
#                                                    silent (ask: discard)
#   xs_in <sid> <k> <n> <id> <id> ...                part k of n of the input: the ids of the clip's notes the result
#                                                    replaces (none: "-")
#   xs_put <sid> <seq> <k> <n> <note> <note> ...     part k of n of result seq; a note is
#                                                    pitch:start:duration:velocity:mute:chance:velocity range:release
#   xs_commit <sid> <seq> <name>                     Apply: result seq stays, as one undo step named <name>
#   xs_cancel <sid> <name>                           Cancel: the clip back as it was (a created clip deleted)
#   xs_next <sid> <seq> time|clip <name>             Keep + Next: Apply, then as a step of its own the time again
#                                                    right after (time: every track, see _duplicate_time) or the clip
#                                                    alone (clip: see _duplicate); the MPC goes on in the clip's copy
# Answers (state lines):
#   XS <sid> ok <seq>        result seq is in Live
#   XS <sid> held            an MPC command that makes an undo step arrived while the session is open: it waits until
#                            the MPC applies or cancels (so the session stays one step of its own)
#   XS <sid> ending          the end is being made (its steps undone, the duplicate): "done" / "next" follows
#   XS <sid> done apply|discard   the session ended
#   XS <sid> next <start>    Keep + Next: applied, and the clip's copy is at <start> on the same track (arrangement
#                            start, or -(scene + 1))
#   XS <sid> next - busy|gone|failed   applied, no duplicate: a clip is in its place, the clip went, Live refused
#   XS <sid> gone            the session is unknown or its clip went: the MPC closes it
#   XS <sid> failed          Live refused the result (no MIDI clip can be made there): the MPC closes it
#   XS <sid> stale           the input names notes the clip no longer has (the MPC showed an older state): nothing
#                            was written; the MPC reads the clip again
#
# Undo: the writes are made in a journal gesture (undosteps.py), pinned for the session. Live does not keep writes made
# seconds apart in one step, so a session's history is made once, at its end:
#   - one write: it is one step already; Apply names it, Cancel undoes it;
#   - more: the session's steps are undone, one per tick (Live shows an undo of notes a tick later), until the clip is
#     as it was (its notes with their ids, or no clip; at most one undo per write); then Apply writes the last result
#     as one named step, Cancel is done. Should the clip not come back (a change in Live's window between them), Apply
#     replaces the input and whatever the session wrote that is still there, Cancel writes the original back, each as
#     one step; the window's own change stays.
# Either way the MPC hears "done" only then; commands that waited run after it.
# Commands repeat (UDP may lose one): every command is idempotent for its sid / seq.
import time

SILENT = 4.0      # the MPC silent this long with a session open: it ends by the policy the MPC gave (ask: discard)
VERIFY = 3.0      # seconds after a cancel's undo in which the clip must be back as it was (Live applies an undo of
                  # notes or of a new clip a tick or more later: checked every tick until then)


def _note_spec(Live, f):
    pitch, start, dur, vel = int(f[0]), float(f[1]), float(f[2]), float(f[3])
    kw = dict(pitch=max(0, min(127, pitch)), start_time=start, duration=max(1.0 / 256, dur), velocity=max(1.0, min(127.0, vel)))
    if len(f) > 4:
        kw["mute"] = f[4] == "1"
    if len(f) > 5:
        kw["probability"] = max(0.0, min(1.0, float(f[5])))
    if len(f) > 6:
        kw["velocity_deviation"] = max(-127.0, min(127.0, float(f[6])))
    if len(f) > 7:
        kw["release_velocity"] = max(0.0, min(127.0, float(f[7])))
    return Live.Clip.MidiNoteSpecification(**kw)


def _all_notes(c):
    if hasattr(c, "get_all_notes_extended"):
        return list(c.get_all_notes_extended())
    return list(c.get_notes_extended(0, 128, -100000.0, 200000.0))


def _spec_of(Live, n):
    """a note as it is in Live, to be written back exactly"""
    kw = dict(pitch=n.pitch, start_time=n.start_time, duration=n.duration, velocity=n.velocity)
    for k in ("mute", "probability", "velocity_deviation", "release_velocity"):
        if hasattr(n, k):
            kw[k] = getattr(n, k)
    return Live.Clip.MidiNoteSpecification(**kw)


def _sig(n):
    return (n.pitch, round(n.start_time, 4), round(n.duration, 4), round(float(n.velocity), 2),
            bool(getattr(n, "mute", False)), round(float(getattr(n, "probability", 1.0)), 3))


class Session(object):
    def __init__(self, sid, track, where, a, b, policy, now):
        self.sid, self.track, self.where, self.policy = sid, track, where, policy
        self.start = a              # clip: its start (or -(scene + 1)); range: the new clip's start; slot: the scene
        self.length = b             # slot / range: the new clip's length
        self.in_parts, self.in_n = {}, None
        self.puts = {}              # seq -> ({k: [fields...]}, n, when its first part came)
        self.applied = -1           # the result seq in Live
        self.live_ids = None        # the note ids the next write removes: the input's, then those it added
        self.wrote = False          # Live has a result (the gesture is open)
        self.created = False        # the clip was made by this session
        self.original = None        # [specs] of the clip before (an existing clip), for the check after a cancel
        self.orig_sig = None
        self.name = "Tool"
        self.held = []              # command lines waiting for the session's end
        self.told_t = 0.0           # when the MPC was last told that commands wait
        self.writes = 0             # results written into Live
        self.final = None           # the last result written (its fields), what Apply keeps
        self.input = None           # the ids of the notes the result replaces, as the clip had them
        self.next = False           # Keep + Next: the clip is duplicated after the Apply
        self.next_mode = "time"     # ... with the time on every track (time) or alone (clip)
        self.written = set()        # the ids of every note the session wrote
        self.t = now                # the MPC's last word about it


class Stale(Exception):
    """the MPC's input names notes the clip no longer has: it saw an older state of the clip"""


class XSessions(object):
    """the apply flow. host: the LiveRemote control surface (tracks, journal, readers, sending)"""
    OPS = frozenset(("xs_begin", "xs_in", "xs_put", "xs_commit", "xs_cancel", "xs_next"))

    def __init__(self, host, log, clock=time.time):
        self._h = host
        self._log = log
        self._clock = clock
        self.s = None
        self._verify = None    # (deadline, sid, track, where, start, original signature, specs) after a cancel's undo
        self._done = {}        # sid -> the answer of an ended session (a repeated commit / cancel gets it again)
        self._settle = None    # (when, entry): an applied session's journal entry, read again once Live has settled
        self._unwind = None    # a session's end in progress: its steps being undone (see the top)
        self._dup = None       # Keep + Next: an applied session whose clip is duplicated at the next tick

    @property
    def ending(self):
        """the session whose end is being made now (its steps undone, its clip duplicated), or None"""
        if self._unwind is not None:
            return self._unwind["s"]
        return self._dup["s"] if self._dup is not None else None

    # ---- the clip ----
    def _clip(self, s):
        t = s.track
        if t == None:   # noqa: E711 - deleted
            return None
        try:
            if s.where == "slot" or (s.where == "clip" and s.start < 0):
                scene = int(s.start) if s.where == "slot" else int(round(-s.start)) - 1
                slot = t.clip_slots[scene]
                return slot.clip if slot.has_clip and slot.clip.is_midi_clip else None
            return next((c for c in t.arrangement_clips if abs(c.start_time - s.start) < 1e-3 and c.is_midi_clip), None)
        except (IndexError, AttributeError):
            return None

    def _create(self, s):
        t = s.track
        if s.where == "slot":
            slot = t.clip_slots[int(s.start)]
            if not slot.has_clip:
                slot.create_clip(max(1.0, s.length))
        else:
            # Live's selection, detail clip and position stay the Mac's (as for every arrangement edit of the MPC)
            self._h._keeping_live_view(lambda: t.create_midi_clip(s.start, max(1.0, s.length)))
        s.created = True
        return self._clip(s)

    def _readers(self, s):
        h = self._h
        ti = h._index_of(s.track)
        if s.where == "slot":
            return [h._notes_reader(ti, -(int(s.start) + 1)), h._session_reader()]
        if s.where == "range":
            return [h._notes_reader(ti, s.start)] + h._clips_of(ti)
        return [h._notes_reader(ti, s.start)] + (h._clips_of(ti) if s.start >= 0 else [])

    # ---- commands ----
    def command(self, w):
        op = w[0]
        try:
            sid = int(w[1])
        except (IndexError, ValueError):
            return []
        if op == "xs_begin":
            return self._begin(sid, w)
        if self.ending is not None and self.ending.sid == sid:
            return ["XS %d ending" % sid]   # "done" comes when its history is made; the MPC waits for it
        if sid in self._done and (self.s is None or self.s.sid != sid):
            return ["XS %d %s" % (sid, self._done[sid])] if op in ("xs_commit", "xs_cancel", "xs_next") else []
        s = self.s
        if s is None or s.sid != sid:
            return ["XS %d gone" % sid]
        s.t = self._clock()
        if op == "xs_in":
            k, n = int(w[2]), int(w[3])
            s.in_n = n
            s.in_parts[k] = [int(x) for x in w[4:] if x != "-"]
            return self._try_apply(s)
        if op == "xs_put":
            seq, k, n = int(w[2]), int(w[3]), int(w[4])
            if seq <= s.applied:
                return ["XS %d ok %d" % (sid, s.applied)]
            for old in [q for q in s.puts if q < seq]:
                del s.puts[old]   # a newer result: the older one is never written
            parts = s.puts.setdefault(seq, ({}, n, self._clock()))[0]
            parts[k] = [x.split(":") for x in w[5:] if x != "-"]
            return self._try_apply(s)
        if op in ("xs_commit", "xs_next"):
            seq = int(w[2])
            s.next = op == "xs_next"
            if s.next and len(w) > 3 and w[3] in ("time", "clip"):
                s.next_mode = w[3]
                w = w[:3] + w[4:]
            s.name = " ".join(w[3:]) or s.name
            if s.wrote and s.applied < seq and seq in s.puts and self._clock() - s.puts[seq][2] < 1.0:
                return []   # its last parts may still come (the MPC repeats the commit)
            return self._end(s, True)
        if op == "xs_cancel":
            s.name = " ".join(w[2:]) or s.name
            return self._end(s, False)
        return []

    def _begin(self, sid, w):
        if self.s is not None and self.s.sid == sid:
            return []
        self._verify = None   # a new session: the clip is its own from now on
        if self.s is not None:   # an older session the MPC no longer has: it ends by its policy
            out = self._end(self.s, self.s.policy == "apply")
            self._h._send(out)
        h = self._h
        try:
            t = h._tracks[int(w[2])][1]
            where = w[3]
            a, b = float(w[4]), float(w[5])
            policy = w[6] if len(w) > 6 else "ask"
        except (IndexError, ValueError):
            return ["XS %d gone" % sid]
        if where not in ("clip", "slot", "range"):
            return ["XS %d gone" % sid]
        s = Session(sid, t, where, a, b, policy, self._clock())
        if where == "clip":
            c = self._clip(s)
            if c is None:
                return ["XS %d gone" % sid]
            import Live
            notes = _all_notes(c)
            s.original = [_spec_of(Live, n) for n in notes]
            s.orig_sig = sorted(_sig(n) for n in notes)
        elif where == "slot":
            try:
                if t.clip_slots[int(a)].has_clip:
                    return ["XS %d gone" % sid]
            except (IndexError, AttributeError):
                return ["XS %d gone" % sid]
        self.s = s
        return []

    def _try_apply(self, s):
        """write the newest complete result, once the input is whole"""
        if s.in_n is None or len(s.in_parts) < s.in_n:
            return []
        if not s.puts:
            return []
        seq = max(s.puts)
        parts, n, _t = s.puts[seq]
        if len(parts) < n:
            return []
        notes = [f for k in range(n) for f in parts[k]]
        del s.puts[seq]
        if s.live_ids is None:
            s.live_ids = [i for k in range(s.in_n) for i in s.in_parts[k]]
            s.input = list(s.live_ids)
        j = self._h._journal

        def write():
            import Live
            c = self._clip(s)
            if c is None:
                if s.where == "clip" or s.created:
                    raise LookupError("clip gone")
                c = self._create(s)
                if c is None:
                    raise LookupError("clip not made")
            have = set(n.note_id for n in _all_notes(c)) if s.live_ids else set()
            if not s.wrote and any(i not in have for i in s.live_ids):
                raise Stale()   # nothing written: the MPC reads the clip again and the tool starts afresh
            gone = [i for i in s.live_ids if i in have]
            if gone:
                c.remove_notes_by_id(tuple(gone))
            before = set(n.note_id for n in _all_notes(c))
            specs = tuple(_note_spec(Live, f) for f in notes)
            ids = c.add_new_notes(specs) if specs else ()
            if specs and not ids:   # (an API without the new ids: the notes that were not there before)
                ids = [n.note_id for n in _all_notes(c) if n.note_id not in before]
            s.live_ids = list(ids or ())
            s.written.update(s.live_ids)

        try:
            if j is not None:
                j.gesture(("xs", s.sid), write, extra=self._readers(s), name=lambda: s.name)
                j.pin(("xs", s.sid))
            else:
                write()
        except Exception as e:  # noqa: BLE001 - the clip went (gone), changed (stale), or Live refused it (failed)
            why = "gone" if isinstance(e, LookupError) else "stale" if isinstance(e, Stale) else "failed"
            if why == "failed":
                self._log("xs write: %r" % (e,))
            self.s = None
            if j is not None:
                j.unpin()
                g = j._open
                if g is not None and g["key"] == ("xs", s.sid):   # what this session wrote goes back
                    j.close()
                    if j.undos and j.undos[-1].name == s.name:
                        j.run("undo")
            self._done[s.sid] = why
            return ["XS %d %s" % (s.sid, why)]
        s.wrote = True
        s.applied = seq
        s.writes += 1
        s.final = notes
        return ["XS %d ok %d" % (s.sid, seq)]

    def _end(self, s, apply):
        """the session's end: one write is one step already (Apply names it, Cancel undoes it); more are undone and
        Apply writes the result once (see the top). "done" goes to the MPC when the history is made"""
        j = self._h._journal
        self.s = None
        if s.wrote and j is not None:
            j.unpin()
            n0 = len(j.undos)
            j.close()
            if s.writes > 1:
                self._unwind = dict(s=s, apply=apply, undos=0, wait=0, t=self._clock())
                return []
            if apply and len(j.undos) > n0:   # Live may settle the notes after the tick: the entry takes that then
                self._settle = (self._clock() + 0.3, j.undos[-1])
            if not apply:
                j.run("undo", quiet=True)   # the MPC says "Discarded" itself
                self._verify = (self._clock() + VERIFY, s)
        elif s.wrote and not apply:   # (no journal: the tests' minimal script) write the original back
            self._restore(s)
        if apply and s.next:
            return self._dup_later(s)
        return self._done_lines(s, apply)

    def _done_lines(self, s, apply, answer=None):
        answer = answer or "done " + ("apply" if apply else "discard")
        self._done[s.sid] = answer
        for k in list(self._done)[:-16]:
            del self._done[k]
        self._h._requeue(s.held)
        return ["XS %d %s" % (s.sid, answer)]

    # ---- Keep + Next ----
    def _dup_later(self, s):
        """the Apply is made: the duplicate follows at the next tick (Live joins two steps begun in one tick)"""
        self._dup = dict(s=s, wait=1)
        return []

    def _dup_tick(self):
        d = self._dup
        if d["wait"] > 0:
            d["wait"] -= 1
            return []
        self._dup = None
        s = d["s"]
        try:
            at, why = (self._duplicate_time if s.next_mode == "time" else self._duplicate)(s)
        except Exception as e:  # noqa: BLE001
            self._log("xs duplicate: %r" % (e,))
            at, why = None, "failed"
        return self._done_lines(s, True, "next - %s" % why if at is None else "next %.4f" % at)

    def _duplicate_time(self, s):
        """the applied clip's time again right after itself on every track, so what plays with it goes on with its
        copy, as one step "Duplicate time" (Session: "Session: Duplicate scene"). (start of the clip's copy, None), or
        (None, why).
        Arrangement: the span is the clip's, or the arrangement loop's when the loop covers the clip; every clip (or
        part of one) in it is copied by Live's own duplicate to the span right after. Live's API cannot insert time, so
        nothing later moves and nothing is overwritten: a track with a clip in that place keeps it and gets no copy;
        the clip's own track must be free there (else busy). A loop that covers the clip moves on with it.
        Session: Live's Duplicate Scene (the scene again right below, every track); a playing clip hands over to the
        new scene (launched, quantized as a press of it)."""
        h, j = self._h, self._h._journal
        c = self._clip(s)
        if c is None:
            return None, "gone"
        t, song = s.track, h._song
        act = (lambda name, run, extra: j.action(name, run, extra=extra)) if j is not None else (lambda name, run, extra: run())
        if s.where == "slot" or s.start < 0:
            scene = int(s.start) if s.where == "slot" else int(round(-s.start)) - 1
            playing = bool(getattr(t.clip_slots[scene], "is_playing", False))
            act("Session: Duplicate scene", lambda: song.duplicate_scene(scene), [h._session_reader()])
            if playing:
                song.scenes[scene + 1].fire()
            return -(scene + 2.0), None
        e = 1e-6
        a, b = c.start_time, c.end_time
        looped = bool(getattr(song, "loop", False)) and song.loop_start <= a + 1e-3 and song.loop_start + song.loop_length >= b - 1e-3
        a0, b0 = (song.loop_start, song.loop_start + song.loop_length) if looped else (a, b)
        span = b0 - a0

        def free(tr):
            return not any(x.start_time < b0 + span - e and x.end_time > b0 + e for x in tr.arrangement_clips)

        if not free(t):
            return None, "busy"
        targets = [(i, tr) for i, (kind, tr) in enumerate(h._tracks)
                   if kind == "t" and not tr.is_foldable and free(tr)]   # (groups hold no clips of their own)

        def copy():
            for i, tr in targets:
                for x in [x for x in tr.arrangement_clips if x.start_time < b0 - e and x.end_time > a0 + e]:
                    if x.start_time >= a0 - e and x.end_time <= b0 + e:   # whole: Live's duplicate
                        tr.duplicate_clip_to_arrangement(x, x.start_time + span)
                    else:   # a part of it (it begins before or ends after the span)
                        kf, kt = max(0.0, a0 - x.start_time), min(x.end_time, b0) - x.start_time
                        h._clip_edit(i, x.start_time, i, x.start_time + kf + span, kf, kt, copy=True)

        def run():
            h._keeping_live_view(copy)
            if looped:
                try:
                    song.loop_start = b0   # (Live refuses a loop past the Set's end; the copies make room for it)
                except RuntimeError as e:
                    self._log("xs next: the loop stays: %r" % (e,))

        act("Duplicate time", run, h._clips_of(*[i for i, _ in targets]))
        if not any(abs(x.start_time - (a + span)) < 1e-3 for x in t.arrangement_clips):
            return None, "failed"
        return a + span, None

    def _duplicate(self, s):
        """the applied clip again right after itself on its track, as Live's own Duplicate does it, as one step
        "<track>: Duplicate clip". (start, None), or (None, why).
        Arrangement: at its end, with its length, loop and name; a clip in that place is never overwritten (busy).
        If the arrangement loop is on exactly this clip, it moves on to the duplicate (so it is heard in place).
        Session: the next free slot below (Live 12.4's Track.duplicate_clip_slot overwrites the slot below whatever it
        holds, so the copy is made here); none free: a new scene right below. A playing clip hands over to the
        duplicate (launched, quantized as a press of it)."""
        h, j = self._h, self._h._journal
        c = self._clip(s)
        if c is None:
            return None, "gone"
        t = s.track
        ti = h._index_of(t)
        name = "%s: Duplicate clip" % h._tname(ti)
        act = (lambda run, extra: j.action(name, run, extra=extra)) if j is not None else (lambda run, extra: run())
        if s.where == "slot" or s.start < 0:
            scene = int(s.start) if s.where == "slot" else int(round(-s.start)) - 1
            slots = list(t.clip_slots)
            dst = next((k for k in range(scene + 1, len(slots)) if not slots[k].has_clip), None)
            playing = bool(getattr(slots[scene], "is_playing", False))

            def run():
                k = dst
                if k is None:   # no free slot below: a new scene right below it (Live's Duplicate makes one then)
                    h._song.create_scene(scene + 1)
                    k = scene + 1
                t.clip_slots[scene].duplicate_clip_to(t.clip_slots[k])
                return k

            res = {}
            act(lambda: res.setdefault("k", run()), [h._session_reader()])
            k = res.get("k")
            if k is None:   # (Live shows a slot's copy a tick later: its slot is not asked here)
                return None, "failed"
            if playing:
                t.clip_slots[k].fire()
            return -(k + 1.0), None
        a, b = c.start_time, c.end_time
        n = b - a
        for x in t.arrangement_clips:
            if abs(x.start_time - a) < 1e-6:
                continue
            if x.start_time < b + n - 1e-6 and x.end_time > b + 1e-6:
                return None, "busy"
        song = h._song
        looped = bool(getattr(song, "loop", False)) and abs(song.loop_start - a) < 1e-3 and abs(song.loop_length - n) < 1e-3

        def run():
            h._keeping_live_view(lambda: t.duplicate_clip_to_arrangement(c, b))
            if looped:
                song.loop_start = b

        act(run, h._clips_of(ti))
        if not any(abs(x.start_time - b) < 1e-3 for x in t.arrangement_clips):
            return None, "failed"
        return b, None


    def _write_final(self, s):
        """the last result as one write: it replaces the input and any note the session wrote that is still there"""
        import Live
        c = self._clip(s)
        if c is None:
            c = self._create(s) if s.where != "clip" else None
            if c is None:
                return
        mine = set(s.input or ()) | s.written
        gone = [n.note_id for n in _all_notes(c) if n.note_id in mine]
        if gone:
            c.remove_notes_by_id(tuple(gone))
        specs = tuple(_note_spec(Live, f) for f in (s.final or []))
        if specs:
            c.add_new_notes(specs)

    def _unwind_tick(self, now):
        u = self._unwind
        s, j = u["s"], self._h._journal
        if u["wait"] > 0:   # Live shows the last undo after its tick
            u["wait"] -= 1
            return []
        back = False
        try:
            back = self._same_as_before(s)
        except Exception:  # noqa: BLE001
            back = False
        if back or u["undos"] >= s.writes or not self._h._song.can_undo or now - u["t"] > 20:
            self._unwind = None
            try:
                if u["apply"]:
                    n0 = len(j.undos)
                    j.action(s.name, lambda: self._write_final(s), extra=self._readers(s))
                    if len(j.undos) > n0:   # Live may settle the notes after the tick: the entry takes that then
                        self._settle = (now + 0.3, j.undos[-1])
                elif not back:
                    self._log("xs: the undos left the clip changed; writing the original back")
                    j.action("%s discarded" % s.name, lambda: self._restore(s), extra=self._readers(s))
            except Exception as e:  # noqa: BLE001
                self._log("xs end: %r" % (e,))
            if u["apply"] and s.next:
                return self._dup_later(s)
            return self._done_lines(s, u["apply"])
        j.run("undo", quiet=True)
        u["undos"] += 1
        u["wait"] = 1
        return []

    def _restore(self, s):
        """the clip as it was without Live's undo: the original notes written back (a created clip deleted)"""
        import Live
        c = self._clip(s)
        if s.created or s.original is None:
            if c is not None:
                if s.where == "slot":
                    s.track.clip_slots[int(s.start)].delete_clip()
                else:
                    s.track.delete_clip(c)
            return
        if c is None:
            return
        c.remove_notes_by_id(tuple(n.note_id for n in _all_notes(c)))
        if s.original:
            c.add_new_notes(tuple(s.original))

    def _same_as_before(self, s):
        c = self._clip(s)
        if s.created or s.original is None:
            return c is None
        return c is not None and sorted(_sig(n) for n in _all_notes(c)) == s.orig_sig

    # ---- every tick ----
    def tick(self, now, mpc_silent_for):
        out = []
        if self._unwind is not None:
            out += self._unwind_tick(now)
        elif self._dup is not None:
            out += self._dup_tick()
        if self._settle is not None and now >= self._settle[0]:
            _t, e = self._settle
            self._settle = None
            j = self._h._journal
            if j is not None and j.undos and j.undos[-1] is e:   # (still the latest: nothing undone or done since)
                cur = j.read(e.readers) or {}
                for k, (label, b, a) in list(e.change.items()):
                    if k in cur and cur[k][1] != a:
                        e.change[k] = (label, b, cur[k][1])   # what Live made of it, so its Undo is recognised
        if self._verify is not None:
            deadline, s = self._verify
            try:
                back = self._same_as_before(s)
            except Exception:  # noqa: BLE001
                back = False
            if back or now >= deadline:
                self._verify = None
            try:
                if not back and now >= deadline:   # Live's undo did not bring it back whole
                    self._log("xs: the undo left the clip changed; writing the original back")
                    j = self._h._journal
                    if j is not None:
                        j.action("%s discarded" % s.name, lambda: self._restore(s), extra=self._readers(s))
                    else:
                        self._restore(s)
            except Exception as e:  # noqa: BLE001
                self._log("xs verify: %r" % (e,))
        s = self.s
        if s is not None and s.held and now - s.told_t > 1.0:   # (the answer may have been lost)
            s.told_t = now
            out.append("XS %d held" % s.sid)
        if s is not None and mpc_silent_for > SILENT and now - s.t > SILENT:
            out += self._end(s, s.policy == "apply")   # never left half done: the MPC's policy, else discard
        return out

    def holds(self, line, makes_step):
        """an MPC command line that makes an undo step while a session has written, or while its end undoes its steps:
        it waits (True)"""
        s = self.s or self.ending
        if s is None or not s.wrote or not makes_step:
            return False
        s.held.append(line)
        del s.held[:-64]
        if s is self.s and self._clock() - s.told_t > 1.0:   # (ending: the MPC waits for "done" anyway)
            s.told_t = self._clock()
            self._h._send(["XS %d held" % s.sid])
        return True
