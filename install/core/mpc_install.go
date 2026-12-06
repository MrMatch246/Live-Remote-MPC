package main

import (
	"fmt"
	"os"
	"path"
	"sort"
	"strings"
	"time"
)

// What goes onto the MPC (payload/mpc):
//   bin/      lrmpc, lrlink, lrbt, lrwifi, lrmpc.sh  ->  /data/liveremote (the user's settings.conf, audio.conf and
//             bt.conf there are kept)
//   plugin/<TheGreatElemonade - VST - Live Remote>/...  ->  <drive>/VST2 Plugins/ (the launcher: load it as an
//             effect and switch Start on; plugins on the internal drive do not show in the MPC's browser)
// Files are written beside their place (.new), checked by SHA-256 and then moved over, so a broken transfer never
// leaves a broken file; a running Live Remote is restarted afterwards (the MPC app comes back when it is exited).

const pluginFolder = "TheGreatElemonade - VST - Live Remote"

// the files the installer owns in /data/liveremote (an uninstall removes these, and keeps the rest): the programs, and
// the development tools a development build adds (install/build.sh --dev, mpc/deploy.sh). An install removes the
// owned programs its payload does not have, so a release installed over a development build leaves none of them.
var mpcOwned = []string{"lrmpc", "lrlink", "lrbt", "lrwifi", "lrmpc.sh", "VERSION", "udprelay", "udpsend", "udpdump", "lrplay"}

type mpcInfo struct {
	Model    string
	Arch     string
	Drives   []string          // /media/<name> with a VST2 Plugins folder or room for one
	Plugin   string            // the drive the launcher is on
	Files    map[string]string // /data/liveremote/<name> -> sha256
	PlugSums map[string]string // plugin-relative -> sha256
	Version  string
	Running  bool   // the live-remote service
	AppOn    bool   // the MPC app (acvs)
	Lrlink   string // the last lines of lrlink's log
}

func mpcInspect(c *mpcConn) (*mpcInfo, error) {
	out, err := c.run(`echo "model=$(tr -d '\0' < /proc/device-tree/model)"
echo "arch=$(uname -m)"
echo "version=$(cat /data/liveremote/VERSION 2>/dev/null)"
echo "running=$(systemctl is-active live-remote 2>/dev/null)"
echo "app=$(systemctl is-active acvs 2>/dev/null)"
grep -E ' /media/[^ ]+ (exfat|vfat|ext4|ntfs|fuseblk) ' /proc/mounts | while read d m t r; do
  case "$m" in /media/az01-internal*|/media/acvs-content*) continue;; esac
  echo "drive=$m"
  [ -d "$m/VST2 Plugins/`+pluginFolder+`" ] && echo "plugin=$m"
done
cd /data/liveremote 2>/dev/null && for f in *; do [ -f "$f" ] && echo "file=$(sha256sum "$f")"; done
for m in $(grep -E ' /media/[^ ]+ ' /proc/mounts | cut -d' ' -f2); do
  p="$m/VST2 Plugins/`+pluginFolder+`"; [ -d "$p" ] || continue
  cd "$p" && find . -type f | while read f; do echo "plug=$(sha256sum "$f")"; done; break
done
[ -f /tmp/lrlink.log ] && tail -n 3 /tmp/lrlink.log | sed 's/^/lrlink=/'
true`, nil, 30*time.Second)
	if err != nil {
		return nil, err
	}
	in := &mpcInfo{Files: map[string]string{}, PlugSums: map[string]string{}}
	for _, l := range strings.Split(out, "\n") {
		k, v, ok := strings.Cut(l, "=")
		if !ok {
			continue
		}
		switch k {
		case "model":
			in.Model = strings.TrimSpace(v)
		case "arch":
			in.Arch = v
		case "version":
			in.Version = v
		case "running":
			in.Running = v == "active"
		case "app":
			in.AppOn = v == "active"
		case "drive":
			in.Drives = append(in.Drives, v)
		case "plugin":
			in.Plugin = v
		case "file": // sha256sum: "<hash>  <name>" (names may hold spaces)
			if h, f, ok := strings.Cut(v, "  "); ok {
				in.Files[f] = h
			}
		case "plug":
			if h, f, ok := strings.Cut(v, "  "); ok {
				in.PlugSums[strings.TrimPrefix(f, "./")] = h
			}
		case "lrlink":
			in.Lrlink += v + "\n"
		}
	}
	return in, nil
}

// the drive for the launcher: where it is already, else the first removable one
func (in *mpcInfo) pluginDrive() string {
	if in.Plugin != "" {
		return in.Plugin
	}
	if len(in.Drives) > 0 {
		return in.Drives[0]
	}
	return ""
}

// mpcOutdated: payload files whose copy on the MPC differs (by name: bin/<f>, plugin/<folder>/<f>)
func mpcOutdated(p *Payload, in *mpcInfo) []string {
	var out []string
	for _, f := range p.list("mpc/bin") {
		if in.Files[path.Base(f)] != p.Files[f] {
			out = append(out, f)
		}
	}
	for _, f := range p.list("mpc/plugin") {
		rel := strings.TrimPrefix(f, "mpc/plugin/"+pluginFolder+"/")
		if in.PlugSums[rel] != p.Files[f] {
			out = append(out, f)
		}
	}
	sort.Strings(out)
	return out
}

