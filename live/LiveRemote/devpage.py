# devpage: the device page for Live Remote, taken from Ableton's own Push2 script run headless.
#
# Live gives its device-page logic (banks and bank names, the 8 parameters of a bank with their display names, value
# strings, value items and icons, device options, the device list with racks) and its real-time visualisation
# channels only to the stock "Push2" control surface. With that surface enabled in Live's settings (Live loads it only
# with both ports: Input and Output "Live Remote Devices", the helper's own pair, which never sends anything back), this module brings it up without hardware (its identity reply is answered here, it is cut off from MIDI: _isolate),
# reads its view model and turns it into state lines for the MPC. The device banks are Push 3's (push3defs: Push 3's
# definitions loaded from the installed Live at run time); the page's extra parameters, option buttons and graphic
# placement come from devicedefs.py (devicekit.py). Parameters are set through the same objects Push
# uses, so wrapped parameters (Wavetable's oscillator choice, ...) work like on Push.
#
# The page shows the MPC's device, not Live's. Push2's device component takes its device from its
# device provider, which follows Live's selected track and appointed device; Push's own "lock to device" holds the
# provider on one device whatever Live selects, so the script keeps it locked on the MPC's device (re-locked when the
# MPC chooses another: the lock is set directly, never through unlock, which would appoint Live's device). Push2's
# device list (its navigation component) follows Live's selected track only, so the list is built here from the MPC's
# track the same way (Push2's flattening: racks open in place, the selected drum pad, a rack's second macro bank). The
# MPC's device per track is remembered (the first visit takes the track's own selected device). Nothing here writes
# Live's selection or appointed device; choosing a drum pad sets the rack's selected pad (the rack's own view state,
# as Push does).
#
# Lines (tab separated, sent only when changed):
#   XD <id> <class> <name> <active>                    the device on the page
#   XB <bank index> <bank count> <name\x1fname...>      Ableton's banks of that device
#   XP <i> <name> <min> <max> <value> <display> <unit> <flags> <items> <images> <small images> <track>:<pid>
#        (the last: the parameter as automation.py's lists name it, "-" unknown)
#        8 lines; flags: 1 enabled, 2 automated, 4 automation overridden, 8 active, 16 a list; lists joined by \x1f
#   XO <i> <choices> <active index> <active>           7 option buttons (empty line text for none)
#   XL <k> <id> <name> <nesting> <active> <class> <icon> <chain colour> <rack colour>  device list; XLS <id> selected
#   XA <i> <value> <display>                            every parameter of the device (for the visualisations);
#   XAN <i> <name>                                      their names, once per device
#   XE <key=value> ...                                  device properties that are not parameters (EQ selected band ...)
#   XPI <k> x 8                                         the device parameter index of each column (-1 none)
#   XM, XMB                                             a Max for Live device's own panel (maxpanel.py); a Max
#                                                       device without banks of its own gets XB / XP in the
#                                                       order of its panel instead (_max_banks)
#   XV <channel id> <shrink>                            Live's visualisation channel ("" none); shrink: 8 x 0/1,
#                                                       1 = that column shows a small value (the graphic is there)
#   XPAL <rrggbb> ...                                   Live's 70 track / chain colours (Push's screen palette)
#   XW <view> <file id> <block> <frames> <rate> <warping> <mode> <multi> <loop on> <gain> <length> <start> <end>
#      <start marker> <end marker> <active start> <active end> <loop start> <loop end> <loop fade> <fade in>
#      <fade out> <visible start> <visible end> <visible start (samples)> <visible end (samples)> <show focus>
#      <focus name> <focus position> <selected slice> <slices> <warp markers>
#                                                       Simpler's waveform view, from Push2's simplerDeviceView: what
#                                                       Push's Waveform widget draws (positions in samples, or beats
#                                                       when warping); "XW" alone: none. The peaks come from lrhelper
#                                                       (file id: signed min / max bytes per block of frames)
#   XWS <first> <time> ...                              its slices, XWM <first> <beat:seconds> ... its warp markers
#                                                       (100 per line)
# Commands (from the MPC):
#   xp <i> <normalized 0..1>, xpd <i> <steps>, xpt <i> <1|0> (touch: automation gesture), xb <bank>, xo <i> [choice],
#   (<i>: a column of the page, or @<k> the device's parameter k: a Max device's panel, maxpanel.py)
#   xd <device id>, xon (the page's device on / off),
#   xmv <steps> (move the page's device in its chain)
# XR <device id> <state> <plugin> <preset> <message>: the device's own presets (presets.py), read again on a new device
# and once a second
import json
import time

try:
    import Live
except ImportError:   # outside Live: the same lines can be built from captured models
    Live = None

IDENTITY_REPLY = (0xF0, 0x7E, 0x01, 0x06, 0x02, 0x00, 0x21, 0x1D, 0x67, 0x32, 0x02, 0x00, 1, 0, 71, 0, 1, 0, 0, 0, 0,
                  1, 0xF7)   # Push 2, firmware 1.0.71: what the script expects before it initialises
SEP = "\x1f"


def _clean(s):
    return ("%s" % (s,)).replace("\t", " ").replace("\n", " ").replace(SEP, " ")


def push2_compat():
    """Ableton's Push2 script in Live 12.4 builds Drift's "Voice Count" choice (voice_count_list / voice_count_index)
    but never its "Voice Mode", which it then listens to (self.voice_mode): the Drift page fails to build, and with it
    Push2's whole model. Create Voice Mode the way it creates Voice Count, over voice_mode_list / voice_mode_index,
    right after it. Only where the decorator lacks it and the device has those properties."""
    try:
        import Push2.drift as m
    except Exception:  # noqa: BLE001
        return
    cls = m.DriftDeviceDecorator
    if getattr(cls, "_lr_compat", False):
        return
    orig = cls._add_non_automatable_enum_parameter

    def add_enum(self, name=None, list=None, index=None):  # noqa: A002 - Push2's keyword names
        r = orig(self, name=name, list=list, index=index)
        if list == "voice_count_list" and "voice_mode" not in self.__dict__ and hasattr(self.proxied_object, "voice_mode_list"):
            self.voice_mode = orig(self, name="Voice Mode", list="voice_mode_list", index="voice_mode_index")
        return r
    cls._add_non_automatable_enum_parameter = add_enum
    cls._lr_compat = True
    max_bank_compat()


def max_bank_ok(dev):
    """a Max device's own banks (get_bank_parameters) point at its parameters. Live 12.4's stock Max devices (LFO,
    Envelope Follower, Shaper, ...) number their bank slots in Max's full parameter list, hidden parameters included,
    so some slots point past dev.parameters (LFO: 15 parameters, Main bank [1, 33, 2, 30, 31, 13, -1, 14]); those banks
    cannot be read"""
    try:
        n = len(dev.parameters)
        return all(i < n for b in range(dev.get_bank_count()) for i in dev.get_bank_parameters(b))
    except Exception:  # noqa: BLE001
        return False


