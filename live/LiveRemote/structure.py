# structure.py: the song's structure (T / C / A lines) and the arrangement clips' notes (N lines), kept current by Live's
# listeners instead of reading the whole Set again and again.
#
# Reading every track, every arrangement clip (a dozen properties each) and the notes of the MIDI clips on a timer
# would cost a large Set ~12 ms of Live's main thread once a second for the structure and ~10 ms every half second for
# the notes. So every object the lines come from carries listeners on the properties the lines show; a listener only marks its object as changed, and a check reads again only what is marked. Lines of
# objects nothing changed are reused as they are (the same strings), so an unchanged Set costs almost nothing.
#
# What Live does not report is read on every check (a property without a listener on this Live version, a
# track's group, which Live has no listener for); a slow verification reads a few objects in full on every check
# anyway, compares them with what is kept, and corrects (and logs) a difference: a listener Live did not fire can make
# the MPC wrong only for as long as the rotation takes to come round to it.
#
# Live's rules: a listener must not change the Set (it only sets a flag here); a deleted object equals None; Live hands
# out fresh wrapper objects (compare with ==, key by _live_ptr); listeners are removed from objects that are gone or
# are left (a deleted object raises: ignored).
import zlib

NOTES_PER_CLIP = 400       # notes per clip sent for previews (N lines)
VERIFY_CLIPS = 6           # clips read in full on each structure check (the safety rotation)
VERIFY_NOTES = 1           # clips whose notes are read in full on each notes check

TRACK_PROPS = ("name", "color", "mute", "solo", "arm", "fold_state")
CLIP_PROPS = ("name", "color", "muted", "looping", "loop_start", "loop_end", "start_marker", "end_marker", "start_time",
              "end_time")
AUDIO_PROPS = ("warping", "warp_markers", "file_path")


def _clean(text):
    return (text or "").replace("\n", " ").replace("\t", " ").strip() or "-"


def _ptr(o):
    return getattr(o, "_live_ptr", None) or id(o)


def _gone(o):
    return o is None or o == None   # noqa: E711 - a deleted Live object equals None


class Watch(object):
    """Listeners added to Live objects, removed together. add() says whether Live offers the listener."""
    __slots__ = ("added",)

    def __init__(self):
        self.added = []

    def add(self, obj, prop, cb):
        add = getattr(obj, "add_%s_listener" % prop, None)
        if add is None:
            return False
        try:
            add(cb)
        except Exception:  # noqa: BLE001 - not listenable on this object (Live raises)
            return False
        self.added.append((obj, prop, cb))
        return True

    def clear(self):
        for obj, prop, cb in self.added:
            try:
                if getattr(obj, "%s_has_listener" % prop)(cb):
                    getattr(obj, "remove_%s_listener" % prop)(cb)
            except Exception:  # noqa: BLE001 - the object is gone
                pass
        self.added = []


