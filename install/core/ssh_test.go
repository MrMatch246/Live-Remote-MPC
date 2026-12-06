package main

import (
	"bytes"
	"context"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// The MPC's SSH handling, with the scripts the MPC runs run by a local shell against a temporary folder.

const (
	devKey   = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIDevDevDevDevDevDevDevDevDevDevDevDevDevDev me@desktop"
	ourKey   = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOurOurOurOurOurOurOurOurOurOurOurOurOurOur Live Remote on Test Mac"
	userKey  = "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQUserUserUserUserUserUserUserUserUser me@laptop"
	optedKey = `from="10.0.0.*",no-pty ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOptOptOptOptOptOptOptOptOptOptOptOptOpt backup`
)

type localShell struct{}

func (localShell) command(ctx context.Context, script string) *exec.Cmd {
	return exec.CommandContext(ctx, "/bin/sh", "-c", script)
}

func (l localShell) run(script string, stdin []byte, timeout time.Duration) (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	cmd := l.command(ctx, script)
	if stdin != nil {
		cmd.Stdin = bytes.NewReader(stdin)
	}
	var out, errb bytes.Buffer
	cmd.Stdout, cmd.Stderr = &out, &errb
	if err := cmd.Run(); err != nil {
		return out.String(), errors.New(strings.TrimSpace(errb.String() + " " + err.Error()))
	}
	return out.String(), nil
}

// fakeMPC: a temporary /data/ssh and home; returns the /data/ssh folder
func fakeMPC(t *testing.T, conf, keys string) string {
	t.Helper()
	root := t.TempDir()
	d := filepath.Join(root, "data-ssh")
	os.MkdirAll(filepath.Join(d, "sshd_config.d"), 0o755)
	if conf != "" {
		os.WriteFile(filepath.Join(d, "sshd_config.d", "allow-access.conf"), []byte(conf), 0o644)
	}
	if keys != "" {
		os.WriteFile(filepath.Join(d, "authorized_keys"), []byte(keys), 0o600)
	}
	h := filepath.Join(root, "home")
	t.Setenv("HOME", h)
	os.MkdirAll(supportDir(), 0o755)
	os.WriteFile(mpcKey()+".pub", []byte(ourKey+"\n"), 0o644)
	os.WriteFile(mpcKey(), []byte("private"), 0o600)

	saved := []string{mpcSSHDir, sshdCheck, sshdSettings, sshdRestart}
	savedWait := lockWait
	mpcSSHDir, sshdCheck, sshdSettings = d, "true", "true"
	sshdRestart = "echo restart >> " + shQuote(filepath.Join(root, "restarts"))
	lockWait = 5
	t.Cleanup(func() {
		mpcSSHDir, sshdCheck, sshdSettings, sshdRestart = saved[0], saved[1], saved[2], saved[3]
		lockWait = savedWait
	})
	return d
}

func read(t *testing.T, p string) string {
	t.Helper()
	b, err := os.ReadFile(p)
	if err != nil {
		t.Fatalf("%s: %v", p, err)
	}
	return string(b)
}

func restarts(d string) int {
	b, _ := os.ReadFile(filepath.Join(filepath.Dir(d), "restarts"))
	return strings.Count(string(b), "restart")
}

func quiet() *reporter { return &reporter{out: &bytes.Buffer{}} }

func TestAppendKeyKeepsOtherKeys(t *testing.T) {
	// no newline at the end: our line must not be glued to the last one
	in := devKey + "\n# a note\n" + optedKey
	out, ch := appendKey(in, ourKey)
	if !ch || out != in+"\n"+ourKey+"\n" {
		t.Fatalf("append: %q", out)
	}
	// the same key with another comment is there already
	again, ch := appendKey(out, strings.Replace(ourKey, "Test Mac", "renamed", 1))
	if ch || again != out {
		t.Fatalf("duplicate appended: %q", again)
	}
	if o, ch := appendKey("", ourKey); !ch || o != ourKey+"\n" {
		t.Fatalf("empty file: %q", o)
	}
	ks := parseKeys(out, ourKey)
	if len(ks) != 3 || ks[1].Comment != "backup" || !ks[2].Ours || ks[0].Ours {
		t.Fatalf("parse: %+v", ks)
	}
}

func TestRemoveKeyOnlyOurs(t *testing.T) {
	in := devKey + "\n\n# keep me\n" + ourKey + "\n" + optedKey + "\n"
	out, ch := removeKey(in, ourKey)
	if !ch || out != devKey+"\n\n# keep me\n"+optedKey+"\n" {
		t.Fatalf("remove: %q", out)
	}
	if o, ch := removeKey(out, ourKey); ch || o != out {
		t.Fatal("removed something that was not ours")
	}
}

func TestSSHMode(t *testing.T) {
	cases := []struct{ eff, conf, want string }{
		{"", stockAllowAccess, SSHOpen},
		{"", lockedAllowAccess(), SSHKeyOnly},
		{"", "", SSHKeyOnly},
		{"", "PermitRootLogin yes\nPermitEmptyPasswords yes\nPasswordAuthentication yes\n", SSHOpen},
		{"", "# AuthenticationMethods none\n", SSHKeyOnly},
		{"", "PubkeyAuthentication no\n", SSHUnknown},
		{"permitrootlogin yes\npubkeyauthentication yes\npasswordauthentication yes\npermitemptypasswords yes\nauthenticationmethods none\n", "", SSHOpen},
		{"permitrootlogin without-password\npubkeyauthentication yes\npasswordauthentication no\npermitemptypasswords no\nauthenticationmethods any\n", stockAllowAccess, SSHKeyOnly},
	}
	for i, c := range cases {
		if got := sshMode(c.eff, c.conf); got != c.want {
			t.Errorf("case %d: %s, want %s", i, got, c.want)
		}
	}
}

func TestReadAndAddKeys(t *testing.T) {
	d := fakeMPC(t, stockAllowAccess, devKey) // no newline at the end
	a, err := readSSHAccess(localShell{})
	if err != nil {
		t.Fatal(err)
	}
	if a.Mode != SSHOpen || a.Ours || len(a.Keys) != 1 || a.Keys[0].Comment != "me@desktop" || a.keysSum != sumOf(devKey) {
		t.Fatalf("read: %+v", a)
	}
	if n, err := addKeys(localShell{}, ourKey, userKey, ourKey); err != nil || n != 2 {
		t.Fatalf("add: %d %v", n, err)
	}
	if got := read(t, filepath.Join(d, "authorized_keys")); got != devKey+"\n"+ourKey+"\n"+userKey+"\n" {
		t.Fatalf("authorized_keys: %q", got)
	}
	if st, _ := os.Stat(filepath.Join(d, "authorized_keys")); st.Mode().Perm() != 0o600 {
		t.Fatalf("mode %v", st.Mode())
	}
	if n, err := addKeys(localShell{}, ourKey); err != nil || n != 0 {
		t.Fatalf("again: %d %v", n, err)
	}
	// a file that changed after it was read is not overwritten
	a, _ = readSSHAccess(localShell{})
	os.WriteFile(filepath.Join(d, "authorized_keys"), []byte(devKey+"\n"), 0o600)
	if err := writeKeys(localShell{}, a.keysText, a.keysSum, a.keysText+"x\n"); err == nil || !strings.Contains(err.Error(), "changed meanwhile") {
		t.Fatalf("stale write: %v", err)
	}
	if got := read(t, filepath.Join(d, "authorized_keys")); got != devKey+"\n" {
		t.Fatalf("stale write changed the file: %q", got)
	}
	// no file at all yet
	os.Remove(filepath.Join(d, "authorized_keys"))
	if n, err := addKeys(localShell{}, ourKey); err != nil || n != 1 || read(t, filepath.Join(d, "authorized_keys")) != ourKey+"\n" {
		t.Fatalf("new file: %d %v", n, err)
	}
}

func TestLockKeptWhenTheCheckPasses(t *testing.T) {
	d := fakeMPC(t, stockAllowAccess, devKey+"\n"+ourKey+"\n")
	if err := lockWithCheck(localShell{}, func() error { return nil }); err != nil {
		t.Fatal(err)
	}
	conf := filepath.Join(d, "sshd_config.d", "allow-access.conf")
	if read(t, conf) != lockedAllowAccess() || read(t, filepath.Join(d, "allow-access.conf.orig")) != stockAllowAccess {
		t.Fatal("not locked, or the original not kept")
	}
	if fileExists(filepath.Join(d, "allow-access.conf.prev")) || restarts(d) != 1 {
		t.Fatalf("leftover .prev or %d restarts", restarts(d))
	}
	if a, _ := readSSHAccess(localShell{}); a.Mode != SSHKeyOnly || !a.Ours || len(a.Keys) != 2 {
		t.Fatalf("after: %+v", a)
	}
	if got := read(t, filepath.Join(d, "authorized_keys")); got != devKey+"\n"+ourKey+"\n" {
		t.Fatalf("keys changed: %q", got)
	}
}

func TestLockUndoneWhenTheCheckFails(t *testing.T) {
	d := fakeMPC(t, stockAllowAccess, ourKey+"\n")
	conf := filepath.Join(d, "sshd_config.d", "allow-access.conf")
	err := lockWithCheck(localShell{}, func() error {
		if read(t, conf) != lockedAllowAccess() {
			t.Error("not locked while checking")
		}
		return errors.New("this computer's key did not get in")
	})
	if err == nil || !strings.Contains(err.Error(), "undone") {
		t.Fatalf("err %v", err)
	}
	if read(t, conf) != stockAllowAccess || restarts(d) != 2 {
		t.Fatalf("not undone: %q, %d restarts", read(t, conf), restarts(d))
	}
}

func TestLockUndoneWhenTheConnectionEnds(t *testing.T) {
	// the computer goes away during the check: stdin ends, the MPC puts the setting back by itself
	d := fakeMPC(t, "# the user's own setting\nPermitRootLogin yes\nAuthenticationMethods none\n", ourKey+"\n")
	conf := filepath.Join(d, "sshd_config.d", "allow-access.conf")
	orig := filepath.Join(d, "allow-access.conf.orig")
	os.WriteFile(orig, []byte("kept from before\n"), 0o644)
	out, err := localShell{}.run(lockScript(), []byte{}, 20*time.Second)
	if err != nil || !strings.Contains(out, "undone") {
		t.Fatalf("%q %v", out, err)
	}
	if !strings.HasPrefix(read(t, conf), "# the user's own setting") || read(t, orig) != "kept from before\n" {
		t.Fatal("setting or original changed")
	}
	// no file before the lock: none after the undo
	os.Remove(conf)
	if out, err := (localShell{}).run(lockScript(), []byte("no\n"), 20*time.Second); err != nil || !strings.Contains(out, "undone") || fileExists(conf) {
		t.Fatalf("no file: %q %v %v", out, err, fileExists(conf))
	}
}

func TestLockRefusedByInvalidConfig(t *testing.T) {
	d := fakeMPC(t, stockAllowAccess, ourKey+"\n")
	sshdCheck = "false"
	if err := lockWithCheck(localShell{}, func() error { t.Error("checked"); return nil }); err == nil {
		t.Fatal("no error")
	}
	if read(t, filepath.Join(d, "sshd_config.d", "allow-access.conf")) != stockAllowAccess || restarts(d) != 0 {
		t.Fatal("changed")
	}
}

func TestOpenAgain(t *testing.T) {
	d := fakeMPC(t, lockedAllowAccess(), ourKey+"\n")
	conf := filepath.Join(d, "sshd_config.d", "allow-access.conf")
	orig := filepath.Join(d, "allow-access.conf.orig")
	os.WriteFile(orig, []byte(stockAllowAccess+"# kept\n"), 0o644)
	if _, err := (localShell{}).run(openScript(), nil, 10*time.Second); err != nil {
		t.Fatal(err)
	}
	if read(t, conf) != stockAllowAccess+"# kept\n" || restarts(d) != 1 {
		t.Fatalf("from .orig: %q", read(t, conf))
	}
	// without the original: developer mode's stock file
	os.WriteFile(conf, []byte(""), 0o644)
	os.Remove(orig)
	if _, err := (localShell{}).run(openScript(), nil, 10*time.Second); err != nil {
		t.Fatal(err)
	}
	if read(t, conf) != stockAllowAccess {
		t.Fatalf("stock: %q", read(t, conf))
	}
	if a, _ := readSSHAccess(localShell{}); a.Mode != SSHOpen {
		t.Fatal("not open")
	}
	// an invalid result puts the file back
	os.WriteFile(conf, []byte(lockedAllowAccess()), 0o644)
	sshdCheck = "false"
	if _, err := (localShell{}).run(openScript(), nil, 10*time.Second); err == nil || read(t, conf) != lockedAllowAccess() {
		t.Fatalf("invalid: %v %q", err, read(t, conf))
	}
}

func TestUninstallKeepWhileKeyOnly(t *testing.T) {
	d := fakeMPC(t, lockedAllowAccess(), devKey+"\n"+ourKey+"\n")
	a, _ := readSSHAccess(localShell{})
	if keep := sshOnUninstall(localShell{}, a, "keep", func() (bool, error) { t.Error("checked"); return false, nil }, quiet()); !keep {
		t.Fatal("key not kept")
	}
	if read(t, filepath.Join(d, "authorized_keys")) != devKey+"\n"+ourKey+"\n" ||
		read(t, filepath.Join(d, "sshd_config.d", "allow-access.conf")) != lockedAllowAccess() {
		t.Fatal("changed")
	}
	purgeSupport(true, quiet())
	if !fileExists(mpcKey()) || !fileExists(mpcKey()+".pub") {
		t.Fatal("key files removed while the MPC relies on them")
	}
}

func TestUninstallOpenAgain(t *testing.T) {
	d := fakeMPC(t, lockedAllowAccess(), devKey+"\n"+ourKey+"\n")
	a, _ := readSSHAccess(localShell{})
	if keep := sshOnUninstall(localShell{}, a, "open", func() (bool, error) { return true, nil }, quiet()); keep {
		t.Fatal("key kept")
	}
	if read(t, filepath.Join(d, "authorized_keys")) != devKey+"\n" ||
		read(t, filepath.Join(d, "sshd_config.d", "allow-access.conf")) != stockAllowAccess {
		t.Fatal("not opened, or keys wrong")
	}
	os.WriteFile(filepath.Join(supportDir(), "settings.json"), []byte("{}"), 0o644)
	os.WriteFile(filepath.Join(supportDir(), "known_hosts"), []byte("x"), 0o644)
	purgeSupport(false, quiet())
	if fileExists(supportDir()) {
		t.Fatal("support folder left")
	}
}

func TestUninstallOpenFailsKeepsKey(t *testing.T) {
	d := fakeMPC(t, lockedAllowAccess(), ourKey+"\n")
	a, _ := readSSHAccess(localShell{})
	// sshd still asks for a key after opening: our key must stay, or nobody gets in
	if keep := sshOnUninstall(localShell{}, a, "open", func() (bool, error) { return false, nil }, quiet()); !keep {
		t.Fatal("key dropped")
	}
	if read(t, filepath.Join(d, "authorized_keys")) != ourKey+"\n" {
		t.Fatal("key removed")
	}
}

func TestUninstallWhileOpenRemovesOnlyOurLine(t *testing.T) {
	d := fakeMPC(t, stockAllowAccess, devKey+"\n"+ourKey+"\n"+userKey+"\n")
	a, _ := readSSHAccess(localShell{})
	if keep := sshOnUninstall(localShell{}, a, "", nil, quiet()); keep {
		t.Fatal("key kept")
	}
	if read(t, filepath.Join(d, "authorized_keys")) != devKey+"\n"+userKey+"\n" || restarts(d) != 0 {
		t.Fatal("wrong")
	}
}

func TestSSHConfigHost(t *testing.T) {
	key := "/home/x/Library/Application Support/LiveRemote/mpc_key"
	user := "Include ~/.orbstack/ssh/config\n\nHost mpc\n    HostName 10.0.0.5\n\nHost *\n    User me\n"
	if _, err := addSSHConfigHost(user, "mpc", "10.0.0.9", key); err == nil || !strings.Contains(err.Error(), "mpc-live-remote is free") {
		t.Fatalf("existing Host: %v", err)
	}
	if n := freeHostName(user); n != "mpc-live-remote" {
		t.Fatal(n)
	}
	if _, err := addSSHConfigHost(user, "bad name", "10.0.0.9", key); err == nil {
		t.Fatal("bad name accepted")
	}
	out, err := addSSHConfigHost(user, "mpc-live-remote", "10.0.0.9", key)
	if err != nil {
		t.Fatal(err)
	}
	want := "Include ~/.orbstack/ssh/config\n\n" + sshConfigBlock("mpc-live-remote", "10.0.0.9", key) + "Host mpc\n    HostName 10.0.0.5\n\nHost *\n    User me\n"
	if out != want {
		t.Fatalf("got\n%s\nwant\n%s", out, want)
	}
	if h := ourSSHConfigHost(out, key); h != "mpc-live-remote" {
		t.Fatal(h)
	}
	if h := ourSSHConfigHost(out, "/other/key"); h != "" {
		t.Fatal("another key's block taken for ours")
	}
	back, ch := removeSSHConfigHost(out, key)
	if !ch || back != user {
		t.Fatalf("remove:\n%q\n%q", back, user)
	}
	// a file without any Host, and none at all
	if o, _ := addSSHConfigHost("ServerAliveInterval 30", "mpc", "1.2.3.4", key); o != "ServerAliveInterval 30\n"+sshConfigBlock("mpc", "1.2.3.4", key) {
		t.Fatalf("%q", o)
	}
	if o, _ := addSSHConfigHost("", "mpc", "1.2.3.4", key); o != sshConfigBlock("mpc", "1.2.3.4", key) {
		t.Fatalf("%q", o)
	}
}

func TestSSHTerminalWritesOnlyNewHosts(t *testing.T) {
	fakeMPC(t, stockAllowAccess, "")
	p := sshConfigPath()
	os.MkdirAll(filepath.Dir(p), 0o700)
	user := "Host mpc\n    HostName 192.0.2.1\n    User root\n"
	os.WriteFile(p, []byte(user), 0o644)
	if err := sshTerminal("192.0.2.7", "mpc", quiet()); err == nil {
		t.Fatal("overwrote an existing Host")
	}
	if read(t, p) != user {
		t.Fatal("changed")
	}
	if err := sshTerminal("192.0.2.7", "", quiet()); err != nil {
		t.Fatal(err)
	}
	got := read(t, p)
	if !strings.Contains(got, "Host mpc-live-remote\n    HostName 192.0.2.7\n    User root\n    IdentityFile \""+mpcKey()+"\"\n    IdentitiesOnly yes\n") ||
		!strings.HasSuffix(got, user) {
		t.Fatalf("%s", got)
	}
	if st, _ := os.Stat(p); st.Mode().Perm() != 0o644 {
		t.Fatal("mode changed")
	}
	// a second time: nothing added
	sshTerminal("192.0.2.7", "", quiet())
	if read(t, p) != got {
		t.Fatal("added twice")
	}
	// the purge takes our block out again, the user's stays
	purgeSupport(false, quiet())
	if read(t, p) != user {
		t.Fatalf("after purge: %q", read(t, p))
	}
}

func TestReadPublicKeys(t *testing.T) {
	dir := t.TempDir()
	p := filepath.Join(dir, "id.pub")
	os.WriteFile(p, []byte(userKey+"\n"), 0o644)
	if k, err := readPublicKeys(p); err != nil || len(k) != 1 || k[0] != userKey {
		t.Fatalf("%v %v", k, err)
	}
	os.WriteFile(p, []byte("-----BEGIN OPENSSH PRIVATE KEY-----\nxx\n"), 0o600)
	if _, err := readPublicKeys(p); err == nil {
		t.Fatal("private key accepted")
	}
	os.WriteFile(p, []byte("hello\n"), 0o644)
	if _, err := readPublicKeys(p); err == nil {
		t.Fatal("junk accepted")
	}
}

// TestScriptsOnTheMPC: the same scripts with the MPC's own shell (BusyBox) and tools, in a scratch folder there (the
// MPC's SSH setting is not touched). LR_TEST_MPC=<ssh destination>, e.g. a Host of ~/.ssh/config.
func TestScriptsOnTheMPC(t *testing.T) {
	dest := os.Getenv("LR_TEST_MPC")
	if dest == "" {
		t.Skip("LR_TEST_MPC not set")
	}
	c := &mpcConn{alias: dest}
	fakeMPC(t, "", "")
	mpcSSHDir = "/tmp/lr-ssh-test"
	sshdRestart = "echo restart >> /tmp/lr-ssh-test/restarts"
	setup := func(conf, keys string) {
		t.Helper()
		script := "rm -rf /tmp/lr-ssh-test && mkdir -p /tmp/lr-ssh-test/sshd_config.d && cd /tmp/lr-ssh-test && printf '%s' " +
			shQuote(conf) + " > sshd_config.d/allow-access.conf && printf '%s' " + shQuote(keys) + " > authorized_keys"
		if _, err := c.run(script, nil, 10*time.Second); err != nil {
			t.Fatal(err)
		}
	}
	get := func(p string) string {
		out, _ := c.run("cat /tmp/lr-ssh-test/"+p, nil, 10*time.Second)
		return out
	}
	defer c.run("rm -rf /tmp/lr-ssh-test", nil, 10*time.Second)

	setup(stockAllowAccess, devKey)
	if a, err := readSSHAccess(c); err != nil || a.Mode != SSHOpen || len(a.Keys) != 1 || a.keysSum != sumOf(devKey) {
		t.Fatalf("read: %+v %v", a, err)
	}
	if n, err := addKeys(c, ourKey); err != nil || n != 1 || get("authorized_keys") != devKey+"\n"+ourKey+"\n" {
		t.Fatalf("add: %v %q", err, get("authorized_keys"))
	}
	if err := lockWithCheck(c, func() error { return nil }); err != nil {
		t.Fatal(err)
	}
	if get("sshd_config.d/allow-access.conf") != lockedAllowAccess() || get("allow-access.conf.orig") != stockAllowAccess {
		t.Fatal("lock")
	}
	setup(stockAllowAccess, ourKey+"\n")
	if err := lockWithCheck(c, func() error { return errors.New("no") }); err == nil || get("sshd_config.d/allow-access.conf") != stockAllowAccess {
		t.Fatalf("undo: %v", err)
	}
	if out, err := c.run(lockScript(), []byte{}, 20*time.Second); err != nil || !strings.Contains(out, "undone") ||
		get("sshd_config.d/allow-access.conf") != stockAllowAccess {
		t.Fatalf("connection end: %q %v", out, err)
	}
	setup(lockedAllowAccess(), ourKey+"\n")
	if _, err := c.run(openScript(), nil, 10*time.Second); err != nil || get("sshd_config.d/allow-access.conf") != stockAllowAccess {
		t.Fatalf("open: %v", err)
	}
	if ch, err := removeOurKey(c); err != nil || !ch || get("authorized_keys") != "" {
		t.Fatalf("remove: %v %q", err, get("authorized_keys"))
	}
}
