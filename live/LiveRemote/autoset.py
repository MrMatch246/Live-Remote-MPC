# autoset: the Arrangement automation of a saved Set, read from its .als (read only, never written).
#
# Live's API cannot read track automation in the Arrangement (Clip.automation_envelope is None for arrangement clips,
# Track has no envelope). The saved Set has all of it: every track's <AutomationEnvelopes> holds one envelope per
# automated parameter (PointeeId = the parameter's <AutomationTarget Id>), its breakpoints as <FloatEvent Time Value>
# (song beats; a curved segment carries CurveControl1X/Y, CurveControl2X/Y), <BoolEvent> or <EnumEvent>. The first
# event at a huge negative time is the value before the first breakpoint.
#
# read_set(path) walks the XML once (iterparse, the tree cleared as it goes) and returns the tracks in Live's order with
# their mixer's and devices' automated parameters, each named so the script can find the parameter in Live's API:
#   mixer: ("vol",), ("pan",), ("send", k), ("tempo",)
#   device parameters: ("pos", k) (native devices and rack macros: the k-th parameter in the device's own order, which
#   is Live's API order: "Device On" first), ("name", name, k, short, range) (plugins: the parameter's name, the k-th
#   of that name; Max devices: ShortName / Name); range: (lo, hi) of the saved values, None: as the API's. A plug-in's
#   automation is saved in its parameter's MidiControllerRange (a synth's macros 0..100 where the API has 0..1), a Max
#   parameter's in its MinValue .. MaxValue
#   rack chains: each chain's devices, and ("cvol",) / ("cpan",) for the chain's own mixer
# Values are as saved (Live's internal units: a volume is a gain, a frequency Hz, ...); automation.py maps them onto the
# API's parameter (its value range) on Live's thread, where str_for_value is allowed.
import gzip
import os
import zlib

INITIAL = -1e6   # events before this time give the value before the first breakpoint
PAUSE_EVERY = 4000   # elements between two pauses of a reading thread
TRACK_TAGS = {"MidiTrack": "t", "AudioTrack": "t", "GroupTrack": "t", "ReturnTrack": "r"}
MAIN_TAGS = {"MainTrack", "MasterTrack"}
CHAIN_HOLDERS = {"Branches", "ReturnBranches"}


class Env(object):
    """one parameter's saved envelope: [(time, value, curve or None)], curve = (c1x, c1y, c2x, c2y); range: (lo, hi)
    of the saved values when they are not the API's (a plug-in's MidiControllerRange, a Max parameter's own range)"""
    __slots__ = ("events", "kind", "hash", "range")

    def __init__(self, events, kind, hash=None):
        self.events, self.kind, self.range = events, kind, None
        if hash is None:
            hash = zlib.crc32(repr((kind, events)).encode("ascii", "replace")) & 0x7FFFFFFF
        self.hash = hash or 1

    def ranged(self, rng):
        """this envelope with the range its values are saved in (its own hash: the same events in another range draw
        another curve)"""
        if rng is None:
            return self
        e = Env(self.events, self.kind, zlib.crc32(repr((self.hash, rng)).encode("ascii"), 0) & 0x7FFFFFFF)
        e.range = rng
        return e


PLUGIN_INFO = {"VstPluginInfo": "vst2", "Vst3PluginInfo": "vst3", "AuPluginInfo": "au"}   # a plug-in device's format


class Dev(object):
    __slots__ = ("cls", "params", "chains", "nparams", "plugin")

    def __init__(self, cls):
        self.cls = cls
        self.plugin = ""    # a plug-in device: its format (PLUGIN_INFO), else ""
        self.params = []    # (key, Env) of the automated ones
        self.chains = []    # [Chain]
        self.nparams = 0


class Chain(object):
    __slots__ = ("devices", "mixer")

    def __init__(self):
        self.devices = []
        self.mixer = []     # (key, Env)


class SavedTrack(object):
    __slots__ = ("kind", "name", "mixer", "devices")

    def __init__(self, kind):
        self.kind, self.name = kind, ""
        self.mixer = []     # (key, Env)
        self.devices = []


