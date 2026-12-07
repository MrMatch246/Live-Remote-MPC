# browser: Live Remote's own browser over Live's browser API.
#
# Live's browser is a set of trees (Browser.sounds, .drums, ... of BrowserItem: name, children, is_folder,
# is_loadable, is_device, uri) with load_item, preview_item, stop_preview and hotswap_target. It has no search, so
# the script builds its own index: the trees are walked a little per tick (never more than INDEX_BUDGET of Live's
# main thread), the result is cached on disk and replaced by a fresh walk after every start. Recents are what was
# loaded through Live Remote (persisted); Collections (Live's colour tags) come first, as in Live.
#
# The MPC owns the cursor and asks for windows of a listing, so the wheel never waits for the network. Paths name
# a listing: a root key ("sounds", "colors.0", "user_folders.1", "recents") then child indices ("sounds/4/12");
# search results are the listing "?<seq>". Names are ASCII (the MPC's fonts), tabs separate fields.
#
# Lines:
#   BRR <key>\x1f<name>\x1f<colour>...     the roots in order (colour: Live's colour label 0-6 for collections, -1)
#   BRX <indexed> <building> <preview volume 0..1> <volume text> <Swap device or ->
#   BRL <path> <ver> <total> <letters>     a listing's header (ver changes when its content does; letters:
#                                          "<index>:<initial>" where the initial changes, for the jump Q-Link)
#   BRE <path> <ver> <index> <kind> <flags> <name> [<target> <where>]
#                                          one entry; kind f folder, d device, p preset, s sample, c clip, k pack,
#                                          x other; flags 1 has children, 2 loadable, 4 previewable; target / where
#                                          only in search results and recents (the real path, its location)
#   BRG <path> <index>                     show this listing with this entry selected (Swap, a stepped preset)
#   BRT <text>                             what just happened (loaded, refused)
# Commands:
#   br_on 1|0                  the browser is shown / hidden (preview stops, Swap ends)
#   br_list <path> <offset> <count>
#   br_preview <path> | -      preview the entry at <path> (the last one per tick wins) / stop
#   br_load <path> <name>      load it (onto the MPC's track, or in place of the Swap target)
#   br_load_new <after> <path> <name>   load it into a new track of the right kind (MIDI for instruments, kits,
#                              sounds, MIDI effects and MIDI clips; audio for audio effects, samples and audio clips;
#                              a plug-in by its own type, from its AU / VST3 description) right after track <after>
#                              (the script's __init__ makes the track, track_kind decides)
#   br_search <seq> <query>    search; the results are the listing "?<seq>"
#   br_swap 1|0                Swap: the selected device becomes the hotswap target, the browser opens on its own
#                              category (BRG)
#   br_step -1|1               previous / next content of the selection (preset of the device, sample of a Simpler
#                              or of the selected drum pad), from any view
#   br_vol <0..1>              preview volume (the main track's cue volume)
#   pp_open / pp_close / pp_load   a plug-in's own presets on the selected device (presets.py): while that list is
#                              open, its folders are the roots and br_list / br_search / br_step go to it
#
# Live lists a plug-in's VST3 and Audio Unit presets as the plug-in item's children (the item is no folder): such an
# item holds more, and those files count as presets. presets.py's own preset files ("Live Remote Buffer - ...") are
# left out everywhere, and so are their folders while they hold nothing else: a plug-in whose only child is its
# buffer file is a leaf (it loads), never an empty folder.
#
# The MPC's track, never Live's selected one: Swap and stepping take the MPC's track's device. Live's
# load_item has no target, it loads onto Live's selected track: so a load selects the MPC's track in Live for the
# load and gives Live's selection back at once (the one place Live Remote touches Live's selection; a hidden track,
# inside a folded group, is refused rather than unfolded). A track Live adds for what cannot go on the target (an
# instrument onto an audio track) becomes the MPC's selection.
import json
import os
import time
import unicodedata
import zlib
from bisect import bisect_right
from collections import deque

try:
    import Live
except ImportError:  # the unit tests install a fake before importing the script
    Live = None

CONFIG = os.path.expanduser("~/.config/live-remote")
INDEX_BUDGET = 0.008       # seconds of Live's main thread per tick for the index (build, load, save)
INDEX_REBUILD = 1800.0     # a fresh walk this often (the library changes rarely)
INDEX_START = 3.0          # seconds after the script starts before the first walk (Live is still loading)
CHILDREN_TTL = 15.0        # a listing read from Live is reused this long
RESEND = 5.0               # roots and status resent this often while shown (a reconnecting MPC catches up)
MAX_RESULTS = 500
MAX_RECENTS = 40
CHUNK = 4096              # index keys per search chunk
PACKS_DEPTH = 1            # Packs repeat what the type roots hold: only the packs' names are indexed

# (key, name) in Live's order; Collections and Recents come first, user folders after the User Library
ROOTS = [("sounds", "Sounds"), ("drums", "Drums"), ("instruments", "Instruments"), ("audio_effects", "Audio Effects"),
         ("midi_effects", "MIDI Effects"), ("max_for_live", "Max for Live"), ("plugins", "Plug-Ins"),
         ("clips", "Clips"), ("samples", "Samples"), ("packs", "Packs"), ("user_library", "User Library"),
         ("current_project", "Current Project")]
# search ranking: earlier roots first among equal matches
ROOT_RANK = {k: i for i, k in enumerate(["sounds", "drums", "instruments", "audio_effects", "midi_effects",
                                          "max_for_live", "plugins", "clips", "samples", "user_library",
                                          "user_folders", "current_project", "packs"])}
PRESET_EXT = (".adv", ".adg", ".agr", ".alc", ".ams", ".amxd", ".alp", ".vstpreset", ".aupreset")
BUFFER_PREFIX = "Live Remote Buffer - "   # presets.py's own preset files: not listed
BUFFER_FOLDERS = ("Live Remote", "Plug-in Presets")   # their folders (presets.BUFFER_DIR): not listed while only theirs
SAMPLE_EXT = (".wav", ".aif", ".aiff", ".flac", ".mp3", ".ogg", ".m4a", ".aac")
FOLD = {u"ß": "ss", u"æ": "ae", u"Æ": "AE", u"ø": "o", u"Ø": "O", u"ł": "l",
        u"Ł": "L", u"–": "-", u"—": "-", u"’": "'", u"‘": "'", u"“": '"',
        u"”": '"', u"…": "...", u"´": "'", u"×": "x"}


