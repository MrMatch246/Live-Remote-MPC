# maxpanel: the panel of a Max for Live device for the MPC's device page, built from the device's own .amxd.
#
# A Max device's face in Live is its patcher's presentation: panels, pictures, comments and live.* controls bound to
# the device's parameters. This module finds the device's file, reads the patcher and turns the presentation into a
# small display list (panel.txt) the MPC draws scaled into its page; lrhelper turns that list and the pictures it
# names into one package (panel.lrp) the MPC fetches over the waveform path ('P' packets) and keeps in its own cache.
# Everything is built on the first sight of a file and cached, keyed by the file's path, size and modification time:
#   ~/Library/Caches/LiveRemote/maxpanel/<key>/panel.txt   display list (this module, on a worker thread), and the
#                                                          pictures' bytes beside it (src<n>)
#   ~/Library/Caches/LiveRemote/maxpanel/<key>/panel.lrp   package (lrhelper: "mxbuild <key> <dir>")
#   /data/liveremote/cache/<key>.lrp                       the MPC's copy (asks "mxget <key> <offset>" when missing)
# Until the package is there the MPC shows Ableton's parameter banks; Ableton's own devices are encrypted ("ciph"
# chunk) and keep the banks.
#
# Finding the file (Live's API names no file for a Max device):
#   1. the saved Set (song.file_path): its XML has every Max device's FileRef; the device is matched by its track,
#      its place among the Max devices of that track and its name;
#   2. else a file "<device name>.amxd": in the Set's project folder, else among Live's built-in devices, else where
#      Spotlight knows one (the User Library first, then the installed Packs from Live's Library.cfg), else a walk of
#      those; a name found is remembered (~/Library/Caches/LiveRemote/maxpanel/names.json).
#   Limits: a device added or renamed after the last save is found only by name (a renamed one not at all; a name
#   shared by two files takes the first in the order above).
#
# Binding: Live lists a Max device's parameters after "Device On" sorted by parameter_order, then long name (ASCII),
# without the hidden and stored-only ones, under their short names. The patcher gives the same list; when it agrees
# with Live's names the binding is by position, else by short name (the k-th of equal short names in order).
#
# Lines for the MPC (sections of devpage.py):
#   XM <device id> <state> <key> <width> <height>   state: none (not a Max device), wait (looking / building),
#                                                   ready, locked (encrypted), nofile, bad
#   XMB <slot> <parameter index> <min> <max> <quantized> <items \x1f>   a panel parameter bound to dev.parameters[i]
# Commands: mxget <key> <offset> (the MPC lacks the package from that offset on: lrhelper sends it).
import gzip
import json
import os
import struct
import threading
import time
import zlib

try:
    from . import maxtheme
except ImportError:   # tests import it as a plain module
    import maxtheme

VERSION = 2                      # of the display list: a new version builds every panel again
CACHE = os.path.expanduser("~/Library/Caches/LiveRemote/maxpanel")
CACHE_MAX = 512 << 20            # bytes kept on the Mac (least recently used go first)
HELPER = ("127.0.0.1", 47830)
DEVICE_H = 169                   # a Max device's height in Live
# the largest box the MPC draws a panel in (its Full layout): pictures are packaged for it
PANEL_MAX_W, PANEL_MAX_H = 1264, 556
SEP = "\x1f"
NL = "\x1e"                      # a line break inside a text

# classes Live shows but the MPC cannot draw (script drawing, signals, live data): an empty area of their size
EMPTY = {"jsui", "v8ui", "live.scope~", "live.meter~", "scope~", "spectroscope~", "meter~", "levelmeter~",
         "waveform~", "jit.pwindow", "filtergraph~", "function", "multislider", "matrixctrl", "live.grid", "live.step",
         "live.adsrui", "live.drop", "kslider", "nslider", "jit.cellblock", "chooser", "dropfile", "jweb", "textedit",
         "live.arrows", "lcd", "rslider", "preset", "ezdac~", "ezadc~", "gain~", "plot~", "spat5.viewer", "zsa.easy_mfcc~"}
INVISIBLE = {"hint", "live.toolbar", "newobj", "inlet", "outlet", "live.banks", "live.thisdevice"}


# ---- the .amxd file ----
def read_amxd(path):
    """{'kind': 'ok' | 'locked' | 'bad', 'patcher': top patcher, 'files': {name: (offset, length)}} (frozen files)"""
    with open(path, "rb") as f:
        b = f.read()
    out = {"kind": "bad", "patcher": None, "files": {}, "path": path}
    p = 0
    while p + 8 <= len(b):
        tag, n = b[p:p + 4], struct.unpack("<I", b[p + 4:p + 8])[0]
        if tag == b"ciph":
            out["kind"] = "locked"
            return out
        if tag == b"ptch":
            body = p + 8
            if b[body:body + 4] == b"mx@c":   # frozen: a directory of the embedded files follows the patcher
                out["files"] = _frozen_files(b, body)
            i = b.find(b"{", body)
            if i < 0:
                return out
            try:
                d, _ = json.JSONDecoder().raw_decode(b[i:].decode("utf-8", "replace"))
                out["patcher"] = d["patcher"]
                out["kind"] = "ok"
            except Exception:  # noqa: BLE001
                pass
            return out
        p += 8 + (n if tag not in (b"ampf",) else 4)
    return out


def _frozen_files(b, base):
    """mx@c header: 'mx@c' size(BE) 0 offset-of-dlst(BE), relative to base; dlst: 'dire' entries of type / fnam /
    sz32 / of32 (big endian, each entry's length includes its 8-byte header; offsets relative to base)"""
    files = {}
    try:
        dl = base + struct.unpack(">I", b[base + 12:base + 16])[0]
        if b[dl:dl + 4] != b"dlst":
            return files
        end = dl + struct.unpack(">I", b[dl + 4:dl + 8])[0]
        p = dl + 8
        while p + 8 <= min(end, len(b)):
            n = struct.unpack(">I", b[p + 4:p + 8])[0]
            if b[p:p + 4] != b"dire" or n < 8:
                break
            q, e = p + 8, {}
            while q + 8 <= p + n:
                m = struct.unpack(">I", b[q + 4:q + 8])[0]
                if m < 8:
                    break
                e[b[q:q + 4]] = b[q + 8:q + m]
                q += m
            if b"fnam" in e and b"sz32" in e and b"of32" in e:
                name = e[b"fnam"].split(b"\0")[0].decode("utf-8", "replace")
                files[name] = (base + struct.unpack(">I", e[b"of32"])[0], struct.unpack(">I", e[b"sz32"])[0])
            p += n
    except Exception:  # noqa: BLE001
        pass
    return files


