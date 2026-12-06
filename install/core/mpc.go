package main

import (
	"bufio"
	"bytes"
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"time"
)

// The MPC side, over SSH (developer mode: Preferences > Enhancements > Developer Panel starts the MPC's SSH server,
// root, at first with no password at all). The system's ssh is used (macOS and Windows 10+ have OpenSSH), with the
// installer's own key and known hosts, so nothing depends on the user's SSH setup; files go over the SSH channel
// itself ("cat > file", then checked by SHA-256), so neither scp nor sftp matters.

const mpcDir = "/data/liveremote"

func mpcKey() string        { return filepath.Join(supportDir(), "mpc_key") }
func mpcKnownHosts() string { return filepath.Join(supportDir(), "known_hosts") }

// knownHostsOpt: the file for ssh's UserKnownHostsFile, quoted: the option takes a list of files separated by spaces,
// and the path has one ("Application Support")
func knownHostsOpt() string { return `"` + mpcKnownHosts() + `"` }

func sshBin() string {
	if runtime.GOOS == "windows" {
		if p := filepath.Join(os.Getenv("SystemRoot"), "System32", "OpenSSH", "ssh.exe"); fileExists(p) {
			return p
		}
		return "ssh.exe"
	}
	return "/usr/bin/ssh"
}

func fileExists(p string) bool { _, err := os.Stat(p); return err == nil }

func ensureKey() error {
	if fileExists(mpcKey()) {
		return nil
	}
	if err := os.MkdirAll(supportDir(), 0o755); err != nil {
		return err
	}
	kg := "ssh-keygen"
	if runtime.GOOS != "windows" {
		kg = "/usr/bin/ssh-keygen"
	}
	out, err := exec.Command(kg, "-q", "-t", "ed25519", "-N", "", "-C", "Live Remote on "+computerName(), "-f", mpcKey()).CombinedOutput()
	if err != nil {
		return fmt.Errorf("ssh-keygen: %v: %s", err, out)
	}
	return nil
}

func publicKey() string {
	b, _ := os.ReadFile(mpcKey() + ".pub")
	return strings.TrimSpace(string(b))
}

// An SSH target: our own key, or (only while pairing) the user's own SSH setup for that host.
type mpcConn struct {
	IP      string
	alias   string // the user's ~/.ssh/config Host that reaches it ("" = our key)
	anon    bool   // no key and no password: what anyone on the network could try (the SSH lock's check)
	patient bool   // install, uninstall, start, stop: ride out a short network outage (below)
}

func (c *mpcConn) args(timeout int) []string {
	common := []string{"-o", "BatchMode=yes", "-o", fmt.Sprintf("ConnectTimeout=%d", timeout), "-o", "ServerAliveInterval=5",
		"-o", "ServerAliveCountMax=3", "-o", "LogLevel=ERROR"}
	if c.alias != "" {
		return append(common, c.alias)
	}
	nullCfg := "/dev/null"
	if runtime.GOOS == "windows" {
		nullCfg = "NUL"
	}
	if c.anon {
		return append(common, "-F", nullCfg, "-o", "PubkeyAuthentication=no", "-o", "PasswordAuthentication=no",
			"-o", "KbdInteractiveAuthentication=no", "-o", "StrictHostKeyChecking=accept-new", "-o", "UserKnownHostsFile="+knownHostsOpt(),
			"root@"+c.IP)
	}
	return append(common, "-F", nullCfg, "-i", mpcKey(), "-o", "IdentitiesOnly=yes", "-o", "StrictHostKeyChecking=accept-new",
		"-o", "UserKnownHostsFile="+knownHostsOpt(), "-o", "PubkeyAcceptedAlgorithms=+ssh-ed25519", "root@"+c.IP)
}

// run a shell script on the MPC (BusyBox sh); stdin optional. A patient connection tries again after a connection that
// failed or was cut (ssh's exit 255, not a refusal of the key): happens on macOS 27 for a few seconds after an update
// replaced the helper and the app, where every program's connection to the MPC stalled ("No route to host", also
// plain ssh's). Every script sent is safe to run again (uploads go to .new and are checked).
func (c *mpcConn) run(script string, stdin []byte, timeout time.Duration) (string, error) {
	tries := 1
	if c.patient {
		tries = 4
	}
	for i := 1; ; i++ {
		out, transient, err := c.runOnce(script, stdin, timeout)
		if err == nil || !transient || i >= tries {
			return out, err
		}
		time.Sleep(time.Duration(i) * 2 * time.Second)
	}
}

func (c *mpcConn) runOnce(script string, stdin []byte, timeout time.Duration) (string, bool, error) {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	cmd := exec.CommandContext(ctx, sshBin(), append(c.args(6), "sh", "-c", shQuote(script))...)
	if stdin != nil {
		cmd.Stdin = bytes.NewReader(stdin)
	}
	var out, errb bytes.Buffer
	cmd.Stdout, cmd.Stderr = &out, &errb
	err := cmd.Run()
	if ctx.Err() != nil {
		return out.String(), false, errors.New("the MPC did not answer in time")
	}
	if err != nil {
		msg := strings.TrimSpace(errb.String())
		if msg == "" {
			msg = err.Error()
		}
		var ee *exec.ExitError
		transient := errors.As(err, &ee) && ee.ExitCode() == 255 && !strings.Contains(msg, "Permission denied") &&
			!strings.Contains(msg, "IDENTIFICATION HAS CHANGED") && !strings.Contains(msg, "Connection refused")
		return out.String(), transient, errors.New(explainSSH(msg))
	}
	return out.String(), false, nil
}

