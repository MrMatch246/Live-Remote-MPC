# devicekit: turns devicedefs.DEVICES into the device page's decorators and components and hands them to the headless
# Push2 engine (devpage.py). A decorator gives a device the page's extra parameters and its option buttons; a
# component tells the page which banks show the device's graphic, which columns then show small values, and what the
# graphic is told (where it sits, what is being adjusted). Everything here works on Live's own control surface
# classes (ableton.v2, Push2), imported inside Live only.
#
# install(log) registers them before the engine builds its page. A class whose entry cannot be built keeps what the
# engine has for it; the log says so.
import re

from . import devicedefs

try:
    from Live.DeviceParameter import ParameterState
except ImportError:   # outside Live
    ParameterState = None


# ---- names: what a touched column is called on the page ----

def _bank_names(component):
    """the current bank's display-name table ({parameter name: shown name}), {} where it has none"""
    try:
        import Push2.custom_bank_definitions as defs
        device, bank = component.device(), component._bank
        desc = defs.BANK_DEFINITIONS.get(device.class_name, {}).get(bank.name)
        return dict(desc.get("NameRemappingTable") or {}) if hasattr(desc, "get") else {}
    except Exception:  # noqa: BLE001
        return {}


def _shown(info, table):
    own = getattr(info, "_overridden_name", None)
    return own or table.get(info.name, info.name)


def touched(component, shown=True):
    """(shown name, parameter) of every column whose encoder is touched"""
    table = _bank_names(component) if shown else {}
    infos = component.parameters
    out = []
    for button in component.parameter_touch_buttons:
        if button.is_pressed and button.index < len(infos):
            info = infos[button.index]
            out.append((_shown(info, table) if shown else (info.parameter.name if info.parameter else ""), info.parameter))
    return out


def shown_parameters(component):
    table = _bank_names(component)
    return [(_shown(i, table), i.parameter) for i in component.parameters]


def matches(rule, name):
    """a focus rule ("=exact", "^prefix", "~regex", or a list of them) against a shown name"""
    if isinstance(rule, (list, tuple)):
        return any(matches(r, name) for r in rule)
    kind, text = rule[0], rule[1:]
    if kind == "=":
        return name == text
    if kind == "^":
        return name.startswith(text)
    return re.match(text, name) is not None


