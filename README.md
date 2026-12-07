# Live Remote for MPC

Live Remote turns an Akai MPC One+ into a remote control for Ableton Live on a Mac, over Wi-Fi. The MPC shows its own
views of the Live Set on its touchscreen (Song, Session, Clip, Devices, Mixer, Track I/O, Browser, Tempo, Settings)
and drives Live with its keys, Q-Links, jog wheel, pads and touch. Audio from Live can play on the MPC's own outputs
or on Bluetooth headphones paired with the MPC.

It works with a stock Live: a control surface script in Live, a small helper on the Mac and a program on the MPC
that takes over the screen and panel while Live Remote runs. Exit it from the MPC and the MPC app comes back.

![The Song view](docs/images/song.png)

| | |
|---|---|
| ![A clip in the Clip view](docs/images/clip.png) | ![The device page](docs/images/devices.png) |
| ![The Session grid](docs/images/session.png) | ![The Mixer](docs/images/mixer.png) |

| | | |
|---|---|---|
| ![Automation Mode on the Song](docs/images/automation.png)<br>Automation Mode: every lane draws its automation | ![Automation at Track level](docs/images/track_automation.png)<br>Track level: the envelope over the clips | ![The Browser](docs/images/browser.png)<br>The Browser above the Song |
| ![EQ Eight](docs/images/eq8.png)<br>EQ Eight with Live's spectrum | ![Auto Filter](docs/images/autofilter.png)<br>Auto Filter's curve | ![Simpler](docs/images/simpler.png)<br>Simpler's waveform |

The pictures come from the test host (the MPC program built for the Mac) with made-up Sets.

**The Mac app** sets up and checks everything:

| | | |
|---|---|---|
| ![The installer](docs/images/installer.png)<br>The guided setup | ![Status](docs/images/installer_status.png)<br>Status: every part checked | ![SSH access to the MPC](docs/images/installer_ssh.png)<br>The MPC's SSH access, your choice |

## Features

- **Two panes, one focus**: a control view (device page, Mixer, Browser, ...) above the Set (Song, Track, Clip,
  Session); a tap or a key moves the focus, the divider sets Compact, Large or Full.
- **Its own selection**: the MPC's selected track, clip and device are independent of Live's window, so someone can
  work in Live at the same time (Settings > Follow Live joins them).
- **Every task by touch and by hardware**: tap, drag, pinch and long press on the touchscreen; wheel, keys and
  Q-Links on the panel; the keys do what their labels say.
- **Song**: the whole arrangement with clips, groups, return tracks, locators and the loop brace; time selections,
  add, duplicate, delete and split; copy and move clips as one pick-up-and-place step.
- **Track level**: one track large; move, copy, trim and loop clips by touch or wheel, snapped to the grid.
- **Clip**: piano roll with select, move, length, velocity and draw modes, Fold and Key views, quantize; 16-step
  sequencing on the pads; warp markers on audio clips; loop, start and end.
- **Session**: the clip grid with launch, stop, record, scenes (launch, duplicate, insert, capture), clip launch
  settings, rename and colour; the pads launch a 4 x 4 window; Live shows the MPC's window as a box.
- **Devices**: Live's parameter banks on a device page, the Q-Links on a frame of four parameters, device graphics
  (filter and EQ curves, LFOs, envelopes), Max for Live devices with their own panel, preset swap and stepping.
- **Plug-in presets**: a plug-in's own preset library on its device page, loaded into the device on a press (or as
  you scroll, with Auto Load), its preset's name shown: Serum 1 and 2, Vital, Diva, Analog Lab and Arturia's other
  plug-ins, Valhalla, Nexus, Massive X and NKS libraries, and any plug-in's .fxp / .fxb / .vstpreset / .aupreset
  files. The hearts and stars given in Serum 2, Arturia's plug-ins, Vital, Nexus and Native Instruments' browsers
  show beside the presets, with Favourites and Rated lists.
- **Mixer and Track I/O**: faders, pans, sends, mute, solo, arm, new return tracks; inputs, outputs and monitoring.
- **Browser**: Live's browser with folders, Collections, Recents, search with an on-screen keyboard, preview, load
  to a new track, and Swap.
- **Pads**: notes In Key or Chromatic in three layouts, Drum Racks in their chains' colours, Full / Half / 16 Levels,
  Note Repeat with latch, colours by scale degree.
- **User Q-Links**: 16 slots for any parameter of any track, saved in the Set.
- **Recording**: Arrangement Record with fixed take lengths, arm, MIDI overdub, record quantize, punch in / out,
  Automation Arm and automation-only passes.