def _num(s, default=0.0):
    try:
        return float(s)
    except (TypeError, ValueError):
        if s in ("true", "false"):
            return 1.0 if s == "true" else 0.0
        return default


def read_set(path, pause=None):
    """the automated parameters of every track of a saved Set, in Live's track order (tracks, returns, main).
    pause: called every PAUSE_EVERY elements (a worker thread inside Live sleeps there: Live's own thread gets the
    interpreter back, never waiting long for it)"""
    import xml.etree.ElementTree as ET
    out = []
    stack = []          # tags
    track = None        # SavedTrack being read
    track_depth = 0
    targets = {}        # target id -> (container list, key) of this track
    envs = {}           # pointee id -> Env of this track
    devs = []           # (Dev, depth, counts by name) open devices, innermost last
    chains = []         # (Chain, depth) open chains
    env_ptr, env_events, env_kind = None, None, "float"
    param_name = None   # the plugin / Max parameter whose value element is open: [depth, name, short, lo, hi, max?]
    send_k = -1
    with gzip.open(path, "rb") as f:
        n = 0
        for ev, el in ET.iterparse(f, events=("start", "end")):
            n += 1
            if pause is not None and n % PAUSE_EVERY == 0:
                pause()
            tag = el.tag
            if ev == "start":
                stack.append(tag)
                d = len(stack)
                if track is None:
                    if d == 4 and stack[1] == "LiveSet" and stack[2] == "Tracks" and tag in TRACK_TAGS:
                        track, track_depth = SavedTrack(TRACK_TAGS[tag]), d
                    elif d == 3 and stack[1] == "LiveSet" and tag in MAIN_TAGS:
                        track, track_depth = SavedTrack("m"), d
                    if track is not None:
                        targets, envs, devs, chains, send_k = {}, {}, [], [], -1
                    continue
                rel = stack[track_depth:]
                if tag == "EffectiveName" and len(rel) == 2 and rel[0] == "Name":
                    track.name = el.get("Value") or ""
                elif tag == "AutomationEnvelope" and len(rel) == 3 and rel[0] == "AutomationEnvelopes":
                    env_ptr, env_events, env_kind = None, [], "float"
                elif env_events is not None:
                    if tag == "PointeeId":
                        env_ptr = el.get("Value")
                    elif tag in ("FloatEvent", "BoolEvent", "EnumEvent"):
                        t = _num(el.get("Time"))
                        v = _num(el.get("Value"))
                        c = None
                        if el.get("CurveControl1X") is not None:
                            c = tuple(_num(el.get(k)) for k in ("CurveControl1X", "CurveControl1Y", "CurveControl2X", "CurveControl2Y"))
                        if tag != "FloatEvent":
                            env_kind = "step"
                        env_events.append((t, v, c))
                elif tag == "TrackSendHolder" and len(rel) == 4 and rel[:3] == ["DeviceChain", "Mixer", "Sends"]:
                    send_k += 1
                elif stack[-2] == "Devices":   # a device: in the innermost open chain, else on the track
                    dv = Dev(tag)
                    in_chain = chains and (not devs or chains[-1][1] > devs[-1][1])
                    (chains[-1][0].devices if in_chain else track.devices).append(dv)
                    devs.append((dv, d, {}))
                elif tag in PLUGIN_INFO and stack[-2] == "PluginDesc" and devs and devs[-1][1] == d - 2:
                    devs[-1][0].plugin = PLUGIN_INFO[tag]   # the plug-in's format (VST2, VST3, Audio Unit)
                elif stack[-2] in CHAIN_HOLDERS and devs and devs[-1][1] == d - 2:   # a rack's chain
                    ch = Chain()
                    devs[-1][0].chains.append(ch)
                    chains.append((ch, d))
                elif tag in ("PluginFloatParameter", "PluginEnumParameter") or (tag.startswith("MxD") and tag.endswith("Parameter")):
                    param_name = [d, None, None, None, None, tag.startswith("MxD")]
                elif param_name is not None and tag in ("ParameterName", "Name") and d == param_name[0] + 1:
                    param_name[1] = el.get("Value") or ""
                elif param_name is not None and tag == "ShortName" and d == param_name[0] + 1:
                    param_name[2] = el.get("Value") or ""
                elif param_name is not None and param_name[5] and tag in ("MinValue", "MaxValue") and d == param_name[0] + 1:
                    param_name[3 if tag == "MinValue" else 4] = _num(el.get("Value"))   # a Max parameter's own range
                elif param_name is not None and not param_name[5] and tag in ("Min", "Max") and stack[-2] == "MidiControllerRange":
                    param_name[3 if tag == "Min" else 4] = _num(el.get("Value"))   # a plug-in's saved range
                elif tag == "AutomationTarget":
                    tid = el.get("Id")
                    owner = stack[-2]
                    dd = devs[-1][1] if devs else 0
                    cd = chains[-1][1] if chains else 0
                    if devs and dd > cd:   # the innermost open device's own parameter
                        dv, _dd, counts = devs[-1]
                        k = dv.nparams
                        dv.nparams += 1
                        if param_name is not None:
                            nm = param_name[1] or ""
                            c = counts.get(nm, 0)
                            counts[nm] = c + 1
                            lo, hi = param_name[3], param_name[4]
                            key = ("name", nm, c, param_name[2] or "", (lo, hi) if lo is not None and hi is not None and hi > lo else None)
                        else:
                            key = ("pos", k)
                        targets[tid] = (dv.params, key)
                    elif chains and cd > dd:   # a chain's own mixer
                        if "MixerDevice" in stack[cd:] and owner in ("Volume", "Panorama"):
                            targets[tid] = (chains[-1][0].mixer, ("cvol",) if owner == "Volume" else ("cpan",))
                    elif rel[:2] == ["DeviceChain", "Mixer"]:
                        key = None
                        if owner == "Volume":
                            key = ("vol",)
                        elif owner == "Pan":
                            key = ("pan",)
                        elif owner == "Tempo" and track.kind == "m":
                            key = ("tempo",)
                        elif owner == "Send" and send_k >= 0:
                            key = ("send", send_k)
                        if key is not None:
                            targets[tid] = (track.mixer, key)
                continue
            # end
            d = len(stack)
            if track is not None:
                if tag == "AutomationEnvelope" and env_events is not None:
                    if env_ptr is not None:
                        real = [e for e in env_events if e[0] > INITIAL]
                        if real:   # an envelope with only the value before the start is no automation
                            envs[env_ptr] = Env(tuple(sorted(env_events, key=lambda e: e[0])), env_kind)
                    env_events = None
                elif param_name is not None and d == param_name[0]:
                    param_name = None
                elif devs and devs[-1][1] == d:
                    devs.pop()
                elif chains and chains[-1][1] == d:
                    chains.pop()
                elif d == track_depth:
                    for tid, (holder, key) in targets.items():
                        e = envs.get(tid)
                        if e is not None:
                            holder.append((key, e))
                    out.append(track)
                    track = None
            stack.pop()
            if len(stack) > 3:
                el.clear()
    return out