func shQuote(s string) string { return "'" + strings.ReplaceAll(s, "'", `'\''`) + "'" }

func explainSSH(msg string) string {
	switch {
	case strings.Contains(msg, "No route to host"):
		return "no route to the MPC (" + msg + "): on a Mac this is what a missing Local Network permission looks like; also check the address"
	case strings.Contains(msg, "Connection refused"):
		return "the MPC refused SSH: is its Developer Panel on (Preferences > Enhancements)?"
	case strings.Contains(msg, "timed out"), strings.Contains(msg, "Operation timed out"):
		return "the MPC did not answer: is it on, on the same network, at this address?"
	case strings.Contains(msg, "Permission denied"):
		return "the MPC does not accept this computer's key yet (pair it first)"
	case msg == "exit status 255":
		return "the connection to the MPC was cut before it answered: a firewall on this Mac asking, or set to deny?"
	case strings.Contains(msg, "REMOTE HOST IDENTIFICATION HAS CHANGED"):
		return "the MPC's identity changed (another device at this address, or the MPC was reset): forget it and pair again"
	}
	return msg
}

// ---- finding the MPC: it announces itself over Bonjour (inMusic's "_inmusic-device._tcp", the MPC's network MIDI
// service, with its host name and device name). Asked through the system's mDNS service (discover_*.go): nothing
// here probes the network. A typed address is the fallback. ----

type Candidate struct {
	IP     string `json:"ip"`
	Name   string `json:"name"`   // the device's name ("MPC One+ A125...")
	Host   string `json:"host"`   // its host name ("mpc.local")
	IsMPC  bool   `json:"is_mpc"` // an MPC (not a Force or another inMusic device)
	Paired bool   `json:"paired"` // this computer's key works (only known for the remembered MPC)
	Detail string `json:"detail"`
}

func findMPCs(timeout time.Duration) []Candidate {
	out := discover(timeout)
	s := loadSettings()
	for i := range out {
		out[i].IsMPC = strings.Contains(out[i].Name, "MPC")
		if out[i].IP == s.MPC {
			out[i].Paired = true
			out[i].Detail = "set up"
		}
	}
	sort.SliceStable(out, func(i, j int) bool { return out[i].IsMPC && !out[j].IsMPC })
	return out
}

// ---- pairing: our key into the MPC's authorized keys ----

func sshConfigAliases(ip string) []string {
	f, err := os.Open(filepath.Join(home(), ".ssh", "config"))
	if err != nil {
		return nil
	}
	defer f.Close()
	var out []string
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		fs := strings.Fields(sc.Text())
		if len(fs) < 2 || !strings.EqualFold(fs[0], "Host") {
			continue
		}
		for _, h := range fs[1:] {
			if strings.ContainsAny(h, "*?!") {
				continue
			}
			g, err := exec.Command(sshBin(), "-G", h).Output()
			if err == nil && strings.Contains(string(g), "\nhostname "+ip+"\n") {
				out = append(out, h)
			}
		}
	}
	return out
}

// pair: makes our key work. Returns how access was gained.
func pair(ip string) (string, error) {
	if err := ensureKey(); err != nil {
		return "", err
	}
	own := &mpcConn{IP: ip}
	model, err := own.run("cat /proc/device-tree/model", nil, 10*time.Second)
	if err != nil && !strings.Contains(err.Error(), "does not accept") {
		return "", err
	}
	var via *mpcConn
	how := ""
	if err == nil {
		via, how = own, "open"
	} else {
		for _, a := range sshConfigAliases(ip) {
			c := &mpcConn{IP: ip, alias: a}
			if m, e := c.run("cat /proc/device-tree/model", nil, 10*time.Second); e == nil {
				via, how, model = c, "your SSH setup, host "+a, m
				break
			}
		}
		if via == nil {
			c := &mpcConn{IP: ip, alias: "root@" + ip}
			if m, e := c.run("cat /proc/device-tree/model", nil, 10*time.Second); e == nil {
				via, how, model = c, "your SSH keys", m
			}
		}
	}
	if via == nil {
		return "", fmt.Errorf("the MPC accepts only known keys and none of this computer's works. Add this key to its /data/ssh/authorized_keys:\n%s", publicKey())
	}
	if !strings.Contains(model, "MPC") && !strings.Contains(model, "Force") {
		return "", fmt.Errorf("%s is not an MPC (%s)", ip, strings.TrimSpace(model))
	}
	// only our line is added: every other key, and the MPC's SSH setting, stay as they are
	if _, err := addKeys(via, publicKey()); err != nil {
		return "", err
	}
	if how != "open" { // the key is in now: from here on our own key is used
		if _, err := own.run("true", nil, 10*time.Second); err != nil {
			return "", fmt.Errorf("the key was added but does not work yet: %v", err)
		}
	}
	return how, nil
}
