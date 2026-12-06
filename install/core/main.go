package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"net"
	"os"
	"strings"
	"time"
)

const usage = `lrsetup: install, update, remove and check Live Remote (the MPC as a remote for Ableton Live).

  lrsetup status [--no-mpc]            every link of the chain, and what to do about each
  lrsetup install [computer|mpc|all]   install or update (default: all); the same command updates
  lrsetup uninstall [computer|mpc|all] [--purge] [--ssh keep|open]
                                       remove (--purge: the settings and this computer's MPC key too); while the
                                       MPC's SSH is key-only, --ssh says whether this computer's key stays (keep)
                                       or developer mode's open SSH comes back (open)
  lrsetup mpc find                     the MPCs that announce themselves on this computer's networks (Bonjour)
  lrsetup mpc use <address>            pair with the MPC there (adds this computer's key) and remember it
  lrsetup mpc ssh [status]             the MPC's SSH access: open to everyone on the network, or key-only (which keys)
  lrsetup mpc ssh lock [--key <file>]  key-only: only the keys in the MPC's authorized_keys get in (--key adds your
                                       own public key first); undone by itself unless this computer's key gets in
  lrsetup mpc ssh open                 developer mode's open SSH (anyone on the network, no password), by choice
  lrsetup mpc ssh add-key <file>       add a public key (yours) to the MPC's authorized_keys
  lrsetup mpc ssh terminal [<name>]    add Host <name> for the MPC to ~/.ssh/config with this computer's key
                                       ("ssh <name>" in Terminal); an existing Host is never changed
  lrsetup mpc start | stop             start Live Remote on the MPC / exit it (the MPC app comes back)
  lrsetup mpc restart-app              restart the MPC app so it lists the launcher (unsaved MPC work is lost)
  lrsetup helper restart               restart the helper
  lrsetup version

Options: --json (machine-readable, for the app), --payload <dir> (development: install/build/payload).
`

func main() {
	args := os.Args[1:]
	fs := flag.NewFlagSet("lrsetup", flag.ContinueOnError)
	asJSON := fs.Bool("json", false, "")
	payloadDir := fs.String("payload", "", "")
	purge := fs.Bool("purge", false, "")
	noMPC := fs.Bool("no-mpc", false, "")
	sshChoice := fs.String("ssh", "", "")
	keyFile := fs.String("key", "", "")
	var pos []string
	for len(args) > 0 { // flags anywhere
		if err := fs.Parse(args); err != nil {
			os.Exit(2)
		}
		args = fs.Args()
		if len(args) > 0 {
			pos = append(pos, args[0])
			args = args[1:]
		}
	}
	if len(pos) == 0 {
		fmt.Print(usage)
		os.Exit(2)
	}
	rep := &reporter{json: *asJSON, out: os.Stdout}
	p, perr := findPayload(*payloadDir)
	need := func() *Payload {
		if perr != nil {
			fail(*asJSON, perr)
		}
		return p
	}
	what := "all"
	if len(pos) > 1 {
		what = pos[1]
	}
	// network steps run from the installed copy: macOS asks Local Network per program path, and the installed
	// app's is the one the user allowed (handoff replaces this process, so it is not a new program to macOS)
	net := pos[0] == "status" && !*noMPC || pos[0] == "mpc" || pos[0] == "uninstall" && (what != "computer" || *purge) ||
		pos[0] == "install" && what == "mpc"
	if net {
		handoff(os.Args[1:])
	}
	switch pos[0] {
	case "version":
		fmt.Println(need().Version)
	case "status":
		r := buildReport(need(), !*noMPC)
		if *asJSON {
			b, _ := json.Marshal(r)
			fmt.Println(string(b))
		} else {
			r.writeText(os.Stdout)
		}
	case "install":
		pl := need()
		if what == "computer" || what == "all" {
			installLocal(pl, rep)
		}
		if (what == "mpc" || what == "all") && !rep.fail {
			s := loadSettings()
			if s.MPC == "" {
				rep.emit("mpc", Fail, "no MPC set up yet: lrsetup mpc use <address> (or mpc find)")
			} else {
				args := []string{"install", "mpc"}
				if *asJSON {
					args = append(args, "--json")
				}
				handoff(args) // the rest from the copy just installed
				mpcInstall(pl, s.MPC, rep)
			}
		}
	case "uninstall":
		if *sshChoice != "" && *sshChoice != "keep" && *sshChoice != "open" {
			rep.emit("ssh", Fail, "--ssh keep or --ssh open")
			break
		}
		// keepKey: this computer's MPC key stays (with --purge too) while anyone may rely on it to get into the MPC
		keepKey := false
		if what == "mpc" || what == "all" {
			if s := loadSettings(); s.MPC != "" {
				var err error
				if keepKey, err = mpcUninstall(s.MPC, *purge, *sshChoice, rep); errors.Is(err, errSSHChoice) {
					break
				}
			}
		} else if *purge {
			keepKey = keyStillNeeded(*sshChoice, rep)
		}
		if what == "computer" || what == "all" {
			uninstallLocal(*purge, keepKey, rep)
		}
	case "mpc":
		mpcCommand(pos[1:], *asJSON, *keyFile, rep)
	case "helper":
		if what == "restart" {
			if err := helperRestart(); err != nil {
				rep.emit("helper", Fail, "%v", err)
			} else {
				rep.emit("helper", OK, "restarted")
			}
		}
	default:
		fmt.Print(usage)
		os.Exit(2)
	}
	if rep.fail {
		os.Exit(1)
	}
}