# ---- colours ----
def _hexc(v):
    v = [max(0, min(255, int(round(float(x) * 255)))) for x in (list(v) + [1.0] * 4)[:4]]
    return "%02x%02x%02x%02x" % tuple(v)


def _theme(name):
    return maxtheme.theme(name)


def color(box, attr, cls=None, fallback=None):
    """the colour Live shows for attr: a theme expression, else the box's own value, else the class's theme default"""
    saa = (box.get("saved_attribute_attributes") or {}).get(attr) or {}
    expr = saa.get("expression") or ""
    if expr.startswith("themecolor."):
        c = _theme(expr[11:])
        if c:
            return c
    v = box.get(attr)
    if isinstance(v, list) and len(v) >= 3:
        try:
            return _hexc(v)
        except (TypeError, ValueError):
            pass
    d = maxtheme.class_default(cls or box.get("maxclass"), attr)
    if d:
        return _theme(d) or d
    return fallback


# ---- parameters ----
def _valueof(box):
    return (box.get("saved_attribute_attributes") or {}).get("valueof") or {}


def _is_param(box):
    return bool(_valueof(box)) and box.get("parameter_enable", 1) != 0


def _param_entry(box):
    v = _valueof(box)
    lng = v.get("parameter_longname") or box.get("varname") or ""
    sht = v.get("parameter_shortname") or lng
    typ = int(v.get("parameter_type", 0) or 0)   # 0 float, 1 int, 2 enum, 3 blob
    enum = [str(x) for x in v.get("parameter_enum") or []]
    lo = v.get("parameter_mmin", 0.0)
    hi = v.get("parameter_mmax", (len(enum) - 1) if typ == 2 and enum else (1.0 if typ == 2 else 127.0))
    try:
        lo, hi = float(lo), float(hi)
    except (TypeError, ValueError):
        lo, hi = 0.0, 127.0
    init = v.get("parameter_initial")
    try:
        init = float(init[0] if isinstance(init, list) else init) if init is not None else lo
    except (TypeError, ValueError):
        init = lo
    return {"long": lng, "short": sht, "type": typ, "enum": enum, "min": lo, "max": hi, "initial": init,
            "invisible": int(v.get("parameter_invisible", 0) or 0), "order": float(v.get("parameter_order", 0) or 0)}


def live_order(entries):
    """the parameters Live lists after Device On, in its order"""
    vis = [e for e in entries if e["invisible"] == 0 and e["type"] != 3]
    return sorted(vis, key=lambda e: (e["order"], e["long"]))


def bind(entries, live_names):
    """entries: the panel's parameters (slot order); live_names: names of dev.parameters. -> {slot: index}"""
    order = live_order(entries)
    rank = {id(e): k for k, e in enumerate(order)}
    out = {}
    tail = live_names[1:] if live_names and live_names[0] == "Device On" else live_names
    first = 1 if live_names and live_names[0] == "Device On" else 0
    if len(tail) == len(order) and all(tail[k] == e["short"] for k, e in enumerate(order)):
        for slot, e in enumerate(entries):
            if id(e) in rank:
                out[slot] = first + rank[id(e)]
        return out
    for slot, e in enumerate(entries):   # by short name, equal short names by their order
        if id(e) not in rank:
            continue
        for name in (e["short"], e["long"]):
            same = [o for o in order if (o["short"] if name == e["short"] else o["long"]) == name]
            hits = [i for i, n in enumerate(live_names) if n == name and i >= first]
            k = next((j for j, o in enumerate(same) if o is e), -1)
            if 0 <= k < len(hits) and len(hits) == len(same):
                out[slot] = hits[k]
                break
            if len(hits) == 1 and len(same) == 1:
                out[slot] = hits[0]
                break
    return out


# ---- the display list ----
def _num(x):
    return ("%.2f" % x).rstrip("0").rstrip(".")


def _clean(s):
    return ("%s" % (s,)).replace("\t", " ").replace("\r", "").replace("\n", NL).replace(SEP, " ")


