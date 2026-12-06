package main

import (
	"fmt"
	"os"
	"strconv"
	"strings"
	"time"
)

// The checks: every link of the chain, in plain words, each with what to do when it is not right. The app's status
// screen shows them; `lrsetup status` prints them.

const devicesPort = "Live Remote Devices" // the helper's pair for the stock Push2 surface
const padsPort = "Live Remote"            // the helper's source for the pads

func liveSetupSteps() string {
	return strings.Join([]string{
		"In Live: Settings > Link, Tempo & MIDI, under Control Surface:",
		"  1. In an empty row choose LiveRemote. Input: None. Output: None.",
		"  2. In another empty row choose Push2. Input: " + devicesPort + ". Output: " + devicesPort + ".",
		"Under MIDI Ports, Input \"" + padsPort + "\": switch Track on.",
	}, "\n")
}

func buildReport(p *Payload, withMPC bool) *Report {
	r := &Report{Version: p.Version}
	apps := liveApps()
	ls, _ := readLiveStatus()
	live := liveRunning(apps)
	scriptOn := live != nil && ls != nil && pidAlive(ls.PID) && time.Since(time.Unix(int64(ls.Time), 0)) < 20*time.Second
	hs, _ := readHelperStatus()
	if hs != nil && !pidAlive(hs.PID) {
		hs = nil
	}

	// ---- this computer ----
	mac := Group{ID: "computer", Title: computerTitle()}
	platformComputerChecks(&mac, p, hs)
	sd := scriptDir(apps)
	if v, err := readTrim(sd + "/VERSION"); err != nil {
		mac.add(Check{ID: "script", Title: "LiveRemote script", State: Fail, Detail: "not in Live's User Library (" + sd + ")",
			Fix: &Action{ID: "run", Label: "Install", Args: "install computer"}})
	} else if v != p.Version {
		mac.add(Check{ID: "script", Title: "LiveRemote script", State: Warn, Detail: "version " + v + ", this installer has " + p.Version,
			Fix: &Action{ID: "run", Label: "Update", Args: "install computer"}})
	} else {
		mac.add(Check{ID: "script", Title: "LiveRemote script", State: OK, Detail: "installed (" + v + ")"})
	}
	r.Groups = append(r.Groups, mac)

	// ---- Live ----
	lg := Group{ID: "live", Title: "Ableton Live"}
	newest := newestLive(apps)
	if newest == nil {
		lg.add(Check{ID: "live", Title: "Live 12", State: Fail, Detail: "no Ableton Live 12 found"})
		r.Groups = append(r.Groups, lg)
	} else {
		var names []string
		for _, a := range apps {
			names = append(names, a.Name+" "+a.Version)
		}
		st := OK
		det := strings.Join(names, ", ")
		if versionLess(newest.Version, "12.4") {
			st, det = Warn, det+": audio from Live needs Live 12.4 or later (Link Audio)"
		}
		lg.add(Check{ID: "live", Title: "Live 12", State: st, Detail: det})
		cur := currentLive(apps)
		lg.add(Check{ID: "which", Title: "Live checked", State: Info, Detail: cur.Name + " " + cur.Version + " (the one running, else the one used last)"})
		if live == nil {
			lg.add(Check{ID: "running", Title: "Live running", State: Wait, Detail: "Live is not running: the checks below come from its saved settings"})
		} else if !scriptOn {
			lg.add(Check{ID: "running", Title: "LiveRemote in Live", State: Fail,
				Detail: "Live runs, but the LiveRemote script does not (not selected as a Control Surface, or Live was started before the script was installed: restart Live)",
				Fix:    &Action{ID: "steps", Label: "How", Steps: liveSetupSteps()}})
		} else {
			det := "running in Live " + ls.Live
			st := OK
			if ls.Script != p.Version {
				st, det = Warn, det+": Live still runs the script's version "+ls.Script+" (restart Live to load "+p.Version+")"
			}
			lg.add(Check{ID: "running", Title: "LiveRemote in Live", State: st, Detail: det})
		}
		prefs := liveSettings(cur)
		lg.Checks = append(lg.Checks, surfaceChecks(prefs, ls, scriptOn)...)
		r.Groups = append(r.Groups, lg)
	}

	// ---- permissions ----
	pg := Group{ID: "permissions", Title: "Permissions"}
	platformPermissionChecks(&pg, hs, live != nil)
	r.Groups = append(r.Groups, pg)

	// ---- the MPC ----
	if withMPC {
		r.Groups = append(r.Groups, mpcChecks(p, hs))
	}
	r.summarise()
	return r
}

