# presets: a plug-in's own preset library on the MPC (the device page's Presets button), loaded into the device.
#
# Live has no API to load a plug-in preset into a device, and lists only the VST3 / Audio Unit presets of a plug-in.
# Live Remote's helper (helper/core/lrh_presets.c) indexes the plug-ins' presets: VST3 and AU presets, VST2 programs and
# banks (.fxp / .fxb), NKS presets, and a few synths' own files (adapters), and turns a preset into the file Live loads
# (.vstpreset / .aupreset: the state the plug-in would save itself). Here that file is copied over one preset file per
# plug-in, "the buffer"
#     <User Library>/Live Remote/Plug-in Presets/Live Remote Buffer - <Plugin>.vstpreset | .aupreset
# which Live lists under the plug-in (it reads the file again at every load), and the buffer is hot-swapped onto the
# device: Live replaces the device's state in place (same device, same chain place, the configured parameters kept).
# Live keeps the whole state in the Set, so the Set never depends on the buffer. The buffer is our own file: it never
# touches a preset of the user's, and Live never applies it by itself (it is no default).
#
# Formats: a VST3 device takes .vstpreset, an Audio Unit .aupreset. A VST2 device cannot: Live has no way to load a
# program file into it, and loading the VST3 preset would replace it by the VST3 plug-in (its automation and mappings
# lost), so the MPC says that browsing needs the VST3 or AU version. Whether a device is the VST2 or the VST3 version
# of a plug-in installed as both: Live's browser relation of the device to each plug-in item (a device loaded in this
# session), our own loads, else the saved Set (automation.py reads the plug-in's format there).
#
# VST2 states (.fxp, .fxb, NKS) and Arturia's own files: a plug-in's VST3 or AU version takes them in one of a few
# forms (VERIFY), or not at all. The first such pick per plug-in version finds out by loading: the pick, then another preset, in each form;
# when Live's parameters differ between the two the plug-in took them (an ignored state changes nothing). The other
# preset is undone again, a form that failed whole; the verdict is kept (preset_checks.json) and such presets of a
# plug-in that takes none are left out of its list. A plug-in that shows no parameters in Live cannot be checked.
# Parameter programs (FxCk / FxBk) are set through Live's parameters, when Live shows all of them.
#
# Loading: the MPC asks for a preset on a press (with Auto Load on, also when the cursor rests on it); one load at a
# time: the helper converts (ppconv), the script copies the result over the buffer and loads it in a tick of its own,
# as one undo step "<track>: Preset <name>" (sealed, so Live never joins two loads into one step; a step whose change the
# script cannot see is named all the same: undosteps' quiet entries). A newer pick replaces one still waiting.
#
# Self-test of the adapters: their first load per plug-in, format and plug-in version is checked against what Live
# should show (the helper's "expect" lines: the preset's macro names and values, where the plug-in shows them as
# parameters). A plug-in that ignored the state (a format change) switches its preset browsing off for that version
# (preset_checks.json), the load is undone and the MPC says why. Every converted state is also decoded again and
# checked whole by the helper.
#
# Lines (Live -> MPC):
#   XR <device id> <state> <plugin> <preset> <message>   (device page) the device's presets: state ok | ask (VST2 or
#                         VST3: asked when opened) | format (a VST2, or a format the presets cannot go into: the
#                         message says which is needed) | off (its self-test failed) | none (no presets) | - (not a plug-in)
#   BRP <state> <plugin> <preset> <message>          the Presets list is open on this device (state as XR; "busy" while
#                         a load is on its way)
#   BRR / BRL / BRE / BRG / BRT as browser.py, with the plug-in's folders as the roots (keys pp.<n>): its folders,
#                         then Favourites and Rated (the stars and hearts the plug-ins' own browsers keep: the helper's
#                         ratings.txt, read only; Rated has the most stars first), Authors and Tags where the presets
#                         have them; search results address presets as ppe.<n>. A preset's flags: 2, 8 a favourite,
#                         its stars << 4
# Commands: pp_open <device id>, pp_close, pp_load <path> <name>, br_step on a plug-in (Shift + - / +), br_list /
#           br_search while the list is open.
import json
import os
import shutil
import time
import zlib

try:
    import Live
except ImportError:  # the unit tests install a fake before importing the script
    Live = None

from .browser import ascii_name, norm

CONFIG = os.path.expanduser("~/.config/live-remote")
INDEX = os.path.join(CONFIG, "presets")
CHECKS = os.path.join(CONFIG, "preset_checks.json")
NAMES = os.path.join(CONFIG, "preset_names.json")
BUFFER_DIR = ("Live Remote", "Plug-in Presets")
CONV_WAIT = 8.0            # seconds the helper may take for a preset file
ITEM_WAIT = 20.0           # seconds Live may take to list a new buffer file
CHECK_AFTER = 0.6          # the self-test reads the device this long after a load (Live shows the state a tick later)
MAX_RESULTS = 500
EXT = {"vst3": ".vstpreset", "au": ".aupreset"}
# the kinds of preset a plug-in may or may not take, and the forms they are tried in (checked by loading, _verifying)
VERIFY = {"chunk": {"vst3": ("chunk", "vst2bank"), "au": ("juce", "vstdata")},   # VST2 states (.fxp, .fxb, NKS)
          "arturia": {"vst3": ("arturia",)}}                                     # Arturia's own files
VERIFY_WHAT = {"chunk": "VST2 and NKS presets", "arturia": "presets"}
VENDOR_WIDE = ("arturia",)   # one vendor's format: checked on any of its plug-ins, it holds for one that shows nothing
ADAPTERS = ("xj", "vital", "h2p", "juxml")   # the per-synth adapters (the helper's lrh_pxj.c, lrh_padapt.c)
FMT_BIT = {"vst3": 1, "au": 2}


def _clean(s):
    return ascii_name(s).replace("\t", " ") if s else ""


def safe_file_name(s):
    return "".join("-" if c in '/:\\' else c for c in ascii_name(s)).strip() or "Plug-in"


