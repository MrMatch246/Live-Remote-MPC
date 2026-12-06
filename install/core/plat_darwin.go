//go:build darwin

package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

const (
	helperExe   = "Live Remote Helper" // what Login Items and Activity Monitor show
	appName     = "Live Remote.app"
	appBundleID = "com.thegreatelemonade.liveremote"
	helperLabel = "com.thegreatelemonade.liveremote.helper"
)

func supportDir() string {
	return filepath.Join(home(), "Library", "Application Support", "LiveRemote")
}

// computerName: the Mac's name as Sharing shows it (the name in the MPC's list of keys)
func computerName() string {
	if b, err := exec.Command("/usr/sbin/scutil", "--get", "ComputerName").Output(); err == nil && strings.TrimSpace(string(b)) != "" {
		return strings.TrimSpace(string(b))
	}
	h, _ := os.Hostname()
	return strings.TrimSuffix(h, ".local")
}

func defaultUserLibrary() string { return filepath.Join(home(), "Music", "Ableton", "User Library") }

// what an uninstall --purge removes beside the settings: the helper's log and the script's Max panel cache
func purgeDirs() []string {
	return []string{filepath.Join(home(), "Library", "Logs", "LiveRemote"), filepath.Join(home(), "Library", "Caches", "LiveRemote")}
}

// purgePlatform: the app's own preferences (its window's place): emptied through cfprefsd (so no cached copy comes
// back), then the empty file removed
func purgePlatform() {
	exec.Command("/usr/bin/defaults", "delete", "com.thegreatelemonade.liveremote").Run()
	os.Remove(filepath.Join(home(), "Library", "Preferences", "com.thegreatelemonade.liveremote.plist"))
}

// the app's place: /Applications when it can be written (an admin account), else ~/Applications
func appInstallPath() string {
	if p := installedApp(); p != "" {
		return p
	}
	if dirWritable("/Applications") {
		return filepath.Join("/Applications", appName)
	}
	return filepath.Join(home(), "Applications", appName)
}

func installedApp() string {
	for _, d := range []string{"/Applications", filepath.Join(home(), "Applications")} {
		p := filepath.Join(d, appName)
		if _, err := os.Stat(filepath.Join(p, "Contents", "Info.plist")); err == nil {
			return p
		}
	}
	return ""
}

func dirWritable(d string) bool {
	f, err := os.CreateTemp(d, ".lrsetup-*")
	if err != nil {
		return false
	}
	f.Close()
	os.Remove(f.Name())
	return true
}

// the app this program runs from (Contents/MacOS/lrsetup), "" in development
func runningApp() string {
	exe, err := os.Executable()
	if err != nil {
		return ""
	}
	exe, _ = filepath.EvalSymlinks(exe)
	d := filepath.Dir(filepath.Dir(filepath.Dir(exe)))
	if strings.HasSuffix(d, ".app") {
		return d
	}
	return ""
}

func liveApps() []LiveApp {
	var out []LiveApp
	for _, dir := range []string{"/Applications", filepath.Join(home(), "Applications")} {
		ents, _ := os.ReadDir(dir)
		for _, e := range ents {
			n := e.Name()
			if !strings.HasPrefix(n, "Ableton Live 12") || !strings.HasSuffix(n, ".app") {
				continue
			}
			app := filepath.Join(dir, n)
			v := plistString(filepath.Join(app, "Contents", "Info.plist"), "CFBundleShortVersionString")
			v = strings.Fields(v + " ")[0]
			out = append(out, LiveApp{
				Name: strings.TrimSuffix(n, ".app"), Path: app, Exe: filepath.Join(app, "Contents", "MacOS", "Live"),
				Version: v, Prefs: filepath.Join(home(), "Library", "Preferences", "Ableton", "Live "+v),
			})
		}
	}
	return out
}

func plistString(path, key string) string {
	out, err := exec.Command("/usr/bin/plutil", "-extract", key, "raw", "-o", "-", path).Output()
	if err != nil {
		return ""
	}
	return strings.TrimSpace(string(out))
}

