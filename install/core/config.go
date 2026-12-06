package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

// Settings the installer keeps (supportDir()/settings.json): where the MPC is.
type Settings struct {
	MPC      string `json:"mpc,omitempty"`       // its address
	MPCHost  string `json:"mpc_host,omitempty"`  // its Bonjour host name (e.g. mpc.local): a changed address is found again
	MPCDrive string `json:"mpc_drive,omitempty"` // the drive the launcher plugin went to
	// the user chose to leave the MPC's SSH open (lrsetup mpc ssh open): the app stops offering the lock after pairing;
	// Status keeps the warning
	SSHLeftOpen bool `json:"ssh_left_open,omitempty"`
}

func settingsPath() string { return filepath.Join(supportDir(), "settings.json") }

func loadSettings() Settings {
	var s Settings
	if b, err := os.ReadFile(settingsPath()); err == nil {
		_ = json.Unmarshal(b, &s)
	}
	return s
}

func saveSettings(s Settings) error {
	if err := os.MkdirAll(supportDir(), 0o755); err != nil {
		return err
	}
	b, _ := json.MarshalIndent(s, "", "  ")
	return writeAtomic(settingsPath(), b, 0o644)
}

// The LiveRemote script reads the MPC's address from here (live/LiveRemote/__init__.py _read_host).
func scriptConfigDir() string { return filepath.Join(home(), ".config", "live-remote") }

func writeMPCHost(ip string) error {
	if err := os.MkdirAll(scriptConfigDir(), 0o755); err != nil {
		return err
	}
	return writeAtomic(filepath.Join(scriptConfigDir(), "mpc_host"), []byte(ip+"\n"), 0o644)
}

func home() string {
	h, err := os.UserHomeDir()
	if err != nil {
		return "."
	}
	return h
}

func writeAtomic(path string, b []byte, mode os.FileMode) error {
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, b, mode); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

// ---- the payload: everything an installer of this version installs ----

// Manifest is payload/manifest.json, written by install/build.sh.
type Manifest struct {
	Version string            `json:"version"`
	Built   string            `json:"built"`
	Dev     bool              `json:"dev,omitempty"` // a development build (install/build.sh --dev): test hooks and dev tools
	Files   map[string]string `json:"files"`         // payload-relative path -> sha256
}

type Payload struct {
	Dir string
	Manifest
}

// findPayload: --payload, else beside the program (inside the app: Contents/Resources/payload).
func findPayload(flag string) (*Payload, error) {
	cands := []string{}
	if flag != "" {
		cands = append(cands, flag)
	}
	if exe, err := os.Executable(); err == nil {
		d := filepath.Dir(exe)
		cands = append(cands, filepath.Join(d, "..", "Resources", "payload"), filepath.Join(d, "payload"))
	}
	for _, c := range cands {
		b, err := os.ReadFile(filepath.Join(c, "manifest.json"))
		if err != nil {
			continue
		}
		p := &Payload{Dir: filepath.Clean(c)}
		if err := json.Unmarshal(b, &p.Manifest); err != nil {
			return nil, err
		}
		return p, nil
	}
	return nil, errors.New("no payload (manifest.json) found: run from the Live Remote app or pass --payload")
}

// files under a payload directory, payload-relative, sorted
func (p *Payload) list(sub string) []string {
	var out []string
	for f := range p.Files {
		if strings.HasPrefix(f, sub+"/") {
			out = append(out, f)
		}
	}
	sort.Strings(out)
	return out
}

func (p *Payload) path(rel string) string { return filepath.Join(p.Dir, filepath.FromSlash(rel)) }

func sha256File(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	if _, err := io.Copy(h, f); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

func copyFile(src, dst string, mode os.FileMode) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	tmp := dst + ".lrtmp"
	out, err := os.OpenFile(tmp, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, mode)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		out.Close()
		os.Remove(tmp)
		return err
	}
	if err := out.Close(); err != nil {
		os.Remove(tmp)
		return err
	}
	return os.Rename(tmp, dst)
}

// helper status (helper/core/lrh_main.c write_status)
type HelperStatus struct {
	Version       string  `json:"version"`
	PID           int     `json:"pid"`
	Time          float64 `json:"time"`
	MIDI          bool    `json:"midi"`
	LiveRunning   bool    `json:"live_running"`
	Realtime      string  `json:"realtime"`
	Frames        int64   `json:"frames"`
	MPC           string  `json:"mpc"`
	MPCHeardAgo   float64 `json:"mpc_heard_ago"`
	ScriptMPC     string  `json:"script_mpc"`
	Hellos        int64   `json:"hellos"`
	Commands      int64   `json:"commands"`
	Relayed       int64   `json:"relayed"`
	SendErrors    int64   `json:"send_errors"`
	LastSendError string  `json:"last_send_error"`
}

func readHelperStatus() (*HelperStatus, error) {
	b, err := os.ReadFile(filepath.Join(supportDir(), "helper-status.json"))
	if err != nil {
		return nil, err
	}
	var s HelperStatus
	if err := json.Unmarshal(b, &s); err != nil {
		return nil, err
	}
	return &s, nil
}

// the script's status (live/LiveRemote/setupstatus.py)
type LiveStatus struct {
	Time          float64  `json:"time"`
	PID           int      `json:"pid"`
	Script        string   `json:"script"`
	Live          string   `json:"live"`
	Surfaces      []string `json:"surfaces"`
	Push2Realtime bool     `json:"push2_realtime"`
	Link          bool     `json:"link"`
	MPCHost       string   `json:"mpc_host"`
}

func readLiveStatus() (*LiveStatus, error) {
	b, err := os.ReadFile(filepath.Join(scriptConfigDir(), "live_status.json"))
	if err != nil {
		return nil, err
	}
	var s LiveStatus
	if err := json.Unmarshal(b, &s); err != nil {
		return nil, err
	}
	return &s, nil
}