// mpcStale: programs the installer owns on the MPC that this payload does not have (a development build's tools under
// a release, a program a later version dropped)
func mpcStale(p *Payload, in *mpcInfo) []string {
	have := map[string]bool{"VERSION": true}
	for _, f := range p.list("mpc/bin") {
		have[path.Base(f)] = true
	}
	var out []string
	for _, f := range mpcOwned {
		if _, on := in.Files[f]; on && !have[f] {
			out = append(out, f)
		}
	}
	return out
}

func mpcUpload(c *mpcConn, local, remote string, sum string, mode string) error {
	b, err := os.ReadFile(local)
	if err != nil {
		return err
	}
	dir := path.Dir(remote)
	_, err = c.run(fmt.Sprintf(`set -e
mkdir -p %[1]s
cat > %[2]s.new
[ "$(sha256sum %[2]s.new | cut -d' ' -f1)" = %[3]s ] || { rm -f %[2]s.new; echo "transfer damaged" >&2; exit 1; }
chmod %[4]s %[2]s.new
mv -f %[2]s.new %[2]s
sync`, shQuote(dir), shQuote(remote), sum, mode), b, 5*time.Minute)
	return err
}

func mpcInstall(p *Payload, ip string, rep *reporter) error {
	c := &mpcConn{IP: ip, patient: true}
	rep.emit("mpc", Wait, "connecting to %s", ip)
	in, err := mpcInspect(c)
	if err != nil {
		rep.emit("mpc", Fail, "%v", err)
		return err
	}
	if in.Arch != "armv7l" && in.Arch != "aarch64" {
		rep.emit("mpc", Fail, "%s (%s) is not a supported MPC", in.Model, in.Arch)
		return fmt.Errorf("unsupported device")
	}
	rep.emit("mpc", OK, "%s", in.Model)
	todo := mpcOutdated(p, in)
	drive := in.pluginDrive()
	changedBin := false
	for _, f := range todo {
		var remote string
		if strings.HasPrefix(f, "mpc/bin/") {
			remote = mpcDir + "/" + path.Base(f)
			changedBin = true
		} else {
			if drive == "" {
				rep.emit("plugin", Warn, "no SD card or USB drive in the MPC: the launcher plugin needs one (the internal drive's plugins do not show)")
				continue
			}
			remote = drive + "/VST2 Plugins/" + pluginFolder + "/" + strings.TrimPrefix(f, "mpc/plugin/"+pluginFolder+"/")
		}
		rep.emit("upload", Wait, "%s", path.Base(f))
		mode := "644"
		if strings.HasPrefix(f, "mpc/bin/") || strings.HasSuffix(f, ".so") {
			mode = "755"
		}
		if err := mpcUpload(c, p.path(f), remote, p.Files[f], mode); err != nil {
			rep.emit("upload", Fail, "%s: %v", path.Base(f), err)
			return err
		}
	}
	if len(todo) == 0 {
		rep.emit("upload", OK, "everything on the MPC is current")
	} else {
		rep.emit("upload", OK, "%d files updated", len(todo))
	}
	if stale := mpcStale(p, in); len(stale) > 0 {
		var q []string
		for _, f := range stale {
			q = append(q, shQuote(f))
		}
		if _, err := c.run(fmt.Sprintf("cd %s && rm -f %s && sync", mpcDir, strings.Join(q, " ")), nil, 30*time.Second); err != nil {
			rep.emit("cleanup", Warn, "%v", err)
		} else {
			rep.emit("cleanup", OK, "removed what this version does not have: %s", strings.Join(stale, ", "))
			changedBin = true
		}
	}
	if _, err := c.run(fmt.Sprintf("echo %s > %s/VERSION", shQuote(p.Version), mpcDir), nil, 15*time.Second); err != nil {
		rep.emit("version", Warn, "%v", err)
	}
	if drive != "" {
		s := loadSettings()
		s.MPCDrive = drive
		saveSettings(s)
		if in.Plugin == "" {
			rep.emit("plugin", Info, "the launcher is on %s; the MPC lists it after its next start", drive)
		}
	}
	if changedBin && in.Running {
		rep.emit("restart", Wait, "restarting Live Remote on the MPC with the new version")
		if err := mpcRestartLiveRemote(c); err != nil {
			rep.emit("restart", Warn, "%v", err)
		} else {
			rep.emit("restart", OK, "Live Remote runs the new version")
		}
	}
	return nil
}