func fail(asJSON bool, err error) {
	if asJSON {
		b, _ := json.Marshal(map[string]string{"error": err.Error()})
		fmt.Println(string(b))
	} else {
		fmt.Fprintln(os.Stderr, "lrsetup:", err)
	}
	os.Exit(1)
}

func mpcCommand(a []string, asJSON bool, keyFile string, rep *reporter) {
	if len(a) == 0 {
		fmt.Print(usage)
		os.Exit(2)
	}
	s := loadSettings()
	switch a[0] {
	case "find":
		c := findMPCs(3 * time.Second)
		if asJSON {
			b, _ := json.Marshal(c)
			fmt.Println(string(b))
			return
		}
		if len(c) == 0 {
			fmt.Println("no MPC announced itself on this computer's networks (is it on and connected? type its address instead)")
		}
		for _, x := range c {
			mark := "  "
			if x.IsMPC {
				mark = "* "
			}
			fmt.Printf("%s%-15s %s (%s)  %s\n", mark, x.IP, x.Name, x.Host, x.Detail)
		}
	case "use":
		if len(a) < 2 || net.ParseIP(a[1]) == nil {
			rep.emit("mpc", Fail, "lrsetup mpc use <IPv4 address>")
			return
		}
		ip := a[1]
		how, err := pair(ip)
		if err != nil {
			rep.emit("pair", Fail, "%v", err)
			return
		}
		s.MPC = ip
		s.MPCHost = ""
		for _, c := range discover(3 * time.Second) {
			if c.IP == ip {
				s.MPCHost = c.Host
			}
		}
		if err := saveSettings(s); err != nil {
			rep.emit("pair", Fail, "%v", err)
			return
		}
		writeMPCHost(ip)
		msg := "paired with the MPC at " + ip
		if how != "open" {
			msg += " (through " + how + ")"
		}
		rep.emit("pair", OK, "%s", msg)
		if a, err := readSSHAccess(&mpcConn{IP: ip}); err == nil {
			switch a.Mode {
			case SSHOpen:
				rep.emit("ssh", Warn, "SSH on the MPC is open to everyone on your network (no password, no key): lrsetup mpc ssh lock lets in only its keys, lrsetup mpc ssh open leaves it open")
			case SSHKeyOnly:
				rep.emit("ssh", OK, "SSH on the MPC is key-only (%s)", keyList(a.Keys))
			}
		}
	case "lock-ssh", "ssh":
		if s.MPC == "" {
			rep.emit("mpc", Fail, "no MPC set up yet")
			return
		}
		sub := "lock"
		if a[0] == "ssh" {
			sub = "status"
			if len(a) > 1 {
				sub = a[1]
			}
		}
		sshCommand(s.MPC, sub, a, asJSON, keyFile, rep)
	case "start", "stop", "restart-app":
		if s.MPC == "" {
			rep.emit("mpc", Fail, "no MPC set up yet")
			return
		}
		c := &mpcConn{IP: s.MPC, patient: true}
		var err error
		switch a[0] {
		case "start":
			err = mpcStart(c)
		case "stop":
			err = mpcStop(c)
		case "restart-app":
			err = mpcRestartApp(c)
		}
		if err != nil {
			rep.emit(a[0], Fail, "%v", err)
		} else {
			rep.emit(a[0], OK, "%s", map[string]string{"start": "Live Remote runs on the MPC", "stop": "Live Remote exited; the MPC app is back",
				"restart-app": "the MPC app restarted (it lists new plugins now)"}[a[0]])
		}
	default:
		fmt.Print(usage)
		os.Exit(2)
	}
}