def max_bank_compat():
    """Push2's bank of a Max device indexes dev.parameters with the device's bank slots and raises IndexError for a
    slot past the end (max_bank_ok): the device's page then fails to build and stays empty. Such a slot becomes an
    empty one; the page shows those devices in the generic layout instead (DevicePage._max_banks)."""
    try:
        import ableton.v2.control_surface.device_parameter_bank as m
    except Exception:  # noqa: BLE001
        return
    cls = getattr(m, "MaxDeviceParameterBank", None)
    if cls is None or getattr(cls, "_lr_compat", False):
        return
    orig = cls._collect_parameters

    def collect(self):
        try:
            return orig(self)
        except IndexError:
            ps = list(self._device.parameters)
            k = self.index - int(self._banking_info.has_main_bank(self._device))
            return [(ps[i] if 0 <= i < len(ps) else None, None) for i in self.device.get_bank_parameters(k)]
    cls._collect_parameters = collect
    cls._lr_compat = True


def _track_of(dev):
    """the track a device (or drum pad, rack bank 2) sits on, through racks and chains"""
    o = getattr(dev, "rack_device", None) or dev
    try:
        for _ in range(64):
            o = o.canonical_parent
            if o is None:
                return None
            if Live is not None and isinstance(o, Live.Track.Track):
                return o
    except Exception:  # noqa: BLE001
        return None
    return None


def _valid(o):
    return o is not None and not o == None   # noqa: E711 - a deleted Live object equals None


class _NoTask(object):
    def kill(self):
        pass

    def restart(self):
        pass


def _mute_auto_arm(aa):
    """Push2's auto-arm component, even disabled, rewrites every track's implicit arm (selected track and can_auto_arm,
    i.e. all off) whenever Live's selected track, an arm, an input or the control surfaces change: a click on a track
    in Live's window takes the pads' arm away. Its update task and method become no-ops, so the
    implicit arm is the pads module's alone (pads.py)."""
    try:
        aa._update_implicit_arm_task.kill()
    except Exception:  # noqa: BLE001
        pass
    aa._update_implicit_arm_task = _NoTask()
    aa._update_implicit_arm = lambda *a, **k: None


class ModelCache(object):
    """Push2's view model as JSON, kept current from the model's own change notifications instead of serialising it
    on every read. Every change Push2 makes to its model reaches the model's Sender (attribute_changed(path, value),
    structural_change(path): the diffs Push2's display process gets); they are recorded here, and a read serialises
    again only the objects they name (an attribute: the object that holds it, e.g. one parameter of the page) and
    patches them into the JSON kept. A structural change, a path that does not fit the JSON or a view never read
    serialises that whole view. A slow verification serialises one view in full now and then and corrects (and logs) a
    difference. Without a Sender to listen to (another Push2 version), every read serialises the views."""
    VERIFY_EVERY = 1.0   # seconds between full serialisations of one view (the safety rotation)
    UNREPORTED = ("deviceVisualisation",)   # views Push2 changes without notifying (its channel and shrink
                                             # columns on another device): small, serialised on every read

    def __init__(self, log):
        self._log = log
        self._model = None
        self._sender = None
        self._json = {}       # view key -> its JSON
        self._dirty = {}      # view key -> set of paths below it (tuples) to serialise again; None: the whole view
        self._verify_k, self._verify_at = 0, 0.0
        self.missed = 0

    def detach(self):
        s = self._sender
        if s is not None:
            for nm in ("attribute_changed", "structural_change"):
                s.__dict__.pop(nm, None)
        self._sender, self._model, self._json, self._dirty = None, None, {}, {}

    def _attach(self, model):
        self.detach()
        self._model = model
        s = getattr(model, "_sender", None)
        if s is None or not hasattr(s, "attribute_changed") or not hasattr(s, "structural_change"):
            return
        ac, sc = s.attribute_changed, s.structural_change   # the class's own (bound): still called

        def attribute_changed(path, value):
            self._mark(path, True)
            return ac(path, value)

        def structural_change(path):
            self._mark(path, False)
            return sc(path)
        s.attribute_changed, s.structural_change = attribute_changed, structural_change
        self._sender = s

    def _mark(self, path, attribute):
        try:
            path = tuple(path)
        except TypeError:
            return
        if not path:
            self._dirty.clear()
            self._json.clear()   # the whole model
            return
        key, below = path[0], (path[1:-1] if attribute else path[1:])   # an attribute: the object holding it
        d = self._dirty.get(key, set())
        if d is None or not below:
            self._dirty[key] = None
        else:
            d.add(below)
            self._dirty[key] = d

    @staticmethod
    def _node(obj, path):
        for k in path:
            if isinstance(k, int):   # an element of a list model (Push2's NotifyingList keeps them in .data)
                d = getattr(obj, "data", None)
                obj = d[k] if isinstance(d, list) else obj[k]
            else:
                obj = getattr(obj, k)
        return obj

    def _patch(self, key, below):
        """serialise the model object at key / below and put it into the JSON kept; False: it does not fit"""
        j = self._json.get(key)
        if j is None:
            return False
        try:
            fresh = self._node(getattr(self._model, key), below).to_json()
        except Exception:  # noqa: BLE001 - not a model object there (a plain value): the view
            return False
        try:
            parent = j
            for k in below[:-1]:
                parent = parent[k]
            if isinstance(below[-1], int) and not (isinstance(parent, list) and 0 <= below[-1] < len(parent)):
                return False
            if not isinstance(below[-1], int) and not isinstance(parent, dict):
                return False
            parent[below[-1]] = fresh
            return True
        except (KeyError, IndexError, TypeError):
            return False

    def _full(self, key):
        try:
            return self._model.to_json((key,)).get(key)
        except TypeError:   # a model without root keys
            return self._model.to_json().get(key)

    def read(self, model, keys, now):
        """{view key: JSON} for these views, current"""
        if model is not self._model:
            self._attach(model)
        if self._sender is None:   # nothing to listen to: every read in full
            return {k: self._full(k) for k in keys}
        for k in keys:
            d = self._dirty.pop(k, set())
            if d is None or k not in self._json or k in self.UNREPORTED:
                self._json[k] = self._full(k)
                continue
            for below in sorted(d, key=len):   # outer objects first: an inner one inside them is then current
                if not self._patch(k, below):
                    self._json[k] = self._full(k)
                    break
        if now - self._verify_at >= self.VERIFY_EVERY and keys:   # the safety rotation
            self._verify_at = now
            k = keys[self._verify_k % len(keys)]
            self._verify_k += 1
            full = self._full(k)
            if full != self._json.get(k):
                self.missed += 1
                if self.missed <= 20:
                    self._log("device page: Push2's model changed without a notification (%s)" % k)
                self._json[k] = full
        return dict((k, self._json.get(k)) for k in keys)