def build(log):
    """({class: decorator}, {class: component}) from the tables"""
    from ableton.v2.base import EventObject, find_if, has_event, liveobj_valid, listens, listens_group
    from ableton.v2.control_surface import BoolWrappingParameter, LiveObjectDecorator, NotifyingList
    from ableton.v2.control_surface.internal_parameter import (EnumWrappingParameter, IntegerParameter,
                                                                InternalParameterBase, WrappingParameter)
    from Push2.device_component import (DeviceComponentWithTrackColorViewData, GenericDeviceComponent,
                                        extend_with_envelope_features_for_parameter, make_vector)
    from Push2.device_options import DeviceOnOffOption, DeviceSwitchOption, DeviceTriggerOption
    from Push2.visualisation_settings import VisualisationGuides as G
    import Push2.device_component_provider as prov
    import Push2.device_decorator_factory as fac

    live_decorators = dict(fac.DeviceDecoratorFactory.DECORATOR_CLASSES)
    live_components = dict(prov.DEVICE_COMPONENT_MODES)

    def by_name(owner, name):
        """a parameter of the decorator by name, "@name" by original name"""
        if name.startswith("@"):
            live = getattr(owner, "_live_object", owner)
            return find_if(lambda p: getattr(p, "original_name", None) == name[1:], live.parameters)
        return find_if(lambda p: p.name == name, owner.parameters)

    class NamedList(EnumWrappingParameter):
        """a list parameter a bank finds under an original name"""

        def __init__(self, original_name=None, *a, **k):
            super(NamedList, self).__init__(*a, **k)
            self._original = original_name

        @property
        def original_name(self):
            return self._original or self.name

    class NamedInt(IntegerParameter):
        def __init__(self, original_name=None, *a, **k):
            super(NamedInt, self).__init__(*a, **k)
            self._original = original_name

        @property
        def original_name(self):
            return self._original or self.name

    class RoutingField(EventObject):
        """one field of a routing (type, channel or position) as a list with an index, for a list parameter"""
        __events__ = ("index", "values")

        def __init__(self, routing, field, *a, **k):
            super(RoutingField, self).__init__(*a, **k)
            self._routing, self._field = routing, field
            for event in ("routing_type", "routing_channel"):
                if has_event(routing, event):
                    self.register_slot(routing, self._changed, event)

        def _changed(self):
            self.notify_values()
            self.notify_index()

        @property
        def values(self):
            r = self._routing
            if self._field == "type":
                return r.available_routing_types
            if self._field == "channel":
                return r.available_routing_channels
            return r.routing_channel.available_routing_positions

        def _current(self):
            r = self._routing
            return {"type": lambda: r.routing_type, "channel": lambda: r.routing_channel,
                    "position": lambda: r.routing_channel.routing_position}[self._field]()

        @property
        def index(self):
            try:
                return list(self.values).index(self._current())
            except ValueError:
                return 0

        @index.setter
        def index(self, i):
            value = self.values[i]
            r = self._routing
            if self._field == "type":
                r.routing_type = value
            elif self._field == "channel":
                r.routing_channel = value
            else:
                r.routing_channel.routing_position = value

    class Choices(EventObject):
        """a fixed list whose index lives in a device property (index property "~": <name>_index where it exists)"""
        __events__ = ("values",)

        def __init__(self, values, *a, **k):
            super(Choices, self).__init__(*a, **k)
            self.values = list(values)

    def index_name(live, prop):
        if prop.endswith("~"):
            prop = prop[:-1]
            return prop + "_index" if hasattr(live, prop + "_index") else prop
        return prop

    # ---- the page's own parameters ----
    def make_param(dec, entry):
        live = dec._live_object
        kind = entry[0]
        if kind == "choice":
            _, name, values, default = entry
            store = NotifyingList(available_values=list(values), default_value=default)
            return NamedList(None, name=name, parent=dec, values_host=store, index_property_host=store,
                             values_property="available_values", index_property="index")
        if kind in ("list", "model"):
            original, name, values, index = (None,) + entry[1:] if kind == "list" else entry[1:]
            index = index_name(live, index)
            if not (hasattr(live, values) and hasattr(live, index)):
                return None
            return NamedList(original, name=name, parent=dec, values_host=live, index_property_host=live,
                             values_property=values, index_property=index)
        if kind == "int":
            _, original, name, prop, low, high, unit = entry
            if not hasattr(live, prop):
                return None
            return NamedInt(original, name=name, parent=dec, integer_value_host=live, integer_value_property_name=prop,
                            min_value=low, max_value=high, show_as_quantized=False,
                            display_value_conversion=lambda x, u=unit: "%s%s" % (x, u))
        if kind == "fixed":
            _, original, name, values, default, prop = entry
            prop = index_name(live, prop)
            if not hasattr(live, prop):
                return None
            store = Choices(values)
            return NamedList(original, name=name, parent=dec, values_host=store, index_property_host=live,
                             values_property="values", index_property=prop)
        if kind == "flag":
            _, name, prop = entry[:3]
            if not (hasattr(live, prop) and has_event(live, prop)):
                return None
            labels = entry[3] if len(entry) > 3 else None
            if labels:
                return WrappingParameter(name=name, parent=dec, property_host=live, source_property=prop,
                                         to_property_value=lambda i, _o: bool(i), from_property_value=lambda b, _o: int(b),
                                         value_items=list(labels), display_value_conversion=lambda v: labels[1 if v else 0])
            return BoolWrappingParameter(name=name, parent=dec, property_host=live, source_property=prop)
        if kind in ("routing_type", "routing_channel"):
            _, name, prop = entry
            routing = getattr(live, prop, None)
            if routing is None or not hasattr(routing, "available_routing_types"):
                return None
            field = RoutingField(routing, kind.split("_")[1])
            dec._lr_keep.append(field)
            return EnumWrappingParameter(name=name, parent=dec, values_host=field, index_property_host=field,
                                         values_property="values", index_property="index")
        raise ValueError("unknown parameter kind %r" % (kind,))

    def routing_params(dec, routing, enable_name, midi):
        """a sidechain input as Input Type / Input Channel / Position (switched irrelevant while it is off)"""
        prefix = "MIDI " if midi else ""
        params = []
        for field, name in (("type", "Input Type"), ("channel", "Input Channel"), ("position", "Position")):
            f = RoutingField(routing, field)
            dec._lr_keep.append(f)
            params.append(EnumWrappingParameter(name=prefix + name, parent=dec, values_host=f, index_property_host=f,
                                                values_property="values", index_property="index"))
        enable = by_name(dec, enable_name)
        if enable is not None and ParameterState is not None:
            def follow():
                state = ParameterState.enabled if enable.value != 0 else ParameterState.irrelevant
                for p in params:
                    p.state = state
            dec.register_slot(enable, follow, "value")
            follow()
        return params

    # ---- actions of trigger options ----
    def act_source(dec, spec):
        _, param, value, bank = spec.split(":")
        p = by_name(dec, param)
        if p is not None:
            p.value = int(value)
        dec.notify_request_bank_view(bank)

    def matrix_of(dec, meld):
        live = dec._live_object
        p = getattr(dec, "_lr_selected", None)
        if p is None or isinstance(p, InternalParameterBase):
            return None, p
        if meld:
            a = getattr(p, "original_name", "").startswith("MeldVoice_EngineA_")
            return getattr(live, "modulation_matrix_a" if a else "modulation_matrix_b", None), p
        return getattr(live, "modulation_matrix", None), p

    def can_add(dec, meld):
        m, p = matrix_of(dec, meld)
        try:
            return m is not None and m.is_parameter_modulatable(p)
        except Exception:  # noqa: BLE001
            return False

    def add(dec, meld):
        if not can_add(dec, meld):
            return
        m, p = matrix_of(dec, meld)
        m.add_parameter_to_modulation_matrix(p)
        dec.notify_request_bank_view("Matrix" if meld else "Modulation")
        if meld:
            engine = by_name(dec, "Selected Engine")
            if engine is not None:
                engine.value = 0 if getattr(p, "original_name", "").startswith("MeldVoice_EngineA_") else 1

    def call(dec, name):
        f = getattr(dec._live_object, name, None)
        return f() if callable(f) else None

    ACTIONS = {
        "resend": (lambda d: call(d, "resend"), None),
        "step_down": (lambda d: call(d, "step_down"), lambda d: callable(getattr(d._live_object, "step_down", None))),
        "step_up": (lambda d: call(d, "step_up"), lambda d: callable(getattr(d._live_object, "step_up", None))),
        "reset_matrix": (lambda d: call(d, "reset_modulation_matrix_message"),
                         lambda d: hasattr(d._live_object, "reset_modulation_matrix_message")),
        "add_to_matrix": (lambda d: add(d, False), lambda d: can_add(d, False)),
        "add_to_matrix_meld": (lambda d: add(d, True), lambda d: can_add(d, True)),
    }

    # ---- options ----
    def make_option(dec, entry):
        kind = entry[0]
        if kind == "trigger":
            _, label, action = entry
            if action.startswith("source:"):
                return DeviceTriggerOption(name=label, callback=lambda: act_source(dec, action))
            run, active = ACTIONS[action.lstrip("?")]
            k = {"is_active": (lambda: bool(active(dec)))} if action.startswith("?") and active else {}
            return DeviceTriggerOption(name=label, callback=lambda: run(dec), **k)
        label, pname = entry[1], entry[2]
        extra = {}
        if kind == "toggle" and len(entry) > 3:
            cond = entry[3]
            if cond in ("midi", "not midi"):
                want = cond == "midi"
                extra["is_active"] = lambda: bool(getattr(dec._live_object, "midi_enabled", False)) == want
            else:
                extra["default_label"] = cond
        if kind == "switch" and len(entry) > 4:
            if by_name(dec, pname) is None:
                return None
            want = entry[4] == "midi"
            extra["is_active"] = lambda: bool(getattr(dec._live_object, "midi_enabled", False)) == want
        if pname.startswith("!"):   # a device property as an on / off parameter
            prop = pname[1:]
            live = dec._live_object
            if not (hasattr(live, prop) and has_event(live, prop)):
                return None
            p = BoolWrappingParameter(name=label, parent=dec, property_host=live, source_property=prop)
            dec._lr_params.append(p)
            return DeviceOnOffOption(name=label, property_host=p, **extra)
        if kind == "toggle":
            option = DeviceOnOffOption(name=label, property_host=by_name(dec, pname), **extra)
        else:
            option = DeviceSwitchOption(name=label, parameter=by_name(dec, pname), labels=list(entry[3]), **extra)
        dec._lr_bound.append((option, pname))
        return option

    def setup(dec, spec):
        """the page's parameters, options and rules for one decorator"""
        dec._lr_keep, dec._lr_params, dec._lr_options, dec._lr_bound = [], [], [], []
        dec._lr_selected = None
        live = dec._live_object
        for entry in spec.get("params", ()):
            p = make_param(dec, entry)
            if p is not None:
                dec._lr_params.append(p)
        if spec.get("sidechain"):
            routing = getattr(live, "input_routing", None)
            if routing is not None and hasattr(routing, "available_routing_types"):
                dec._lr_params += routing_params(dec, routing, spec["sidechain"], False)
        for prop, enable, midi in spec.get("sidechain_props", ()):
            routing = getattr(live, prop, None)
            if routing is not None and hasattr(routing, "available_routing_types"):
                dec._lr_params += routing_params(dec, routing, enable, midi)
        for entry in list(spec.get("options", [])) + list(spec.get("options_replace", [])):
            o = make_option(dec, entry)
            if o is not None:
                dec._lr_options.append(o)
        for target, control, values in spec.get("enable", ()):
            t, c = by_name(dec, target), by_name(dec, control)
            if t is not None and c is not None and ParameterState is not None:
                def follow(t=t, c=c, rule=values):
                    on = (int(c.value) == int(rule[2:])) == (rule[:2] == "==")
                    t.state = ParameterState.enabled if on else ParameterState.disabled
                dec.register_slot(c, follow, "value")
                follow()
        dec.register_disconnectables(dec._lr_params + dec._lr_options)
        if spec.get("rebind") or any(n.startswith("@") for _o, n in dec._lr_bound):
            dec.register_slot(live, lambda: rebind(dec), "parameters")

    def rebind(dec):
        """a device that swaps its parameter objects: the options follow the new ones"""
        for option, pname in dec._lr_bound:
            p = by_name(dec, pname)
            if isinstance(option, DeviceSwitchOption):
                option.set_parameter(p)
            else:
                option.set_property_host(p)

    def decorator_for(cls, spec):
        base = live_decorators.get(cls) if spec.get("base") == "live" else None
        replace = "options_replace" in spec or base is None

        if base is None:
            class Decorator(EventObject, LiveObjectDecorator):
                __events__ = ("request_bank_view",)

                def __init__(self, *a, **k):
                    super(Decorator, self).__init__(*a, **k)
                    setup(self, spec)

                @property
                def parameters(self):
                    return tuple(super(Decorator, self).parameters) + tuple(getattr(self, "_lr_params", ()))

                @property
                def options(self):
                    own = tuple(getattr(self, "_lr_options", ()))
                    return own if replace else tuple(super(Decorator, self).options) + own

                def set_single_selected_parameter(self, p):
                    self._lr_selected = p
                    for o in getattr(self, "_lr_options", ()):
                        if isinstance(o, DeviceTriggerOption):
                            o.notify_active()
            return Decorator

        class Extended(base):
            def __init__(self, *a, **k):
                self._lr_params, self._lr_options = [], []   # Live's __init__ reads the options already
                super(Extended, self).__init__(*a, **k)
                setup(self, spec)

            @property
            def parameters(self):
                return tuple(super(Extended, self).parameters) + tuple(getattr(self, "_lr_params", ()))

            @property
            def options(self):
                own = tuple(getattr(self, "_lr_options", ()))
                return own if "options_replace" in spec else tuple(super(Extended, self).options) + own
        return Extended

    # ---- components ----
    def span(columns):
        first, last = columns
        return G.light_left_x(first), G.light_right_x(last)

    def component_for(cls, spec):
        if "graphic" not in spec:
            return None   # the engine's own (its generic page) stays
        g = spec["graphic"]
        if g.get("generic"):
            return GenericDeviceComponent
        if g.get("live_component") and "focus_fn" not in g:
            return None   # Live's own component for the class stays
        base = live_components.get(cls) if (spec.get("base") == "live" or g.get("live_component")) else None
        base = base or DeviceComponentWithTrackColorViewData
        regions = g.get("regions", ())

        def bank_columns(region, bank):
            banks = region[2]
            if banks == "every":
                return (3, 5) if bank is not None else None
            return banks.get(bank)

        class Component(base):
            # -- which banks and columns --
            def _bank_index(self):
                b = getattr(self, "_bank", None)
                return b.index if b is not None else None

            def _bank_name(self):
                b = getattr(self, "_bank", None)
                return b.name if b is not None else None

            def _midi(self):
                d = self.device()
                return bool(getattr(d, "midi_enabled", False)) if liveobj_valid(d) else False

            def _autoshift_columns(self):
                if self._bank_name() == "Main" and not self._midi():
                    return (2, 5)
                if self._bank_name() == "Quantizer":
                    return (3, 4)
                return None

            @property
            def _visualisation_visible(self):
                if g.get("live_component"):
                    return super(Component, self)._visualisation_visible
                if g.get("always"):
                    return True
                if g.get("autoshift"):
                    return self._autoshift_columns() is not None
                k = self._bank_index()
                return k is not None and any(bank_columns(r, k) is not None for r in regions)

            @property
            def _shrink_parameters(self):
                if g.get("shrink") == "all":
                    return [True] * 8
                if g.get("autoshift"):
                    c = self._autoshift_columns()
                    return [c is not None and c[0] <= i <= c[1] for i in range(8)]
                if g.get("max_device") or g.get("live_component"):
                    return super(Component, self)._shrink_parameters
                if not self._visualisation_visible:
                    return [False] * 8
                if "shrink_columns" in g:
                    a, b = g["shrink_columns"]
                    return [a <= i <= b for i in range(8)]
                k = self._bank_index()
                cols = [bank_columns(r, k) for r in regions]
                return [any(c is not None and c[0] <= i <= c[1] for c in cols) for i in range(8)]

            # -- what the graphic is told --
            def _layout_data(self):
                k = self._bank_index()
                data = {}
                for kind, keys, _banks in regions:
                    cols = bank_columns((kind, keys, _banks), k)
                    left, right = span(cols) if cols is not None else (0, 0)
                    if kind == "lr":
                        data[keys[0]], data[keys[1]] = left, right
                    else:
                        if cols is not None and g.get("width_to") == "button":
                            right = G.button_right_x(cols[1])
                        data[keys[0]], data[keys[1]] = left, right - left
                        if len(keys) > 2:
                            data[keys[2]] = cols is not None
                return data

            def _focus_data(self):
                if not liveobj_valid(getattr(self, "_decorated_device", None)):
                    return {}
                names = [n for n, _p in touched(self, shown=not g.get("raw_names"))]
                data = {key: any(matches(rule, n) for n in names) for key, rule in g.get("focus", {}).items()}
                if g.get("focus_fn") == "echo":
                    data.update(self._echo_focus(names))
                dec = self._decorated_device
                for key, pname in g.get("state", {}).items():
                    p = by_name(dec, pname)
                    v = p.value if p is not None else 0
                    data[key] = bool(v) if pname.startswith("@") else int(v)
                if "envelope" in g:
                    prefixes, focus = g["envelope"]
                    show = set(["AttackLine", "DecayLine", "SustainLine", "ReleaseLine"])
                    for n, p in shown_parameters(self):
                        extend_with_envelope_features_for_parameter(show, _Info(n, p), prefixes)
                    data["EnvelopeShow"] = make_vector(list(show))
                    for key, pre in focus.items():
                        f = set()
                        for n, p in touched(self):
                            extend_with_envelope_features_for_parameter(f, _Info(n, p), pre)
                        data[key] = make_vector(list(f))
                return data

            def _echo_focus(self, names):
                """the tunnel sides follow L / R and Link; the filters and the LFO their own parameters"""
                link = by_name(self.device(), "Link") if liveobj_valid(self.device()) else None
                linked = bool(link.value) if link is not None else False
                d = dict.fromkeys(("AdjustingTunnelLeft", "AdjustingTunnelRight", "AdjustingFilterHighPass",
                                   "AdjustingFilterLowPass", "AdjustingLfo", "AdjustingLfoPhase"), False)
                for n in names:
                    if n == "Feedback":
                        d["AdjustingTunnelLeft"] = d["AdjustingTunnelRight"] = True
                    elif n.startswith("L "):
                        d["AdjustingTunnelLeft"] = True
                        d["AdjustingTunnelRight"] |= n != "L Offset" and linked
                    elif n == "R Offset" or (n.startswith("R ") and not linked):
                        d["AdjustingTunnelRight"] = True
                    elif n in ("HP Frequency", "HP Resonance"):
                        d["AdjustingFilterHighPass"] = True
                    elif n in ("LP Frequency", "LP Resonance"):
                        d["AdjustingFilterLowPass"] = True
                    elif n == "Mod Phase":
                        d["AdjustingLfoPhase"] = True
                    elif n.startswith("LFO "):
                        d["AdjustingLfo"] = True
                return d

            if g.get("focus_fn") == "echo":
                @property
                def _adjustment_view_data(self):
                    return self._focus_data()

            def _refresh(self):
                if g.get("live_component"):
                    return
                data = self._layout_data()
                data.update(self._focus_data())
                if data:
                    self._update_visualisation_view_data(data)

            def _initial_visualisation_view_data(self):
                data = super(Component, self)._initial_visualisation_view_data()
                if not g.get("live_component"):
                    data.update(self._layout_data())
                    data.update(self._focus_data())
                return data

            # -- when it changes --
            def _set_bank_index(self, bank):
                super(Component, self)._set_bank_index(bank)
                self._refresh()
                self.notify_visualisation_visible()
                self.notify_shrink_parameters()

            def _parameter_touched(self, parameter, *a):
                super(Component, self)._parameter_touched(parameter, *a)
                self._touch_changed()

            def _parameter_released(self, parameter):
                super(Component, self)._parameter_released(parameter)
                self._touch_changed()

            def _touch_changed(self):
                if g.get("selection") and liveobj_valid(getattr(self, "_decorated_device", None)):
                    t = touched(self, shown=False)
                    setter = getattr(self._decorated_device, "set_single_selected_parameter", None)
                    if setter is not None:
                        setter(t[0][1] if len(t) == 1 else None)
                self._refresh()

            def parameters_changed(self):
                parent = getattr(super(Component, self), "parameters_changed", None)
                if parent is not None:
                    parent()
                self._refresh()

            def set_device(self, device):
                super(Component, self).set_device(device)
                watch = g.get("redraw_on") or ()
                watch = (watch,) if isinstance(watch, str) else watch
                params = [by_name(self.device(), n) for n in watch] if liveobj_valid(self.device()) else []
                self.__on_redraw.replace_subjects([p for p in params if p is not None])

            def _set_decorated_device(self, dec):
                super(Component, self)._set_decorated_device(dec)
                subjects = []
                if liveobj_valid(dec):
                    for pname in list(g.get("state", {}).values()):
                        p = by_name(dec, pname)
                        if p is not None:
                            subjects.append(p)
                self.__on_state.replace_subjects(subjects)
                self.__on_bank_request.subject = dec if has_event(dec, "request_bank_view") else None

            @listens_group("value")
            def __on_redraw(self, _p):
                self.update()

            @listens_group("value")
            def __on_state(self, _p):
                self._refresh()

            @listens("request_bank_view")
            def __on_bank_request(self, bank_name):
                device = self.device()
                names = list(self._banking_info.device_bank_names(device) or [])
                if bank_name in names:
                    self._device_bank_registry.set_device_bank(device, names.index(bank_name))

            if g.get("max_device"):
                def _adjust_parameter_sensitivity(self, parameter, sensitivity):
                    if getattr(parameter, "is_automatable", True):
                        return sensitivity
                    return sensitivity * (parameter.max - parameter.min)
        Component.__name__ = Component.__qualname__ = cls + "DeviceComponent"   # the page finds components by this suffix
        return Component

    class _Info(object):
        """a column for Live's envelope helper: its shown name and parameter"""
        __slots__ = ("name", "parameter")

        def __init__(self, name, parameter):
            self.name, self.parameter = name, parameter

    decorators, components = {}, {}
    for cls, spec in devicedefs.DEVICES.items():
        special = SPECIAL.get(next((k for k in SPECIAL if spec.get(k)), None))
        try:
            if special is not None:
                d, c = special(cls, spec, dict(locals()))
            else:
                d = decorator_for(cls, spec) if any(k in spec for k in ("params", "options", "options_replace", "sidechain")) else None
                c = component_for(cls, spec)
        except Exception as e:  # noqa: BLE001 - one device failing keeps the engine's own for it
            log("device page: %s not built (%r)" % (cls, e))
            continue
        if d is not None:
            decorators[cls] = d
        if c is not None:
            components[cls] = c
    return decorators, components