// sshCommand: lrsetup mpc ssh status | lock | open | add-key <file> | terminal [<name>] (a: the arguments after "mpc")
func sshCommand(ip, sub string, a []string, asJSON bool, keyFile string, rep *reporter) {
	arg := ""
	if len(a) > 2 {
		arg = a[2]
	}
	switch sub {
	case "status":
		st, err := sshStatus(ip)
		if err != nil {
			if asJSON {
				fail(true, err)
			}
			rep.emit("ssh", Fail, "%v", err)
			return
		}
		if asJSON {
			b, _ := json.Marshal(st)
			fmt.Println(string(b))
			return
		}
		c := sshCheck(st, st.LeftOpen)
		rep.emit("ssh", c.State, "%s", c.Detail)
		if st.Host != "" {
			rep.emit("terminal", Info, "in Terminal: ssh %s", st.Host)
		} else {
			rep.emit("terminal", Info, "this computer's key: %s (lrsetup mpc ssh terminal adds a Host for it to ~/.ssh/config)", st.KeyFile)
		}
	case "lock":
		var extra []string
		if keyFile != "" {
			k, err := readPublicKeys(expandHome(keyFile))
			if err != nil {
				rep.emit("ssh", Fail, "%v", err)
				return
			}
			extra = k
		}
		if err := sshLock(ip, extra, rep); err != nil && !rep.fail {
			rep.emit("ssh", Fail, "%v", err)
		}
	case "open":
		if err := sshOpenAgain(ip, rep); err != nil {
			rep.emit("ssh", Fail, "%v", err)
		}
	case "add-key":
		if arg == "" {
			rep.emit("ssh", Fail, "lrsetup mpc ssh add-key <public key file>")
			return
		}
		k, err := readPublicKeys(expandHome(arg))
		if err != nil {
			rep.emit("ssh", Fail, "%v", err)
			return
		}
		n, err := addKeys(&mpcConn{IP: ip, patient: true}, k...)
		switch {
		case err != nil:
			rep.emit("ssh", Fail, "%v", err)
		case n == 0:
			rep.emit("ssh", OK, "the MPC has this key already")
		default:
			rep.emit("ssh", OK, "the key is on the MPC: it gets in with SSH whether the MPC is open or key-only")
		}
	case "terminal":
		sshTerminal(ip, arg, rep)
	default:
		fmt.Print(usage)
		os.Exit(2)
	}
}

func expandHome(p string) string {
	if p == "~" || strings.HasPrefix(p, "~/") {
		return home() + p[1:]
	}
	return p
}
