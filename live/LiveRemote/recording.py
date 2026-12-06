# recording: one take the MPC way: record-ready on the MPC, then Play starts Live's Arrangement Record
# on the MPC's track at the playhead's bar. The MPC is a remote: Live records exactly as it does for its own Record
# button, and nothing Live recorded is changed afterwards (no clip is shortened, moved, merged or deleted).
#
# How a take runs (Live 12.4.16):
# - The track records on the arm it has: the pads' implicit arm (pads.py) records like a real arm, in the arrangement
#   and into Session slots. Nothing arms or disarms anything for a take; a track with no arm at all is refused.
# - Stopped: Live's insert marker (start_time) goes to the take's start and record_mode on starts Live's transport
#   there, as Live's own Record does. Playing: a jump to the take's start and record_mode on in the same tick (no
#   recording at the old place). Live's count-in is Live's: the API's record start does not count in.
# - Past the song's end (Live 12.4): the song has no
#   end, Live grows it 32 beats past its position, its loop brace and its clips. The API refuses start_time and a loop
#   brace past song_length, so the brace walks out inside the song (set_loop), and a free take stopped there moves
#   Live's position first (jump_by, as a click there; no clip there, so Live's selection stays), its insert marker
#   and record_mode then in the next tick. Nothing plays before the take starts.
# - Fixed length (New): an empty MIDI clip of the take's length on an empty place (refused where a clip is), Live's
#   loop brace on it, loop on, overdub off. Live then loop-records: every pass is a take in Live's take lanes, the
#   track plays the last pass (one long recording, loop unrolling kept), and the clip keeps the take's length: a stop in
#   the first pass leaves the rest of the empty clip beside Live's recording (Live trims it, as when recording over
#   any clip); later passes keep the full length by themselves (Live comps the previous pass behind the last one).
# - Fixed length (Overdub): the loop brace on the region, loop on, Live's arrangement overdub on (passes add up).
# - Free: loop off, overdub off (New) or on (Overdub), until the transport stops.
# - When the transport stops, each setting the take changed (record mode, loop on / off, loop brace, overdub, insert
#   marker) goes back to what it was, but only while it still holds the take's value: a change made in Live during
#   the take stays. Record Quantization is never touched by a take (it is the MPC's Rec Quantize, both ways: rec_quant).
#
# Command:
#   rec_take <track> <start beats> <bars 0 = free> <mode new|overdub>
# Lines:
#   RT <0|1> <track> <start>      a take is running (1) / ended (0, then the take is at track / start)
#   RX <message>                  the take was refused (nothing was changed in Live)
#
# The automation pass (Shift + Overdub): AutoPass below, rec_auto / RA.


import time


def set_loop(song, start, length):
    """Live refuses a loop reaching past the song's end at any moment, and grows the song to 32 beats past the loop
   , so the order matters: shorten first, then move, then set the final length; past the song's end the
    brace walks out in steps that stay inside the song as it grows"""
    song.loop_length = min(song.loop_length, length)
    for _ in range(100000):
        room = song.song_length - song.loop_length   # the latest start inside the song
        if start <= room + 1e-9 or room <= song.loop_start + 1e-9:
            break
        song.loop_start = room
    song.loop_start = start
    for _ in range(100000):
        room = song.song_length - start              # the longest loop there inside the song
        if length <= room + 1e-9 or room <= song.loop_length + 1e-9:
            break
        song.loop_length = room
    song.loop_length = length


def place(song, start, beats):
    """Live's loop and record start for a take or an automation pass at start (beats: its fixed length, 0 free): the
    loop brace on it (fixed) or loop off (free); playing: a jump and record on in the same tick; stopped: Live's insert
    marker there and record on (Live's Record starts the transport there). Past the song's end: Live's position there
    first; True then: the insert marker and record follow in a later tick, once Live grew the song (see the header)"""
    if beats:
        set_loop(song, start, beats)
        song.loop = True
    else:
        song.loop = False
    if song.is_playing:
        song.current_song_time = start
        song.record_mode = True
    elif start <= song.song_length:
        song.start_time = start
        song.record_mode = True
    else:
        song.jump_by(start - song.current_song_time)
        return True
    return False


def placed(prev, start, beats, was_playing):
    """the values place() set, from what it was given: Live shows a value set through its API a tick late
    (Automation Arm read back in the same tick still shows off), so what a take or pass set is never read
    back for its restore"""
    v = dict(loop=bool(beats), record_mode=True)
    v["loop_start"], v["loop_length"] = (start, beats) if beats else (prev.get("loop_start"), prev.get("loop_length"))
    v["start_time"] = prev.get("start_time") if was_playing else start
    return v


