# session: the Session grid for Live Remote: the clip slots of the window the MPC shows
# (its screen and its pads in Launch mode), the scenes, the selected clip's launch settings, and the commands.
#
# The MPC asks for its window (gw); every tick the script reads that window (a few dozen clip slots: cheap, never a
# stall) and sends the lines that changed, all of them again every few seconds (a restarted MPC catches up).
# Tracks are the structure's indices (the T lines: tracks, returns, main); only tracks have clip slots. The window's
# tracks are kept as tracks (not indices), so a track added in Live meanwhile shifts nothing. The selected track and
# scene are the MPC's own (gsel), never Live's selected track, scene or highlighted slot.
#
# Lines:
#   GH <scenes> <selected scene> <flags>         the MPC's scene as the script has it (the MPC sends gsel again while
#                                                 it differs); flags: 1 a clip plays or is queued (Stop All lit),
#                                                 2 session record
#   GN <scene> <rrggbb|-> <colour index> <flags> <tempo|-> <num>/<den>|- <name>
#                                                 a scene of the window; flags: 1 queued, 2 a clip of it plays, 4 empty
#   GC <track> <first scene> <playing slot> <fired slot> <flags> <slot>|<slot>|...
#                                                 a track's slots in the window; flags: 1 armed (also implicitly: its
#                                                 empty slots record), 2 group, 4 MIDI, 8 can be armed, 16 Live's own
#                                                 Arm (shown; the pads' implicit arm is not); slot: <state>[x]:<rrggbb|->:<name>
#                                                 state: e empty with stop button, n empty without, c clip, p playing,
#                                                 t queued, r recording, q queued to record, g / G / T group slot with
#                                                 clips (stopped / playing / queued); x: the clip is deactivated
#   GK <track> <scene> <launch mode> <launch quantization> <legato> <velocity amount> <midi> <length> <looping>
#      <colour index>                             the selected clip's settings ("GK -": the selected slot is empty)
#   GP <track> <scene> <position> <song beat> <unit b|s> <loop start> <loop end> <looping> <recording>
#                                                 a playing (or recording) clip of the window: its playing position at
#                                                 Live's song beat, in its own time (b: beats, s: seconds, an unwarped
#                                                 audio clip). Sent once when it starts; the MPC extrapolates from the
#                                                 song beat (S) and the tempo; sent again only when Live's position
#                                                 leaves that estimate (relaunch, jump, tempo for seconds, legato,
#                                                 loop or marker change) or its loop changes
# Commands (from the MPC; t = structure track index, s = scene index):
#   gw <first scene> <count> <t,t,...> | gw -    the window (screen and pads); "-": nothing shown
#   gbox <first scene> <rows> <t,t,...>          the Session screen's window: Live's Session view shows it as a box
#   gl t s      fire the slot (launch a clip, stop the track on an empty slot with a stop button)
#   gr t s <beats>   record into the slot (the first empty one from there down; a new scene when none is left) on
#               the track's arm (real or the pads' implicit one; never armed for it); beats > 0: a clip of that length
#               (Live then plays it on)
#   gst t       stop the track's clips          gsa   stop all clips
#   gsf s       launch the scene (Live's own selected scene stays where it is)
#   gsel t s    the MPC's selected track and scene; t -1: scene only
#   gsdup s | gsins s | gscap | gsdel s        duplicate, insert after, capture and insert, delete a scene
#   gsname s <name> | gscol s <colour index> | gstempo s <bpm|off> | gssig s <num> <den> | gssig s off
#   gcnew t s <beats>   an empty MIDI clip      gcdel t s   delete the clip      gcerase t s   clear its notes
#   gcdup t s t2 s2     copy the clip to another slot (replaces what is there)
#   gcmove t s t2 s2    move it (copy, then delete the original; one undo step)
#   gcset t s <launch_mode|launch_quantization|legato|velocity_amount|color_index|name> <value>
# Not in Live's API: follow actions, a clip's launch "Start" position from the Session, scene reorder.

