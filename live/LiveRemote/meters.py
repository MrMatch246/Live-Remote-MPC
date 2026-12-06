# meters: the meters of the tracks the MPC shows, at Live's frame rate through Live's real-time channel.
#
# The script's own meters (track.output_meter_left / right, mixer.py's ML lines) can only go out once per script tick
# (~10 per second): on the MPC they stepped. Live renders meters for Push through its real-time channel instead: the
# headless Push2's real_time_mapper attaches a track's mixer device as a "meter" and Live writes its levels into the
# shared client file every frame (~50 per second) while a receiver takes part in the sync (lrhelper does, for the
# device images). lrhelper reads the attached meters there and sends them to the MPC in one small packet per frame
# (helper/core/lrh_meters.c); the script only attaches and detaches. Live's pool is METER_POOLSIZE (9): the MPC names
# the tracks it shows (mtr), at most that many.
#
# Command (from the MPC):
#   mtr <track> ...     the tracks whose meters the MPC shows now (script indices; none: no meters)
# For lrhelper, in rt_state (devpage.rt_state): one line per attached meter
#   meter <track> <channel id>      the track's current script index and its RTC_Meter_<uuid> object
# A track the pool has no room for, or a Live without the headless Push2, keeps the script's ML meters (the MPC
# prefers the real-time ones while they come).

POOL_FALLBACK = 9


def _key(t):
    """a track's identity across the script's track lists (each rebuild has new Python wrappers)"""
    return getattr(t, "_live_ptr", None) or id(t)


class RtMeters(object):
    def __init__(self, log):
        self._log = log
        self._want = []         # track objects, in the MPC's order
        self._att = {}          # key -> (track, channel id)
        self._mapper = None     # the mapper the attachments belong to
        self._failed = False    # logged once per mapper
        self._refused = {}      # key -> when the pool had no room for it (asked again 2 s later)

    def command(self, tracks, w):
        """mtr <i> ...: indices resolved in the track list the command was sent with"""
        want = []
        for x in w[1:]:
            try:
                i = int(x)
            except ValueError:
                continue
            if 0 <= i < len(tracks):
                t = tracks[i][1]
                if t is not None and all(_key(t) != _key(u) for u in want):
                    want.append(t)
        self._want = want

    def _detach(self, key):
        tr, ch = self._att.pop(key)
        if self._mapper is not None and ch:
            try:
                self._mapper.detach_channel(ch)
            except Exception:  # noqa: BLE001 - the channel went with its track
                pass

    def detach_all(self):
        for key in list(self._att):
            self._detach(key)

    def tick(self, mapper, tracks, now=0.0):
        """attach what the MPC shows and detach the rest; mapper: the headless Push2's real_time_mapper (or None).
        Returns the rt_state lines (track indices in the current track list)."""
        if mapper is not self._mapper:   # Push2 started again (or went): its attachments went with it
            self._att = {}
            self._mapper = mapper
            self._failed = False
        if mapper is None:
            return []
        index = {}
        for i, (_kind, t) in enumerate(tracks):
            index[_key(t)] = i
        want = [t for t in self._want if _key(t) in index]
        keys = set(_key(t) for t in want)
        for key in [k for k in self._att if k not in keys]:
            self._detach(key)
        try:
            pool = int(getattr(mapper, "METER_POOLSIZE", POOL_FALLBACK))
        except (TypeError, ValueError):
            pool = POOL_FALLBACK
        for t in want:
            if _key(t) in self._att or len(self._att) >= pool or now - self._refused.get(_key(t), -10.0) < 2.0:
                continue
            try:
                ch, _obj = mapper.attach_object(t.mixer_device, "meter")
            except Exception as e:  # noqa: BLE001
                ch = ""
                if not self._failed:
                    self._failed = True
                    self._log("real-time meter: %r" % (e,))
            if ch:
                self._att[_key(t)] = (t, ch)
                self._refused.pop(_key(t), None)
            else:   # no room (Push2 holds some): ML meters for this one
                self._refused[_key(t)] = now
        out = []
        for t in want:
            a = self._att.get(_key(t))
            if a is not None:
                out.append("meter %d %s" % (index[_key(t)], a[1]))
        return out