class ClipEntry(object):
    """One arrangement clip: its C (and A) line without the track index, and its notes (N payloads)."""

    def __init__(self, clip, owner):
        self.clip, self.owner = clip, owner
        cache = owner.cache
        self.watch = Watch()
        self.dirty, self.notes_dirty = True, True
        self.polled = ()            # properties Live gives no listener for: read on every check
        self.seen = None            # their values as last read
        self.notes_heard = False    # the notes listener is there
        self.c_rest = self.a_rest = None
        self.wave = None            # (file id, path) of an audio clip
        self.notes = None           # the N payloads (chunks of "pitch start duration")
        self.nlines, self.nkey = None, None   # the N lines as last built, for (track index, start)
        self.start = 0.0
        self.midi = bool(clip.is_midi_clip)

        def changed():
            self.dirty = True
            owner.blocks_dirty = True
            cache.changed = True

        def notes_changed():
            self.notes_dirty = True
            cache.notes_changed = True

        def moved():   # Live keeps the track's clips in time order: the list is read again
            self.dirty = True
            owner.clips_dirty = True
            cache.changed = True

        props = CLIP_PROPS + (() if self.midi else AUDIO_PROPS)
        missing = []
        for p in props:
            if not self.watch.add(clip, p, moved if p == "start_time" else changed):
                missing.append(p)
        self.polled = tuple(missing)
        if self.midi:
            self.notes_heard = self.watch.add(clip, "notes", notes_changed)

    def detach(self):
        self.watch.clear()

    def poll(self):
        """the properties without a listener: read on every check, compared with the last"""
        if not self.polled:
            return
        c = self.clip
        try:
            now = tuple(_value(p, getattr(c, p)) for p in self.polled)
        except Exception:  # noqa: BLE001 - deleted meanwhile: the list is read again
            self.owner.clips_dirty = True
            return
        if now != self.seen:
            self.seen = now
            self.dirty = True
            if "start_time" in self.polled:   # it may have moved: Live's order of the track's clips
                self.owner.clips_dirty = True

    def read(self, request_wave):
        """the C and A lines (without the track index) from Live"""
        c = self.clip
        self.start = c.start_time
        content_end = -1.0   # audio: where the sample ends, in clip beats (-1: unknown / MIDI)
        if c.is_audio_clip and c.warping:
            try:
                content_end = max(m.beat_time for m in c.warp_markers)
            except ValueError:
                pass
        self.c_rest = "%.4f %.4f %06x %d %d %.4f %.4f %.4f %.4f %d %s" % (
            c.start_time, c.end_time, c.color & 0xFFFFFF, int(c.is_midi_clip), int(c.looping), c.loop_start, c.loop_end,
            c.start_marker, content_end, int(c.muted), _clean(c.name))
        self.a_rest, self.wave = (audio_rest(c, request_wave) if c.is_audio_clip else (None, None))
        if self.polled:
            self.seen = tuple(_value(p, getattr(c, p)) for p in self.polled)
        self.dirty = False

    def read_notes(self):
        """the N payloads of a MIDI clip (at most NOTES_PER_CLIP notes: previews)"""
        notes = self.clip.get_notes_extended(0, 128, -10000.0, 100000.0)
        out, chunk = [], []
        for n in list(notes)[:NOTES_PER_CLIP]:
            chunk.append("%d %.3f %.3f" % (n.pitch, n.start_time, n.duration))
            if len(chunk) == 40:
                out.append(" ".join(chunk))
                chunk = []
        if chunk:
            out.append(" ".join(chunk))
        self.notes_dirty = False
        return out


def _value(prop, v):
    """a property's value in a comparable form (warp markers: their beat and sample times)"""
    return tuple((m.beat_time, m.sample_time) for m in v) if prop == "warp_markers" else v


def audio_rest(c, request_wave):
    """A <track> <clip start> <file id> <warping> <beat:seconds ...> without the track: what the MPC needs to draw the
    waveform (peaks come from lrhelper, keyed by file id). Unwarped clips play in real time at the song tempo."""
    path = c.file_path or ""
    fid = zlib.crc32(path.encode("utf-8", "replace")) & 0xFFFFFFFF
    if path:
        request_wave(fid, path)
    marks = ""
    if c.warping:   # the markers around the clip's region (plus one either side), not a whole long recording's
        ms = list(c.warp_markers)
        lo = min(c.start_marker, c.loop_start) - 4
        hi = max(c.end_marker, c.loop_end) + 4
        keep = [k for k, m in enumerate(ms) if lo <= m.beat_time <= hi]
        if keep:
            ms = ms[max(0, keep[0] - 1):keep[-1] + 2]
        ms = ms[:250]
        marks = " ".join("%.4f:%.5f" % (m.beat_time, m.sample_time) for m in ms)
    return "%.4f %08x %d %s" % (c.start_time, fid, int(c.warping), marks), ((fid, path) if path else None)