func surfaceChecks(prefs *LivePrefs, ls *LiveStatus, scriptOn bool) []Check {
	var out []Check
	how := &Action{ID: "steps", Label: "How", Steps: liveSetupSteps()}
	// LiveRemote slot
	switch {
	case scriptOn:
		out = append(out, Check{ID: "surface", Title: "Control Surface LiveRemote", State: OK, Detail: "selected"})
	case prefs != nil && prefs.slot("LiveRemote") != nil:
		out = append(out, Check{ID: "surface", Title: "Control Surface LiveRemote", State: OK, Detail: "selected (Live's saved settings)"})
	default:
		out = append(out, Check{ID: "surface", Title: "Control Surface LiveRemote", State: Fail, Detail: "not selected in Live's settings", Fix: how})
	}
	// Push2 slot on our pair
	var push *Surface
	if prefs != nil {
		push = prefs.slot("Push2")
	}
	pushRT := ls != nil && scriptOn && ls.Push2Realtime
	switch {
	case push != nil && push.In == devicesPort && push.Out == devicesPort:
		st, det := OK, "Input and Output "+devicesPort
		if scriptOn && !pushRT {
			st, det = Warn, det+", but Live has not loaded it (is the helper running? Live needs both ports present at its start)"
		}
		out = append(out, Check{ID: "push2", Title: "Control Surface Push2 (device pages)", State: st, Detail: det})
	case push != nil && push.In != "None" && push.Out != "None":
		st := Warn
		det := fmt.Sprintf("on %s / %s: works, but %s needs no IAC setup", push.In, push.Out, devicesPort)
		if push.In == push.Out && strings.Contains(push.In, "IAC") {
			st, det = Fail, "Input and Output on the same IAC bus: Live's feedback loops back. Use "+devicesPort+" for both"
		}
		out = append(out, Check{ID: "push2", Title: "Control Surface Push2 (device pages)", State: st, Detail: det, Fix: how})
	case pushRT:
		out = append(out, Check{ID: "push2", Title: "Control Surface Push2 (device pages)", State: OK, Detail: "loaded"})
	default:
		out = append(out, Check{ID: "push2", Title: "Control Surface Push2 (device pages)", State: Fail,
			Detail: "not selected with ports: the device pages and Live's device images need it", Fix: how})
	}
	// pads port Track on
	if prefs != nil {
		if in := prefs.input(padsPort); in == nil {
			st := Wait
			if scriptOn {
				st = Fail
			}
			out = append(out, Check{ID: "pads", Title: "MIDI input " + padsPort + " (pads)", State: st,
				Detail: "Live has not saved settings for it yet (it appears once the helper runs; Live saves at quit)", Fix: how})
		} else if !in.Track {
			out = append(out, Check{ID: "pads", Title: "MIDI input " + padsPort + " (pads)", State: Fail, Detail: "Track is off: the pads play nothing", Fix: how})
		} else {
			out = append(out, Check{ID: "pads", Title: "MIDI input " + padsPort + " (pads)", State: OK, Detail: "Track on"})
		}
	}
	// Link
	if scriptOn {
		if ls.Link {
			out = append(out, Check{ID: "link", Title: "Link", State: OK, Detail: "on"})
		} else {
			out = append(out, Check{ID: "link", Title: "Link", State: Info, Detail: "off: Live Remote switches it on when you turn on Audio from Live on the MPC"})
		}
	}
	out = append(out, Check{ID: "linkaudio", Title: "Link Audio (audio from Live)", State: Info,
		Detail: "Live has no way to report it: Settings > Link, Tempo & MIDI > Link Audio must be on. The MPC's check below tells whether audio arrives.",
		Fix:    &Action{ID: "steps", Label: "How", Steps: "In Live: Settings > Link, Tempo & MIDI: switch Link Audio on."}})
	return out
}

// currentLive: the Live that runs, else the one whose settings were saved last (the one in use)
func currentLive(apps []LiveApp) *LiveApp {
	if l := liveRunning(apps); l != nil {
		return l
	}
	var best *LiveApp
	var bt int64
	for i := range apps {
		if st, err := os.Stat(apps[i].Prefs + prefsFileSuffix()); err == nil && (best == nil || st.ModTime().Unix() > bt) {
			best, bt = &apps[i], st.ModTime().Unix()
		}
	}
	if best == nil {
		return newestLive(apps)
	}
	return best
}

func newestPrefs(apps []LiveApp) string {
	n := newestLive(apps)
	if n == nil {
		return ""
	}
	return n.Prefs + prefsFileSuffix()
}

func readTrim(p string) (string, error) {
	b, err := readFile(p)
	return strings.TrimSpace(b), err
}