class Builder(object):
    """the presentation of a patcher (and its bpatchers) as widgets, the pictures they show, the parameters"""

    def __init__(self, amxd, find_file):
        self.amxd = amxd
        self.find_file = find_file        # (name, patcher) -> (path, offset, length) or None
        self.widgets, self.images, self.params = [], [], []
        self._img_keys = {}
        self._entry_of = {}               # id(box) -> slot
        self.explicit_banks = False

    # parameters: every one in the device, also in subpatchers and bpatchers (Live lists them all)
    def collect_params(self, pt, depth=0):
        if depth > 16:
            return
        for bank in ((pt.get("parameters") or {}).get("parameterbanks") or {}).values():
            if isinstance(bank, dict) and any(x != "-" for x in bank.get("parameters") or []):
                self.explicit_banks = True   # the author chose the banks (Live's Parameter Banks editor)
        for bx in pt.get("boxes") or []:
            box = bx.get("box") or {}
            if box.get("maxclass") == "newobj" and str(box.get("text", "")).startswith("live.banks"):
                self.explicit_banks = True
            if _valueof(box) and _is_param(box):
                self._entry_of[id(box)] = len(self.params)
                self.params.append(_param_entry(box))
            sub = self._subpatcher(box)
            if sub is not None:
                self.collect_params(sub, depth + 1)

    def _subpatcher(self, box):
        if isinstance(box.get("patcher"), dict):
            return box["patcher"]
        if box.get("maxclass") == "bpatcher" and box.get("name"):
            return self._load_patcher(box["name"])
        return None

    def _load_patcher(self, name):
        hit = self.find_file(name, None)
        if not hit:
            return None
        path, off, n = hit
        try:
            with open(path, "rb") as f:
                f.seek(off)
                data = f.read(n) if n else f.read()
            i = data.find(b"{")
            d, _ = json.JSONDecoder().raw_decode(data[i:].decode("utf-8", "replace"))
            return d.get("patcher")
        except Exception:  # noqa: BLE001
            return None

    def image(self, name, mode, bw, bh):
        hit = self.find_file(name, "image")
        if not hit:
            return -1
        key = (hit, mode, round(bw, 2), round(bh, 2))
        if key in self._img_keys:
            return self._img_keys[key]
        self._img_keys[key] = len(self.images)
        self.images.append((mode, bw, bh) + hit)
        return len(self.images) - 1

    def add(self, kind, x, y, w, h, clip, **kv):
        self.widgets.append((kind, x, y, w, h, clip, kv))

    def walk(self, pt, ox, oy, clip, presentation=True, depth=0):
        if depth > 8:
            return
        # the patcher lists its boxes from the top down: draw from the last; the background layer below the rest
        boxes = [bx.get("box") or {} for bx in reversed(pt.get("boxes") or [])]
        boxes = [b for b in boxes if b.get("background")] + [b for b in boxes if not b.get("background")]
        for box in boxes:
            if box.get("hidden"):
                continue
            if presentation:
                if not box.get("presentation"):
                    continue
                r = box.get("presentation_rect") or box.get("patching_rect")
            else:
                r = box.get("patching_rect")
            if not r or len(r) < 4:
                continue
            x, y, w, h = ox + float(r[0]), oy + float(r[1]), float(r[2]), float(r[3])
            self.box(box, x, y, w, h, clip, depth)

    def box(self, box, x, y, w, h, clip, depth):
        cls = box.get("maxclass", "")
        slot = self._entry_of.get(id(box), -1)
        e = self.params[slot] if slot >= 0 else None
        common = {}
        if e is not None:
            span = e["max"] - e["min"]
            common["p"] = slot
            common["v"] = _num((e["initial"] - e["min"]) / span if span else 0.0)
            common["name"] = e["short"]
            if e["enum"]:
                common["items"] = SEP.join(_clean(s) for s in e["enum"])
        fs = float(box.get("fontsize") or (9.5 if cls.startswith("live.") else self.fontsize))
        if cls == "panel":
            self.panel(box, x, y, w, h, clip)
        elif cls in ("comment", "live.comment"):
            fg = color(box, "textcolor", cls) or color(box, "frgb", cls) or _theme("live_control_fg")
            bg = color(box, "bgcolor", cls)
            self.add("text", x, y, w, h, clip, t=_clean(box.get("text", "")), fg=fg, bg=bg, fs=_num(fs),
                     j=int(box.get("textjustification", 0) or 0), live=int(cls == "live.comment"))
        elif cls in ("fpic", "live.picture"):
            name = box.get("pic") or box.get("picture") or ""
            mode = "fit" if box.get("autofit") and box.get("forceaspect") else "fill" if box.get("autofit") else "none"
            i = self.image(name, mode, w, h) if name else -1
            if i >= 0:
                self.add("img", x, y, w, h, clip, i=i, a=_num(float(box.get("alpha", 1.0) or 1.0)))
        elif cls == "pictctrl":
            i = self.image(box.get("name") or "", "strip", w, h) if box.get("name") else -1
            pm = {0: 0, 1: 1, 2: 2}.get(int(box.get("mode", 0) or 0), 0)   # button, toggle, dial
            if i >= 0:
                self.add("img", x, y, w, h, clip, i=i, pm=pm, fr=int(box.get("frames", 0) or 0), **common)
        elif cls == "live.dial":
            self.add("dial", x, y, w, h, clip, st=int(box.get("appearance", 0) or 0),
                     shn=int(box.get("showname", 1)), shv=int(box.get("shownumber", 1)), fs=_num(fs),
                     fg=color(box, "textcolor", cls), arc=color(box, "activedialcolor", cls),
                     trk=color(box, "activefgdialcolor", cls), nd=color(box, "activeneedlecolor", cls),
                     arc0=color(box, "dialcolor", cls), trk0=color(box, "fgdialcolor", cls), pnl=color(box, "panelcolor", cls),
                     tri=int(box.get("triangle", 0) or 0), **common)
        elif cls == "dial":
            self.add("dial", x, y, w, h, clip, st=9, shn=0, shv=0, fg=color(box, "outlinecolor", cls),
                     arc=color(box, "needlecolor", cls), trk=color(box, "bgcolor", cls), nd=color(box, "needlecolor", cls), **common)
        elif cls in ("live.numbox", "number", "flonum"):
            bg = color(box, "activebgcolor" if cls == "live.numbox" else "bgcolor", cls)
            self.add("num", x, y, w, h, clip, bg=bg, fg=color(box, "textcolor", cls), bd=color(box, "bordercolor", cls),
                     tri=color(box, "activetricolor2" if cls == "live.numbox" else "tricolor", cls),
                     st=int(box.get("appearance", 0) or 0), fs=_num(fs), **common)
        elif cls in ("live.slider", "slider", "live.gain~", "pictslider"):
            o = int(box.get("orientation", 0 if cls.startswith("live.") else (1 if w > h else 0)) or 0)
            if cls == "slider":
                o = 1 if int(box.get("orientation", 0) or 0) == 1 or (box.get("orientation", 0) == 0 and w > h) else 0
            elif cls == "pictslider":
                o = 1 if w > h else 0
            self.add("slider", x, y, w, h, clip, o=o, gain=int(cls == "live.gain~"),
                     shn=int(box.get("showname", 1)) if cls.startswith("live.") else 0,
                     shv=int(box.get("shownumber", 1)) if cls.startswith("live.") else 0, fs=_num(fs),
                     bg=color(box, "slidercolor" if cls.startswith("live.") else "bgcolor", cls),
                     fg=color(box, "textcolor", cls), tri=color(box, "trioncolor" if cls.startswith("live.") else "knobcolor", cls), **common)
        elif cls in ("live.text", "textbutton"):
            mode = int(box.get("mode", 1 if cls == "live.text" else 0) or 0)
            if cls == "textbutton":
                mode = 1 if mode == 1 else 0
            self.add("btn", x, y, w, h, clip, st="text", mode=mode, t=_clean(box.get("text", "")),
                     ton=_clean(box.get("texton", box.get("text", ""))), fs=_num(fs),
                     bg=color(box, "activebgcolor" if cls == "live.text" else "bgcolor", cls),
                     bgon=color(box, "activebgoncolor" if cls == "live.text" else "bgoncolor", cls),
                     fg=color(box, "activetextcolor" if cls == "live.text" else "textcolor", cls),
                     fgon=color(box, "activetextoncolor" if cls == "live.text" else "textoncolor", cls),
                     bd=color(box, "bordercolor", cls), r=_num(float(box.get("rounded", 0) or 0)), **common)
        elif cls in ("live.toggle", "toggle"):
            self.add("btn", x, y, w, h, clip, st="toggle" if cls == "live.toggle" else "x", mode=1,
                     bg=color(box, "activebgcolor" if cls == "live.toggle" else "bgcolor", cls),
                     bgon=color(box, "activebgoncolor" if cls == "live.toggle" else "checkedcolor", cls),
                     bd=color(box, "bordercolor", cls), r=_num(float(box.get("rounded", 0) or 0)), **common)
        elif cls in ("live.button", "button"):
            self.add("btn", x, y, w, h, clip, st="circle", mode=0,
                     bg=color(box, "activebgcolor" if cls == "live.button" else "bgcolor", cls),
                     bgon=color(box, "activebgoncolor" if cls == "live.button" else "blinkcolor", cls),
                     bd=color(box, "bordercolor" if cls == "live.button" else "outlinecolor", cls), **common)
        elif cls in ("live.tab", "tab"):
            items = common.get("items") or SEP.join(_clean(s) for s in box.get("tabs") or [])
            rows = int(box.get("num_lines_presentation", box.get("num_lines_patching", 1)) or 1)
            common = dict(common, items=items)
            self.add("tab", x, y, w, h, clip, rows=max(1, rows), fs=_num(fs),
                     bg=color(box, "activebgcolor" if cls == "live.tab" else "bgcolor", cls),
                     bgon=color(box, "activebgoncolor" if cls == "live.tab" else "htabcolor", cls),
                     fg=color(box, "textcolor", cls), fgon=color(box, "textoncolor", cls) or color(box, "textcolor", cls),
                     bd=color(box, "bordercolor", cls), **common)
        elif cls in ("live.menu", "umenu"):
            items = common.get("items") or SEP.join(_clean(s) for s in (box.get("items") or []) if s != ",")
            common = dict(common, items=items)
            self.add("menu", x, y, w, h, clip, fs=_num(fs),
                     bg=color(box, "activebgcolor" if cls == "live.menu" else "bgcolor", cls),
                     fg=color(box, "textcolor", cls), tri=color(box, "tricolor" if cls == "live.menu" else "arrowcolor", cls),
                     bd=color(box, "bordercolor" if cls == "live.menu" else "framecolor", cls), **common)
        elif cls == "live.line":
            j = int(box.get("justification", 0) or 0)   # 0 auto (by aspect), 1 vertical? see below
            d = (0 if w >= h else 1) if j == 0 else {1: 2, 2: 3, 3: 1, 4: 0}.get(j, 0)
            self.add("line", x, y, w, h, clip, col=color(box, "linecolor", cls), bw=_num(float(box.get("border", 1) or 1)), dir=d)
        elif cls == "message":
            self.add("rect", x, y, w, h, clip, bg=color(box, "bgfillcolor_color", cls) or color(box, "bgcolor", cls), r=4)
            self.add("text", x + 4, y, w - 8, h, clip, t=_clean(box.get("text", "")), fg=color(box, "textcolor", cls), fs=_num(fs), j=0)
        elif cls == "led":
            self.add("btn", x, y, w, h, clip, st="circle", mode=1, bg=color(box, "offcolor", cls), bgon=color(box, "oncolor", cls), **common)
        elif cls == "ubutton":
            self.add("hot", x, y, w, h, clip)
        elif cls == "bpatcher":
            self.bpatcher(box, x, y, w, h, clip, depth)
        elif cls in EMPTY:
            self.add("empty", x, y, w, h, clip, bg=color(box, "bgcolor", cls), **common)
        elif cls in INVISIBLE:
            pass
        else:
            self.add("empty", x, y, w, h, clip, **common)

    def panel(self, box, x, y, w, h, clip):
        cls = "panel"
        saa = box.get("saved_attribute_attributes") or {}
        expr = (saa.get("bgfillcolor") or {}).get("expression") or ""
        bg2 = ang = None
        if expr.startswith("themecolor.") and _theme(expr[11:]):
            bg = _theme(expr[11:])
        elif int(box.get("mode", 0) or 0) == 1 and box.get("grad1"):
            bg, bg2, ang = color(box, "grad1", cls), color(box, "grad2", cls), box.get("angle", 270)
        elif box.get("bgfillcolor_type") == "gradient" and box.get("bgfillcolor_color1"):
            bg, bg2, ang = color(box, "bgfillcolor_color1", cls), color(box, "bgfillcolor_color2", cls), box.get("bgfillcolor_angle", 270)
        else:
            bg = color(box, "bgcolor", cls) or color(box, "bgfillcolor_color", cls) or color(box, "bgfillcolor", cls)
        kv = {"bg": bg, "r": _num(float(box.get("rounded", 0) or 0) / 2), "shape": int(box.get("shape", 0) or 0)}
        if bg2:
            kv.update(bg2=bg2, ang=_num(float(ang or 270)))
        if int(box.get("border", 0) or 0):
            kv.update(bd=color(box, "bordercolor", cls), bw=_num(float(box["border"])))
        self.add("rect", x, y, w, h, clip, **kv)

    def bpatcher(self, box, x, y, w, h, clip, depth):
        sub = self._subpatcher(box)
        if sub is None:
            self.add("empty", x, y, w, h, clip)
            return
        if box.get("bgmode", 0) == 0 and box.get("bgcolor"):
            self.add("rect", x, y, w, h, clip, bg=color(box, "bgcolor", "bpatcher"))
        off = box.get("offset") or [0.0, 0.0]
        inner = _intersect(clip, (x, y, w, h))
        if inner is None:
            return
        self.walk(sub, x + float(off[0]), y + float(off[1]), inner, presentation=bool(sub.get("openinpresentation")), depth=depth + 1)

    def build(self):
        pt = self.amxd["patcher"]
        self.fontsize = float(pt.get("default_fontsize", 10) or 10)
        self.collect_params(pt)
        width = float(pt.get("devicewidth") or 0)
        if width <= 0:
            for bx in pt.get("boxes") or []:
                box = bx.get("box") or {}
                r = box.get("presentation_rect")
                if box.get("presentation") and r and not box.get("hidden") and box.get("maxclass") not in INVISIBLE:
                    width = max(width, float(r[0]) + float(r[2]))
        width = max(16.0, round(width))
        self.size = (width, float(DEVICE_H))
        self.walk(pt, 0.0, 0.0, (0.0, 0.0, width, float(DEVICE_H)), presentation=True)
        return self

    def text(self):
        """panel.txt: the display list (the MPC's part) and the pictures to package (lrhelper's part)"""
        w, h = self.size
        scale = min(PANEL_MAX_W / w, PANEL_MAX_H / h)
        lines = ["LRPANEL\t%d" % VERSION, "size\t%s\t%s\t%s\t%s" % (_num(w), _num(h), _theme("live_surface_bg"), _num(scale))]
        if self.explicit_banks:
            lines.append("banks\texplicit")
        for k, (mode, bw, bh, path, off, n) in enumerate(self.images):
            lines.append("img\t%d\t%s\t%s\t%s\t%s\t%d\t%d\t%s" % (k, mode, _num(bw), _num(bh), _num(scale), off, n, path))
        for k, e in enumerate(self.params):
            lines.append("par\t%d\t%s\t%s\t%d\t%s\t%s\t%s\t%d\t%s" % (
                k, _clean(e["long"]), _clean(e["short"]), e["type"], _num(e["min"]), _num(e["max"]), _num(e["initial"]),
                e["invisible"], SEP.join(_clean(s) for s in e["enum"])))
        for kind, x, y, ww, hh, clip, kv in self.widgets:
            if ww <= 0 or hh <= 0:
                continue
            if _intersect(clip, (x, y, ww, hh)) is None:
                continue
            f = ["w", kind, _num(x), _num(y), _num(ww), _num(hh)]
            if clip != (0.0, 0.0, w, h):
                f.append("clip=%s" % ",".join(_num(c) for c in clip))
            for k2 in sorted(kv):
                v = kv[k2]
                if v is None or v == "":
                    continue
                f.append("%s=%s" % (k2, v))
            lines.append("\t".join(f))
        return "\n".join(lines) + "\n"