class ParamCache(object):
    """Every parameter of the page's device as (name, value, display) for the XA lines, read again only where Live
    reports a change: each parameter carries value and name listeners; a parameter without them (a wrapper of Push2's
    decorator) is read on every call. The display (str_for_value) is asked for again when the value or name changed,
    and a rotation asks a few parameters in full on every call (a display that follows another parameter, a listener
    Live did not fire). The device's parameter list is compared object by object on every call."""
    ROTATE = 8

    def __init__(self, log):
        self._log = log
        self._dev, self._ps, self._e, self._keys = None, [], [], []   # entries: [name, value, shown, dirty, heard, watched]
        self._k = 0
        self.missed = 0
        self._list_dirty, self._list_dev, self._calls = True, None, 0

    @staticmethod
    def _unwatch(p, e):
        for nm, cb in e[5]:
            try:
                getattr(p, "remove_%s_listener" % nm)(cb)
            except Exception:  # noqa: BLE001 - gone
                pass

    def _list_changed(self):
        self._list_dirty = True

    def detach(self):
        for p, e in zip(self._ps, self._e):
            self._unwatch(p, e)
        if self._list_dev is not None:
            try:
                self._list_dev.remove_parameters_listener(self._list_changed)
            except Exception:  # noqa: BLE001
                pass
        self._dev, self._ps, self._e, self._keys, self._list_dev, self._list_dirty = None, [], [], [], None, True

    def _entry(self, p):
        e = [None, None, "", True, False, []]

        def changed():
            e[3] = True
        heard = True
        for nm in ("value", "name"):
            try:
                getattr(p, "add_%s_listener" % nm)(changed)
                e[5].append((nm, changed))
            except Exception:  # noqa: BLE001 - not listenable
                heard = False
        e[4] = heard
        return e

    @staticmethod
    def _read(p, e):
        name, value = p.name, p.value
        if e[3] or name != e[0] or value != e[1] or not e[4]:
            try:
                shown = p.str_for_value(value)
            except Exception:  # noqa: BLE001 - wrapped parameters have no str_for_value
                shown = ""
            e[0], e[1], e[2] = name, value, shown
        e[3] = False

    def params(self, dev):
        """[(name, value, shown)] of every parameter of dev (None: [])"""
        if dev is None:
            self.detach()
            return []
        key = (id(dev), getattr(dev, "_live_ptr", None))
        if key != self._dev:   # another device (or another decorator of it)
            self.detach()
            self._dev = key
            live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
            try:   # Live reports its parameter list changing; the decorator's list is compared every few calls anyway
                live.add_parameters_listener(self._list_changed)
                self._list_dev = live
            except Exception:  # noqa: BLE001
                self._list_dev = None
        self._calls += 1
        if self._list_dirty or self._list_dev is None or self._calls % 16 == 0:
            self._list_dirty = False
            self._refresh(dev)
        ps = self._ps
        n = len(ps)
        for p, e in zip(ps, self._e):
            if e[3] or not e[4] or e[0] is None:
                self._read(p, e)
        for k in range(min(self.ROTATE, n)):   # the safety rotation: a few read in full
            i = (self._k + k) % n
            p, e = ps[i], self._e[i]
            was = (e[0], e[1], e[2])
            e[3] = True
            self._read(p, e)
            if (e[0], e[1]) == was[:2] and e[2] != was[2]:   # a display that follows something else
                self.missed += 1
                if self.missed <= 20:
                    self._log("device page: a parameter's display changed with its value unchanged (%s)" % e[0])
        self._k = (self._k + min(self.ROTATE, n)) % max(1, n)
        return [(e[0], e[1], e[2]) for e in self._e]

    def xa_lines(self):
        """the XA lines of the parameters as last read, each formatted again only when its value or display changed"""
        out = self._xa if len(getattr(self, "_xa", ())) == len(self._e) else [None] * len(self._e)
        keys = self._xak if len(getattr(self, "_xak", ())) == len(self._e) else [None] * len(self._e)
        for i, e in enumerate(self._e):
            k = (e[1], e[2])
            if keys[i] != k or out[i] is None:
                keys[i], out[i] = k, "XA\t%d\t%.6g\t%s" % (i, e[1], _clean(e[2]))
        self._xa, self._xak = out, keys
        return list(out)

    def _refresh(self, dev):
        """the device's parameter list (fresh wrapper objects on every access: compared by Live's pointer)"""
        ps = list(dev.parameters)
        keys = [getattr(p, "_live_ptr", None) or id(p) for p in ps]
        if keys != self._keys:   # the list changed
            old = dict((k, (p, e)) for k, p, e in zip(self._keys, self._ps, self._e))
            new_e = []
            for k, p in zip(keys, ps):
                pe = old.pop(k, None)
                new_e.append(pe[1] if pe is not None else self._entry(p))
            for p, e in old.values():   # parameters no longer there
                self._unwatch(p, e)
            self._e, self._keys = new_e, keys
        self._ps = ps