func mpcChecks(p *Payload, hs *HelperStatus) Group {
	g := Group{ID: "mpc", Title: "MPC"}
	s := loadSettings()
	if s.MPC == "" {
		g.add(Check{ID: "address", Title: "MPC", State: Fail, Detail: "not set up yet", Fix: &Action{ID: "find-mpc", Label: "Find the MPC"}})
		return g
	}
	c := &mpcConn{IP: s.MPC}
	in, err := mpcInspect(c)
	if err != nil && s.MPCHost != "" { // a new address from the network's DHCP: the MPC's name finds it again
		if ip := resolveHost(s.MPCHost, 3*time.Second); ip != "" && ip != s.MPC {
			s.MPC = ip
			saveSettings(s)
			writeMPCHost(ip)
			c = &mpcConn{IP: ip}
			in, err = mpcInspect(c)
		}
	}
	if err != nil {
		st := Fail
		g.add(Check{ID: "reach", Title: "MPC at " + s.MPC, State: st, Detail: err.Error(),
			Fix: &Action{ID: "find-mpc", Label: "Find the MPC",
				Steps: "On the MPC: Menu > Preferences > Enhancements: Developer Panel on (it starts the MPC's SSH server). The MPC and this computer must be on the same network."}})
		return g
	}
	g.add(Check{ID: "reach", Title: "MPC at " + s.MPC, State: OK, Detail: in.Model + ", this computer's key works"})
	if a, err := readSSHAccess(c); err == nil {
		g.add(sshCheck(a, s.SSHLeftOpen))
	}
	if out := mpcOutdated(p, in); len(out) > 0 {
		det := fmt.Sprintf("%d files differ from this installer's (%s)", len(out), p.Version)
		if in.Version == "" && len(in.Files) == 0 {
			det = "not installed"
		}
		g.add(Check{ID: "files", Title: "Live Remote on the MPC", State: Fail, Detail: det, Fix: &Action{ID: "run", Label: "Install", Args: "install mpc"}})
	} else if stale := mpcStale(p, in); len(stale) > 0 {
		g.add(Check{ID: "files", Title: "Live Remote on the MPC", State: Warn,
			Detail: "installed (" + p.Version + "), with programs this version does not have: " + strings.Join(stale, ", "),
			Fix:    &Action{ID: "run", Label: "Install", Args: "install mpc"}})
	} else {
		g.add(Check{ID: "files", Title: "Live Remote on the MPC", State: OK, Detail: "installed (" + p.Version + ")"})
	}
	switch {
	case in.Plugin != "":
		g.add(Check{ID: "plugin", Title: "Launcher plugin", State: OK, Detail: "on " + in.Plugin + " (load the effect Live Remote, switch Start on)"})
	case len(in.Drives) == 0:
		g.add(Check{ID: "plugin", Title: "Launcher plugin", State: Warn, Detail: "no SD card or USB drive in the MPC: the launcher needs one (the internal drive's plugins do not show)"})
	default:
		g.add(Check{ID: "plugin", Title: "Launcher plugin", State: Fail, Detail: "not installed", Fix: &Action{ID: "run", Label: "Install", Args: "install mpc"}})
	}
	if !in.Running {
		g.add(Check{ID: "running", Title: "Live Remote on the MPC", State: Wait, Detail: "not started (on the MPC: load the Live Remote effect, switch Start on)",
			Fix: &Action{ID: "run", Label: "Start it now", Args: "mpc start"}})
		return g
	}
	g.add(Check{ID: "running", Title: "Live Remote on the MPC", State: OK, Detail: "running"})
	// the network both ways: the helper hears the MPC's hello
	switch {
	case hs == nil:
		g.add(Check{ID: "net", Title: "MPC and computer connected", State: Fail, Detail: "the helper is not running"})
	case hs.MPC != "" && hs.MPCHeardAgo >= 0 && hs.MPCHeardAgo < 5:
		g.add(Check{ID: "net", Title: "MPC and computer connected", State: OK, Detail: "the helper hears the MPC (" + hs.MPC + ")"})
	default:
		g.add(Check{ID: "net", Title: "MPC and computer connected", State: Fail,
			Detail: "the MPC runs, but the helper hears nothing from it: Local Network permission for Live Remote, or a firewall on this Mac blocks it"})
	}
	g.add(audioCheck(in))
	return g
}

// lrlink's log: one line per second while it plays ("<t> rate R chunks N ...")
func audioCheck(in *mpcInfo) Check {
	lines := strings.Split(strings.TrimSpace(in.Lrlink), "\n")
	last := lines[len(lines)-1]
	f := strings.Fields(last)
	chunks := -1
	for i := 0; i+1 < len(f); i++ {
		if f[i] == "chunks" {
			chunks, _ = strconv.Atoi(f[i+1])
		}
	}
	switch {
	case in.Lrlink == "" || chunks < 0:
		return Check{ID: "audio", Title: "Audio from Live", State: Wait, Detail: "not playing (turn on Audio from Live in the MPC's Settings)"}
	case chunks > 0:
		return Check{ID: "audio", Title: "Audio from Live", State: OK, Detail: "arriving (Link Audio)"}
	default:
		return Check{ID: "audio", Title: "Audio from Live", State: Fail,
			Detail: "nothing arrives: Link Audio off in Live, or Live may not use the local network (Local Network permission for Live, or a firewall on this Mac)"}
	}
}