class TrackEntry(object):
    """One track: its T line's fields, its arrangement clips, and its lines as last built (with the index and group
    they were built for)."""

    def __init__(self, track, kind, cache):
        self.track, self.kind, self.cache = track, kind, cache
        self.foldable = kind == "t" and bool(getattr(track, "is_foldable", False))
        self.armable = bool(getattr(track, "can_be_armed", False))
        self.watch = Watch()
        self.dirty = True           # the T line's fields
        self.clips_dirty = True     # the list of clips
        self.blocks_dirty = True    # a clip's lines
        self.polled, self.seen = (), None
        self.fields = None
        self.clips = []             # ClipEntry, in Live's order
        self.has_clips = kind == "t" and not self.foldable
        self.block, self.block_key = None, None
        self.midi_in = None         # has_midi_input (read once)

        def changed():
            self.dirty = True
            cache.changed = True

        def clips_changed():
            self.clips_dirty = True
            cache.changed = cache.notes_changed = True

        props = [p for p in TRACK_PROPS if (p != "arm" or self.armable) and (p != "fold_state" or self.foldable) and
                 (kind != "m" or p in ("name", "color"))]
        self.polled = tuple(p for p in props if not self.watch.add(track, p, changed))
        if self.has_clips and not self.watch.add(track, "arrangement_clips", clips_changed):
            self.polled += ("arrangement_clips",)

    def detach(self):
        self.watch.clear()
        for e in self.clips:
            e.detach()
        self.clips = []

    def current(self):
        """the clips as kept are Live's now: Live reports their list and their starts, and nothing is pending"""
        return not self.clips_dirty and "arrangement_clips" not in self.polled and \
            all(c.c_rest is not None and not c.dirty and "start_time" not in c.polled for c in self.clips)

    def poll(self):
        if not self.polled:
            return
        t = self.track
        now = []
        for p in self.polled:
            if p == "arrangement_clips":
                try:
                    now.append(tuple(_ptr(c) for c in t.arrangement_clips))
                except Exception:  # noqa: BLE001
                    now.append(())
            else:
                now.append(getattr(t, p))
        now = tuple(now)
        if now != self.seen:
            self.seen = now
            self.dirty = self.clips_dirty = True

    def read_fields(self):
        t, k = self.track, self.kind
        self.fields = (t.color & 0xFFFFFF, int(t.mute) if k != "m" else 0, int(t.solo) if k != "m" else 0,
                       int(t.arm) if self.armable else 0, int(t.fold_state) if self.foldable else 0, _clean(t.name))
        self.dirty = False

    def read_clips(self):
        """the list of clips: entries kept for the clips that are still there, new ones get their listeners"""
        old = {_ptr(e.clip): e for e in self.clips}
        try:
            clips = list(self.track.arrangement_clips) if self.has_clips else []
        except Exception:  # noqa: BLE001 - group tracks have none
            clips = []
        out = []
        for c in clips:
            e = old.pop(_ptr(c), None)
            if e is not None and _gone(e.clip):   # Live put a new clip where a deleted one was
                e.detach()
                e = None
            if e is None:
                e = ClipEntry(c, self)
            out.append(e)
        for e in old.values():
            e.detach()
        self.clips = out
        self.clips_dirty = False
        self.blocks_dirty = True


