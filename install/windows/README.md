# Live Remote for Windows: status and plan

Status: not supported yet. The installer core and the helper cross-compile for Windows from macOS, but nothing has
been run on Windows. What still needs a Windows machine is listed in "To do on a Windows machine".

## What is shared and what is per platform

| Piece | Shared | Windows layer | State |
|---|---|---|---|
| Installer core `lrsetup` (install/core, Go) | install, update, uninstall, status; the MPC over SSH; Live's settings parser | `plat_windows.go`: paths, Live's installations, autostart, firewall checks | Builds with `GOOS=windows`; unit tests run on macOS |
| Installer GUI | Its flow and texts come from the core's JSON (`status`, progress lines) | A thin native shell (WinUI 3 or WPF), the counterpart of install/mac | Planned |
| Helper (helper/core, C11) | network relay, pads and Note Repeat, Live's image encoding, waveform peaks, Max panels | `helper/win/plat_win.c` | Builds for x86_64 and arm64 with zig (`helper/build_win.sh`). Working: network, threads, paths, Live detection. Fails cleanly: MIDI, the real-time sync, audio decoding, pictures |
| LiveRemote script | Unchanged: Python 3.11 in Live on both platforms | `setupstatus.py` hands files to the helper only on macOS; on Windows it sends paths | Unchanged |
| MPC side | Identical: the MPC never knows which computer it talks to | none | Done |

### Why the GUI is a thin native shell over one core

- **One core.** Every check, step and text lives once, in `lrsetup`. A shell only renders the JSON it gets and
  runs the few steps that only an app can do (on macOS: opening System Settings).
- **Native shells.** They meet the platform's own rules better than a cross-platform UI could. On macOS the app is
  the helper's container and shares one stable signature with it, so Local Network is asked once. On Windows: Authenticode, per-user install, the Run key and SmartScreen.
- **Alternatives considered:**
  - Tauri (web UI + Rust) and Flutter would give one UI, but:
    - the macOS specifics (a signed bundle that contains the helper, launchd, System Settings) would still need native code;
    - the result does not look like either platform.
  - Qt would add LGPL obligations and size.

## Each piece on Windows

### Live 12
- **User Library:** `%USERPROFILE%\Documents\Ableton\User Library`. The real path is in
  `%APPDATA%\Ableton\Live x.y.z\Preferences\Library.cfg`. `lrsetup` reads it with the same parser as on macOS.
- **Script location:** `Remote Scripts\LiveRemote` in the User Library.
- **Preferences:** `%APPDATA%\Ableton\Live x.y.z\Preferences\Preferences.cfg`, the same binary format.
- **Install path:** `C:\ProgramData\Ableton\Live 12 <Edition>\Program\Ableton Live 12 <Edition>.exe`.
- **Python:** 3.11, as on macOS. The script ships as source.
- **Controlled Folder Access** (off by default) can block writing to Documents. When it is on, the installer must
  say so.

### The helper's MIDI ports
- Windows has no virtual MIDI ports in its classic API.
- **Plan:**
  1. Windows MIDI Services app-to-app endpoints (`Windows.Devices.Midi2`, C++/WinRT, Windows 11 25H2 and later):
     `MidiVirtualDevice` for "Live Remote" and "Live Remote Devices", in a separate `plat_win_midi.cpp`. Live uses
     WinMM, and Windows MIDI Services maps its endpoints into WinMM.
  2. On older Windows, the user creates loopMIDI ports with these two names, and the helper opens them as ordinary
     ports. teVirtualMIDI, the driver behind loopMIDI, may not be redistributed or linked without a licence from
     its author, so it is not bundled.
- **To verify on Windows:**
  - Live lists an app-to-app endpoint.
  - The names Live shows.
  - The stock Push2 surface loads headless on the pair.

### Live's real-time channel (device images)
- The client file is a boost.interprocess `managed_mapped_file`. `plat_win.c` already maps it, probably from
  `%TEMP%\<client id>`.
- **The sync object (RTSync) differs from macOS.** boost uses its spin emulation on Windows by default:
  - `spin_mutex` is one u32 (0 = free, 1 = taken).
  - `spin_condition` is `spin_mutex m_enter_mut; u32 m_command` (0 sleep, 1 notify one, 2 notify all) and
    `u32 m_num_waiters`.
  - Notify keeps `m_enter_mut` locked; the waiters hand it back.
  - The primitives are in `plat_win.c`, ported from `boost/interprocess/sync/spin/{mutex,condition,wait}.hpp`.
- **Missing:** RTSync's layout in Live.exe (the offsets of the mutex, the two conditions and the flag bytes). Until
  it is known, the receiver does not join, so there are no device images. Everything else works.
- **To verify on Windows:**
  1. Find the file's location with Process Monitor.
  2. Find RTSync's layout by comparing the mapped file before and after a frame.
  3. Confirm that Live does not use the WinAPI sync path (named kernel objects).
  4. Measure frame pacing (Sleep's granularity).

### Waveforms and Max panels
- **Audio decoding:** Media Foundation's source reader, giving float PCM.
- **Pictures:** WIC.
- **No permission needed:** Windows asks no permission to read the user's files, so the script sends paths. The
  macOS file channel (SCM_RIGHTS) is not needed.

### Network and firewall
- **Firewall prompts:** Windows Defender Firewall asks once per program when it first listens on the network:
  - the helper, for its UDP ports 47802 and 47820;
  - Live, for Link.
  The user allows each on Private networks.
- **Rules without the prompt:** a per-user installer cannot add firewall rules (that needs administrator rights).
  The Inno Setup package can offer one elevated step that adds exactly the two rules.
- **Network profile:** the network must be set to Private.

### SSH to the MPC
- **Client:** OpenSSH, built into Windows 10 1809 and later (`%SystemRoot%\System32\OpenSSH\ssh.exe`). `lrsetup`
  already finds it.
- **File copies:** they go over the SSH channel itself (`cat > file`), so the old `scp` in Windows 10 (7.7p1, no `-O`)
  does not matter.
- **Fallback:** if the optional OpenSSH feature has been removed, the core can switch to `golang.org/x/crypto/ssh`
  in-process (not done yet: it is the one external Go dependency it would add).

### Install, autostart, signing
- **Package:** a per-user Inno Setup package (no administrator needed) installs to
  `%LOCALAPPDATA%\Programs\Live Remote`.
- **Autostart:** the helper starts at sign-in from `HKCU\...\Run` (`lrsetup` writes it). The user can switch it off
  in Settings > Apps > Startup.
- **Signing:** Authenticode. Without a certificate, SmartScreen warns on first start until the file has a
  reputation. Azure Artifact Signing (about USD 10 a month, with eligibility limits) or an OV certificate on a
  hardware token removes the warning.

## To do on a Windows machine
1. Run `lrsetup status` and `lrsetup install`. Check the paths, the Live detection and the Run key.
2. Helper MIDI: Windows MIDI Services app-to-app endpoints. Check that Live sees them and that the stock Push2
   surface loads on them.
3. Real-time sync: find RTSync's layout and the client file's location, then finish `plat_rt_join`, `wait_frame`
   and `leave`.
4. Media Foundation peaks and WIC pictures, with the same unit tests as the macOS core (WAV ramp, minimum and maximum).
5. The WinUI or WPF shell over `lrsetup --json`.
6. The firewall prompts for the helper and Live. Link Audio over Wi-Fi.
