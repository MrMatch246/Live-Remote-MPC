# userq: the user Q-Link bank (Q-Link Edit, Shift + Sample Edit): 16 slots, each any parameter of any track
# (a device's, or a track's volume / pan / send), four at a time on the Q-Links. A slot is filled with the parameter
# touched last (on the MPC's device page or Mixer, or selected in Live's window). The slots are kept in the Set itself
# (song.set_data), so they come back with the Set and travel with it.
#
# A slot names its parameter by place and name (track, device path, parameter index; each with its name), so it
# survives Live's object handles changing; when the place no longer holds that name (tracks or devices moved), the
# names are searched for. A slot whose parameter is gone shows as missing, never as another parameter.
#
# Lines (tab separated):
#   UQ <slot> <state> <value 0..1> <neutral 0..1> <rrggbb> <track> <device> <parameter> <value text> <steps>
#        [<track>:<pid>]
#        state: 0 empty, 1 assigned, 2 assigned but missing; steps: a list parameter's number of choices (0 continuous);
#        the last: the parameter as automation.py's lists name it (an assigned slot; "-" unknown)
#   UQT <name>                  the parameter an Assign would put in a slot ("-" none): "<track> / <device>: <name>"
# Commands:
#   uq 1|0                      stream on / off (the MPC shows / leaves its Q-Links page); off ends open gestures
#   uq_assign <slot>            the touched parameter into the slot (one undo-free change of the Set's data)
#   uq_clear <slot>
#   uq_turn <slot> <steps> <fine 0|1>   list parameters: steps choices; else 1/200 of the range a step (fine 1/1000)
#   uq_touch <slot> 1|0         begin / end an automation gesture
import json
import time

NSLOTS = 16
KEY = "liveremote_qlinks"
RESEND = 5.0
VALUES_EVERY = 0.08


def _clean(text):
    return (text or "").replace("\t", " ").replace("\n", " ").strip() or "-"


def _text(p):
    try:
        s = p.str_for_value(p.value)
    except Exception:  # noqa: BLE001
        s = ""
    return _clean(s)


def _norm(p):
    return (p.value - p.min) / (p.max - p.min) if p.max > p.min else 0.0


def _devices(container, path=()):
    """every device in a track (racks' chains included) with its path of indices: (path, device)"""
    for di, d in enumerate(getattr(container, "devices", [])):
        here = path + (di,)
        yield here, d
        for ci, ch in enumerate(getattr(d, "chains", []) or []):
            for sub in _devices(ch, here + (ci,)):
                yield sub


def _device_at(track, path):
    cur, d = track, None
    try:
        k = 0
        while k < len(path):
            d = list(cur.devices)[path[k]]
            k += 1
            if k < len(path):
                cur = list(d.chains)[path[k]]
                k += 1
        return d
    except (IndexError, AttributeError):
        return None


