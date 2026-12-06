# mixer: what the Mixer (Track Mix) needs from Live: every track's volume, pan and sends with Live's own value
# strings, mute / solo / arm, and the stereo output meters, streamed while the MPC shows the mixer. Values are set
# through Live's API (normalized 0..1, as the MPC's controls are), touch and Q-Link holds become automation gestures.
#
# Lines (tab separated; a track is the script's flat index: tracks, returns, main):
#   MT <i> <mute> <solo> <arm> <volume> <volume text> <pan> <pan text> <sends>
#        mute / solo: 0 / 1 (-1: the track has none, main); arm: 0 / 1, -1 not armable
#        volume, pan: normalized 0..1 (pan 0.5 = centre); sends: <value>:<text>|... in return order, "-" for a send
#        that is off (a return's send to itself); sent when a track's line changed, all of them every RESEND
#   ML <i>:<left>:<right> ...   output meters (Live's meter scale 0..1), every tick while on
# Commands:
#   mixv 1|0                     stream on / off (the MPC shows / leaves its mixer); off ends open gestures
#   mxv <track> v|p|s<k> <0..1> set volume, pan or send k
#   mxg <track> v|p|s<k> 1|0    begin / end an automation gesture on it
import time

RESEND = 5.0
VALUES_EVERY = 0.08   # seconds between reads of the values (meters go out on every tick)


def _text(p):
    """Live's own display of a parameter's value ("-6.0 dB", "12L", "C", "-inf dB")"""
    try:
        s = p.str_for_value(p.value)
    except Exception:  # noqa: BLE001
        try:
            s = str(p)
        except Exception:  # noqa: BLE001
            s = ""
    s = (s or "").replace("\t", " ").replace("\n", " ").replace("|", "/").strip()
    return s or "-"


def _norm(p):
    return (p.value - p.min) / (p.max - p.min) if p.max > p.min else 0.0


def _param(track, which):
    """v | p | s<k> -> the track's DeviceParameter, or None"""
    m = getattr(track, "mixer_device", None)
    if m is None:
        return None
    if which == "v":
        return m.volume
    if which == "p":
        return m.panning
    if which.startswith("s"):
        try:
            k = int(which[1:])
        except ValueError:
            return None
        sends = list(m.sends)
        return sends[k] if 0 <= k < len(sends) else None
    return None


class MixerPage(object):
    def __init__(self, log):
        self._log = log
        self.on = False
        self._sent = {}          # track index -> last MT line
        self._resent = 0.0
        self._read = 0.0
        self._gestures = {}      # (track index, which) -> parameter with an open gesture

    def track_line(self, i, kind, t):
        mute = int(t.mute) if kind != "m" else -1
        solo = int(t.solo) if kind != "m" else -1
        arm = int(t.arm) if getattr(t, "can_be_armed", False) else -1
        m = t.mixer_device
        sends = []
        if kind != "m":
            for p in m.sends:
                sends.append("%.4f:%s" % (_norm(p), _text(p)) if getattr(p, "is_enabled", True) else "-")
        return "MT\t%d\t%d\t%d\t%d\t%.4f\t%s\t%.4f\t%s\t%s" % (
            i, mute, solo, arm, _norm(m.volume), _text(m.volume), _norm(m.panning), _text(m.panning), "|".join(sends))

    def lines(self, tracks, now=None):
        """the changed MT lines (all of them every RESEND) and the meters; tracks: [(kind, track)]"""
        now = time.time() if now is None else now
        out = []
        if now - self._read >= VALUES_EVERY:
            self._read = now
            full = now - self._resent >= RESEND
            if full:
                self._resent = now
            for i, (kind, t) in enumerate(tracks):
                try:
                    line = self.track_line(i, kind, t)
                except Exception:  # noqa: BLE001 - a track deleted while we read it
                    continue
                if full or self._sent.get(i) != line:
                    self._sent[i] = line
                    out.append(line)
            for i in [k for k in self._sent if k >= len(tracks)]:
                del self._sent[i]
        meters = []
        for i, (kind, t) in enumerate(tracks):
            try:
                if getattr(t, "has_audio_output", True):
                    meters.append("%d:%.3f:%.3f" % (i, t.output_meter_left, t.output_meter_right))
                else:
                    meters.append("%d:0:0" % i)
            except Exception:  # noqa: BLE001
                pass
        out.append("ML " + " ".join(meters))
        return out

    def end_gestures(self):
        for p in self._gestures.values():
            try:
                p.end_gesture()
            except Exception:  # noqa: BLE001
                pass
        self._gestures = {}

    touched = None   # (track, parameter) touched last, taken by the script
    turned = None    # (track, parameter) of the last mxv, taken by the script

    def command(self, tracks, op, w):
        if op == "mixv":
            self.on = len(w) > 1 and w[1] == "1"
            self._sent = {}   # a fresh view: every track again
            if not self.on:
                self.end_gestures()
            return
        if len(w) < 4:
            return
        i = int(w[1])
        if not 0 <= i < len(tracks):
            return
        p = _param(tracks[i][1], w[2])
        if p is None or not getattr(p, "is_enabled", True):
            return
        if op == "mxv":
            v = max(0.0, min(1.0, float(w[3])))
            p.value = p.min + v * (p.max - p.min)
            self.turned = (tracks[i][1], p)
        elif op == "mxg":
            key = (i, w[2])
            if w[3] == "1":
                self.touched = (tracks[i][1], p)   # the script shows its automation lane (AP)
            if w[3] == "1" and key not in self._gestures:
                try:
                    p.begin_gesture()
                    self._gestures[key] = p
                except Exception:  # noqa: BLE001 - no gestures on this parameter
                    pass
            elif w[3] != "1" and key in self._gestures:
                try:
                    self._gestures.pop(key).end_gesture()
                except Exception:  # noqa: BLE001
                    pass