def _intersect(a, b):
    x0, y0 = max(a[0], b[0]), max(a[1], b[1])
    x1, y1 = min(a[0] + a[2], b[0] + b[2]), min(a[1] + a[3], b[1] + b[3])
    if x1 <= x0 or y1 <= y0:
        return None
    return (x0, y0, x1 - x0, y1 - y0)


def file_finder(amxd):
    """(name, kind) -> (path, offset, length): the device's frozen files, else files beside it, else where Max's
    dependency cache last saw them"""
    path, files, pt = amxd["path"], amxd["files"], amxd["patcher"] or {}
    here = os.path.dirname(path)
    deps = {d.get("name"): d.get("bootpath") for d in pt.get("dependency_cache") or [] if isinstance(d, dict)}
    near = {}

    def scan():
        if near:
            return
        near[None] = None
        for root in (here, os.path.dirname(here)):
            for dp, dn, fn in os.walk(root):
                if dp.count(os.sep) - root.count(os.sep) > 2:
                    dn[:] = []
                    continue
                for f in fn:
                    near.setdefault(f, os.path.join(dp, f))
                if len(near) > 4000:
                    return

    def find(name, kind):
        if not name:
            return None
        base = os.path.basename(name)
        if base in files:
            off, n = files[base]
            return (path, off, n)
        if os.path.isabs(name) and os.path.exists(name):
            return (name, 0, 0)
        bp = deps.get(base)
        if bp:
            p = os.path.join(os.path.expanduser(bp), base)
            if os.path.exists(p):
                return (p, 0, 0)
        scan()
        p = near.get(base)
        if p is None and kind is None and not base.endswith(".maxpat"):
            p = near.get(base + ".maxpat")
        return (p, 0, 0) if p else None
    return find