def ascii_name(s):
    """Live's names for the MPC's fonts: accents dropped, a few letters spelled out, no tabs or line breaks"""
    s = u"".join(FOLD.get(c, c) for c in (s or u""))
    s = unicodedata.normalize("NFKD", s)
    s = "".join(c for c in s if ord(c) < 128 and not unicodedata.combining(c))
    s = " ".join(s.replace("\t", " ").replace("\x1f", " ").split())
    return s or "?"


def display_name(name):
    """as Live's browser shows it: presets, racks and clips without their extension, samples with"""
    n = ascii_name(name)
    low = n.lower()
    for e in PRESET_EXT:
        if low.endswith(e) and len(n) > len(e):
            return n[:-len(e)]
    return n


def norm(s):
    """the search form: lower case, words of letters and digits"""
    out = []
    for c in ascii_name(s).lower():
        out.append(c if c.isalnum() else " ")
    return " ".join("".join(out).split())


def search_key(name):
    n = display_name(name)
    low = n.lower()
    for e in SAMPLE_EXT:
        if low.endswith(e):
            n = n[:-len(e)]
            break
    return norm(n)


def kind_of(item, root_key, depth):
    try:
        if root_key == "packs" and depth == 1:
            return "k"
        if item.is_device:
            return "d"
        low = item.name.lower()
        if any(low.endswith(e) for e in SAMPLE_EXT):
            return "s"
        if low.endswith(".alc") or low.endswith(".mid"):
            return "c"
        if any(low.endswith(e) for e in PRESET_EXT):
            return "p"
        if item.is_folder:
            return "f"
    except Exception:  # noqa: BLE001 - an item Live dropped meanwhile
        return "x"
    return "x" if item.is_loadable else "f"


AU_DIRS = ("/Library/Audio/Plug-Ins/Components", "~/Library/Audio/Plug-Ins/Components")
VST3_DIRS = ("/Library/Audio/Plug-Ins/VST3", "~/Library/Audio/Plug-Ins/VST3")
_plugin_types = None


def plugin_types():
    """{(format, vendor, name) lower-case: "midi" | "audio"}: whether a plug-in is an instrument, from what it says
    of itself (an AU's Info.plist type aumu / aumf, a VST3's moduleinfo.json sub categories). Read once."""
    global _plugin_types
    if _plugin_types is not None:
        return _plugin_types
    out = {}
    try:
        import plistlib
        for d in AU_DIRS:
            d = os.path.expanduser(d)
            for f in os.listdir(d) if os.path.isdir(d) else []:
                try:
                    with open(os.path.join(d, f, "Contents", "Info.plist"), "rb") as fh:
                        info = plistlib.load(fh)
                except Exception:  # noqa: BLE001
                    continue
                for c in info.get("AudioComponents", []):
                    vendor, _, name = (c.get("name") or "").partition(": ")
                    kind = "midi" if c.get("type") in ("aumu", "aumf") else "audio"
                    out[("auv2", vendor.strip().lower(), name.strip().lower())] = kind
        for d in VST3_DIRS:
            d = os.path.expanduser(d)
            for f in os.listdir(d) if os.path.isdir(d) else []:
                try:
                    with open(os.path.join(d, f, "Contents", "Resources", "moduleinfo.json")) as fh:
                        info = json.load(fh)
                except Exception:  # noqa: BLE001
                    continue
                vendor = (info.get("Factory Info", {}).get("Vendor") or "").lower()
                for c in info.get("Classes", []):
                    if c.get("Category") != "Audio Module Class":
                        continue
                    subs = [x.lower() for x in c.get("Sub Categories", [])]
                    kind = "midi" if "instrument" in subs or "synth" in subs or "sampler" in subs else "audio"
                    out[("vst3", (c.get("Vendor") or vendor).lower(), (c.get("Name") or "").lower())] = kind
    except Exception:  # noqa: BLE001
        pass
    _plugin_types = out
    return out


def track_kind_of(chain):
    """"midi" or "audio": the kind of track an entry belongs on, from its place in the browser (root key, then the
    folder and entry names)"""
    root = chain[0].split(".")[0]
    names = [n.lower() for n in chain[1:]]
    last = names[-1] if names else ""
    if any(last.endswith(e) for e in SAMPLE_EXT):
        return "audio"
    if last.endswith(".mid"):
        return "midi"
    if root in ("sounds", "drums", "instruments", "midi_effects"):
        return "midi"
    if root in ("audio_effects", "samples"):
        return "audio"
    if root == "plugins" and len(chain) >= 4:
        fmt = names[0].replace(" ", "")
        kind = plugin_types().get((fmt, names[-2], last))
        if kind is None:   # vendor named differently, or a VST2 (no description): by the name alone
            kind = next((k for (_f, _v, n), k in plugin_types().items() if n == last), None)
        return kind or "midi"
    for n in names:   # Max for Live, the User Library, Packs, Collections: the folders say what it is
        if "audio effect" in n:
            return "audio"
        if "midi effect" in n or "instrument" in n or "drum" in n:
            return "midi"
    return "midi"


def flags_of(item, kind):
    f = 0
    try:
        if item.is_folder:
            f |= 1
        elif kind in ("d", "x") and any(not _hidden(c) for c in item.children):
            f |= 1   # a device with its presets; a plug-in with its VST3 / AU presets (Live lists them as its children);
            #          a plug-in whose only child is Live Remote's own preset file stays a leaf: it loads
        if item.is_loadable:
            f |= 2
            if kind in ("s", "c", "p") and not item.is_folder:
                f |= 4
    except Exception:  # noqa: BLE001
        pass
    return f


def _is_buffer(item):
    try:
        return item.name.startswith(BUFFER_PREFIX)
    except Exception:  # noqa: BLE001
        return False