class Plugin(object):
    __slots__ = ("key", "name3", "nameau", "vendor", "cid", "au", "vst2", "count", "ver3", "verau")

    def name(self, fmt):
        return self.nameau if fmt == "au" else self.name3

    def version(self, fmt):
        return self.verau if fmt == "au" else self.ver3


def read_plugins(path):
    """plugins.txt -> {key: Plugin}"""
    out = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        if f.readline().strip() != "LRPP 1":
            raise ValueError("not a plug-in list")
        for line in f:
            w = line.rstrip("\n").split("\t")
            if len(w) < 11 or w[0] != "P":
                continue
            p = Plugin()
            p.key, p.name3, p.nameau, p.vendor, p.cid, p.au = [("" if x == "-" else x) for x in w[1:7]]
            p.vst2, p.count, p.ver3, p.verau = w[7] == "1", int(w[8]), ("" if w[9] == "-" else w[9]), ("" if w[10] == "-" else w[10])
            out[p.key] = p
    return out


class Entry(object):
    __slots__ = ("folder", "fmts", "kind", "name", "author", "tags", "desc", "path")


def read_ratings(path):
    """ratings.txt -> {path: (stars 0..5, favourite)}: what the plug-ins' own browsers keep"""
    out = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        if f.readline().strip() != "LRPR 1":
            raise ValueError("not a rating list")
        for line in f:
            w = line.rstrip("\n").split("\t")
            if len(w) >= 4 and w[0] == "R":
                try:
                    out[w[3]] = (max(0, min(5, int(w[1]))), w[2] == "1")
                except ValueError:
                    pass
    return out


def read_presets(path):
    """<key>.txt -> (folders {id: (parent, name)} in file order, [Entry])"""
    folders, entries = {}, []
    with open(path, encoding="utf-8", errors="replace") as f:
        if not f.readline().startswith("LRPI 1"):
            raise ValueError("not a preset index")
        for line in f:
            w = line.rstrip("\n").split("\t")
            if w[0] == "F" and len(w) >= 4:
                folders[int(w[1])] = (int(w[2]), w[3])
            elif w[0] == "E" and len(w) >= 9:
                e = Entry()
                e.folder, e.fmts, e.kind = int(w[1]), int(w[2]), w[3]
                e.name, e.author, e.tags, e.desc, e.path = w[4], w[5], w[6], w[7], w[8]
                entries.append(e)
    return folders, entries


class Tree(object):
    """one plug-in's presets for one format, as the MPC's browser shows them: roots (its top folders, then Authors and
    Tags), folders, presets. A listing's children: ("f", name, node) or ("p", name, entry index)."""

    def __init__(self, folders, entries, fmt, off=(), ratings=None):
        bit = FMT_BIT[fmt]
        self.entries = [e for e in entries if e.fmts & bit and e.kind not in off]   # (kinds the plug-in does not take)
        ratings = ratings or {}
        self.rate = [ratings.get(e.path, (0, False)) for e in self.entries]   # (stars, favourite)
        self.dirs = {0: []}
        self.items = {0: []}
        self.fname = {0: ""}
        self.parent = {0: -1}
        for fid, (parent, name) in folders.items():
            self.dirs.setdefault(fid, [])
            self.items.setdefault(fid, [])
            self.dirs.setdefault(parent, []).append(fid)
            self.fname[fid] = ascii_name(name)
            self.parent[fid] = parent
        for i, e in enumerate(self.entries):
            self.items.setdefault(e.folder, []).append(i)
        self.count = {}
        self._count(0)
        roots = [("dir", self.fname[f], f) for f in self.dirs[0] if self.count.get(f)]
        if self.items[0]:
            roots.insert(0, ("dir0", "Presets", 0))
        self.authors = self._groups(lambda e: [e.author] if e.author else [])
        self.tags = self._groups(lambda e: [t.strip() for t in e.tags.split(",") if t.strip()])
        by_name = lambda i: self.entries[i].name.lower()   # noqa: E731
        self.favs = sorted((i for i, r in enumerate(self.rate) if r[1]), key=by_name)
        self.rated = sorted((i for i, r in enumerate(self.rate) if r[0]), key=lambda i: (-self.rate[i][0], by_name(i)))
        if self.favs:
            roots.append(("favs", "Favourites", None))
        if self.rated:
            roots.append(("rated", "Rated", None))
        if self.authors:
            roots.append(("authors", "Authors", None))
        if self.tags:
            roots.append(("tags", "Tags", None))
        self.roots = roots
        self.keys = [norm(e.name) + " " + norm(e.author) + " " + norm(e.tags) + " " + norm(self.where(i))
                     for i, e in enumerate(self.entries)]

    def _count(self, fid):
        n = len(self.items.get(fid, [])) + sum(self._count(c) for c in self.dirs.get(fid, []))
        self.count[fid] = n
        return n

    def _groups(self, of):
        g = {}
        for i, e in enumerate(self.entries):
            for k in of(e):
                g.setdefault(ascii_name(k), []).append(i)
        return [(k, sorted(v, key=lambda i: self.entries[i].name.lower())) for k, v in sorted(g.items(), key=lambda kv: kv[0].lower())]

    def where(self, i):
        """the folders a preset is in, outermost first"""
        out, f = [], self.entries[i].folder
        while f > 0:
            out.append(self.fname[f])
            f = self.parent.get(f, 0)
        return "\x1f".join(out[::-1])

    def node_children(self, fid):
        return [("f", self.fname[c], ("dir", c)) for c in self.dirs.get(fid, []) if self.count.get(c)] + \
               [("p", ascii_name(self.entries[i].name), i) for i in self.items.get(fid, [])]

    def children(self, path):
        """the children of a listing path ("pp.<root>/<k>/..."), None: no such listing"""
        parts = path.split("/")
        try:
            r = int(parts[0][3:])
            kind, _name, ref = self.roots[r]
        except (ValueError, IndexError):
            return None
        if kind in ("dir", "dir0"):
            kids = self.node_children(ref) if kind == "dir" else [("p", ascii_name(self.entries[i].name), i) for i in self.items[0]]
        elif kind in ("favs", "rated"):
            kids = [("p", ascii_name(self.entries[i].name), i) for i in (self.favs if kind == "favs" else self.rated)]
        else:
            groups = self.authors if kind == "authors" else self.tags
            kids = [("f", k, ("group", v)) for k, v in groups]
        for p in parts[1:]:
            try:
                k = kids[int(p)]
            except (ValueError, IndexError):
                return None
            if k[0] != "f":
                return None
            what, ref = k[2]
            kids = self.node_children(ref) if what == "dir" else [("p", ascii_name(self.entries[i].name), i) for i in ref]
        return kids

    def locate(self, i):
        """(listing path, index) of preset i in its folder tree, or None"""
        chain, f = [], self.entries[i].folder
        while f > 0:
            chain.append(f)
            f = self.parent.get(f, 0)
        chain = chain[::-1]
        if not chain:
            r = next((k for k, root in enumerate(self.roots) if root[0] == "dir0"), None)
            return None if r is None else ("pp.%d" % r, self.items[0].index(i))
        r = next((k for k, root in enumerate(self.roots) if root[0] == "dir" and root[2] == chain[0]), None)
        if r is None:
            return None
        path = "pp.%d" % r
        for depth in range(1, len(chain)):
            kids = self.node_children(chain[depth - 1])
            k = next((n for n, c in enumerate(kids) if c[0] == "f" and c[2] == ("dir", chain[depth])), None)
            if k is None:
                return None
            path += "/%d" % k
        kids = self.node_children(chain[-1])
        k = next((n for n, c in enumerate(kids) if c[0] == "p" and c[2] == i), None)
        return None if k is None else (path, k)

    def flags(self, i):
        """a preset's flags for the MPC: 2 loadable, 8 a favourite, its stars (0..5) << 4"""
        stars, fav = self.rate[i]
        return 2 | (8 if fav else 0) | (stars << 4)

    def search(self, query):
        words = norm(query).split()
        if not words:
            return []
        scored = []
        for i, key in enumerate(self.keys):
            if not all(w in key for w in words):
                continue
            name = norm(self.entries[i].name)
            s = 0 if name.startswith(words[0]) else 1 if all(w in name for w in words) else 2
            scored.append((s, self.entries[i].name.lower(), i))
        scored.sort()
        return [i for _s, _n, i in scored[:MAX_RESULTS]]