def build_panel(path):
    """(kind, Builder or None) for an .amxd"""
    a = read_amxd(path)
    if a["kind"] != "ok":
        return a["kind"], None
    return "ok", Builder(a, file_finder(a)).build()


def parse_panel_text(text):
    """what the script needs of a (cached) panel.txt: the parameters (binding), the controls' boxes (bank order) and
    whether the device defines its banks itself"""
    params, widgets, explicit = [], [], False
    for line in text.splitlines():
        f = line.split("\t")
        if f[0] == "par" and len(f) >= 9:
            params.append({"long": f[2], "short": f[3], "type": int(f[4]), "min": float(f[5]), "max": float(f[6]),
                           "initial": float(f[7]), "invisible": int(f[8]), "order": 0.0,
                           "enum": f[9].split(SEP) if len(f) > 9 and f[9] else []})
        elif f[0] == "banks":
            explicit = True
        elif f[0] == "w" and len(f) >= 6:
            kv = dict(x.split("=", 1) for x in f[6:] if "=" in x)
            alpha = lambda c: int(c[6:8], 16) if len(c) == 8 else 0  # noqa: E731
            vis = alpha(kv.get("bg", "")) > 0 or (float(kv.get("bw", 0) or 0) > 0 and alpha(kv.get("bd", "")) > 0)
            widgets.append((f[1], float(f[2]), float(f[3]), float(f[4]), float(f[5]), int(kv.get("p", -1)), vis))
    return {"params": params, "widgets": widgets, "explicit_banks": explicit}


# ---- banks in the panel's order ----
CONTROLS = {"dial", "num", "slider", "btn", "tab", "menu", "img", "empty"}


def _rows(items):
    """boxes (x, y, w, h, ...) in reading order: rows by their top edge (a box a little higher or lower than its
    neighbours stays in their row), top to bottom, each left to right"""
    rows = []
    for it in sorted(items, key=lambda t: (t[1], t[0])):
        if rows and abs(it[1] - rows[-1][0][1]) <= 0.5 * min(it[3], rows[-1][0][3]):
            rows[-1].append(it)
        else:
            rows.append([it])
    return [sorted(r, key=lambda t: t[0]) for r in rows]


