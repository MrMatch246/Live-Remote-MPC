//go:build darwin

package main

import (
	"os"
)

func computerTitle() string             { return "This Mac" }
func prefsFileSuffix() string           { return "/Preferences.cfg" }
func readFile(p string) (string, error) { b, err := os.ReadFile(p); return string(b), err }

func platformComputerChecks(g *Group, p *Payload, hs *HelperStatus) {
	app := installedApp()
	switch {
	case app == "":
		g.add(Check{ID: "app", Title: "Live Remote app", State: Fail, Detail: "not in Applications", Fix: &Action{ID: "run", Label: "Install", Args: "install computer"}})
	case appVersion(app) != p.Version:
		g.add(Check{ID: "app", Title: "Live Remote app", State: Warn, Detail: app + " is version " + appVersion(app) + ", this installer is " + p.Version,
			Fix: &Action{ID: "run", Label: "Update", Args: "install computer"}})
	default:
		g.add(Check{ID: "app", Title: "Live Remote app", State: OK, Detail: app})
	}
	if app == "" {
		return
	}
	h := helperInfo()
	switch {
	case h.Registered == "disabled":
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Fail, Detail: "installed, but not loaded (switched off in Login Items?)",
			Fix: &Action{ID: "run", Label: "Start it", Args: "helper restart",
				Steps: "If it stays off: System Settings > General > Login Items & Extensions, under Allow in the Background: switch Live Remote Helper on."}})
	case h.Registered != "enabled":
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Fail, Detail: "not installed",
			Fix: &Action{ID: "run", Label: "Install", Args: "install computer"}})
	case h.Failed:
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Fail, Detail: "launchd could not start it",
			Fix: &Action{ID: "run", Label: "Restart it", Args: "helper restart"}})
	case hs == nil:
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Fail, Detail: "loaded, but not running (log: ~/Library/Logs/LiveRemote/helper.log)",
			Fix: &Action{ID: "run", Label: "Restart it", Args: "helper restart"}})
	case hs.Version != p.Version:
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: Warn, Detail: "runs version " + hs.Version + ", installed is " + p.Version,
			Fix: &Action{ID: "run", Label: "Restart it", Args: "helper restart"}})
	default:
		g.add(Check{ID: "helper", Title: "Live Remote helper", State: OK, Detail: "running (" + hs.Version + ")"})
	}
	if hs != nil {
		if hs.MIDI {
			g.add(Check{ID: "midi", Title: "MIDI ports", State: OK, Detail: "\"" + padsPort + "\" and \"" + devicesPort + "\""})
		} else {
			g.add(Check{ID: "midi", Title: "MIDI ports", State: Fail, Detail: "the helper could not create its MIDI ports"})
		}
	}
}

func platformPermissionChecks(g *Group, hs *HelperStatus, liveOn bool) {
	rules, err := localNetworkRules()
	lnURL := openSettingsLocalNetwork()
	if err != nil {
		g.add(Check{ID: "ln", Title: "Local Network", State: Unknown, Detail: "macOS's list could not be read: " + err.Error()})
	} else {
		found, allowed, _ := lnState(rules, "com.ableton.live")
		switch {
		case allowed:
			g.add(Check{ID: "ln-live", Title: "Local Network: Ableton Live", State: OK, Detail: "allowed (Link and audio from Live)"})
		case found:
			g.add(Check{ID: "ln-live", Title: "Local Network: Ableton Live", State: Fail, Detail: "switched off: Link and audio from Live cannot reach the MPC",
				Fix: &Action{ID: "open", Label: "Open Local Network", URL: lnURL, Steps: "System Settings > Privacy & Security > Local Network: switch Ableton Live on."}})
		default:
			g.add(Check{ID: "ln-live", Title: "Local Network: Ableton Live", State: Wait, Detail: "not asked yet: macOS asks when Live first uses Link; answer Allow",
				Fix: &Action{ID: "open", Label: "Open Local Network", URL: lnURL}})
		}
		found, allowed, n := lnState(rules, appBundleID)
		heard := hs != nil && hs.MPCHeardAgo >= 0 && hs.MPCHeardAgo < 5
		switch {
		case allowed || heard:
			det := "allowed"
			if n > 1 {
				det += " (listed more than once; harmless)"
			}
			g.add(Check{ID: "ln-lr", Title: "Local Network: Live Remote", State: OK, Detail: det})
		case found:
			g.add(Check{ID: "ln-lr", Title: "Local Network: Live Remote", State: Fail, Detail: "switched off: the helper cannot reach the MPC",
				Fix: &Action{ID: "open", Label: "Open Local Network", URL: lnURL, Steps: "System Settings > Privacy & Security > Local Network: switch Live Remote on."}})
		default:
			g.add(Check{ID: "ln-lr", Title: "Local Network: Live Remote", State: Wait, Detail: "not asked yet: macOS asks once the MPC is found; answer Allow"})
		}
	}
}