// mpcRestartLiveRemote: as the launcher plugin starts it (its own systemd unit, so stopping the MPC app does not end it)
func mpcRestartLiveRemote(c *mpcConn) error {
	_, err := c.run(`systemctl stop live-remote 2>/dev/null
for i in $(seq 1 30); do pidof lrmpc >/dev/null || break; sleep 0.5; done
systemctl reset-failed live-remote 2>/dev/null
systemd-run --unit=live-remote --collect --quiet /data/liveremote/lrmpc.sh
sleep 6; pidof lrmpc >/dev/null || { cat /tmp/lrmpc.out >&2; exit 1; }`, nil, 60*time.Second)
	return err
}

func mpcStart(c *mpcConn) error {
	_, err := c.run(`systemctl is-active live-remote >/dev/null && exit 0
systemctl reset-failed live-remote 2>/dev/null
systemd-run --unit=live-remote --collect --quiet /data/liveremote/lrmpc.sh
sleep 6; pidof lrmpc >/dev/null || { cat /tmp/lrmpc.out >&2; exit 1; }`, nil, 40*time.Second)
	return err
}

// mpcStop: as Home > Exit Live Remote: lrmpc ends, lrmpc.sh brings the MPC app back
func mpcStop(c *mpcConn) error {
	_, err := c.run(`systemctl is-active live-remote >/dev/null || exit 0
kill $(pidof lrmpc) 2>/dev/null
for i in $(seq 1 40); do systemctl is-active live-remote >/dev/null || break; sleep 0.5; done
if systemctl is-active live-remote >/dev/null; then systemctl stop live-remote; fi
systemctl is-active acvs >/dev/null || systemctl start acvs`, nil, 60*time.Second)
	return err
}

// mpcUninstall: Live Remote off the MPC, then its SSH as the user chose (sshOnUninstall). Returns whether this
// computer's key must stay (the MPC relies on it, or it could not be told).
func mpcUninstall(ip string, purge bool, sshChoice string, rep *reporter) (keepKey bool, err error) {
	c := &mpcConn{IP: ip, patient: true}
	in, err := mpcInspect(c)
	if err != nil {
		rep.emit("mpc", Fail, "%v", err)
		return true, err
	}
	acc, err := readSSHAccess(c)
	if err != nil {
		rep.emit("mpc", Fail, "%v", err)
		return true, err
	}
	if acc.Mode == SSHKeyOnly && acc.Ours && sshChoice == "" { // nothing is removed before the user chose
		rep.emit("ssh", Fail, "%v", errSSHChoice)
		return true, errSSHChoice
	}
	if in.Running {
		rep.emit("stop", Wait, "exiting Live Remote on the MPC (the MPC app comes back)")
		if err := mpcStop(c); err != nil {
			rep.emit("stop", Fail, "%v", err)
			return true, err
		}
	}
	// only what the installer put there (the payload's programs, VERSION, unfinished transfers); settings, the
	// display cache and anything else in the folder stay, unless purge
	var owned []string
	for _, f := range mpcOwned {
		owned = append(owned, shQuote(f), shQuote(f+".new"))
	}
	script := fmt.Sprintf("cd %s 2>/dev/null && rm -f %s; true", mpcDir, strings.Join(owned, " "))
	if purge {
		script = "rm -rf " + mpcDir
	}
	for _, d := range in.Drives {
		script += fmt.Sprintf("\nrm -rf %s", shQuote(d+"/VST2 Plugins/"+pluginFolder))
	}
	if _, err := c.run(script+"\nsync", nil, 60*time.Second); err != nil {
		rep.emit("remove", Fail, "%v", err)
		return true, err
	}
	if purge {
		rep.emit("remove", OK, "Live Remote and its settings removed from the MPC")
	} else {
		rep.emit("remove", OK, "Live Remote removed from the MPC (its settings stay for a later install)")
	}
	return sshOnUninstall(c, acc, sshChoice, func() (bool, error) { return anonymousGetsIn(ip) }, rep), nil
}

// keyStillNeeded: before this computer alone is purged, whether the MPC relies on this computer's key. Key-only with
// no choice made keeps it (this uninstall leaves the MPC as it is); --ssh open opens it again first.
func keyStillNeeded(sshChoice string, rep *reporter) bool {
	s := loadSettings()
	if s.MPC == "" || !fileExists(mpcKey()) {
		return false
	}
	c := &mpcConn{IP: s.MPC}
	a, err := readSSHAccess(c)
	if err != nil {
		rep.emit("ssh", Info, "the MPC did not answer (%v): this computer's key stays in %s, it may be how this computer gets into the MPC", err, supportDir())
		return true
	}
	if a.Mode == SSHKeyOnly && a.Ours && sshChoice == "" {
		sshChoice = "keep"
	}
	return sshOnUninstall(c, a, sshChoice, func() (bool, error) { return anonymousGetsIn(s.MPC) }, rep)
}

// mpcRestartApp: the MPC app scans plugins at its start; not while Live Remote runs (it has the app stopped)
func mpcRestartApp(c *mpcConn) error {
	_, err := c.run(`if systemctl is-active live-remote >/dev/null; then echo "Live Remote is running: exit it first" >&2; exit 1; fi
systemctl restart acvs`, nil, 60*time.Second)
	return err
}
