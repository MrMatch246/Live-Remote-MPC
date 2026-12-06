//go:build darwin

package main

import (
	"bufio"
	"context"
	"os/exec"
	"regexp"
	"strings"
	"sync"
	"time"
)

// discover: Bonjour through dns-sd (the system's mDNSResponder does the asking; macOS asks Local Network for the app
// once): browse, then resolve each instance to its host and TXT record, then the host to its IPv4 address.
func discover(timeout time.Duration) []Candidate {
	names := dnssdLines(timeout, []string{"-B", "_inmusic-device._tcp", "local."}, func(l string) (string, bool) {
		f := strings.Fields(l)
		if len(f) >= 7 && f[1] == "Add" && strings.HasPrefix(f[5], "_inmusic-device") {
			return strings.Join(f[6:], " "), true
		}
		return "", false
	})
	var mu sync.Mutex
	var wg sync.WaitGroup
	seen := map[string]bool{}
	var out []Candidate
	for _, n := range names {
		wg.Add(1)
		go func(n string) {
			defer wg.Done()
			c := resolveInstance(n, timeout)
			if c.IP == "" {
				return
			}
			mu.Lock()
			if !seen[c.IP] {
				seen[c.IP] = true
				out = append(out, c)
			}
			mu.Unlock()
		}(n)
	}
	wg.Wait()
	return out
}

var reachedRe = regexp.MustCompile(`can be reached at (\S+?)\.?:(\d+)`)
var txtNameRe = regexp.MustCompile(`device-name=((?:\\.|\S)+)`)

func resolveInstance(name string, timeout time.Duration) Candidate {
	var c Candidate
	lines := dnssdLines(timeout, []string{"-L", name, "_inmusic-device._tcp", "local."}, func(l string) (string, bool) { return l, true })
	for _, l := range lines {
		if m := reachedRe.FindStringSubmatch(l); m != nil {
			c.Host = strings.TrimSuffix(m[1], ".")
		}
		if m := txtNameRe.FindStringSubmatch(l); m != nil {
			c.Name = strings.Join(strings.Fields(strings.ReplaceAll(m[1], `\ `, " ")), " ")
		}
	}
	if c.Host == "" {
		return c
	}
	addrs := dnssdLines(timeout, []string{"-G", "v4", c.Host}, func(l string) (string, bool) {
		f := strings.Fields(l)
		if len(f) >= 6 && f[1] == "Add" {
			return f[5], true
		}
		return "", false
	})
	if len(addrs) > 0 {
		c.IP = addrs[0]
	}
	return c
}

// dnssdLines runs dns-sd (it never exits by itself) for at most timeout, returning the lines keep accepts; it stops
// early once a resolve has answered
func dnssdLines(timeout time.Duration, args []string, keep func(string) (string, bool)) []string {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	cmd := exec.CommandContext(ctx, "/usr/bin/dns-sd", args...)
	pipe, err := cmd.StdoutPipe()
	if err != nil {
		return nil
	}
	if cmd.Start() != nil {
		return nil
	}
	var out []string
	sc := bufio.NewScanner(pipe)
	for sc.Scan() {
		if v, ok := keep(sc.Text()); ok {
			out = append(out, v)
			if args[0] == "-G" || (args[0] == "-L" && strings.Contains(sc.Text(), "device-")) {
				cancel()
			}
		}
	}
	cmd.Wait()
	return out
}

// resolveHost: a Bonjour host name's IPv4 address now ("" when it does not answer)
func resolveHost(host string, timeout time.Duration) string {
	a := dnssdLines(timeout, []string{"-G", "v4", host}, func(l string) (string, bool) {
		f := strings.Fields(l)
		if len(f) >= 6 && f[1] == "Add" {
			return f[5], true
		}
		return "", false
	})
	if len(a) == 0 {
		return ""
	}
	return a[0]
}
