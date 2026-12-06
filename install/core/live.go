package main

import (
	"bytes"
	"encoding/binary"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"unicode/utf16"
)

// A Live installation and its preferences.
type LiveApp struct {
	Name    string // "Ableton Live 12 Suite"
	Path    string // the app (macOS) or the program folder (Windows)
	Exe     string // its main executable
	Version string // "12.4.16", "12.4.25b2"
	Prefs   string // its preferences folder (may not exist before the first start)
}

var versionRe = regexp.MustCompile(`^(\d+)\.(\d+)(?:\.(\d+))?(?:b(\d+))?`)

// versionKey orders "12.4.16" < "12.4.25b2" (a beta counts below its release)
func versionKey(v string) []int {
	m := versionRe.FindStringSubmatch(v)
	if m == nil {
		return nil
	}
	k := []int{}
	for _, s := range m[1:4] {
		n, _ := strconv.Atoi(s)
		k = append(k, n)
	}
	if m[4] != "" {
		n, _ := strconv.Atoi(m[4])
		k = append(k, n)
	} else {
		k = append(k, 1<<30)
	}
	return k
}

func versionLess(a, b string) bool {
	ka, kb := versionKey(a), versionKey(b)
	for i := 0; i < len(ka) && i < len(kb); i++ {
		if ka[i] != kb[i] {
			return ka[i] < kb[i]
		}
	}
	return len(ka) < len(kb)
}

// newestLive: the installation with the highest version (its Library.cfg names the User Library)
func newestLive(apps []LiveApp) *LiveApp {
	if len(apps) == 0 {
		return nil
	}
	sort.Slice(apps, func(i, j int) bool { return versionLess(apps[i].Version, apps[j].Version) })
	return &apps[len(apps)-1]
}

// userLibrary: from Library.cfg (<ProjectPath Value="..."/> + <ProjectName Value="User Library"/>) of the Live in use
// (the one running, else the one used last: a newer Beta beside the Suite may have its own User Library), then of the
// others, newest first; else the platform's default.
func userLibrary(apps []LiveApp) string {
	sorted := append([]LiveApp(nil), apps...)
	sort.Slice(sorted, func(i, j int) bool { return versionLess(sorted[j].Version, sorted[i].Version) })
	if cur := currentLive(apps); cur != nil {
		sorted = append([]LiveApp{*cur}, sorted...)
	}
	for _, a := range sorted {
		b, err := os.ReadFile(filepath.Join(a.Prefs, "Library.cfg"))
		if err != nil {
			continue
		}
		s := string(b)
		i := strings.Index(s, "<UserLibrary>")
		if i < 0 {
			continue
		}
		s = s[i:]
		path := attr(s, "ProjectPath")
		name := attr(s, "ProjectName")
		if path != "" {
			if name == "" {
				name = "User Library"
			}
			return filepath.Join(path, name)
		}
	}
	return defaultUserLibrary()
}

func attr(s, tag string) string {
	i := strings.Index(s, "<"+tag+" Value=\"")
	if i < 0 {
		return ""
	}
	s = s[i+len(tag)+9:]
	j := strings.Index(s, "\"")
	if j < 0 {
		return ""
	}
	return xmlUnescape(s[:j])
}

func xmlUnescape(s string) string {
	r := strings.NewReplacer("&amp;", "&", "&lt;", "<", "&gt;", ">", "&quot;", "\"", "&apos;", "'")
	return r.Replace(s)
}

func scriptDir(apps []LiveApp) string {
	return filepath.Join(userLibrary(apps), "Remote Scripts", "LiveRemote")
}

// ---- Preferences.cfg (binary; read only, never written): the control surface slots and the MIDI ports' switches.
// Strings are u32 length + UTF-16LE. Slots: script name, input, output, in a row. Port records follow
// "MidiInDevicePreferences" / "MidiOutDevicePreferences" + 4 bytes: display name, port name, 4 zero bytes, then
// Track, Sync, Remote, MPE (one byte each). Live writes the file when it quits. ----

type Surface struct{ Script, In, Out string }
type PortPrefs struct {
	Display, Name            string
	Track, Sync, Remote, MPE bool
}
type LivePrefs struct {
	Surfaces []Surface
	Inputs   []PortPrefs
	Outputs  []PortPrefs
	Modified int64 // unix time of the file
}

func readU16Str(d []byte, p int) (string, int, bool) {
	if p+4 > len(d) {
		return "", p, false
	}
	n := int(binary.LittleEndian.Uint32(d[p:]))
	if n > 300 || p+4+2*n > len(d) {
		return "", p, false
	}
	u := make([]uint16, n)
	for i := 0; i < n; i++ {
		c := binary.LittleEndian.Uint16(d[p+4+2*i:])
		if c == 0 || c > 0xfffd {
			return "", p, false
		}
		u[i] = c
	}
	return string(utf16.Decode(u)), p + 4 + 2*n, true
}