- **Automation**: an Automation Mode that draws each track's automation, override states on every control,
  Re-Enable, and Erase + Q-Link to reset a parameter to its default.
- **Audio from Live** on the MPC's outputs over Ableton Link Audio, with an adaptive or fixed buffer.
- **Bluetooth headphones**: pair, choose and forget headphones on the MPC; Live's audio streamed to them, with their
  own volume.
- **Tempo page**: tempo, signature, metronome, take length, record quantize, key and scale, tap tempo.
- **Help on the device**: every view's controls, the panel with every key, the screen and a glossary, always matching
  the current view.
- **Safe editing**: every edit is one named step in Live's undo history; deleting asks first (switchable).
- **Exit and Power off** from the MPC; the MPC app comes back on exit.
- **Installer app** for the Mac: guided setup, status checks for every link of the chain, update and uninstall.

The full behaviour is described in [docs/design.md](docs/design.md).

## Requirements

- **MPC One+** (MPC One MK2) with developer mode (Menu > Preferences > Enhancements > Developer Panel), and an SD card
  or USB drive for the launcher plugin. Other MPC models are untested.
- **Ableton Live 12 Suite**, tested with Live 12.4 (12.4.16); Live 12.4 or later is recommended.
- **macOS 14 or later**. Windows is not supported yet: the installer core and the helper cross-compile for Windows,
  but parts of the helper are missing there and nothing has been run on a Windows machine
  ([install/windows/README.md](install/windows/README.md)).
- The Mac and the MPC on the same network.

## Installation

Live Remote comes as one Mac app, **Live Remote**, which installs everything (on the Mac and on the MPC), checks every
part of the chain, and later updates and uninstalls it. The full guide, with permissions and troubleshooting, is
[docs/install.md](docs/install.md). In short:

1. **Get the app**: download `Live-Remote-<version>.dmg` from
   [Releases](https://github.com/MrMatch246/Live-Remote-MPC/releases), open it, drag **Live Remote** onto
   **Applications** and open it from there. To check the download, compare `shasum -a 256 Live-Remote-<version>.dmg`
   with the SHA-256 published with the release. The app is universal (Apple silicon and Intel), macOS 14 or later.

   **First open:** the app is signed with the project's own certificate, without a Developer ID and not notarized
   by Apple (both need a paid Apple developer account), so macOS blocks it the first time. Allow it once:
   - macOS 15 and later: open it, click **Done** in the warning, then go to **System Settings > Privacy & Security**,
     click **Open Anyway** next to "Live Remote was blocked…", confirm with your password and click **Open Anyway**
     again. (Control-click > Open no longer works for this on macOS 15.)
   - macOS 14: Control-click the app, choose **Open**, then **Open**; or use **Open Anyway** as above.
   - Or in Terminal: `xattr -dr com.apple.quarantine "/Applications/Live Remote.app"`.

   To build it yourself instead:
   ```
   git clone --recursive https://github.com/MrMatch246/Live-Remote-MPC.git
   cd Live-Remote-MPC
   sh install/build.sh
   open "install/build/Live Remote.app"
   ```
   Building needs the Xcode command line tools, Go and Python 3.11 with Pillow; the MPC compiler (zig) is fetched on
   first use. See "Building" in [docs/install.md](docs/install.md).
2. **This Mac**: click *Install on this Mac*. The app copies itself to Applications, starts its helper and installs
   the Live script.
3. **The MPC**: switch the Developer Panel on, then *Find the MPC* (or type its address), *Connect* and *Install on
   the MPC*. The installer makes its own SSH key for this Mac and adds it to the MPC's keys, changing nothing else.
   It then asks how the MPC's SSH should be (see "SSH on the MPC" below). The first time, restart the MPC app so it
   lists the launcher plugin.
4. **Ableton Live** (Settings > Link, Tempo & MIDI): Control Surface **LiveRemote** (no ports); Control Surface
   **Push2** with input and output **Live Remote Devices**; MIDI input **Live Remote** with Track on; Link Audio on.
5. **Permissions**: allow Local Network for Ableton Live and for Live Remote when macOS asks.
6. **Start** on the MPC: load the effect **Live Remote** on any track and switch **Start** on. Home > Exit Live Remote
   brings the MPC app back.

## SSH on the MPC

Developer mode starts the MPC's SSH **open**: anyone on your network can log in as root, with no password and no key.
Live Remote never changes this on its own. After *Connect*, and at any time in Status, you choose:
- **Key-only (recommended)**: only the keys on the MPC get in. Add your own public key first (from `~/.ssh`, or
  pasted) to keep your own way in. Live Remote checks the lock with fresh connections and undoes it if this Mac's key
  does not get in.
- **Leave open**: after a confirmation. Status keeps showing it as a warning.
- **Open again** later, which puts developer mode's setting back.

**The way back from any lock:** switch the Developer Panel off and on (Menu > Preferences > Enhancements). This wipes
the MPC's SSH keys and settings: SSH is open again, and *Connect* adds this Mac's key again.

**Using the key yourself:** *Use in Terminal* adds a `Host` entry (e.g. `mpc`) for this Mac's key to `~/.ssh/config`,
after asking, so `ssh mpc` reaches the MPC; an entry of that name already there is never changed. Uninstalling while
the MPC is key-only asks whether to keep the Live Remote key or open SSH again, so nobody is locked out. Details:
[docs/install.md](docs/install.md), "SSH access to the MPC".

## Known limits

- **macOS only** for now (see Requirements).
- **Undocumented parts of Live**: the device pages run Live's own Push 2 control surface script invisibly, with Push
  3's bank definitions and Live's real-time image channel, all loaded from your own Live installation. These are not
  public interfaces and may change with a Live update.
- **Saving the Set from the MPC** (Shift + Browse) uses an undocumented save function inside Live. It may stop working
  with a Live update; saving in Live itself is not affected.
- **No Push at the same time**: Live Remote uses Live's Push 2 control surface slot, so a Push 2 or Push 3 cannot be
  used alongside it.
- **Device pages**: the graphics are Live Remote's own drawings in the spirit of Live's, not copies of them. The
  Tuner shows no graphic (Live's API reports no detected pitch). Options that need parts of Live its API does not
  offer (Roar's and Meld's Add to Matrix, MIDI Pitcher's Step buttons, an External device's routing) stay inactive.
- **Automation** is shown, recorded and reset, but points cannot be edited: Live's API has no access to arrangement
  envelopes. Curves come from the last save; changes since then are drawn as Live plays them. Session clip envelopes
  are not shown.
- **Audio from Live** arrives over Wi-Fi with a buffer of about 40-300 ms (Auto adapts), so it suits listening and
  mixing better than tight playing; Bluetooth headphones add their own delay.
- **Max for Live panels**: controls without a Live parameter and anything Max draws at run time (jsui, scopes,
  meters) are not interactive; encrypted devices show their banks.

## No warranty

Live Remote is provided as is, without warranty of any kind (see the licence). Use it at your own risk. Be aware
that:
- on the MPC it runs as **root**, through the developer mode's SSH access, and stops and restarts the MPC app;
- it can **power the MPC off** (Home > Power off);
- it talks directly to the MPC's **front panel controller**. It never writes the panel's settings flash, but a bug
  could still leave the panel or the MPC app in an odd state until a restart;
- it installs a background helper and a Live control surface script on your Mac.

Unsaved work in the MPC app is lost when Live Remote starts. Keep backups of your Live Sets.

## Development

- Layout: `live/LiveRemote` (the Live script), `helper/` (the Mac helper), `mpc/` (lrmpc, lrlink, lrbt, lrwifi on
  the MPC), `install/` (the installer: Go core, SwiftUI app), `launcher/` (the MPC launcher plugin), `common/` (the
  protocol), `docs/`.
- Tests: the test suites (lrmpc on the Mac against recorded Sets and reference screenshots, the Live script's and the
  helper's unit tests, a fuzzer) are not part of this repository; the installer core keeps its Go tests
  (`cd install/core && go test ./...`).
- Release and development builds: [docs/install.md](docs/install.md).

## Licence

Live Remote is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 2 of the License, or (at your option) any later
version ([LICENSE](LICENSE)). Third-party components and their licences: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Credits

- [Ableton Link](https://github.com/Ableton/link) for Link and Link Audio.
- The [BlueZ SBC library](https://git.kernel.org/pub/scm/bluetooth/sbc.git) for Bluetooth audio.
- [zlib](https://zlib.net).
- inMusic's [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) for the launcher plugin.
- The [Inter](https://rsms.me/inter/) typeface by Rasmus Andersson and the Inter Project Authors.

## Trademarks

Ableton, Live, Push and Link are trademarks of Ableton AG. Akai Professional and MPC are trademarks of inMusic Brands,
Inc. Max for Live is a trademark of Cycling '74. This project is not affiliated with, sponsored or endorsed by any of
them; the names are used only to describe what it works with.