// processes whose executable is path (pgrep matches the command line exactly)
func running(exe string) bool {
	return exec.Command("/usr/bin/pgrep", "-qf", "^"+regexpQuote(exe)+"$").Run() == nil
}

func regexpQuote(s string) string {
	r := strings.NewReplacer(`\`, `\\`, ".", `\.`, "+", `\+`, "*", `\*`, "?", `\?`, "(", `\(`, ")", `\)`, "[", `\[`, "]", `\]`, "{", `\{`, "}", `\}`, "^", `\^`, "$", `\$`, "|", `\|`)
	return r.Replace(s)
}

func pidAlive(pid int) bool {
	if pid <= 0 {
		return false
	}
	return exec.Command("/bin/kill", "-0", fmt.Sprint(pid)).Run() == nil
}

// ---- the helper: a launchd agent of this user (~/Library/LaunchAgents) whose program is inside the app ----
// Not SMAppService: without a Team ID (a self-made signature) the system tracks such an agent by a checksum of the
// executable that it does not reliably renew when the app is updated (the agent then fails to start until much
// later), and it ignores AssociatedBundleIdentifiers. A plain agent is bootstrapped from its plist, so an update
// takes effect at once. Local Network is not affected either way: macOS asks by the code signature, which the
// helper shares with the app.

func helperPlistPath() string {
	return filepath.Join(home(), "Library", "LaunchAgents", helperLabel+".plist")
}

func helperPlist(app string) []byte {
	return []byte(`<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<!-- Live Remote's helper: written by the Live Remote app (lrsetup install), removed by its uninstall. -->
<plist version="1.0">
<dict>
    <key>Label</key><string>` + helperLabel + `</string>
    <key>Program</key><string>` + xmlEscape(filepath.Join(app, "Contents", "MacOS", helperExe)) + `</string>
    <key>AssociatedBundleIdentifiers</key><array><string>` + appBundleID + `</string></array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><true/>
    <key>ThrottleInterval</key><integer>5</integer>
    <key>ProcessType</key><string>Interactive</string>
</dict>
</plist>
`)
}

func xmlEscape(s string) string {
	return strings.NewReplacer("&", "&amp;", "<", "&lt;", ">", "&gt;").Replace(s)
}

type helperState struct {
	Registered string // "enabled" (the agent is loaded), "notRegistered", "disabled" (switched off in Login Items)
	Running    bool
	PID        int
	Failed     bool // launchd could not start it
}

func helperInfo() helperState {
	h := helperState{Registered: "notRegistered"}
	out, err := exec.Command("/bin/launchctl", "print", fmt.Sprintf("gui/%d/%s", os.Getuid(), helperLabel)).Output()
	if err != nil {
		if fileExists(helperPlistPath()) {
			h.Registered = "disabled"
		}
		return h
	}
	h.Registered = "enabled"
	for _, l := range strings.Split(string(out), "\n") {
		l = strings.TrimSpace(l)
		if strings.HasPrefix(l, "pid = ") {
			fmt.Sscan(strings.TrimPrefix(l, "pid = "), &h.PID)
		}
		if l == "state = running" {
			h.Running = true
		}
		if l == "job state = spawn failed" {
			h.Failed = true
		}
	}
	return h
}

func launchctl(args ...string) error {
	return exec.Command("/bin/launchctl", args...).Run()
}

// helperUnload: bootout, and wait until launchd has really removed the job (bootout returns before)
func helperUnload() {
	target := fmt.Sprintf("gui/%d/%s", os.Getuid(), helperLabel)
	launchctl("bootout", target)
	for i := 0; i < 40 && launchctl("print", target) == nil; i++ {
		time.Sleep(250 * time.Millisecond)
	}
}

func helperLoad() error {
	return exec.Command("/bin/launchctl", "bootstrap", fmt.Sprintf("gui/%d", os.Getuid()), helperPlistPath()).Run()
}

func helperRestart() error {
	if !fileExists(helperPlistPath()) {
		return fmt.Errorf("the helper is not installed")
	}
	helperUnload()
	return helperLoad()
}

func openSettingsLocalNetwork() string {
	return "x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension?Privacy_LocalNetwork"
}