def layout_order(widgets, bound, count):
    """the device's parameters (indices into dev.parameters, Device On left out) in the order of its panel, in
    groups of 4 (a row of Q-Links; -1 an empty place):
      - the panels (visible rects) the device draws around its controls make a tree; each control belongs to the
        smallest panel around it;
      - in a panel, its controls and inner panels in reading order (rows by their top edge), those much taller than
        the rest (a fader beside two rows of dials) after the rows;
      - a panel that fits in what is left of the current group of 4 stays there, else one that fits in a group
        begins a new one; a row of controls that does not fit begins a new group;
      - then the parameters the panel does not show, in Live's order.
    widgets: [(kind, x, y, w, h, slot, visible)] in drawing order; bound: {slot: index}; count: len(dev.parameters)"""
    ctrls, seen = [], set()
    for kind, x, y, w, h, slot, vis in widgets:
        i = bound.get(slot, -1) if slot >= 0 else -1
        if kind in CONTROLS and i > 0 and i not in seen:
            seen.add(i)
            ctrls.append((x, y, w, h, i))
    rects = sorted({(x, y, w, h) for kind, x, y, w, h, slot, vis in widgets if kind == "rect" and vis and w > 4 and h > 4},
                   key=lambda r: r[2] * r[3])

    def centre_in(b, r):
        cx, cy = b[0] + b[2] / 2, b[1] + b[3] / 2
        return r[0] <= cx <= r[0] + r[2] and r[1] <= cy <= r[1] + r[3]

    def smallest(b, among):
        return next((r for r in among if r != b[:4] and r[2] * r[3] > b[2] * b[3] and centre_in(b, r)), None)
    kids = {None: []}
    for c in ctrls:
        kids.setdefault(smallest(c, rects), []).append(("c",) + c)
    used = set(r for r in kids if r is not None)
    while True:   # the panels that hold controls, and the panels around those
        more = set()
        for r in list(used):
            p = smallest(r + (None,), rects)
            if p is not None and p not in used:
                more.add(p)
        if not more:
            break
        used |= more
    for r in used:
        kids.setdefault(smallest(r + (None,), [q for q in rects if q in used]), []).append(("p",) + r + (r,))

    def size(node):
        return sum(1 if k[0] == "c" else size(k[5]) for k in kids.get(node, []))

    def flat(node):
        out = []
        for row in order(node):
            for k in row:
                out += [k[5]] if k[0] == "c" else flat(k[5])
        return out

    def order(node):
        items = [k[1:] + (k,) for k in kids.get(node, [])]
        hs = sorted(t[3] for t in items)
        med = hs[len(hs) // 2] if hs else 0
        tall = [t for t in items if t[3] > 1.6 * med]
        rows = [[t[-1] for t in row] for row in _rows([t for t in items if t not in tall])]
        if tall:
            rows.append([t[-1] for t in sorted(tall, key=lambda t: t[0])])
        return rows
    out = []

    def room():
        return (4 - len(out) % 4) % 4

    def place(seq):
        if room() and len(seq) > room():
            out.extend([-1] * room())
        out.extend(seq)

    def emit(node):
        for row in order(node):
            run = []
            for k in row:
                if k[0] == "c":
                    run.append(k[5])
                    continue
                if run:
                    place(run)
                    run = []
                n = size(k[5])
                if n <= room() or n <= 4:
                    place(flat(k[5]))
                else:
                    emit(k[5])
            if run:
                place(run)
    emit(None)
    while out and out[-1] == -1:
        out.pop()
    return out + [i for i in range(1, count) if i not in seen]


def stage_images(b, d):
    """copy every picture's bytes (inside the frozen device or a file) into the cache folder: lrhelper reads only
    there (a background process may not read the user's Music / Documents folders, which macOS guards; Live may)"""
    out = []
    for k, (mode, bw, bh, path, off, n) in enumerate(b.images):
        dst = os.path.join(d, "src%d" % k)
        try:
            with open(path, "rb") as f:
                f.seek(off)
                data = f.read(n) if n else f.read()
            with open(dst, "wb") as f:
                f.write(data)
            out.append((mode, bw, bh, dst, 0, 0))
        except OSError:
            out.append((mode, bw, bh, path, off, n))
    b.images = out


# ---- finding the file ----
def builtin_roots():
    """the built-in Max devices of the running Live (App-Resources/Builtin/Devices), [] outside Live"""
    try:
        import Push2
        res = os.path.abspath(os.path.join(os.path.dirname(Push2.__file__), "..", ".."))   # .../App-Resources
    except Exception:  # noqa: BLE001
        return []
    d = os.path.join(res, "Builtin", "Devices")
    return [d] if os.path.isdir(d) else []


def library_roots():
    """User Library and the installed Packs, from Live's Library.cfg (the newest Live's)"""
    roots = []
    prefs = os.path.expanduser("~/Library/Preferences/Ableton")
    try:
        cfgs = sorted((os.path.join(prefs, d, "Library.cfg") for d in os.listdir(prefs)),
                      key=lambda p: os.path.getmtime(p) if os.path.exists(p) else 0, reverse=True)
        text = open(cfgs[0], encoding="utf-8", errors="replace").read() if cfgs and os.path.exists(cfgs[0]) else ""
    except OSError:
        text = ""
    import re
    m = re.search(r"<UserLibrary>.*?<ProjectPath Value=\"([^\"]*)\"", text, re.S)
    roots.append(os.path.join(m.group(1), "User Library") if m else os.path.expanduser("~/Music/Ableton/User Library"))
    roots += re.findall(r"<LibrarySliceInfo[^>]*Path=\"([^\"]*)\"", text)
    return roots


def set_devices(als_path):
    """the Max devices of a saved Set: [(track key, ordinal on that track, user name, file path)] in document order.
    Track keys: ('t', i) for song.tracks, ('r', i) for returns, ('m', 0) for the main track."""
    import xml.etree.ElementTree as ET
    out = []
    track_tags = {"MidiTrack", "AudioTrack", "GroupTrack"}
    ti = ri = -1
    cur = None
    depth_track = None
    count = {}
    stack = []
    dev = None
    with gzip.open(als_path, "rb") as f:
        for ev, el in ET.iterparse(f, events=("start", "end")):
            tag = el.tag
            if ev == "start":
                stack.append(tag)
                in_tracks = len(stack) == 4 and stack[1] == "LiveSet" and stack[2] == "Tracks"
                if cur is None and (in_tracks or len(stack) == 3 and stack[1] == "LiveSet"):
                    if in_tracks and tag in track_tags:
                        ti += 1
                        cur = ("t", ti)
                    elif in_tracks and tag == "ReturnTrack":
                        ri += 1
                        cur = ("r", ri)
                    elif not in_tracks and tag in ("MainTrack", "MasterTrack"):
                        cur = ("m", 0)
                    if cur is not None:
                        depth_track = len(stack)
                elif cur is not None and tag.startswith("MxDevice") and dev is None:
                    dev = {"track": cur, "ord": count.get(cur, 0), "name": "", "path": "", "rel": "", "depth": len(stack)}
                    count[cur] = count.get(cur, 0) + 1
                elif dev is not None:
                    if tag == "UserName" and len(stack) == dev["depth"] + 1:
                        dev["name"] = el.get("Value") or ""
                    elif tag == "Path" and "FileRef" in stack and "PatchSlot" in stack:
                        dev["path"] = dev["path"] or (el.get("Value") or "")
                    elif tag == "RelativePath" and "FileRef" in stack and "PatchSlot" in stack:
                        dev["rel"] = dev["rel"] or (el.get("Value") or "")
            else:
                if dev is not None and len(stack) == dev["depth"]:
                    out.append(dev)
                    dev = None
                if cur is not None and len(stack) == depth_track:
                    cur = None
                stack.pop()
                if len(stack) > 4:
                    el.clear()
    return out


def set_devices_cached(als, log=lambda m: None):
    """set_devices() of a saved Set, kept beside the panels (a big Set's XML takes seconds on Live's worker thread;
    read again only when the Set was saved since)"""
    st = os.stat(als)
    key = "%08x" % (zlib.crc32(os.path.realpath(als).encode("utf-8", "replace")) & 0xFFFFFFFF)
    path = os.path.join(CACHE, "sets", key + ".json")
    stamp = [os.path.realpath(als), st.st_size, int(st.st_mtime_ns), VERSION]
    try:
        with open(path) as f:
            d = json.load(f)
        if d.get("stamp") == stamp:
            for x in d["devices"]:
                x["track"] = tuple(x["track"])
            return d["devices"]
    except (OSError, ValueError, KeyError):
        pass
    try:
        devs = set_devices(als)
    except Exception as e:  # noqa: BLE001
        log("maxpanel: reading the Set: %r" % (e,))
        return []
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".tmp", "w") as f:
            json.dump({"stamp": stamp, "devices": devs}, f)
        os.replace(path + ".tmp", path)
    except OSError:
        pass
    return devs


