# setupstatus: what the Live Remote installer needs from inside Live, and the file channel to the helper.
#
# Status: ~/.config/live-remote/live_status.json, written at start and every few seconds while Live runs (read-only
# facts, nothing in Live is changed): the script's version (VERSION, written by the installer), Live's version, the
# control surfaces Live has loaded (the stock Push2 one must be there with Live's real-time channel for the device
# pages), Link on, where the script sends the MPC's state. The installer's checks read it; its age tells whether Live
# and the script run.
#
# Waveforms: the helper computes the peaks of the audio files the MPC shows. On macOS a helper may not open files in
# Documents, Music or on another volume without the user's permission; Live has that access already. So the file is
# opened here, inside Live, and the open file is handed to the helper over a Unix socket (SCM_RIGHTS): the helper
# needs no file permission. Elsewhere (or when the channel is not there) the path goes over UDP.
import array
import json
import os
import sys
import time

STATUS = os.path.expanduser("~/.config/live-remote/live_status.json")
FILES_SOCK = os.path.expanduser("~/Library/Application Support/LiveRemote/files.sock")
EVERY = 5.0


def script_version():
    try:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "VERSION")) as f:
            return f.read().strip() or "dev"
    except OSError:
        return "dev"


class SetupStatus(object):
    def __init__(self, log):
        self._log = log
        self._written = 0.0
        self._version = script_version()
        self._sock = None
        self._fd_ok = sys.platform == "darwin" and hasattr(__import__("socket"), "SCM_RIGHTS")

    def tick(self, now, song, mpc_host):
        if now - self._written < EVERY:
            return
        self._written = now
        try:
            import Live
            app = Live.Application.get_application()
            surfaces = []
            push_rt = False
            for cs in app.control_surfaces:
                if cs is None:
                    continue
                name = type(cs).__name__
                surfaces.append(name)
                if name == "Push2":
                    push_rt = getattr(cs, "_real_time_mapper", None) is not None
            status = {
                "time": time.time(),
                "pid": os.getpid(),
                "script": self._version,
                "live": "%d.%d.%d" % (app.get_major_version(), app.get_minor_version(), app.get_bugfix_version()),
                "surfaces": surfaces,
                "push2_realtime": push_rt,
                "link": bool(song.is_ableton_link_enabled),
                "mpc_host": mpc_host,
            }
            os.makedirs(os.path.dirname(STATUS), exist_ok=True)
            with open(STATUS + ".tmp", "w") as f:
                json.dump(status, f)
            os.replace(STATUS + ".tmp", STATUS)
        except Exception as e:  # noqa: BLE001 - a status is never worth an error in Live
            self._log("status: %r" % (e,))

    def send_wave(self, request, path):
        """Hand the open file to the helper with its request line (a waveform, a saved Set to read: automation.py);
        False when it could not (send the path then)."""
        if not self._fd_ok or not os.path.exists(FILES_SOCK):
            return False
        import socket
        fd = -1
        try:
            fd = os.open(path, os.O_RDONLY)
            if self._sock is None:
                self._sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
                self._sock.setblocking(False)
            # sendmsg, not socket.send_fds: send_fds ignores its address argument (CPython 3.11)
            self._sock.sendmsg([request.encode("utf-8", "replace")],
                               [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", [fd]))], 0, FILES_SOCK)
            return True
        except OSError:
            return False
        finally:
            if fd >= 0:
                os.close(fd)   # the helper holds its own copy of the descriptor