class DevicePage(object):
    def __init__(self, log, request_wave=None, track=None):
        self._log = log
        self._track_fn = track   # () -> the MPC's selected track
        self._chosen = {}        # track ptr -> (track, item): the MPC's device (or drum pad, rack bank 2) on it
        self._bank2 = {}         # rack ptr -> Push2's RackBank2Device for it
        self._locked = None      # what the provider is locked on
        self._offset = (None, 0)   # (track ptr, first item) of the device list's window
        self.follow = False      # Follow Live (the MPC's setting): the track's own selected device is the page's
        self._push = None
        self._sent = {}
        self._names_device = None
        self._request_wave = request_wave   # (file id, path, block): lrhelper computes the peaks for the MPC
        self._remap = {}   # Push 3's parameter display names: {class: {bank name: {name: shown name}}}
        self.starts = 0    # headless Push2 starts: its auto-arm, switched off, clears every implicit arm (pads.py)
        self._models = ModelCache(log)   # Push2's view model, serialised where it changed (_model_json)
        self._params = ParamCache(log)   # every parameter of the page's device (XA), read where it changed

    # ---- the headless Push2 script ----
    def push(self):
        if self._push is not None and getattr(self._push, "_initialized", False):
            return self._push
        app = Live.Application.get_application()
        push = next((cs for cs in app.control_surfaces if cs is not None and type(cs).__name__ == "Push2"), None)
        if push is None:
            return None
        if not push._initialized:
            try:
                import MidiRemoteScript
                push2_compat()
                from . import devicekit, push3defs
                self._remap = push3defs.install(self._log)
                devicekit.install(self._log)
                self._isolate(push)
                push.on_identified(IDENTITY_REPLY)
                push.on_process_state_changed(MidiRemoteScript.Push2ProcessState.connected)
                try:   # Push's own auto-arm (built by the start above) would fight the pads module over the arm
                    push._auto_arm.set_enabled(False)
                    _mute_auto_arm(push._auto_arm)
                except Exception as e:  # noqa: BLE001
                    self._log("Push2 auto-arm: %r" % (e,))
                self.starts += 1
                try:   # Push2 switches its parameters to a drum pad's when Live's own selection is on one: not ours
                    push._Push2__on_drum_pad_selection_changed.subject = None
                    push._device_or_pad_parameter_chooser.selected_mode = "device"
                except Exception as e:  # noqa: BLE001
                    self._log("Push2 pad selection: %r" % (e,))
                try:   # its session ring would draw Push's 8 x 8 box in Live's Session view: the ring stays (Push's
                    # track list follows it), its box goes; Live Remote draws the MPC's own window (__init__ _session_box)
                    ring = push._session_ring._session_ring
                    ring.hide_highlight()
                    ring.callback = lambda *a: None
                except Exception as e:  # noqa: BLE001
                    self._log("Push2 session box: %r" % (e,))
                self._log("Push2 script running headless for the device page (MIDI isolated)")
            except Exception as e:  # noqa: BLE001
                self._log("Push2 headless start failed: %r" % (e,))
                return None
        self._push = push
        return push

    def _isolate(self, push):
        """Cut the headless script off from MIDI entirely, whatever ports its slot has.

        It has no hardware, so every message it would send or receive is foreign. Its output must not reach a port
        (on a looping port such as an IAC bus its LED feedback would come back as encoder turns), and its
        input must not reach its controls. Muting the Python send path is not enough: mapped encoders are applied by
        Live itself through the MIDI map (with feedback), so the script installs no MIDI map at all."""
        dropped = [0]

        def drop_in(*a, **k):
            dropped[0] += 1
            if dropped[0] in (1, 1000):
                self._log("Push2 headless: dropped MIDI input (%d messages; harmless, it has no MIDI map)" % dropped[0])
        push.build_midi_map = lambda midi_map_handle: None
        push.receive_midi = drop_in
        push.receive_midi_chunk = drop_in
        push._do_send_midi = lambda *a, **k: True
        push._send_midi = lambda *a, **k: True
        push.request_rebuild_midi_map()   # Live replaces any map it already has with the empty one


    # ---- the MPC's device ----
    def track(self):
        return self._track_fn() if self._track_fn is not None else None

    def _bank2_of(self, rack):
        from Push2.device_navigation import RackBank2Device
        key = rack._live_ptr
        b = self._bank2.get(key)
        if b is None or not b.rack_device == rack:
            b = self._bank2[key] = RackBank2Device(rack_device=rack)
        return b

    def items(self, track):
        """[(item, nesting level)]: the track's devices flattened as Push2's device list does it"""
        from Push2.device_navigation import is_rack_with_bank_2
        from ableton.v2.control_surface.components import nested_device_parent
        out = []

        def walk(parent, level):
            for d in list(parent.devices) if _valid(parent) else []:
                out.append((d, level))
                if is_rack_with_bank_2(d):
                    out.append((self._bank2_of(d), level + 1))
                if d.can_have_drum_pads and _valid(d.view.selected_drum_pad):
                    out.append((d.view.selected_drum_pad, level + 1))
                walk(nested_device_parent(d), level + 1)
        if _valid(track):
            walk(track, 0)
        return out

    def chosen(self, track=None):
        """the item the MPC shows on its track: its own choice there while it exists, else the track's own selected
        device (a first visit), else its first device"""
        t = self.track() if track is None else track
        if not _valid(t):
            return None, []
        items = self.items(t)
        if self.follow:   # one selection with Live's window: the device selected there
            try:
                sel = t.view.selected_device
                live = next((i for i, _ in items if _valid(sel) and i == sel), None)
                if live is not None:
                    c = self._chosen.get(t._live_ptr)
                    if c is None or not (c[1] == live) and not isinstance(c[1], Live.DrumPad.DrumPad) and \
                            not hasattr(c[1], "rack_device"):
                        self._chosen[t._live_ptr] = (t, live)
            except Exception:  # noqa: BLE001
                pass
        c = self._chosen.get(t._live_ptr)
        if c is not None and c[0] == t and _valid(c[1]) and any(i == c[1] for i, _ in items):
            return c[1], items
        first = None
        try:
            sel = t.view.selected_device
            first = next((i for i, _ in items if _valid(sel) and i == sel), None)
        except Exception:  # noqa: BLE001
            pass
        if first is None and items:
            first = items[0][0]
        if first is not None:
            self._chosen[t._live_ptr] = (t, first)
        return first, items

    def device_of(self, track):
        """the device the MPC's page shows on this track (a drum pad: its first device; a rack's bank 2: the rack)"""
        item, _ = self.chosen(track)
        return self._device_for(item)

    @staticmethod
    def _device_for(item):
        if item is None:
            return None
        if Live is not None and isinstance(item, Live.DrumPad.DrumPad):
            chains = list(item.chains)
            return chains[0].devices[0] if chains and len(chains[0].devices) else None
        return item

    def choose(self, item):
        """the MPC chose this item (xd): remembered for its track; a drum pad becomes its rack's selected pad"""
        t = _track_of(item)
        if t is None:
            return
        if Live is not None and isinstance(item, Live.DrumPad.DrumPad):
            try:
                item.canonical_parent.view.selected_drum_pad = item
            except Exception:  # noqa: BLE001
                pass
        self._chosen[t._live_ptr] = (t, item)

    def _follow(self, push, chosen=None):
        """keep Push2's device provider locked on the MPC's device (Live's selection cannot move it)"""
        item, _items = chosen if chosen is not None else self.chosen()
        if item is None:
            target = None
        else:
            from ableton.v2.control_surface import device_to_appoint
            target = self._device_for(item)
            if target is not None and not isinstance(item, Live.DrumPad.DrumPad):
                target = device_to_appoint(item) if not hasattr(item, "rack_device") else item
        prov = push.device_provider
        if prov.is_locked_to_device and self._locked is not None and _valid(prov.device) and \
                target is not None and prov.device == target:
            return
        if target is None and self._locked is None and prov.is_locked_to_device:
            return
        prov._locked_to_device = False   # straight to the device: unlock_from_device would appoint Live's
        prov.device = target
        prov._locked_to_device = True
        self._locked = target
        try:   # a drum pad shows its device without the visualisation (as Push does for a selected pad)
            pad = item is not None and isinstance(item, Live.DrumPad.DrumPad)
            push._device_component.set_drum_pad_selected(pad)
            push._device_or_pad_parameter_chooser.selected_mode = "device"
        except Exception:  # noqa: BLE001
            pass

    def list_lines(self, item, items):
        """XL / XLS: the device list of the MPC's track, Push's window of 8 around the MPC's item"""
        from Push2.device_util import find_chain_or_track, find_rack
        n, vis = len(items), 8
        t = self.track()
        key = t._live_ptr if _valid(t) else None
        off = self._offset[1] if self._offset[0] == key else 0
        sel = next((k for k, (i, _) in enumerate(items) if item is not None and i == item), 0)
        for _ in range(3):
            off = max(0, min(off, n - vis))
            first_ok = off + (1 if off > 0 else 0)
            last_ok = off + vis - 1 - (1 if n - off > vis else 0)
            if sel < first_ok:
                off = sel - 1
            elif sel > last_ok:
                off = sel - vis + 2
        off = max(0, min(off, n - vis))
        self._offset = (key, off)

        def colour(o):
            try:
                c = o.color_index if _valid(o) else None
                return -1 if c is None else int(c)
            except Exception:  # noqa: BLE001
                return -1
        out = []
        window = items[off:off + vis]
        for k, (it, level) in enumerate(window):
            if k == 0 and off > 0 or k == len(window) - 1 and n - off > vis:
                out.append("XL\t%d\t\t\t-1\t1\t\t%s\t-1\t-1" % (k, "page_left.svg" if k == 0 and off > 0 else "page_right.svg"))
                continue
            pad = Live is not None and isinstance(it, Live.DrumPad.DrumPad)
            try:
                active = (not it.mute and it.canonical_parent.is_active) if pad else bool(it.is_active)
            except Exception:  # noqa: BLE001
                active = True
            chain = find_chain_or_track(it)
            out.append("XL\t%d\t%s\t%s\t%d\t%d\t%s\t\t%d\t%d" % (
                k, it._live_ptr, _clean(it.name), level, int(active), "DrumPad" if pad else getattr(it, "class_name", ""),
                colour(chain), colour(find_chain_or_track(find_rack(it)))))
        out.append("XLS\t%s" % (item._live_ptr if item is not None else ""))
        return out

    def component(self):
        push = self.push()
        if push is None:
            return None
        prov = push._device_component
        return next((c for c in prov._child_components if type(c).__name__.endswith("DeviceComponent") and c.is_enabled()), None)

    def client_id(self):
        push = self.push()
        return push._real_time_mapper.client_id if push is not None else ""

    # ---- lines ----
    def _model_json(self, push):
        """The parts of Push2's view model the page reads (page_sections, _max_banks), serialised only where Push2
        reported a change since the last read (ModelCache). Serialising the whole model took 5-8 ms of Live's main
        thread every read; these views in full ~3 ms."""
        return self._models.read(push._model, MODEL_KEYS + ("visualisationSettings",), time.time())

    def lines(self):
        """the changed lines since the last call ([] if nothing changed or Push2 is not there)"""
        push = self.push()
        if push is None:
            return []
        chosen = self.chosen()   # the MPC's item and its track's device list, once per read
        try:
            self._follow(push, chosen)
        except Exception as e:  # noqa: BLE001
            self._log("device page follow: %r" % (e,))
        try:
            j = self._model_json(push)
        except Exception as e:  # noqa: BLE001
            self._log("Push2 model failed: %r" % (e,))
            return []
        dc = self.component()
        banks = None
        remap = {}
        if dc is not None:
            try:
                banks = (dc._bank.index, list(dc._banking_info.device_bank_names(dc._decorated_device) or []))
                remap = self._remap.get(dc._decorated_device.class_name, {}).get(banks[1][banks[0]], {})
            except Exception:  # noqa: BLE001
                banks = banks or (0, [])
        dev = getattr(dc, "_decorated_device", None) if dc is not None else None
        if dev is not None and dev == None:   # noqa: E711 - a device deleted in Live (equal to None) until Push2 moves on
            return []
        item, items = chosen
        live_dev = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
        if item is None or not _valid(self._locked) or not _same_track(live_dev, self.track()):
            j, dc, dev, banks, remap = {}, None, None, (0, []), {}   # no device on the MPC's track: an empty page
        params = self._params.params(dev)
        names = tuple(n for n, _, _ in params)   # a device can rename its parameters (Meld: a macro per effect type)
        new_names = dev is not None and (self._names_device != id(dev) or names != getattr(self, "_names", None))
        if new_names:
            self._names_device, self._names = id(dev), names
        wave = simpler_wave(dev) if dev is not None and getattr(dev, "class_name", "") == "OriginalSimpler" else None
        if wave is not None and self._request_wave is not None:
            self._request_wave(wave["id"], wave["path"], wave["block"])
        xa = self._params.xa_lines() if dev is not None else None
        sections = page_sections(j, banks, params, device_state(dev), new_names, remap, wave, xa)
        try:
            sections["XL"] = self.list_lines(item, items)
        except Exception as e:  # noqa: BLE001
            self._log("device list: %r" % (e,))
        lines = []
        if sections.get("XD") != self._sent.get("XD"):   # another device: the MPC clears its page, so send everything
            self._sent = {}
            if dev is not None:
                sections = dict(page_sections(j, banks, params, device_state(dev), True, remap, wave, xa), XL=sections["XL"])
        sections["XR"] = self._preset_section(live_dev if dev is not None else None, sections)
        self._max_banks(sections, dev, j)
        if sections.get("XP") is not None:   # each column's parameter as the automation lists name it (automation.py)
            sections["XP"] = [l + "\t" + self._where(c) for c, l in enumerate(sections["XP"])]
        for k in SECTION_ORDER:
            if sections.get(k) is not None and sections[k] != self._sent.get(k):
                self._sent[k] = sections[k]
                lines += sections[k]
        return lines + self._maxpanel_lines(dc, dev, j)

    preset_line = None   # (device, id) -> the XR line: the device's own presets (presets.py; the script sets it)

    def _preset_section(self, dev, sections):
        """XR: what the device's Presets button offers and the preset it has; read again on a new device and once a
        second (a load, a self-test, a new index)"""
        did = (sections.get("XD") or ["XD\t"])[0].split("\t")[1] if sections.get("XD") else ""
        key = (id(dev), did)
        now = time.time()
        if self.preset_line is None:
            return None
        if key != getattr(self, "_xr_key", None) or now - getattr(self, "_xr_t", 0.0) > 1.0:
            try:
                self._xr = [self.preset_line(dev, did)] if dev is not None else ["XR\t%s\t-" % did]
            except Exception as e:  # noqa: BLE001
                self._log("device page presets: %r" % (e,))
                self._xr = ["XR\t%s\t-" % did]
            self._xr_key, self._xr_t = key, now
        return self._xr

    def _maxpanel_lines(self, dc, dev, j):
        """XPI (the device parameter of each of the 8 columns) and a Max device's panel (maxpanel.py: XM, XMB), sent
        when changed and with the page's other sections"""
        if self._maxpanel is None:
            from .maxpanel import MaxPanel
            self._maxpanel = MaxPanel(self._log, self._helper_send)
        live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
        dev_id = ((j.get("deviceParameterView") or {}).get("device") or {}).get("id", "") if j else ""
        out = {}
        try:
            out = self._maxpanel.sections(live, dev_id, lambda: Live.Application.get_application().get_document())
        except Exception as e:  # noqa: BLE001
            self._log("maxpanel: %r" % (e,))
        pi = list(self._mx_cols) if self._mx_cols is not None else []
        if not pi and dc is not None and live is not None:   # the page's columns by the ids in Push2's model (Live's
            index = self._param_index(live)                  # pointers): no Live objects compared
            for p in _page_view(j).get("parameters") or []:
                try:
                    ptr = int((p or {}).get("id", ""))
                except ValueError:
                    pi.append(-1)
                    continue
                k = index[0].get(ptr, -1)
                if k < 0 and not self._pidx_heard:   # not indexed (and Live cannot say the list changed): again
                    index = self._param_index(live, True)
                    k = index[0].get(ptr, -1)
                pi.append(k)
            pi = pi[:8]
        out["XPI"] = ["XPI\t" + "\t".join(str(k) for k in (pi + [-1] * 8)[:8])]
        lines = []
        for k in ("XPI", "XM", "XMB"):
            if out.get(k) is not None and out[k] != self._sent.get(k):
                self._sent[k] = out[k]
                lines += out[k]
        return lines

    _pidx = None
    _pidx_heard = False   # Live reports the indexed device's parameter list changing (else a miss indexes again)
    _pidx_dev = None

    def _param_index(self, live, again=False):
        """({parameter's _live_ptr: its index}, parameters) of the device: XPI looks its columns up there (was 8 x N
        comparisons of Live objects on every read); made again for another device, when Live reports its parameters
        changed, or when a lookup does not fit"""
        key = getattr(live, "_live_ptr", None) or id(live)
        if again or self._pidx is None or self._pidx[0] != key:
            if self._pidx_dev is not None:
                try:
                    self._pidx_dev.remove_parameters_listener(self._pidx_stale)
                except Exception:  # noqa: BLE001 - gone
                    pass
                self._pidx_dev = None
            ps = list(live.parameters)
            self._pidx = (key, ({getattr(q, "_live_ptr", None) or id(q): k for k, q in enumerate(ps)}, ps))
            self._pidx_heard = False
            try:
                live.add_parameters_listener(self._pidx_stale)
                self._pidx_dev, self._pidx_heard = live, True
            except Exception:  # noqa: BLE001 - no listener: a miss indexes again
                pass
        return self._pidx[1]

    def _pidx_stale(self):
        self._pidx = None

    _maxpanel = None
    _helper_out = None
    _mx_cols = None   # [8 device parameter indices]: a Max device's banks follow its panel (maxpanel.layout_order)
    _mx_dev = None
    _mx_bank = 0

    def _max_banks(self, sections, dev, j):
        """a Max device without banks of its own: the banks (XB) and the 8 columns (XP) in the order of its panel
        instead of Ableton's (Live's parameter order); a device whose own banks cannot be read and that has no panel
        (an encrypted one): its parameters in Live's order, 8 per bank. The column commands follow (_column)"""
        dev_id = ((j.get("deviceParameterView") or {}).get("device") or {}).get("id", "") if j else ""
        order = self._maxpanel.bank_order(dev_id) if self._maxpanel is not None and dev_id else None
        live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
        if not order and live is not None and str(getattr(live, "class_name", "")).startswith("MxDevice") \
                and not max_bank_ok(live):
            order = list(range(1, len(live.parameters)))   # banks that cannot be read: its parameters in Live's order
        if not order or live is None:
            self._mx_cols = None
            return
        if self._mx_dev != dev_id:
            self._mx_dev, self._mx_bank = dev_id, 0
        banks = [order[k:k + 8] for k in range(0, len(order), 8)]
        b = max(0, min(self._mx_bank, len(banks) - 1))
        self._mx_cols = (banks[b] + [-1] * 8)[:8]
        ps = list(live.parameters)
        sections["XB"] = ["XB\t%d\t%d\t%s" % (b, len(banks), SEP.join("Bank %d" % (k + 1) for k in range(len(banks))))]
        xp = []
        for c, i in enumerate(self._mx_cols):
            p = ps[i] if 0 <= i < len(ps) else None
            if p is None:
                xp.append("XP\t%d\t\t0\t1\t0\t\t\t0\t\t\t" % c)
                continue
            q = bool(getattr(p, "is_quantized", False))
            try:
                shown = p.str_for_value(p.value)
            except Exception:  # noqa: BLE001
                shown = ""
            auto = int(getattr(p, "automation_state", 0) or 0)
            flags = (9 if p.is_enabled else 0) | (2 if auto else 0) | (4 if auto == 2 else 0) | (16 if q else 0)
            xp.append("XP\t%d\t%s\t%s\t%s\t%s\t%s\t\t%d\t%s\t\t" % (
                c, _clean(p.name), p.min, p.max, p.value, _clean(shown), flags,
                SEP.join(_clean(x) for x in p.value_items) if q else ""))
        sections["XP"] = xp

    def _column(self, what):
        """a command's column as the page shows it: a Max device's panel-ordered column is its device parameter"""
        if self._mx_cols is not None and not what.startswith("@"):
            i = int(what)
            return "@%d" % self._mx_cols[i] if 0 <= i < 8 and self._mx_cols[i] >= 0 else "@-1"
        return what

    def _helper_send(self, data):
        """a request to lrhelper on localhost (the waveform port)"""
        import socket
        try:
            if self._helper_out is None:
                self._helper_out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                self._helper_out.setblocking(False)
            self._helper_out.sendto(data, ("127.0.0.1", 47830))
        except OSError:
            pass

    def maxpanel_command(self, op, w):
        if self._maxpanel is not None:
            self._maxpanel.command(op, w)

    def mapper(self):
        """the headless Push2's real_time_mapper (meters.py), None while it is not running"""
        push = self._push
        if push is None or not getattr(push, "_initialized", False):
            return None
        return getattr(push, "_real_time_mapper", None)

    def rt_state(self, mpc_ip, extra=()):
        """~/.config/live-remote/rt_state for the helper (helper/core/lrh_main.c): where Live renders the page's
        visualisation, where the MPC is, and the extra lines (the attached meters, meters.py). Written only when it
        changes."""
        push = self._push
        try:
            client = push._real_time_mapper.client_id if push is not None else ""
        except Exception:  # noqa: BLE001
            client = ""
        xv = self._sent.get("XV") or ["XV\t\t"]
        image = xv[0].split("\t")[1] if xv else ""
        text = "client %s\nimage %s\nmpc %s\n" % (client, image, mpc_ip) + "".join(x + "\n" for x in extra)
        if text == getattr(self, "_rt_text", None):
            return
        import os
        path = os.path.expanduser("~/.config/live-remote/rt_state")
        try:
            with open(path + ".tmp", "w") as f:
                f.write(text)
            os.replace(path + ".tmp", path)
            self._rt_text = text
        except Exception as e:  # noqa: BLE001
            self._log("rt_state: %r" % (e,))

    def resend(self):
        self._sent = {}
        self._names_device = None

    _open_gestures = set()

    def end_gestures(self):
        """the MPC went silent: no touch may stay open (it would keep writing automation)"""
        for p in list(self._open_gestures):
            try:
                p.end_gesture()
            except Exception:  # noqa: BLE001
                pass
        self._open_gestures.clear()

    where = None   # parameter -> "<track>:<pid>" (the script's Automation), "-" unknown

    def _where(self, c):
        try:
            p = self.param_at(c)
            return self.where(p) if p is not None and self.where is not None else "-"
        except Exception:  # noqa: BLE001
            return "-"

    def param_at(self, i):
        """the Live parameter in column i of the page, or "@k": the device's parameter k (None if none)"""
        dc = self.component()
        if dc is not None and not _same_track(getattr(dc._decorated_device, "_live_object", None) or dc._decorated_device,
                                              self.track()):
            return None
        try:
            return self._target(dc, self._column(str(i)))[0]
        except Exception:  # noqa: BLE001
            return None

    @staticmethod
    def _target(dc, what):
        """(parameter, encoder sensitivity) of a command: "<column>" of the page, "@<k>" the device's parameter k
        (a Max device's panel addresses its controls so)"""
        if what.startswith("@"):
            dev = dc._decorated_device
            live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
            k = int(what[1:])
            ps = list(live.parameters) if live is not None else []
            return (ps[k], 1.0) if 0 <= k < len(ps) else (None, 1.0)
        i = int(what)
        ps = dc.parameters
        if not 0 <= i < len(ps) or ps[i] is None or ps[i].parameter is None:
            return None, 1.0
        return ps[i].parameter, ps[i].default_encoder_sensitivity or 1.0

    @staticmethod
    def _touch_waveform(dc, p, on):
        """Simpler's waveform follows a touched parameter as on Push (its navigation focuses that marker or region)"""
        dev = getattr(dc, "_decorated_device", None)
        if not hasattr(getattr(dev, "zoom", None), "touch_object"):
            return
        try:
            (dc._parameter_touched if on else dc._parameter_released)(p)
        except Exception:  # noqa: BLE001
            pass

    # ---- commands ----
    def command(self, op, w):
        push = self.push()
        if push is not None and op != "xd":
            self._follow(push)   # the page is the MPC's device before anything is set on it
        dc = self.component()
        if dc is None:
            return
        if op != "xd":
            dev = dc._decorated_device
            if not _same_track(getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev, self.track()):
                raise RuntimeError("the page is not on the MPC's track")   # never another track's device (CX)
        if op in ("xp", "xpd", "xpt"):
            p, sens = self._target(dc, self._column(w[1]))
            if p is None:
                return
            if op == "xpt":
                try:
                    (p.begin_gesture if w[2] == "1" else p.end_gesture)()
                    if w[2] == "1":
                        self._open_gestures.add(p)
                    else:
                        self._open_gestures.discard(p)
                except Exception:  # noqa: BLE001 - wrapped parameters have no gestures
                    pass
                self._touch_waveform(dc, p, w[2] == "1")
                return
            lo, hi = p.min, p.max
            if op == "xp":
                v = lo + (hi - lo) * max(0.0, min(1.0, float(w[2])))
            else:
                steps = float(w[2])
                quantized = getattr(p, "is_quantized", False)
                if quantized:
                    v = p.value + (1 if steps > 0 else -1)
                else:
                    v = p.value + steps * (hi - lo) * 0.005 * sens
                    if hasattr(p, "zoom"):   # Simpler's Zoom: Push's encoders zoom its waveform (MappedControl)
                        p.zoom(steps * 0.005 * sens)
            if getattr(p, "is_quantized", False):
                v = round(v)
            p.value = max(lo, min(hi, v))
        elif op == "xb" and self._mx_cols is not None:   # a Max device's banks in its panel's order
            self._mx_bank = max(0, int(w[1]))
        elif op == "xb":
            n = dc._number_of_parameter_banks()
            i = int(w[1])
            if 0 <= i < n:
                dc._set_bank_index(i)
        elif op == "xo":
            i = int(w[1])
            opts = dc.options
            if 0 <= i < len(opts) and opts[i] is not None:
                o = opts[i]
                if len(w) > 2 and hasattr(o, "selected_option"):
                    o.selected_option = int(w[2])
                elif hasattr(o, "trigger"):
                    o.trigger()
        elif op == "xmv":   # xmv <steps>: the page's device moved left (-) / right (+) in its chain
            dev = dc._decorated_device
            try:
                live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
                lo, i, hi = move_range(dev)
                j = i if i is None else max(lo, min(hi, i + int(w[1])))   # never across Live's MIDI / instrument / audio order
                if j != i:   # Live inserts before target_position, counted with the device still in place
                    Live.Application.get_application().get_document().move_device(live, live.canonical_parent, j + 1 if j > i else j)
            except Exception as e:  # noqa: BLE001
                self._log("move device: %r" % (e,))
        elif op == "xon":
            dev = dc._decorated_device
            p = dev.parameters[0] if dev is not None and dev.parameters else None
            if p is not None and p.name == "Device On" and p.is_enabled:
                p.value = 0.0 if p.value else 1.0
        elif op == "xd":   # xd <id>: the MPC's device (or drum pad, rack bank 2) on its track; Live's stays
            item = next((i for i, _ in self.items(self.track()) if str(i._live_ptr) == w[1]), None)
            if item is not None:
                self.choose(item)
                if self.follow and not isinstance(item, Live.DrumPad.DrumPad) and not hasattr(item, "rack_device"):
                    try:   # Follow Live: Live's window shows it too
                        Live.Application.get_application().get_document().view.select_device(item, False)
                    except Exception as e:  # noqa: BLE001
                        self._log("follow device: %r" % (e,))
                push = self.push()
                if push is not None:
                    self._follow(push)