class Resolver(object):
    """device -> .amxd path, on the worker thread"""

    def __init__(self, log):
        self._log = log
        self._set = (None, 0, [])     # (als path, mtime, devices)

    def resolve(self, loc, name, als):
        if als and os.path.exists(als):
            mt = os.path.getmtime(als)
            if self._set[0] != als or self._set[1] != mt:
                self._set = (als, mt, set_devices_cached(als, self._log))
            devs = self._set[2]
            proj = os.path.dirname(als)

            def path_of(d):
                for p in (d["path"], os.path.join(proj, d["rel"]) if d["rel"] else ""):
                    if p and os.path.exists(p):
                        return p
                for r in library_roots():
                    p = os.path.join(r, d["rel"]) if d["rel"] else ""
                    if p and os.path.exists(p):
                        return p
                return None

            def dname(d):
                return d["name"] or os.path.splitext(os.path.basename(d["path"] or d["rel"]))[0]
            for pick in ([d for d in devs if d["track"] == loc[0] and d["ord"] == loc[1] and dname(d) == name],
                         [d for d in devs if d["track"] == loc[0] and dname(d) == name],
                         [d for d in devs if dname(d) == name]):
                for d in pick:
                    p = path_of(d)
                    if p:
                        return p
        return self._by_name(name, os.path.dirname(als) if als else None)

    def _by_name(self, name, project):
        """"<name>.amxd": the project folder, Live's built-in devices, then Spotlight, then a walk of the libraries
        (their sample folders skipped); what is found is remembered on disk"""
        want = name + ".amxd"
        memo = os.path.join(CACHE, "names.json")
        try:
            with open(memo) as f:
                known = json.load(f)
        except (OSError, ValueError):
            known = {}
        p = known.get(name)
        if p and os.path.exists(p):
            return p
        roots = library_roots() + ["/Applications/Ableton Live 12 Suite.app/Contents/App-Resources"]
        hit = self._walk([project] if project else [], want)
        if hit is None:   # Live's own devices (LFO, Shaper, ...): a small folder, before Spotlight and the libraries
            hit = self._walk(builtin_roots(), want)
        if hit is None:
            try:
                import subprocess
                r = subprocess.run(["/usr/bin/mdfind", "-name", want], capture_output=True, text=True, timeout=5)
                found = [x for x in r.stdout.splitlines() if os.path.basename(x) == want and os.path.exists(x)]
                rank = lambda x: next((k for k, root in enumerate(roots) if x.startswith(root)), len(roots))  # noqa: E731
                hit = sorted(found, key=rank)[0] if found else None
            except Exception:  # noqa: BLE001
                hit = None
        if hit is None:
            hit = self._walk(roots, want)
        if hit:
            known[name] = hit
            try:
                os.makedirs(CACHE, exist_ok=True)
                with open(memo + ".tmp", "w") as f:
                    json.dump(known, f)
                os.replace(memo + ".tmp", memo)
            except OSError:
                pass
        return hit

    SKIP = {"Samples", "Clips", "Grooves", "Lessons", "Ableton Project Info", "Recorded", "Processed", "Backup",
            "Imported", "Freeze", "Templates"}

    def _walk(self, roots, want):
        for root in roots:
            for dp, dn, fn in os.walk(root):
                if want in fn:
                    return os.path.join(dp, want)
                dn[:] = [d for d in dn if not d.startswith(".") and d not in self.SKIP and not d.endswith((".app", ".alp"))]
        return None


# ---- the cache on the Mac ----
def cache_key(path):
    st = os.stat(path)
    s = "%d|%s|%d|%d" % (VERSION, os.path.realpath(path), st.st_size, int(st.st_mtime_ns))
    return "%08x" % (zlib.crc32(s.encode("utf-8", "replace")) & 0xFFFFFFFF)


def trim_cache(root=CACHE, limit=CACHE_MAX):
    try:
        dirs = [os.path.join(root, d) for d in os.listdir(root)]
    except OSError:
        return
    sized = []
    for d in dirs:
        try:
            n = sum(os.path.getsize(os.path.join(d, f)) for f in os.listdir(d))
            sized.append((os.path.getmtime(d), n, d))
        except OSError:
            pass
    total = sum(n for _, n, _ in sized)
    for _, n, d in sorted(sized):
        if total <= limit:
            break
        try:
            for f in os.listdir(d):
                os.remove(os.path.join(d, f))
            os.rmdir(d)
            total -= n
        except OSError:
            pass


