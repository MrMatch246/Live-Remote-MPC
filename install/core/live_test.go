package main

import (
	"encoding/binary"
	"os"
	"path/filepath"
	"testing"
	"unicode/utf16"
)

func u16(s string) []byte {
	u := utf16.Encode([]rune(s))
	b := make([]byte, 4+2*len(u))
	binary.LittleEndian.PutUint32(b, uint32(len(u)))
	for i, c := range u {
		binary.LittleEndian.PutUint16(b[4+2*i:], c)
	}
	return b
}

func port(kind, disp, name string, track bool) []byte {
	b := append([]byte(kind), 'k', 0, 0, 0)
	b = append(b, u16(disp)...)
	b = append(b, u16(name)...)
	t := byte(0)
	if track {
		t = 1
	}
	return append(b, 0, 0, 0, 0, t, 0, 0, 0, 0, 0, 0, 0)
}

// a Preferences.cfg in Live 12.4's layout: port records, then the 7 Control Surface slots
func TestParsePrefs(t *testing.T) {
	var d []byte
	d = append(d, []byte("junk RemoteableBool")...)
	d = append(d, port("MidiInDevicePreferences", "Push2 Input (Live Remote Devices)", "Live Remote Devices", false)...)
	d = append(d, port("MidiInDevicePreferences", "Live Remote", "Live Remote", true)...)
	d = append(d, port("MidiOutDevicePreferences", "Push2 Output (Live Remote Devices)", "Live Remote Devices", false)...)
	d = append(d, 0, 0, 0, 1, 0, 0, 0)
	slots := [][3]string{{"Push2", "Live Remote Devices", "Live Remote Devices"}, {"LiveRemote", "None", "None"}}
	for len(slots) < 7 {
		slots = append(slots, [3]string{"None", "None", "None"})
	}
	for _, s := range slots {
		for _, x := range s {
			d = append(d, u16(x)...)
		}
	}
	d = append(d, 2, 0, 0, 0)
	p := filepath.Join(t.TempDir(), "Preferences.cfg")
	os.WriteFile(p, d, 0o644)
	lp, err := parsePrefs(p)
	if err != nil {
		t.Fatal(err)
	}
	if s := lp.slot("Push2"); s == nil || s.In != "Live Remote Devices" || s.Out != "Live Remote Devices" {
		t.Fatalf("Push2 slot: %+v", lp.Surfaces)
	}
	if lp.slot("LiveRemote") == nil {
		t.Fatal("LiveRemote slot missing")
	}
	if in := lp.input("Live Remote"); in == nil || !in.Track {
		t.Fatalf("pads port: %+v", lp.Inputs)
	}
	if in := lp.input("Live Remote Devices"); in == nil || in.Track {
		t.Fatalf("devices port: %+v", lp.Inputs)
	}
}

func TestVersionOrder(t *testing.T) {
	for _, c := range [][2]string{{"12.4", "12.4.16"}, {"12.4.16", "12.4.25b2"}, {"12.4.25b2", "12.4.25"}, {"12.3.7", "12.4"}} {
		if !versionLess(c[0], c[1]) || versionLess(c[1], c[0]) {
			t.Errorf("%s < %s", c[0], c[1])
		}
	}
}

// the real preferences on this Mac, when there are any (development): parsed without error
func TestRealPrefs(t *testing.T) {
	apps := liveApps()
	if len(apps) == 0 {
		t.Skip("no Live")
	}
	cur := currentLive(apps) // the Live in use, as status and install go by
	lp, err := parsePrefs(cur.Prefs + prefsFileSuffix())
	if err != nil {
		t.Skip(err)
	}
	t.Logf("%s %s: slots %+v", cur.Name, cur.Version, lp.Surfaces)

	if in := lp.input("Live Remote"); in != nil {
		t.Logf("Live Remote input: %+v", *in)
	}
	t.Logf("user library %s", userLibrary(apps))
}

func TestLiveLog(t *testing.T) {
	p := filepath.Join(t.TempDir(), "Log.txt")
	os.WriteFile(p, []byte(`x
  MidiRemoteScript 2 [Control Surface="Push2" Input="IAC (Bus 1)" Output="IAC (Bus 2)"]
  MidiInDevice [Name="Live Remote", Track=false, Sync=false, Remote=false, MPE=false]
  MidiRemoteScript 2 [Control Surface="Push2" Input="Live Remote Devices" Output="Live Remote Devices"]
  MidiRemoteScript 6 [Control Surface="LiveRemote" Input="None" Output="None"]
  MidiInDevice [Name="Live Remote", Track=true, Sync=false, Remote=false, MPE=false]
`), 0o644)
	lp, err := parseLiveLog(p)
	if err != nil {
		t.Fatal(err)
	}
	if s := lp.slot("Push2"); s == nil || s.In != "Live Remote Devices" {
		t.Fatalf("%+v", lp.Surfaces)
	}
	if in := lp.input("Live Remote"); in == nil || !in.Track {
		t.Fatalf("%+v", lp.Inputs)
	}
}
