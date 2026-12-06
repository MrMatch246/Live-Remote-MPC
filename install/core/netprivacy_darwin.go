//go:build darwin

package main

import (
	"encoding/xml"
	"io"
	"os/exec"
	"strconv"
	"strings"
)

// Local Network privacy (macOS 15+): the system keeps each program's answer in
// /Library/Preferences/com.apple.networkextension.plist (readable by everyone; an NSKeyedArchiver archive). Each
// program has a rule with its code signing identifier, its path and MulticastPreferenceSet / DenyMulticast: set and
// not denied = allowed. This is undocumented, so the checks also test the network itself (the helper hearing the
// MPC); this only names the cause.

type lnRule struct {
	Identifier string
	Path       string
	Set        bool // the user answered (or a toggle was set)
	Denied     bool
}

const nePlist = "/Library/Preferences/com.apple.networkextension.plist"

// a plist value: string, bool, int, []any, map[string]any, or uid
type uid int

func plistXML(path string) (any, error) {
	out, err := exec.Command("/usr/bin/plutil", "-convert", "xml1", "-o", "-", path).Output()
	if err != nil {
		return nil, err
	}
	d := xml.NewDecoder(strings.NewReader(string(out)))
	for {
		t, err := d.Token()
		if err != nil {
			return nil, err
		}
		if se, ok := t.(xml.StartElement); ok && se.Name.Local == "plist" {
			return plistValue(d, nil)
		}
	}
}

func plistValue(d *xml.Decoder, start *xml.StartElement) (any, error) {
	var se xml.StartElement
	if start != nil {
		se = *start
	} else {
		for {
			t, err := d.Token()
			if err != nil {
				return nil, err
			}
			if s, ok := t.(xml.StartElement); ok {
				se = s
				break
			}
		}
	}
	switch se.Name.Local {
	case "dict":
		m := map[string]any{}
		key := ""
		for {
			t, err := d.Token()
			if err != nil {
				return nil, err
			}
			switch e := t.(type) {
			case xml.StartElement:
				if e.Name.Local == "key" {
					var s string
					if err := d.DecodeElement(&s, &e); err != nil {
						return nil, err
					}
					key = s
				} else {
					v, err := plistValue(d, &e)
					if err != nil {
						return nil, err
					}
					m[key] = v
				}
			case xml.EndElement:
				if u, ok := m["CF$UID"]; ok && len(m) == 1 {
					if n, ok := u.(int); ok {
						return uid(n), nil
					}
				}
				return m, nil
			}
		}
	case "array":
		var a []any
		for {
			t, err := d.Token()
			if err != nil {
				return nil, err
			}
			switch e := t.(type) {
			case xml.StartElement:
				v, err := plistValue(d, &e)
				if err != nil {
					return nil, err
				}
				a = append(a, v)
			case xml.EndElement:
				return a, nil
			}
		}
	case "true", "false":
		d.Skip()
		return se.Name.Local == "true", nil
	case "integer":
		var s string
		if err := d.DecodeElement(&s, &se); err != nil {
			return nil, err
		}
		n, _ := strconv.Atoi(strings.TrimSpace(s))
		return n, nil
	default: // string, data, date, real
		var s string
		if err := d.DecodeElement(&s, &se); err != nil && err != io.EOF {
			return nil, err
		}
		return s, nil
	}
}

func localNetworkRules() ([]lnRule, error) {
	root, err := plistXML(nePlist)
	if err != nil {
		return nil, err
	}
	top, _ := root.(map[string]any)
	objs, _ := top["$objects"].([]any)
	str := func(v any) string {
		if u, ok := v.(uid); ok && int(u) < len(objs) {
			if s, ok := objs[u].(string); ok && s != "$null" {
				return s
			}
		}
		return ""
	}
	var rules []lnRule
	for _, o := range objs {
		m, ok := o.(map[string]any)
		if !ok {
			continue
		}
		if _, ok := m["MulticastPreferenceSet"]; !ok {
			continue
		}
		set, _ := m["MulticastPreferenceSet"].(bool)
		deny, _ := m["DenyMulticast"].(bool)
		rules = append(rules, lnRule{Identifier: str(m["SigningIdentifier"]), Path: str(m["Path"]), Set: set, Denied: deny})
	}
	return rules, nil
}

// lnState: the answer for a program, by its signing identifier (prefix: ad-hoc builds carry their UUID behind it)
func lnState(rules []lnRule, identifier string) (found, allowed bool, n int) {
	for _, r := range rules {
		if r.Identifier == identifier || strings.HasPrefix(r.Identifier, identifier+"-") {
			if r.Path == "" && !r.Set {
				continue // a copy without an answer (the system keeps several)
			}
			n++
			found = true
			if r.Set && !r.Denied {
				allowed = true
			}
		}
	}
	return
}