class SongCache(object):
    """The tracks (in the structure's order) with their lines, kept by listeners."""

    def __init__(self, log):
        self._log = log
        self.song = None
        self.watch = Watch()
        self.list_dirty = True
        self.entries = {}           # _live_ptr -> TrackEntry
        self.order = []             # [(kind, track)] as the structure lists them
        self._verify_at = 0
        self._notes_at = 0
        self.missed = 0             # differences the verification found (a listener Live did not fire)
        self.changed = True         # a listener fired since the last check: check soon
        self.notes_changed = True   # a clip's notes (or a track's clips) changed
        self.list_heard = False

    def detach(self):
        self.watch.clear()
        for e in self.entries.values():
            e.detach()
        self.entries = {}
        self.order = []
        self.list_dirty = True
        self.song = None

    def _attach_song(self, song):
        self.detach()
        self.song = song

        def list_changed():
            self.list_dirty = True
            self.changed = self.notes_changed = True

        self.list_heard = all([self.watch.add(song, p, list_changed) for p in ("tracks", "return_tracks")])

    # ---- the tracks ----
    def tracks(self, song):
        """[(kind, track)]: the tracks, the returns, the main track; read again when Live says the list changed"""
        if song is not self.song:
            self._attach_song(song)
        if self.list_dirty or not self.list_heard:
            order = [("t", t) for t in song.tracks] + [("r", t) for t in song.return_tracks] + [("m", song.master_track)]
            if self.list_heard and order == self.order and len(order) == len(self.order):
                self.list_dirty = False
                return self.order
            keep = {}
            for kind, t in order:
                p = _ptr(t)
                e = self.entries.pop(p, None)
                if e is not None and (_gone(e.track) or e.kind != kind or not e.track == t):
                    e.detach()
                    e = None
                keep[p] = e if e is not None else TrackEntry(t, kind, self)
            for e in self.entries.values():
                e.detach()
            self.entries = keep
            self.order = order
            self.list_dirty = False
        return self.order

    def entry(self, t):
        return self.entries.get(_ptr(t))

    def track_lines(self, i, kind, t, group, request_wave):
        """the T line and the C / A lines of the track at index i (group: its group's index)"""
        e = self.entries.get(_ptr(t))
        if e is None:   # not in the list read last (tests build the list themselves): a one-off entry
            e = self.entries[_ptr(t)] = TrackEntry(t, kind, self)
        e.poll()
        if e.dirty or e.fields is None:
            e.read_fields()
            e.block = None
        if e.has_clips:
            for c in e.clips:
                c.poll()
            if e.clips_dirty:
                e.read_clips()
            for c in e.clips:
                if c.dirty or c.c_rest is None:
                    c.read(request_wave)
                    e.blocks_dirty = True
        key = (i, group)
        if e.block is None or e.blocks_dirty or e.block_key != key:
            k = "g" if e.foldable else kind
            col, mute, solo, arm, fold, name = e.fields
            lines = ["T %d %s %d %06x %d %d %d %d %s" % (i, k, group, col, mute, solo, arm, fold, name)]
            for c in e.clips:
                lines.append("C %d %s" % (i, c.c_rest))
                if c.a_rest is not None:
                    lines.append("A %d %s" % (i, c.a_rest))
            e.block, e.block_key, e.blocks_dirty = lines, key, False
        return e.block

    def waves(self):
        """(file id, path) of every audio clip: lrhelper is asked for them now and then (it may have restarted)"""
        seen = set()
        for e in self.entries.values():
            for c in e.clips:
                if c.wave is not None and c.wave[0] not in seen:
                    seen.add(c.wave[0])
                    yield c.wave

    def verify(self, request_wave, n=VERIFY_CLIPS):
        """the safety rotation: a few clips (and one track) read in full and compared with what is kept"""
        clips = [c for kind, t in self.order for c in (self.entries[_ptr(t)].clips if _ptr(t) in self.entries else [])]
        if self.order:
            self._verify_at %= max(1, len(self.order))
            kind, t = self.order[self._verify_at]
            e = self.entries.get(_ptr(t))
            if e is not None and e.fields is not None and not e.dirty and not e.clips_dirty and not _gone(t):
                was = e.fields   # (a change Live reported and not yet read is no miss)
                e.read_fields()
                if e.fields != was:
                    self._missed("track %s" % e.fields[-1])
                    e.block = None
                if e.has_clips:
                    try:
                        ptrs = [_ptr(c) for c in t.arrangement_clips]
                    except Exception:  # noqa: BLE001
                        ptrs = []
                    if ptrs != [_ptr(c.clip) for c in e.clips]:
                        self._missed("clips of %s" % e.fields[-1])
                        e.clips_dirty = True
            self._verify_at += 1
        if not clips:
            return
        self._notes_at %= len(clips)
        for k in range(min(n, len(clips))):
            c = clips[(self._notes_at + k) % len(clips)]
            if c.dirty or c.c_rest is None or _gone(c.clip):
                continue
            was = (c.c_rest, c.a_rest)
            try:
                c.read(request_wave)
            except Exception:  # noqa: BLE001 - deleted meanwhile
                c.owner.clips_dirty = True
                continue
            if (c.c_rest, c.a_rest) != was:
                self._missed("clip %s" % c.c_rest)
                c.owner.blocks_dirty = True
        self._notes_at += min(n, len(clips))

    def _missed(self, what):
        self.missed += 1
        if self.missed <= 20:
            self._log("structure: a change Live did not report: %s" % what[:120])


