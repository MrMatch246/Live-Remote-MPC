package main

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

// The computer's side: the LiveRemote script in Live's User Library, the helper (platform_install_*.go), the MPC's
// address for the script.

// installScript mirrors payload/script/LiveRemote into <User Library>/Remote Scripts/LiveRemote: new and changed
// files are written, files the payload no longer has (and compiled caches) removed, VERSION written. Live loads the
// script at its start: a running Live needs a restart to use a changed script.
func installScript(p *Payload, apps []LiveApp, rep *reporter) (changed bool, err error) {
	dst := scriptDir(apps)
	if err := os.MkdirAll(dst, 0o755); err != nil {
		rep.emit("script", Fail, "%v", err)
		return false, err
	}
	want := map[string]bool{"VERSION": true}
	for _, f := range p.list("script/LiveRemote") {
		rel := strings.TrimPrefix(f, "script/LiveRemote/")
		want[filepath.FromSlash(rel)] = true
		target := filepath.Join(dst, filepath.FromSlash(rel))
		if sum, err := sha256File(target); err == nil && sum == p.Files[f] {
			continue
		}
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return changed, err
		}
		if err := copyFile(p.path(f), target, 0o644); err != nil {
			rep.emit("script", Fail, "%s: %v", rel, err)
			return changed, err
		}
		changed = true
	}
	// stale files: not in the payload (an older version's), and compiled caches
	filepath.Walk(dst, func(path string, info os.FileInfo, err error) error {
		if err != nil || path == dst {
			return nil
		}
		rel, _ := filepath.Rel(dst, path)
		if info.IsDir() {
			if info.Name() == "__pycache__" {
				os.RemoveAll(path)
				return filepath.SkipDir
			}
			return nil
		}
		if !want[rel] {
			os.Remove(path)
			changed = true
		}
		return nil
	})
	old, _ := os.ReadFile(filepath.Join(dst, "VERSION"))
	if strings.TrimSpace(string(old)) != p.Version {
		changed = true
	}
	if err := writeAtomic(filepath.Join(dst, "VERSION"), []byte(p.Version+"\n"), 0o644); err != nil {
		return changed, err
	}
	if changed {
		rep.emit("script", OK, "installed in %s", dst)
	} else {
		rep.emit("script", OK, "current in %s", dst)
	}
	return changed, nil
}

func uninstallScript(apps []LiveApp, rep *reporter) {
	dst := scriptDir(apps)
	if _, err := os.Stat(dst); err != nil {
		rep.emit("script", OK, "not installed")
		return
	}
	if err := os.RemoveAll(dst); err != nil {
		rep.emit("script", Fail, "%v", err)
		return
	}
	rep.emit("script", OK, "removed from %s (Live keeps its Control Surface slot empty until you choose another)", filepath.Dir(dst))
}

func installLocal(p *Payload, rep *reporter) error {
	apps := liveApps()
	if len(apps) == 0 {
		rep.emit("live", Warn, "no Ableton Live 12 found; the script goes to the default User Library")
	} else {
		n := currentLive(apps)
		rep.emit("live", OK, "%s %s (the one running, else the one used last)", n.Name, n.Version)
	}
	if err := installApp(p, rep); err != nil {
		return err
	}
	if _, err := installScript(p, apps, rep); err != nil {
		return err
	}
	if err := installHelper(p, rep); err != nil {
		return err
	}
	if s := loadSettings(); s.MPC != "" {
		if err := writeMPCHost(s.MPC); err != nil {
			rep.emit("settings", Warn, "%v", err)
		}
	}
	if liveRunning(apps) != nil {
		rep.emit("live", Info, "Live is running: it loads the new script at its next start")
	}
	return nil
}

// uninstallLocal: everything on this computer; with purge the settings too, and this computer's MPC key unless
// keepKey (the MPC relies on it: the key files stay where they are, and the ~/.ssh/config Host using them)
func uninstallLocal(purge, keepKey bool, rep *reporter) error {
	apps := liveApps()
	uninstallScript(apps, rep)
	uninstallHelper(rep)
	os.Remove(filepath.Join(scriptConfigDir(), "live_status.json"))
	os.Remove(filepath.Join(scriptConfigDir(), "rt_state"))
	if purge {
		os.RemoveAll(scriptConfigDir())
		for _, d := range purgeDirs() { // the helper's log, the Max panels' cache
			os.RemoveAll(d)
		}
		purgePlatform()
		purgeSupport(keepKey, rep)
		if l := liveRunning(apps); l != nil {
			rep.emit("live", Info, "%s keeps the old LiveRemote script loaded until it quits: until then the script may write %s again", l.Name, scriptConfigDir())
		}
	}
	return uninstallApp(rep)
}

// purgeSupport: the installer's folder emptied and removed; with keepKey the MPC key files stay in it (and the
// ~/.ssh/config Host using them)
func purgeSupport(keepKey bool, rep *reporter) {
	keyFiles := map[string]bool{"mpc_key": true, "mpc_key.pub": true, "known_hosts": true}
	entries, _ := os.ReadDir(supportDir())
	for _, e := range entries {
		if !keepKey || !keyFiles[e.Name()] {
			os.RemoveAll(filepath.Join(supportDir(), e.Name()))
		}
	}
	os.Remove(supportDir()) // when nothing is left
	if keepKey {
		rep.emit("settings", OK, "settings removed; this computer's MPC key stays in %s (the MPC lets it in)", supportDir())
		return
	}
	if t, ch := removeSSHConfigHost(readSSHConfig(), mpcKey()); ch {
		if err := writeSSHConfig(t); err != nil {
			rep.emit("terminal", Warn, "the MPC's Host in ~/.ssh/config could not be removed: %v", err)
		} else {
			rep.emit("terminal", OK, "the MPC's Host that Live Remote added to ~/.ssh/config is removed")
		}
	}
	rep.emit("settings", OK, "settings and this computer's MPC key removed")
}

func liveRunning(apps []LiveApp) *LiveApp {
	for i := range apps {
		if running(apps[i].Exe) {
			return &apps[i]
		}
	}
	return nil
}

func fmtList(xs []string) string {
	if len(xs) == 0 {
		return "none"
	}
	return fmt.Sprint(strings.Join(xs, ", "))
}
