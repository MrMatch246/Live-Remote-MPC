# push3defs: Push 3's own device bank definitions, taken from the installed Live at run time, for the headless Push2
# device page.
#
# Live's Push2 script (which devpage runs headless) carries Push 2's device banks; Push 3 has its own: banks for Live
# 12's newer devices (Auto Filter, Auto Pan, Auto Shift, Erosion, Tuner, ...), different banks for some others, and
# display names for parameters. They ship with Live itself, compiled for the same Python
# (Contents/Helpers/Push3.app/.../python/Push2/custom_bank_definitions.pyc), so they always match the installed Live.
# That module is loaded here from the user's Live.app (nothing of it is copied) with its two helper imports pointed at
# Live's own equivalents: its slots become Live's own ParameterSlotDescription objects, which the Push2 engine
# evaluates like its own. If it cannot be loaded (a future Live), Push 2's banks stay and the log says so.

import importlib.machinery
import importlib.util
import os
import sys
import types

PKG = "LiveRemote_push3"
NAME_REMAPPING_KEY = "NameRemappingTable"


def push3_dir():
    """Push 3's Python (Push2 package) inside the running Live.app, or None"""
    try:
        import Push2
        contents = os.path.abspath(os.path.join(os.path.dirname(Push2.__file__), "..", "..", ".."))   # .../Contents
    except Exception:  # noqa: BLE001
        return None
    d = os.path.join(contents, "Helpers", "Push3.app", "Contents", "Resources", "python", "Push2")
    return d if os.path.isfile(os.path.join(d, "custom_bank_definitions.pyc")) else None


def _load(d):
    if PKG + ".custom_bank_definitions" in sys.modules:
        return sys.modules[PKG + ".custom_bank_definitions"]
    import ableton.v2.control_surface.parameter_slot_description as slots
    pkg = types.ModuleType(PKG)
    pkg.__path__ = []   # nothing is imported from Push 3's folder except the one module loaded below
    sys.modules[PKG] = pkg
    bu = types.ModuleType(PKG + ".banking_util")   # Push 3's key names (its banking_util), with Push 2's values
    bu.MAIN_KEY, bu.PARAMETERS_KEY, bu.OPTIONS_KEY = "Main", "Parameters", "Options"
    bu.NAME_REMAPPING_KEY, bu.PARAMETER_SPANS, bu.VIEW_DESCRIPTION_KEY = NAME_REMAPPING_KEY, "ParametersSpan", "view_description"
    sys.modules[bu.__name__] = bu
    sys.modules[PKG + ".parameter_slot_description"] = slots
    name = PKG + ".custom_bank_definitions"
    loader = importlib.machinery.SourcelessFileLoader(name, os.path.join(d, "custom_bank_definitions.pyc"))
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    mod.__package__ = PKG
    sys.modules[name] = mod
    try:
        loader.exec_module(mod)
    except Exception:
        del sys.modules[name]
        raise
    return mod


def install(log):
    """Push 3's banks into the Push2 engine's table (in place: the engine holds the dict). Devices Push 3 does not
    define keep Push 2's banks. Returns {class: {bank name: name remapping}} for the page's parameter names."""
    try:
        import Push2.custom_bank_definitions as p2
    except Exception as e:  # noqa: BLE001
        log("Push 3 banks: Push2 script not found (%r)" % (e,))
        return {}
    d = push3_dir()
    if d is None:
        log("Push 3 banks: Push3.app not found in Live.app, Push 2's banks stay")
        return {}
    try:
        p3 = _load(d)
    except Exception as e:  # noqa: BLE001
        log("Push 3 banks: could not load Push 3's definitions (%r), Push 2's banks stay" % (e,))
        return {}
    if not getattr(p2, "_lr_push3", False):
        p2.BANK_DEFINITIONS.update(p3.BANK_DEFINITIONS)
        p2._lr_push3 = True
        log("Push 3 banks installed (%d devices)" % len(p3.BANK_DEFINITIONS))
    remap = {}
    for cls, banks in p3.BANK_DEFINITIONS.items():
        for bank, desc in banks.items():
            t = desc.get(NAME_REMAPPING_KEY) if hasattr(desc, "get") else None
            if t:
                remap.setdefault(cls, {})[bank] = dict(t)
    return remap
