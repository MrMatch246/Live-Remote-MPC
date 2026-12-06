// The installer's core: one program (lrsetup) for every platform that installs, updates, removes and checks Live
// Remote, used by the native installer apps (macOS: install/mac, SwiftUI; Windows: install/windows, planned) through
// its JSON output, and directly from a terminal for development. The apps only render what it reports and run the
// few steps only an app can do (opening System Settings).
package main

import (
	"encoding/json"
	"fmt"
	"io"
	"strings"
)

// State of one check. The order is the severity.
type State string

const (
	OK      State = "ok"      // in place and working
	Info    State = "info"    // a fact, nothing to do
	Wait    State = "wait"    // depends on something not running now (Live closed, Live Remote not started)
	Warn    State = "warn"    // works, but not as it should (an old version, a leftover)
	Fail    State = "fail"    // missing or broken: Live Remote does not work until it is fixed
	Unknown State = "unknown" // could not be checked
)

// Action is something the user can do about a check: run a step of this program, or open a place.
type Action struct {
	ID    string `json:"id"`              // the app's action: "run" (Args), "open" (URL), or an app step
	Label string `json:"label"`           // the button
	Args  string `json:"args,omitempty"`  // for "run": lrsetup arguments
	URL   string `json:"url,omitempty"`   // for "open": a URL or a file
	Steps string `json:"steps,omitempty"` // exact clicks, when only the user can do it
}

type Check struct {
	ID     string  `json:"id"`
	Title  string  `json:"title"`
	State  State   `json:"state"`
	Detail string  `json:"detail"`
	Fix    *Action `json:"fix,omitempty"`
}

type Group struct {
	ID     string  `json:"id"`
	Title  string  `json:"title"`
	Checks []Check `json:"checks"`
}

type Report struct {
	Version string  `json:"version"` // this installer's (the payload's) version
	Groups  []Group `json:"groups"`
	Summary State   `json:"summary"`
}

func (g *Group) add(c Check) { g.Checks = append(g.Checks, c) }

func severity(s State) int {
	switch s {
	case OK, Info:
		return 0
	case Wait:
		return 1
	case Warn:
		return 2
	case Unknown:
		return 3
	case Fail:
		return 4
	}
	return 0
}

func (r *Report) summarise() {
	worst := OK
	for _, g := range r.Groups {
		for _, c := range g.Checks {
			if severity(c.State) > severity(worst) {
				worst = c.State
			}
		}
	}
	r.Summary = worst
}

func (r *Report) writeText(w io.Writer) {
	marks := map[State]string{OK: "  ok ", Info: "   - ", Wait: "  .. ", Warn: "  !! ", Fail: "FAIL ", Unknown: "  ?? "}
	fmt.Fprintf(w, "Live Remote %s\n", r.Version)
	for _, g := range r.Groups {
		fmt.Fprintf(w, "\n%s\n", g.Title)
		for _, c := range g.Checks {
			fmt.Fprintf(w, "%s %s: %s\n", marks[c.State], c.Title, c.Detail)
			if c.Fix != nil && c.State != OK && c.State != Info {
				if c.Fix.Steps != "" {
					for _, l := range strings.Split(c.Fix.Steps, "\n") {
						fmt.Fprintf(w, "        %s\n", l)
					}
				} else if c.Fix.Args != "" {
					fmt.Fprintf(w, "        fix: lrsetup %s\n", c.Fix.Args)
				} else if c.Fix.URL != "" {
					fmt.Fprintf(w, "        open: %s\n", c.Fix.URL)
				}
			}
		}
	}
}

// Progress of a running step, one JSON object per line on stdout with --json (the app shows them as they come).
type Progress struct {
	Step   string `json:"step"`
	State  State  `json:"state"` // wait while it runs, then ok / warn / fail
	Detail string `json:"detail"`
}

type reporter struct {
	json bool
	out  io.Writer
	fail bool
}

func (p *reporter) emit(step string, s State, format string, a ...any) {
	d := fmt.Sprintf(format, a...)
	if s == Fail {
		p.fail = true
	}
	if p.json {
		b, _ := json.Marshal(Progress{step, s, d})
		fmt.Fprintln(p.out, string(b))
		return
	}
	mark := map[State]string{OK: "ok", Wait: "..", Warn: "!!", Fail: "FAIL", Info: "-"}[s]
	fmt.Fprintf(p.out, "%-4s %s: %s\n", mark, step, d)
}
