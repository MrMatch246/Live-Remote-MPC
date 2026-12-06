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

// macOS: the Live Remote app is the installer and the helper's home. The helper (Contents/MacOS/Live Remote Helper) runs as
// this user's launchd agent; the app, the helper and lrsetup carry one stable signature (install/signing), so macOS
// asks Local Network once for all of them and an update replaces the files without a new question.

func appVersion(app string) string {
	return plistString(filepath.Join(app, "Contents", "Info.plist"), "CFBundleShortVersionString")
}

// installApp copies the app this program runs from into Applications (an update replaces it in place: the same
// path and identity, so no permission is asked again).
func installApp(p *Payload, rep *reporter) error {
	src := runningApp()
	dst := appInstallPath()
	if src == "" {
		if installedApp() == "" {
			rep.emit("app", Fail, "run the installer from the Live Remote app (install/build.sh builds it)")
			return fmt.Errorf("no app")
		}
		rep.emit("app", OK, "%s (%s)", installedApp(), appVersion(installedApp()))
		return nil
	}
	if same, _ := filepath.EvalSymlinks(src); same == dst {
		rep.emit("app", OK, "%s (%s)", dst, appVersion(dst))
		return nil
	}
	if fileExists(dst) && appVersion(dst) == appVersion(src) && treeSum(dst) == treeSum(src) {
		rep.emit("app", OK, "%s is current (%s)", dst, appVersion(dst))
		return nil
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		rep.emit("app", Fail, "%v", err)
		return err
	}
	tmp := dst + ".new"
	os.RemoveAll(tmp)
	if out, err := exec.Command("/usr/bin/ditto", src, tmp).CombinedOutput(); err != nil {
		rep.emit("app", Fail, "copying the app: %v %s", err, out)
		return err
	}
	old := dst + ".old"
	os.RemoveAll(old)
	if fileExists(dst) {
		if err := os.Rename(dst, old); err != nil {
			rep.emit("app", Fail, "%v", err)
			return err
		}
	}
	if err := os.Rename(tmp, dst); err != nil {
		os.Rename(old, dst)
		rep.emit("app", Fail, "%v", err)
		return err
	}
	os.RemoveAll(old)
	// LaunchServices learns the new copy now (the helper's registration looks the app up by its identifier)
	exec.Command("/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister", "-f", dst).Run()
	rep.emit("app", OK, "installed %s (%s)", dst, appVersion(dst))
	return nil
}

func cdhash(path string) string {
	out, err := exec.Command("/usr/bin/codesign", "-dvvv", path).CombinedOutput()
	if err != nil {
		return ""
	}
	for _, l := range strings.Split(string(out), "\n") {
		if strings.HasPrefix(l, "CDHash=") {
			return strings.TrimPrefix(l, "CDHash=")
		}
	}
	return ""
}

// treeSum: a cheap identity of a bundle (its executables' signatures change with every build)
func treeSum(app string) string {
	var b strings.Builder
	for _, f := range []string{"Contents/MacOS/Live Remote", "Contents/MacOS/" + helperExe, "Contents/MacOS/lrsetup", "Contents/Resources/payload/manifest.json"} {
		s, _ := sha256File(filepath.Join(app, f))
		b.WriteString(s)
	}
	return b.String()
}

func uninstallApp(rep *reporter) error {
	app := installedApp()
	if app == "" {
		rep.emit("app", OK, "not installed")
		return nil
	}
	if err := os.RemoveAll(app); err != nil {
		rep.emit("app", Fail, "%v", err)
		return err
	}
	rep.emit("app", OK, "removed %s", app)
	return nil
}

func installHelper(p *Payload, rep *reporter) error {
	want := helperPlist(installedApp())
	have, _ := os.ReadFile(helperPlistPath())
	h := helperInfo()
	st, _ := readHelperStatus()
	switch {
	case string(have) != string(want) || h.Registered != "enabled" || h.Failed || !h.Running:
		// (re)load: the plist is new or changed, or the job is not running (a replaced program needs a fresh
		// bootstrap: launchd checks the code it was loaded with)
		helperUnload()
		if err := os.MkdirAll(filepath.Dir(helperPlistPath()), 0o755); err != nil {
			rep.emit("helper", Fail, "%v", err)
			return err
		}
		if err := writeAtomic(helperPlistPath(), want, 0o644); err != nil {
			rep.emit("helper", Fail, "%v", err)
			return err
		}
		if err := helperLoad(); err != nil {
			rep.emit("helper", Fail, "launchd did not load the helper: %v", err)
			return err
		}
	case st == nil || st.Version != p.Version:
		// the same plist, a new app: start the helper again from the new program (unload and load: launchd checks
		// the code a job was loaded with)
		helperUnload()
		if err := helperLoad(); err != nil {
			rep.emit("helper", Fail, "launchd did not load the helper: %v", err)
			return err
		}
	}
	for i := 0; i < 20; i++ {
		if st, _ := readHelperStatus(); st != nil && st.Version == p.Version && pidAlive(st.PID) {
			rep.emit("helper", OK, "running (%s)", st.Version)
			return nil
		}
		time.Sleep(250 * time.Millisecond)
	}
	if helperInfo().Running {
		rep.emit("helper", Warn, "running, but it did not report its version yet")
		return nil
	}
	rep.emit("helper", Fail, "loaded but not running: see ~/Library/Logs/LiveRemote/helper.log")
	return fmt.Errorf("helper not running")
}

func uninstallHelper(rep *reporter) {
	helperUnload()
	if err := os.Remove(helperPlistPath()); err != nil && !os.IsNotExist(err) {
		rep.emit("helper", Warn, "%v", err)
		return
	}
	rep.emit("helper", OK, "stopped and removed")
}