func parsePrefs(path string) (*LivePrefs, error) {
	d, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	lp := &LivePrefs{}
	if st, err := os.Stat(path); err == nil {
		lp.Modified = st.ModTime().Unix()
	}
	for _, kind := range []string{"MidiInDevicePreferences", "MidiOutDevicePreferences"} {
		tag := []byte(kind)
		for i := 0; ; {
			j := bytes.Index(d[i:], tag)
			if j < 0 {
				break
			}
			p := i + j + len(tag) + 4
			i = i + j + 1
			disp, p2, ok := readU16Str(d, p)
			if !ok {
				continue
			}
			name, p3, ok := readU16Str(d, p2)
			if !ok || p3+8 > len(d) {
				continue
			}
			f := d[p3+4 : p3+8]
			pp := PortPrefs{disp, name, f[0] == 1, f[1] == 1, f[2] == 1, f[3] == 1}
			if kind == "MidiInDevicePreferences" {
				lp.Inputs = append(lp.Inputs, pp)
			} else {
				lp.Outputs = append(lp.Outputs, pp)
			}
		}
	}
	// the slots: the last run of string triples whose inputs and outputs are port names or "None"
	known := map[string]bool{"None": true}
	for _, p := range lp.Inputs {
		known[p.Name] = true
	}
	for _, p := range lp.Outputs {
		known[p.Name] = true
	}
	for i := len(d) - 8; i > 0 && len(lp.Surfaces) == 0; i-- {
		// a slot list ends with the 7th slot's triple; search backwards for the first "None"-filled run start
		var run []Surface
		p := i
		for len(run) < 7 {
			s, p1, ok := readU16Str(d, p)
			if !ok {
				break
			}
			in, p2, ok := readU16Str(d, p1)
			if !ok || !known[in] {
				break
			}
			out, p3, ok := readU16Str(d, p2)
			if !ok || !known[out] {
				break
			}
			run = append(run, Surface{s, in, out})
			p = p3
		}
		if len(run) == 7 {
			lp.Surfaces = run
		}
	}
	return lp, nil
}

func (lp *LivePrefs) slot(script string) *Surface {
	for i := range lp.Surfaces {
		if lp.Surfaces[i].Script == script {
			return &lp.Surfaces[i]
		}
	}
	return nil
}

func (lp *LivePrefs) input(name string) *PortPrefs {
	for i := range lp.Inputs {
		if lp.Inputs[i].Name == name {
			return &lp.Inputs[i]
		}
	}
	return nil
}

// ---- Log.txt (beside Preferences.cfg): Live writes its MIDI settings there at its start and whenever they change,
// as text: "MidiRemoteScript 2 [Control Surface="Push2" Input="..." Output="..."]" and
// "MidiInDevice [Name="Live Remote", Track=true, ...]". Newer than Preferences.cfg (saved at quit) while Live runs. ----

var logSlotRe = regexp.MustCompile(`MidiRemoteScript (\d+) \[Control Surface="([^"]*)" Input="([^"]*)" Output="([^"]*)"\]`)
var logInRe = regexp.MustCompile(`MidiInDevice \[Name="([^"]*)", Track=(true|false), Sync=(true|false), Remote=(true|false)`)

func parseLiveLog(path string) (*LivePrefs, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	st, _ := f.Stat()
	const tail = 4 << 20
	off := int64(0)
	if st.Size() > tail {
		off = st.Size() - tail
	}
	b := make([]byte, st.Size()-off)
	if _, err := f.ReadAt(b, off); err != nil && len(b) == 0 {
		return nil, err
	}
	lp := &LivePrefs{Modified: st.ModTime().Unix()}
	slots := map[int]Surface{}
	ins := map[string]PortPrefs{}
	var order []string
	for _, l := range strings.Split(string(b), "\n") {
		if m := logSlotRe.FindStringSubmatch(l); m != nil {
			n, _ := strconv.Atoi(m[1])
			slots[n] = Surface{m[2], m[3], m[4]}
		} else if m := logInRe.FindStringSubmatch(l); m != nil {
			if _, ok := ins[m[1]]; !ok {
				order = append(order, m[1])
			}
			ins[m[1]] = PortPrefs{Display: m[1], Name: m[1], Track: m[2] == "true", Sync: m[3] == "true", Remote: m[4] == "true"}
		}
	}
	if len(slots) == 0 {
		return nil, os.ErrNotExist
	}
	for n := 1; n <= 7; n++ {
		if s, ok := slots[n]; ok {
			lp.Surfaces = append(lp.Surfaces, s)
		}
	}
	for _, n := range order {
		lp.Inputs = append(lp.Inputs, ins[n])
	}
	return lp, nil
}

// liveSettings: Live's MIDI settings as they are now: from Log.txt when it is newer than Preferences.cfg
func liveSettings(a *LiveApp) *LivePrefs {
	p, _ := parsePrefs(filepath.Join(a.Prefs, "Preferences.cfg"))
	l, _ := parseLiveLog(filepath.Join(a.Prefs, "Log.txt"))
	if l != nil && (p == nil || l.Modified >= p.Modified) {
		return l
	}
	return p
}
