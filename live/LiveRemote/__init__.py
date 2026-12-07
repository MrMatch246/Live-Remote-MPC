# LiveRemote: Live Remote's control surface script (with lrhelper on the Mac and lrmpc on the MPC).
#
# It streams the song state the MPC's own views need (tracks with groups, arrangement clips, locators, loop,
# transport) and executes commands the MPC sends. Transport is UDP, text lines, never blocking:
#   Live -> MPC  port 47806  state lines, batched into packets (formats: the line kinds below)
#   MPC -> Live  port 47807  one command per line
# Everything here runs on Live's main thread inside update_display (~every 100 ms); any exception is caught so the
# script can never take Live down. The MPC's address comes from ~/.config/live-remote/mpc_host, which the installer
# writes (only the direct mode below needs it; without it the script sends through the helper as always).
#
# The MPC's selection is its own: Live's selected track, scene, detail clip and appointed device are
# never written by MPC navigation and never drive the MPC, so someone can work in Live's window while someone else uses
# the MPC. Identity, so a command can never land on another object than the one the MPC showed:
#   TV <version>               (in the structure) the track list's version: it changes whenever tracks are added,
#                              deleted, moved or grouped. The script keeps the track list of the last versions.
#   TI <first> <id> <id> ...   (in the structure) each track's id, in T order: a number the script gives the track
#                              for as long as it exists (never reused), so the MPC finds its tracks again after a change
#   @<version> <command>       every command from the MPC names the version of the track list its indices are from;
#                              the script resolves them in that list (to the track objects), so a track inserted or
#                              deleted in Live meanwhile never shifts a command to a neighbour. An unknown version (a
#                              script restart) refuses commands that name tracks (CX), the structure goes out again.
#   sel <track>                the MPC's selected track (sent on change, again whenever the S line's echo differs)
#   SL <id> [<scene>]          the MPC selects this track (and scene): what an MPC action created or moved there
#   CX <command> <why>         a command was not done (stale: the tracks changed; gone: its target was deleted;
#                              failed: Live refused it)
import os
import socket
import sys

import Live

from .automation import Automation
from .browser import Browser
from .devpage import DevicePage
from .globalpage import GlobalPage, OPS as GLOBAL_OPS
from .meters import RtMeters
from .mixer import MixerPage, _param as mixer_param
from .pads import Pads
from .presets import PluginPresets
from .session import COMMANDS as SESSION_COMMANDS, Session
from .setupstatus import SetupStatus
from .structure import NotesCache, SongCache, Watch
from .recording import AutoPass, Recording
from .userq import UserQLinks
from .xsession import XSessions
from . import undosteps

try:   # development installs only (devtools.py: the probe hook, "describe"); a release has no such file
    from . import devtools
except ImportError:
    devtools = None

try:
    from Live.Clip import WarpMarker as Live_WarpMarker
except Exception:  # noqa: BLE001 - older Live: add_warp_marker takes (beat_time, sample_time)
    def Live_WarpMarker(beat_time, sample_time):
        return (beat_time, sample_time)
import time

STATE_PORT = 47806
CMD_PORT = 47807
WAVE_PORT = 47830          # lrhelper on localhost computes waveform peaks for audio files
RELAY_PORT = 47805         # lrhelper on localhost forwards to the MPC (one process talks to the network)
NOTES_EVERY = 0.5          # seconds between note checks (clips without Live's notes listener, the safety rotation)
NOTES_ROTATE = 2           # other MIDI tracks read per check (round robin), where Live has no notes listener
MAX_PACKET = 1300
STRUCTURE_EVERY = 1.0      # seconds between structure checks (what Live has no listener for, the safety rotation)
CHANGE_EVERY = 0.2         # a change Live reported (structure.py) goes out this soon, at most this often
STRUCTURE_RESEND = 5.0     # unchanged structure is resent this often (a reconnecting MPC catches up)
XPAGE_EVERY = 0.15         # seconds between reads of the device page (headless Push2 model)
PR_EVERY = 0.25            # seconds between note checks of the clip open in the MPC's piano roll


def create_instance(c_instance):
    return LiveRemote(c_instance)


def _clean(text):
    return (text or "").replace("\n", " ").replace("\t", " ").strip() or "-"


