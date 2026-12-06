# Live Remote helper

The computer's side of Live Remote, beside the LiveRemote script in Live: the only process on the network, the MIDI
ports ("Live Remote" for the pads, the pair "Live Remote Devices" for the stock Push2 surface), Live's device images
(real-time receiver), waveform peaks and Max for Live panels. Protocol and roles: the top of `core/lrh_main.c`.

- `core/`: portable C11 (`lrh.h` lists the parts), over `core/plat.h`.
- `mac/plat_mac.c`: macOS (CoreMIDI, ExtAudioFile, ImageIO, the pthread sync of Live's real-time channel, the
  file channel that takes files opened by Live).
- `win/plat_win.c`: Windows, partly done (see `win/README.md`).
- `build_mac.sh`: universal binary. `install/build.sh` puts it in the Live Remote app as
  `Contents/MacOS/Live Remote Helper`, the app's agent.
- `build_win.sh`: cross-built for Windows (x86_64, arm64) with the SDK's zig.

Run by hand for debugging: stop the agent first (`launchctl bootout gui/$(id -u)/com.thegreatelemonade.liveremote.helper`),
then run `"/Applications/Live Remote.app/Contents/MacOS/Live Remote Helper" -v`. The installer's `lrsetup install computer`
starts the agent again.