# ---- in Live ----
class MaxPanel(object):
    def __init__(self, log, send_helper):
        self._log = log
        self._send_helper = send_helper   # bytes -> lrhelper (localhost 47830)
        self._lock = threading.Lock()
        self._jobs = []
        self._wake = threading.Event()
        self._done = {}                   # live ptr -> {"state", "key", "dir", "params", "size", "path"}
        self._asked = {}                  # key -> time "mxbuild" was sent
        self._resolver = Resolver(log)
        self._thread = None
        self._stop = False

    def stop(self):
        self._stop = True
        self._wake.set()

    def _worker(self):
        while not self._stop:
            self._wake.wait(1.0)
            self._wake.clear()
            while True:
                with self._lock:
                    job = self._jobs.pop(0) if self._jobs else None
                if job is None:
                    break
                ptr, loc, name, als = job
                try:
                    r = self._work(loc, name, als)
                except Exception as e:  # noqa: BLE001
                    self._log("maxpanel %s: %r" % (name, e))
                    r = {"state": "bad"}
                with self._lock:
                    self._done[ptr] = r

    def _work(self, loc, name, als):
        t0 = time.time()
        path = self._resolver.resolve(loc, name, als)
        t_find = time.time() - t0
        if not path:
            return {"state": "nofile"}
        key = cache_key(path)
        d = os.path.join(CACHE, key)
        txt = os.path.join(d, "panel.txt")
        if os.path.exists(txt):
            text = open(txt, encoding="utf-8").read()
            os.utime(d, None)
        else:
            kind, b = build_panel(path)
            if kind != "ok":
                return {"state": "locked" if kind == "locked" else "bad", "path": path}
            os.makedirs(d, exist_ok=True)
            stage_images(b, d)
            text = b.text()
            with open(txt + ".tmp", "w", encoding="utf-8") as f:
                f.write(text)
            os.replace(txt + ".tmp", txt)
            trim_cache()
            self._log("maxpanel: %s built in %.0f ms, %.0f of them finding the file (%s)" % (
                name, (time.time() - t0) * 1000, t_find * 1000, key))
        size = next((l.split("\t")[1:3] for l in text.splitlines() if l.startswith("size\t")), ["0", "0"])
        r = parse_panel_text(text)
        r.update(state="wait", key=key, dir=d, path=path, size=(size[0], size[1]))
        return r

    def _queue(self, ptr, dev, song):
        song = song()
        loc, name = locate(dev, song), dev.name
        try:
            als = song.file_path or ""
        except Exception:  # noqa: BLE001
            als = ""
        with self._lock:
            self._done[ptr] = {"state": "wait"}
            self._jobs.append((ptr, loc, name, als))
        if self._thread is None or not self._thread.is_alive():
            self._thread = threading.Thread(target=self._worker, name="LiveRemote maxpanel")
            self._thread.daemon = True
            self._thread.start()
        self._wake.set()

    def sections(self, dev, dev_id, song):
        """{XM: [...], XMB: [...]} for the device on the page (dev: Live's device, None for none; song: a function
        giving Live's song, called only for a Max device)"""
        if dev is None or not str(getattr(dev, "class_name", "")).startswith("Mx"):
            return {"XM": ["XM\t%s\tnone\t\t0\t0" % dev_id], "XMB": []}
        ptr = dev_id
        with self._lock:
            r = self._done.get(ptr)
            if r is not None and r.get("name") not in (None, dev.name):
                r = None   # renamed: look again
        if r is None:
            self._queue(ptr, dev, song)
            r = {"state": "wait"}
        else:
            r["name"] = dev.name
        state = r["state"]
        if state == "wait" and r.get("key"):
            lrp = os.path.join(r["dir"], "panel.lrp")
            if os.path.exists(lrp):
                r["state"] = state = "ready"
            elif time.time() - self._asked.get(r["key"], 0) > 10:
                self._asked[r["key"]] = time.time()
                self._send_helper(("mxbuild %s %s" % (r["key"], r["dir"])).encode("utf-8", "replace"))
        xm = "XM\t%s\t%s\t%s\t%s\t%s" % (dev_id, state, r.get("key", ""), (r.get("size") or ("0", "0"))[0],
                                          (r.get("size") or ("0", "0"))[1])
        xmb = []
        if r.get("params") is not None:   # the binding, and the banks in the panel's order (Live's parameter list)
            params = list(dev.parameters)
            names = [p.name for p in params]
            if r.get("names") != names:
                r["names"], r["bind"] = names, bind(r["params"], names)
                r["order"] = None if r.get("explicit_banks") else layout_order(r["widgets"], r["bind"], len(names))
            self._order = (dev_id, r["order"])
        else:
            self._order = (dev_id, None)
        if state == "ready":
            for slot, i in sorted(r["bind"].items()):
                p = params[i]
                q = bool(getattr(p, "is_quantized", False))
                items = SEP.join(_clean(x) for x in p.value_items) if q else ""
                xmb.append("XMB\t%d\t%d\t%.6g\t%.6g\t%d\t%s" % (slot, i, p.min, p.max, int(q), items))
        return {"XM": [xm], "XMB": xmb}

    _order = (None, None)

    def bank_order(self, dev_id):
        """the device's parameters in the panel's order (layout_order) for the page's banks, None: Ableton's banks
        (not a Max device, no panel, or the device defines its banks)"""
        return self._order[1] if self._order[0] == dev_id else None

    def command(self, op, w):
        if op == "mxget" and len(w) >= 3:   # the MPC lacks a package (from an offset on): lrhelper sends it
            key = w[1]
            if len(key) != 8 or any(c not in "0123456789abcdef" for c in key):
                return
            lrp = os.path.join(CACHE, key, "panel.lrp")
            if os.path.exists(lrp):
                os.utime(os.path.dirname(lrp), None)
                self._send_helper(("mxsend %s %d %s" % (key, max(0, int(w[2])), lrp)).encode("utf-8", "replace"))


def locate(dev, song):
    """(track key, ordinal among the Max devices of that track (depth first, as in the Set's XML))"""
    import Live
    o, track = dev, None
    for _ in range(64):
        o = getattr(o, "canonical_parent", None)
        if o is None:
            break
        if isinstance(o, Live.Track.Track):
            track = o
            break
    key = ("?", -1)
    if track is not None:
        for kind, lst in (("t", song.tracks), ("r", song.return_tracks)):
            for i, t in enumerate(lst):
                if t == track:
                    key = (kind, i)
        if track == song.master_track:
            key = ("m", 0)
    n = [0, -1]

    def walk(devs):
        for d in devs:
            if str(getattr(d, "class_name", "")).startswith("Mx"):
                if d == dev:
                    n[1] = n[0]
                n[0] += 1
            if getattr(d, "can_have_chains", False):
                for ch in d.chains:
                    walk(ch.devices)
                if getattr(d, "can_have_drum_pads", False):
                    pass
            if getattr(d, "return_chains", None):
                for ch in d.return_chains:
                    walk(ch.devices)
    if track is not None:
        walk(track.devices)
    return (key, n[1])