def _hidden(item):
    """Live Remote's own files are never listed: presets.py's preset files, and their folders in the User Library
    (Live Remote / Plug-in Presets) while those hold nothing else"""
    if _is_buffer(item):
        return True
    try:
        if not item.is_folder or item.name not in BUFFER_FOLDERS:
            return False
        return all(_hidden(c) for c in item.children)
    except Exception:  # noqa: BLE001
        return False


def crc(names):
    return zlib.crc32("\x1f".join(names).encode("utf-8", "replace")) & 0xFFFFFFFF


class Index(object):
    """Every browser entry as parallel lists (ids are list positions). Entry 0.. are added in walk order, so a
    parent's id is always smaller than its children's. Root entries have parent -1 and their key in root_key."""

    def __init__(self):
        self.names, self.keys, self.parent, self.pos, self.flags, self.kinds = [], [], [], [], [], []
        self.root_key = {}          # id of a root entry -> its key
        self.complete = False
        self._queue = deque()       # (item, id, depth) folders still to read
        self._ctx = {}              # folder id -> normalized names of it and its ancestors (context words)
        self._root_of = {}          # folder id -> root key
        self._chunks = []           # (first id, keys joined by newlines, start of each key): str.find runs in C
        self._chunked = 0           # ids below this are in a chunk

    def __len__(self):
        return len(self.names)

    def add(self, parent, pos, flags, kind, name):
        self.names.append(name)
        self.keys.append(search_key(name) if parent >= 0 else norm(name))
        self.parent.append(parent)
        self.pos.append(pos)
        self.flags.append(flags)
        self.kinds.append(kind)
        n = len(self.names)
        if n - self._chunked >= CHUNK:
            keys = self.keys[self._chunked:n]
            starts, at = [], 0
            for k in keys:
                starts.append(at)
                at += len(k) + 1
            self._chunks.append((self._chunked, "\n".join(keys), starts))
            self._chunked = n
        return n - 1

    def containing(self, word, lo, hi):
        """ids in [lo, hi) whose name holds word"""
        out = []
        for first, text, starts in self._chunks:
            if first + len(starts) <= lo or first >= hi:
                continue
            pos = text.find(word)
            while pos >= 0:
                line = bisect_right(starts, pos) - 1
                i = first + line
                if lo <= i < hi:
                    out.append(i)
                nxt = starts[line + 1] if line + 1 < len(starts) else len(text)
                pos = text.find(word, nxt)
        out.extend(i for i in range(max(lo, self._chunked), hi) if word in self.keys[i])
        return out

    # ---- the walk ----
    def start(self, roots):
        """roots: [(key, display name, BrowserItem)]"""
        for key, name, item in roots:
            i = self.add(-1, -1, 1, "r", name)
            self.root_key[i] = key
            self._queue.append((item, i, 0))

    def step(self, budget):
        """walk until the budget is spent; True when the walk is done"""
        t0 = time.time()
        while self._queue:
            item, pid, depth = self._queue.popleft()
            key = self.root(pid)
            if key == "packs" and depth >= PACKS_DEPTH:
                continue
            try:
                kids = list(item.children)
            except Exception:  # noqa: BLE001
                kids = []
            kids = [c for c in kids if not _hidden(c)]
            for k, c in enumerate(kids):
                try:
                    name = display_name(c.name)
                    kind = kind_of(c, key, depth + 1)
                    fl = flags_of(c, kind)
                except Exception:  # noqa: BLE001
                    continue
                i = self.add(pid, k, fl, kind, name)
                if fl & 1:
                    self._queue.append((c, i, depth + 1))
            if time.time() - t0 > budget:
                break
        self.complete = not self._queue
        return self.complete

    # ---- entries ----
    def root(self, i):
        """the key of the root an entry is under"""
        p = i if self.parent[i] < 0 else self.parent[i]
        r = self._root_of.get(p)
        if r is None:
            j = p
            while self.parent[j] >= 0:
                j = self.parent[j]
            r = self._root_of[p] = self.root_key.get(j, "")
        return r

    def chain(self, i):
        """names from the root entry down to i"""
        out = []
        while i >= 0:
            out.append(self.names[i])
            i = self.parent[i]
        return out[::-1]

    def path(self, i):
        parts = []
        while i >= 0 and self.parent[i] >= 0:
            parts.append(str(self.pos[i]))
            i = self.parent[i]
        return "/".join([self.root_key.get(i, "")] + parts[::-1])

    def context(self, pid):
        """the normalized names of a folder and its ancestors (what a word may match besides the name)"""
        c = self._ctx.get(pid)
        if c is None:
            c = (self.context(self.parent[pid]) + " " if self.parent[pid] >= 0 else "") + self.keys[pid]
            self._ctx[pid] = c
        return c

    def where(self, i):
        """the location of an entry: its root's name and up to two folders above it"""
        ch = self.chain(i)[:-1]
        if len(ch) > 3:
            ch = [ch[0]] + ch[-2:]
        return "\x1f".join(ch)

    # ---- search ----
    def score(self, i, full, words):
        """lower is better; None: no match"""
        k = self.keys[i]
        if not k:
            return None
        if k == full:
            return 0
        if k.startswith(full):
            return 1
        sk = " " + k
        if " " + full in sk:
            return 2
        if full in k:
            return 3
        ctx = None
        rank, in_name = 4, False
        for w in words:   # every word in the name or in a folder above, at least one in the name
            if " " + w in sk:
                in_name = True
                continue
            if w in k:
                rank, in_name = max(rank, 5), True
                continue
            if ctx is None:
                p = self.parent[i]
                ctx = " " + self.context(p) if p >= 0 else ""
            if " " + w in ctx:
                rank = max(rank, 6)
                continue
            return None
        return rank if in_name else None

    def scan(self, ids, full, words):
        out = []
        for i in ids:
            if self.parent[i] < 0:
                continue
            s = self.score(i, full, words)
            if s is not None:
                out.append((s, i))
        return out

    def order(self, scored):
        """ranked ids; a loadable that an earlier root already holds under the same name and kind is left out"""
        def key(si):
            s, i = si
            return (s, ROOT_RANK.get(self.root(i).split(".")[0], 99), self.flags[i] & 1, len(self.names[i]),
                    self.names[i].lower())
        out, seen = [], {}
        for s, i in sorted(scored, key=key):
            if self.flags[i] & 2 and not self.flags[i] & 1:
                d = (self.keys[i], self.kinds[i])
                r = self.root(i)
                if seen.setdefault(d, r) != r:
                    continue
            out.append(i)
            if len(out) >= MAX_RESULTS:
                break
        return out

    # ---- on disk ----
    def dump_lines(self):
        roots = dict(self.root_key)
        for i in range(len(self.names)):
            if i in roots:
                yield "R\t%s\t%s\n" % (roots[i], self.names[i])
            else:
                yield "E\t%d\t%d\t%d\t%s\t%s\n" % (self.parent[i], self.pos[i], self.flags[i], self.kinds[i],
                                                    self.names[i])

    def load_line(self, line):
        f = line.rstrip("\n").split("\t")
        if f[0] == "R" and len(f) == 3:
            i = self.add(-1, -1, 1, "r", f[2])
            self.root_key[i] = f[1]
        elif f[0] == "E" and len(f) == 6:
            p = int(f[1])
            if 0 <= p < len(self.names):
                self.add(p, int(f[2]), int(f[3]), f[4], f[5])
            else:
                raise ValueError("bad parent")


