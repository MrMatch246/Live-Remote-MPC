package main

// The MPC's SSH access. Developer mode starts the MPC's sshd open: /data/ssh/sshd_config.d/allow-access.conf, read
// before the system's configuration, lets root in with no password and no key. With that file emptied the system's
// configuration rules: keys only, from /data/ssh/authorized_keys. Switching the Developer Panel off and on wipes
// /data/ssh, which makes it open again with no keys (the way back from any lock).
//
// The rules here: Live Remote only adds its own key line and only ever removes that line. Locking and opening are the
// user's explicit choices; a lock undoes itself on the MPC unless a fresh connection with this computer's key gets in
// and one without a key is refused. Files on the MPC are rewritten only if they did not change since they were read.

import (
	"bufio"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

// the MPC's side; variables so the tests run the same scripts against a local folder
var (
	mpcSSHDir    = "/data/ssh"
	sshdCheck    = "/usr/sbin/sshd -t"             // the configuration is valid
	sshdSettings = "/usr/sbin/sshd -T 2>/dev/null" // the settings in effect
	sshdRestart  = "systemctl restart sshd"        // KillMode=process: open sessions stay
	lockWait     = 40                              // seconds a lock waits for its confirmation
)

// developer mode's allow-access.conf, written back by "open" when the original was not kept
const stockAllowAccess = `# To lock down access to SSH keys, delete the content of this file and add
# your key to /data/ssh/authorized_keys
#
# If you want to adjust the configuration, feel free to edit this file; it
# loads before any system configuration and thus takes precedence.

PermitRootLogin yes
PermitEmptyPasswords yes

AuthenticationMethods none

PasswordAuthentication yes
`

func lockedAllowAccess() string {
	return "# Key-only access, chosen in Live Remote: only the keys in /data/ssh/authorized_keys get in.\n" +
		"# Developer mode's original of this file: /data/ssh/allow-access.conf.orig (lrsetup mpc ssh open puts it back).\n"
}

const (
	SSHOpen    = "open"     // anyone on the network gets in as root, no password, no key
	SSHKeyOnly = "key-only" // only the keys in authorized_keys
	SSHUnknown = "unknown"  // a configuration this installer does not read
)

// SSHKey is one line of the MPC's authorized_keys, as Status shows it.
type SSHKey struct {
	Type    string `json:"type"`
	Comment string `json:"comment"`
	Ours    bool   `json:"ours"` // this computer's Live Remote key
}

// SSHAccess is the MPC's SSH access as found, plus what this computer knows about it (lrsetup mpc ssh status --json).
type SSHAccess struct {
	Mode     string   `json:"mode"`
	Keys     []SSHKey `json:"keys"`
	Ours     bool     `json:"ours"`           // this computer's key is among them
	Orig     bool     `json:"orig"`           // developer mode's allow-access.conf is kept beside it
	LeftOpen bool     `json:"left_open"`      // the user chose to leave it open
	Host     string   `json:"host,omitempty"` // the ~/.ssh/config Host that uses this computer's key for the MPC
	Suggest  string   `json:"suggest"`        // a free Host name for it
	KeyFile  string   `json:"key_file"`       // this computer's private key
	Address  string   `json:"address"`        // the MPC's
	keysText string   // authorized_keys as read
	keysSum  string   // its SHA-256 ("" = no file)
}

// ---- authorized_keys ----

type authLine struct {
	Type, Blob, Comment string
}

// parseKeyLine: one authorized_keys line (options first are allowed); ok false for blank lines, comments, others
func parseKeyLine(l string) (authLine, bool) {
	f := strings.Fields(l)
	if len(f) == 0 || strings.HasPrefix(f[0], "#") {
		return authLine{}, false
	}
	for i := 0; i+1 < len(f); i++ {
		if isKeyType(f[i]) {
			return authLine{Type: f[i], Blob: f[i+1], Comment: strings.Join(f[i+2:], " ")}, true
		}
	}
	return authLine{}, false
}

func isKeyType(t string) bool {
	return strings.HasPrefix(t, "ssh-") || strings.HasPrefix(t, "ecdsa-sha2-") || strings.HasPrefix(t, "sk-ssh-") ||
		strings.HasPrefix(t, "sk-ecdsa-")
}

func parseKeys(text, ours string) []SSHKey {
	o, _ := parseKeyLine(ours)
	var out []SSHKey
	for _, l := range strings.Split(text, "\n") {
		if k, ok := parseKeyLine(l); ok {
			out = append(out, SSHKey{Type: k.Type, Comment: k.Comment, Ours: o.Blob != "" && k.Blob == o.Blob})
		}
	}
	return out
}

// hasKey: the key (by its type and data, whatever its comment) is in the text
func hasKey(text, key string) bool {
	k, ok := parseKeyLine(key)
	if !ok {
		return false
	}
	for _, l := range strings.Split(text, "\n") {
		if x, ok := parseKeyLine(l); ok && x.Blob == k.Blob {
			return true
		}
	}
	return false
}

// appendKey: the text with the key appended as its own line, every other line as it was; unchanged if it is there
func appendKey(text, key string) (string, bool) {
	key = strings.TrimSpace(key)
	if hasKey(text, key) {
		return text, false
	}
	if text != "" && !strings.HasSuffix(text, "\n") {
		text += "\n"
	}
	return text + key + "\n", true
}

// removeKey: the text without the lines carrying this key; every other line stays as it was
func removeKey(text, key string) (string, bool) {
	k, ok := parseKeyLine(key)
	if !ok {
		return text, false
	}
	lines := strings.SplitAfter(text, "\n")
	var b strings.Builder
	changed := false
	for _, l := range lines {
		if x, ok := parseKeyLine(l); ok && x.Blob == k.Blob {
			changed = true
			continue
		}
		b.WriteString(l)
	}
	return b.String(), changed
}

// readPublicKeys: the public keys in a file the user picked (one or more lines)
func readPublicKeys(path string) ([]string, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	if bytes.Contains(b, []byte("PRIVATE KEY")) {
		return nil, fmt.Errorf("%s is a private key: choose its .pub file", path)
	}
	var keys []string
	for _, l := range strings.Split(string(b), "\n") {
		l = strings.TrimSpace(l)
		if _, ok := parseKeyLine(l); ok {
			keys = append(keys, l)
		} else if l != "" && !strings.HasPrefix(l, "#") {
			return nil, fmt.Errorf("%s: not a public key line: %.40s", path, l)
		}
	}
	if len(keys) == 0 {
		return nil, fmt.Errorf("%s holds no public key", path)
	}
	return keys, nil
}

// ---- the mode ----

// sshMode: open or key-only, from sshd's settings in effect (sshd -T), or, without them, from allow-access.conf over
// the system's own configuration (key-only). sshd keeps the first value it reads, and allow-access.conf is read first.
func sshMode(effective, conf string) string {
	kv := map[string]string{}
	set := func(k, v string) {
		k = strings.ToLower(k)
		if _, ok := kv[k]; !ok {
			kv[k] = strings.ToLower(v)
		}
	}
	if strings.TrimSpace(effective) != "" {
		for _, l := range strings.Split(effective, "\n") {
			if f := strings.Fields(l); len(f) >= 2 {
				set(f[0], strings.Join(f[1:], " "))
			}
		}
	} else {
		for _, l := range strings.Split(conf, "\n") {
			f := strings.Fields(l)
			if len(f) == 0 || strings.HasPrefix(f[0], "#") {
				continue
			}
			if strings.EqualFold(f[0], "Match") {
				break
			}
			if len(f) >= 2 {
				set(f[0], strings.Join(f[1:], " "))
			}
		}
		for k, v := range map[string]string{"permitrootlogin": "prohibit-password", "passwordauthentication": "no",
			"permitemptypasswords": "no", "authenticationmethods": "any", "pubkeyauthentication": "yes"} {
			set(k, v)
		}
	}
	switch {
	case kv["authenticationmethods"] == "none":
		return SSHOpen
	case kv["permitemptypasswords"] == "yes" && kv["passwordauthentication"] == "yes" && kv["permitrootlogin"] == "yes":
		return SSHOpen // root's password is empty
	case kv["pubkeyauthentication"] != "no":
		return SSHKeyOnly
	}
	return SSHUnknown
}

// ---- the shell on the MPC (the tests use a local one) ----

type shell interface {
	run(script string, stdin []byte, timeout time.Duration) (string, error)
	command(ctx context.Context, script string) *exec.Cmd
}

func (c *mpcConn) command(ctx context.Context, script string) *exec.Cmd {
	return exec.CommandContext(ctx, sshBin(), append(c.args(6), "sh", "-c", shQuote(script))...)
}

// session: a script that keeps reading its stdin while it runs (the lock's confirmation)
type session struct {
	cmd    *exec.Cmd
	in     io.WriteCloser
	out    *bufio.Reader
	errb   bytes.Buffer
	cancel context.CancelFunc
	done   bool // waited for: its stderr is complete
}

func startSession(sh shell, script string, timeout time.Duration) (*session, error) {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	s := &session{cancel: cancel}
	s.cmd = sh.command(ctx, script)
	s.cmd.Stderr = &s.errb
	in, err := s.cmd.StdinPipe()
	if err != nil {
		cancel()
		return nil, err
	}
	out, err := s.cmd.StdoutPipe()
	if err != nil {
		cancel()
		return nil, err
	}
	s.in, s.out = in, bufio.NewReader(out)
	if err := s.cmd.Start(); err != nil {
		cancel()
		return nil, err
	}
	return s, nil
}

// expect: the next line the script prints ("" and an error when it ended first)
func (s *session) expect() (string, error) {
	l, err := s.out.ReadString('\n')
	if err != nil {
		s.wait()
		msg := strings.TrimSpace(s.errb.String())
		if msg == "" {
			msg = "the connection to the MPC ended"
		}
		return "", errors.New(explainSSH(msg))
	}
	return strings.TrimSpace(l), nil
}

func (s *session) send(line string) { io.WriteString(s.in, line+"\n") }

func (s *session) wait() {
	if !s.done {
		s.in.Close()
		s.cmd.Wait()
		s.done = true
	}
}

func (s *session) close() {
	s.wait()
	s.cancel()
}

// ---- reading and writing the MPC's files ----

func readSSHAccess(sh shell) (*SSHAccess, error) {
	d := mpcSSHDir
	out, err := sh.run(fmt.Sprintf(`echo @sshd
%s | grep -iE '^(authenticationmethods|permitemptypasswords|passwordauthentication|permitrootlogin|pubkeyauthentication) '
echo @conf
cat %s/sshd_config.d/allow-access.conf 2>/dev/null
echo @orig
[ -f %s/allow-access.conf.orig ] && echo yes
echo @sum
[ -f %s/authorized_keys ] && sha256sum %s/authorized_keys | cut -d' ' -f1
echo @keys
cat %s/authorized_keys 2>/dev/null
true`, sshdSettings, d, d, d, d, d), nil, 15*time.Second)
	if err != nil {
		return nil, err
	}
	// the sections in their order: a section ends only at the next one's marker, so file contents cannot fake one
	order := []string{"sshd", "conf", "orig", "sum", "keys"}
	sec := make([]strings.Builder, len(order))
	cur := -1
	for _, l := range strings.SplitAfter(out, "\n") {
		if cur+1 < len(order) && strings.TrimSpace(l) == "@"+order[cur+1] {
			cur++
			continue
		}
		if cur >= 0 {
			sec[cur].WriteString(l)
		}
	}
	get := func(k string) string {
		for i, n := range order {
			if n == k {
				return sec[i].String()
			}
		}
		return ""
	}
	a := &SSHAccess{Mode: sshMode(get("sshd"), get("conf")), Orig: strings.TrimSpace(get("orig")) == "yes",
		keysText: get("keys"), keysSum: strings.TrimSpace(get("sum"))}
	ours := publicKey()
	a.Keys = parseKeys(a.keysText, ours)
	a.Ours = ours != "" && hasKey(a.keysText, ours)
	return a, nil
}

// writeKeys: authorized_keys replaced, only if it is still what was read (sum; "" = there was none)
func writeKeys(sh shell, was, sum, text string) error {
	if text == was {
		return nil
	}
	d := mpcSSHDir
	_, err := sh.run(fmt.Sprintf(`f=%s/authorized_keys
cur=""; [ -f "$f" ] && cur=$(sha256sum "$f" | cut -d' ' -f1)
[ "$cur" = %s ] || { echo "the MPC's authorized_keys changed meanwhile: nothing written, try again" >&2; exit 4; }
mkdir -p %s && cat > "$f.new" && chmod 600 "$f.new" && mv "$f.new" "$f" && sync`, d, shQuote(sum), d), []byte(text), 15*time.Second)
	return err
}

func sumOf(s string) string { h := sha256.Sum256([]byte(s)); return hex.EncodeToString(h[:]) }

// addKeys: the keys appended to the MPC's authorized_keys (each once); returns how many were new
func addKeys(sh shell, keys ...string) (int, error) {
	a, err := readSSHAccess(sh)
	if err != nil {
		return 0, err
	}
	text, n := a.keysText, 0
	for _, k := range keys {
		var ch bool
		if text, ch = appendKey(text, k); ch {
			n++
		}
	}
	return n, writeKeys(sh, a.keysText, a.keysSum, text)
}

// removeOurKey: this computer's line taken out of the MPC's authorized_keys, nothing else
func removeOurKey(sh shell) (bool, error) {
	a, err := readSSHAccess(sh)
	if err != nil {
		return false, err
	}
	text, ch := removeKey(a.keysText, publicKey())
	if !ch {
		return false, nil
	}
	return true, writeKeys(sh, a.keysText, a.keysSum, text)
}

// lockScript: key-only, with developer mode's file kept as .orig (once) and the one in place as .prev; then waits for
// "keep" on its stdin. Anything else, the end of the connection or no answer in time puts .prev back: a lock that
// does not let this computer in never stays.
func lockScript() string {
	d := mpcSSHDir
	return fmt.Sprintf(`d=%s; f=$d/sshd_config.d/allow-access.conf; p=$d/allow-access.conf.prev
trap '' HUP
mkdir -p $d/sshd_config.d || exit 1
if [ ! -f $d/allow-access.conf.orig ]; then
  if [ -f "$f" ] && grep -q '^[[:space:]]*[^#[:space:]]' "$f"; then cp "$f" $d/allow-access.conf.orig; else printf '%%s' %s > $d/allow-access.conf.orig; fi
fi
rm -f "$p" "$p.none"; if [ -f "$f" ]; then cp "$f" "$p"; else : > "$p.none"; fi
back() { if [ -f "$p.none" ]; then rm -f "$f"; else cp "$p" "$f"; fi; rm -f "$p" "$p.none"; sync; }
printf '%%s' %s > "$f.new" && mv "$f.new" "$f" || { back; echo "could not write $f" >&2; exit 1; }
if ! %s >/dev/null 2>&1; then back; echo "sshd does not accept the key-only setting: nothing changed" >&2; exit 3; fi
sync
%s || { back; echo "could not restart sshd: nothing changed" >&2; exit 3; }
echo locked
if read -t %d ans && [ "$ans" = keep ]; then rm -f "$p" "$p.none"; echo kept; exit 0; fi
back
%s
echo undone`, d, shQuote(stockAllowAccess), shQuote(lockedAllowAccess()), sshdCheck, sshdRestart, lockWait, sshdRestart)
}

// lockWithCheck: locks, runs check (fresh connections from this computer), keeps the lock only if it passes
func lockWithCheck(sh shell, check func() error) error {
	s, err := startSession(sh, lockScript(), time.Duration(lockWait+30)*time.Second)
	if err != nil {
		return err
	}
	defer s.close()
	l, err := s.expect()
	if err != nil {
		return err
	}
	if l != "locked" {
		return fmt.Errorf("unexpected answer from the MPC: %s", l)
	}
	if cerr := check(); cerr != nil {
		s.send("undo")
		if l, _ := s.expect(); l != "undone" {
			return fmt.Errorf("%v; undoing the lock was not confirmed: check with lrsetup mpc ssh status", cerr)
		}
		return fmt.Errorf("%v: the lock was undone, SSH is as before", cerr)
	}
	s.send("keep")
	if l, err := s.expect(); err != nil || l != "kept" {
		return fmt.Errorf("the MPC did not confirm the lock (%v): check with lrsetup mpc ssh status", err)
	}
	return nil
}

// openScript: developer mode's allow-access.conf back (the kept original, else the stock one)
func openScript() string {
	d := mpcSSHDir
	return fmt.Sprintf(`d=%s; f=$d/sshd_config.d/allow-access.conf
mkdir -p $d/sshd_config.d || exit 1
if [ -f $d/allow-access.conf.orig ] && grep -q '^[[:space:]]*[^#[:space:]]' $d/allow-access.conf.orig; then cp $d/allow-access.conf.orig "$f.new"
else printf '%%s' %s > "$f.new"; fi
had=0; [ -f "$f" ] && { cp "$f" "$f.prev-open"; had=1; }
mv "$f.new" "$f" || exit 1
if ! %s >/dev/null 2>&1; then
  if [ $had = 1 ]; then mv "$f.prev-open" "$f"; else rm -f "$f"; fi
  echo "sshd does not accept developer mode's setting: nothing changed" >&2; exit 3
fi
rm -f "$f.prev-open"; sync
%s`, d, shQuote(stockAllowAccess), sshdCheck, sshdRestart)
}

// ---- the commands (lrsetup mpc ssh ...) ----

// anonymous: a connection without any key or password (what anyone on the network could try)
func anonymousGetsIn(ip string) (bool, error) {
	c := &mpcConn{IP: ip, anon: true}
	_, err := c.run("true", nil, 12*time.Second)
	if err == nil {
		return true, nil
	}
	if strings.Contains(err.Error(), "does not accept") {
		return false, nil
	}
	return false, err
}

// ownKeyGetsIn: a fresh connection with this computer's key (sshd may take a moment after its restart)
func ownKeyGetsIn(ip string) error {
	var err error
	for i := 0; i < 4; i++ {
		if _, err = (&mpcConn{IP: ip}).run("true", nil, 12*time.Second); err == nil {
			return nil
		}
		time.Sleep(time.Second)
	}
	return fmt.Errorf("this computer's key did not get in after the lock (%v)", err)
}

// sshLock: key-only. Our key goes in first; extra keys (the user's own) too. Kept only when a fresh connection with
// our key gets in and one without a key is refused.
func sshLock(ip string, extra []string, rep *reporter) error {
	c := &mpcConn{IP: ip, patient: true}
	keys := append([]string{publicKey()}, extra...)
	n, err := addKeys(c, keys...)
	if err != nil {
		return err
	}
	if n > 0 && len(extra) > 0 {
		rep.emit("ssh", OK, "your key is on the MPC")
	}
	a, err := readSSHAccess(c)
	if err != nil {
		return err
	}
	if !a.Ours {
		return errors.New("this computer's key is not in the MPC's authorized_keys: nothing locked")
	}
	if a.Mode == SSHKeyOnly {
		rep.emit("ssh", OK, "SSH on the MPC is key-only already (%s)", keyList(a.Keys))
		return nil
	}
	rep.emit("ssh", Wait, "locking SSH to keys, then checking with fresh connections")
	err = lockWithCheck(c, func() error {
		if err := ownKeyGetsIn(ip); err != nil {
			return err
		}
		in, err := anonymousGetsIn(ip)
		if err != nil {
			return fmt.Errorf("could not check that the MPC refuses a connection without a key (%v)", err)
		}
		if in {
			return errors.New("the MPC still let in a connection without a key")
		}
		return nil
	})
	if err != nil {
		rep.emit("ssh", Fail, "%v", err)
		return err
	}
	s := loadSettings()
	s.SSHLeftOpen = false
	saveSettings(s)
	if a, err = readSSHAccess(c); err == nil {
		rep.emit("ssh", OK, "SSH on the MPC is key-only now (%s)", keyList(a.Keys))
	}
	return nil
}

// sshOpenAgain: developer mode's setting back (anyone on the network gets in); our key stays
func sshOpenAgain(ip string, rep *reporter) error {
	c := &mpcConn{IP: ip, patient: true}
	a, err := readSSHAccess(c)
	if err != nil {
		return err
	}
	if a.Mode != SSHOpen {
		if _, err := c.run(openScript(), nil, 30*time.Second); err != nil {
			return err
		}
		if a, err = readSSHAccess(c); err != nil {
			return err
		}
		if a.Mode != SSHOpen {
			return errors.New("developer mode's setting is back, but sshd still asks for a key")
		}
	}
	s := loadSettings()
	s.SSHLeftOpen = true
	saveSettings(s)
	rep.emit("ssh", Warn, "SSH on the MPC is open to everyone on your network (no password, no key): your choice, Status keeps showing it")
	return nil
}

func keyList(ks []SSHKey) string {
	var names []string
	for _, k := range ks {
		n := k.Comment
		if n == "" {
			n = "a key without a name (" + k.Type + ")"
		}
		if k.Ours {
			n += " (this computer)"
		}
		names = append(names, n)
	}
	if len(names) == 1 {
		return "1 key: " + names[0]
	}
	return fmt.Sprintf("%d keys: %s", len(names), strings.Join(names, ", "))
}

// sshCheck: the check Status shows
func sshCheck(a *SSHAccess, leftOpen bool) Check {
	fix := &Action{ID: "ssh-choice", Label: "Choose…", Args: "mpc ssh lock"}
	switch a.Mode {
	case SSHOpen:
		d := "open to everyone on your network: anyone can log in as root, no password, no key (developer mode's default)"
		if leftOpen {
			d += "; you chose to leave it open"
		}
		return Check{ID: "ssh", Title: "SSH access to the MPC", State: Warn, Detail: d, Fix: fix}
	case SSHKeyOnly:
		fix.Label, fix.Args = "Change…", "mpc ssh status"
		return Check{ID: "ssh", Title: "SSH access to the MPC", State: OK, Detail: "key-only (" + keyList(a.Keys) + ")", Fix: fix}
	}
	return Check{ID: "ssh", Title: "SSH access to the MPC", State: Info, Detail: "a setting of its own (neither developer mode's open one nor key-only)"}
}

// ---- ~/.ssh/config: "Use in Terminal" ----

const sshConfigMark = "# Live Remote: its key for the MPC (removed when Live Remote is uninstalled with its settings)"

func sshConfigPath() string { return filepath.Join(home(), ".ssh", "config") }

// sshConfigHosts: every name of every Host line (patterns included)
func sshConfigHosts(text string) []string {
	var out []string
	for _, l := range strings.Split(text, "\n") {
		f := strings.Fields(l)
		if len(f) >= 2 && strings.EqualFold(f[0], "Host") {
			out = append(out, f[1:]...)
		}
	}
	return out
}

func sshConfigHas(text, name string) bool {
	for _, h := range sshConfigHosts(text) {
		if strings.EqualFold(h, name) {
			return true
		}
	}
	return false
}

// freeHostName: "mpc", else the first of mpc-live-remote, mpc-2, mpc-3 ... not taken
func freeHostName(text string) string {
	for _, n := range []string{"mpc", "mpc-live-remote"} {
		if !sshConfigHas(text, n) {
			return n
		}
	}
	for i := 2; ; i++ {
		if n := fmt.Sprintf("mpc-%d", i); !sshConfigHas(text, n) {
			return n
		}
	}
}

func validHostName(n string) bool {
	if n == "" || len(n) > 64 {
		return false
	}
	for _, r := range n {
		if !(r >= 'a' && r <= 'z' || r >= 'A' && r <= 'Z' || r >= '0' && r <= '9' || r == '-' || r == '_' || r == '.') {
			return false
		}
	}
	return true
}

func sshConfigBlock(name, ip, key string) string {
	return fmt.Sprintf("%s\nHost %s\n    HostName %s\n    User root\n    IdentityFile \"%s\"\n    IdentitiesOnly yes\n\n",
		sshConfigMark, name, ip, key)
}

// addSSHConfigHost: our Host block, before the first Host or Match (ssh keeps the first value it finds, so a later
// "Host *" cannot override it); a Host of that name already there is never touched
func addSSHConfigHost(text, name, ip, key string) (string, error) {
	if !validHostName(name) {
		return text, fmt.Errorf("%q is not a usable host name (letters, digits, - _ .)", name)
	}
	if sshConfigHas(text, name) {
		return text, fmt.Errorf("~/.ssh/config has a Host %s already: it stays as it is; choose another name (%s is free)", name, freeHostName(text))
	}
	lines := strings.SplitAfter(text, "\n")
	at := len(lines)
	for i, l := range lines {
		if f := strings.Fields(l); len(f) > 0 && (strings.EqualFold(f[0], "Host") || strings.EqualFold(f[0], "Match")) {
			at = i
			break
		}
	}
	head := strings.Join(lines[:at], "")
	if head != "" && !strings.HasSuffix(head, "\n") {
		head += "\n"
	}
	if head != "" && !strings.HasSuffix(head, "\n\n") && at < len(lines) {
		head += "\n"
	}
	return head + sshConfigBlock(name, ip, key) + strings.Join(lines[at:], ""), nil
}

// ourSSHConfigHost: the Host of our block, if it is there
func ourSSHConfigHost(text, key string) string {
	lines := strings.Split(text, "\n")
	for i := 0; i+1 < len(lines); i++ {
		if strings.TrimSpace(lines[i]) == sshConfigMark {
			if f := strings.Fields(lines[i+1]); len(f) == 2 && strings.EqualFold(f[0], "Host") && blockUses(lines[i+2:], key) {
				return f[1]
			}
		}
	}
	return ""
}

func blockUses(lines []string, key string) bool {
	for _, l := range lines {
		f := strings.Fields(l)
		if len(f) > 0 && (strings.EqualFold(f[0], "Host") || strings.EqualFold(f[0], "Match")) {
			return false
		}
		if len(f) >= 2 && strings.EqualFold(f[0], "IdentityFile") && strings.Trim(strings.Join(f[1:], " "), `"`) == key {
			return true
		}
	}
	return false
}

// removeSSHConfigHost: our block taken out (marked and using our key); everything else as it was
func removeSSHConfigHost(text, key string) (string, bool) {
	lines := strings.SplitAfter(text, "\n")
	for i := 0; i+1 < len(lines); i++ {
		if strings.TrimSpace(lines[i]) != sshConfigMark {
			continue
		}
		f := strings.Fields(lines[i+1])
		if len(f) != 2 || !strings.EqualFold(f[0], "Host") {
			continue
		}
		end := i + 2
		for end < len(lines) {
			g := strings.Fields(lines[end])
			if len(g) == 0 || strings.HasPrefix(g[0], "#") || strings.EqualFold(g[0], "Host") || strings.EqualFold(g[0], "Match") {
				break
			}
			end++
		}
		var block []string
		for _, l := range lines[i+2 : end] {
			block = append(block, strings.TrimRight(l, "\n"))
		}
		if !blockUses(block, key) {
			continue
		}
		if end < len(lines) && strings.TrimSpace(lines[end]) == "" {
			end++
		}
		return strings.Join(lines[:i], "") + strings.Join(lines[end:], ""), true
	}
	return text, false
}

// writeSSHConfig: ~/.ssh/config replaced as a whole (its mode kept; 600 for a new one)
func writeSSHConfig(text string) error {
	p := sshConfigPath()
	mode := os.FileMode(0o600)
	if st, err := os.Stat(p); err == nil {
		mode = st.Mode().Perm()
	}
	if err := os.MkdirAll(filepath.Dir(p), 0o700); err != nil {
		return err
	}
	return writeAtomic(p, []byte(text), mode)
}

func readSSHConfig() string {
	b, _ := os.ReadFile(sshConfigPath())
	return string(b)
}

// sshTerminal: a Host for the MPC in ~/.ssh/config, with this computer's key ("ssh <name>" in Terminal)
func sshTerminal(ip, name string, rep *reporter) error {
	text := readSSHConfig()
	if h := ourSSHConfigHost(text, mpcKey()); h != "" {
		rep.emit("terminal", OK, "~/.ssh/config has the MPC as %s already: in Terminal, ssh %s", h, h)
		return nil
	}
	if name == "" {
		name = freeHostName(text)
	}
	out, err := addSSHConfigHost(text, name, ip, mpcKey())
	if err != nil {
		rep.emit("terminal", Fail, "%v", err)
		return err
	}
	if err := writeSSHConfig(out); err != nil {
		rep.emit("terminal", Fail, "%v", err)
		return err
	}
	rep.emit("terminal", OK, "added Host %s to ~/.ssh/config: in Terminal, ssh %s", name, name)
	return nil
}

// sshStatus: the MPC's SSH access and this computer's side of it
func sshStatus(ip string) (*SSHAccess, error) {
	a, err := readSSHAccess(&mpcConn{IP: ip})
	if err != nil {
		return nil, err
	}
	text := readSSHConfig()
	a.LeftOpen = loadSettings().SSHLeftOpen
	a.Host = ourSSHConfigHost(text, mpcKey())
	a.Suggest = freeHostName(text)
	a.KeyFile = mpcKey()
	a.Address = ip
	if a.Keys == nil {
		a.Keys = []SSHKey{}
	}
	return a, nil
}

// ---- uninstall ----

// errSSHChoice: an uninstall that would leave the MPC key-only needs the user's choice first
var errSSHChoice = errors.New("SSH on the MPC is key-only and this computer's key gets in: choose --ssh keep (the key stays on the MPC and on this computer) or --ssh open (developer mode's open SSH again, the key goes)")

// sshOnUninstall: the MPC's SSH after Live Remote leaves it. Returns whether this computer's key must stay (someone
// relies on it to get in). choice: "" (only valid while open), "keep" or "open". anonIn: whether a connection
// without a key gets in now (the check that opening worked before our key goes).
func sshOnUninstall(c shell, a *SSHAccess, choice string, anonIn func() (bool, error), rep *reporter) (keep bool) {
	if !a.Ours {
		return false
	}
	if choice == "keep" {
		rep.emit("ssh", Info, "this computer's key stays on the MPC and in %s; SSH on the MPC stays %s (%s)", supportDir(), a.Mode, keyList(a.Keys))
		return true
	}
	if a.Mode == SSHKeyOnly {
		if _, err := c.run(openScript(), nil, 30*time.Second); err != nil {
			rep.emit("ssh", Fail, "opening SSH again failed (%v): this computer's key stays", err)
			return true
		}
		if in, err := anonIn(); err != nil || !in {
			rep.emit("ssh", Fail, "SSH on the MPC did not open again: this computer's key stays")
			return true
		}
		rep.emit("ssh", Warn, "SSH on the MPC is open again: anyone on your network can log in (developer mode's default)")
	} else if a.Mode != SSHOpen {
		rep.emit("ssh", Info, "SSH on the MPC has a setting of its own: this computer's key stays on it")
		return true
	}
	if _, err := removeOurKey(c); err != nil {
		rep.emit("ssh", Warn, "this computer's key could not be taken off the MPC (%v)", err)
		return true
	}
	rep.emit("ssh", OK, "this computer's key is off the MPC; the other keys stay")
	return false
}