COMMANDS = frozenset(("gw", "gbox", "gl", "gr", "gst", "gsa", "gsf", "gsel", "gsdup", "gsins", "gscap", "gsdel", "gsname",
                      "gscol", "gstempo", "gssig", "gcnew", "gcdel", "gcerase", "gcdup", "gcmove", "gcset"))
MAX_TRACKS = 24
MAX_SCENES = 40
NAME_MAX = 24


def _name(s, n=NAME_MAX):
    return ("%s" % (s or "",)).replace("\n", " ").replace("\t", " ").replace("|", "/").strip()[:n]


def _hex(c):
    return "%06x" % (int(c) & 0xFFFFFF)


def slot_token(cs):
    """one clip slot as its state token (see the header)"""
    if cs.has_clip:
        c = cs.clip
        if getattr(c, "is_recording", False):
            st = "r"
        elif cs.is_triggered:
            st = "q" if getattr(cs, "will_record_on_start", False) else "t"
        elif c.is_playing:
            st = "p"
        else:
            st = "c"
        return "%s%s:%s:%s" % (st, "x" if getattr(c, "muted", False) else "", _hex(c.color), _name(c.name))
    if getattr(cs, "is_group_slot", False) and getattr(cs, "controls_other_clips", False):
        ps = getattr(cs, "playing_status", 0)   # 0 stopped, 1 playing, 2 triggered
        return "%s:-:" % ("G" if ps == 1 or cs.is_playing else "T" if ps == 2 or cs.is_triggered else "g")
    if cs.is_triggered and getattr(cs, "will_record_on_start", False):
        return "q:-:"
    return "%s:-:" % ("e" if cs.has_stop_button else "n")


def _scene_tempo(sc):
    on = getattr(sc, "tempo_enabled", None)
    t = getattr(sc, "tempo", -1)
    if on is None:
        on = t is not None and t > 0
    return t if on else None


def _scene_sig(sc):
    on = getattr(sc, "time_signature_enabled", None)
    n, d = getattr(sc, "time_signature_numerator", -1), getattr(sc, "time_signature_denominator", -1)
    if on is None:
        on = n is not None and n > 0
    return (n, d) if on else None