def _same_track(dev, track):
    """whether a device sits on this track (no device: nothing to show)"""
    if not _valid(dev) or not _valid(track):
        return False
    t = _track_of(dev)
    return t is not None and t == track


# ---- the lines, from Push2's model (pure: they also work on a captured model) ----
# the views of Push2's model the page reads (Root.to_json(root_keys)); visualisationSettings is read apart (_model_json)
MODEL_KEYS = ("deviceParameterView", "simplerDeviceView", "compressorDeviceView", "editModeOptionsView", "devicelistView",
              "deviceVisualisation")
SECTION_ORDER = ("XPAL", "XD", "XB", "XP", "XO", "XL", "XV", "XE", "XR", "XW", "XA")
STATE_KEYS = ("global_mode", "oversample", "edit_mode", "oscillator_1_wavetable_category",
              "oscillator_1_wavetable_index", "oscillator_2_wavetable_category", "oscillator_2_wavetable_index",
              "oscillator_1_effect_mode", "oscillator_2_effect_mode", "filter_routing", "mono_poly", "unison_mode",
              "unison_voice_count", "playback_mode", "slicing_style", "multi_sample_mode", "pad_slicing")


def move_range(dev):
    """(first, index, last): the places the device can take in its chain. Live keeps a chain in the order MIDI
    effects, instrument, audio effects and refuses a move across that order, so the range is the run of devices of
    the device's own type around it. (None, None, None) without a chain."""
    try:
        live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
        devs = list(live.canonical_parent.devices)
        i = next(k for k, d in enumerate(devs) if d == live)
        lo, hi = i, i
        while lo > 0 and devs[lo - 1].type == live.type:
            lo -= 1
        while hi + 1 < len(devs) and devs[hi + 1].type == live.type:
            hi += 1
        return lo, i, hi
    except Exception:  # noqa: BLE001 - no device, or no chain to place it in
        return None, None, None


