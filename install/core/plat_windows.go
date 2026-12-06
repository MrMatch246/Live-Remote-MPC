//go:build windows

package main

// Windows: the same core; what differs is here (paths, Live's installations, the helper's autostart). Written from
// the findings in install/windows/README.md and built from macOS (GOOS=windows); it needs a Windows machine to be
// verified, as that file says.

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
)

const (
	appBundleID = "com.thegreatelemonade.liveremote"
	runKey      = `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`
	runValue    = "Live Remote helper"
)

func supportDir() string { return filepath.Join(os.Getenv("APPDATA"), "LiveRemote") }

// what an uninstall --purge removes beside the settings (the helper's log is in supportDir): the script's Max panel
// cache (live/LiveRemote/maxpanel.py: ~/Library/Caches/LiveRemote under the user's home on every platform)
func purgeDirs() []string { return []string{filepath.Join(home(), "Library", "Caches", "LiveRemote")} }

func purgePlatform() {}

// computerName: the PC's name (the name in the MPC's list of keys)
func computerName() string {
	if n := os.Getenv("COMPUTERNAME"); n != "" {
		return n
	}
	h, _ := os.Hostname()
	return h
}

func defaultUserLibrary() string {
	return filepath.Join(home(), "Documents", "Ableton", "User Library")
}

// the installed program: %LOCALAPPDATA%\Programs\Live Remote (a per-user install: no administrator needed)
func programDir() string { return filepath.Join(os.Getenv("LOCALAPPDATA"), "Programs", "Live Remote") }

func installedApp() string {
	if fileExists(filepath.Join(programDir(), "lrhelper.exe")) {
		return programDir()
	}
	return ""
}

// Live 12 installs to C:\ProgramData\Ableton\Live 12 <Edition>\Program\Ableton Live 12 <Edition>.exe
func liveApps() []LiveApp {
	var out []LiveApp
	base := filepath.Join(os.Getenv("ProgramData"), "Ableton")
	ents, _ := os.ReadDir(base)
	for _, e := range ents {
		if !strings.HasPrefix(e.Name(), "Live 12") {
			continue
		}
		prog := filepath.Join(base, e.Name(), "Program")
		exes, _ := filepath.Glob(filepath.Join(prog, "Ableton Live 12*.exe"))
		for _, exe := range exes {
			v := fileVersion(exe)
			out = append(out, LiveApp{
				Name: strings.TrimSuffix(filepath.Base(exe), ".exe"), Path: prog, Exe: exe, Version: v,
				Prefs: filepath.Join(os.Getenv("APPDATA"), "Ableton", "Live "+v, "Preferences"),
			})
		}
	}
	return out
}

// the product version of an executable (PowerShell: no cgo needed)
func fileVersion(exe string) string {
	out, err := exec.Command("powershell", "-NoProfile", "-Command", "(Get-Item -LiteralPath '"+strings.ReplaceAll(exe, "'", "''")+"').VersionInfo.ProductVersion").Output()
	if err != nil {
		return ""
	}
	return strings.Fields(strings.TrimSpace(string(out)) + " ")[0]
}

func running(exe string) bool {
	out, err := exec.Command("tasklist", "/FI", "IMAGENAME eq "+filepath.Base(exe), "/NH").Output()
	return err == nil && strings.Contains(strings.ToLower(string(out)), strings.ToLower(filepath.Base(exe)))
}

func pidAlive(pid int) bool {
	if pid <= 0 {
		return false
	}
	out, err := exec.Command("tasklist", "/FI", "PID eq "+strconv.Itoa(pid), "/NH").Output()
	return err == nil && strings.Contains(string(out), strconv.Itoa(pid))
}

func helperRestart() error {
	exec.Command("taskkill", "/IM", "lrhelper.exe", "/F").Run()
	return exec.Command(filepath.Join(programDir(), "lrhelper.exe")).Start()
}

func openSettingsLocalNetwork() string { return "" }

