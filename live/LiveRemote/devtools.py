# devtools: what only development uses. A release never ships this file: install/build.sh leaves it out of the
# payload (lrsetup then removes a copy left from a development install), so the script runs without it. Development
# installs carry it: install/build.sh --dev.
#
#   probe     runs ~/.config/live-remote/probe.py inside Live once (then renamed to probe.done) and writes what it
#             prints to probe.out: a way to explore Live's API and the test tools' way into Live. Arbitrary code in
#             Live: never in a release.
#   describe  the MPC command "describe": the attribute names (and simple values) of the script interface, the selected
#             device and the browser -> ~/.config/live-remote/describe.txt, to see what a view could be built from.
import io
import os
import traceback

import Live

CONFIG = os.path.expanduser("~/.config/live-remote")


def probe(script):
    path = os.path.join(CONFIG, "probe.py")
    if not os.path.exists(path):
        return
    out = io.StringIO()
    try:
        code = open(path).read()
        os.replace(path, path[:-3] + ".done")
        exec(compile(code, path, "exec"), {"self": script, "song": script._song, "Live": Live, "c": script._c,
                                           "print": lambda *a: out.write(" ".join(str(x) for x in a) + "\n")})
    except Exception:  # noqa: BLE001
        out.write(traceback.format_exc())
    with open(os.path.join(CONFIG, "probe.out"), "w") as f:
        f.write(out.getvalue())


def describe(script):
    s = script._song
    c = script._c
    dev = s.view.selected_track.view.selected_device
    targets = [("c_instance", c), ("real_time_mapper", getattr(c, "real_time_mapper", None)),
               ("note_repeat", getattr(c, "note_repeat", None)), ("playhead", getattr(c, "playhead", None)),
               ("device", dev), ("device.view", getattr(dev, "view", None)),
               ("parameter", dev.parameters[1] if dev and len(dev.parameters) > 1 else None),
               ("track", s.view.selected_track), ("browser", Live.Application.get_application().browser)]
    out = []
    for name, obj in targets:
        out.append("== %s: %s" % (name, type(obj).__name__))
        if obj is None:
            continue
        for a in dir(obj):
            if a.startswith("__"):
                continue
            val = ""
            try:
                v = getattr(obj, a)
                if isinstance(v, (int, float, str, bool)):
                    val = " = %r" % (v,)
                elif not callable(v):
                    val = " : %s" % type(v).__name__
            except Exception as e:  # noqa: BLE001
                val = " ! %s" % type(e).__name__
            out.append("  %s%s" % (a, val))
    with open(os.path.join(CONFIG, "describe.txt"), "w") as f:
        f.write("\n".join(out) + "\n")