def value_at(events, t):
    """the saved envelope's value at song time t (curved segments by their Bezier; steps hold)"""
    if not events:
        return None
    prev = events[0]
    for e in events:
        if e[0] > t:
            if prev is e or prev[0] <= INITIAL:
                return prev[1]
            return _seg_value(prev, e, t)
        prev = e
    return prev[1]


def _seg_value(a, b, t):
    if b[0] <= a[0]:
        return b[1]
    u = (t - a[0]) / (b[0] - a[0])
    c = a[2]
    if c is None:
        return a[1] + (b[1] - a[1]) * u
    s = _bezier_s(c[0], c[2], u)
    y = _bez(c[1], c[3], s)
    return a[1] + (b[1] - a[1]) * y


def _bez(p1, p2, s):   # cubic Bezier from 0 to 1 with control values p1, p2
    r = 1 - s
    return 3 * r * r * s * p1 + 3 * r * s * s * p2 + s * s * s


def _bezier_s(x1, x2, u):
    lo, hi = 0.0, 1.0
    for _ in range(24):
        m = (lo + hi) / 2
        if _bez(x1, x2, m) < u:
            lo = m
        else:
            hi = m
    return (lo + hi) / 2


def polyline(events, step=False, pieces=12):
    """the envelope as straight segments: [(time, value)], curved segments cut into pieces, steps as jumps; the value
    before the first breakpoint at time 0"""
    pts = []
    first = None
    for e in events:
        if e[0] <= INITIAL:
            first = e
            continue
        if not pts:
            pts.append((0.0, first[1] if first is not None else e[1]))
            if e[0] > 0 and (first is None or first[1] != e[1]) and not step:
                pass
        if pts and step and pts[-1][0] < e[0]:
            pts.append((e[0], pts[-1][1]))   # a step holds until the next event
        prev = _last_event(events, e)
        if prev is not None and prev[2] is not None and not step and e[0] > prev[0]:
            for k in range(1, pieces):
                t = prev[0] + (e[0] - prev[0]) * k / pieces
                pts.append((t, _seg_value(prev, e, t)))
        pts.append((max(e[0], 0.0), e[1]))
    if not pts and first is not None:
        pts.append((0.0, first[1]))
    return pts