class NotesCache(object):
    """The N lines of the MIDI arrangement clips, per clip, read again when Live reports the clip's notes changed."""

    def __init__(self, songcache, log):
        self.sc = songcache
        self._log = log
        self._rr = 0
        self._verify = 0
        self.missed = 0

    def lines(self, tracks, sel, recording, rotate=2):
        """N lines for every MIDI track. A clip whose notes Live reports is read when they changed; one without the
        listener (an older Live): the selected track and its neighbours on every check, the others a few
        at a time in rotation. A take being recorded is read on every check."""
        midi = []
        for i, (k, t) in enumerate(tracks):
            e = self.sc.entry(t) if k == "t" else None
            if e is None or e.foldable or _gone(t):
                continue
            if e.midi_in is None:   # a track's kind (MIDI or audio) never changes
                e.midi_in = bool(t.has_midi_input)
            if e.midi_in:
                midi.append(i)
        fresh = set(i for i in (sel - 1, sel, sel + 1) if i in midi)
        others = [i for i in midi if i not in fresh]
        for _ in range(min(rotate, len(others))):
            self._rr = (self._rr + 1) % len(others)
            fresh.add(others[self._rr])
        out, all_clips = [], []
        for i in midi:
            t = tracks[i][1]
            e = self.sc.entry(t)
            if e.clips_dirty:
                e.read_clips()
            for c in e.clips:
                if not c.midi:
                    continue
                all_clips.append(c)
                stale = c.notes is None or c.notes_dirty or not c.notes_heard and i in fresh
                if not stale and recording:   # a take: its notes as they come
                    try:
                        stale = bool(c.clip.is_recording)
                    except Exception:  # noqa: BLE001
                        stale = False
                try:
                    if stale:
                        c.notes, c.nlines = c.read_notes(), None
                    start = c.start if c.c_rest is not None and not c.dirty else c.clip.start_time
                except Exception:  # noqa: BLE001 - deleted meanwhile
                    e.clips_dirty = True
                    continue
                if c.nlines is None or c.nkey != (i, start):
                    c.nlines, c.nkey = ["N %d %.4f %s" % (i, start, chunk) for chunk in c.notes], (i, start)
                out.extend(c.nlines)
        self._verify_rotation(all_clips)
        return out

    def _verify_rotation(self, clips):
        """the safety rotation: a few clips' notes read in full and compared with what is kept"""
        if not clips:
            return
        self._verify %= len(clips)
        for k in range(min(VERIFY_NOTES, len(clips))):
            c = clips[(self._verify + k) % len(clips)]
            if c.notes is None or not c.notes_heard or c.notes_dirty:
                continue
            try:
                now = c.read_notes()
            except Exception:  # noqa: BLE001
                continue
            if now != c.notes:
                self.missed += 1
                if self.missed <= 20:
                    self._log("notes: a change Live did not report (clip at %.2f)" % c.start)
                c.notes, c.nlines = now, None
        self._verify += min(VERIFY_NOTES, len(clips))
