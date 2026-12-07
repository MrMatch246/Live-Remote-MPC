# automation: what the MPC's Automation Mode and the automation marks show, for every track.
#
# State: every parameter of every track (mixer: volume, pan, sends, the main track's tempo; then each device's
# parameters in Live's order, a rack's chains depth first with their volume and pan) carries Live's automation_state
# (0 none, 1 automated, 2 overridden), kept by Live's automation_state listeners; a track's list is built again when its
# devices, chains or a device's parameters change (their listeners). A parameter's id on the MPC (pid) is its place in
# that flat list. The lists are built a few tracks a tick (TAB_BUDGET), never all at once.
#
# Curves: Live's API cannot read Arrangement automation. The saved Set (song.file_path, read only, autoset.py) has it
# exactly as of the last save: it is read on a worker thread when it was saved again (its size / time), its envelopes
# matched to the parameters by track (kind, name, order), device (class, order) and parameter (Live's order, or the
# name for plug-ins and Max devices), and mapped onto the parameter's own value range on Live's thread
# (str_for_value) when the MPC asks for a curve. A curve whose value at the playhead disagrees with Live's own value is
# sent as "not as saved" (the MPC hatches it). What Live plays while the MPC is connected is observed too (value
# listeners on every automated parameter, each track's volume and the parameter last touched on it).
#
# Lines (track: the script's flat index; pid: the parameter's place on its track):
#   PB <track> <n params> / PA <track> <pid> <state> <hash> <device>|<name> / PE <track>
#        the track's automated parameters (state 1 / 2); hash: its saved curve (0: none in the saved Set)
#   PS <track> <pid>:<state> ...          state changes (1 <-> 2) of listed parameters
#   AP <track> <pid> <state> <hash> <device>|<name>   the parameter touched last on that track (the MPC, Live's window)
#   VH <track> <pid> <hash> <n> <ok>      a saved curve follows in n points (ok 1: Live plays it at the playhead, 0:
#                                         Live plays something else there now, 2: a plug-in's or Max parameter's
#                                         saved without its range, units unknown: what is seen is not compared with it)
#   VC <track> <pid> <hash> <i0> <t>:<v>[b] ...   its points from i0 on (song beats, normalized 0..1); b: a breakpoint
#                                         (Live's; the others are the pieces of a curved segment), drawn as in Live
#   V <track> <pid> <t>:<v> ...           observed while playing          VN <track> <pid>:<v> ...  current values
#   RZ <1|0> <name>                       a reset's answer (0: a list or a switch, Live has no default for it)
# Commands: ae <track> <pid> <hash> (send the saved curve), ar <track> <pid> (reset to its default: Erase + Q-Link).
import math
import os
import re
import threading
import time

try:
    from . import autoset
except ImportError:   # the tests import it as a plain module
    import autoset

TAB_BUDGET = 0.0015        # seconds of a tick spent building parameter lists
CHECK_SET_EVERY = 0.25     # the saved Set's size / time (an os.stat)
SET_REST = 0.3             # a save is read once the file has rested this long (Live writes it in parts)
HELPER_ASK_EVERY = 1.0     # lrhelper asked again (UDP may lose it)
HELPER_WAIT = 5.0          # then the Set is read here
RESEND_EVERY = 1.0         # one track's list again (lost packets heal), round robin
OBS_FLUSH = 0.3            # observed points and current values go out together
OBS_POINT_EVERY = 0.3      # at most one observed point per parameter and this many seconds
CHUNK = 40                 # curve points per line
MAX_PARAMS = 4096          # per track
GAIN_FLOOR = -70.0         # dB: Live's smallest volume / send gain (0.0003162) is "-inf dB"
VERIFY_TOL = 0.02          # normalized: a saved curve this far from Live's value at the playhead is "not as saved"


def _clean(s):
    return (str(s) if s is not None else "").replace("\n", " ").replace("\t", " ").replace("|", "/").strip()


def _ptr(o):
    return getattr(o, "_live_ptr", None) or id(o)


def _norm(p, v):
    lo, hi = p.min, p.max
    return (v - lo) / (hi - lo) if hi > lo else 0.0