def _same(a, b):
    return abs(a - b) < 1e-6 if isinstance(a, float) or isinstance(b, float) else a == b


def restore(song, prev, took):
    """each setting a take or a pass changed goes back to prev, if it still holds the value it set (took): a change
    made in Live meanwhile stays"""
    def back(name):
        if name in prev and not _same(prev[name], took[name]) and _same(getattr(song, name), took[name]):
            setattr(song, name, prev[name])

    back("record_mode")
    back("session_record")
    back("arrangement_overdub")
    if "loop_start" in prev and (not _same(prev["loop_start"], took["loop_start"]) or
                                 not _same(prev["loop_length"], took["loop_length"])) and \
            _same(song.loop_start, took["loop_start"]) and _same(song.loop_length, took["loop_length"]):
        set_loop(song, prev["loop_start"], prev["loop_length"])
    back("loop")
    back("session_automation_record")
    try:
        back("start_time")
    except Exception:  # noqa: BLE001 - Live refuses a start past the song's end
        pass


def armed(t):
    """the track records in a take: armed in Live, for real or implicitly (the pads' arm)"""
    try:
        return bool(t.can_be_armed and (t.arm or t.implicit_arm))
    except Exception:  # noqa: BLE001
        return False


class Recording(object):
    def __init__(self, log):
        self._log = log
        self.take = None
        self._out = []

    def lines(self):
        out, self._out = self._out, []
        return out

    def _refuse(self, msg):
        self._out.append("RX %s" % msg)

    def command(self, song, tracks, op, w):
        if op != "rec_take" or self.take is not None:
            return
        i, start, bars, mode = int(w[1]), max(0.0, float(w[2])), int(w[3]), w[4]
        if not 0 <= i < len(tracks):
            return self._refuse("No track")
        t = tracks[i]
        if not armed(t):
            return self._refuse("Track not armed")
        bar = 4.0 * song.signature_numerator / song.signature_denominator
        beats = bars * bar if bars > 0 else 0.0
        if beats and mode == "new" and any(c.start_time < start + beats - 1e-6 and c.end_time > start + 1e-6
                                           for c in t.arrangement_clips):
            return self._refuse("Not empty: Overdub or another place")
        prev = dict(loop=song.loop, loop_start=song.loop_start, loop_length=song.loop_length,
                    arrangement_overdub=song.arrangement_overdub, record_mode=song.record_mode,
                    start_time=song.start_time)
        if beats and mode == "new" and t.has_midi_input:
            try:
                t.create_midi_clip(start, beats)   # the take's length on the empty place (see the header)
            except Exception as e:  # noqa: BLE001
                self._log("take clip: %r" % (e,))
        song.arrangement_overdub = mode == "overdub"
        was_playing = song.is_playing
        reach = place(song, start, beats)
        took = dict(placed(prev, start, beats, was_playing), arrangement_overdub=mode == "overdub")
        self.take = dict(track=t, index=i, start=start, beats=beats, prev=prev, took=took, started=False, reach=reach,
                         t=time.time())

    def tick(self, song, index_of=None):
        """[] or the RT line when the take started or ended; index_of: the take's track's structure index now (a track
        added in Live during the take shifts it)"""
        k = self.take
        if k is None:
            return []
        if index_of is not None:
            k["index"] = index_of(k["track"])
        if k["reach"]:   # stopped past the song's end: Record once Live took the position and grew the song
            if song.is_playing:   # Live's own Play meanwhile: no take
                k["reach"] = False
                self._restore(song, k)
                self.take = None
                self._refuse("Live started elsewhere")
                return []
            if song.song_length >= k["start"]:
                song.start_time = k["start"]
                song.record_mode = True
                k["reach"] = False
            elif time.time() - k["t"] > 2.0:
                self._restore(song, k)
                self.take = None
                self._refuse("Live did not go there")
            return []
        if song.is_playing:
            if not k["started"]:
                k["started"] = True
                return ["RT 1 %d %.4f" % (k["index"], k["start"])]
            return []
        if not k["started"]:
            return []   # Live has not started yet
        self._restore(song, k)
        try:
            clip = next((c for c in k["track"].arrangement_clips if c.start_time <= k["start"] + 1e-3 < c.end_time + 1e-3), None)
        except Exception:  # noqa: BLE001 - the track went
            clip = None
        self.take = None   # the MPC selects the take and shows it
        return ["RT 0 %d %.4f" % (k["index"], clip.start_time if clip is not None else k["start"])]

    @staticmethod
    def _restore(song, k):
        restore(song, k["prev"], k["took"])