func computerTitle() string             { return "This computer" }
func prefsFileSuffix() string           { return `\Preferences.cfg` }
func readFile(p string) (string, error) { b, err := os.ReadFile(p); return string(b), err }
func appVersion(dir string) string      { v, _ := readTrim(filepath.Join(dir, "VERSION")); return v }

// installApp: the program files from the payload into programDir (the Windows installer, an Inno Setup per-user
// package, puts them there itself; this keeps `lrsetup install` complete for development)
func installApp(p *Payload, rep *reporter) error {
	if err := os.MkdirAll(programDir(), 0o755); err != nil {
		rep.emit("app", Fail, "%v", err)
		return err
	}
	for _, f := range p.list("windows") {
		if err := copyFile(p.path(f), filepath.Join(programDir(), filepath.Base(f)), 0o755); err != nil {
			rep.emit("app", Fail, "%v", err)
			return err
		}
	}
	writeAtomic(filepath.Join(programDir(), "VERSION"), []byte(p.Version), 0o644)
	rep.emit("app", OK, "installed in %s", programDir())
	return nil
}

func uninstallApp(rep *reporter) error {
	exec.Command("taskkill", "/IM", "lrhelper.exe", "/F").Run()
	if err := os.RemoveAll(programDir()); err != nil {
		rep.emit("app", Fail, "%v", err)
		return err
	}
	rep.emit("app", OK, "removed %s", programDir())
	return nil
}

// the helper starts at sign-in from the per-user Run key (no administrator, the user can switch it off in Settings)
func installHelper(p *Payload, rep *reporter) error {
	exe := filepath.Join(programDir(), "lrhelper.exe")
	if out, err := exec.Command("reg", "add", runKey, "/v", runValue, "/t", "REG_SZ", "/d", `"`+exe+`"`, "/f").CombinedOutput(); err != nil {
		rep.emit("helper", Fail, "%v %s", err, out)
		return err
	}
	if err := helperRestart(); err != nil {
		rep.emit("helper", Fail, "%v", err)
		return err
	}
	rep.emit("helper", OK, "starts at sign-in, running")
	return nil
}

func uninstallHelper(rep *reporter) {
	exec.Command("reg", "delete", runKey, "/v", runValue, "/f").Run()
	exec.Command("taskkill", "/IM", "lrhelper.exe", "/F").Run()
	rep.emit("helper", OK, "stopped, no longer started at sign-in")
}

func platformComputerChecks(g *Group, p *Payload, hs *HelperStatus) {
	if installedApp() == "" {
		g.add(Check{ID: "app", Title: "Live Remote", State: Fail, Detail: "not installed", Fix: &Action{ID: "run", Label: "Install", Args: "install computer"}})
		return
	}
	if hs == nil {
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Fail, Detail: "not running", Fix: &Action{ID: "run", Label: "Start it", Args: "helper restart"}})
	} else {
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: OK, Detail: fmt.Sprintf("running (%s)", hs.Version)})
		if !hs.MIDI {
			g.add(Check{ID: "midi", Title: "MIDI ports", State: Fail,
				Detail: "no virtual MIDI ports: Windows 11 25H2's MIDI Services (app-to-app) or loopMIDI are needed (install/windows/README.md)"})
		}
	}
}

// Windows asks through its firewall, once per program, when it first listens on the network
func platformPermissionChecks(g *Group, hs *HelperStatus, liveOn bool) {
	heard := hs != nil && hs.MPCHeardAgo >= 0 && hs.MPCHeardAgo < 5
	st, det := Wait, "Windows asks once (Windows Defender Firewall): allow Live Remote on private networks"
	if heard {
		st, det = OK, "the helper hears the MPC"
	}
	g.add(Check{ID: "firewall", Title: "Firewall: Live Remote", State: st, Detail: det})
	g.add(Check{ID: "firewall-live", Title: "Firewall: Ableton Live", State: Info,
		Detail: "Link needs Live allowed on private networks (Windows asks when Link is first switched on); the network must be set to Private"})
}