class Search(object):
    """one query over an index, refined as the user types and as the index grows"""

    def __init__(self, index, query, prev=None):
        self.index, self.query = index, query
        self.full = norm(query)
        self.words = self.full.split()
        self.scanned, self.matches, self.result = 0, [], []
        if prev is not None and prev.index is index and prev.full and self.full.startswith(prev.full):
            # what the shorter query did not match cannot match a longer one: only its matches are scored again
            self.matches = index.scan([i for _s, i in prev.matches], self.full, self.words)
            self.scanned = prev.scanned
        self.run()

    def run(self):
        """score what the index added since the last run; True when the result changed"""
        n = len(self.index)
        if not self.words:
            changed = bool(self.result)
            self.result, self.scanned = [], n
            return changed
        if self.scanned < n:   # only entries holding a word in their name can match
            ids = set()
            for w in self.words:
                ids.update(self.index.containing(w, self.scanned, n))
            self.matches.extend(self.index.scan(sorted(ids), self.full, self.words))
            self.scanned = n
        res = self.index.order(self.matches)
        changed = res != self.result
        self.result = res
        return changed


class Browser(object):
    def __init__(self, log, song, browser=None, config=CONFIG, track=None, select=None):
        self._log, self._song = log, song
        self._track = track or (lambda: song.view.selected_track)   # the MPC's track (the script's sel)
        self._select = select            # (track): the MPC selects a track Live added
        self.chose_device = None         # (device): the MPC's device page goes to what a load put on its track
        self._browser = browser          # the tests hand in a fake; Live: Application.browser
        self._config = config
        self.on = False
        self.swap = None                 # the Swap target's name while Swap is on
        self.loaded = None               # what the last load / step loaded, for its undo step's name
        self._out = []
        self._children = {}              # path -> (time, items, names, kinds, flags, ver)
        self._roots, self._roots_at = [], -1e9
        self._roots_sent, self._status_sent, self._resent = None, None, 0.0
        self._index = Index()            # what search uses
        self._build = None               # a fresh walk in progress
        self._build_at = time.time() + INDEX_START
        self._loading = None             # (index, lines) of the cached index being read
        self._saving = None              # (file, line generator) of the index being written
        self._search = None
        self._seq, self._ver = 0, 0
        self._search_at = 0.0
        self._preview = None             # the last preview asked for ("-": stop); done once per tick
        self._step_mem = {}              # slot -> (class, folder path, index) of the last step there
        self._recents = self._read_recents()
        self._listening = None
        self.pp = None                   # a plug-in's presets (presets.py): its list replaces Live's while open
        self._start_cache()

    def _b(self):
        if self._browser is None:
            self._browser = Live.Application.get_application().browser
        return self._browser

    def disconnect(self):
        self.set_on(False)
        if self._listening is not None:
            try:
                self._listening.remove_full_refresh_listener(self._refresh)
            except Exception:  # noqa: BLE001
                pass
            self._listening = None
        if self._saving is not None:
            try:
                self._saving[0].close()
            except OSError:
                pass
            self._saving = None

    # ---- roots and listings ----
    def roots(self):
        """[(key, display name, colour label or -1, item or None)] in the order the MPC shows them (read again
        every 2 s: collections and user folders can change)"""
        now = time.time()
        if now - self._roots_at < 2.0:
            return self._roots
        b = self._b()
        out = []
        for i, c in enumerate(list(getattr(b, "colors", None) or [])):
            out.append(("colors.%d" % i, ascii_name(c.name), i % 7, c))
        out.append(("recents", "Recents", -1, None))
        for key, name in ROOTS:
            item = getattr(b, key, None)
            if item is not None:
                out.append((key, name, -1, item))
        for i, f in enumerate(list(getattr(b, "user_folders", None) or [])):
            out.append(("user_folders.%d" % i, ascii_name(f.name), -1, f))
        self._roots, self._roots_at = out, now
        return out

    def _root_item(self, key):
        return next((item for k, _n, _c, item in self.roots() if k == key), None)

    def _root_name(self, key):
        return next((n for k, n, _c, _i in self.roots() if k == key), dict(ROOTS).get(key, key))

    def children(self, path):
        """(items, names, kinds, flags, ver) of a real listing (cached for a while), or None"""
        now = time.time()
        hit = self._children.get(path)
        if hit and now - hit[0] < CHILDREN_TTL:
            return hit[1:]
        parts = path.split("/")
        if len(parts) == 1:
            item = self._root_item(parts[0])
        else:
            up = self.children("/".join(parts[:-1]))
            try:
                k = int(parts[-1])
            except ValueError:
                return None
            item = up[0][k] if up and 0 <= k < len(up[0]) else None
        if item is None:
            return None
        key = parts[0].split(".")[0]
        try:
            items = [c for c in item.children if not _hidden(c)]
        except Exception:  # noqa: BLE001
            items = []
        names, kinds, flags = [], [], []
        for c in items:
            k = kind_of(c, key, len(parts))
            names.append(display_name(c.name))
            kinds.append(k)
            flags.append(flags_of(c, k))
        ver = crc(names)
        if len(self._children) > 64:   # the oldest go
            for p, _v in sorted(self._children.items(), key=lambda kv: kv[1][0])[:16]:
                del self._children[p]
        self._children[path] = (now, items, names, kinds, flags, ver)
        return items, names, kinds, flags, ver

    def item_at(self, path):
        parts = path.rsplit("/", 1)
        if len(parts) == 1:
            return self._root_item(path)
        up = self.children(parts[0])
        try:
            k = int(parts[1])
        except ValueError:
            return None
        return up[0][k] if up and 0 <= k < len(up[0]) else None

    def chain_of(self, path):
        """names from the root key down to the entry at path, or None"""
        parts = path.split("/")
        out = [parts[0]]
        for n in range(1, len(parts)):
            up = self.children("/".join(parts[:n]))
            try:
                k = int(parts[n])
            except ValueError:
                return None
            if not up or not 0 <= k < len(up[1]):
                return None
            out.append(up[1][k])
        return out

    def walk(self, chain):
        """(item, path) by names (for an entry whose position moved: the library changed), or (None, None)"""
        path = chain[0]
        if self._root_item(path) is None:
            return None, None
        for name in chain[1:]:
            up = self.children(path)
            if not up or name not in up[1]:
                return None, None
            path = "%s/%d" % (path, up[1].index(name))
        return self.item_at(path), path

    @staticmethod
    def letters(names):
        """"<index>:<initial>" where the initial changes; none for a list that is not in order"""
        out, last = [], None
        for i, n in enumerate(names):
            c = n[:1].upper()
            c = c if c.isalpha() else "#"
            if c != last:
                out.append("%d:%s" % (i, c))
                last = c
        return " ".join(out) if len(out) <= 27 else ""

    def _virtual(self, path):
        """entries of Recents and of the search results: [(kind, flags, name, target, where)]"""
        out = []
        if path == "recents":
            for i, r in enumerate(self._recents):
                ch = r["chain"]
                where = self._root_name(ch[0]) + ("\x1f" + ch[-2] if len(ch) > 2 else "")
                out.append((r["kind"], 2 | (4 if r["kind"] in ("s", "c", "p") else 0), ch[-1], "recents/%d" % i,
                            where))
            return out
        s = self._search
        if s is None or path != "?%d" % self._seq:
            return out
        ix = s.index
        for i in s.result:
            out.append((ix.kinds[i], ix.flags[i], ix.names[i], ix.path(i), ix.where(i)))
        return out

    def _pp_on(self):
        return self.pp is not None and self.pp.on is not None

    def listing(self, path, off, count):
        if self._pp_on() and (path.startswith("pp.") or path.startswith("?")):
            return self.pp.listing(path, off, count)
        off, count = max(0, off), max(0, min(count, 128))
        if path == "recents" or path.startswith("?"):
            v = self._virtual(path)
            ver = self._ver if path.startswith("?") else crc([e[3] + e[2] for e in v])
            lines = ["BRL\t%s\t%x\t%d\t" % (path, ver, len(v))]
            for i in range(off, min(off + count, len(v))):
                k, f, n, t, w = v[i]
                lines.append("BRE\t%s\t%x\t%d\t%s\t%d\t%s\t%s\t%s" % (path, ver, i, k, f, n, t, w))
            return lines
        got = self.children(path)
        if got is None:
            return ["BRL\t%s\t0\t0\t" % path]
        _items, names, kinds, flags, ver = got
        lines = ["BRL\t%s\t%x\t%d\t%s" % (path, ver, len(names), self.letters(names))]
        for i in range(off, min(off + count, len(names))):
            lines.append("BRE\t%s\t%x\t%d\t%s\t%d\t%s" % (path, ver, i, kinds[i], flags[i], names[i]))
        return lines

    def resolve(self, path, name):
        """(item, chain, kind, real path) for the entry a command names, checked against the name the MPC showed;
        (None, None, None, None) when it is gone"""
        none = (None, None, None, None)
        if path.startswith("recents/"):
            try:
                r = self._recents[int(path.split("/")[1])]
            except (ValueError, IndexError):
                return none
            if r["chain"][-1] != name:
                return none
            item = self.item_at(r["path"]) if r.get("path") else None
            if item is None or display_name(item.name) != name:
                item, p = self.walk(r["chain"])
                if item is None:
                    return none
                r["path"] = p
            return item, r["chain"], r["kind"], r["path"]
        if path.startswith("?"):   # search results are addressed by their real path
            return none
        item = self.item_at(path)
        if item is None or display_name(item.name) != name:
            return none
        parts = path.split("/")
        return item, self.chain_of(path), kind_of(item, parts[0].split(".")[0], len(parts) - 1), path

    # ---- Recents ----
    def _recents_file(self):
        return os.path.join(self._config, "browser_recents.json")

    def _read_recents(self):
        try:
            with open(self._recents_file()) as f:
                r = json.load(f)
            return [x for x in r if isinstance(x, dict) and x.get("chain") and x.get("kind")][:MAX_RECENTS]
        except (OSError, ValueError):
            return []

    def _remember(self, chain, kind, path):
        if not chain:
            return
        self._recents = [r for r in self._recents if r["chain"] != chain]
        self._recents.insert(0, {"chain": chain, "kind": kind, "path": path})
        del self._recents[MAX_RECENTS:]
        try:
            if not os.path.isdir(self._config):
                os.makedirs(self._config)
            tmp = self._recents_file() + ".tmp"
            with open(tmp, "w") as f:
                json.dump(self._recents, f)
            os.replace(tmp, self._recents_file())
        except OSError as e:
            self._log("recents: %r" % (e,))

    # ---- the index: cache, walk, save ----
    def _index_file(self):
        return os.path.join(self._config, "browser_index.txt")

    def _start_cache(self):
        try:
            with open(self._index_file()) as f:
                if f.readline().strip() == "LRBI 1":
                    self._loading = (Index(), f.readlines())
        except OSError:
            pass

    def _index_tick(self, now):
        """one slice of index work: read the cache, else write it, else walk"""
        t0 = time.time()
        if self._loading is not None:
            ix, lines = self._loading
            try:
                while lines and time.time() - t0 < INDEX_BUDGET:
                    chunk = lines[:2000]
                    del lines[:2000]
                    for line in chunk:
                        ix.load_line(line)
            except (ValueError, IndexError) as e:
                self._log("index cache unreadable: %r" % (e,))
                self._loading = None
                return
            if not lines:
                ix.complete = True
                if not self._index.complete:
                    self._index = ix
                    self._search_at = 0.0
                self._loading = None
            return
        if self._saving is not None:
            f, gen = self._saving
            try:
                for _ in range(4000):
                    f.write(next(gen))
            except StopIteration:
                f.close()
                os.replace(self._index_file() + ".tmp", self._index_file())
                self._saving = None
            except OSError as e:
                self._log("index save: %r" % (e,))
                self._saving = None
            return
        if self._build is None:
            if now < self._build_at:
                return
            self._build = Index()
            self._build.start([(k, n, item) for k, n, _c, item in self.roots()
                               if item is not None and not k.startswith("colors.")])
            if not self._index.complete:
                self._index = self._build   # nothing better yet: search the walk as it grows
        if self._build.step(INDEX_BUDGET - (time.time() - t0)):   # at least one folder per tick
            self._index = self._build
            self._build = None
            self._build_at = now + INDEX_REBUILD
            self._search_at = 0.0
            try:
                if not os.path.isdir(self._config):
                    os.makedirs(self._config)
                f = open(self._index_file() + ".tmp", "w")
                f.write("LRBI 1\n")
                self._saving = (f, self._index.dump_lines())
            except OSError as e:
                self._log("index save: %r" % (e,))

    def _refresh(self):
        """Live read its library again: listings are read again, a fresh walk starts"""
        self._children.clear()
        self._roots_at = -1e9
        if self._build is None:
            self._build_at = 0.0

    # ---- Swap and stepping: what the selection holds and where it is in the browser ----
    def _selected_device(self):
        """the MPC's device on the MPC's track (the device page's), else the track's own selected device"""
        try:
            t = self._track()
            dev = self.device_of(t) if self.device_of is not None else None
            return dev if dev is not None else (t.view.selected_device if t is not None else None)
        except Exception:  # noqa: BLE001
            return None

    device_of = None   # (track) -> the device the MPC chose on it (the script sets it: the device page's)

    def _target(self):
        """(device whose content is meant, slot key): the selected device; for a Drum Rack the selected pad's
        Simpler (its sample), as on an MPC"""
        dev = self._selected_device()
        if dev is None:
            return None, None
        target, note = dev, -1
        try:
            if dev.class_name == "DrumGroupDevice":
                pad = dev.view.selected_drum_pad
                chains = list(pad.chains) if pad is not None else []
                if chains:
                    sim = next((d for d in chains[0].devices if d.class_name == "OriginalSimpler"), None)
                    if sim is not None:
                        target, note = sim, pad.note
        except Exception:  # noqa: BLE001
            pass
        track = self._track()
        devs = list(getattr(track, "devices", []))
        pos = next((n for n, d in enumerate(devs) if d == dev), -1)
        return target, (getattr(track, "_live_ptr", id(track)), pos, note)

    def _find_child(self, roots, name):
        """the path of the first child named name directly under one of the roots, or None"""
        for r in roots:
            got = self.children(r)
            if got and name in got[1]:
                return "%s/%d" % (r, got[1].index(name))
        return None

    def _find_indexed(self, name, kinds, under=None, roots=None):
        """(listing path, index) of an indexed entry named name below `under` or in `roots` (earlier roots win)"""
        ix = self._index
        best = None
        for i in range(len(ix)):
            if ix.names[i] != name or ix.parent[i] < 0 or ix.kinds[i] not in kinds:
                continue
            p = ix.path(i)
            if under is not None and not p.startswith(under + "/"):
                continue
            if roots is not None and p.split("/")[0] not in roots:
                continue
            r = ROOT_RANK.get(p.split("/")[0].split(".")[0], 99)
            if best is None or r < best[0]:
                best = (r, p)
        if best is None:
            return None
        folder, k = best[1].rsplit("/", 1)
        return folder, int(k)

    def _sample_loc(self, dev):
        """(folder, index) of the sample a Simpler plays: by file name, the folder names deciding between equals"""
        try:
            fp = dev.sample.file_path
        except Exception:  # noqa: BLE001
            return None
        if not fp:
            return None
        name = ascii_name(os.path.basename(fp))
        dirs = set(norm(d) for d in fp.replace("\\", "/").split("/")[:-1] if d)
        ix = self._index
        best = None
        for i in range(len(ix)):
            if ix.names[i] != name or ix.kinds[i] != "s":
                continue
            j, overlap = ix.parent[i], 0
            while j >= 0:
                overlap += ix.keys[j] in dirs
                j = ix.parent[j]
            if best is None or overlap > best[0]:
                best = (overlap, i)
        if best is None:
            return None
        folder, k = ix.path(best[1]).rsplit("/", 1)
        return folder, int(k)

    def _preset_loc(self, dev):
        """(folder, index, exact) of the device's own presets, its current preset selected when it is known"""
        try:
            name, cls, cname = ascii_name(dev.name), ascii_name(dev.class_display_name), dev.class_name
        except Exception:  # noqa: BLE001
            return None
        types = ("instruments", "drums", "audio_effects", "midi_effects")
        if cname.endswith("GroupDevice"):   # a rack: its preset is a sound, a kit or a rack preset
            hit = self._find_indexed(name, ("p",), roots=("sounds", "drums") + types)
            if hit:
                return hit + (True,)
            folder = self._find_child(types, cls)
        elif cname.startswith("Mx"):   # Max for Live: the device in its kind's folder
            hit = self._find_indexed(name, ("d", "p"), under="max_for_live")
            return hit + (True,) if hit else None
        elif cname in ("PluginDevice", "AuPluginDevice"):
            hit = self._find_indexed(name, ("d",), under="plugins")
            return hit + (True,) if hit else None
        else:
            folder = self._find_child(types, cls)
        if folder is None:
            return None
        got = self.children(folder)
        if got and name in got[1]:
            return folder, got[1].index(name), True
        hit = self._find_indexed(name, ("p",), under=folder)   # a preset in a subfolder of the device
        return hit + (True,) if hit else (folder, 0, False)

    def _content(self, target):
        """(what, (folder, index, exact) or None): 'sample' for a Simpler playing a file, 'plugin', else 'preset'"""
        cname = getattr(target, "class_name", "")
        if cname == "OriginalSimpler" and getattr(getattr(target, "sample", None), "file_path", ""):
            loc = self._sample_loc(target)
            return "sample", loc + (True,) if loc else None
        if cname in ("PluginDevice", "AuPluginDevice"):
            return "plugin", self._preset_loc(target)
        return "preset", self._preset_loc(target)

    def _hotswap(self, target):
        """Live's hotswap target; Live refuses to set the device it already targets ("Couldn't set hotswap target"),
        so that is left as it is"""
        b = self._b()
        try:
            cur = b.hotswap_target
        except Exception:  # noqa: BLE001
            cur = None
        if target is not None and cur is not None and cur == target:
            return
        b.hotswap_target = target

    def swap_on(self):
        target, _slot = self._target()
        if target is None:
            self._toast("No device")
            return
        try:
            self._hotswap(target)
        except Exception as e:  # noqa: BLE001
            self._log("hotswap: %r" % (e,))
        self.swap = ascii_name(target.name)
        what, loc = self._content(target)
        if loc is None:
            loc = {"sample": ("samples", 0), "plugin": ("plugins", 0)}.get(what)
        if loc is not None:
            self._out.append("BRG\t%s\t%d" % loc[:2])

    def swap_off(self):
        if self.swap is not None:
            self.swap = None
            try:
                self._hotswap(None)
            except Exception:  # noqa: BLE001
                pass

    def step(self, d):
        self.loaded = None
        target, slot = self._target()
        if target is None:
            self._toast("No device")
            return
        what, loc = self._content(target)
        if what == "plugin":
            self._toast("No presets")
            return
        mem = self._step_mem.get(slot)
        cls = getattr(target, "class_name", "")
        if mem is not None and mem[0] == cls and (loc is None or not loc[2]):
            loc = (mem[1], mem[2], True)   # where the last step went (a device does not always show its preset)
        if loc is None:
            self._toast("No samples" if what == "sample" else "No presets")
            return
        folder, k, exact = loc
        got = self.children(folder)
        if not got:
            return
        items, names, kinds, flags, _ver = got
        j = k + d if exact else (0 if d > 0 else len(items) - 1)
        while 0 <= j < len(items) and not (flags[j] & 2 and not flags[j] & 1):
            j += d
        if not 0 <= j < len(items):
            self._toast(("First " if d < 0 else "Last ") + what)
            return
        b = self._b()
        try:   # the hot-swap the person in Live may have open: given back after the step
            before = b.hotswap_target
        except Exception:  # noqa: BLE001
            before = None
        mac_same = before is not None and before == target   # theirs is this device: Live keeps it on the new one
        try:
            self._hotswap(target)
            b.load_item(items[j])
        finally:
            try:
                if self.swap is not None:
                    self._hotswap(self._target()[0])
                elif not mac_same:
                    self._hotswap(before)
            except Exception:  # noqa: BLE001 - their device is gone meanwhile
                try:
                    self._hotswap(None)
                except Exception:  # noqa: BLE001
                    pass
        self._step_mem[slot] = (cls, folder, j)
        try:
            tn = ascii_name(self._track().name)   # the MPC's track (the step's target is on it), not Live's
        except Exception:  # noqa: BLE001
            tn = None
        # what it loaded, where: the toast and the undo step's name (one step of Live's own, named on the MPC)
        self.loaded = "%s%s %s" % (tn + ": " if tn else "", "Sample" if what == "sample" else "Preset", names[j])
        path = "%s/%d" % (folder, j)
        self._remember(self.chain_of(path), kinds[j], path)
        self._toast(self.loaded)
        if self.on:
            self._out.append("BRG\t%s\t%d" % (folder, j))

    # ---- a plug-in's presets (presets.py) ----
    def step_is_pp(self):
        """Shift + - / + goes to the plug-in's own presets (the selected device is a plug-in presets.py knows)"""
        try:
            return self.pp is not None and self.pp.handles_step(self._selected_device())
        except Exception:  # noqa: BLE001
            return False

    def pp_open(self):
        if self.pp is None:
            return
        self.swap_off()
        lines = self.pp.open(self._selected_device())
        self._out.extend(lines)
        self._roots_sent = None

    # ---- commands ----
    def _toast(self, text):
        self._out.append("BRT\t%s" % ascii_name(text))

    def load(self, path, name, track=None):
        """load an entry (onto the MPC's track, or in place of the Swap target; or onto `track`, a track the MPC just
        made); True when it was loaded"""
        self.loaded = None
        item, chain, kind, real = self.resolve(path, name)
        if item is None:
            self._toast("Not found: " + name)
            return False
        b = self._b()
        if track is None and self.swap is not None:
            try:
                self._hotswap(self._target()[0])
            except Exception:  # noqa: BLE001
                pass
            b.load_item(item)   # in place of the target: wherever it is
        elif not self._load_onto(track if track is not None else self._track(), item):
            return False
        self._remember(chain, kind, real)
        try:
            t = (track if track is not None else self._track()).name   # the MPC's track: where it went
        except Exception:  # noqa: BLE001
            t = None
        self._toast("%s: %s" % (t, name) if t else name)
        self.loaded = "%s: Load %s" % (ascii_name(t), name) if t else "Load %s" % name
        return True

    def track_kind(self, path, name):
        """"midi" | "audio" for the entry a command names (see track_kind_of), None when it is gone"""
        item, chain, _kind, _real = self.resolve(path, name)
        if item is None or not chain:
            return None
        return track_kind_of(chain)

    def _load_onto(self, track, item):
        """load_item onto the MPC's track: Live loads onto its selected track, so that is the MPC's for this one call
        and Live's own comes back right after (a track Live adds meanwhile becomes the MPC's)"""
        song = self._song
        if track is None:
            self._toast("No track")
            return False
        if not getattr(track, "is_visible", True):
            self._toast("Open its group first")
            return False
        view = song.view
        before = view.selected_track
        n = len(song.tracks)
        theirs = list(song.tracks)
        try:
            if not before == track:
                view.selected_track = track
            self._b().load_item(item)
        finally:
            try:
                if not view.selected_track == before and not before == None:   # noqa: E711
                    view.selected_track = before
            except Exception:  # noqa: BLE001 - their track went meanwhile
                pass
        if len(song.tracks) > n:   # Live made a track for it
            new = next((t for t in song.tracks if not any(t == o for o in theirs)), None)
            if new is not None:
                track = new
                if self._select is not None:
                    self._select(new)
        if self.chose_device is not None:   # the loaded device: Live puts it in the track's own selection
            try:
                dev = track.view.selected_device
                if dev is not None:
                    self.chose_device(dev)
            except Exception:  # noqa: BLE001
                pass
        return True

    def _do_preview(self):
        path, self._preview = self._preview, None
        b = self._b()
        if path == "-":
            b.stop_preview()
            return
        if path.startswith("recents/"):
            try:
                item, _p = self.walk(self._recents[int(path.split("/")[1])]["chain"])
            except (ValueError, IndexError):
                item = None
        else:
            item = self.item_at(path)
        if item is not None and item.is_loadable and not item.is_folder:
            b.preview_item(item)
        else:
            b.stop_preview()

    def search(self, seq, query):
        if self._pp_on():
            self._out.extend(self.pp.search(seq, query))
            return
        self._seq = seq
        self._ver += 1
        self._search = Search(self._index, query, self._search)
        self._search_at = time.time()
        self._out.extend(self.listing("?%d" % seq, 0, 40))

    def set_on(self, on):
        if on == self.on:
            return
        self.on = on
        if on:
            self._roots_sent = self._status_sent = None
            self._roots_at = -1e9
            if self._listening is None:
                try:
                    b = self._b()
                    b.add_full_refresh_listener(self._refresh)
                    self._listening = b
                except Exception:  # noqa: BLE001
                    pass
        else:
            self.swap_off()
            if self.pp is not None:
                self.pp.close()
            try:
                self._b().stop_preview()
            except Exception:  # noqa: BLE001
                pass

    def _cue(self):
        try:
            return self._song.master_track.mixer_device.cue_volume
        except Exception:  # noqa: BLE001
            return None

    def set_volume(self, v):
        p = self._cue()
        if p is not None:
            p.value = p.min + max(0.0, min(1.0, v)) * (p.max - p.min)

    def command(self, op, w):
        if op == "br_on":
            self.set_on(w[1] == "1")
        elif op == "br_list":
            self._out.extend(self.listing(w[1], int(w[2]), int(w[3])))
        elif op == "br_preview":
            self._preview = w[1]
        elif op == "br_load":
            self.load(w[1], " ".join(w[2:]))
        elif op == "br_search":
            self.search(int(w[1]), " ".join(w[2:]))
        elif op == "br_swap":
            if w[1] == "1":
                self.swap_on()
            else:
                self.swap_off()
        elif op == "br_step":
            d = 1 if int(w[1]) > 0 else -1
            if self.step_is_pp():
                self.pp.step(self._selected_device(), d)
            else:
                self.step(d)
        elif op == "pp_open":
            self.pp_open()
        elif op == "pp_close":
            if self.pp is not None:
                self.pp.close()
            self._roots_sent = None   # Live's roots again
        elif op == "pp_load" and len(w) > 2 and self.pp is not None:
            self.pp.pick(w[1], " ".join(w[2:]))
        elif op == "br_vol":
            self.set_volume(float(w[1]))

    # ---- the update loop ----
    def _status(self):
        building = self._build is not None or self._loading is not None
        p = self._cue()
        v, txt = 0.0, "-"
        if p is not None:
            v = (p.value - p.min) / (p.max - p.min) if p.max > p.min else 0.0
            txt = ascii_name(str(p))
        if self.swap is not None:   # the target was replaced by what was loaded: name what is there now
            t = self._target()[0]
            self.swap = ascii_name(t.name) if t is not None else self.swap
        return "BRX\t%d\t%d\t%.4f\t%s\t%s" % (len(self._index), 1 if building else 0, v, txt, self.swap or "-")

    def tick(self, now):
        """the lines to send now: replies to commands and, while shown, roots and status when they change"""
        try:
            self._index_tick(now)
        except Exception as e:  # noqa: BLE001
            self._log("browser index: %r" % (e,))
            self._build = None
            self._build_at = now + INDEX_REBUILD
        if self._preview is not None:
            try:
                self._do_preview()
            except Exception as e:  # noqa: BLE001
                self._log("preview: %r" % (e,))
        if self._search is not None and now - self._search_at > 1.0:   # the index grew or was replaced
            self._search_at = now
            s = self._search
            if s.index is not self._index:
                self._search = Search(self._index, s.query)
                changed = True
            else:
                changed = s.run()
            if changed:
                self._ver += 1
                self._out.extend(self.listing("?%d" % self._seq, 0, 40))
        if self.pp is not None:
            try:
                self._out.extend(self.pp.tick(now))
            except Exception as e:  # noqa: BLE001
                self._log("presets: %r" % (e,))
        if self.on:
            resend = now - self._resent >= RESEND
            if resend:
                self._resent = now
            if self._pp_on():
                roots = self.pp.roots_line()
            else:
                roots = "BRR\t" + "\t".join("%s\x1f%s\x1f%d" % (k, n, c) for k, n, c, _i in self.roots())
            if roots != self._roots_sent or resend:
                self._roots_sent = roots
                self._out.append(roots)
            st = self._status()
            if st != self._status_sent or resend:
                self._status_sent = st
                self._out.append(st)
        out, self._out = self._out, []
        return out