class AutoPass(object):
    """an automation pass (Shift + Overdub): Live's Arrangement Record writes automation and nothing else,
    then every setting it changed goes back: an armed track gets only automation recorded. It takes the inputs of the
    armed tracks and the MPC's track, not every armable one (a live input elsewhere stays live); entry Shift +
    Overdub; Arrangement only (Session is left out); a launched Session clip is allowed (Live records it, as it does).

    What Live does (Live 12.4.16):
    - Live writes automation for every parameter changed while Arrangement Record runs with Automation Arm on, on any
      track, armed or not, with or without a gesture.
    - An armed track records as well: with overdub off an empty clip replaces what lay under the pass; with overdub on
      Live splits the clip into a new recorded one. The MPC's track is always armed (the pads' implicit arm).
    - A track whose input is No Input cannot be armed (can_be_armed False; its arm stays stored and works again with
      its input): nothing records on it. Disarming instead is not enough: other control surfaces arm Live's selected
      track by themselves (e.g. a MIDI controller's script) and Live's selection moves.
    So the pass sets No Input on every track armed when it starts (a real or an implicit arm), on the MPC's track, and
    on Live's selected track (where a surface's arm lands next), all in one tick (one step in Live's history), and on
    every track that becomes armed during the pass, in the tick it shows. Arms, monitoring and outputs are never
    written; an unarmed track keeps its input (a live input elsewhere stays live). Not closed: Live starts
    recording on a track armed during the pass before that tick; a sliver of an empty clip stays (a listener cannot
    change Live; only No Input on every track a surface could arm would close it, which would cut live inputs).

    For the pass: Automation Arm on, MIDI arrangement overdub on, Arrangement Record on where Live is: playing, at
    once (a punch-in, no jump); stopped, at the position given (Live's insert marker; Live's Record starts the
    transport there; past the song's end Live's position goes there first, place's way). Live's loop stays as it is.
    It ends when Live's record switch goes off (the MPC's Shift + Overdub or Rec: punch out, playback goes on; Live's
    own button), when the transport stops, when the MPC goes silent, or when the script goes (Live closes, another
    Set). Live shows a value set through the API a tick late, so the pass waits up to 2 s for its record switch and its
    restore compares with the values it set, never with values read back. The end punches out and gives every input
    and setting back in the same tick (nothing records in between with armed tracks). A setting or input
    changed in Live during the pass stays as it was changed. Refused while Live records already.

    Live's undo history then holds [inputs off] [a step without visible change], one step per track that was armed
    during the pass, and, in an order that varies, [the automation] [inputs back] and perhaps one more
    invisible step (Live commits the recording last). Undo stays Live's, one step at a time, from the MPC too; an undo
    or redo (the MPC's or the Mac's Cmd+Z) that reaches the pass's "inputs off" state is carried on by the script in
    the same direction past the pure input steps until the inputs are back (watch), no further:
    Live's history never leaves a track at No Input. A pass in progress is also written to a file (state_file): after a
    crash of Live the next start gives the inputs back if the Set still has them at No Input (recover).

    Commands:  rec_auto <start beats>    rec_auto_end (punch out)
               (the script gives start() the MPC's track)
    Lines:     RA 1 <tracks>    the pass runs; how many tracks' input it holds
               RA 0 <tracks>    the pass ended; how many inputs came back
               RX <message>     refused (nothing changed)"""

    SONG = ("record_mode", "arrangement_overdub", "session_automation_record", "start_time")
    NO_INPUT = "No Input"
    WALK = 16         # Live steps the watch walks at most to get past a pass's input steps
    LEDGER = 16       # ended passes whose input steps the watch knows

    def __init__(self, log, clock=time.time, state_file=None):
        self._log = log
        self._clock = clock
        self.run = None
        self._out = []
        self._ledger = []   # ended passes: dict(inputs, state 'done' | 'undone')
        self.last = None    # the latest of them
        self._state_file = state_file

    @property
    def active(self):
        return self.run is not None

    def lines(self):
        out, self._out = self._out, []
        return out

    # ---- inputs ----
    @classmethod
    def _no_input(cls, t):
        types = list(t.available_input_routing_types)
        return next((x for x in types if x.display_name == cls.NO_INPUT), types[-1] if types else None)

    @classmethod
    def _is_off(cls, t, s=None):
        return t.input_routing_type.display_name == cls.NO_INPUT

    @staticmethod
    def _armed(t):
        try:
            return bool(t.can_be_armed and (t.arm or t.implicit_arm))
        except Exception:  # noqa: BLE001
            return False

    @classmethod
    def _input_off(cls, t):
        """No Input on the track; what it had (None: nothing to do)"""
        try:
            kind, chan = t.input_routing_type.display_name, t.input_routing_channel.display_name
            if kind == cls.NO_INPUT or not t.can_be_armed:
                return None
            t.input_routing_type = cls._no_input(t)
            return dict(track=t, type=kind, channel=chan, name=t.name, off=cls.NO_INPUT)
        except Exception:  # noqa: BLE001 - a track Live will not route (a group, the Main track)
            return None

    def _inputs_back(self, saved):
        """each input back to its type and channel, if it is still No Input (one changed in Live meanwhile stays);
        the number given back"""
        n = 0
        for s in saved:
            t = s["track"]
            try:
                if not self._is_off(t, s):
                    continue
                kind = next((x for x in t.available_input_routing_types if x.display_name == s["type"]), None)
                if kind is None:   # the source went (a track deleted, a port gone): nothing to give back to
                    self._log("pass: no input %r on %s any more" % (s["type"], s["name"]))
                    continue
                t.input_routing_type = kind
                chan = next((x for x in t.available_input_routing_channels if x.display_name == s["channel"]), None)
                if chan is not None:
                    t.input_routing_channel = chan
                n += 1
            except Exception:  # noqa: BLE001 - the track went (deleted in Live during the pass)
                continue
        return n

    def _hold_new(self, song, k):
        """a track armed during the pass (a surface following Live's selection, Live's own Arm) and Live's selected
        track (where such an arm lands next): No Input too, given back with the others"""
        mine = set(id(s["track"]) for s in k["inputs"])
        cands = [t for t in list(song.tracks) if self._armed(t)]
        try:
            cands.append(song.view.selected_track)
        except Exception:  # noqa: BLE001
            pass
        late = 0
        for t in cands:
            if t is None or id(t) in mine or any(t == s["track"] for s in k["inputs"]):
                continue
            s = self._input_off(t)
            if s is not None:
                s["late"] = True
                k["inputs"].append(s)
                mine.add(id(t))
                late += 1
        if late:
            self._save_state(song)
        return late

    # ---- the pass ----
    def start(self, song, start, track=None):
        """True when the pass was set up (RA 1), False when refused (RX) or one runs already. track: the MPC's track"""
        if self.run is not None:
            return False
        if song.record_mode or getattr(song, "session_record", False):
            self._out.append("RX Live is recording")
            return False
        start = max(0.0, start)
        prev = {k: getattr(song, k) for k in self.SONG}
        tracks = [t for t in list(song.tracks) if self._armed(t)]
        for t in (track, getattr(song.view, "selected_track", None)):
            if t is not None and not any(t == x for x in tracks):
                tracks.append(t)
        saved = [s for s in (self._input_off(t) for t in tracks) if s is not None]
        song.session_automation_record = True
        song.arrangement_overdub = True
        took = dict(prev, session_automation_record=True, arrangement_overdub=True, record_mode=True)   # set, not read
        reach = False
        if song.is_playing:
            song.record_mode = True   # a punch-in where Live is
        elif start <= song.song_length:
            song.start_time = start   # Live's insert marker: its Record starts the transport there
            took["start_time"] = start
            song.record_mode = True
        else:   # past the song's end: Live's position there first, its insert marker and Record next tick (tick)
            song.jump_by(start - song.current_song_time)
            took["start_time"] = start
            reach = True
        self.run = dict(start=start, prev=prev, took=took, inputs=saved, reach=reach, started=False, seen=False,
                        t=self._clock())
        self._save_state(song)
        self._out.append("RA 1 %d" % len(saved))
        return True

    def tick(self, song):
        k = self.run
        if k is None:
            return self.watch(song)
        self._hold_new(song, k)
        if k["reach"]:   # stopped past the song's end: Record once Live took the position and grew the song
            if song.is_playing:   # Live's own Play meanwhile: no pass
                return self.end(song, "Live started elsewhere")
            if song.song_length >= k["start"]:
                song.start_time = k["start"]
                song.record_mode = True
                k["reach"] = False
                k["t"] = self._clock()
            elif self._clock() - k["t"] > 2.0:
                self.end(song, "Live did not go there")
            return
        on = song.record_mode
        if not k["seen"]:   # Live shows its record switch a tick after it was set
            if not on:
                if self._clock() - k["t"] > 2.0:
                    self.end(song, "Live did not record")
                return
            k["seen"] = True
        if not on:
            return self.end(song, "record off")   # the MPC's Shift + Overdub / Rec (punch out), Live's own button
        if song.is_playing:
            k["started"] = True
        elif k["started"]:
            self.end(song, "stop")

    def end(self, song, why=""):
        """punch out and give everything back, in one tick (see the class); safe at any time (no pass: nothing)"""
        k, self.run = self.run, None
        if k is None:
            return
        try:   # whatever Live shows yet (its switch lags a tick)
            song.record_mode = False
        except Exception as e:  # noqa: BLE001
            self._log("pass punch out: %r" % (e,))
        try:
            restore(song, k["prev"], k["took"])
        except Exception as e:  # noqa: BLE001
            self._log("pass restore: %r" % (e,))
        n = self._inputs_back(k["inputs"])
        self.last = dict(inputs=k["inputs"], state="done")
        self._ledger.append(self.last)
        del self._ledger[:-self.LEDGER]
        self._clear_state()
        self._log("automation pass ended (%s); %d of %d inputs back" % (why, n, len(k["inputs"])))
        self._out.append("RA 0 %d" % n)

    # ---- Live's undo history: never a track left at No Input ----
    def _tracks_of(self, e):
        """(track, saved input) of a pass, the tracks still there"""
        out = []
        for s in e["inputs"]:
            try:
                if not s["track"] == None:   # noqa: E711 - deleted
                    out.append((s["track"], s))
            except Exception:  # noqa: BLE001
                continue
        return out

    def watch(self, song):
        """an undo or redo (Mac or MPC) that brought a pass's No Input back: Live's history steps on in the same
        direction until the inputs are back (the pass's own steps, which hold nothing else)"""
        for e in self._ledger[::-1]:
            tracks = self._tracks_of(e)
            undo = e["state"] == "done"
            try:   # undo: "inputs back" undone puts every one off; redo: "inputs off" redone puts the first ones off
                first = [(t, x) for t, x in tracks if not x.get("late")]
                if not first or not all(self._is_off(t, x) for t, x in (tracks if undo else first)):
                    continue
            except Exception:  # noqa: BLE001 - a track went
                continue
            step = song.undo if undo else song.redo
            can = (lambda: song.can_undo) if undo else (lambda: song.can_redo)
            for _ in range(self.WALK):
                if not can():
                    break
                step()
                if not any(self._is_off(t, x) for t, x in tracks):
                    break
            back = not any(self._is_off(t, x) for t, x in tracks)
            e["state"] = "undone" if undo else "done"
            self._log("pass inputs: Live's %s walked past them (%s)" % ("undo" if undo else "redo",
                                                                         "back" if back else "NOT back"))
            return

    # ---- a crash of Live during a pass ----
    def _save_state(self, song):
        if not self._state_file:
            return
        try:
            import json
            k = self.run
            data = dict(tracks=[t.name for t in song.tracks],
                        inputs=[dict(index=list(song.tracks).index(s["track"]), name=s["name"], type=s["type"],
                                     channel=s["channel"], off=s["off"]) for s in k["inputs"]])
            with open(self._state_file, "w") as f:
                json.dump(data, f)
        except Exception as e:  # noqa: BLE001
            self._log("pass state: %r" % (e,))

    def _clear_state(self):
        if not self._state_file:
            return
        try:
            import os
            if os.path.exists(self._state_file):
                os.remove(self._state_file)
        except Exception as e:  # noqa: BLE001
            self._log("pass state: %r" % (e,))

    def recover(self, song):
        """at the script's start: a pass that never ended (Live crashed) gives its inputs back when the Set is the one
        it ran in (the same track names in the same order) and those tracks still have the pass's input; the file
        goes"""
        if not self._state_file:
            return 0
        try:
            import json
            import os
            if not os.path.exists(self._state_file):
                return 0
            with open(self._state_file) as f:
                data = json.load(f)
        except Exception as e:  # noqa: BLE001
            self._log("pass state: %r" % (e,))
            return 0
        tracks = list(song.tracks)
        if [t.name for t in tracks] != data.get("tracks"):
            return 0   # another Set: the file waits for its own
        saved = []
        for s in data.get("inputs", []):
            i = s.get("index", -1)
            if 0 <= i < len(tracks) and tracks[i].name == s.get("name"):
                saved.append(dict(track=tracks[i], type=s.get("type"), channel=s.get("channel"), name=s.get("name"),
                                  off=s.get("off", self.NO_INPUT)))
        n = self._inputs_back(saved)
        self._clear_state()
        self._log("automation pass recovered after a crash: %d inputs back" % n)
        return n