# ---- devices whose page differs from the table's model ----

def _eq8(cls, spec, k):
    """EQ Eight: Band, Eq Mode, Edit Mode and Oversampling as page parameters; Left / Right and Mid / Side switch the
    curve that is edited"""
    import Live
    EnumWrappingParameter, BoolWrappingParameter = k["EnumWrappingParameter"], k["BoolWrappingParameter"]
    DeviceSwitchOption, EventObject, LiveObjectDecorator = k["DeviceSwitchOption"], k["EventObject"], k["LiveObjectDecorator"]
    by_name = k["by_name"]
    eq = getattr(Live, "Eq8Device", None)
    modes = [eq.GlobalMode.stereo, eq.GlobalMode.left_right, eq.GlobalMode.mid_side] if eq else None
    edits = [eq.EditMode.a, eq.EditMode.b] if eq else None

    class Eq8(EventObject, LiveObjectDecorator):
        available_band_indices = list(range(1, 9))
        available_global_modes = ["Stereo", "Left/Right", "Mid/Side"]
        available_edit_modes = ["Off", "On"]

        def __init__(self, *a, **kw):
            super(Eq8, self).__init__(*a, **kw)
            band = EnumWrappingParameter(name="Band", parent=self, values_host=self, index_property_host=self.view,
                                         values_property="available_band_indices", index_property="selected_band")
            mode = EnumWrappingParameter(name="Eq Mode", parent=self, values_host=self, index_property_host=self,
                                         values_property="available_global_modes", index_property="global_mode",
                                         value_type=(lambda i: modes[i]) if modes else int)
            edit = EnumWrappingParameter(name="Edit Mode", parent=self, values_host=self, index_property_host=self,
                                         values_property="available_edit_modes", index_property="edit_mode",
                                         value_type=(lambda i: edits[int(i)]) if edits else int)
            over = BoolWrappingParameter(name="Oversampling", parent=self, property_host=self, source_property="oversample")
            self._lr_params = (band, mode, edit, over)
            self._lr_options = (DeviceSwitchOption(name="Left/Right", labels=["Left", "Right"], parameter=edit),
                                DeviceSwitchOption(name="Mid/Side", labels=["Mid", "Side"], parameter=edit))
            self.register_disconnectables(self._lr_params + self._lr_options)
            self.register_slot(self, self._rebind, "parameters")

        def _rebind(self):
            for o in self._lr_options:
                o.set_parameter(by_name(self, "Edit Mode"))

        @property
        def parameters(self):
            return tuple(self._live_object.parameters) + self._lr_params

        @property
        def options(self):
            return self._lr_options
    return Eq8, k["component_for"](cls, spec)