class Session(object):
    def __init__(self, log):
        self._log = log
        self.scenes = None          # (first, count) of the window, None: nothing shown
        self.tracks = []            # the window's tracks (objects; their structure indices are read when sent)
        self.box = None             # (first scene, rows, tracks): the Session screen's window, shown in Live (gbox)
        self.sel_track = None       # the MPC's selected track and scene (gsel; the script's sel sets the track)
        self.sel_scene = None
        self.select = None          # (track, scene): an action put its clip there, the MPC selects it (SL)
        self._sent = {}             # key -> the line last sent
        self._sent_at = 0.0

    @property
    def active(self):
        return self.scenes is not None

    # ---- helpers ----
    @staticmethod
    def _track(tracks, i):
        i = int(i)
        if 0 <= i < len(tracks) and tracks[i][0] == "t":
            return tracks[i][1]
        return None

    @staticmethod
    def _scene_index(song, scene):
        for i, sc in enumerate(song.scenes):
            if sc == scene:
                return i
        return -1

    def _slot(self, song, tracks, t, s):
        tr = self._track(tracks, t)
        s = int(s)
        if tr is None or not 0 <= s < len(tr.clip_slots):
            return None, None
        return tr, tr.clip_slots[s]

    # ---- lines ----
    def lines(self, song, tracks, now, resend_every=5.0):
        """the window's lines that changed since they were last sent (all of them every resend_every seconds)"""
        if self.scenes is None:
            return []
        scenes = list(song.scenes)
        first = max(0, min(self.scenes[0], len(scenes) - 1))
        last = min(len(scenes), first + self.scenes[1])
        sel = self._scene_index(song, self.sel_scene) if self.sel_scene is not None else 0
        playing_scenes, any_playing = set(), False
        for tr in song.tracks:   # one read per track: which scene plays, is anything queued
            try:
                p, f = tr.playing_slot_index, tr.fired_slot_index
            except AttributeError:
                continue
            if p >= 0 and not getattr(tr, "is_foldable", False):
                playing_scenes.add(p)
                any_playing = True
            if f >= 0 or f == -2:
                any_playing = True
        flags = (1 if any_playing else 0) | (2 if getattr(song, "session_record", False) else 0)
        out = {"H": "GH %d %d %d" % (len(scenes), sel, flags)}
        for k in range(first, last):
            sc = scenes[k]
            ci = getattr(sc, "color_index", -1)
            ci = -1 if ci is None else int(ci)
            col = "-" if ci < 0 else _hex(getattr(sc, "color", 0))
            tempo, sig = _scene_tempo(sc), _scene_sig(sc)
            f = (1 if sc.is_triggered else 0) | (2 if k in playing_scenes else 0) | (4 if getattr(sc, "is_empty", False) else 0)
            out["N%d" % k] = "GN %d %s %d %d %s %s %s" % (k, col, ci, f, "%.2f" % tempo if tempo else "-",
                                                      "%d/%d" % sig if sig else "-", _name(sc.name, 40) or "-")
        for tr in self.tracks:
            ti = next((i for i, (k, t) in enumerate(tracks) if k == "t" and t == tr), -1)
            if ti < 0 or tr == None:   # noqa: E711 - deleted, or no longer a track with slots
                continue
            slots = list(tr.clip_slots)[first:last]
            armed = bool(getattr(tr, "can_be_armed", False) and (tr.arm or getattr(tr, "implicit_arm", False)))
            tf = (1 if armed else 0) | (2 if getattr(tr, "is_foldable", False) else 0) | \
                 (4 if getattr(tr, "has_midi_input", False) else 0) | (8 if getattr(tr, "can_be_armed", False) else 0) | \
                 (16 if getattr(tr, "can_be_armed", False) and tr.arm else 0)
            out["C%d" % ti] = "GC %d %d %d %d %d %s" % (ti, first, tr.playing_slot_index, tr.fired_slot_index, tf,
                                                       "|".join(slot_token(cs) for cs in slots))
        out["K"] = self._clip_line(song, tracks, sel)
        self._progress(song, tracks, out)
        resend = now - self._sent_at >= resend_every
        if resend:
            self._sent_at = now
        changed = [l for k, l in out.items() if resend or self._sent.get(k) != l]
        self._sent.update(out)
        return changed

    def _clip_line(self, song, tracks, sel):
        tr = self.sel_track
        ti = next((i for i, (k, t) in enumerate(tracks) if k == "t" and t == tr), -1) if tr is not None else -1
        if ti < 0 or not 0 <= sel < len(tr.clip_slots) or not tr.clip_slots[sel].has_clip:
            return "GK -"
        c = tr.clip_slots[sel].clip
        return "GK %d %d %d %d %d %.3f %d %.4f %d %d" % (
            ti, sel, int(c.launch_mode), int(c.launch_quantization), int(c.legato), float(c.velocity_amount),
            int(c.is_midi_clip), float(c.length), int(c.looping), int(getattr(c, "color_index", -1)))

    # a playing clip's position: once, then only when the estimate breaks (the MPC extrapolates it)
    BEAT_TOL, SEC_TOL = 0.15, 0.1

    def _progress(self, song, tracks, out):
        est = getattr(self, "_est", None)
        if est is None:
            est = self._est = {}
        seen = set()
        beat, tempo = float(song.current_song_time), max(1.0, float(song.tempo))
        for tr in self.tracks:
            ti = next((i for i, (k, t) in enumerate(tracks) if k == "t" and t == tr), -1)
            if ti < 0 or tr == None:   # noqa: E711
                continue
            try:
                p = tr.playing_slot_index
            except AttributeError:
                continue
            if p < 0 or p >= len(tr.clip_slots) or not tr.clip_slots[p].has_clip:
                continue
            c = tr.clip_slots[p].clip
            if not hasattr(c, "playing_position"):
                continue
            rec = bool(getattr(c, "is_recording", False))
            secs = bool(getattr(c, "is_audio_clip", False) and not getattr(c, "warping", True))
            pos, ls, le, looping = float(c.playing_position), float(c.loop_start), float(c.loop_end), bool(c.looping)
            key = (p, round(ls, 4), None if rec else round(le, 4), looping, secs, rec,
                   round(tempo, 3) if secs else None)   # a recording clip grows; seconds follow the tempo
            old = est.get(ti)
            ok = False
            if old is not None and old[0] == key:
                _, p0, b0 = old[:3]
                pred = p0 + (beat - b0) * (60.0 / tempo if secs else 1.0)
                if looping and le > ls and pred >= le:
                    pred = ls + (pred - ls) % (le - ls)
                ok = abs(pred - pos) < (self.SEC_TOL if secs else self.BEAT_TOL)
            if not ok:
                est[ti] = (key, pos, beat, "GP %d %d %.4f %.4f %s %.4f %.4f %d %d" % (
                    ti, p, pos, beat, "s" if secs else "b", ls, le, int(looping), int(rec)))
            seen.add(ti)
            out["P%d" % ti] = est[ti][3]
        for ti in [k for k in est if k not in seen]:   # stopped: forgotten (its GC line says it stopped)
            del est[ti]
            self._sent.pop("P%d" % ti, None)

    def resend(self):
        self._sent = {}

    # ---- commands ----
    def command(self, song, tracks, op, w):
        if op == "gbox":   # gbox <first scene> <rows> <track,...>: the Session screen's window, in every MPC view
            if len(w) < 4:
                self.box = None
            else:
                idx = [int(x) for x in w[3].split(",") if x.lstrip("-").isdigit()][:MAX_TRACKS]
                tr = [tracks[i][1] for i in idx if 0 <= i < len(tracks) and tracks[i][0] == "t"]
                self.box = (max(0, int(w[1])), max(1, int(w[2])), tr) if tr else None
            return
        if op == "gw":
            if len(w) < 4 or w[1] == "-":
                self.scenes, self.tracks = None, []
            else:
                self.scenes = (max(0, int(w[1])), max(1, min(MAX_SCENES, int(w[2]))))
                idx = [int(x) for x in w[3].split(",") if x.lstrip("-").isdigit()][:MAX_TRACKS]
                self.tracks = [t for t in (self._track(tracks, i) for i in idx) if t is not None]
                self._sent = {}
            return
        if op == "gsa":
            song.stop_all_clips()
        elif op == "gscap":
            song.capture_and_insert_scene()
        elif op == "gst":
            tr = self._track(tracks, w[1])
            if tr is not None:
                tr.stop_all_clips()
        elif op in ("gl", "gr", "gcnew", "gcdel", "gcerase", "gcset", "gcdup", "gcmove"):
            self._slot_command(song, tracks, op, w)
        elif op == "gsel":
            self._select(song, tracks, int(w[1]), int(w[2]))
        else:
            self._scene_command(song, op, w)

    def _select(self, song, tracks, t, s):
        """gsel: the MPC's track and scene (Live's own selection is not touched)"""
        scenes = list(song.scenes)
        if 0 <= s < len(scenes):
            self.sel_scene = scenes[s]
        tr = self._track(tracks, t) if t >= 0 else None
        if tr is not None:
            self.sel_track = tr

    def _moved(self, song, tr, s):
        """an action put its clip in slot s of tr: the MPC's selection goes there (SL)"""
        scenes = list(song.scenes)
        if 0 <= s < len(scenes):
            self.sel_scene = scenes[s]
        self.sel_track = tr
        self.select = (tr, s)

    def _slot_command(self, song, tracks, op, w):
        tr, cs = self._slot(song, tracks, w[1], w[2])
        if cs is None:
            return
        if op == "gl":
            cs.fire()
        elif op == "gr":
            self._record(song, tracks, tr, int(w[2]), float(w[3]) if len(w) > 3 else 0.0)
        elif op == "gcnew":
            if not cs.has_clip and getattr(tr, "has_midi_input", False):
                cs.create_clip(max(1.0, float(w[3])))
        elif op == "gcdel":
            if cs.has_clip:
                cs.delete_clip()
        elif op == "gcerase":
            if cs.has_clip and cs.clip.is_midi_clip:
                c = cs.clip
                if hasattr(c, "get_all_notes_extended"):   # every note, wherever it lies (also before the start)
                    c.remove_notes_by_id([n.note_id for n in c.get_all_notes_extended()])
                else:
                    c.remove_notes_extended(0, 128, 0.0, max(c.length, c.end_marker) + 1.0)
        elif op == "gcset":
            if cs.has_clip:
                self._clip_set(cs.clip, w[3], " ".join(w[4:]))
        elif op in ("gcdup", "gcmove"):
            dt, dst = self._slot(song, tracks, w[3], w[4])
            if dst is None or not cs.has_clip or (dt == tr and int(w[4]) == int(w[2])):
                return
            song.begin_undo_step()
            try:
                cs.duplicate_clip_to(dst)
                if op == "gcmove":
                    cs.delete_clip()
            finally:
                song.end_undo_step()
            self._moved(song, dt, int(w[4]))

    @staticmethod
    def _clip_set(c, prop, v):
        if prop == "launch_mode":
            c.launch_mode = max(0, min(3, int(float(v))))
        elif prop == "launch_quantization":
            c.launch_quantization = max(0, min(14, int(float(v))))
        elif prop == "legato":
            c.legato = bool(int(float(v)))
        elif prop == "velocity_amount":
            c.velocity_amount = max(0.0, min(1.0, float(v)))
        elif prop == "color_index":
            c.color_index = max(0, min(69, int(float(v))))
        elif prop == "name":
            c.name = v

    def _record(self, song, tracks, tr, s, beats):
        """into slot s or the first empty one below it (a new scene at the end when there is none), fixed length, on
        the arm the track has (the pads' implicit arm records into a slot like a real one); an
        unarmed track is not armed for it (the MPC says so and sends nothing)"""
        if not (getattr(tr, "can_be_armed", False) and (tr.arm or getattr(tr, "implicit_arm", False))):
            return
        slots = list(tr.clip_slots)
        k = next((i for i in range(s, len(slots)) if not slots[i].has_clip), None)
        song.begin_undo_step()
        try:
            if k is None:
                song.create_scene(-1)
                slots = list(tr.clip_slots)
                k = len(slots) - 1
            if beats > 0:
                slots[k].fire(record_length=beats)
            else:
                slots[k].fire()
        finally:
            song.end_undo_step()
        self._moved(song, tr, k)

    def _scene_command(self, song, op, w):
        scenes = list(song.scenes)
        s = int(w[1]) if len(w) > 1 else -1
        if not 0 <= s < len(scenes):
            return
        sc = scenes[s]
        if op == "gsf":   # fire, not fire_as_selected: that one moves Live's selected scene (the person in Live's)
            sc.fire()
        elif op == "gsdup":
            song.duplicate_scene(s)
            self.sel_scene = list(song.scenes)[s + 1]
            self.select = (None, s + 1)
        elif op == "gsins":
            song.create_scene(s + 1)
            self.sel_scene = list(song.scenes)[s + 1]
            self.select = (None, s + 1)
        elif op == "gsdel":
            if len(scenes) > 1:
                song.delete_scene(s)
        elif op == "gsname":
            sc.name = " ".join(w[2:])
        elif op == "gscol":
            sc.color_index = max(0, min(69, int(w[2])))
        elif op == "gstempo":
            if w[2] == "off":
                sc.tempo_enabled = False
            else:
                sc.tempo = max(20.0, min(999.0, float(w[2])))
                sc.tempo_enabled = True
        elif op == "gssig":
            if w[2] == "off":
                sc.time_signature_enabled = False
            else:
                sc.time_signature_numerator = max(1, min(99, int(w[2])))
                sc.time_signature_denominator = int(w[3]) if int(w[3]) in (1, 2, 4, 8, 16) else 4
                sc.time_signature_enabled = True
