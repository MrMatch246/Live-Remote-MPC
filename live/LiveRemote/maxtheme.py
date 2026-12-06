# maxtheme: the colours Max for Live gives a device's objects when its patch sets none, read from the user's Live.
#
# Max colours its objects from Live's theme: every colour attribute of a UI class names a theme colour (the
# "dynamiccolor_default" of the attribute in Max's reference pages, e.g. live.dial's activedialcolor is the theme's
# live_value_arc), and the theme "live-dark" gives the values Live's default dark theme uses. maxpanel.py falls back to
# these for every colour a patch does not set itself (or sets by a theme expression).
#
# The tables are built from the Max inside the running Live.app (its live-dark theme and the reference pages of the
# classes maxpanel draws) on first use, on maxpanel's worker thread, and cached by the theme file's size and time:
#   ~/Library/Caches/LiveRemote/maxtheme.json
# Nothing of Max's files ships with Live Remote. Without them (another Live, files moved) both tables are empty and
# maxpanel uses its own fallback colours.
#
#   theme(name)            a theme colour, rrggbbaa, or None
#   class_default(cls, a)  the default of a class's colour attribute: a theme name or an rrggbbaa value, or None
import json
import os
import re
import threading

CACHE = os.path.expanduser("~/Library/Caches/LiveRemote/maxtheme.json")
VERSION = 1
CLASSES = {
    "m4l-ref": ["live.dial", "live.text", "live.numbox", "live.line", "live.comment", "live.toggle", "live.menu",
                "live.slider", "live.tab", "live.button", "live.gain~", "live.meter~", "live.scope~", "live.step",
                "live.grid", "live.drop", "live.arrows"],
    "max-ref": ["panel", "comment", "fpic", "ubutton", "button", "dial", "umenu", "textbutton", "message", "slider",
                "toggle", "pictslider", "number", "flonum", "tab", "led", "pictctrl", "bpatcher", "jsui", "kslider",
                "multislider", "matrixctrl", "rslider", "textedit"],
}

_lock = threading.Lock()
_tables = None   # (theme, classes) once loaded


def _hexc(rgba):
    v = [max(0, min(255, int(round(float(x) * 255)))) for x in (list(rgba) + [1.0] * 4)[:4]]
    return "%02x%02x%02x%02x" % tuple(v)


def live_contents():
    """the running Live.app's Contents folder (found through Live's own Push2 script), or None"""
    try:
        import Push2
        d = os.path.abspath(os.path.join(os.path.dirname(Push2.__file__), "..", "..", ".."))
    except Exception:  # noqa: BLE001
        return None
    return d if os.path.isdir(os.path.join(d, "App-Resources")) else None


def c74_dir(contents):
    return os.path.join(contents, "App-Resources", "Max", "Max.app", "Contents", "Resources", "C74")


def build(c74):
    """(theme, classes) from a Max C74 folder"""
    import xml.etree.ElementTree as ET
    with open(os.path.join(c74, "interfaces", "themes", "live-dark.maxtheme")) as f:
        t = json.load(f)
    theme = {c["id"]: _hexc(c["oncolor"]) for c in t.get("colors", []) if "id" in c and "oncolor" in c}
    for k, v in t.get("styledefaults", {}).items():
        if isinstance(v, list) and len(v) in (3, 4):
            theme.setdefault(k, _hexc(v))
    classes = {}
    for folder, names in CLASSES.items():
        for cls in names:
            path = os.path.join(c74, "docs", "refpages", folder, cls + ".maxref.xml")
            if not os.path.exists(path):
                continue
            with open(path, encoding="utf-8", errors="replace") as f:
                text = re.sub(r"&(?!amp;|lt;|gt;|quot;|apos;|#)", "&amp;", f.read())
            try:
                root = ET.fromstring(text)
            except ET.ParseError:
                continue
            attrs = {}
            for a in root.iter("attribute"):
                name = a.get("name")
                if a.get("size") != "4" or not name or name in attrs:
                    continue
                meta = {m.get("name"): m.get("value") for m in a.iter("attribute") if m is not a}
                dyn, static = meta.get("dynamiccolor_default"), meta.get("defaultname")
                if dyn and dyn in theme:
                    attrs[name] = dyn
                elif static and len(static.split()) == 4:
                    try:
                        attrs[name] = _hexc([float(x) for x in static.split()])
                    except ValueError:
                        pass
            classes[cls] = attrs
    return theme, classes


def _load():
    contents = live_contents()
    if contents is None:
        return {}, {}
    c74 = c74_dir(contents)
    try:
        st = os.stat(os.path.join(c74, "interfaces", "themes", "live-dark.maxtheme"))
    except OSError:
        return {}, {}
    key = "%d %s %d %d" % (VERSION, c74, st.st_size, int(st.st_mtime))
    try:
        with open(CACHE) as f:
            c = json.load(f)
        if c.get("key") == key:
            return c["theme"], c["classes"]
    except (OSError, ValueError, KeyError):
        pass
    try:
        theme, classes = build(c74)
    except (OSError, ValueError, KeyError):
        return {}, {}
    try:
        os.makedirs(os.path.dirname(CACHE), exist_ok=True)
        tmp = CACHE + ".tmp"
        with open(tmp, "w") as f:
            json.dump({"key": key, "theme": theme, "classes": classes}, f)
        os.replace(tmp, CACHE)
    except OSError:
        pass
    return theme, classes


def tables():
    global _tables
    with _lock:
        if _tables is None:
            _tables = _load()
        return _tables


def set_tables(theme, classes):
    """replace the tables (tests)"""
    global _tables
    with _lock:
        _tables = (dict(theme), dict(classes))


def theme(name):
    return tables()[0].get(name)


def class_default(cls, attr):
    return tables()[1].get(cls, {}).get(attr)