def device_state(dev):
    """properties of the device that are not parameters (the EQ's selected band, ...) as a dict"""
    out = {}
    if dev is None:
        return out
    lo, i, hi = move_range(dev)   # what Move < / > can do
    if i is not None:
        out["move_left"], out["move_right"] = int(lo < i), int(hi > i)
    try:
        out["selected_band"] = int(dev.view.selected_band)
    except Exception:  # noqa: BLE001 - not an EQ
        pass
    for k in STATE_KEYS:
        try:
            v = getattr(dev, k)
            if isinstance(v, (bool, int, float)):
                out[k] = int(v)
        except Exception:  # noqa: BLE001
            pass
    return out


WAVE_PEAKS = 131072   # Simpler's waveform: at most this many min / max pairs per sample (256 KB from lrhelper)


def simpler_wave(dev):
    """the sample of a Simpler for its waveform view: {path, id, block, frames, rate, markers} (None: no sample).
    The block is the frames per min / max pair: the whole sample in at most WAVE_PEAKS of them, a short one sample by
    sample. The file id names path and block (lrhelper's cache key)."""
    live = getattr(dev, "_live_object", None) or getattr(dev, "proxied_object", None) or dev
    try:
        smp = live.sample
        path = smp.file_path if smp is not None else ""
        if not path:
            return None
        frames = int(smp.length)
        block = max(1, -(-frames // WAVE_PEAKS))
        markers = [(m.beat_time, m.sample_time) for m in smp.warp_markers] if smp.warping else []
        import zlib
        fid = zlib.crc32(("%s#%d" % (path, block)).encode("utf-8", "replace")) & 0xFFFFFFFF
        return {"path": path, "id": fid, "block": block, "frames": frames, "rate": float(smp.sample_rate),
                "markers": markers}
    except Exception:  # noqa: BLE001 - not a Simpler, or its sample went away
        return None


def _g(v):
    return "%.10g" % float(v)


def wave_sections(j, wave):
    """the XW / XWS / XWM lines of Simpler's waveform view (Push's Simpler.qml / Waveform.qml read the same fields)"""
    sv = j.get("simplerDeviceView") or {}
    p = sv.get("properties") or {}
    if not sv.get("visible") or not p or not wave:
        return ["XW"]
    pos = p.get("positions") or {}
    nav = p.get("waveform_navigation") or {}
    vis = nav.get("visible_region") or {}
    vis_s = nav.get("visible_region_in_samples") or {}
    focus = nav.get("focus_marker") or {}
    slices = [s.get("time", 0) for s in (pos.get("slices") or []) if s is not None]
    sel = (pos.get("selected_slice") or {}).get("time", -1)
    f = [sv.get("bank_view_description") or "-", "%08x" % wave["id"], "%d" % wave["block"], "%d" % wave["frames"],
         _g(wave["rate"]), "%d" % bool(p.get("warping")), "%d" % int(p.get("current_playback_mode") or 0),
         "%d" % bool(p.get("multi_sample_mode")), _g((p.get("loop_on") or {}).get("value", 0)), _g(p.get("gain", 0.4)),
         _g((p.get("sample_length") or {}).get("value", 1))]
    f += [_g(pos.get(k, 0) or 0) for k in ("start", "end", "start_marker", "end_marker", "active_start", "active_end",
                                           "loop_start", "loop_end", "loop_fade_in_samples", "env_fade_in", "env_fade_out")]
    f += [_g(vis.get("start", 0)), _g(vis.get("end", 0)), _g(vis_s.get("start", 0)), _g(vis_s.get("end", 0)),
          "%d" % bool(nav.get("show_focus")), _clean(focus.get("name") or "-"), _g(focus.get("position", 0) or 0),
          _g(sel if sel is not None else -1), "%d" % len(slices), "%d" % len(wave["markers"])]
    out = ["XW\t" + "\t".join(f)]
    for k in range(0, len(slices), 100):
        out.append("XWS\t%d\t%s" % (k, " ".join(_g(t) for t in slices[k:k + 100])))
    ms = wave["markers"]
    for k in range(0, len(ms), 100):
        out.append("XWM\t%d\t%s" % (k, " ".join("%.6f:%.6f" % tuple(m) for m in ms[k:k + 100])))
    return out


def _page_view(j):
    """the view of Push2's model the page shows: the device parameters, or Simpler's / the Compressor's own"""
    view = (j or {}).get("deviceParameterView") or {}
    for special in ("simplerDeviceView", "compressorDeviceView"):
        if ((j or {}).get(special) or {}).get("visible"):
            view = j[special]
    return view


def page_sections(j, banks, params, state, with_names, remap=None, wave=None, xa_lines=None):
    """Push2's model j -> {section: [lines]}. banks: (index, names) or None; params: [(name, value, shown)] of every
    parameter of the device; state: device_state(); with_names: also the XAN lines (a new device); remap: Push 3's
    display names of this bank's parameters ({name: shown}); wave: simpler_wave() of a Simpler."""
    remap = remap or {}
    sections = {}
    view = _page_view(j)
    dev = view.get("device") or {}
    sections["XD"] = ["XD\t%s\t%s\t%s\t%d" % (dev.get("id", ""), dev.get("class_name", ""), _clean(dev.get("name", "")),
                                              int(bool(dev.get("is_active", True))))]
    if banks is not None:
        sections["XB"] = ["XB\t%d\t%d\t%s" % (banks[0], len(banks[1]), SEP.join(_clean(n) for n in banks[1]))]
    out = []
    for i, p in enumerate((view.get("parameters") or [])[:8]):
        p = p or {}   # an empty slot
        flags = (1 if p.get("is_enabled") else 0) | (2 if p.get("hasAutomation") else 0) | \
                (4 if p.get("automationActive") is False and p.get("hasAutomation") else 0) | (8 if p.get("isActive") else 0) | \
                (16 if p.get("valueItems") else 0)   # a list, even one whose only choice is "" (a routing with no input)
        out.append("XP\t%d\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s" % (
            i, _clean(remap.get(p.get("name", ""), p.get("name", ""))), p.get("min", 0), p.get("max", 1), p.get("value", 0), _clean(p.get("displayValue", "")),
            _clean(p.get("unit", "")), flags, SEP.join(_clean(x) for x in p.get("valueItems") or []),
            SEP.join(_clean(x) for x in p.get("valueItemImages") or []), SEP.join(_clean(x) for x in p.get("valueItemSmallImages") or [])))
    sections["XP"] = out
    opts = (j.get("editModeOptionsView") or {}).get("options") or []
    sections["XO"] = ["XO\t%d\t%s\t%s\t%d" % (i, SEP.join(_clean(c) for c in o.get("choices") or []), o.get("activeIndex", 0),
                                             int(bool(o.get("active")))) if o else "XO\t%d\t\t0\t0" % i for i, o in enumerate(opts[:7])]
    dl = j.get("devicelistView") or {}
    sections["XL"] = ["XL\t%d\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s" % (
        k, it.get("id", ""), _clean(it.get("name", "")), it.get("nestingLevel", 0), int(bool(it.get("is_active", True))),
        it.get("class_name", ""), it.get("icon", ""), it.get("chain_color_index", -1), it.get("rack_color_index", -1))
        for k, it in enumerate([x or {} for x in dl.get("items") or []])] + ["XLS\t%s" % ((dl.get("selectedItem") or {}).get("id", ""))]
    vis = j.get("deviceVisualisation") or {}
    shrink = "".join("1" if x else "0" for x in (vis.get("shrink_parameters") or [])[:8])
    sections["XV"] = ["XV\t%s\t%s" % (vis.get("visualisation_real_time_channel_id") or "", shrink)]
    pal = (j.get("visualisationSettings") or {}).get("base_colors") or []
    if pal:
        sections["XPAL"] = ["XPAL\t%s" % " ".join("%02x%02x%02x" % (c.get("red", 0), c.get("green", 0), c.get("blue", 0)) for c in pal)]
    xa = ["XAN\t%d\t%s" % (i, _clean(n)) for i, (n, _, _) in enumerate(params)] if with_names else []
    sections["XA"] = xa + (xa_lines if xa_lines is not None else
                           ["XA\t%d\t%.6g\t%s" % (i, v, _clean(shown)) for i, (_, v, shown) in enumerate(params)])
    sections["XE"] = ["XE\t" + "\t".join("%s=%d" % kv for kv in state.items())]
    sections["XW"] = wave_sections(j, wave)
    return sections