def _simpler(cls, spec, k):
    """Simpler: Start and End bound by each other, defaults for PB Range, Note PB and Gain, Crop / Reverse active only
    with a sample, the warp-half option named as the banks name it, LFO / loop options that follow the device's
    parameters; all eight columns small in the banks that show the waveform"""
    import Push2.simpler as live
    import ableton.v2.control_surface.simpler_decoration as sd
    from ableton.v2.base import clamp, liveobj_valid, sign
    from math import ceil, floor
    DeviceTriggerOption = k["DeviceTriggerOption"]

    def to_samples(previous, value, sample, low=None, high=None):
        step = ceil if sign(value - previous()) > 0 else floor
        return clamp(int(step(value * sample.length)), low() if low else 0, high() if high else sample.length - 1)

    def with_default(parameter, value):
        if parameter is not None:
            parameter.__class__ = type("Default" + type(parameter).__name__, (type(parameter),),
                                       {"default_value": property(lambda s: value)})
        return parameter

    class Simpler(live.SimplerDeviceDecorator):
        def __init__(self, *a, **kw):
            super(Simpler, self).__init__(*a, **kw)
            self.register_slot(self._live_object, self._follow_parameters, "parameters")
            self._follow_parameters()

        def setup_parameters(self):
            super(Simpler, self).setup_parameters()
            s, e = self.start, self.end
            s.set_scaling_functions(lambda v, sample: to_samples(lambda: s.linear_value, v, sample,
                                                                 high=lambda: e._get_property_value() - 1),
                                    sd.from_sample_count)
            e.set_scaling_functions(lambda v, sample: to_samples(lambda: e.linear_value, v, sample,
                                                                 low=lambda: s._get_property_value() + 1),
                                    sd.from_sample_count)
            with_default(self.pitch_bend_range_param, 5)
            with_default(self.note_pitch_bend_range_param, 48)
            with_default(self.gain_param, 0.4)

        def setup_options(self):
            super(Simpler, self).setup_options()

            def has_sample():
                return liveobj_valid(self._live_object) and liveobj_valid(self._live_object.sample)

            old = (self.crop_option, self.reverse_option, self.warp_half_option)
            self.crop_option = DeviceTriggerOption(name="Crop", callback=old[0].trigger, is_active=has_sample)
            self.reverse_option = DeviceTriggerOption(name="Reverse", callback=old[1].trigger, is_active=has_sample)
            self.warp_half_option = DeviceTriggerOption(
                name="÷2", callback=old[2].trigger,
                is_active=lambda: liveobj_valid(self._live_object) and bool(getattr(self._live_object, "can_warp_half", False)))
            for o in old:
                o.disconnect()

        def _follow_parameters(self):
            setters = {"L Sync": self.lfo_sync_option.set_parameter, "Filter Slope": self.filter_slope_option.set_parameter,
                       "L Retrig": self.lfo_retrigger_option.set_property_host, "L On": self.lfo_on_option.set_property_host,
                       "S Loop On": self.loop_option.set_property_host}
            for p in self._live_object.parameters:
                if p.name in setters:
                    setters[p.name](p)

    class SimplerDeviceComponent(live.SimplerDeviceComponent):
        @property
        def _shrink_parameters(self):
            if self._envelope_visible or self._filter_visible:
                return super(SimplerDeviceComponent, self)._shrink_parameters
            return [self._bank is not None and self._bank.index in (0, 1, 3)] * 8
    return Simpler, SimplerDeviceComponent