def _last_event(events, e):
    i = events.index(e)
    while i > 0:
        i -= 1
        if events[i][0] > INITIAL:
            return events[i]
    return None


CACHE = os.path.expanduser("~/Library/Caches/LiveRemote/autoset")


def lras_path(path, st, cache=CACHE):
    """where lrhelper writes its reading of this saved Set (one file per saved version)"""
    key = "%08x" % (zlib.crc32(os.path.realpath(path).encode("utf-8", "replace")) & 0xFFFFFFFF)
    return os.path.join(cache, "%s-%d-%d.lras" % (key, st[1], st[2]))


def lras_tracks(text):
    """lrhelper's reading (helper/core/lrh_autoset.c, "LRAS 3") as read_set's tracks, one track at a time (the
    script takes a few per tick); raises ValueError for a file that is not whole"""
    lines = text.split("\n")
    if not lines or lines[0] != "LRAS 3" or "END" not in lines[-3:]:   # 1, 2: without the plug-ins' ranges, formats
        raise ValueError("not a whole LRAS file")
    track, devs, chains = None, {}, {}

    def events(field):
        out = []
        for e in field.split(" ") if field else ():
            v = [float(x) for x in e.split(",")]
            out.append((v[0], v[1], tuple(v[2:6]) if len(v) == 6 else None))
        return tuple(out)

    for line in lines[1:]:
        if not line or line == "END":
            continue
        k, rest = line[0], line[2:]
        f = rest.split("\t")
        if k == "T":
            if track is not None:
                yield track
            track, devs, chains = SavedTrack(f[0]), {}, {}
            track.name = f[1] if len(f) > 1 else ""
        elif track is None:
            continue
        elif k == "D":
            d = Dev(f[2])
            d.plugin = f[3] if len(f) > 3 else ""
            devs[int(f[0])] = d
            (chains[int(f[1])].devices if int(f[1]) >= 0 else track.devices).append(d)
        elif k == "C":
            c = Chain()
            chains[int(f[0])] = c
            devs[int(f[1])].chains.append(c)
        elif k == "M":
            key = f[0]
            key = ("send", int(key[5:])) if key.startswith("send:") else (key,)
            track.mixer.append((key, Env(events(f[3]), "step" if f[2] == "s" else "float", int(f[1]))))
        elif k == "P":
            key = f[1]
            if key.startswith("pos:"):
                key = ("pos", int(key[4:]))
            else:
                n, _, names = key[5:].partition(":")
                name, _, rest = names.partition("\x1f")
                short, _, rng = rest.partition("\x1f")
                lo, _, hi = rng.partition(",")
                key = ("name", name, int(n), short, (float(lo), float(hi)) if hi else None)
            devs[int(f[0])].params.append((key, Env(events(f[4]), "step" if f[3] == "s" else "float", int(f[2]))))
        elif k == "X":
            chains[int(f[0])].mixer.append(((f[1],), Env(events(f[4]), "step" if f[3] == "s" else "float", int(f[2]))))
    if track is not None:
        yield track


def stamp(path):
    """(path, size, mtime): the saved Set's identity; None when it is not there"""
    try:
        st = os.stat(path)
    except OSError:
        return None
    return (path, st.st_size, st.st_mtime_ns)
