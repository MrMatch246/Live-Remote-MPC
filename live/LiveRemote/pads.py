# pads: what the MPC's 16 pads need from Live: the MPC's selected track armed for playing (Live's
# implicit arm, as Push does it, but on the MPC's own track, never Live's selected one: someone may work in Live's window
# meanwhile) and the Drum Rack's visible pads.
#
# Routing, and why it is the implicit arm: the pads come in on the "Live Remote" port; a track hears a port when it is
# armed (for real or implicitly) and its input takes that port (All Ins, the default, or the port itself). Setting the
# MPC's track's input to "Live Remote" would keep the Mac's keyboard off it, but an input change is a step in Live's
# undo history and a change of the Set, on every track change: not done. The implicit arm is neither. What remains:
# a track armed by hand in Live with All Ins also hears the pads, and the MPC's track (All Ins) hears the Mac's
# keyboard while the MPC has it; a person in Live avoids both by setting their track's input to their own keyboard.
#
# Lines:
#   PD <scroll row> <pad>...      16 pads of the MPC's track's Drum Rack, bottom left first:
#                                 <note>:<rrggbb or ->:<flags> (flags: 1 filled, 2 muted, 4 soloed); "PD -" no rack
# Commands:
#   pads 1|0                      pads on / off (the implicit arm follows the MPC's track while on; MIDI tracks
#                                 only; off also when the MPC goes silent for 4 s)
#   drum_scroll <row>             the rack's visible window (rows of 4 pads; 9 = notes 36-51, MPC bank A)


INSTRUMENT = 1   # Live.Device.DeviceType.instrument


def _instrument(container):
    """the first instrument of a track or chain (what plays its notes), or None"""
    for d in getattr(container, "devices", []):
        try:
            if int(d.type) == INSTRUMENT:
                return d
        except Exception:  # noqa: BLE001
            continue
    return None


def drum_rack(track, depth=0):
    """the Drum Rack the track's notes reach first, anywhere in its instrument chain: Push's rule
    (find_instrument_meeting_requirement with can_have_drum_pads): the first instrument; if it is no Drum Rack but a
    rack, each of its chains in turn, the first one that holds one wins. A Drum Rack inside an Instrument Rack (a kit
    preset in the Drums category) plays its pads; a rack's pads' own chains are never searched."""
    d = _instrument(track)
    if d is None or depth > 8:
        return None
    if getattr(d, "can_have_drum_pads", False):
        return d
    if getattr(d, "can_have_chains", False):
        for ch in d.chains:
            r = drum_rack(ch, depth + 1)
            if r is not None:
                return r
    return None


class Pads(object):
    def __init__(self, log):
        self._log = log
        self.on = False
        self._armed = None   # the track this module armed implicitly (None: none)
        self._for = None     # the MPC's track it was armed for (the arm follows when this changes)

    def forget(self):
        """the arm this module set was cleared by the script itself (the headless Push2's start switches Push's auto-arm
        off, which clears every implicit arm): the next follow arms the MPC's track once more"""
        self._armed = self._for = None

    def set_on(self, song, on, track):
        self.on = on
        self.follow(song, track)

    @staticmethod
    def armable(t):
        """the pads arm MIDI tracks only (Push's rule: an audio track with Monitor Auto would play its input, an open
        mic feeds back)"""
        return t is not None and bool(getattr(t, "can_be_armed", False)) and bool(getattr(t, "has_midi_input", False))

    def follow(self, song, track):
        """the implicit arm on the MPC's track: set once when the MPC's track changes (or the pads come on), taken off
        the previous track when it goes. Never set again for the same track: if Live clears it (an arm / disarm by
        hand, Exclusive Arm, the person in Live) that stays so until the MPC selects another track. A re-arm while Live
        records cuts the recording into pieces (~0.3 beat clips at a re-arm every 0.15 s)."""
        t = track if self.on else None
        same = t is self._for or (t is not None and self._for is not None and t == self._for)   # wrappers: ==
        if same:
            try:
                if self._armed is not None and not self._armed.implicit_arm:
                    self._log("implicit arm cleared in Live on %s: left so until the MPC's track changes" % self._armed.name)
                    self._armed = None
            except Exception:  # noqa: BLE001
                self._armed = None
            return
        self._for = t
        try:
            if self._armed is not None and self._armed.implicit_arm:
                self._armed.implicit_arm = False   # only the arm this module set, and only while it is still there
        except Exception:  # noqa: BLE001 - deleted track
            pass
        self._armed = None
        if self.armable(t):
            try:
                t.implicit_arm = True
                self._armed = t
            except Exception as e:  # noqa: BLE001
                self._log("implicit arm: %r" % (e,))

    def lines(self, song, track):
        rack = drum_rack(track)
        if rack is None:
            return ["PD -"]
        row = int(rack.view.drum_pads_scroll_position)
        pads = list(rack.drum_pads)
        out = []
        for i in range(16):
            k = row * 4 + i
            if k >= len(pads):
                out.append("0:-:0")
                continue
            p = pads[k]
            chains = list(p.chains)
            col = "%06x" % (chains[0].color & 0xFFFFFF) if chains else "-"
            flags = (1 if chains else 0) | (2 if p.mute else 0) | (4 if p.solo else 0)
            out.append("%d:%s:%d" % (p.note, col, flags))
        return ["PD %d %s" % (row, " ".join(out))]

    def command(self, song, op, w, track):
        if op == "pads":
            self.set_on(song, w[1] == "1", track)
        elif op == "drum_scroll":
            rack = drum_rack(track)
            if rack is not None:
                rack.view.drum_pads_scroll_position = max(0, min(28, int(w[1])))