class LiveRemote(object):
    def __init__(self, c_instance):
        self._c = c_instance
        self._song = c_instance.song()
        self._mpc = (self._read_host(), STATE_PORT)
        self._host_checked = 0.0
        self._direct = False
        self._out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._out.setblocking(False)
        self._in = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._in.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._in.setblocking(False)
        try:
            self._in.bind(("0.0.0.0", CMD_PORT))
        except OSError as e:
            self._log("cannot bind command port: %r" % (e,))
        self._tracks = []           # flat list in display order: (kind, track object)
        self._init_identity()
        self._structure = []
        self._structure_sent = 0.0
        self._structure_checked = 0.0
        self._seq = 0
        self._waves_requested = {}   # file id -> time of the last request (repeated: lrhelper may restart)
        self._wave_req = {}          # file id -> (path, block): asked for again when the MPC lacks it (wave_need)
        self._setup = SetupStatus(self._log)   # the installer's checks; waveform files handed to the helper
        self._notes_sent = None
        self._notes_checked = 0.0
        self._notes_sent_at = 0.0
        self._caches()               # the structure and the notes, kept by Live's listeners (structure.py)
        self._io_sent, self._io_sent_at = None, 0.0
        self._io_checked = 0.0
        self._devpage = DevicePage(self._log, self._request_wave, self.mpc_track)   # device page (Push2's model)
        self._pads = Pads(self._log)            # pads: the MPC's track implicitly armed, its Drum Rack's pads
        self._global = GlobalPage(self._log)    # Tempo page, tap tempo, Live's dialogs
        self._mixer = MixerPage(self._log)        # mixer: values with Live's texts, stereo meters, gestures
        self._meters = RtMeters(self._log)      # the meters the MPC shows, at frame rate via lrhelper (meters.py)
        self._pads_sent = None
        self._session = Session(self._log)      # Session: the grid window the MPC shows
        self._browser = Browser(self._log, self._song, track=self.mpc_track, select=self.mpc_select)   # browser
        self._browser.device_of = self._devpage.device_of   # Swap / stepping: the device the MPC's page shows
        self._browser.chose_device = self._devpage.choose   # a load from the MPC: its page shows the loaded device
        self._rec = Recording(self._log)        # recording: one take the MPC way
        self._auto = AutoPass(self._log, state_file=os.path.expanduser("~/.config/live-remote/autopass.json"))
        try:   # automation pass: automation only, every input given back after (a crash's pass: now)
            self._auto.recover(self._song)
        except Exception as e:  # noqa: BLE001
            self._log("pass recovery: %r" % (e,))
        self._auto_before = None                # an automation pass started with the journal (its undo entry)
        self._userq = UserQLinks(self._log)     # user Q-Link bank (Q-Link Edit)
        self._journal = undosteps.Journal(self._song, self._log)   # undo: one named Live step per MPC gesture
        self._journal.track = self.mpc_track
        self._cmd_queue = []                    # commands read, waiting for their tick (undosteps: one step per tick)
        self._xs = XSessions(self, self._log)   # an extension tool's apply flow (xsession.py)
        self._take_before = None                # the snapshot before a take (its step is named when it ends)
        self._live_sel_param = None             # Live's selected parameter as last seen (a click in Live's window)
        self._xpage_checked = 0.0
        self._xpage_resent = 0.0
        self._pr = None              # piano roll: (track, clip start) of the clip open on the MPC
        self._pr_sent = None
        self._pr_sent_at = 0.0
        self._pr_checked = 0.0
        self._autom = Automation(self._log, self._helper_file)   # automation of every parameter, saved curves
        self._devpage.where = lambda p: self._autom.where(self._devpage.track(), p, self._index_of)
        self._presets = PluginPresets(self._log, self._song, track=self.mpc_track, helper_send=self._devpage._helper_send,
                                      step=self._pp_step,
                                      saved_format=lambda t, d: self._autom.plugin_format(self._song, t, d))   # a plug-in's presets
        self._presets._undo = lambda: self._journal.run("undo", quiet=True)   # its self-test takes a failed load back
        self._browser.pp = self._presets
        self._devpage.preset_line = self._presets.xr_line   # the device page's XR line
        self._presets.changed = lambda: setattr(self._devpage, "_xr_t", 0.0)   # it is read again at once
        self._userq.where = lambda t, p: self._autom.where(t, p, self._index_of)
        self._start_wait = None      # Live's start asked for, Live not running yet (Link's bar): until when (SW)
        self._st_seen = self._song.start_time
        self._own_pos_t = 0.0
        try:
            self._song.add_current_song_time_listener(self._on_song_time)
        except Exception as e:  # noqa: BLE001
            self._log("song time listener: %r" % (e,))

    # ---- control surface protocol (minimal) ----
    def disconnect(self):
        try:   # Live closes or loads another Set: an automation pass gives every arm and setting back first
            self._auto_end("script")
        except Exception:  # noqa: BLE001
            pass
        try:
            self._song.remove_current_song_time_listener(self._on_song_time)
        except Exception:  # noqa: BLE001
            pass
        try:
            self._c.set_session_highlight(-1, -1, -1, -1, False)
        except Exception:  # noqa: BLE001
            pass
        try:
            self._pads.set_on(self._song, False, None)   # leave no track implicitly armed
        except Exception:  # noqa: BLE001
            pass
        try:
            self._browser.disconnect()
        except Exception:  # noqa: BLE001
            pass
        self._mixer.end_gestures()
        try:
            self._meters.detach_all()
        except Exception:  # noqa: BLE001
            pass
        try:
            self._autom.detach()
        except Exception:  # noqa: BLE001
            pass
        try:
            self._scan.detach()
        except Exception:  # noqa: BLE001
            pass
        try:   # the device page's listeners on Push2's model and the device's parameters
            self._devpage._models.detach()
            self._devpage._params.detach()
        except Exception:  # noqa: BLE001
            pass
        for s in (self._out, self._in):
            try:
                s.close()
            except OSError:
                pass

    def connect_script_instances(self, instances):
        pass

    def can_lock_to_devices(self):
        return False

    def refresh_state(self):
        self._structure_sent = 0.0
        self._global.resend()

    def build_midi_map(self, midi_map_handle):
        pass

    def receive_midi(self, midi_bytes):
        pass

    def suggest_input_port(self):
        return ""

    def suggest_output_port(self):
        return ""

    def suggest_map_mode(self, cc_no, channel):
        return -1

    _errors_logged = {}

    def _log_error(self, what, e):
        """an error with where it happened (our innermost frames); the same one at most once a minute"""
        import time
        import traceback
        frames = [f for f in traceback.extract_tb(e.__traceback__) if "LiveRemote" in f.filename][-2:]
        where = " <- ".join("%s:%d %s" % (f.filename.rsplit("/", 1)[-1], f.lineno, f.name) for f in reversed(frames))
        key = (what, type(e).__name__, where)
        now = time.time()
        if now - self._errors_logged.get(key, 0) < 60:
            return
        self._errors_logged[key] = now
        self._log("%s failed: %r at %s" % (what, e, where or "?"))

    def update_display(self):
        try:
            self._tick()
        except Exception as e:  # noqa: BLE001 - never let an error reach Live
            self._log_error("tick", e)
        j = getattr(self, "_journal", None)
        if j is not None:
            j.end_tick()   # a gesture's first tick: its bracket closes with the tick (undosteps.py)

    # ---- main loop ----
    def _tick(self):
        now = time.time()
        if now - self._host_checked > 5:
            self._mpc = (self._read_host(), STATE_PORT)
            self._direct = os.path.exists(os.path.expanduser("~/.config/live-remote/direct"))
            self._host_checked = now
        self._setup.tick(now, self._song, self._mpc[0])
        if getattr(self, "_journal", None):
            self._journal.new_tick(now)
            if self._journal.out:   # an undo's name Live let the script see only now
                self._send(self._journal.out)
                self._journal.out = []
        try:
            self._cue_tick(now)   # first: a locator's undo step is the tick's first change
        except Exception as e:  # noqa: BLE001
            self._log("locator: %r" % (e,))
        try:
            self._reach_tick(now)   # a playhead past the song's end: Live's insert marker once the song reaches it
        except Exception as e:  # noqa: BLE001
            self._log("past the end: %r" % (e,))
        try:
            self._view_tick(now)   # Live's selection after an arrangement edit (_keeping_live_view)
        except Exception as e:  # noqa: BLE001
            self._log("live view: %r" % (e,))
        try:
            self._arm_tick(now)
        except Exception as e:  # noqa: BLE001
            self._arm_seen = None
            self._log("arm: %r" % (e,))
        self._read_commands()
        if devtools is not None:
            devtools.probe(self)
        sc = self._caches()
        if now - self._structure_checked >= STRUCTURE_EVERY or (sc.changed and now - self._structure_checked >= CHANGE_EVERY):
            self._structure_checked = now
            lines = self._build_structure()
            if lines != self._structure or now - self._structure_sent >= STRUCTURE_RESEND:
                self._structure = lines
                self._structure_sent = now
                self._send(["B %d" % self._seq] + lines + ["E %d" % self._seq])
                self._seq += 1
        if self._sel_lines:   # after the structure that names the new track
            self._send(self._sel_lines)
            self._sel_lines = []
        if now - self._notes_checked >= NOTES_EVERY or (sc.notes_changed and now - self._notes_checked >= CHANGE_EVERY):
            self._notes_checked = now
            notes = self._notes_lines()
            if notes != self._notes_sent or now - self._notes_sent_at >= STRUCTURE_RESEND:
                self._notes_sent, self._notes_sent_at = notes, now
                self._send(["NB"] + notes + ["NE"])
        self._send([self._transport_line(), self._start_wait_line(now), self._scale_line(), self._link_line(),
                    undosteps.can_line(self._song)] + self._global.lines(self._song, now))
        try:
            td = self._detached_line()
            if td != getattr(self, "_td_sent", None) or now - getattr(self, "_td_at", 0.0) >= STRUCTURE_RESEND:
                self._td_sent, self._td_at = td, now
                self._send([td])
        except Exception as e:  # noqa: BLE001
            self._log("detached: %r" % (e,))
        try:
            self._send(self._autom.tick(self._song, self._tracks, self._index_of, now))
        except Exception as e:  # noqa: BLE001
            self._log_error("automation", e)
        if self._mixer.on:
            self._send(self._mixer.lines(self._tracks, now))
        self._follow_live_param()
        if self._userq.on:
            try:
                self._send(self._userq.lines(self._song, self._tracks, getattr(self, "_last_param", None), now))
            except Exception as e:  # noqa: BLE001
                self._log_error("user Q-Links", e)
        if now - self._io_checked >= 0.5:
            self._io_checked = now
            io = self._io_lines()
            if io != self._io_sent or now - self._io_sent_at >= STRUCTURE_RESEND:
                self._io_sent, self._io_sent_at = io, now
                self._send(io)
        if now - self._xpage_checked >= XPAGE_EVERY:
            self._xpage_checked = now
            if now - self._xpage_resent >= STRUCTURE_RESEND:
                self._xpage_resent = now
                self._devpage.resend()
            try:
                lines = self._devpage.lines()
                meters = self._meters.tick(self._devpage.mapper(), self._tracks, now)
                self._devpage.rt_state(self._mpc[0], meters)
            except Exception as e:  # noqa: BLE001
                lines = []
                self._log_error("device page", e)
            if lines:
                self._send(lines)
            if self._devpage.starts != getattr(self, "_pads_push_starts", 0):   # Push2's start cleared the arm
                self._pads_push_starts = self._devpage.starts
                self._pads.forget()
            if self._pads.on:
                try:
                    song, t = self._song, self.mpc_track()
                    self._pads.follow(song, t)
                    pl = self._pads.lines(song, t)
                    if pl != self._pads_sent or now - self._xpage_resent < XPAGE_EVERY:
                        self._pads_sent = pl
                        self._send(pl)
                except Exception as e:  # noqa: BLE001
                    self._log("pads failed: %r" % (e,))
        if self._session.active:   # every tick: queued clips must blink and launch on time
            try:
                self._send(self._session.lines(self._song, self._tracks, now, STRUCTURE_RESEND))
            except Exception as e:  # noqa: BLE001
                self._log("session failed: %r" % (e,))
        try:
            self._session_box()
        except Exception as e:  # noqa: BLE001
            self._log("session box: %r" % (e,))
        xs = getattr(self, "_xs", None)
        if xs is not None:   # before the silence below closes the journal's gestures: a session ends by its policy
            try:
                last = getattr(self, "_last_cmd", 0)
                self._send(xs.tick(now, now - last if last else 1e9))
                self._send(self._set_key_lines(now))
            except Exception as e:  # noqa: BLE001
                self._log("xs: %r" % (e,))
        if getattr(self, "_last_cmd", 0) and now - self._last_cmd > 4.0:
            self._mpc_silent()
        self._auto_tick()
        rx = self._rec.lines()   # a refused take's answer
        if rx:
            self._send(rx)
        if self._rec.take is not None:
            try:
                rl = self._rec.tick(self._song, self._index_of)
                if rl:
                    self._send(rl)
                    if self._rec.take is None and getattr(self, "_take_before", None) is not None:
                        k = next((int(x.split()[2]) for x in rl if x.startswith("RT 0")), -1)
                        self._journal.record("%s: Recording" % self._tname(k), self._take_before, self._take_readers)
                        self._take_before = None
            except Exception as e:  # noqa: BLE001
                self._log("recording failed: %r" % (e,))
                self._rec.take = None
        try:
            self._stake_tick(now)
        except Exception as e:  # noqa: BLE001
            self._log("session take: %r" % (e,))
            self._stake = None
        if self._pr and now - self._pr_checked >= PR_EVERY:
            self._pr_checked = now
            self._pr_tick(now)
        try:
            lines = self._browser.tick(now)
        except Exception as e:  # noqa: BLE001
            lines = []
            self._log("browser failed: %r" % (e,))
        if lines:
            self._send(lines)

    def _send(self, lines):
        packet, size = [], 0
        for line in lines:
            data = line.encode("utf-8", "replace")
            if size + len(data) + 1 > MAX_PACKET and packet:
                self._sendto(b"\n".join(packet))
                packet, size = [], 0
            packet.append(data)
            size += len(data) + 1
        if packet:
            self._sendto(b"\n".join(packet))

    def _sendto(self, data):
        try:
            if self._direct:
                if not self._mpc[0]:   # direct mode without an address: nothing to send to
                    if not getattr(self, "_no_host_logged", False):
                        self._log("direct mode, but no MPC address in ~/.config/live-remote/mpc_host: nothing sent")
                        self._no_host_logged = True
                    return
                self._no_host_logged = False
                self._out.sendto(b"L" + data, self._mpc)
            else:   # u16 little-endian MPC port, then the packet
                self._out.sendto(bytes((STATE_PORT & 255, STATE_PORT >> 8)) + b"L" + data, ("127.0.0.1", RELAY_PORT))
        except (BlockingIOError, OSError):
            pass   # MPC away or Wi-Fi busy: state is resent anyway

    # ---- state ----
    def _scale_line(self):
        """SC <root 0-11> <scale mode on> <interval,interval,...> <scale name>: the Set's scale (Live 12)"""
        s = self._song
        try:
            iv = ",".join(str(int(i)) for i in s.scale_intervals)
            return "SC %d %d %s %s" % (int(s.root_note), int(s.scale_mode), iv or "0,2,4,5,7,9,11", _clean(s.scale_name))
        except Exception:  # noqa: BLE001 - before Live 12
            return "SC 0 0 0,2,4,5,7,9,11 Major"

    def _link_line(self):
        """LK <0|1>: Live's Ableton Link switch (the MPC's audio needs it: while that is on, the MPC switches Link on
        with "link 1", once per change of this line; the script itself never does)"""
        try:
            return "LK %d" % int(self._song.is_ableton_link_enabled)
        except Exception:  # noqa: BLE001
            return "LK 1"

    # Live's start can wait (Live 12.4): with Ableton Link on
    # and another peer in Link's session (the MPC's audio is one), Live starts only on the next bar of Link's timeline,
    # 0.02-2.3 s after Play at 87 BPM; alone or with Link off, at once. Live's API says nothing meanwhile: is_playing and
    # is_counting_in stay False, no other property changes; at the request only Live's position goes to where it will
    # start (its insert marker). So the wait is known from the request: the script's own start (the MPC's Play, a take)
    # or Live's Play, seen as that position move; it ends when Live runs, with Stop, or after one Link bar (a start that
    # did not come). SW 1 meanwhile: the MPC blinks Play.
    def _link_bar_seconds(self):
        s = self._song
        beats = max(4.0, 4.0 * s.signature_numerator / s.signature_denominator)   # Live's Link quantum: a bar
        return beats * 60.0 / max(1.0, s.tempo)

    def _start_wait_begin(self):
        """a start was asked for: Live waits for Link's bar if Link is on and it does not run yet"""
        s = self._song
        try:
            if s.is_playing or not s.is_ableton_link_enabled:
                return
        except Exception:  # noqa: BLE001
            return
        self._start_wait = time.time() + self._link_bar_seconds() + 0.5

    def _on_song_time(self):
        """Live's position moved: stopped, onto its unchanged insert marker, and not by the script = Live's own Play
        asked (Live puts its position where it will start); a click in Live moves the insert marker too"""
        try:
            s = self._song
            if s.is_playing or getattr(self, "_start_wait", None) is not None or \
                    time.time() - getattr(self, "_own_pos_t", 0.0) < 1.0:
                return
            if abs(s.current_song_time - s.start_time) < 1e-6 and \
                    abs(s.start_time - getattr(self, "_st_seen", s.start_time)) < 1e-6:
                self._start_wait_begin()
        except Exception:  # noqa: BLE001
            pass

    def _start_wait_line(self, now):
        """SW <0|1>: Live was asked to start and does not run yet (waiting for Link's bar)"""
        s = self._song
        w = getattr(self, "_start_wait", None)
        if w is not None and (s.is_playing or now > w):
            self._start_wait = w = None
        self._st_seen = s.start_time
        return "SW %d" % (w is not None)

    def _transport_line(self):
        """S ...: the 9th field is the id of the MPC's selected track as the script has it (-1 none): the MPC sends
        "sel" again while it differs from its own (UDP may lose one); the 19th is Live's own selected track's id, which
        the MPC takes only when it starts (no selection of its own yet); the 20th Live's Record Quantization (0 Off,
        1 1/4, 2 1/8, 3 1/8T, 4 1/8+1/8T, 5 1/16, 6 1/16T, 7 1/16+1/16T, 8 1/32): the MPC's Rec Quantize shows it"""
        s = self._song
        sel = self._id_of(self.mpc_track())
        try:
            rq = int(s.midi_recording_quantization)
        except Exception:  # noqa: BLE001
            rq = -1
        return "S %d %d %d %d %.4f %.4f %.4f %.3f %d %d %d %d %d %d %d %d %d %d %d %d" % (
            int(s.is_playing), int(s.record_mode), int(s.arrangement_overdub), int(s.loop),
            s.loop_start, s.loop_length, self._shown_pos(), s.tempo, sel,
            int(s.metronome), int(s.session_automation_record), int(s.re_enable_automation_enabled),
            int(s.signature_numerator), int(s.signature_denominator), int(s.view.follow_song), int(s.punch_in),
            int(s.punch_out), int(s.back_to_arranger), self._id_of(s.view.selected_track), rq)

    def _session_box(self):
        """Live's Session view shows the MPC's Session window as a box (c_instance.set_session_highlight, offsets in
        Live's visible tracks), as Akai's and Ableton's controllers show theirs: the window the MPC's Session screen
        has, where it last was, in every MPC view, while the MPC is there (gbox; the convention of Push, APC and
        Launchpad, whose ring stays while they are in another mode). It follows the MPC's scrolling and layout (its
        rows), never Live's selection. The headless Push2's own 8 x 8 box is off (devpage.py)."""
        box = (-1, -1, -1, -1, False)
        b = self._session.box
        if b is not None and getattr(self, "_last_cmd", 0):
            first, rows, tracks = b
            vis = list(self._song.visible_tracks)
            idx = [i for i, t in enumerate(vis) if any(t == w for w in tracks)]
            n = len(self._song.scenes)
            if idx and first < n:
                box = (min(idx), first, max(idx) - min(idx) + 1, min(rows, n - first), False)
        if box != getattr(self, "_box", None):
            self._box = box
            self._c.set_session_highlight(*box)

    # ---- identity: ids and versions of the track list ----
    def _init_identity(self):
        self._ids = {}              # _live_ptr -> (track, id): the tracks' ids (TI)
        self._next_id = (int(time.time()) % 100000) * 10000 + 1   # ids of a new script (a new Set) never meet old ones
        self._tv = int(time.time() * 10) % 1000000000   # the track list's version (TV): fresh after a script restart
        self._tv_ids = None
        self._snaps = {}            # version -> the track list of that version: commands are resolved in it
        self._sel = None            # the MPC's selected track (sel): never Live's selected track
        self._follow_live = False   # the MPC's Settings > Follow Live: one selection with Live's window (sel <t> 1)
        self._sel_lines = []        # SL lines for the MPC

    @staticmethod
    def _ptr(t):
        return getattr(t, "_live_ptr", None) or id(t)

    def _track_id(self, t):
        """the track's id: kept for as long as the track exists; a new track (also one Live put at a freed address)
        gets a new one"""
        ptr = self._ptr(t)
        e = self._ids.get(ptr)
        if e is not None and e[0] == t and not e[0] == None:   # noqa: E711 - a deleted track equals None
            return e[1]
        tid = self._next_id
        self._next_id += 1
        self._ids[ptr] = (t, tid)
        return tid

    def _id_of(self, t):
        if t is None or t == None:   # noqa: E711
            return -1
        e = self._ids.get(self._ptr(t))
        return e[1] if e is not None and e[0] == t else -1

    def track_by_id(self, tid):
        for t, i in self._ids.values():
            if i == tid and not t == None:   # noqa: E711
                return t
        return None

    def mpc_track(self):
        """the MPC's selected track (None until the MPC has named one, or when it was deleted)"""
        t = self._sel
        if t is None or t == None:   # noqa: E711
            return None
        return t

    def _set_sel(self, t):
        if t is not None and t == None:   # noqa: E711 - deleted meanwhile
            t = None
        self._sel = t
        self._session.sel_track = t
        if self._follow_live and t is not None and getattr(t, "is_visible", True):   # Follow Live: Live's selection too
            try:
                if not self._song.view.selected_track == t:
                    self._song.view.selected_track = t
            except Exception as e:  # noqa: BLE001
                self._log("follow live: %r" % (e,))

    def mpc_select(self, t, scene=-1):
        """an MPC action put its result on this track (a new track, a moved clip): the MPC selects it (SL) and the
        script's pages follow at once; Live's own selection stays where the person in Live has it"""
        if t is None:
            return
        self._set_sel(t)
        tid = self._track_id(t)
        self._sel_lines.append("SL %d %d" % (tid, scene) if scene >= 0 else "SL %d" % tid)
        self._structure_checked = 0.0   # the new track's id goes out with the next structure

    def _versioned(self, ids):
        """the track list's version for these ids; a new version keeps its list for the commands that name it"""
        if ids != self._tv_ids:
            self._tv += 1
            self._tv_ids = ids
            self._snaps[self._tv] = list(self._tracks)
            for v in [v for v in self._snaps if v <= self._tv - 64]:
                del self._snaps[v]
        return self._tv

    def _caches(self):
        """the structure's and the notes' caches (structure.py), made on first use"""
        sc = getattr(self, "_scan", None)
        if sc is None:
            sc = self._scan = SongCache(self._log)
            self._notes_scan = NotesCache(sc, self._log)
        return sc

    def _build_structure(self):
        """L, TV, TI, T, C, A, Q lines. The tracks and their clips come from the caches Live's listeners keep
        (structure.py): only what changed is read; the groups (Live reports no change of them) and the locators are
        read on every check, a few clips in full (the safety rotation)."""
        s = self._song
        sc = self._caches()
        verify = time.time() - getattr(self, "_verified_at", 0.0) >= STRUCTURE_EVERY
        if verify:   # first, so a difference it finds goes out with these lines
            self._verified_at = time.time()
            sc.verify(self._request_wave)
            for fid, path in sc.waves():   # lrhelper is asked again now and then (it may have restarted)
                self._request_wave(fid, path)
        sc.changed = False
        self._tracks = list(sc.tracks(s))
        groups = [(i, t) for i, (k, t) in enumerate(self._tracks) if k == "t" and sc.entry(t).foldable]
        ids = [self._track_id(t) for _, t in self._tracks]
        live = set(self._ptr(t) for _, t in self._tracks)
        for ptr in [p for p in self._ids if p not in live]:
            del self._ids[ptr]
        lines = ["L %.4f" % s.song_length, "TV %d" % self._versioned(ids)]
        for k in range(0, len(ids), 64):
            lines.append("TI %d %s" % (k, " ".join(str(i) for i in ids[k:k + 64])))
        for i, (kind, t) in enumerate(self._tracks):
            group = -1
            if kind == "t" and t.is_grouped:
                parent = t.group_track   # a fresh wrapper object on every access: compare with ==, not id()
                group = next((gi for gi, g in groups if g == parent), -1)
            lines.extend(sc.track_lines(i, kind, t, group, self._request_wave))
        for q in s.cue_points:
            lines.append("Q %.4f %s" % (q.time, _clean(q.name)))
        return lines

    def _request_wave(self, fid, path, block=0, again=False):
        """lrhelper computes the peaks of an audio file for the MPC (block 0: the clip views' 1/100 s maxima; else
        Simpler's min / max per block of frames). Repeated now and then: lrhelper may have restarted. again: lrhelper
        relayed the MPC's ask for a wave it does not have (it restarted since): at most every 3 s."""
        self._wave_req[fid] = (path, block)
        if time.time() - self._waves_requested.get(fid, 0) <= (3 if again else 30):
            return
        self._waves_requested[fid] = time.time()
        req = "wave %08x %d %s" % (fid, block, path) if block else "wave %08x %s" % (fid, path)
        if self._setup.send_wave(req, path):   # the file opened here, in Live: the helper needs no file permission
            return
        try:
            self._out.sendto(req.encode("utf-8", "replace"), ("127.0.0.1", WAVE_PORT))
        except OSError:
            pass

    def _notes_lines(self):
        """Notes of all MIDI tracks (the Overview previews them), per clip from the cache Live's notes listeners keep
        (structure.py); where Live has none, the selected track and its neighbours on every check, the others a few at
        a time in rotation, so a big Set never costs Live much at once."""
        sc = self._caches()
        sc.notes_changed = False
        try:
            recording = bool(self._song.record_mode)
        except Exception:  # noqa: BLE001
            recording = False
        return self._notes_scan.lines(self._tracks, self._index_of(self.mpc_track()), recording, NOTES_ROTATE)

    def _index_of(self, track):
        for i, (_, t) in enumerate(self._tracks):
            if t == track:
                return i
        return -1

    # ---- commands ----
    def _read_commands(self):
        """the MPC's commands in order; one that would begin a second undo step in this tick waits for the next tick
        (Live joins two steps begun in one tick: undosteps.py), and everything after it waits with it"""
        q = self._cmd_queue
        for _ in range(32):
            try:
                data, _addr = self._in.recvfrom(2048)
            except (BlockingIOError, OSError):
                break
            q.extend(data.decode("utf-8", "replace").splitlines())
        del q[:-512]   # an MPC flood never grows without bound
        self._coalesce_sel(q)
        while q:
            w = q[0].split()
            core = w[1:] if w and w[0].startswith("@") else w   # @<version>: see _run_command
            if core and self._waits(core):
                return
            q.pop(0)
            self._run_command(w)

    @staticmethod
    def _coalesce_sel(q):
        """a fast scroll sends a sel per track it passes: of sels waiting one after the other only the newest is done
        (the device page, mixer and pads follow the track the MPC shows now, not every track on the way). A command
        between two sels keeps the one before it (it may act on that track)"""
        def is_sel(line):
            w = line.split()
            core = w[1:] if w and w[0].startswith("@") else w
            return bool(core) and core[0] == "sel"
        k = len(q) - 2
        while k >= 0:
            if is_sel(q[k]) and is_sel(q[k + 1]):
                del q[k]
            k -= 1

    def _waits(self, w):
        """this command begins a Live undo step and this tick has already changed something"""
        j = getattr(self, "_journal", None)
        if j is None or not j.used:
            return False
        op = w[0]
        if op in ("undo", "redo", "xs_commit", "xs_cancel"):
            return True
        if op == "xs_put" and len(w) > 1:   # a tool's result: a write of its session's gesture
            return j.starts_step("gesture", ("xs", int(w[1]) if w[1].isdigit() else -1))
        plan = self._undo_plan(op, w)
        if plan is None or plan[0] == "hold":
            return False
        return j.starts_step(plan[0], plan[1] if plan[0] == "gesture" else None)

    # commands that name tracks by index (resolved in the track list of the version the MPC named)
    TRACK_OPS = frozenset(("sel", "fold", "clip_move", "clip_new", "clip_audio", "notes_add", "clip_dup",
                           "clip_delete", "clip_split", "section_dup", "clip_edit", "track_add", "track_dup",
                           "track_delete", "track_color", "clip_color", "clip_region", "clip_clear", "clip_loop",
                           "clip_loop_region", "io", "monitor", "clip_mute", "clip_paste", "mute", "solo", "arm",
                           "warp_add", "warp_del", "warp_move", "quantize", "pr_open", "rec_take", "mxv", "mxg",
                           "gw", "gbox", "gl", "gr", "gst", "gsel", "gcnew", "gcdel", "gcerase", "gcdup", "gcmove", "gcset",
                           "xs_begin", "clip_s2a", "clip_a2s"))

    def _run_command(self, w):
        """one command line: "@<version> op ..." is resolved in that version's track list (without
        the prefix: in the current one); a command that cannot be done is answered with CX"""
        line = " ".join(w)
        tracks = None
        if w and w[0].startswith("@"):
            try:
                tracks = self._snaps.get(int(w[0][1:]))
            except ValueError:
                pass
            w = w[1:]
            if not w:
                return
            if tracks is None and w[0] in self.TRACK_OPS:   # a version this script never sent (it restarted)
                self._send(["CX %s stale" % w[0]])
                self._structure_sent = 0.0
                return
        current = self._tracks
        if tracks is not None:
            self._tracks = tracks
        try:
            if self._xs_holds(w, line):
                return
            self._command(w)
        except Exception as e:  # noqa: BLE001
            gone = isinstance(e, (AttributeError, RuntimeError)) and any(t == None for _, t in self._tracks)  # noqa: E711
            self._send(["CX %s %s" % (w[0], "gone" if gone else "failed")])
            self._log("command %r failed: %r" % (" ".join(w), e))
        finally:
            if self._tracks is tracks:
                self._tracks = current

    # Live's song position and its selection (Live 12.4.16): a current_song_time written while Live is stopped is
    # applied after the tick, and ~0.1 s later Live moves its selected track to the topmost track with a clip at that
    # time (other control surfaces react: an auto-arming one moves its arm). Putting the selection back in the same
    # tick cannot work (the move comes later); later it needs two writes (Live ignores selecting the track it still
    # counts as selected) and the other surfaces react twice. start_time (Live's insert marker, where its Play starts)
    # and current_song_time while playing move nothing. So the script plays and places the stopped playhead through
    # start_time, and writes the position while stopped only where nothing else can do it (a locator, _cue_tick).
    #
    # The song has no end (Live just extends the grid; Live 12.4): Live refuses start_time and a stopped current_song_time past song_length, but
    # song.jump_by takes the position anywhere, as a click past the end in Live does, and Live then grows song_length
    # to 32 beats past it. No clip lies past the song's end, so Live's selection stays. Playing, a position
    # write goes anywhere. So past the end: the position first, Live's insert marker (and Play) in a later tick
    # (_reach_tick), with no sound before it.
    def _play_from(self, beats):
        """play from `beats` as a click there and Live's Play do: Live's insert marker (start_time) and
        start_playing; past the song's end the position goes there first (_reach); already
        playing: a jump"""
        s = self._song
        self._stopped_at = self._cue_return = None
        if s.is_playing:
            if abs(s.current_song_time - beats) > 1e-6:
                self._write_pos("play_at", "current_song_time", beats)
            return
        if beats > s.song_length:
            self._reach("play_at", beats, True)
        elif self._write_pos("play_at", "start_time", beats):
            s.start_playing()
            self._start_wait_begin()

    def _set_pos(self, beats):
        """the MPC's playhead: playing, a jump; stopped, Live's insert marker (Live's Play starts there, as after a
        click), and the MPC is told that position until Live's own position or marker changes (_shown_pos); past the
        song's end, Live's position and then its insert marker (_reach)"""
        s = self._song
        self._cue_return = None
        if s.is_playing:
            self._stopped_at = None
            self._write_pos("pos", "current_song_time", beats)
            return
        if beats > s.song_length:
            self._stopped_at = None
            self._reach("pos", beats, False)
        elif self._write_pos("pos", "start_time", beats):
            self._stopped_at = (beats, s.current_song_time, s.start_time)

    def _reach(self, op, beats, play):
        """stopped, past the song's end: Live's position goes there (jump_by: Live takes it after the tick and grows
        the song); its insert marker, and Play, follow once the song reaches it (_reach_tick)"""
        s = self._song
        s.jump_by(beats - s.current_song_time)
        self._reach_to = dict(op=op, beats=beats, play=play, t=time.time(), at=s.current_song_time, tries=1)

    def _reach_tick(self, now):
        k = getattr(self, "_reach_to", None)
        if k is None:
            return
        s = self._song
        if s.is_playing:   # Live started meanwhile (its own Play): that is where it plays
            self._reach_to = None
            return
        if s.song_length >= k["beats"]:
            self._reach_to = None
            self._own_pos_t = time.time()
            if self._write_pos(k["op"], "start_time", k["beats"]):
                if k["play"]:
                    s.start_playing()
                    self._start_wait_begin()
                elif abs(s.current_song_time - k["beats"]) > 1e-6:   # the MPC shows its playhead (_shown_pos)
                    self._stopped_at = (k["beats"], s.current_song_time, s.start_time)
        elif abs(s.current_song_time - k["at"]) > 1e-6 and k["tries"] < 3:
            # Live took a jump, short of the target: the position it was taken from had not settled (right after
            # a stop, e.g. 900 -> 885.6); once more from where Live is now
            s.jump_by(k["beats"] - s.current_song_time)
            k["at"], k["tries"] = s.current_song_time, k["tries"] + 1
        elif now - k["t"] > 2.0:   # Live did not take the position
            self._reach_to = None
            self._send(["CX %s end" % k["op"]])

    def _write_pos(self, op, field, beats):
        """song.<field> = beats; should Live refuse it, the MPC is told (CX <op> end)"""
        try:
            setattr(self._song, field, beats)
            return True
        except RuntimeError:
            self._send(["CX %s end" % op])
            return False

    def _shown_pos(self):
        """the position the S line reports: Live's, or the stopped playhead the MPC set while Live's is unchanged
        (also a locator the MPC added while playing, once Live stopped: Live's Play starts there, _cue_tick)"""
        s = self._song
        ret = getattr(self, "_cue_return", None)
        if ret is not None and not s.is_playing:
            self._cue_return = None
            if abs(s.start_time - ret) < 1e-6:
                self._stopped_at = (ret, s.current_song_time, s.start_time)
        at = getattr(self, "_stopped_at", None)
        if at is not None:
            if not s.is_playing and abs(s.current_song_time - at[1]) < 1e-6 and abs(s.start_time - at[2]) < 1e-6:
                return at[0]
            self._stopped_at = None
        return s.current_song_time

    POS_OPS = frozenset(("pos", "play_at", "play_start", "continue", "cue_add", "next_cue", "prev_cue", "rec_take", "rec_auto",
                         "undo", "redo", "play"))

    def _command(self, w):
        if not w:
            return
        self._last_cmd = time.time()   # the MPC is there (the MPC sends "pads 1" every 2 s at least)
        op = w[0]
        if op in self.POS_OPS:   # the script moves Live's position: no Play of Live's own (_on_song_time)
            self._own_pos_t = time.time()
        if op in self.POS_OPS or op in ("show_live", "sel"):   # the MPC moves the position / Live's selection itself
            self._view_keep = None
        if op in ("undo", "redo"):   # named after the MPC step it undid, else "(in Live)" (undosteps.py)
            self._send(self._journal.run(op) if getattr(self, "_journal", None) else undosteps.Journal(self._song, self._log).run(op))
            self._structure_checked = 0.0
            return
        if op in XSessions.OPS:   # an extension tool's apply flow (xsession.py)
            self._send(self._xs.command(w))
            return
        if op == "ug":   # ug <control> 1|0: a Q-Link touched / let go on the MPC: its gesture lasts while held
            if getattr(self, "_journal", None):
                self._journal.hold(("q", w[1] if len(w) > 1 else "?"), len(w) > 2 and w[2] == "1")
            return
        if op in self.ARR_EDIT_OPS and getattr(self, "_view_depth", 0) == 0 and op != "pr_add":   # a note added: nothing moves
            # an arrangement edit (or a take's clip): Live's selection, detail clip and playhead stay the Mac's
            # (rec_take: the take moves the playhead to its start itself, as Live's Record does)
            return self._keeping_live_view(lambda: self._command(w), transport=op != "rec_take")
        plan = self._undo_plan(op, w) if getattr(self, "_journal", None) else None
        if plan is None:
            self._do(w)
        elif plan[0] == "gesture":
            _kind, key, extra, prefer, name = plan
            self._journal.gesture(key, lambda: self._do(w), extra=extra, prefer=prefer, name=name)
        elif plan[0] == "hold":
            self._do(w)
            self._journal.hold(plan[1], plan[2])
        else:
            _kind, name, extra, prefer, steps = plan
            if steps:
                self._journal.action(name, lambda mark: self._do(w, mark), extra=extra, prefer=prefer, steps=True)
            else:
                self._journal.action(name, lambda: self._do(w), extra=extra, prefer=prefer)

    # ---- an extension tool's session (xsession.py): one undo step of its own ----
    def _xs_holds(self, w, line):
        """while a tool's result is in Live and not yet applied, a command that would make an undo step of its own
        waits for the session's end (the MPC is told and asks Apply / Discard), so the session stays one step"""
        xs = getattr(self, "_xs", None)
        if xs is None or (xs.s is None and xs.ending is None) or not w or w[0] in XSessions.OPS:
            return False
        op = w[0]
        if op == "ug":   # a Q-Link's touch: no step of its own (the tool's Q-Links touch too)
            return False
        if op in ("undo", "redo"):
            step = True
        elif getattr(self, "_journal", None) is None:
            step = False
        else:
            plan = self._undo_plan(op, w)
            step = plan is not None and plan[0] != "hold"
        return xs.holds(line, step)

    def _requeue(self, lines):
        """commands held during a tool's session: done next, in their order"""
        if lines:
            self._cmd_queue[0:0] = list(lines)

    def _set_key_lines(self, now):
        """SK <key> <previous key|->: the open Set's identity for the MPC's extension state (kept on the MPC per Set,
        never in the Set): a hash of its file; an unsaved Set a key of its own until it is saved (then the previous
        key names where its state was). Sent on change and every few seconds."""
        try:
            path = getattr(self._song, "file_path", "") or ""
        except Exception:  # noqa: BLE001
            path = ""
        if not hasattr(self, "_sk_untitled"):
            import random
            self._sk_untitled = "u%012x" % random.getrandbits(48)
            self._sk, self._sk_prev, self._sk_t = None, "-", 0.0
        if path:
            h = 0xcbf29ce484222325
            for b in path.encode("utf-8", "replace"):
                h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
            key = "%016x" % h
        else:
            key = self._sk_untitled
        if key != self._sk:
            self._sk_prev = self._sk or "-"   # a Save As or a first save: the state moves with the Set
            self._sk = key
        elif now - self._sk_t < STRUCTURE_RESEND:
            return []
        self._sk_t = now
        return ["SK %s %s" % (key, self._sk_prev)]

    # ---- undo: which commands are one named step of Live's (undosteps.py) ----
    # Not a step: transport, selection, view, streams and listings, launching, and settings Live keeps out of its
    # undo history (arm, solo, metronome, monitoring, punch, follow); still sealed apart when
    # they are an action, so they never join a neighbour's step.
    NO_STEP = frozenset(("record", "overdub", "play", "play_at", "play_start", "continue", "pos", "metronome", "autoarm",
                         "reenable", "next_cue", "prev_cue", "select", "fold", "view", "back_to_arranger", "clip_select",
                         "follow", "punch_in", "punch_out", "rec_quant", "link", "scale_mode", "ae", "pr_open", "pr_close",
                         "xb", "xd", "mxget", "br_on", "br_list", "br_preview", "br_search", "br_swap", "br_vol", "mixv", "mtr",
                         "pp_open", "pp_close", "pp_load",
                         "pads", "drum_scroll", "gw", "gbox", "gl", "gr", "gst", "gsa", "gsf", "gsel", "describe", "uq",
                         "uq_assign", "uq_clear", "dialog", "save", "rec_take", "rec_auto", "rec_auto_end", "monitor", "track_new", "cue_add",
                         "wave_need", "sel"))   # sel: the MPC's own selection, nothing of Live's Set changes

    def _tname(self, i):
        try:
            return _clean(self._tracks[int(i)][1].name)
        except (ValueError, IndexError, AttributeError):
            return "Track"

    def _arr_clip(self, ti, start):
        try:
            return next((c for c in self._tracks[int(ti)][1].arrangement_clips if abs(c.start_time - float(start)) < 1e-3), None)
        except (ValueError, IndexError, AttributeError):
            return None

    def _notes_reader(self, ti, start):
        """undosteps extra: the notes of one clip (an arrangement clip at start, or a Session clip at -(scene + 1))"""
        tn = self._tname(ti)

        def read():
            c = self._pr_clip_at(int(ti), float(start))
            return {("notes", int(ti), round(float(start), 3)): ("%s: Notes" % tn, undosteps.notes_value(c))} if c is not None else {}
        return read

    def _track_notes_reader(self, ti):
        """undosteps extra: the notes of every MIDI clip of a track in the arrangement (a take's step)"""
        tn = self._tname(ti)

        def read():
            t = self._tracks[ti][1]
            v = tuple((round(c.start_time, 3), undosteps.notes_value(c)) for c in t.arrangement_clips if c.is_midi_clip)
            return {("tracknotes", ti): ("%s: Notes" % tn, v)}
        return read

    def _stake_tick(self, now):
        """a Session take (gr): one journal entry once its slot has recorded (fixed length: when the length is done;
        else when Live stops recording it); a slot that never records ends it after a while (a scene made for it is
        still an entry, if one was made)"""
        k = getattr(self, "_stake", None)
        if k is None or getattr(self, "_journal", None) is None:
            return
        try:
            cs = list(k["track"].clip_slots)[k["slot"]]
            recording = cs.has_clip and cs.clip.is_recording
            waiting = cs.is_triggered
        except (IndexError, AttributeError, RuntimeError):   # the track or the slot went
            recording = waiting = False
        if recording:
            k["seen"] = True
            return
        if not k["seen"] and (waiting or now - k["t"] < 2.0) and now - k["t"] < 120.0:
            return
        self._stake = None
        ti = self._index_of(k["track"])
        self._journal.record("%s: Recording" % self._tname(ti), k["snaps"][0], k["extra"])

    def _mpc_silent(self):
        """the MPC went silent (4 s without a command; the MPC sends "pads 1" every 2 s at least): an automation pass ends
        (it gives every arm back, the pads' own one too, taken off next), its open gestures end, the pads' implicit arm
        goes"""
        self._last_cmd = 0
        try:
            self._auto_end("MPC silent")
        except Exception as e:  # noqa: BLE001
            self._log("automation pass: %r" % (e,))
        try:
            self._pads.set_on(self._song, False, None)
        except Exception as e:  # noqa: BLE001
            self._log("pads off: %r" % (e,))
        try:
            self._journal.held.clear()
            self._journal.close()
            self._mixer.end_gestures()
            self._devpage.end_gestures()
            self._userq.end_gestures()
        except Exception as e:  # noqa: BLE001
            self._log("ending gestures: %r" % (e,))

    def _auto_on(self):
        a = getattr(self, "_auto", None)
        return a is not None and a.active

    def _auto_tick(self):
        """an automation pass, every tick: its end (AutoPass.tick), Live's undo past a pass's inputs (AutoPass.watch),
        its lines to the MPC"""
        a = getattr(self, "_auto", None)
        if a is None:
            return
        try:
            was = a.active
            a.tick(self._song)
            if was and not a.active:
                self._auto_ended()
        except Exception as e:  # noqa: BLE001
            self._log("automation pass failed: %r" % (e,))
            self._auto_end("error")
        ra = self._auto.lines() if getattr(self, "_auto", None) is not None else []
        if ra:
            self._send(ra)

    def _auto_end(self, why):
        """an automation pass ends now: punch out, every input and setting given back (one tick); its undo entry"""
        if self._auto_on():
            self._auto.end(self._song, why)
            self._auto_ended()

    def _auto_ended(self):
        """the pass is over: Live's recording is one named MPC undo entry, a blind one (undosteps.Journal.blind): Live's
        arrangement automation and clip envelopes cannot be read, the values at the playhead after an undo say nothing
        reliable. (Live commits the recording after the inputs came back: the latest step is the recording.)"""
        started, self._auto_before = getattr(self, "_auto_before", None), None
        j = getattr(self, "_journal", None)
        if j is None or not started:
            return
        try:   # Live's history: [inputs off] .. [inputs back] [the recording]: one Undo per Live step, past the pure
            ledger = self._auto.last   # input steps in the same direction (never a track left at No Input)
            if ledger is not None:
                tracks = [x["track"] for x in ledger["inputs"]]
                j.walked("Automation pass: inputs", [undosteps.track_routing(t) for t in tracks],
                         lambda undo: self._auto.watch(self._song))
            j.blind("Automation recording")
        except Exception as e:  # noqa: BLE001
            self._log("pass undo entry: %r" % (e,))

    def _pr_clip_at(self, ti, start):
        try:
            if start < 0:
                slot = self._tracks[ti][1].clip_slots[int(round(-start)) - 1]
                return slot.clip if slot.has_clip else None
            return self._arr_clip(ti, start)
        except (IndexError, AttributeError):
            return None

    @staticmethod
    def _param_reader(label, p):
        return undosteps.param(p, label)

    def _trk(self, i):
        """the track at index i of the MPC's list (None: none)"""
        try:
            return self._tracks[int(i)][1]
        except (ValueError, IndexError, TypeError):
            return None

    def _clips_of(self, *idx):
        """undosteps readers: the arrangement clips of these tracks"""
        return [undosteps.track_clips(t) for t in (self._trk(i) for i in idx) if t is not None]

    def _session_reader(self):
        def read():
            s = self._song
            slots = tuple(tuple((cs.clip.name, cs.clip.color & 0xFFFFFF) if cs.has_clip else None for cs in t.clip_slots)
                          for t in s.tracks if not t.is_foldable)
            scenes = tuple((sc.name, sc.color & 0xFFFFFF, round(getattr(sc, "tempo", 0) or 0, 2)) for sc in s.scenes)
            return {("slots",): ("Session clips", slots), ("scenelist",): ("Scenes", scenes)}
        return read

    @staticmethod
    def _pkey(p):
        return ("param", undosteps._ptr(p)) if p is not None else None

    def _undo_plan(self, op, w):
        """None (not a step), ("hold", control, on), ("gesture", key, extra, prefer, name) or
        ("action", name, extra, prefer, steps). extra: undosteps readers of what the step can change (None: the whole
        Set)"""
        if op in self.NO_STEP:
            return None
        n = len(w)
        s = self._song
        A = lambda name=None, extra=None, prefer=None, steps=False: ("action", name, extra, prefer, steps)   # noqa: E731
        G = lambda key, extra=None, prefer=None, name=None: ("gesture", key, extra, prefer, name)   # noqa: E731
        if op in ("mute", "solo", "arm") and n > 2:
            t = self._trk(w[1])
            return A("%s: %s %s" % (self._tname(w[1]), op.capitalize(), "on" if w[2] == "1" else "off"),
                     undosteps.track_attr(t, op, op.capitalize()) if t is not None else None)
        if op == "mxv" and n > 3:
            try:
                p = mixer_param(self._tracks[int(w[1])][1], w[2])
            except (ValueError, IndexError):
                p = None
            what = {"v": "Volume", "p": "Pan"}.get(w[2], w[2])
            if w[2][:1] == "s" and w[2][1:].isdigit():
                what = "Send %s" % chr(65 + int(w[2][1:]))
            label = "%s: %s" % (self._tname(w[1]), what)
            return G(("mx", w[1], w[2]), self._param_reader(label, p), self._pkey(p))
        if op == "mxg" and n > 3:
            return ("hold", ("mx", w[1], w[2]), w[3] == "1")
        if op in ("xp", "xpd") and n > 1:
            p = self._devpage.param_at(w[1])
            dev = getattr(getattr(p, "canonical_parent", None), "name", "") if p is not None else ""
            label = "%s: %s" % (_clean(dev), _clean(getattr(p, "name", ""))) if dev else _clean(getattr(p, "name", "Parameter"))
            return G(("xp", w[1]), self._param_reader(label, p), self._pkey(p))
        if op == "xpt" and n > 2:
            return ("hold", ("xp", w[1]), w[2] == "1")
        if op == "uq_turn" and n > 1:
            p, label = self._userq_param(w[1])
            return G(("uq", w[1]), self._param_reader(label, p), self._pkey(p))
        if op == "uq_touch" and n > 2:
            return ("hold", ("uq", w[1]), w[2] == "1")
        if op in ("pr_mod", "pr_add", "pr_del") and self._pr:
            ti, start = self._index_of(self._pr[0]), self._pr[1]   # the open clip's track, held as a track
            return G(("pr", ti, start), self._notes_reader(ti, start), ("notes", ti, round(start, 3)))
        if op == "quantize" and n > 2:
            return A("%s: Quantize" % self._tname(w[1]), self._notes_reader(w[1], w[2]), ("notes", int(w[1]), round(float(w[2]), 3)))
        if op in ("tempo", "tap"):
            return G(("tempo",), undosteps.song_value(s, "tempo"), ("tempo",))
        if op == "sig":
            return G(("sig",), undosteps.song_value(s, "sig"), ("sig",))
        if op in ("scale_root", "scale_name"):
            return G(("scale",), undosteps.song_value(s, "scale"), ("scale",))
        if op in ("loop", "loop_start", "loop_length"):
            return G(("loop",), undosteps.song_value(s, "loop"), ("loop",))
        if op in ("clip_region", "clip_loop_region") and n > 2:
            # one command per turn (the MPC sends a turn's result once the wheel or Q-Link rests): a discrete step
            # (Live does not keep a clip's loop and length changes made over several ticks in one step)
            return A("%s: Clip region" % self._tname(w[1]), self._clips_of(w[1]))
        if op == "warp_move" and n > 2:
            return G(("warp", w[1], w[2]), self._warp_reader(w[1], w[2]), name="%s: Warp marker moved" % self._tname(w[1]))
        if op in ("warp_add", "warp_del") and n > 2:
            return A("%s: Warp marker %s" % (self._tname(w[1]), "added" if op == "warp_add" else "deleted"), self._warp_reader(w[1], w[2]))
        if op == "xdel" and n > 1:   # Shift + Copy on the device page: one step, named after the device
            d = self._device_by_id(w[1])
            t = self.mpc_track()
            return A("%s: Delete %s" % (_clean(getattr(t, "name", "")), _clean(getattr(d, "name", "device"))),
                     undosteps.track_devices(t) if t is not None else None)
        if op == "ar" and n > 2:   # Erase + Q-Link: one step of its own, named after the parameter
            try:
                name = self._autom.reset_name(int(w[1]), int(w[2]), self._tracks)
                tab, pid = self._autom.param(int(w[1]), int(w[2]), self._tracks)
                p = tab.params[pid][0] if tab is not None else None
            except Exception:  # noqa: BLE001
                return None
            return A(name, self._param_reader(name, p) if p is not None else None)
        if op in ("xp", "xpd", "xpt", "uq_turn", "uq_touch", "mxv", "mxg"):
            return None   # malformed
        t = self._tname(w[1]) if n > 1 and w[1].lstrip("-").isdigit() else ""
        names = {"clip_dup": "%s: Duplicate clip", "clip_delete": "%s: Delete clip", "clip_split": "%s: Split clip",
                 "clip_move": "%s: Move clip", "clip_edit": "%s: Edit clip", "clip_new": "%s: New MIDI clip",
                 "clip_audio": "%s: New audio clip", "clip_clear": "%s: Clear notes", "clip_color": "%s: Clip colour",
                 "clip_loop": "%s: Clip loop", "track_color": "%s: Colour", "track_dup": "Duplicate %s",
                 "track_delete": "Delete %s", "notes_add": "%s: Notes added", "io": "%s: Routing"}
        if op in names:
            tr = self._trk(w[1]) if n > 1 else None
            if op in ("clip_clear", "notes_add") and n > 2:
                extra = [self._notes_reader(w[1], w[2])] + self._clips_of(w[1])
            elif op == "clip_move":   # its own track and the one it goes to
                extra = self._clips_of(w[1], w[4] if n > 4 else w[1])
            elif op.startswith("clip_"):
                extra = self._clips_of(w[1])
            elif op == "track_color" and tr is not None:
                extra = undosteps.track_color(tr)
            elif op in ("track_dup", "track_delete"):
                extra = undosteps.song_value(s, "tracks")
            elif op == "io" and tr is not None:
                extra = undosteps.track_routing(tr)
            else:
                extra = None
            return A(names[op] % t if "%s" in names[op] else names[op], extra)
        if op == "clip_mute" and n > 2:
            c = self._arr_clip(w[1], w[2])
            return A("%s: Clip %s" % (t, "activated" if c is not None and c.muted else "deactivated"), self._clips_of(w[1]))
        if op == "clip_s2a" and n > 3:
            return A("%s: Copy clip to the arrangement" % self._tname(w[3]), self._clips_of(w[3]))
        if op == "clip_a2s" and n > 4:
            return A("%s: Paste clip into the Session" % self._tname(w[3]), self._session_reader())
        if op == "clip_paste" and n > 3:
            return A("%s: Paste clip" % self._tname(w[3]), self._clips_of(w[3]))
        if op == "section_dup":
            return A("Copy clips after selection", self._clips_of(*range(len(self._tracks))))
        if op == "set_cue":
            return A("Locator", undosteps.song_value(s, "cues"))
        if op == "track_add":
            kind = w[1] if n > 1 else "midi"
            return A({"midi": "New MIDI track", "audio": "New audio track", "return": "New return track"}.get(kind, "New track"),
                     undosteps.song_value(s, "tracks"))
        mt = self.mpc_track()
        if op == "br_step" and self._browser.step_is_pp():
            return None   # a plug-in's own preset: presets.py makes its step when the preset is loaded (_pp_step)
        if op in ("br_load", "br_step"):
            return A(lambda: self._browser.loaded or ("Load" if op == "br_load" else "Preset"),
                     undosteps.track_devices(mt) if mt is not None else None)
        if op == "br_load_new":   # a new track and a load into it: two Live steps
            return A(lambda: self._browser.loaded or "Load", [undosteps.song_value(s, "tracks")] +
                     [undosteps.track_devices(x) for x in list(s.tracks)], steps=True)
        if op in ("xon", "xmv"):
            d = self._devpage.device_of(mt) if mt is not None else None
            rs = ([undosteps.track_devices(mt)] if mt is not None else []) + ([undosteps.device_params(d)] if d is not None else [])
            return A({"xon": None, "xmv": "Move device"}[op], rs or None)
        if op == "xo":
            return A(None)   # a device option: whatever it changes (the whole Set)
        if op in SESSION_COMMANDS:
            sn = {"gsdup": "Duplicate scene", "gsins": "Insert scene", "gscap": "Capture scene", "gsdel": "Delete scene",
                  "gsname": "Scene name", "gscol": "Scene colour", "gstempo": "Scene tempo", "gssig": "Scene signature",
                  "gcnew": "New clip", "gcdel": "Delete clip", "gcerase": "Clear notes", "gcdup": "Copy clip",
                  "gcmove": "Move clip", "gcset": "Clip settings"}
            return A("Session: %s" % sn.get(op, "edit"), self._session_reader())
        return A()   # anything else that edits: its own step, named by what it changed

    def _pp_step(self, name, run, readers, after_undo):
        """a plug-in preset's load (presets.py) as one undo step of its own; False: not in this tick (it already made
        a step, or an extension tool's session is open), the load waits for the next one"""
        j = getattr(self, "_journal", None)
        if j is None:
            run()
            return True
        xs = getattr(self, "_xs", None)
        if j.used or (xs is not None and (xs.s is not None or xs.ending is not None)):
            return False
        j.action(name, run, extra=readers, quiet=True, after_undo=after_undo)
        return True

    def _helper_file(self, line, path):
        """a request about a file to lrhelper: the file opened here, in Live, and handed over (macOS); else its path.
        On macOS never the path: the helper must not open files in Documents (a permission prompt); False: not sent
        (automation.py reads the Set itself then)"""
        if self._setup.send_wave(line, path):
            return True
        if sys.platform == "darwin":
            return False
        self._devpage._helper_send(line.encode("utf-8", "replace"))
        return True

    def _device_by_id(self, did):
        """the device the MPC's page names (its id: Live's object pointer), on the MPC's track; else None"""
        t = self.mpc_track()
        if t is None:
            return None
        found = []

        def walk(owner):
            for d in getattr(owner, "devices", []):
                if str(getattr(d, "_live_ptr", "")) == did:
                    found.append(d)
                for c in getattr(d, "chains", []) if getattr(d, "can_have_chains", False) else []:
                    walk(c)
        try:
            walk(t)
        except Exception:  # noqa: BLE001
            return None
        return found[0] if found else None

    def _userq_param(self, slot):
        try:
            ref = self._userq._slots[int(slot)] if self._userq._slots else None
            t, p, d = self._userq.resolve(self._tracks, ref) if ref else (None, None, None)
            if p is not None:
                return p, self._userq.name_of(t, p, d)
        except (ValueError, IndexError, AttributeError):
            pass
        return None, "Q-Link %s" % slot

    def _warp_reader(self, ti, start):
        tn = self._tname(ti)

        def read():
            c = self._arr_clip(ti, start)
            return {("warp", int(ti), round(float(start), 3)): ("%s: Warp markers" % tn, undosteps.warp_value(c))} if c is not None else {}
        return read

    def _do(self, w, mark=None):
        s, op = self._song, w[0]
        try:
            arg = float(w[1]) if len(w) > 1 else None
        except ValueError:   # a word, not a number (view names, track types)
            arg = None
        if op == "record":
            s.record_mode = bool(arg)
        elif op == "overdub":
            s.arrangement_overdub = bool(arg)
        elif op == "play":
            if arg:
                s.start_playing()
                self._start_wait_begin()
            else:   # also a start still waiting for Link's bar: Live drops it (and, stopped, goes back to 0)
                s.stop_playing()
                self._start_wait = None
                self._auto_end("stop")   # also a pass still waiting for Live's start
        elif op == "play_at":   # play_at <beats>: play from there (Live's insert marker and Play: _play_from)
            self._play_from(max(0.0, arg))
        elif op == "play_start":   # the MPC's Play Start: from the beginning of the song (jumps there while playing)
            self._play_from(0.0)
        elif op == "continue":
            s.continue_playing()
            self._start_wait_begin()
        elif op == "pos":
            self._set_pos(max(0.0, arg))
        elif op == "loop":
            s.loop = bool(arg)
        elif op == "loop_start":
            s.loop_start = max(0.0, arg)
        elif op == "loop_length":
            s.loop_length = max(1.0 / 64, arg)
        elif op == "metronome":
            s.metronome = bool(arg)
        elif op == "autoarm":
            s.session_automation_record = bool(arg)
        elif op == "reenable":
            s.re_enable_automation()
        elif op == "next_cue":
            s.jump_to_next_cue()
        elif op == "prev_cue":
            s.jump_to_prev_cue()
        elif op == "set_cue":
            s.set_or_delete_cue()
        elif op == "cue_add":   # cue_add <beat>: a locator there (the long-press menu)
            self._cue_add(max(0.0, arg))
        elif op == "sel":   # sel <track> [<follow>]: the MPC's selected track; follow 1 (Follow Live): Live's too
            i = int(arg)
            self._follow_live = len(w) > 2 and w[2] == "1"
            if getattr(self, "_devpage", None) is not None:
                self._devpage.follow = self._follow_live
            self._set_sel(self._tracks[i][1] if 0 <= i < len(self._tracks) else None)
        elif op == "show_live":   # the MPC's explicit "Show in Live": Live's selection goes to the MPC's track
            t = self.mpc_track()
            if t is not None and getattr(t, "is_visible", True):
                s.view.selected_track = t
        elif op == "take_live":   # the MPC's explicit "Take Live's track": the MPC selects Live's selected track
            self.mpc_select(s.view.selected_track)
        elif op == "fold":
            i = int(arg)
            if 0 <= i < len(self._tracks) and self._tracks[i][1].is_foldable:
                t = self._tracks[i][1]
                t.fold_state = int(w[2]) if len(w) > 2 else int(not t.fold_state)
        elif op == "view":
            import Live
            Live.Application.get_application().view.show_view(w[1] if len(w) > 1 else "Arranger")
        elif op == "back_to_arranger":
            s.back_to_arranger = False
        elif op == "clip_move":   # clip_move <track> <start> <new_start> [<new_track>]: duplicate + delete, one undo step
            src = self._tracks[int(w[1])][1]
            dst = self._tracks[int(w[4])][1] if len(w) > 4 else src
            old = next((c for c in src.arrangement_clips if abs(c.start_time - float(w[2])) < 1e-3), None)
            if old is not None:
                self._undo_begin()
                try:
                    dst.duplicate_clip_to_arrangement(old, max(0.0, float(w[3])))
                    src.delete_clip(old)
                finally:
                    self._undo_end()
        elif op == "track_new":   # track_new midi|audio [name]: appended after the last track, selected
            (s.create_midi_track if w[1] == "midi" else s.create_audio_track)(len(s.tracks))
            if len(w) > 2:
                s.tracks[-1].name = " ".join(w[2:])
            self.mpc_select(s.tracks[-1])
        elif op == "clip_new":    # clip_new <track> <start> <length>: empty MIDI clip in the arrangement
            self._tracks[int(w[1])][1].create_midi_clip(float(w[2]), float(w[3]))
        elif op == "clip_audio":   # clip_audio <track> <start> <file path>: place an audio file in the arrangement
            self._tracks[int(w[1])][1].create_audio_clip(" ".join(w[3:]), float(w[2]))
        elif op == "notes_add":    # notes_add <track> <clip start> <pitch> <start> <duration> [...]: velocity 100
            import Live
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            v = w[3:]
            if c is not None and len(v) >= 3:
                c.add_new_notes(tuple(Live.Clip.MidiNoteSpecification(pitch=int(v[k]), start_time=float(v[k + 1]),
                                                                        duration=float(v[k + 2]), velocity=100)
                                      for k in range(0, len(v) - 2, 3)))
        elif op in ("clip_dup", "clip_delete", "clip_split"):   # <track> <start> [<split at>]
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None:
                self._undo_begin()
                try:
                    if op == "clip_dup":
                        t.duplicate_clip_to_arrangement(c, c.end_time)   # right after itself, like Cmd+D
                    elif op == "clip_delete":
                        t.delete_clip(c)
                    else:
                        self._split(t, c, float(w[3]))
                finally:
                    self._undo_end()
        elif op == "section_dup":   # section_dup <a> <b> <tracks: i,j,... | all>: the time section again right after itself
            self._section_dup(float(w[1]), float(w[2]), w[3] if len(w) > 3 else "all")
        elif op == "clip_edit":   # clip_edit <track> <start> <new_track> <new_start> <keep_from> <keep_to> [<copy>]
            self._clip_edit(int(w[1]), float(w[2]), int(w[3]), float(w[4]), float(w[5]), float(w[6]),
                            len(w) > 7 and w[7] == "1")
        # A new track becomes the MPC's track (SL <id>: the MPC selects it once the structure has it), never Live's:
        # Live's selection stays where the person in Live has it. (TA <index> is sent as well.)
        elif op == "track_add" and len(w) > 1 and w[1] == "return":   # track_add return: a new return track (TA)
            self._keeping_live_selection(s.create_return_track)
            self.mpc_select(s.return_tracks[-1])
            self._send(["TA %d" % (len(s.tracks) + len(s.return_tracks) - 1)])
            self._structure_checked = 0.0
        elif op == "track_add":   # track_add midi|audio <after track>: a new track right after it (TA)
            at = self._new_track_index(int(w[2]) if len(w) > 2 else -1)
            self._keeping_live_selection(s.create_midi_track if w[1] == "midi" else s.create_audio_track, at)
            self.mpc_select(s.tracks[at])
            self._send(["TA %d" % at])
            self._structure_checked = 0.0
        elif op == "br_load_new":   # br_load_new <after track> <path> <name>: into a new track of the right kind (TA)
            kind = self._browser.track_kind(w[2], " ".join(w[3:])) if len(w) > 3 else None
            if kind is None:
                self._browser.load(w[2], " ".join(w[3:])) if len(w) > 3 else None   # says "Not found"
                return
            at = self._new_track_index(int(w[1]))
            self._keeping_live_selection(s.create_midi_track if kind == "midi" else s.create_audio_track, at)
            self.mpc_select(s.tracks[at])
            if mark is not None:
                mark()   # Live makes the load a step of its own: two steps, one MPC action (undosteps)
            self._browser.load(w[2], " ".join(w[3:]), track=s.tracks[at])
            self._send(["TA %d" % at])
            self._structure_checked = 0.0
        elif op == "track_dup":   # track_dup <track>
            i = int(arg)
            if 0 <= i < len(s.tracks):
                s.duplicate_track(i)
        elif op == "track_delete":   # track_delete <track>: a track (a group with its tracks) or a return track
            i = int(arg)
            if 0 <= i < len(s.tracks) and len(s.tracks) > 1:
                s.delete_track(i)
            elif len(s.tracks) <= i < len(s.tracks) + len(s.return_tracks):
                s.delete_return_track(i - len(s.tracks))
        elif op == "track_color":   # track_color <track> <rgb>: Live snaps it to its palette
            self._tracks[int(w[1])][1].color = int(w[2])
        elif op == "clip_color":   # clip_color <track> <start> <rgb>
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None:
                c.color = int(w[3])
        elif op == "clip_region":   # clip_region <track> <start> loop <a> <b> | start <a> | end <length>: the loop
            # brace (unlooped: the clip's start / end, which Live keeps there; its markers cannot be set then), the start
            # marker, or a looped clip's length in the arrangement (its end; a clip that is one loop keeps being one)
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None and w[3] == "start":
                sm = float(w[4])
                if c.looping and sm >= c.end_marker - 1e-6:   # Live refuses a start marker at or after the end marker,
                    c.end_marker = max(c.loop_end, sm + 1.0 / 16)   # which a looped clip does not use: it goes along
                c.start_marker = sm
            elif c is not None and w[3] == "loop":
                self._loop_region(t, c, float(w[4]), float(w[5]), "clip_region")
            elif c is not None and w[3] == "end" and c.looping:
                self._clip_edit(int(w[1]), c.start_time, int(w[1]), c.start_time, 0.0, max(1.0 / 16, float(w[4])))
        elif op == "clip_clear":   # clip_clear <track> <start>: Erase on a MIDI clip, its notes (one undo step)
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None and c.is_midi_clip:
                c.remove_notes_extended(0, 128, -1e6, 2e6)
        elif op in ("clip_loop", "clip_loop_region"):   # clip_loop <track> <start> <0|1>; clip_loop_region <track> <start> <ls> <le>
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None and op == "clip_loop":
                c.looping = w[3] == "1"
            elif c is not None:
                self._loop_region(t, c, float(w[3]), float(w[4]), "clip_loop_region")
        elif op == "sig":   # sig <numerator> <denominator>
            s.signature_numerator = max(1, min(99, int(w[1])))
            s.signature_denominator = int(w[2])
        elif op == "link":   # link <0|1>: Ableton Link
            s.is_ableton_link_enabled = bool(arg)   # Link Audio itself has no API: Settings > Link > Audio
        elif op == "io":   # io <track> it|ic|ot|oc <index>: routing of a track
            t = self._tracks[int(w[1])][1]
            avail, cur = {"it": ("available_input_routing_types", "input_routing_type"),
                          "ic": ("available_input_routing_channels", "input_routing_channel"),
                          "ot": ("available_output_routing_types", "output_routing_type"),
                          "oc": ("available_output_routing_channels", "output_routing_channel")}[w[2]]
            items = list(getattr(t, avail))
            k = int(w[3])
            if 0 <= k < len(items):
                setattr(t, cur, items[k])
        elif op == "monitor":   # monitor <track> <0 in | 1 auto | 2 off>
            self._tracks[int(w[1])][1].current_monitoring_state = int(w[2])
        elif op == "scale_root":   # scale_root <0-11>
            s.root_note = int(arg) % 12
        elif op == "scale_name":   # scale_name <name as in Live, e.g. Minor Pentatonic>
            s.scale_name = " ".join(w[1:])
        elif op == "scale_mode":   # scale_mode <0|1>: Live's Scale mode (piano roll highlighting, Push in key)
            s.scale_mode = bool(arg)
        elif op == "tempo":
            s.tempo = max(20.0, min(999.0, arg))
        elif op == "follow":
            s.view.follow_song = bool(arg)
        elif op == "punch_in":
            s.punch_in = bool(arg)
        elif op == "punch_out":
            s.punch_out = bool(arg)
        elif op == "rec_quant":   # rec_quant <0-8>: Live's Record Quantization (the MPC's Rec Quantize is Live's)
            s.midi_recording_quantization = max(0, min(8, int(arg)))
        elif op == "clip_mute":   # clip_mute <track> <start>: deactivate / activate (Live's 0 key)
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None:
                c.muted = not c.muted
        elif op == "clip_s2a":   # clip_s2a <track> <scene> <dst track> <position>: a Session clip into the arrangement
            self._session_to_arrangement(int(w[1]), int(w[2]), int(w[3]), float(w[4]))
        elif op == "clip_a2s":   # clip_a2s <track> <start> <dst track> <scene>: an arrangement clip into a Session slot
            self._arrangement_to_slot(int(w[1]), float(w[2]), int(w[3]), int(w[4]))
        elif op == "clip_paste":   # clip_paste <src track> <src start> <dst track> <position>: a copy, one undo step
            st = self._tracks[int(w[1])][1]
            c = next((x for x in st.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None:
                self._undo_begin()
                try:
                    self._tracks[int(w[3])][1].duplicate_clip_to_arrangement(c, max(0.0, float(w[4])))
                finally:
                    self._undo_end()
        elif op in ("mute", "solo", "arm"):   # mute|solo|arm <track> <0|1>
            t = self._tracks[int(w[1])][1]
            if op == "arm" and self._auto_on():   # inputs are off for the pass: no arm (the MPC refuses it too)
                return
            if op == "arm":   # what Live's Exclusive Arm does to the others is told to the MPC (AR, _arm_tick)
                others = [x for x in self._song.tracks if x != t and x.can_be_armed and x.arm]
                self._arm_seen = (t, int(w[2]), others, time.time())
            setattr(t, op, bool(int(w[2])))
            if op == "arm" and t.arm and getattr(self._song, "exclusive_arm", False):
                for x in others:   # Live's Exclusive Arm preference, applied as Live's own surfaces apply it (the
                    x.arm = False  # API's arm does not: _Framework's ChannelStripComponent disarms the others itself)
        elif op in ("warp_add", "warp_del", "warp_move"):   # <track> <clip start> <beat time> [<sample time> | <distance>]
            t = self._tracks[int(w[1])][1]
            c = next((x for x in t.arrangement_clips if abs(x.start_time - float(w[2])) < 1e-3), None)
            if c is not None and c.is_audio_clip and c.warping:
                bt = float(w[3])
                if op == "warp_add":   # where the audio is now: Live's own beat -> sample time
                    try:
                        st = c.beat_to_sample_time(bt) / c.sample_rate   # samples; a warp marker's are seconds
                    except Exception:  # noqa: BLE001 - an older Live: the MPC's estimate
                        st = float(w[4])
                    c.add_warp_marker(Live_WarpMarker(beat_time=bt, sample_time=st))
                elif op == "warp_del":
                    c.remove_warp_marker(bt)
                else:
                    c.move_warp_marker(bt, float(w[4]))
        elif op in ("uq", "uq_assign", "uq_clear", "uq_turn", "uq_touch"):   # user Q-Links (userq.py)
            self._userq.command(s, self._tracks, getattr(self, "_last_param", None), op, w)
            if op == "uq_touch" and len(w) > 2 and w[2] == "1":   # its track's automation lane shows it
                p, _label = self._userq_param(w[1])
                if p is not None:
                    self._pin_param(self._owner_track(p), p, touched=False)
            if op in ("uq_turn", "uq_touch"):
                return   # the Q-Links send these often: no structure check
        elif op == "ae" and len(w) > 2:   # ae <track> <pid> <hash>: a saved curve the MPC shows (automation.py)
            self._send(self._autom.curve(int(w[1]), int(w[2]), self._tracks, s))
            return
        elif op == "xdel" and len(w) > 1:   # xdel <device id>: the MPC's device deleted (Shift + Copy on the device page)
            d = self._device_by_id(w[1])
            owner = getattr(d, "canonical_parent", None)
            if d is None or owner is None or not hasattr(owner, "delete_device"):
                self._send(["CX xdel gone"])
                return
            idx = next((i for i, x in enumerate(owner.devices) if x == d), -1)
            if idx < 0:
                self._send(["CX xdel gone"])
                return
            owner.delete_device(idx)
        elif op == "ar" and len(w) > 2:   # ar <track> <pid>: Erase + Q-Link, the parameter to its default
            self._autom.reset(int(w[1]), int(w[2]), self._tracks)
        elif op == "quantize":   # quantize <track> <clip start | -(scene + 1)> <grid 1-8> [<note id> ...]: TC
            self._quantize(int(w[1]), float(w[2]), int(w[3]), [int(x) for x in w[4:]])
        elif op.startswith("pr_"):
            self._pr_command(op, w)
        elif op in ("xp", "xpd", "xpt", "xb", "xo", "xd", "xon", "xrt", "xrc", "xmv"):   # device page
            self._devpage.command(op, w)
            if op == "xpt" and w[2] == "1":   # touched: the track's automation lane shows it
                self._pin_param(self._devpage.track(), self._devpage.param_at(w[1]))
            elif op in ("xp", "xpd") and len(w) > 1:   # turned without a touch (no touch sensed): touched as well
                self._turned_param(self._devpage.track(), self._devpage.param_at(w[1]))
            self._xpage_checked = 0.0
        elif op == "wave_need" and len(w) > 1:   # wave_need <file id>: lrhelper lacks peaks the MPC asked for
            try:
                fid = int(w[1], 16)
            except ValueError:
                fid = -1
            if fid in self._wave_req:
                self._request_wave(fid, *self._wave_req[fid], again=True)
            return
        elif op == "mxget":   # a Max device's panel package the MPC lacks (maxpanel.py)
            self._devpage.maxpanel_command(op, w)
            return
        elif op in GLOBAL_OPS:   # Tempo page, tap tempo, Live's dialogs
            self._global.command(s, op, w)
        elif op.startswith("br_") or op.startswith("pp_"):   # browser (no structure check: the wheel sends these often)
            self._browser.command(op, w)
            return
        elif op == "rec_auto" and len(w) > 1:   # rec_auto <start beats>: an automation pass (AutoPass, Shift + Overdub)
            if self._rec.take is not None:
                return self._send(["RX A take is recording"])
            j = getattr(self, "_journal", None)
            if j is not None:   # what came before is a step of its own; the pass's recording is Live's next
                j.close()
                j.seal()
            was = s.is_playing
            if self._auto.start(s, float(w[1]), self.mpc_track()):
                self._auto_before = j is not None
                if not was:
                    self._start_wait_begin()   # Live's Record starts the transport, on Link's bar
        elif op == "rec_auto_end":   # Shift + Overdub (or Rec) during the pass: punch out, playback goes on
            self._auto_end("punch out")
        elif op == "rec_take" and self._auto_on():
            self._rec._refuse("An automation pass is recording")
        elif op == "rec_take":   # recording; the take becomes one named undo step when it ends
            j = getattr(self, "_journal", None)
            if j is not None and len(w) > 1:   # what a take changes: the track's clips and their notes
                self._take_readers = [self._track_notes_reader(int(w[1]))] + self._clips_of(w[1])
                j.close()
                j.seal()
                self._take_before = j.read(self._take_readers)
            self._rec.command(s, [t for _, t in self._tracks], op, w)
            if self._rec.take is None:   # refused (RX): nothing changed
                self._take_before = None
            elif j is not None and len(w) > 1:   # the clip made for the take is a step of its own, before Live's take
                j.seal()
            if self._rec.take is not None:
                self._start_wait_begin()   # Live's Record starts the transport, on Link's bar
        elif op == "mtr":   # the meters the MPC shows (meters.py)
            self._meters.command(self._tracks, w)
        elif op in ("mixv", "mxv", "mxg"):   # mixer (mixer.py)
            self._mixer.command(self._tracks, op, w)
            if self._mixer.touched is not None:   # touched: the track's automation lane shows it
                self._pin_param(*self._mixer.touched)
                self._mixer.touched = None
            elif op == "mxv" and self._mixer.turned is not None:   # turned without a touch: touched as well
                self._turned_param(*self._mixer.turned)
            self._mixer.turned = None
        elif op in ("pads", "drum_scroll"):   # pads
            self._pads.command(s, op, w, self.mpc_track())
            self._pads_sent = None
        elif op in SESSION_COMMANDS:   # Session
            j = getattr(self, "_journal", None) if op == "gr" else None
            if j is not None:   # a Session take: one MPC step once the slot has recorded (_stake_tick)
                reader = self._session_reader()
                j.close()
                j.seal()
                before = j.snap(reader)
            self._session.command(s, self._tracks, op, w)
            if j is not None and self._session.select is not None and self._session.select[0] is not None:
                j.seal()   # a scene made for it is a step of its own, before Live's recording
                self._stake = dict(track=self._session.select[0], slot=self._session.select[1], extra=reader,
                                   snaps=[before, j.snap(reader)], t=time.time(), seen=False)
            if self._session.select is not None:   # an MPC action put its clip in another slot: the MPC goes there
                t, sc = self._session.select
                self._session.select = None
                if t is None:   # a scene: the MPC's track stays
                    self._sel_lines.append("SL %d %d" % (self._id_of(self.mpc_track()), sc))
                else:
                    self.mpc_select(t, sc)
            elif op == "gsel":
                self._set_sel(self._session.sel_track)
                if self._follow_live and self._session.sel_scene is not None:
                    s.view.selected_scene = self._session.sel_scene
        elif op == "describe" and devtools is not None:   # development only (devtools.py)
            devtools.describe(self)
        self._structure_checked = 0.0   # answer quickly after a change

    @staticmethod
    def _on_cue(s):
        """Live's playhead is on a locator (Set Locator would delete it)"""
        try:
            if s.is_cue_point_selected():
                return True
        except Exception:  # noqa: BLE001
            pass
        return any(abs(q.time - s.current_song_time) < 1e-3 for q in s.cue_points)

    # Live's Set Locator (set_or_delete_cue), in Live 12.4:
    # - playing: a locator at the playhead quantized down by Global Quantization (a bar: 7.5 -> 4), no jump; on an
    #   existing locator nothing happens. Live's insert marker stays: the API's Set leaves start_time, while Live's own
    #   Add Locator puts it on the new locator (pausing and playing again jumps to the newly created
    #   locator), so the script does that.
    # - stopped: at Live's song position (never at start_time), snapped to the nearest of Live's arrangement grid (zoom-
    #   dependent, e.g. 2 bars), a clip edge or a locator, and Live's position goes there. Snapped onto a
    #   locator, it deletes that one (not an undo step that brings it back). The position must be there first: a
    #   stopped position write, which moves Live's selection (put back), or past the song's end jump_by, which moves
    #   nothing. No route places a position silently: a start and stop in one tick does, but plays a moment of audio
    #   with Link off.
    CUE_SNAP_BARS = 4   # a locator this near (and no clip edge nearer) could be what Live's Set snaps onto: not done

    def _cue_add(self, beat):
        """A locator from the MPC's long-press menu, through Live's own Set Locator. It only adds,
        never deletes. Playing: at the playhead (Live's Set, never a jump), and Live's insert marker on it, so the next
        Play starts there. Stopped: at `beat`, which needs Live's position there, as a click there before Set in Live
        does; Live applies that write after the tick, so the Set follows in a later tick (_cue_tick), as its own undo
        step. Live's selection, which Live moves after a position write, is put back."""
        s = self._song
        self._reach_to = None
        if s.is_playing:
            self._cue = dict(beat=None, t=time.time(), sel=None)
            return
        if self._cue_near(beat) is not None:
            self._send(["CX cue_add near"])
            return
        sel = s.view.selected_track
        self._stopped_at = self._cue_return = None
        at = None
        if abs(s.current_song_time - beat) > 1e-6:
            if beat > s.song_length:
                at = s.current_song_time
                s.jump_by(beat - at)   # past the end: no clip there, Live's selection stays
            else:
                s.current_song_time = beat
        self._cue = dict(beat=beat, t=time.time(), sel=sel, at=at, tries=1)

    def _cue_near(self, beat):
        """the time of a locator Live's stopped Set at `beat` could snap onto (and delete): one within CUE_SNAP_BARS,
        with no clip edge nearer (Live snaps to the nearest grid line, clip edge or locator; its grid is not known)"""
        s = self._song
        if not len(s.cue_points):
            return None
        d, at = min((abs(q.time - beat), q.time) for q in s.cue_points)
        if d > self.CUE_SNAP_BARS * 4.0 * s.signature_numerator / s.signature_denominator:
            return None
        for t in s.tracks:
            try:
                clips = t.arrangement_clips
            except Exception:  # noqa: BLE001 - a group
                continue
            if any(abs(c.start_time - beat) < d - 1e-6 or abs(c.end_time - beat) < d - 1e-6 for c in clips):
                return None
        return at

    def _cue_tick(self, now):
        """the locator asked for (_cue_add), at the start of a tick (its undo step is the tick's first change); then,
        for up to a second, Live's selection back where it was if Live moved it after a position write"""
        k = getattr(self, "_cue", None)
        if k is None:
            return
        s = self._song
        if k.get("done"):
            self._restore_live_selection(k["sel"])
            if now - k["done"] > 1.0:
                self._cue = None
            return
        if k["beat"] is None and not s.is_playing:   # stopped before the Set
            self._cue = None
            return
        if k["beat"] is not None and (s.is_playing or abs(s.current_song_time - k["beat"]) > 1e-3):
            if s.is_playing or now - k["t"] > 2.0:   # Live started or did not take the position: no locator
                self._cue = None
            elif k.get("at") is not None and abs(s.current_song_time - k["at"]) > 1e-6 and k["tries"] < 3:
                s.jump_by(k["beat"] - s.current_song_time)   # a relative jump short of the beat (as in _reach_tick)
                k["at"], k["tries"] = s.current_song_time, k["tries"] + 1
            return
        before = [q.time for q in s.cue_points]
        self._own_pos_t = time.time()   # Live's Set moves its position to the locator
        if k["beat"] is not None and self._on_cue(s):
            self._send(["CX cue_add near"])
        else:
            j = getattr(self, "_journal", None)
            if j is not None:
                j.action("Locator", s.set_or_delete_cue)
            else:
                s.set_or_delete_cue()
        after = [q.time for q in s.cue_points]
        new = [t for t in after if not any(abs(t - b) < 1e-3 for b in before)]
        gone = [b for b in before if not any(abs(t - b) < 1e-3 for t in after)]
        if gone:   # Live's Set snapped onto a locator the guard did not see (a coarse grid)
            self._log("locator: Live's Set removed the one at %.3f" % gone[0])
            self._send(["CX cue_add snapped"])
        if new:   # Live's insert marker on it: its Play (and the MPC's, once stopped) starts at the new locator
            try:
                s.start_time = new[0]
                if s.is_playing:
                    self._cue_return = new[0]
            except RuntimeError:
                pass
        elif not gone and k["beat"] is None:
            self._send(["CX cue_add there"])   # playing, on a locator's bar: Live's Set adds nothing
        if k["sel"] is None:
            self._cue = None
        else:
            k["done"] = now
            self._restore_live_selection(k["sel"])

    def _restore_live_selection(self, before):
        """Live's selected track back to `before` after Live moved it by itself (a position written while stopped).
        Live ignores selecting the track it still counts as selected, so the selection passes another track first,
        in the same tick (one notification to other control surfaces)."""
        view = self._song.view
        try:
            if before is None or before == None or view.selected_track == before:   # noqa: E711
                return
            if not getattr(before, "is_visible", True):
                return
            view.selected_track = before
            if not view.selected_track == before:
                other = next((t for t in self._song.visible_tracks if not t == before), None)
                if other is not None:
                    view.selected_track = other
                    view.selected_track = before
        except Exception as e:  # noqa: BLE001
            self._log("live selection: %r" % (e,))

    def _keeping_live_selection(self, fn, *a):
        """fn(*a) (a track made for the MPC): Live selects a track it creates; its selection goes back to where the
        person in Live had it, in the same tick (the new track is the MPC's, by mpc_select)"""
        view = self._song.view
        before = view.selected_track
        try:
            return fn(*a)
        finally:
            try:
                if before is not None and not before == None and not view.selected_track == before:   # noqa: E711
                    view.selected_track = before
            except Exception:  # noqa: BLE001 - a hidden track (folded group) cannot be selected: Live keeps the new
                pass

    # Live's arrangement edits move what the person in Live has (Live 12.4.16):
    #   Track.duplicate_clip_to_arrangement: the song position goes to the new clip at once (stopped; playing it
    #     stays), and after the tick Live selects the new clip: the detail clip and its track (stopped or playing);
    #   create_midi_clip / create_audio_clip: after the tick the detail clip is cleared and (stopped) the position
    #     goes to the new clip;
    #   the insert marker never moves; Session slot edits (create_clip, duplicate_clip_to) move nothing.
    # Put back in the SAME tick, before Live applies its pending selection, the selection never moves: the stopped
    # position written back (it cancels the pending selection of a duplicate), the detail clip written back (it
    # cancels it too, also while playing, and selects that clip's track), then the selected track (passing another
    # track first when Live ignores selecting the one it still counts as selected). Other surfaces see no selection
    # change (one notification with the unchanged track), only, stopped, the position notified twice in the tick.
    # What Live still moves after the tick (a new clip's position, a cleared detail clip, a selection with no detail
    # clip to write back) is put back in the next tick it shows in (_view_tick): other surfaces see that change and
    # its return about one tick (~0.1 s) apart.
    ARR_EDIT_OPS = frozenset(("clip_move", "clip_new", "clip_audio", "clip_dup", "clip_split", "clip_paste",
                              "section_dup", "clip_edit", "pr_add", "rec_take", "clip_s2a"))
    VIEW_WINDOW = 0.6   # seconds after an edit in which Live's late moves are put back (within 0.15 s)

    def _live_view(self):
        s = self._song
        v = s.view
        return dict(sel=v.selected_track, detail=v.detail_clip, pos=s.current_song_time, start=s.start_time,
                    playing=s.is_playing, t=time.time())

    def _keeping_live_view(self, fn, transport=True):
        """fn() edits Live's arrangement for the MPC; afterwards Live's selected track and detail clip and (transport)
        its insert marker and stopped song position are as the person in Live had them. Nested: the outermost
        restores. transport False: a take, which places Live's position and insert marker itself."""
        depth = getattr(self, "_view_depth", 0)
        self._view_depth = depth + 1
        before = self._live_view() if depth == 0 else None
        try:
            return fn()
        finally:
            self._view_depth = depth
            if before is not None:
                before["transport"], before["restores"] = transport, 0
                try:
                    self._restore_live_view(before)
                except Exception as e:  # noqa: BLE001 - never worth failing the edit
                    self._log("live view: %r" % (e,))
                self._view_keep = before   # what Live moves after the tick goes back then (_view_tick)

    @staticmethod
    def _alive(x):
        return x is not None and not x == None   # noqa: E711 - a deleted Live object compares equal to None

    def _view_moved(self, k):
        """what of the Live view k Live has moved since (stopped position and insert marker only with k's transport)"""
        s = self._song
        v = s.view
        out = []
        if self._alive(k["sel"]) and not v.selected_track == k["sel"]:
            out.append("track")
        if self._alive(k["detail"]) and not v.detail_clip == k["detail"]:
            out.append("detail clip")
        if k["transport"] and not k["playing"] and not s.is_playing and abs(s.current_song_time - k["pos"]) > 1e-6:
            out.append("position")
        if k["transport"] and abs(s.start_time - k["start"]) > 1e-6:
            out.append("insert marker")
        return out

    def _restore_live_view(self, k):
        s = self._song
        v = s.view
        if k["transport"]:
            if not k["playing"] and not s.is_playing and abs(s.current_song_time - k["pos"]) > 1e-6:
                s.current_song_time = k["pos"]
            if abs(s.start_time - k["start"]) > 1e-6:
                try:
                    s.start_time = k["start"]
                except RuntimeError:   # past the song's end now: Live refuses it
                    pass
        if self._alive(k["detail"]):
            v.detail_clip = k["detail"]   # also when it reads unchanged: it replaces Live's pending selection
        self._restore_live_selection(k["sel"])

    def _view_tick(self, now):
        """the ticks after an edit (_keeping_live_view): what Live moved after the edit's tick goes back"""
        k = getattr(self, "_view_keep", None)
        if k is None:
            return
        if now - k["t"] > self.VIEW_WINDOW:
            self._view_keep = None
            return
        moved = self._view_moved(k)
        if moved and k["restores"] < 2:
            k["restores"] += 1
            self._log("live view: Live moved its %s after the edit; put back" % ", ".join(moved))
            self._restore_live_view(k)

    def _detached_line(self):
        """TD <id,id,...> | TD -: the tracks that left the arrangement (a Session clip plays there or was stopped there
        since Live's Back to Arrangement): Live greys their arrangement, the MPC's Song dims their lanes. Read only
        while Live's Back to Arrangement is lit (otherwise every track follows the arrangement)."""
        s = self._song
        if not s.back_to_arranger:
            return "TD -"
        ids = [str(self._id_of(t)) for t in s.tracks if getattr(t, "playing_slot_index", -1) != -1]
        return "TD %s" % (",".join(ids) if ids else "-")

    def _arm_tick(self, now):
        """AR <track> <0|1> [<name>|<name>...]: the MPC's arm (Shift + Rec, the Mixer's ring) as Live has it a tick
        later, with the tracks that are no longer armed: those Live's Exclusive Arm preference disarmed (song.exclusive_arm:
        the arm command applies it as Ableton's surfaces do; off, nothing else is disarmed)"""
        a = getattr(self, "_arm_seen", None)
        if a is None or now - a[3] < 0.05:
            return
        self._arm_seen = None
        t, want, armed_before = a[0], a[1], a[2]
        i = self._index_of(t)
        if i < 0:
            return
        off = [_clean(x.name).replace("|", "/") for x in armed_before if x is not None and not x.arm]
        self._send(["AR %d %d %s" % (i, int(t.arm), "|".join(off))])

    def _new_track_index(self, after):
        """where a new track goes: right after the track at display index `after` (after a group: after the whole
        group, as Live inserts); no track (-1), a return or the Main track: after the last track"""
        tracks = list(self._song.tracks)
        if not 0 <= after < len(tracks):
            return len(tracks)
        g = tracks[after]
        at = after + 1
        if g.is_foldable:   # past every track inside the group, nested groups too
            while at < len(tracks):
                parent, inside = tracks[at].group_track if tracks[at].is_grouped else None, False
                while parent is not None:
                    if parent == g:
                        inside = True
                        break
                    parent = parent.group_track if parent.is_grouped else None
                if not inside:
                    break
                at += 1
        return at

    def _park(self, length):
        """Start of free bars after every clip and the song end (room to cut and rebuild clips)."""
        s = self._song
        end = max((c.end_time for t in s.tracks if not t.is_foldable for c in t.arrangement_clips), default=0.0)
        return (int((max(end, s.song_length) + 2 * length) / 4.0) + 2) * 4.0

    def _undo_begin(self):
        """one undo step for what follows, nested calls inside it (a section of clip edits) included: Live does not
        nest undo steps (an inner end_undo_step closes the outer one), so only the outermost pair reaches Live"""
        self._undo_depth = getattr(self, "_undo_depth", 0) + 1
        if self._undo_depth == 1 and getattr(self, "_journal", None) is None:   # the journal makes the step itself
            self._song.begin_undo_step()

    def _undo_end(self):
        self._undo_depth = max(0, getattr(self, "_undo_depth", 0) - 1)
        if self._undo_depth == 0 and getattr(self, "_journal", None) is None:
            self._song.end_undo_step()

    def _section_dup(self, a, b, which):
        """Song's time selection + Copy: every clip part in [a, b) of the tracks copied to [b, 2b - a), as ONE
        undo step. Live's API cannot insert time, so the space after the section must be empty on those tracks:
        otherwise nothing happens (SD 0) and the MPC says so; nothing is ever overwritten."""
        span = b - a
        if span <= 0:
            return
        idx = range(len(self._tracks)) if which == "all" else [int(x) for x in which.split(",") if x.strip().isdigit()]
        targets = [(i, self._tracks[i][1]) for i in idx if 0 <= i < len(self._tracks) and self._tracks[i][0] == "t"
                   and not self._tracks[i][1].is_foldable]   # groups hold no clips of their own
        for _i, t in targets:
            if any(c.start_time < b + span - 1e-6 and c.end_time > b + 1e-6 for c in t.arrangement_clips):
                self._send(["SD 0"])
                return
        s = self._song
        self._undo_begin()
        try:
            for i, t in targets:
                for c in [c for c in t.arrangement_clips if c.start_time < b - 1e-6 and c.end_time > a + 1e-6]:
                    kf, kt = max(0.0, a - c.start_time), min(c.end_time, b) - c.start_time
                    self._clip_edit(i, c.start_time, i, c.start_time + kf + span, kf, kt, copy=True)
        finally:
            self._undo_end()
        self._send(["SD 1"])

    def _clip_edit(self, ti, start, new_ti, new_start, keep_from, keep_to, copy=False):
        """Move, shorten and/or lengthen an arrangement clip as ONE undo step. keep_from/keep_to: the part of the clip
        wanted, in beats relative to its current start (below 0 / beyond its length: the edges grow, as a drag of
        Live's clip edges does); new_start: where that part starts. copy: the original stays, a copy is edited.
        Nothing is ever rebuilt: shortening cuts the clip by overlapping copies of itself (Live's own truncation),
        lengthening moves its edges through Live's own fields (_grow), moving is Live's duplicate + delete, so the
        clip keeps every piece of its data (notes with all their extras and MPE, clip envelopes, groove, signature,
        launch settings, warp, fades, RAM / HiQ, gain, pitch)."""
        src = self._tracks[ti][1]
        dst = self._tracks[new_ti][1]
        clip = next((c for c in src.arrangement_clips if abs(c.start_time - start) < 1e-3), None)
        if clip is None:
            return
        length = clip.end_time - clip.start_time
        # a clip that is one loop (a new MIDI clip) stays one loop: its loop goes with its edges (Live would repeat the
        # loop past it, or cut the clip inside it)
        one, em_follows = self._one_loop(clip), abs(clip.end_marker - clip.loop_end) < 1e-3
        grow_left, grow_right = max(0.0, -keep_from), max(0.0, keep_to - length)
        if grow_left < 1e-6:
            grow_left = 0.0
        if grow_right < 1e-6:
            grow_right = 0.0
        if (grow_left or grow_right) and not self._can_grow(clip, grow_left, grow_right):
            self._send(["CX clip_edit sample"])   # unwarped audio: Live's edge stops where the sample does
            return
        keep_from = max(0.0, min(keep_from, length))
        keep_to = max(keep_from + 1.0 / 16, min(keep_to, length))
        trims = keep_from > 1e-6 or keep_to < length - 1e-6
        # An unwarped audio clip's markers are seconds and Live gives it its new length only after the tick:
        # it cannot be grown in free space and placed in the same step. It is placed first (Live's
        # duplicate, at its current length), then its markers move where it lands; so the room it grows into must be
        # free there (Live's drag would cut a clip in the way: refused instead, nothing changed).
        late = (grow_left or grow_right) and not clip.is_midi_clip and not clip.warping
        if late:
            a = max(0.0, new_start) + (keep_to - keep_from)
            b = a + grow_left + grow_right
            if any(not (c == clip and not copy) and c.start_time < b - 1e-6 and c.end_time > a + 1e-6
                   for c in dst.arrangement_clips):
                self._send(["CX clip_edit blocked"])
                return
        self._undo_begin()
        try:
            parked = False
            if copy:   # edit a parked copy; the original is never touched
                park = self._park(length)
                src.duplicate_clip_to_arrangement(clip, park)
                clip, parked = next(c for c in src.arrangement_clips if abs(c.start_time - park) < 1e-3), True
            if trims:
                park = self._park(length)
                src.duplicate_clip_to_arrangement(clip, park)
                src.delete_clip(clip)
                clip, parked = next(c for c in src.arrangement_clips if abs(c.start_time - park) < 1e-3), True
                if keep_to < length - 1e-6:      # a copy starting at park+keep_to cuts the tail
                    src.duplicate_clip_to_arrangement(clip, park + keep_to)
                    tmp = next(c for c in src.arrangement_clips if abs(c.start_time - (park + keep_to)) < 1e-3)
                    src.delete_clip(tmp)
                    clip = next(c for c in src.arrangement_clips if abs(c.start_time - park) < 1e-3)
                if keep_from > 1e-6:             # a copy ending at park+keep_from cuts the head
                    src.duplicate_clip_to_arrangement(clip, park + keep_from - (clip.end_time - clip.start_time))
                    tmp = next(c for c in src.arrangement_clips
                               if abs(c.end_time - (park + keep_from)) < 1e-3 and c.start_time < park)
                    src.delete_clip(tmp)
                    clip = next(c for c in src.arrangement_clips if abs(c.start_time - (park + keep_from)) < 1e-3)
            if (grow_left or grow_right) and not late:
                cur = clip.end_time - clip.start_time
                reach = clip.start_time + cur + grow_left + grow_right
                if not parked and any(c is not clip and c.start_time < reach - 1e-6 and c.end_time > clip.end_time + 1e-6
                                      for c in src.arrangement_clips):
                    # Live will not let an edge grow into a neighbour: grow it in free space, then place it (a
                    # placement replaces what it covers, as Live's own drag over a clip does)
                    park = self._park(cur + grow_left + grow_right)
                    src.duplicate_clip_to_arrangement(clip, park)
                    src.delete_clip(clip)
                    clip = next(c for c in src.arrangement_clips if abs(c.start_time - park) < 1e-3)
                if not self._grow(clip, grow_left, grow_right):
                    self._send(["CX clip_edit refused"])
            if src is not dst or abs(clip.start_time - max(0.0, new_start)) > 1e-6:
                k = self._seconds_per_beat(clip)
                dst.duplicate_clip_to_arrangement(clip, max(0.0, new_start))
                src.delete_clip(clip)
                clip = next((c for c in dst.arrangement_clips if abs(c.start_time - max(0.0, new_start)) < 1e-3), None)
            else:
                k = self._seconds_per_beat(clip)
            if one and clip is not None and (trims or grow_left or grow_right):
                self._follow_loop(clip, em_follows)
            if late and clip is not None:   # the start marker back by left (the clip's start stays where it was placed,
                clip.loop_end = clip.loop_end + grow_right * k          # its audio where it was), the end on by right
                if grow_left:
                    clip.loop_start = clip.loop_start - grow_left * k
                if getattr(self, "_journal", None) is not None:
                    self._journal.settle = True   # the step's result is Live's after the tick: read it then
        finally:
            self._undo_end()

    @staticmethod
    def _one_loop(clip):
        """a looped clip that plays its loop exactly once: it starts at the loop's start and is as long as the loop (a
        new MIDI clip). Only clips whose markers are beats (MIDI, warped audio): an unwarped clip's are seconds."""
        if not clip.looping or not (clip.is_midi_clip or clip.warping):
            return False
        length = clip.end_time - clip.start_time
        return abs(clip.start_marker - clip.loop_start) < 1e-3 and abs(clip.loop_end - clip.loop_start - length) < 1e-3

    @staticmethod
    def _set_region(clip, ls, le, sm=None, em=None):
        """a looped clip's loop brace and markers in one go, in an order Live takes (Live 12.4.16): it refuses a loop
        start at or after the loop end and a start marker at or after the end marker (and the reverse), and a loop end
        set before the start marker moves the start marker into the loop. So the ends are widened first, the starts
        set, then the ends narrowed to their places: every step is valid and nothing is moved by Live."""
        sm = clip.start_marker if sm is None else sm
        em = clip.end_marker if em is None else em
        if le > clip.loop_end:
            clip.loop_end = le
        if em > clip.end_marker:
            clip.end_marker = em
        clip.loop_start = ls
        clip.start_marker = sm
        clip.loop_end = le
        clip.end_marker = em

    def _follow_loop(self, clip, em_follows):
        """after its length changed: a clip that was one loop is one loop of its new length (its loop from its start
        marker to its end); the end marker goes with the loop end when it was there"""
        sm, length = clip.start_marker, clip.end_time - clip.start_time
        le = sm + length
        em = le if em_follows or clip.end_marker <= sm + 1e-6 else clip.end_marker
        self._set_region(clip, sm, le, sm, em)

    def _loop_region(self, t, clip, a, b, op):
        """the loop brace of an arrangement clip at a..b (the MPC's Loop start / end, the Clip tab's loop). Unlooped,
        Live keeps the clip's start / end markers there and its end follows. Looped, a loop that ends past the clip's
        end lengthens the clip until its first pass is whole (Live leaves the clip as it is and only its first part
        would play): as far as the next clip allows (it is never overwritten); CX <op> blocked if that is short."""
        if not clip.looping:
            if b > clip.loop_end:   # moving right: the end first, so start < end at every step
                clip.loop_end = b
                clip.loop_start = a
            else:
                clip.loop_start = a
                clip.loop_end = b
            return
        if not (b - a > 1e-6):
            return
        self._set_region(clip, a, b)
        if not (clip.is_midi_clip or clip.warping):
            return
        need = clip.start_time + (clip.loop_end - clip.start_marker) - clip.end_time
        if need <= 1e-6:
            return
        nxt = min((x.start_time for x in t.arrangement_clips if x != clip and x.start_time >= clip.end_time - 1e-6),
                  default=None)
        grow = need if nxt is None else min(need, nxt - clip.end_time)
        if grow > 1e-6:
            self._grow(clip, 0.0, grow)
        if grow < need - 1e-6:
            self._send(["CX %s blocked" % op])

    @staticmethod
    def _seconds_per_beat(clip):
        """an unwarped audio clip keeps its markers in seconds: seconds per arrangement beat (else 1: beats)"""
        if clip.is_midi_clip or clip.warping:
            return 1.0
        beats = clip.end_time - clip.start_time
        return (clip.loop_end - clip.loop_start) / beats if beats > 1e-9 else 1.0

    def _can_grow(self, clip, left, right):
        """an unwarped audio clip's edges stop at the sample's start and end, as when dragged in Live (a MIDI clip or a
        warped one grows freely)"""
        if clip.is_midi_clip or clip.warping:
            return True
        k = self._seconds_per_beat(clip)
        sec = float(clip.sample_length) / clip.sample_rate if clip.sample_rate else 0.0
        return clip.loop_start - left * k >= -1e-6 and clip.loop_end + right * k <= sec + 1e-6

    def _grow(self, clip, left, right):
        """Lengthen an arrangement clip in place by `left` beats before its start content and `right` after its end,
        as a drag of its edges in Live does, through Live's own fields (Live 12.4.16):
          unlooped: loop_start / loop_end are the clip's start / end markers; the clip's start stays and its end
            follows them (end_time = start + end - start marker);
          looped: switching the loop off makes the clip as long as its markers, loop_end then sets its end marker
            and so its length; switching the loop back on keeps that length and gives back the loop brace; the end
            marker (hidden while looped) is put back. Then the start marker moves back by `left`.
        The clip's content shifts right by `left` (its start stays): the caller places it. False (and the clip as it
        was) if Live did not give the length (it never grows an edge into a neighbour)."""
        start, length = clip.start_time, clip.end_time - clip.start_time
        want = length + left + right
        if clip.looping:
            sm, em = clip.start_marker, clip.end_marker
            clip.looping = False
            clip.loop_end = clip.loop_start + want
            got = clip.end_time - start
            if abs(got - want) > 1e-3:
                clip.loop_end = clip.loop_start + length
            clip.looping = True
            clip.end_marker = em
            if abs(got - want) > 1e-3:
                clip.start_marker = sm
                return False
            if left:
                clip.start_marker = sm - left
            return True
        k = self._seconds_per_beat(clip)
        ls, le = clip.loop_start, clip.loop_end
        clip.loop_end = le + right * k
        if left:
            clip.loop_start = ls - left * k
        if abs((clip.end_time - start) - want) > (1e-3 if k == 1.0 else 2e-2):
            clip.loop_start = ls
            clip.loop_end = le
            return False
        return True

    def _session_to_arrangement(self, ti, scene, dti, pos):
        """a Session clip copied into the arrangement of track dti at pos, as Live's own duplicate does (Live's
        Track.duplicate_clip_to_arrangement takes Session clips too): the clip keeps all its data, and what it covers
        there is replaced, as a clip dragged there in Live does. One undo step."""
        src, dst = self._tracks[ti][1], self._tracks[dti][1]
        slots = list(src.clip_slots)
        if not (0 <= scene < len(slots)) or not slots[scene].has_clip:
            self._send(["CX clip_s2a gone"])
            return
        self._undo_begin()
        try:
            dst.duplicate_clip_to_arrangement(slots[scene].clip, max(0.0, pos))
        finally:
            self._undo_end()

    def _arrangement_to_slot(self, ti, start, dti, scene):
        """an arrangement clip copied into a Session slot (what is there is replaced). Live's API has no duplicate
        that way, so the clip is made again from its data: MIDI, an empty clip with every note (with its extras) and
        the same loop, markers, signature, name and colour; audio, a clip of the same file with its warping, warp
        markers, loop, markers, gain, pitch, name and colour. Clip envelopes and the groove are not in Live's API and
        stay behind. One undo step."""
        src, dst = self._tracks[ti][1], self._tracks[dti][1]
        clip = next((c for c in src.arrangement_clips if abs(c.start_time - start) < 1e-3), None)
        slots = list(dst.clip_slots)
        if clip is None or not (0 <= scene < len(slots)):
            self._send(["CX clip_a2s gone"])
            return
        cs = slots[scene]
        if clip.is_midi_clip != bool(getattr(dst, "has_midi_input", False)):
            self._send(["CX clip_a2s failed"])   # a MIDI clip goes to a MIDI track, audio to an audio track
            return
        self._undo_begin()
        try:
            if cs.has_clip:
                cs.delete_clip()
            if clip.is_midi_clip:
                cs.create_clip(max(1.0 / 16, clip.end_marker - min(clip.start_marker, clip.loop_start), clip.loop_end))
                new = cs.clip
                notes = list(clip.get_all_notes_extended()) if hasattr(clip, "get_all_notes_extended") else \
                    list(clip.get_notes_extended(0, 128, -100000.0, 200000.0))
                if notes:
                    new.add_new_notes(tuple(self._note_copy(n) for n in notes))
            else:
                cs.create_audio_clip(clip.file_path)
                new = cs.clip
                for k in ("warping", "warp_mode", "gain", "pitch_coarse", "pitch_fine", "ram_mode"):
                    try:
                        setattr(new, k, getattr(clip, k))
                    except Exception:  # noqa: BLE001 - a property this Live or clip does not have / take
                        pass
                if clip.warping:
                    for m in list(new.warp_markers):
                        try:
                            new.remove_warp_marker(m.beat_time)
                        except Exception:  # noqa: BLE001 - Live keeps its first and last marker
                            pass
                    for m in clip.warp_markers:
                        try:
                            new.add_warp_marker(Live_WarpMarker(beat_time=m.beat_time, sample_time=m.sample_time))
                        except Exception:  # noqa: BLE001 - already there
                            pass
            new.looping = clip.looping
            if clip.looping:
                self._set_region(new, clip.loop_start, clip.loop_end, clip.start_marker, clip.end_marker)
            else:
                new.looping = True   # the markers first (looped they are free of each other), then unlooped:
                self._set_region(new, clip.loop_start, clip.loop_end, clip.start_marker, clip.end_marker)
                new.looping = False
            for k in ("name", "color", "signature_numerator", "signature_denominator", "muted"):
                try:
                    setattr(new, k, getattr(clip, k))
                except Exception:  # noqa: BLE001
                    pass
        finally:
            self._undo_end()

    @staticmethod
    def _note_copy(n):
        kw = dict(pitch=n.pitch, start_time=n.start_time, duration=n.duration, velocity=n.velocity)
        for k in ("mute", "probability", "velocity_deviation", "release_velocity"):
            if hasattr(n, k):
                kw[k] = getattr(n, k)
        return Live.Clip.MidiNoteSpecification(**kw)

    def _split(self, t, clip, at):
        """Split an arrangement clip at song time `at` (the API has no split): copy it to free space, cut the
        original's tail at `at`, cut the copy's head by the same amount, move the copy to `at`."""
        s = self._song
        start, end = clip.start_time, clip.end_time
        if not (start + 1e-3 < at < end - 1e-3):
            return
        length = end - start
        last = max((c.end_time for x in s.tracks if not x.is_foldable for c in x.arrangement_clips), default=0.0)
        park = (int((max(last, s.song_length) + 2 * length) / 4.0) + 2) * 4.0
        t.duplicate_clip_to_arrangement(clip, park)
        copy = next(c for c in t.arrangement_clips if abs(c.start_time - park) < 1e-3)
        t.duplicate_clip_to_arrangement(clip, at)                      # cuts the original's tail at `at`
        t.delete_clip(next(c for c in t.arrangement_clips if abs(c.start_time - at) < 1e-3))
        cut = at - start                                               # a copy ending at park+cut cuts the head
        t.duplicate_clip_to_arrangement(copy, park + cut - length)
        t.delete_clip(next(c for c in t.arrangement_clips
                           if abs(c.end_time - (park + cut)) < 1e-3 and c.start_time < park))
        copy = next(c for c in t.arrangement_clips if abs(c.start_time - (park + cut)) < 1e-3)
        t.duplicate_clip_to_arrangement(copy, at)
        t.delete_clip(copy)

    # IO <track> <monitoring 0 in, 1 auto, 2 off; -1 none> <arm 0/1; -1 none>
    # IT|IC|OT|OC <current index> <name|name|...>: input / output routing types and channels of the selected track
    def _io_lines(self):
        t = self.mpc_track()
        if t is None:
            return ["IO -1 -1 -1"]
        ti = self._index_of(t)
        armable = getattr(t, "can_be_armed", False)   # Main and return tracks: no monitoring (the property raises)
        mon = int(t.current_monitoring_state) if armable else -1
        arm = int(t.arm) if armable else -1
        lines = ["IO %d %d %d" % (ti, mon, arm)]
        for tag, avail, cur in (("IT", "available_input_routing_types", "input_routing_type"),
                                ("IC", "available_input_routing_channels", "input_routing_channel"),
                                ("OT", "available_output_routing_types", "output_routing_type"),
                                ("OC", "available_output_routing_channels", "output_routing_channel")):
            try:
                items = list(getattr(t, avail))
                current = getattr(t, cur)
                names = [_clean(i.display_name).replace("|", "/") for i in items]
                idx = next((k for k, i in enumerate(items) if i.display_name == current.display_name), -1)
                lines.append("%s %d %s" % (tag, idx, "|".join(names)))
            except Exception:  # noqa: BLE001 - e.g. Main has no input
                lines.append("%s -1 " % tag)
        return lines

    # ---- piano roll: the one clip the MPC edits ----
    # PRB <track> <clip start> <loop start> <loop end> <start marker> <length> <looping>
    # PRN <id>:<pitch>:<start>:<duration>:<velocity>:<mute>:<chance>:<velocity range>:<release velocity> ...
    #     (clip time, beats; Live's Chance 0..1)                                              PRE
    # PRG <track> <clip start> <track id>   the open clip is gone (undone, deleted in Live, its track removed): it was
    #     there since it was opened, or it never came (PR_NEVER seconds); the MPC leaves it
    def _pr_clip(self):
        t, start = self._pr
        if t == None:   # noqa: E711 - the track was deleted
            return None
        try:
            if start < 0:   # a Session clip: start -(scene + 1)
                slot = t.clip_slots[int(round(-start)) - 1]
                return slot.clip if slot.has_clip and slot.clip.is_midi_clip else None
            e = self._caches().entry(t)   # the structure's clips (structure.py), where they are current
            if e is not None and e.current():
                return next((c.clip for c in e.clips if c.midi and abs(c.start - start) < 1e-3), None)
            return next((c for c in t.arrangement_clips if abs(c.start_time - start) < 1e-3 and c.is_midi_clip), None)
        except Exception:  # noqa: BLE001
            return None

    PR_PROPS = ("notes", "loop_start", "loop_end", "start_marker", "end_marker", "looping", "start_time", "end_time")

    def _pr_watch(self, c):
        """the open clip's listeners: its notes and region are read again only when Live reports a change (or where
        Live has no listener, on every check)"""
        w = getattr(self, "_prw", None)
        if w is not None and w["clip"] == c and not w["clip"] == None:   # noqa: E711
            return w
        if w is not None:
            w["watch"].clear()
        w = {"clip": c, "watch": Watch(), "dirty": True, "body": None, "region": None}

        def changed():
            w["dirty"] = True

        w["heard"] = all([w["watch"].add(c, p, changed) for p in self.PR_PROPS])
        self._prw = w
        return w

    def _pr_unwatch(self):
        w = getattr(self, "_prw", None)
        if w is not None:
            w["watch"].clear()
            self._prw = None

    PR_NEVER = 3.0   # s: a clip opened before it exists (a new clip a tool makes) that has not come by then is gone

    def _pr_tick(self, now):
        c = self._pr_clip()
        if c is None:
            self._pr_unwatch()
            if getattr(self, "_pr_seen", False) or now - getattr(self, "_pr_opened", now) > self.PR_NEVER:
                t = self._pr[0]
                ti = self._index_of(t) if not t == None else -1   # noqa: E711 - a deleted track
                line = ["PRG %d %.4f %d" % (ti, self._pr[1], self._id_of(t) if ti >= 0 else -1)]
                if line != self._pr_sent or now - self._pr_sent_at > STRUCTURE_RESEND:
                    self._pr_sent, self._pr_sent_at = line, now
                    self._send(line)
            return
        self._pr_seen = True
        w = self._pr_watch(c)
        if w["dirty"] or not w["heard"] or w["body"] is None:
            w["dirty"] = False   # before reading: a change during the read is read next time
            notes = sorted(c.get_notes_extended(0, 128, -10000.0, 100000.0), key=lambda n: (n.start_time, n.pitch))
            length = (c.end_time - c.start_time) if self._pr[1] >= 0 else (c.loop_end - c.loop_start if c.looping else c.end_marker - c.start_marker)
            w["region"] = "%.4f %.4f %.4f %.4f %d" % (c.loop_start, c.loop_end, c.start_marker, length, int(c.looping))
            body, chunk = [], []
            for n in notes:
                chunk.append("%d:%d:%.4f:%.4f:%d:%d:%.3f:%.1f:%.1f" % (
                    n.note_id, n.pitch, n.start_time, n.duration, int(n.velocity), int(n.mute),
                    getattr(n, "probability", 1.0), getattr(n, "velocity_deviation", 0.0), getattr(n, "release_velocity", 64.0)))
                if len(chunk) == 24:
                    body.append("PRN " + " ".join(chunk))
                    chunk = []
            if chunk:
                body.append("PRN " + " ".join(chunk))
            w["body"] = body
        # the clip as the MPC named it (track index now, start), and its track's id: the MPC takes only its own clip
        head = "PRB %d %.4f %s %d" % (self._index_of(self._pr[0]), self._pr[1], w["region"], self._id_of(self._pr[0]))
        lines = [head] + w["body"] + ["PRE"]
        if lines != self._pr_sent or now - self._pr_sent_at > STRUCTURE_RESEND:
            self._pr_sent, self._pr_sent_at = lines, now
            self._send(lines)

    # Live's grids by RecordingQuantization index (1 1/4 ... 8 1/32): the steps that make one grid, in beats
    QUANT_STEPS = {1: (1.0,), 2: (0.5,), 3: (1.0 / 3,), 4: (0.5, 1.0 / 3), 5: (0.25,), 6: (1.0 / 6,), 7: (0.25, 1.0 / 6),
                   8: (0.125,)}

    @classmethod
    def _quantized(cls, t, grid):
        """the nearest line of the grid (a combined grid: of either), as Live's quantize at 100 %"""
        return min((round(t / st) * st for st in cls.QUANT_STEPS[grid]), key=lambda q: abs(q - t))

    def _quantize(self, ti, start, grid, ids):
        """TC: Live's quantize at the MPC's record-quantize grid, 100 %, note starts. The whole clip through Live's own
        clip.quantize (an audio clip: its warp markers); only some notes (the piano roll's selection): Live's
        clip.quantize cannot be limited to them (it ignores Live's note selection), so the same grid rule is applied
        to them, in one undo step."""
        if not 0 <= ti < len(self._tracks) or grid not in self.QUANT_STEPS:
            return
        t = self._tracks[ti][1]
        try:
            if start < 0:
                slot = t.clip_slots[int(round(-start)) - 1]
                c = slot.clip if slot.has_clip else None
            else:
                c = next((x for x in t.arrangement_clips if abs(x.start_time - start) < 1e-3), None)
        except (IndexError, AttributeError):
            c = None
        if c is None:
            return
        self._undo_begin()
        try:
            if ids and c.is_midi_clip:
                notes = c.get_notes_by_id(tuple(ids))
                for n in notes:
                    n.start_time = max(0.0, self._quantized(n.start_time, grid))
                c.apply_note_modifications(notes)
            else:
                c.quantize(grid, 1.0)
        finally:
            self._undo_end()
        if self._pr and self._pr[0] == t and abs(self._pr[1] - start) < 1e-3:
            self._pr_checked = 0.0   # the piano roll shows it at once

    def _pr_command(self, op, w):
        s = self._song
        if op == "pr_open":      # pr_open <track> <clip start>; a Session clip: start -(scene + 1)
            i = int(w[1])
            if not 0 <= i < len(self._tracks):
                return
            self._pr, self._pr_sent, self._pr_checked = (self._tracks[i][1], float(w[2])), None, 0.0
            self._pr_seen, self._pr_opened = False, time.time()
            return
        if op == "pr_close":
            self._pr = None
            self._pr_unwatch()
            return
        c = self._pr_clip() if self._pr else None
        if c is None:
            return
        import Live
        self._undo_begin()
        try:
            if op == "pr_mod":   # pr_mod <id>:<pitch>:<start>:<duration>:<velocity> ...
                want = {}
                for item in w[1:]:
                    f = item.split(":")
                    want[int(f[0])] = (int(f[1]), float(f[2]), float(f[3]), float(f[4]))
                notes = c.get_notes_by_id(tuple(want))
                for n in notes:
                    p, st, du, ve = want[n.note_id]
                    n.pitch, n.start_time, n.duration, n.velocity = max(0, min(127, p)), max(0.0, st), max(1.0 / 64, du), max(1.0, min(127.0, ve))
                c.apply_note_modifications(notes)
            elif op == "pr_add":   # pr_add <pitch>:<start>:<duration>:<velocity> ...
                spec = []
                for item in w[1:]:
                    f = item.split(":")
                    spec.append(Live.Clip.MidiNoteSpecification(pitch=int(f[0]), start_time=float(f[1]), duration=float(f[2]),
                                                                velocity=float(f[3])))
                c.add_new_notes(tuple(spec))
            elif op == "pr_del":   # pr_del <id> ...
                c.remove_notes_by_id(tuple(int(x) for x in w[1:]))
        finally:
            self._undo_end()
        self._pr_checked = 0.0   # answer quickly

    # ---- automation (automation.py): a touched parameter is the one its track's lane shows ----
    def _pin_param(self, track, p, touched=True):
        """a parameter touched on the MPC (device page, Mixer, a Q-Link) or clicked in Live's window: Q-Link Edit takes
        it, and its track's automation lane shows it (AP). A hint for the display: it never stands in the way of the
        command that touched it."""
        if p is None or track is None:
            return False
        if touched:
            self._last_param = (track, p)   # the last touched parameter (Q-Link Edit)
        try:
            return self._autom.touched(track, p, self._index_of, self._song)
        except Exception as e:  # noqa: BLE001
            self._log("automation lane: %r" % (e,))
        return False

    def _turned_param(self, track, p):
        """a parameter turned from the MPC without a touch before it (a Q-Link whose touch was not sensed) is the
        touched one too, once per parameter: Q-Link Edit and Shift + Step Seq take it as they take a touched one"""
        last = getattr(self, "_last_param", None)
        if p is not None and track is not None and (last is None or last[1] != p):
            self._pin_param(track, p)

    def _owner_track(self, p):
        owner = getattr(p, "canonical_parent", None)
        for _ in range(12):   # device / mixer -> chain -> rack -> ... -> track
            if owner is None or any(t == owner for _k, t in self._tracks):
                return owner
            owner = getattr(owner, "canonical_parent", None)
        return None

    def _follow_live_param(self):
        """a parameter clicked in Live's window counts as touched (Q-Link Edit takes the last touched one)"""
        try:
            p = self._song.view.selected_parameter
        except Exception:  # noqa: BLE001
            return
        if p is None or p == self._live_sel_param:
            return
        self._live_sel_param = p
        owner = getattr(p, "canonical_parent", None)
        for _ in range(12):   # device / mixer -> chain -> rack -> ... -> track
            if owner is None or any(t == owner for _k, t in self._tracks):
                break
            owner = getattr(owner, "canonical_parent", None)
        if owner is not None and any(t == owner for _k, t in self._tracks):
            self._pin_param(owner, p)

    # ---- helpers ----
    @staticmethod
    def _read_host():
        """the MPC's address the installer wrote, "" while there is none"""
        try:
            with open(os.path.expanduser("~/.config/live-remote/mpc_host")) as f:
                return f.read().strip()
        except OSError:
            return ""

    def _log(self, msg):
        try:
            self._c.log_message("LiveRemote: " + msg)
        except Exception:  # noqa: BLE001
            pass