class UserQLinks(object):
    def __init__(self, log):
        self._log = log
        self.on = False
        self._slots = None       # [ref or None] * NSLOTS, read from the Set on first use
        self._song_id = None
        self._sent = {}
        self._resent = 0.0
        self._read = 0.0
        self._touched_sent = None
        self._gestures = {}      # slot -> parameter with an open gesture

    # ---- the Set's data ----
    def _load(self, song):
        sid = (id(song), getattr(song, "file_path", ""))   # another Set opened: its own slots
        if self._slots is not None and self._song_id == sid:
            return
        self._song_id = sid
        self._slots = [None] * NSLOTS
        try:
            data = json.loads(song.get_data(KEY, "") or "[]")
            for i, ref in enumerate(data[:NSLOTS]):
                self._slots[i] = ref if isinstance(ref, dict) else None
        except Exception as e:  # noqa: BLE001
            self._log("user Q-Links: %r" % (e,))

    def _save(self, song):
        try:
            song.set_data(KEY, json.dumps(self._slots))
        except Exception as e:  # noqa: BLE001
            self._log("user Q-Links: %r" % (e,))

    # ---- naming a parameter, finding it again ----
    @staticmethod
    def ref_of(tracks, track, p):
        """the slot's description of parameter p on track (tracks: the script's flat [(kind, track)])"""
        ti = next((i for i, (_k, t) in enumerate(tracks) if t == track), -1)
        if ti < 0:
            return None
        ref = {"t": ti, "tn": track.name, "pn": p.name}
        m = getattr(track, "mixer_device", None)
        if m is not None:
            if p == m.volume:
                return dict(ref, m="v")
            if p == m.panning:
                return dict(ref, m="p")
            for k, sp in enumerate(m.sends):
                if p == sp:
                    return dict(ref, m="s%d" % k)
        for path, d in _devices(track):
            for pi, q in enumerate(d.parameters):
                if q == p:
                    return dict(ref, d=list(path), dn=d.name, p=pi)
        return None

    @staticmethod
    def _param_in(track, ref):
        if "m" in ref:
            m = getattr(track, "mixer_device", None)
            if m is None:
                return None, None
            w = ref["m"]
            if w == "v":
                return m.volume, None
            if w == "p":
                return m.panning, None
            sends = list(m.sends)
            k = int(w[1:])
            return (sends[k] if k < len(sends) else None), None
        d = _device_at(track, tuple(ref.get("d", ())))
        if d is not None and d.name == ref.get("dn"):
            ps = list(d.parameters)
            pi = ref.get("p", -1)
            if 0 <= pi < len(ps) and ps[pi].name == ref.get("pn"):
                return ps[pi], d
        for _path, d in _devices(track):   # moved: by names
            if d.name == ref.get("dn"):
                for q in d.parameters:
                    if q.name == ref.get("pn"):
                        return q, d
        return None, None

    def resolve(self, tracks, ref):
        """(track, parameter, device) or (None, None, None)"""
        ti = ref.get("t", -1)
        cands = []
        if 0 <= ti < len(tracks) and tracks[ti][1].name == ref.get("tn"):
            cands.append(tracks[ti][1])
        cands += [t for _k, t in tracks if t.name == ref.get("tn") and t not in cands]
        for t in cands:
            p, d = self._param_in(t, ref)
            if p is not None:
                return t, p, d
        return None, None, None

    @staticmethod
    def name_of(track, p, device):
        return "%s / %s: %s" % (_clean(track.name), _clean(device.name) if device is not None else "Mixer", _clean(p.name))

    # ---- lines ----
    where = None   # (track, parameter) -> "<track>:<pid>" (the script's Automation), for the slot's automation state

    def _slot_line(self, tracks, i):
        ref = self._slots[i]
        if ref is None:
            return "UQ\t%d\t0\t0\t0\t000000\t-\t-\t-\t-\t0" % i
        t, p, d = self.resolve(tracks, ref)
        if p is None:
            return "UQ\t%d\t2\t0\t0\t000000\t%s\t%s\t%s\t-\t0" % (
                i, _clean(ref.get("tn")), _clean(ref.get("dn", "Mixer")), _clean(ref.get("pn")))
        steps = len(p.value_items) if getattr(p, "is_quantized", False) else 0
        neutral = 0.5 if p.min < 0 < p.max and abs(p.min + p.max) < 1e-6 else 0.0
        where = self.where(t, p) if self.where is not None else "-"
        return "UQ\t%d\t1\t%.4f\t%.2f\t%06x\t%s\t%s\t%s\t%s\t%d\t%s" % (
            i, _norm(p), neutral, getattr(t, "color", 0) & 0xFFFFFF, _clean(t.name),
            _clean(d.name) if d is not None else "Mixer", _clean(p.name), _text(p), steps, where)

    def lines(self, song, tracks, touched, now=None):
        """the changed UQ lines (all every RESEND) and the parameter an Assign would take (touched: (track, p))"""
        self._load(song)
        now = time.time() if now is None else now
        out = []
        if now - self._read >= VALUES_EVERY:
            self._read = now
            full = now - self._resent >= RESEND
            if full:
                self._resent = now
            for i in range(NSLOTS):
                try:
                    line = self._slot_line(tracks, i)
                except Exception:  # noqa: BLE001 - a track deleted while we read it
                    continue
                if full or self._sent.get(i) != line:
                    self._sent[i] = line
                    out.append(line)
            name = "-"
            if touched is not None:
                try:
                    ref = self.ref_of(tracks, touched[0], touched[1])
                    t, p, d = self.resolve(tracks, ref) if ref else (None, None, None)
                    if p is not None:
                        name = self.name_of(t, p, d)
                except Exception:  # noqa: BLE001
                    pass
            line = "UQT\t" + name
            if full or line != self._touched_sent:
                self._touched_sent = line
                out.append(line)
        return out

    # ---- commands ----
    def end_gestures(self):
        for p in self._gestures.values():
            try:
                p.end_gesture()
            except Exception:  # noqa: BLE001
                pass
        self._gestures = {}

    def command(self, song, tracks, touched, op, w):
        self._load(song)
        if op == "uq":
            self.on = len(w) > 1 and w[1] == "1"
            self._sent, self._touched_sent = {}, None
            if not self.on:
                self.end_gestures()
            return
        if len(w) < 2:
            return
        i = int(w[1])
        if not 0 <= i < NSLOTS:
            return
        if op == "uq_assign":
            ref = self.ref_of(tracks, touched[0], touched[1]) if touched is not None else None
            if ref is not None:
                self._slots[i] = ref
                self._save(song)
                self._sent.pop(i, None)
            return
        if op == "uq_clear":
            self._slots[i] = None
            self._save(song)
            self._sent.pop(i, None)
            g = self._gestures.pop(i, None)
            if g is not None:
                g.end_gesture()
            return
        ref = self._slots[i]
        _t, p, _d = self.resolve(tracks, ref) if ref else (None, None, None)
        if p is None or not getattr(p, "is_enabled", True):
            return
        if op == "uq_turn" and len(w) > 3:
            steps, fine = int(w[2]), w[3] == "1"
            if getattr(p, "is_quantized", False):
                p.value = max(p.min, min(p.max, round(p.value) + steps))
            else:
                p.value = max(p.min, min(p.max, p.value + steps * (p.max - p.min) * (0.001 if fine else 0.005)))
            self._read = 0.0   # the new value at once
        elif op == "uq_touch" and len(w) > 2:
            if w[2] == "1" and i not in self._gestures:
                try:
                    p.begin_gesture()
                    self._gestures[i] = p
                except Exception:  # noqa: BLE001
                    pass
            elif w[2] != "1" and i in self._gestures:
                try:
                    self._gestures.pop(i).end_gesture()
                except Exception:  # noqa: BLE001
                    pass
