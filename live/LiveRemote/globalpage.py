# globalpage: what Live Remote's Tempo page and Settings need from Live besides the transport line (Live's scales,
# the script's and Live's versions), tap tempo, and Live's own dialogs. Tempo, signature,
# metronome, punch, record quantization (rec_quant) and the scale itself are the main script's commands (tempo, sig,
# ...); the take's length and mode belong to the take (lrmpc's rec.c, recording.py's rec_take).
#
# Lines:
#   GS <name>|<name>|...        Live's scales in Live's order (every few seconds)
#   GV <script version> <Live version>
#   GD <buttons> <message>      a dialog Live shows and the script can see; newlines as "\n"; "GD 0" none
#   GB <label>|<label>|...      its buttons in press_current_dialog_button order (sent with GD)
#   GW saved <set name> | untitled | failed     the answer to "save"
# Commands:
#   tap                         Live's tap tempo
#   dialog <i>                  press button i of Live's current dialog
#   save                        save the Set (Live's own save, as File > Save Live Set; an untitled Set is refused:
#                               its Save As dialog would be modal on the Mac, where nobody may be)
#
# Saving: Live's API has no save. Live's own one is the licensing bridge's save_current_set (Live.Licensing, the
# object Live itself uses to save before a trial ends; one instance, found by type): it writes the Set like Cmd+S,
# Backup folder included, and needs no macOS permission. Keystrokes or menu clicks from outside would need
# Accessibility / Automation rights for Live or the helper, so they are not used.
#
# A modal dialog (Save changes? on quit) stops Live's script loop altogether: the script cannot see or answer it.
# lrmpc tells that case apart (state stops, the helper's hello goes on) and says so; see dialog.c.
import os
import zlib

import Live

OPS = ("tap", "dialog", "save")
RESEND = 5.0
DEFAULT_SCALES = ("Major", "Minor", "Dorian", "Mixolydian", "Lydian", "Phrygian", "Locrian", "Whole Tone",
                  "Half-whole Dim.", "Whole-half Dim.", "Minor Blues", "Minor Pentatonic", "Major Pentatonic",
                  "Harmonic Minor", "Harmonic Major", "Dorian #4", "Phrygian Dominant", "Melodic Minor",
                  "Lydian Augmented", "Lydian Dominant", "Super Locrian", "8-Tone Spanish", "Bhairav",
                  "Hungarian Minor", "Hirajoshi", "In-Sen", "Iwato", "Kumoi", "Pelog Selisir", "Pelog Tembung",
                  "Messiaen 3", "Messiaen 4", "Messiaen 5", "Messiaen 6", "Messiaen 7")


def _version():
    """which script Live runs, for the MPC's Settings: the version the installer wrote (the same as the MPC's own, in
    About), else (a copy made by hand) a checksum of the script's own files"""
    here, crc = os.path.dirname(os.path.abspath(__file__)), 0
    try:
        with open(os.path.join(here, "VERSION")) as f:
            v = f.read().strip()
        if v:
            return v.replace(" ", "_")
    except OSError:
        pass
    try:
        for name in sorted(os.listdir(here)):
            if name.endswith(".py"):
                with open(os.path.join(here, name), "rb") as f:
                    crc = zlib.crc32(f.read(), crc)
    except OSError:
        return "-"
    return "%08x" % (crc & 0xFFFFFFFF)


def dialog_buttons(message, count):
    """Live's API gives the number of buttons, not their labels: Live's dialogs, by kind, in Live's order"""
    if count <= 0:
        return []
    m = (message or "").lower()
    if count == 1:
        return ["OK"]
    if count == 2:
        return ["OK", "Cancel"]
    if count == 3 and "save" in m:   # verified on Live 12.4's quit question: 0 quits unsaved, 1 cancels, 2 saves
        return ["Don't Save", "Cancel", "Save"]
    if count == 3:
        return ["Yes", "No", "Cancel"]
    return ["%d" % (i + 1) for i in range(count)]


def _one_line(text):
    return (text or "").strip().replace("\r", "").replace("\t", " ").replace("\n", "\\n") or "-"


class GlobalPage(object):
    def __init__(self, log):
        self._log = log
        self._version = _version()
        self._sent_at = -RESEND
        self._out = []          # answers to commands, sent with the next lines
        self._bridge = None

    @staticmethod
    def _app():
        try:
            return Live.Application.get_application()
        except Exception:  # noqa: BLE001
            return None

    @staticmethod
    def scales():
        try:
            names = [str(x[0]) for x in Live.Song.get_all_scales_ordered()]
            return names or list(DEFAULT_SCALES)
        except Exception:  # noqa: BLE001 - before Live 12
            return list(DEFAULT_SCALES)

    # ---- lines ----
    def lines(self, song, now):
        out = self.dialog_lines() + self._out
        self._out = []
        if now - self._sent_at >= RESEND:
            self._sent_at = now
            out.append("GS " + "|".join(self.scales()))
            app = self._app()
            try:
                live = "%d.%d.%d" % (app.get_major_version(), app.get_minor_version(), app.get_bugfix_version())
            except Exception:  # noqa: BLE001
                live = "-"
            out.append("GV %s %s" % (self._version, live))
        return out

    def resend(self):
        self._sent_at = -RESEND

    def dialog_lines(self):
        app = self._app()
        try:
            n = int(app.current_dialog_button_count) if app is not None and int(app.open_dialog_count) > 0 else 0
            msg = app.current_dialog_message if n else ""
        except Exception:  # noqa: BLE001
            n, msg = 0, ""
        if not n:
            return ["GD 0"]
        return ["GD %d %s" % (n, _one_line(msg)), "GB " + "|".join(dialog_buttons(msg, n))]

    # ---- commands ----
    def command(self, song, op, w):
        arg = int(float(w[1])) if len(w) > 1 else None
        if op == "tap":
            song.tap_tempo()
        elif op == "dialog" and arg is not None:
            app = self._app()
            if app is not None and int(app.open_dialog_count) > 0 and 0 <= arg < int(app.current_dialog_button_count):
                app.press_current_dialog_button(arg)
        elif op == "save":
            self._out.append("GW " + self.save(song))

    def _licensing_bridge(self):
        """Live's one PythonLicensingBridge (it cannot be made from Python; Live made it at start)"""
        if self._bridge is None:
            import gc
            cls = getattr(getattr(Live, "Licensing", None), "PythonLicensingBridge", None)
            if cls is not None:
                self._bridge = next((o for o in gc.get_objects() if isinstance(o, cls)), None)
        return self._bridge

    def save(self, song):
        path = getattr(song, "file_path", "") or ""
        if not path:
            return "untitled"
        b = self._licensing_bridge()
        if b is None:
            return "failed"
        try:
            b.save_current_set()
        except Exception as e:  # noqa: BLE001
            self._log("save: %r" % (e,))
            return "failed"
        return "saved " + (os.path.splitext(os.path.basename(path))[0] or "-")