class Tab(object):
    """one track's parameters: [(param, device name, scope, place)]; scope: "m" mixer, "c" a chain's mixer, else the
    device path (device index, chain index, device index, ...); place: the mixer key, or (k, device class)"""

    def __init__(self, track):
        self.track = track
        self.params = []
        self.state = []
        self.ptrs = {}
        self.cbs = []        # (param, automation_state listener)
        self.scbs = []       # (object, "devices" | "parameters" | "chains", listener): structure
        self.saved = {}      # pid -> autoset.Env
        self.sent = None     # the list as last sent
        self.built = False


class Automation(object):
    def __init__(self, log, send_helper=None, cache=None):
        self._log = log
        self._send_helper = send_helper   # (request line, file) -> lrhelper
        self._cache = cache or autoset.CACHE
        self._pending = None     # (stamp, when first seen): a save waits until the file rests
        self._ask = None         # lrhelper asked to read the Set: {st, out, first, asked}
        self._loading = None     # its reading, taken a few tracks a tick
        self._tabs = {}          # track ptr -> Tab
        self._dirty = []         # tabs to build (in order)
        self._changed = set()    # (tab, pid) whose state a listener reported
        self._touched = {}       # track ptr -> pid touched last
        self._rr = 0
        self._resent = 0.0
        self._stamp = None
        self._checked = 0.0
        self._parsing = False
        self._parsed = None      # (stamp, [SavedTrack]) from the worker
        self._saved = None       # [SavedTrack] of the last read
        self._obs = {}           # param ptr -> (tab, pid, param, listener)
        self._points = {}        # (tab, pid) -> [(t, v)]
        self._obs_last = {}
        self._obs_cur = set()
        self._flushed = 0.0
        self._tables = {}        # param ptr -> conversion table
        self._rematch = []       # tracks to match with a new read of the saved Set
        self._lock = threading.Lock()
        self.out = []

    # ---- the tracks ----
    def tabs_for(self, tracks):
        """tracks: the script's flat list [(kind, track)]; new tracks get a list (built later), gone ones are dropped"""
        live = set()
        for _k, t in tracks:
            k = _ptr(t)
            live.add(k)
            if k not in self._tabs:
                tab = Tab(t)
                self._tabs[k] = tab
                self._dirty.append(tab)
        for k in [k for k in self._tabs if k not in live]:
            self._drop(self._tabs.pop(k))
        self._dirty = [t for t in self._dirty if _ptr(t.track) in self._tabs]

    def _drop(self, tab):
        self._detach(tab)
        for k in [k for k, o in self._obs.items() if o[0] is tab]:
            self._unobserve(k)
        self._changed = set(x for x in self._changed if x[0] is not tab)

    def _detach(self, tab):
        for p, cb in tab.cbs:
            try:
                if p.automation_state_has_listener(cb):
                    p.remove_automation_state_listener(cb)
            except Exception:  # noqa: BLE001 - gone with its device
                pass
        for o, what, cb in tab.scbs:
            try:
                if getattr(o, what + "_has_listener")(cb):
                    getattr(o, "remove_%s_listener" % what)(cb)
            except Exception:  # noqa: BLE001
                pass
        tab.cbs, tab.scbs = [], []

    def detach(self):
        for tab in list(self._tabs.values()):
            self._drop(tab)
        self._tabs = {}

    def _structure(self, tab, o, what):
        def cb():
            if tab not in self._dirty:
                self._dirty.append(tab)
        try:
            getattr(o, "add_%s_listener" % what)(cb)
            tab.scbs.append((o, what, cb))
        except Exception:  # noqa: BLE001 - an object without that listener
            pass

    def _build(self, tab, song):
        self._detach(tab)
        old = {_ptr(p): pid for pid, (p, _d, _s, _pl) in enumerate(tab.params)}
        t = tab.track
        params = []
        m = getattr(t, "mixer_device", None)
        if m is not None:
            params.append((m.volume, "Mixer", "m", ("vol",)))
            params.append((m.panning, "Mixer", "m", ("pan",)))
            for k, s in enumerate(m.sends):
                params.append((s, "Mixer", "m", ("send", k)))
            try:
                if t == song.master_track:
                    params.append((m.song_tempo, "Mixer", "m", ("tempo",)))
            except Exception:  # noqa: BLE001
                pass

        def devices(owner, path):
            self._structure(tab, owner, "devices")
            for di, d in enumerate(owner.devices):
                self._structure(tab, d, "parameters")
                for k, p in enumerate(d.parameters):
                    if len(params) < MAX_PARAMS:
                        params.append((p, d.name, path + (di,), (k, d.class_name)))
                if getattr(d, "can_have_chains", False):
                    self._structure(tab, d, "chains")
                    for ci, c in enumerate(d.chains):
                        cm = getattr(c, "mixer_device", None)
                        if cm is not None:
                            params.append((cm.volume, c.name, path + (di, ci), ("cvol",)))
                            params.append((cm.panning, c.name, path + (di, ci), ("cpan",)))
                        devices(c, path + (di, ci))
        try:
            devices(t, ())
        except Exception as e:  # noqa: BLE001
            self._log("automation: %r" % (e,))
        tab.params, tab.state, tab.ptrs = params, [], {}
        for pid, (p, _d, _s, _pl) in enumerate(params):
            tab.ptrs[_ptr(p)] = pid
            try:
                st = int(p.automation_state)
                cb = (lambda tab=tab, pid=pid: self._changed.add((tab, pid)))
                p.add_automation_state_listener(cb)
                tab.cbs.append((p, cb))
            except Exception:  # noqa: BLE001
                st = 0
            tab.state.append(st)
        if old and old != tab.ptrs:   # touched / observed parameters that moved
            for k in [k for k, o in self._obs.items() if o[0] is tab]:
                self._unobserve(k)
        touched = self._touched.get(_ptr(t))
        if touched is not None:
            p0 = next((p for p, pid in old.items() if pid == touched), None)
            self._touched[_ptr(t)] = tab.ptrs.get(p0, 0) if p0 is not None else 0
        tab.saved = self._match(tab, song) if self._saved is not None else {}
        tab.built = True
        tab.sent = None

    # ---- the tick ----
    def tick(self, song, tracks, index_of, now):
        """lines for the MPC"""
        lines = []
        self.tabs_for(tracks)
        t0 = time.time()
        while self._dirty and (time.time() - t0 < TAB_BUDGET or not any(t.built for t in self._tabs.values())):
            tab = self._dirty.pop(0)
            self._build(tab, song)
            if time.time() - t0 > TAB_BUDGET:
                break
        self._set_tick(song, now)
        relist = set()
        states = {}
        for tab, pid in list(self._changed):
            if pid >= len(tab.params):
                continue
            try:
                st = int(tab.params[pid][0].automation_state)
            except Exception:  # noqa: BLE001
                continue
            was = tab.state[pid]
            tab.state[pid] = st
            if (was == 0) != (st == 0):
                relist.add(tab)
            elif st != was:
                states.setdefault(tab, []).append("%d:%d" % (pid, st))
        self._changed = set()
        for tab in relist:
            tab.sent = None
        for tab, ss in states.items():
            ti = index_of(tab.track)
            if ti >= 0 and tab not in relist:
                lines.append("PS %d %s" % (ti, " ".join(ss)))
        for tab in self._tabs.values():   # a list that changed (or was never sent) goes now
            if tab.built and tab.sent is None:
                lines += self._list_lines(tab, index_of)
        if now - self._resent >= RESEND_EVERY and self._tabs:   # one list again, round robin
            self._resent = now
            tabs = [t for t in self._tabs.values() if t.built]
            if tabs:
                self._rr = (self._rr + 1) % len(tabs)
                lines += self._list_lines(tabs[self._rr], index_of)
        self._observe_tick(song, index_of, now, lines)
        lines += self.out
        self.out = []
        return lines

    def _list_lines(self, tab, index_of):
        ti = index_of(tab.track)
        if ti < 0:
            return []
        out = ["PB %d %d" % (ti, len(tab.params))]
        for pid, st in enumerate(tab.state):
            if st:
                out.append("PA %d %d %d %d %s" % (ti, pid, st, self._hash(tab, pid), self._label(tab, pid)))
        out.append("PE %d" % ti)
        tab.sent = out
        return out

    def _hash(self, tab, pid):
        e = tab.saved.get(pid)
        return e.hash if e is not None else 0

    def _label(self, tab, pid):
        p, dev = tab.params[pid][0], tab.params[pid][1]
        return "%s|%s" % (_clean(dev), _clean(getattr(p, "name", "")))

    # ---- parameters by Live object ----
    def find(self, track, p, song=None):
        """(tab, pid) of a parameter on a track; the track's list is built now if it was not yet"""
        tab = self._tabs.get(_ptr(track))
        if tab is None or p is None:
            return None, None
        if not tab.built or (tab in self._dirty and _ptr(p) not in tab.ptrs):
            if tab in self._dirty:
                self._dirty.remove(tab)
            self._build(tab, song)
        pid = tab.ptrs.get(_ptr(p))
        return (tab, pid) if pid is not None else (None, None)

    def where(self, track, p, index_of):
        """"<track>:<pid>" of a parameter, for the MPC's Q-Link slots ("-" unknown)"""
        tab, pid = self.find(track, p)
        if tab is None:
            return "-"
        ti = index_of(tab.track)
        return "%d:%d" % (ti, pid) if ti >= 0 else "-"

    def touched(self, track, p, index_of, song=None):
        """a parameter touched (on the MPC or in Live's window): the track's lane shows it (AP); 1: it is on the track"""
        tab, pid = self.find(track, p, song)
        if tab is None:
            return False
        self._touched[_ptr(tab.track)] = pid
        ti = index_of(tab.track)
        if ti >= 0:
            self.out.append("AP %d %d %d %d %s" % (ti, pid, tab.state[pid], self._hash(tab, pid), self._label(tab, pid)))
            self._obs_cur.add((tab, pid))
        return True

    def param(self, ti, pid, tracks):
        if not (0 <= ti < len(tracks)):
            return None, None
        tab = self._tabs.get(_ptr(tracks[ti][1]))
        if tab is None or not tab.built or not (0 <= pid < len(tab.params)):
            return None, None
        return tab, pid

    def reset(self, ti, pid, tracks):
        """Erase + Q-Link: the parameter to its default (Live's default_value); a list or a switch has none. On an
        automated parameter this overrides its automation, as turning it would (Live then lights Re-Enable)."""
        tab, pid = self.param(ti, pid, tracks)
        if tab is None:
            self.out.append("RZ 0 -")
            return
        p = tab.params[pid][0]
        name = _clean(getattr(p, "name", ""))
        if getattr(p, "is_quantized", False):
            self.out.append("RZ 0 %s" % name)
            return
        try:
            d = float(p.default_value)
        except Exception:  # noqa: BLE001
            self.out.append("RZ 0 %s" % name)
            return
        p.value = min(max(d, p.min), p.max)
        self.out.append("RZ 1 %s" % name)

    def reset_name(self, ti, pid, tracks):
        tab, pid = self.param(ti, pid, tracks)
        return "Reset: %s" % _clean(getattr(tab.params[pid][0], "name", "")) if tab is not None else "Reset"

    # ---- observed values ----
    def _observe(self, tab, pid):
        p = tab.params[pid][0]
        k = _ptr(p)
        if k in self._obs:
            return
        cb = (lambda tab=tab, pid=pid, p=p: self._on_value(tab, pid, p))
        try:
            p.add_value_listener(cb)
        except Exception:  # noqa: BLE001
            return
        self._obs[k] = (tab, pid, p, cb)
        self._obs_cur.add((tab, pid))

    def _unobserve(self, k):
        tab, pid, p, cb = self._obs.pop(k)
        try:
            if p.value_has_listener(cb):
                p.remove_value_listener(cb)
        except Exception:  # noqa: BLE001
            pass

    def _on_value(self, tab, pid, p):
        try:
            self._obs_cur.add((tab, pid))
            if not self._playing:
                return
            now = time.time()
            if now - self._obs_last.get((tab, pid), 0.0) < OBS_POINT_EVERY:
                return
            self._obs_last[(tab, pid)] = now
            self._points.setdefault((tab, pid), []).append((self._song_time, _norm(p, p.value)))
        except Exception:  # noqa: BLE001 - a listener never raises into Live
            pass

    _playing = False
    _song_time = 0.0

    def _observe_tick(self, song, index_of, now, lines):
        try:
            self._playing, self._song_time = bool(song.is_playing), float(song.current_song_time)
        except Exception:  # noqa: BLE001
            pass
        if now - self._flushed < OBS_FLUSH:
            return
        self._flushed = now
        want = set()
        for tab in self._tabs.values():   # automated parameters, every track's volume, the touched one
            if not tab.built or not tab.params:
                continue
            want.add((tab, 0))
            tp = self._touched.get(_ptr(tab.track))
            if tp is not None and tp < len(tab.params):
                want.add((tab, tp))
            for pid, st in enumerate(tab.state):
                if st:
                    want.add((tab, pid))
        have = set((o[0], o[1]) for o in self._obs.values())
        for k in [k for k, o in self._obs.items() if (o[0], o[1]) not in want]:
            self._unobserve(k)
        for tab, pid in want - have:
            self._observe(tab, pid)
        cur = {}
        for tab, pid in self._obs_cur:
            if pid >= len(tab.params):
                continue
            p = tab.params[pid][0]
            try:
                v = _norm(p, p.value)
            except Exception:  # noqa: BLE001
                continue
            cur.setdefault(tab, []).append("%d:%.4f" % (pid, v))
            pts = self._points.get((tab, pid), [])
            if self._playing and tab.state[pid] and (not pts or abs(pts[-1][1] - v) > 1e-4):
                pts.append((self._song_time, v))   # the value it settled on
                self._points[(tab, pid)] = pts
        for (tab, pid), pts in self._points.items():
            ti = index_of(tab.track)
            if ti >= 0 and pts and pid < len(tab.state) and tab.state[pid]:
                lines.append("V %d %d %s" % (ti, pid, " ".join("%.3f:%.4f" % pt for pt in pts)))
        for tab, vs in cur.items():
            ti = index_of(tab.track)
            if ti >= 0:
                lines.append("VN %d %s" % (ti, " ".join(sorted(vs, key=lambda s: int(s.split(":")[0])))))
        self._points, self._obs_cur = {}, set()

    # ---- the saved Set ----
    def _set_tick(self, song, now):
        with self._lock:
            parsed, self._parsed = self._parsed, None
        if parsed is not None:   # a new read: every built track is matched again, a few a tick (_rematch)
            st, tracks = parsed
            self._stamp, self._saved = st, tracks
            self._rematch = [t for t in self._tabs.values() if t.built]
            self._tables = {}
        t0 = time.time()
        while self._rematch and time.time() - t0 < TAB_BUDGET:
            tab = self._rematch.pop(0)
            if not tab.built or _ptr(tab.track) not in self._tabs:
                continue
            saved = self._match(tab, song)
            if dict((k, e.hash) for k, e in saved.items()) != dict((k, e.hash) for k, e in tab.saved.items()):
                tab.saved, tab.sent = saved, None   # its list goes again with the new curves' hashes
        self._load_tick(now)
        if self._parsing or now - self._checked < CHECK_SET_EVERY:
            return
        self._checked = now
        try:
            path = song.file_path or ""
        except Exception:  # noqa: BLE001
            path = ""
        st = autoset.stamp(path) if path else None
        if st is None or st == self._stamp:
            self._pending = None
            return
        if self._pending is None or self._pending[0] != st:   # saved (again): wait until the file rests
            self._pending = (st, now)
            return
        if now - self._pending[1] < SET_REST or (self._ask is not None and self._ask["st"] == st) or \
                (self._loading is not None and self._loading["st"] == st):
            return
        out = autoset.lras_path(st[0], st, self._cache)
        self._ask = {"st": st, "out": out, "first": now, "asked": 0.0}
        self._ask_tick(now)

    # lrhelper reads the Set (helper/core/lrh_autoset.c): outside Live, so Live's own thread never waits for it. The
    # script asks ("asread"), waits for the file and takes its tracks a few a tick. A helper that does not answer:
    # the Set is read here on a worker thread instead (slow inside Live, but never lost).
    def _ask_tick(self, now):
        a = self._ask
        if a is None:
            return
        if os.path.exists(a["out"]):
            self._ask = None
            try:
                with open(a["out"], encoding="utf-8") as f:
                    text = f.read()
                self._loading = {"st": a["st"], "out": a["out"], "gen": autoset.lras_tracks(text), "tracks": [], "t0": a["first"]}
            except (OSError, ValueError):
                self._loading = None
            return
        if now - a["first"] > HELPER_WAIT or a.get("refused"):   # no helper (or no way to hand it the file): read here
            self._ask = None
            self._log("automation: the helper did not read the Set; reading it here")
            self._parsing = True
            th = threading.Thread(target=self._read, args=(a["st"],), name="LiveRemote automation")
            th.daemon = True
            th.start()
            return
        if now - a["asked"] >= HELPER_ASK_EVERY:
            a["asked"] = now
            try:
                os.makedirs(os.path.dirname(a["out"]), exist_ok=True)
            except OSError:
                pass
            if self._send_helper is not None:   # (line, path): the file handed over where it can be (setupstatus.py)
                if self._send_helper("asread\t%s\t%s" % (a["out"], a["st"][0]), a["st"][0]) is False:
                    a["refused"] = True   # never the path to the helper (macOS): read here, next tick

    def _load_tick(self, now):
        self._ask_tick(now)
        ld = self._loading
        if ld is None:
            return
        t0 = time.time()
        try:
            while time.time() - t0 < TAB_BUDGET:
                ld["tracks"].append(next(ld["gen"]))
        except StopIteration:
            self._loading = None
            self._stamp = ld["st"]   # read: no second request before the tick takes it
            with self._lock:
                self._parsed = (ld["st"], ld["tracks"])
            self._log("automation: the saved Set read by the helper, in use %.0f ms after the save was seen" % ((now - ld["t0"]) * 1000))
            self._forget_old(ld["out"])
        except (ValueError, KeyError, IndexError) as e:   # not whole: asked again
            self._loading = None
            self._log("automation: the helper's reading was not whole: %r" % (e,))
            try:
                os.remove(ld["out"])
            except OSError:
                pass

    @staticmethod
    def _forget_old(out):
        """the readings of earlier saves of the same Set go"""
        d, name = os.path.split(out)
        key = name.split("-")[0]
        try:
            for f in os.listdir(d):
                if f.startswith(key + "-") and f != name:
                    os.remove(os.path.join(d, f))
        except OSError:
            pass

    def _read(self, st):
        t0 = time.time()
        try:
            tracks = autoset.read_set(st[0], pause=lambda: time.sleep(0.002))
        except Exception as e:  # noqa: BLE001
            self._log("automation: reading the Set: %r" % (e,))
            tracks = []
        self._log("automation: the saved Set read here in %.0f ms" % ((time.time() - t0) * 1000))
        with self._lock:
            self._parsed = (st, tracks)
        self._parsing = False

    def _match(self, tab, song):
        """pid -> Env: the saved envelopes of this track's parameters"""
        saved = self._saved_track(tab, song)
        if saved is None:
            return {}
        out = {}
        mixer = dict(saved.mixer)
        for pid, (p, _d, scope, place) in enumerate(tab.params):
            if scope == "m" and place in mixer:
                out[pid] = mixer[place]
        # devices: matched by class and order, path by path
        lom = {}   # path -> [pid] of a device's parameters
        chain_mix = {}
        for pid, (p, _d, scope, place) in enumerate(tab.params):
            if scope == "m":
                continue
            if place in (("cvol",), ("cpan",)):
                chain_mix.setdefault(scope, {})[place] = pid
            else:
                lom.setdefault(scope, []).append(pid)

        def walk(saved_devs, path):
            by_class = {}
            lom_devs = sorted(set(s[len(path)] for s in lom if len(s) == len(path) + 1 and s[:len(path)] == path))
            for di in lom_devs:
                pids = lom[path + (di,)]
                cls = tab.params[pids[0]][3][1]
                by_class.setdefault(cls, []).append(di)
            seen = {}
            for sd in saved_devs:
                n = seen.get(sd.cls, 0)
                seen[sd.cls] = n + 1
                cands = by_class.get(sd.cls, [])
                if n >= len(cands):
                    continue
                di = cands[n]
                pids = lom[path + (di,)]
                for key, env in sd.params:
                    pid = self._param_of(tab, pids, key)
                    if pid is not None:
                        out[pid] = env.ranged(key[4] if key[0] == "name" and len(key) > 4 else None)
                for ci, ch in enumerate(sd.chains):
                    cm = chain_mix.get(path + (di, ci), {})
                    for key, env in ch.mixer:
                        if key in cm:
                            out[cm[key]] = env
                    walk(ch.devices, path + (di, ci))
        walk(saved.devices, ())
        return out

    @staticmethod
    def _param_of(tab, pids, key):
        if key[0] == "pos":
            return pids[key[1]] if key[1] < len(pids) else None
        name, nth, short = key[1], key[2], key[3]
        n = 0
        for pid in pids:
            p = tab.params[pid][0]
            names = (getattr(p, "original_name", ""), getattr(p, "name", ""))
            if name in names or (short and short in names):
                if n == nth:
                    return pid
                n += 1
        return None

    def _saved_track(self, tab, song):
        """the saved track of a Live track: the same kind and name, the k-th of that name"""
        t = tab.track
        try:
            kind = "m" if t == song.master_track else "r" if any(t == r for r in song.return_tracks) else "t"
            name = t.name
            same = [x for x in (song.master_track,) if kind == "m"] or \
                   [x for x in (song.return_tracks if kind == "r" else song.tracks) if x.name == name]
            nth = next((i for i, x in enumerate(same) if x == t), 0)
        except Exception:  # noqa: BLE001
            return None
        k = 0
        for s in self._saved or []:
            if s.kind == kind and (kind == "m" or s.name == name):
                if k == nth:
                    return s
                k += 1
        return None

    def plugin_format(self, song, track, dev):
        """a plug-in device's format as the saved Set has it ("vst2", "vst3", "au"), None when the Set was not read or
        the device is not in it. The device is found by its place (through rack chains), matched by class and order
        as _match matches devices."""
        if track is None or dev is None or self._saved is None:
            return None

        class _Tab(object):
            pass
        tab = _Tab()
        tab.track = track
        saved = self._saved_track(tab, song)
        if saved is None:
            return None

        def find(container, target):
            for i, d in enumerate(list(container.devices)):
                if d == target:
                    return [i]
                if getattr(d, "can_have_chains", False):
                    for ci, ch in enumerate(list(d.chains)):
                        sub = find(ch, target)
                        if sub is not None:
                            return [i, ci] + sub
            return None
        try:
            path = find(track, dev)
            lom, sav = list(track.devices), saved.devices
            while path:
                d = lom[path[0]]
                nth = sum(1 for x in lom[:path[0]] if x.class_name == d.class_name)
                cands = [x for x in sav if x.cls == d.class_name]
                if nth >= len(cands):
                    return None
                sd = cands[nth]
                if len(path) == 1:
                    return sd.plugin or None
                ci = path[1]
                if ci >= len(sd.chains):
                    return None
                lom, sav, path = list(d.chains[ci].devices), sd.chains[ci].devices, path[2:]
        except Exception:  # noqa: BLE001 - the track or device changed meanwhile
            return None
        return None

    # ---- a saved curve for the MPC ----
    def curve(self, ti, pid, tracks, song):
        """the lines of one saved curve (ae): normalized to the parameter's range; checked against Live's value now"""
        tab, pid = self.param(ti, pid, tracks)
        if tab is None:
            return []
        env = tab.saved.get(pid)
        if env is None:
            return ["VH %d %d 0 0 1" % (ti, pid)]
        p, _d, scope, place = tab.params[pid]
        conv = self._converter(tab, pid, env, song)
        # Live moves between breakpoints in the parameter's own range (a volume's fader, not its gain): the breakpoints
        # are mapped, then joined
        ev = tuple((t, min(1.0, max(0.0, _norm(p, conv(v)))), c) for t, v, c in env.events)
        norm = autoset.polyline(ev, step=env.kind == "step" or bool(getattr(p, "is_quantized", False)))
        ok = 1
        if len(place) == 2 and _identity_class(str(place[1])) and env.range is None:
            ok = 2   # a plug-in's or Max parameter's values without their saved range (units unknown): never compared
        try:
            if ok == 1 and int(p.automation_state) == 1:
                now = autoset.value_at(ev, float(song.current_song_time))
                if now is not None and abs(now - _norm(p, p.value)) > VERIFY_TOL:
                    ok = 0
        except Exception:  # noqa: BLE001
            pass
        bps = set(max(t, 0.0) for t, _v, _c in env.events if t > autoset.INITIAL)   # the breakpoints' times; the
        # pieces of a curved segment lie strictly between two of them
        out = ["VH %d %d %d %d %d" % (ti, pid, env.hash, len(norm), ok)]
        for i in range(0, len(norm), CHUNK):
            out.append("VC %d %d %d %d %s" % (ti, pid, env.hash, i, " ".join(
                "%.4f:%.4f%s" % (t, v, "b" if t in bps else "") for t, v in norm[i:i + CHUNK])))
        return out

    def _converter(self, tab, pid, env, song):
        """saved value (Live's internal units) -> the API's value of this parameter"""
        p, _d, scope, place = tab.params[pid]
        lo, hi = p.min, p.max
        clamp = lambda v: min(max(v, lo), hi)   # noqa: E731
        if env.range is not None:   # a plug-in's (MidiControllerRange) or a Max parameter's saved range
            slo, shi = env.range
            if (slo, shi) != (lo, hi):
                # the saved values are the parameter's plain values: where its displayed numbers span that range they
                # are those numbers (Analog Lab's "Delay Volume": -70 .. 12 dB, not linear in the API's 0..1), else
                # the range maps linearly (a synth's macros: 0..100)
                table = self._table(p)
                tol = (shi - slo) * 0.01
                if table and abs(table[0][0] - slo) <= tol and abs(table[-1][0] - shi) <= tol:
                    return lambda v: clamp(_lookup(table, v))
                return lambda v: clamp(lo + (v - slo) * (hi - lo) / (shi - slo))
            return clamp
        if getattr(p, "is_quantized", False) or place in (("pan",), ("cpan",), ("tempo",)):
            return clamp
        gain = place in (("vol",), ("cvol",)) or (len(place) == 2 and place[0] == "send")
        native = not gain and isinstance(place[1], str) and not _identity_class(place[1]) and not _macro(place)
        if not gain and not native:
            return clamp
        table = self._table(p)
        if not table:
            return clamp
        if gain:   # a gain; Live's quietest, -70 dB, is its fader's bottom ("-inf dB")
            table = [(max(d, GAIN_FLOOR), v) for d, v in table]
            return lambda v: clamp(_lookup(table, 20 * math.log10(v) if v > 0 else GAIN_FLOOR))
        scale = self._scale(p, env, table, song)
        return lambda v: clamp(_lookup(table, v * scale))

    def _table(self, p):
        """[(display number, value)] sorted by display: Live's own text for the parameter's values"""
        k = _ptr(p)
        if k in self._tables:
            return self._tables[k]
        pts = []
        for i in range(97):
            v = p.min + (p.max - p.min) * i / 96.0
            try:
                d = _display_number(p.str_for_value(v))
            except Exception:  # noqa: BLE001
                d = None
            if d is not None:
                pts.append((d, v))
        if len(pts) < 2 or len(set(d for d, _v in pts)) < 2:
            pts = []
        else:
            pts.sort()
        self._tables[k] = pts
        return pts

    @staticmethod
    def _scale(p, env, table, song):
        """the saved units against the displayed ones (ms / s, Hz / kHz, % / 0..1): the factor that puts the saved
        curve where Live plays it now, else the one that keeps it inside the parameter's displayed range"""
        cands = (1.0, 0.001, 1000.0, 0.01, 100.0)
        try:
            if int(p.automation_state) == 1:
                x = autoset.value_at(env.events, float(song.current_song_time))
                if x is not None:
                    return min(cands, key=lambda s: abs(_lookup(table, x * s) - p.value))
        except Exception:  # noqa: BLE001
            pass
        dlo, dhi = table[0][0], table[-1][0]
        vals = [e[1] for e in env.events]

        def miss(s):
            return sum(max(0.0, dlo - v * s) + max(0.0, v * s - dhi) for v in vals) / (dhi - dlo or 1)
        return min(cands, key=lambda s: (round(miss(s), 6), s != 1.0))