def _wavetable(cls, spec, k):
    """Wavetable: LFO 1 / 2 Sync as on / off buttons"""
    import Push2.wavetable as live
    DeviceOnOffOption = k["DeviceOnOffOption"]

    class Wavetable(live.WavetableDeviceDecorator):
        def _create_options(self):
            out = []
            for o in super(Wavetable, self)._create_options():
                name = getattr(o, "name", None)
                if name in ("LFO 1 Sync", "LFO 2 Sync"):
                    o.disconnect()
                    o = DeviceOnOffOption(name=name, property_host=k["by_name"](self, name))
                out.append(o)
            return tuple(out)
    return Wavetable, None


SPECIAL = {"eq8": _eq8, "simpler": _simpler, "wavetable": _wavetable}


def install(log):
    """register the tables' decorators and components with the headless engine (before it starts)"""
    try:
        import Push2.device_component_provider as prov
        import Push2.device_decorator_factory as fac
        decorators, components = build(log)
    except Exception as e:  # noqa: BLE001
        log("device page: extra device definitions not installed (%r)" % (e,))
        return
    fac.DeviceDecoratorFactory.DECORATOR_CLASSES.update(decorators)
    prov.DEVICE_COMPONENT_MODES.update(components)
    for cls in devicedefs.PLAIN:
        fac.DeviceDecoratorFactory.DECORATOR_CLASSES.pop(cls, None)
        prov.DEVICE_COMPONENT_MODES.pop(cls, None)
    log("device page: definitions for %s" % ", ".join(sorted(set(decorators) | set(components))))