def user_library():
    """the User Library of the running Live (its Library.cfg), else the default place"""
    import glob
    import re
    lib = os.path.expanduser("~/Music/Ableton/User Library")
    cfgs = []
    try:
        app = Live.Application.get_application()
        prefix = "Live %d.%d.%d" % (app.get_major_version(), app.get_minor_version(), app.get_bugfix_version())
        cfgs = sorted(glob.glob(os.path.expanduser("~/Library/Preferences/Ableton/%s*/Library.cfg" % prefix)), key=os.path.getmtime)
    except Exception:  # noqa: BLE001
        pass
    if not cfgs:
        cfgs = sorted(glob.glob(os.path.expanduser("~/Library/Preferences/Ableton/Live 1*/Library.cfg")), key=os.path.getmtime)
    try:
        m = re.search(r'<UserLibrary>.*?<ProjectPath Value="([^"]*)"', open(cfgs[-1], errors="replace").read(), re.S)
        if m and m.group(1):
            lib = os.path.join(m.group(1), "User Library")
    except (IndexError, OSError):
        pass
    return lib


def _ptr(o):
    return getattr(o, "_live_ptr", None) or id(o)


class PluginPresets(object):
    def __init__(self, log, song, browser=None, track=None, helper_send=None, step=None, saved_format=None,
                 index=INDEX, checks=CHECKS, names=NAMES, buffer_dir=None, clock=time.time):
        self._log, self._song = log, song
        self._browser = browser                  # Live's browser (the tests hand in a fake)
        self._track = track                      # () -> the MPC's track
        self._helper_send = helper_send          # (bytes) -> lrhelper's request port
        self._step = step                        # (name, run, readers, after_undo) -> False when this tick is taken
        self._saved_format = saved_format        # (track, device) -> "vst2" | "vst3" | "au" | None (the saved Set)
        self._index, self._checks_file, self._names_file = index, checks, names
        self._buffer_dir = buffer_dir
        self._clock = clock
        self.device_of = None                    # (track) -> the device the MPC's page shows
        self._plugins, self._plugins_mt = {}, None
        self._trees = {}                         # (key, fmt) -> ((mtime, off, ratings mtime), Tree)
        self._ratings, self._ratings_mt = {}, None
        self._checks = self._read_json(checks)
        self._names = self._read_json(names)
        self._current = {}                       # device pointer -> preset name (loaded through here)
        self._fmt_known = {}                     # device pointer -> format (seen loaded through here)
        self._items = {}                         # (fmt, plugin name) -> Live's plug-in item
        self.on = None                           # the open list: dict(dev, track, plugin, fmt, tree, ver)
        self._out = []
        self._seq = int(clock() * 10) % 1000000
        self._job = None                         # the load on its way: dict(...)
        self._next = None                        # a newer pick waiting for it
        self._check = None                       # a self-test waiting to read the device
        self._stale = []                         # (seq, format, time) of conversions a newer pick replaced
        self._verify, self._verify_wait = None, 0.0   # finding out the form a plug-in takes VST2 states in
        self._loaded = 0
        self._search_seq = 0
        self._search = []
        self.busy = False

    # ---- files ----
    @staticmethod
    def _read_json(path):
        try:
            with open(path) as f:
                d = json.load(f)
            return d if isinstance(d, dict) else {}
        except (OSError, ValueError):
            return {}

    def _write_json(self, path, d):
        try:
            tmp = path + ".tmp"
            with open(tmp, "w") as f:
                json.dump(d, f)
            os.replace(tmp, path)
        except OSError as e:
            self._log("presets: %r" % (e,))

    def plugins(self):
        path = os.path.join(self._index, "plugins.txt")
        try:
            mt = os.path.getmtime(path)
        except OSError:
            return {}
        if mt != self._plugins_mt:
            try:
                self._plugins, self._plugins_mt = read_plugins(path), mt
                self._trees = {}
            except (OSError, ValueError) as e:
                self._log("presets: plug-in list: %r" % (e,))
        return self._plugins

    def tree(self, plugin, fmt):
        path = os.path.join(self._index, plugin.key + ".txt")
        try:
            mt = os.path.getmtime(path)
        except OSError:
            return None
        off = tuple(k for k in VERIFY if self._kind_off(plugin, fmt, k))
        ratings = self.ratings()
        hit = self._trees.get((plugin.key, fmt))
        if hit and hit[0] == (mt, off, self._ratings_mt):
            return hit[1]
        try:
            folders, entries = read_presets(path)
        except (OSError, ValueError) as e:
            self._log("presets: %s: %r" % (plugin.key, e))
            return None
        t = Tree(folders, entries, fmt, off, ratings)
        self._trees[(plugin.key, fmt)] = ((mt, off, self._ratings_mt), t)
        return t

    def ratings(self):
        """the stars and favourites of the plug-ins' own browsers (the helper's ratings.txt), read again when changed"""
        path = os.path.join(self._index, "ratings.txt")
        try:
            mt = os.path.getmtime(path)
        except OSError:
            self._ratings, self._ratings_mt = {}, None
            return self._ratings
        if mt != self._ratings_mt:
            try:
                self._ratings, self._ratings_mt = read_ratings(path), mt
            except (OSError, ValueError) as e:
                self._log("presets: ratings: %r" % (e,))
                self._ratings, self._ratings_mt = {}, mt
        return self._ratings

    # ---- presets a plug-in may or may not take (VERIFY): which form it takes, found out once per version ----
    def _kind_key(self, p, fmt, kind):
        return self._check_key(p, fmt) + "/" + kind

    def _kind_off(self, p, fmt, kind):
        v = self._checks.get(self._kind_key(p, fmt, kind))
        return bool(v) and not v.startswith("route:")

    # ---- the device: its plug-in, its format ----
    @staticmethod
    def _is_plugin(dev):
        return getattr(dev, "class_name", "") in ("PluginDevice", "AuPluginDevice")

    def _plugin_for(self, name, fmt):
        """the plug-in with presets of this name in this format"""
        for p in self.plugins().values():
            if fmt == "au" and p.au and p.nameau == name:
                return p
            if fmt in ("vst3", "vst2") and p.cid and p.name3 == name:
                return p
        return None

    def _relation(self, dev, name):
        """the format of the plug-in item Live loaded this device from (this session), else None"""
        b = self._b()
        found = None
        try:
            before = b.hotswap_target
        except Exception:  # noqa: BLE001
            before = None
        try:
            if not (before is not None and before == dev):
                b.hotswap_target = dev
            for folder in b.plugins.children:
                fmt = "vst3" if folder.name == "VST3" else "vst2" if folder.name == "VST" else "au" if folder.name.startswith("AU") else None
                if fmt is None:
                    continue
                for it in self._find_items(folder, name):
                    rel = str(b.relation_to_hotswap_target(it)).split(".")[-1]
                    if rel in ("equal", "descendant", "ancestor"):
                        found = fmt
                        break
                if found:
                    break
        except Exception as e:  # noqa: BLE001
            self._log("presets: relation: %r" % (e,))
        finally:
            try:
                if not (before is not None and before == dev):
                    b.hotswap_target = before
            except Exception:  # noqa: BLE001
                pass
        return found

    @staticmethod
    def _find_items(folder, name, depth=0):
        """plug-in items of this name under a format folder (vendor folders in between)"""
        out = []
        try:
            for c in folder.children:
                if c.name == name and c.is_loadable:
                    out.append(c)
                elif c.is_folder and depth < 2:
                    out.extend(PluginPresets._find_items(c, name, depth + 1))
        except Exception:  # noqa: BLE001
            pass
        return out

    def state(self, dev, ask=False):
        """(state, plugin, fmt, message) of a device: state as the XR line's; ask: settle a VST2 / VST3 question now"""
        if dev is None or not self._is_plugin(dev):
            return "-", None, None, ""
        name = dev.class_display_name
        if dev.class_name == "AuPluginDevice":
            fmt = "au"
        else:
            fmt = self._fmt_known.get(_ptr(dev))
            p3 = self._plugin_for(name, "vst3")
            if fmt is None and p3 is not None and not p3.vst2:
                fmt = "vst3"   # only the VST3 version is installed
            if fmt is None and (p3 is not None or self._plugin_for(name, "au") is not None):
                saved = self._saved_format(self._track(), dev) if self._saved_format is not None else None
                fmt = saved if saved in ("vst2", "vst3") else (self._relation(dev, name) if ask else None)
                if fmt is not None:
                    self._fmt_known[_ptr(dev)] = fmt
        if fmt is None:
            p = self._plugin_for(name, "vst3")
            if p is None:   # only Audio Unit presets: whichever this is, they need the AU
                if self._plugin_for(name, "au") is not None:
                    return "format", None, None, "%s: preset browsing needs the AU version" % _clean(name)
                return "none", None, None, ""
            return "ask", p, None, ""
        p = self._plugin_for(name, fmt) if fmt != "vst2" else None
        if p is None:   # a format the presets cannot go into (VST2; an AU of a plug-in whose presets are VST3 only)
            other = [f for f in ("vst3", "au") if f != fmt and self._plugin_for(name, f) is not None]
            if not other:
                return "none", None, fmt, ""
            return "format", None, fmt, "%s: preset browsing needs the %s version" % (
                _clean(name), " or ".join({"vst3": "VST3", "au": "AU"}[f] for f in other))
        check = self._checks.get(self._check_key(p, fmt))
        if check and check != "ok":
            return "off", p, fmt, check
        off = [k for k in VERIFY if self._kind_off(p, fmt, k)]
        if off:   # presets that do not load into it: off when it has nothing else
            t = self.tree(p, fmt)
            if t is not None and not t.entries:
                return "off", p, fmt, self._checks.get(self._kind_key(p, fmt, off[0]))
        return "ok", p, fmt, ""

    @staticmethod
    def _check_key(p, fmt):
        return "%s/%s/%s" % (p.key, fmt, p.version(fmt) or "?")

    def current(self, dev):
        """the preset loaded into this device through Live Remote, or "" """
        n = self._current.get(_ptr(dev))
        if n is None:
            n = self._names.get(self._name_key(dev), "")
        return n

    def _name_key(self, dev):
        try:
            t = self._track()
            idx = next((k for k, d in enumerate(t.devices) if d == dev), -1)
            path = getattr(self._song, "file_path", "") or ""
            return "%s\x1f%s\x1f%d\x1f%s" % (path, t.name, idx, dev.class_display_name)
        except Exception:  # noqa: BLE001
            return ""

    changed = None   # () -> the device page reads the XR line again (the script sets it)

    def _set_current(self, dev, name):
        self._current[_ptr(dev)] = name
        if self.changed is not None:
            self.changed()
        k = self._name_key(dev)
        if k and k.split("\x1f")[0]:   # a saved Set: kept with its file's name for the next time it is open
            if name:
                self._names[k] = name
            else:
                self._names.pop(k, None)
            while len(self._names) > 2000:
                self._names.pop(next(iter(self._names)))
            self._write_json(self._names_file, self._names)

    def xr_line(self, dev, dev_id):
        """the device page's XR line for this device"""
        try:
            st, p, fmt, msg = self.state(dev)
        except Exception as e:  # noqa: BLE001
            self._log("presets: state: %r" % (e,))
            st, p, fmt, msg = "-", None, None, ""
        if st == "-":
            return "XR\t%s\t-" % dev_id
        name = _clean(p.name(fmt) if p is not None and fmt else getattr(dev, "class_display_name", ""))
        return "XR\t%s\t%s\t%s\t%s\t%s" % (dev_id, st, name, _clean(self.current(dev)) if st != "none" else "", _clean(msg))

    # ---- the list ----
    def _b(self):
        if self._browser is None:
            self._browser = Live.Application.get_application().browser
        return self._browser

    def open(self, dev):
        """the Presets list on this device; lines for the MPC"""
        self.on = None
        if self._helper_send is not None:
            self._helper_send(b"ppscan")
        st, p, fmt, msg = self.state(dev, ask=True)
        name = _clean(getattr(dev, "class_display_name", "") if dev is not None else "")
        if st != "ok":
            if st == "none":
                msg = "No presets found for %s" % name if dev is not None else "No device"
            elif st == "ask":
                msg = "%s: VST2 or VST3? Save the Set, then try again" % name
            return ["BRP\t%s\t%s\t\t%s" % (st, name, _clean(msg))]
        tree = self.tree(p, fmt)
        if tree is None or not tree.entries:
            return ["BRP\tnone\t%s\t\tNo presets found for %s" % (name, name)]
        self.on = dict(dev=dev, track=self._track(), plugin=p, fmt=fmt, tree=tree, ptr=_ptr(dev))
        out = self._brp()
        out.append(self.roots_line())
        cur = self.current(dev)
        i = next((k for k, e in enumerate(tree.entries) if e.name == cur), None) if cur else None
        loc = tree.locate(i) if i is not None else None
        out.append("BRG\t%s\t%d" % loc if loc else "BRG\tpp.0\t0")
        return out

    def close(self):
        self.on = None
        self._next = None

    def _brp(self):
        o = self.on
        if o is None:
            return []
        p, fmt = o["plugin"], o["fmt"]
        return ["BRP\t%s\t%s\t%s\t" % ("busy" if self._job or self._next or self._verify else "ok", _clean(p.name(fmt)),
                                       _clean(self.current(o["dev"])))]

    def roots_line(self):
        t = self.on["tree"]
        return "BRR\t" + "\t".join("pp.%d\x1f%s\x1f-1" % (i, _clean(name)) for i, (_k, name, _r) in enumerate(t.roots))

    def listing(self, path, off, count):
        t = self.on["tree"] if self.on else None
        off, count = max(0, off), max(0, min(count, 128))
        if t is None:
            return ["BRL\t%s\t0\t0\t" % path]
        if path.startswith("?"):
            res = self._search if path == "?%d" % self._search_seq else []
            ver = zlib.crc32(("%d" % self._search_seq).encode()) & 0xFFFFFFFF
            lines = ["BRL\t%s\t%x\t%d\t" % (path, ver, len(res))]
            for k in range(off, min(off + count, len(res))):
                i = res[k]
                e = t.entries[i]
                where = t.where(i)
                if e.author:
                    where = (where + "\x1f" if where else "") + _clean(e.author)
                lines.append("BRE\t%s\t%x\t%d\tp\t%d\t%s\tppe.%d\t%s" % (path, ver, k, t.flags(i), _clean(e.name), i,
                                                                     where or "-"))
            return lines
        kids = t.children(path)
        if kids is None:
            return ["BRL\t%s\t0\t0\t" % path]
        names = [n for _k, n, _r in kids]
        ver = zlib.crc32("\x1f".join(names).encode("utf-8", "replace")) & 0xFFFFFFFF
        from .browser import Browser
        lines = ["BRL\t%s\t%x\t%d\t%s" % (path, ver, len(kids), Browser.letters(names) if all(k[0] == "p" for k in kids) else "")]
        for k in range(off, min(off + count, len(kids))):
            kind, name, ref = kids[k]
            lines.append("BRE\t%s\t%x\t%d\t%s\t%d\t%s" % (path, ver, k, kind, 1 if kind == "f" else t.flags(ref), name))
        return lines

    def search(self, seq, query):
        self._search_seq = seq
        t = self.on["tree"] if self.on else None
        self._search = t.search(query) if t is not None else []
        return self.listing("?%d" % seq, 0, 40)

    def _entry_at(self, path):
        t = self.on["tree"] if self.on else None
        if t is None:
            return None
        if path.startswith("ppe."):
            try:
                i = int(path[4:])
            except ValueError:
                return None
            return i if 0 <= i < len(t.entries) else None
        parent, _, k = path.rpartition("/")
        kids = t.children(parent) if parent else None
        try:
            kind, _n, ref = kids[int(k)]
        except (TypeError, ValueError, IndexError):
            return None
        return ref if kind == "p" else None

    # ---- loading ----
    def pick(self, path, name):
        """the MPC picked a preset of the open list (resting on it, or a press)"""
        o = self.on
        i = self._entry_at(path)
        if o is None or i is None or ascii_name(o["tree"].entries[i].name) != name:
            self._out.append("BRT\tNot found: %s" % _clean(name))
            return
        self._queue(o["dev"], o["track"], o["plugin"], o["fmt"], o["tree"], i)

    def handles_step(self, dev):
        return self._is_plugin(dev) and self.state(dev)[0] in ("ok", "format", "off", "ask")

    def step(self, dev, d):
        """Shift + - / +: the previous / next preset of the device's plug-in, in the folder of the current one"""
        st, p, fmt, msg = self.state(dev, ask=True)
        if st != "ok":
            self._out.append("BRT\t%s" % _clean(msg or "No presets"))
            return
        t = self.tree(p, fmt)
        if t is None or not t.entries:
            self._out.append("BRT\tNo presets")
            return
        cur = self.current(dev)
        i = next((k for k, e in enumerate(t.entries) if e.name == cur), None) if cur else None
        if i is None:
            j = 0 if d > 0 else len(t.entries) - 1
        else:
            j = i + d   # the index is sorted by folder, then name: the neighbour in the same folder or the next one
            if not 0 <= j < len(t.entries):
                self._out.append("BRT\t%s preset" % ("First" if d < 0 else "Last"))
                return
        self._queue(dev, self._track(), p, fmt, t, j)

    def _queue(self, dev, track, plugin, fmt, tree, i):
        pick = dict(dev=dev, track=track, plugin=plugin, fmt=fmt, tree=tree, i=i, entry=tree.entries[i])
        if self._job is None and self._verify is None:
            self._begin(pick)
        else:
            self._next = pick   # one load at a time: the newest pick waits, older ones go
        self._out.extend(self._brp())

    def _begin(self, pick):
        """a pick's route: the file as it is, its adapter's, Live's parameters, or for a VST2 state the form this
        plug-in takes (found out by loading the first time: _verifying)"""
        e, p, fmt = pick["entry"], pick["plugin"], pick["fmt"]
        if e.kind not in VERIFY:
            pick["route"] = e.kind
            return self._start(pick)
        if fmt not in VERIFY[e.kind]:
            self._out.append("BRT\tNot for the %s version" % {"vst3": "VST3", "au": "AU"}[fmt])
            return
        v = self._checks.get(self._kind_key(p, fmt, e.kind), "")
        if v.startswith("route:"):
            pick["route"] = v[6:]
            return self._start(pick)
        if v:
            self._out.append("BRT\t%s" % _clean(v))
            return
        try:
            shown = [q for q in pick["dev"].parameters if q.name != "Device On"]
        except Exception:  # noqa: BLE001
            shown = []
        if not shown:   # nothing Live shows could tell a loaded state from an ignored one
            seen = [v[6:] for k, v in self._checks.items() if k.endswith("/" + e.kind) and v.startswith("route:")]
            if e.kind in VENDOR_WIDE and seen:   # the same vendor's files load into its other plug-ins: this one too
                self._checks[self._kind_key(p, fmt, e.kind)] = "route:" + seen[0]
                self._write_json(self._checks_file, self._checks)
                pick["route"] = seen[0]
                return self._start(pick)
            self._out.append("BRT\t%s: Live shows none of its parameters, its presets cannot be checked (configure a few"
                             " in Live)" % _clean(p.name(fmt)))
            return
        t = pick["tree"]
        others = [k for k, x in enumerate(t.entries) if x.kind == e.kind and k != pick["i"]]
        if not others:
            self._out.append("BRT\t%s: one preset only, it cannot be checked" % _clean(p.name(fmt)))
            return
        far = [k for k in others if t.entries[k].folder != e.folder] or others   # unlike it, from another folder
        q = dict(pick, i=far[0], entry=t.entries[far[0]])
        self._verify = self._verifying(pick, q, VERIFY[e.kind][fmt], self._kind_key(p, fmt, e.kind), VERIFY_WHAT[e.kind])
        self._verify_wait = 0.0
        self._out.append("BRT\tChecking how %s takes its presets" % _clean(p.name(fmt)))
        self._verify_tick(self._clock())

    def _snap(self, dev):
        try:
            return tuple((q.name, round(q.value, 4)) for q in dev.parameters if q.name != "Device On")
        except Exception:  # noqa: BLE001
            return None

    def _verifying(self, pick, other, routes, key, what):
        """each form in turn: the pick, then another preset; they differ in Live's parameters when the plug-in took
        both (an ignored state changes nothing, or leaves both alike). The other preset is undone again; a form that
        failed is undone whole. The verdict is kept for this plug-in version."""
        dev, p, fmt = pick["dev"], pick["plugin"], pick["fmt"]
        for r in routes:
            self._loaded = 0
            yield ("job", dict(pick, route=r))
            if not self._loaded:
                continue
            yield ("wait", CHECK_AFTER)
            sp = self._snap(dev)
            yield ("job", dict(other, route=r))
            if self._loaded == 2:
                yield ("wait", CHECK_AFTER)
                sq = self._snap(dev)
                self._undo_quiet()   # the other one
                yield ("wait", 0.3)
                if sp is not None and sq is not None and sp != sq:
                    self._checks[key] = "route:" + r
                    self._write_json(self._checks_file, self._checks)
                    self._set_current(dev, pick["entry"].name)
                    self._out.append("BRT\t%s" % _clean(self._step_name(pick)))
                    return
            self._undo_quiet()   # this form: undone
            yield ("wait", 0.3)
        msg = "%s %s: its %s do not load into the %s version" % (_clean(p.name(fmt)), p.version(fmt) or "", what,
                                                                  {"vst3": "VST3", "au": "AU"}[fmt])
        self._checks[key] = msg
        self._write_json(self._checks_file, self._checks)
        self._log("presets: %s" % msg)
        self._out.append("BRT\t%s" % msg)
        self._trees.pop((p.key, fmt), None)
        if self.on is not None and self.on.get("plugin") is p:   # the list again, without them
            st = self.open(dev)
            self._out.extend(st)

    def _undo_quiet(self):
        if self._undo is not None:
            self._undo()

    def _verify_tick(self, now):
        while self._verify is not None and self._job is None and now >= self._verify_wait:
            try:
                op = next(self._verify)
            except StopIteration:
                self._verify = None
                if self._next is not None:
                    nxt, self._next = self._next, None
                    self._begin(nxt)
                self._out.extend(self._brp())
                return
            if op[0] == "job":
                self._start(op[1])
            else:
                self._verify_wait = now + op[1]

    def _start(self, pick):
        self._seq += 1
        e = pick["entry"]
        pick.update(seq=self._seq, t=self._clock(), stage="conv")
        self._job = pick
        line = "ppconv %d\t%s\t%s\t%s\t%s" % (self._seq, pick["plugin"].key, pick["fmt"], pick.get("route", "file"), e.path)
        if self._helper_send is not None:
            self._helper_send(line.encode("utf-8", "replace"))

    def _buffer_path(self, plugin, fmt):
        d = self._buffer_dir or os.path.join(user_library(), *BUFFER_DIR)
        return os.path.join(d, "Live Remote Buffer - %s%s" % (safe_file_name(plugin.name(fmt)), EXT[fmt]))

    def _buffer_item(self, plugin, fmt):
        """the buffer's item in Live's browser (under the plug-in), None until Live lists it"""
        name = plugin.name(fmt)
        key = (fmt, name)
        want = "Live Remote Buffer - %s%s" % (safe_file_name(name), EXT[fmt])
        items = self._items.get(key)
        if not items:
            b = self._b()
            items = []
            for folder in b.plugins.children:
                if (fmt == "vst3" and folder.name == "VST3") or (fmt == "au" and folder.name.startswith("AU")):
                    items.extend(self._find_items(folder, name))
            self._items[key] = items
        for it in items:
            try:
                for c in it.children:
                    if c.name == want:
                        return c
            except Exception:  # noqa: BLE001 - Live dropped the item: looked up again next time
                self._items.pop(key, None)
        return None

    def _finish(self, msg=None):
        if msg:
            self._out.append("BRT\t%s" % _clean(msg))
        self._job = None
        if self._next is not None and self._verify is None:
            nxt, self._next = self._next, None
            self._begin(nxt)
        self._out.extend(self._brp())

    def _job_tick(self, now):
        j = self._job
        if j is None:
            return
        if self._next is not None and j["stage"] != "load" and self._verify is None:   # a newer pick: this one is not loaded
            self._stale.append((j["seq"], j["fmt"], now))
            self._job = None
            nxt, self._next = self._next, None
            self._begin(nxt)
            return
        conv = os.path.join(self._index, "conv", "%d" % j["seq"])
        if j["stage"] == "conv":
            if os.path.exists(conv + ".err"):
                try:
                    with open(conv + ".err") as f:
                        msg = f.read().strip()
                except OSError:
                    msg = "failed"
                self._cleanup(conv, j["fmt"])
                return self._finish("%s: %s" % (ascii_name(j["entry"].name), msg))
            if not os.path.exists(conv + ".ok"):
                if now - j["t"] > CONV_WAIT:
                    return self._finish("The helper did not answer")
                return
            if j.get("route") == "params":   # values for Live's parameters: no preset file
                if not self._params_ready(j, conv):
                    return
            else:
                try:
                    with open(conv + ".ok") as f:
                        j["expect"] = [l.split("\t")[1:3] for l in f.read().splitlines() if l.startswith("expect\t")]
                    buf = self._buffer_path(j["plugin"], j["fmt"])
                    if not os.path.isdir(os.path.dirname(buf)):
                        os.makedirs(os.path.dirname(buf))
                    shutil.copyfile(conv + EXT[j["fmt"]], buf + ".tmp")
                    os.replace(buf + ".tmp", buf)
                except (OSError, IndexError) as e:
                    self._cleanup(conv, j["fmt"])
                    return self._finish("Cannot write the preset file (%s)" % e.__class__.__name__)
                self._cleanup(conv, j["fmt"])
                j["stage"], j["t"] = "item", now
        if j["stage"] == "item":
            item = self._buffer_item(j["plugin"], j["fmt"])
            if item is None:
                if now - j["t"] > ITEM_WAIT:
                    return self._finish("Live does not list the preset file")
                self._items.pop((j["fmt"], j["plugin"].name(j["fmt"])), None)
                return
            j["item"], j["stage"] = item, "load"
        if j["stage"] == "load":
            dev = j["dev"]
            if dev is None or dev == None:   # noqa: E711 - deleted meanwhile
                return self._finish("The device is gone")
            if self._step is None:
                self._load(j)
            elif not self._step(self._step_name(j), lambda: self._load(j), self._readers(j), self._after_undo(j)):
                return   # this tick already made a step: the next one
            self._finish()

    def _params_ready(self, j, conv):
        """a parameter program's values (the helper's param lines): loaded when Live shows all of the parameters"""
        try:
            with open(conv + ".ok") as f:
                j["params"] = [float(l.split("\t")[2]) for l in f.read().splitlines() if l.startswith("param\t")]
        except (OSError, ValueError, IndexError):
            j["params"] = []
        self._cleanup(conv, j["fmt"])
        try:
            shown = [q for q in j["dev"].parameters if q.name != "Device On"]
        except Exception:  # noqa: BLE001
            shown = []
        if len(shown) < len(j["params"]) or not j["params"]:
            self._finish("%s: Live shows %d of its %d parameters, its parameter presets need all of them"
                         % (ascii_name(j["plugin"].name(j["fmt"])), len(shown), len(j["params"])))
            return False
        j["item"], j["stage"] = None, "load"
        return True

    @staticmethod
    def _cleanup(conv, fmt):
        for ext in (".ok", ".err", EXT[fmt]):
            try:
                os.remove(conv + ext)
            except OSError:
                pass

    def _step_name(self, j):
        try:
            tn = ascii_name(j["track"].name)
        except Exception:  # noqa: BLE001
            tn = None
        return "%sPreset %s" % (tn + ": " if tn else "", ascii_name(j["entry"].name))

    @staticmethod
    def _readers(j):
        dev = j["dev"]

        def read():
            return {("pp", _ptr(dev)): ("%s: %s" % (ascii_name(dev.name), "parameters"),
                                         tuple((p.name, round(p.value, 4)) for p in dev.parameters))}
        return read

    def _after_undo(self, j):
        dev, before, after = j["dev"], self.current(j["dev"]), j["entry"].name

        def hook(undo):
            try:
                self._set_current(dev, before if undo else after)
                if self.on is not None:
                    self._out.extend(self._brp())
            except Exception as e:  # noqa: BLE001
                self._log("presets: undo: %r" % (e,))
        return hook

    def _load(self, j):
        """the buffer onto the device (Live's hot-swap), Live's own hot-swap target given back after; a parameter
        program: Live's parameters in their order"""
        dev = j["dev"]
        self._loaded += 1
        if j.get("route") == "params":
            shown = [q for q in dev.parameters if q.name != "Device On"]
            for q, v in zip(shown, j["params"]):
                q.value = q.min + max(0.0, min(1.0, v)) * (q.max - q.min)
            self._set_current(dev, j["entry"].name)
            self._out.append("BRT\t%s" % _clean(self._step_name(j)))
            return
        b = self._b()
        try:
            before = b.hotswap_target
        except Exception:  # noqa: BLE001
            before = None
        same = before is not None and before == dev
        try:
            if not same:
                b.hotswap_target = dev
            b.load_item(j["item"])
        finally:
            try:
                if not same:
                    b.hotswap_target = before
            except Exception:  # noqa: BLE001 - the device the person in Live had is gone
                try:
                    b.hotswap_target = None
                except Exception:  # noqa: BLE001
                    pass
        self._fmt_known[_ptr(dev)] = j["fmt"]
        self._set_current(dev, j["entry"].name)
        self._out.append("BRT\t%s" % _clean(self._step_name(j)))
        key = self._check_key(j["plugin"], j["fmt"])
        if j.get("route") in ADAPTERS and self._checks.get(key) is None:   # an adapter's first load of this version:
            self._check = dict(j, key=key, at=self._clock() + CHECK_AFTER)  # checked a moment later

    # ---- the self-test ----
    def _check_tick(self, now):
        c = self._check
        if c is None or now < c["at"]:
            return
        self._check = None
        dev = c["dev"]
        try:
            params = dict((p.name, p.value) for p in dev.parameters)
        except Exception:  # noqa: BLE001 - the device went meanwhile: checked at the next load
            return
        expect = [(n, float(v)) for n, v in c.get("expect", [])]
        seen = [(n, v) for n, v in expect if n in params]
        bad = [(n, v) for n, v in seen if abs(params[n] - v) > 0.02]
        generic = [n for n in params if n.startswith("Macro ") and n[6:].isdigit()]
        if seen:
            ok = len(bad) * 2 <= len(seen)
        else:   # no expected name shown: fine unless the preset names its macros and the device still shows "Macro n"
            ok = not (expect and generic and not any(n.startswith("Macro ") for n, _v in expect))
        p, fmt = c["plugin"], c["fmt"]
        if ok:
            self._checks[c["key"]] = "ok"
            self._write_json(self._checks_file, self._checks)
            return
        msg = "%s %s: its presets did not load, preset browsing is off for this version" % (
            _clean(p.name(fmt)), p.version(fmt) or "")
        self._checks[c["key"]] = msg
        self._write_json(self._checks_file, self._checks)
        self._log("presets: self-test failed for %s (%s)" % (c["key"], bad or "no macro names"))
        self._set_current(dev, "")
        if self._undo is not None:
            self._undo()
        self._out.append("BRT\t%s" % msg)
        if self.on is not None:
            self.on = None
            self._out.append("BRP\toff\t%s\t\t%s" % (_clean(p.name(fmt)), msg))

    _undo = None   # () -> undo the step just made (the script sets it: the journal's quiet undo)

    def tick(self, now):
        for st in list(self._stale):   # files of replaced conversions, once the helper has written them
            conv = os.path.join(self._index, "conv", "%d" % st[0])
            if os.path.exists(conv + ".ok") or os.path.exists(conv + ".err") or now - st[2] > CONV_WAIT:
                self._cleanup(conv, st[1])
                self._stale.remove(st)
        try:
            self._job_tick(now)
        except Exception as e:  # noqa: BLE001
            self._log("presets: load: %r" % (e,))
            self._job = None
        try:
            self._check_tick(now)
        except Exception as e:  # noqa: BLE001
            self._log("presets: check: %r" % (e,))
        try:
            self._verify_tick(now)
        except Exception as e:  # noqa: BLE001
            self._log("presets: verify: %r" % (e,))
            self._verify = None
        out, self._out = self._out, []
        return out