def _identity_class(cls):
    """devices whose saved values are the API's values: plug-ins and Max devices"""
    return cls in ("PluginDevice", "AuPluginDevice") or cls.startswith("MxDevice")


def _macro(place):
    return len(place) == 2 and isinstance(place[1], str) and place[1].endswith("GroupDevice") and place[0] > 0


_NUM = re.compile(r"(-?\s*inf|-?\d+(?:\.\d+)?)\s*([kmµu]?)([A-Za-z%°]*)")


def _display_number(s):
    """Live's text of a value as a number in base units ("1.00 kHz" 1000, "300 ms" 0.3, "-inf dB" -1e9); None: no number"""
    m = _NUM.search(s or "")
    if not m:
        return None
    n = m.group(1).replace(" ", "")
    if n.endswith("inf"):
        return -1e9 if n.startswith("-") else 1e9
    v = float(n)
    pre, unit = m.group(2), m.group(3)
    if pre == "k":
        v *= 1000.0
    elif pre in ("m", "µ", "u") and unit:
        v *= 0.001 if pre == "m" else 1e-6
    return v


def _lookup(table, d):
    """the value whose display is d (between two samples: interpolated)"""
    if d <= table[0][0]:
        return table[0][1]
    if d >= table[-1][0]:
        return table[-1][1]
    lo, hi = 0, len(table) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if table[mid][0] <= d:
            lo = mid
        else:
            hi = mid
    (d0, v0), (d1, v1) = table[lo], table[hi]
    return v0 if d1 == d0 else v0 + (v1 - v0) * (d - d0) / (d1 - d0)
