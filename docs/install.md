# Installing Live Remote

Live Remote comes as one Mac app, **Live Remote**. Open it and it guides you through setting everything up, and it
checks each part before going on. You use the same app to update and to uninstall, and its Status page shows
whether every part still works. Everything the app does is also available in a terminal with `lrsetup`, which is
inside the app (see "From a terminal").

## What gets installed

| Where | What | Notes |
|---|---|---|
| Mac | `/Applications/Live Remote.app` | The installer and its status screen. The helper lives inside it. Falls back to `~/Applications` without admin rights. |
| Mac | Live Remote Helper (`Contents/MacOS/Live Remote Helper`, from `helper/`) | A background item of your user (`~/Library/LaunchAgents/com.thegreatelemonade.liveremote.helper.plist`): starts at login, keeps running. It is the only part of Live Remote on the network. It provides the MIDI ports "Live Remote" (pads) and "Live Remote Devices" (for the Push2 surface), Live's device images, waveforms and Max panels. Log: `~/Library/Logs/LiveRemote/helper.log`. |
| Mac | `<User Library>/Remote Scripts/LiveRemote` | The LiveRemote control surface script. The User Library is read from Live's `Library.cfg`. |
| Mac | `~/Library/Application Support/LiveRemote/` | `settings.json` (the MPC's address), `mpc_key` and `mpc_key.pub` (this Mac's SSH key for the MPC, named "Live Remote on <this Mac's name>"), `known_hosts`, the helper's status. |
| MPC | `/data/ssh/authorized_keys` | One line is added: this Mac's key. Other keys are never changed. |
| Mac | `~/.config/live-remote/mpc_host` | The MPC's address, for the script. |
| MPC | `/data/liveremote/` | `lrmpc`, `lrlink`, `lrbt`, `lrwifi`, `lrmpc.sh`, `VERSION`. Your `settings.conf`, `audio.conf` and `bt.conf` (the Bluetooth output) there are never touched. Headphones you pair are kept by the MPC's own Bluetooth service (`/var/lib/bluetooth`), across reboots. |
| MPC | `<SD card>/VST2 Plugins/TheGreatElemonade - VST - Live Remote` | The launcher plugin. It needs an SD card or USB drive: plugins on the internal drive do not show in the MPC's browser. |

## Install

1. **Get the app.** Download `Live-Remote-<version>.dmg` from the project's GitHub Releases page, open it and drag
   **Live Remote** onto **Applications**. To check the download, compare its SHA-256 with the one published with the
   release: `shasum -a 256 ~/Downloads/Live-Remote-<version>.dmg`. The app is universal (Apple silicon and Intel) and
   needs macOS 14 or later. (To build it yourself instead: "Building" below, then open
   `install/build/Live Remote.app`.)

   **The first open.** Live Remote is signed with the project's own certificate, without a Developer ID and not
   notarized by Apple (both need a paid Apple developer account), so macOS blocks the first open of the downloaded app ("Apple could not verify
   ‘Live Remote’ is free of malware…"). Allow it once:
   - **macOS 15 and later:** open Live Remote, click **Done** in the warning, then open **System Settings > Privacy &
     Security**, scroll to *Security*, click **Open Anyway** next to "Live Remote was blocked…", confirm with your
     password, and click **Open Anyway** in the dialog that follows. (Control-click > Open no longer bypasses the check
     on macOS 15.)
   - **macOS 14:** Control-click Live Remote in Applications, choose **Open**, then **Open** in the dialog; or use
     **Open Anyway** in System Settings > Privacy & Security as above.
   - **From a terminal** instead (any version): `xattr -dr com.apple.quarantine "/Applications/Live Remote.app"`
     removes the download mark, after which the app opens normally.

   macOS asks once per downloaded copy: a newer version downloaded later is allowed the same way.
2. **This Mac.** Click *Install on this Mac*.
   - The app copies itself to Applications, starts its helper and installs the script.
   - macOS shows a notice that Live Remote added a background item. That is the helper.
3. **MPC.** On the MPC, go to Menu > Preferences > Enhancements and switch Developer Panel on. This starts its SSH
   server.
   - Click *Find the MPC*, or type its address, then click *Connect*. The MPC announces itself on the network
     (Bonjour, inMusic's network MIDI service): finding it asks the system, nothing probes your network. The
     installer remembers the MPC's name and follows it to a new address.
   - macOS asks once whether Live Remote may find devices on your local network: choose **Allow**.
   - Connecting adds this Mac's own key to the MPC, as one more line: other keys and the MPC's SSH setting stay as
     they are. If the MPC lets anyone on the network in (developer mode's default), the app then asks how SSH should
     be: key-only or open (see "SSH access to the MPC").
   - Click *Install on the MPC*.
   - The first time, click *Restart the MPC app…* so the MPC lists the launcher plugin. Unsaved MPC work is lost.
4. **Ableton Live.** Open Settings > Link, Tempo & MIDI. If Live was open during the install, quit it and open it
   again first. Then set:
   - Control Surface, an empty row: **LiveRemote**, Input None, Output None.
   - Control Surface, another row: **Push2**, Input **Live Remote Devices**, Output **Live Remote Devices**. It runs
     invisibly for the device pages and Live's device images. No IAC bus is needed.
   - MIDI Ports, input **Live Remote**: **Track** on (the pads).
   - Link: **Link Audio** on (audio from Live on the MPC).

   The page checks again every few seconds. It reads what Live writes to its log at its start, and its saved
   settings: after a change in Live's settings, quit and reopen Live to make the checks certain.
5. **Permissions.** See below. The page links to the right place in System Settings.
6. **Status.** Every part, checked. To start Live Remote on the MPC, load the effect **Live Remote** on any track
   and switch **Start** on. The MPC app stops while Live Remote runs. **Home > Exit Live Remote** brings it back. **Home > Power off** (or the
   MPC's Power key) switches the MPC off, as the MPC app's own Shut down does; the MPC app starts as usual at the next
   power on.

## Update

Get or build the new app, open it and click *Install on this Mac* and *Install on the MPC* again. Or, in a
terminal: `lrsetup install`.
- **Unchanged files** are not copied.
- **The helper** restarts with its new version.
- **A running Live Remote on the MPC** restarts with the new version.
- **Live** loads a changed script at its next start.

The app keeps its place and its signature, so macOS asks nothing again.

## SSH access to the MPC

The installer reaches the MPC over SSH, which the Developer Panel starts. The MPC's SSH is in one of two modes:
- **Open** (developer mode's default): anyone on your network can log in as root, with no password and no key, and
  change or delete anything on the MPC. Status shows this as a warning, also when you chose it.
- **Key-only:** only the keys in the MPC's `/data/ssh/authorized_keys` get in. Status lists them by name, e.g.
  "key-only (2 keys: me@laptop, Live Remote on Studio Mac (this computer))".

Live Remote never changes the mode on its own, and it never removes or alters a key it did not add. Right after
*Connect*, and at any time from Status (*Choose…* / *Change…* on "SSH access to the MPC"), the app offers:
- **Key-only (recommended).** First choose your own public key (one from `~/.ssh/*.pub`, or paste one) so that you
  keep your own way in; then *Allow Keys Only*. The MPC's `allow-access.conf` is emptied of its settings, developer
  mode's original kept beside it as `/data/ssh/allow-access.conf.orig`, and its SSH server restarts. Live Remote then
  checks with fresh connections: this Mac's key must get in and a connection without a key must be refused. If not,
  the lock is undone. The MPC undoes it by itself, too, when the Mac goes away before confirming it (about 40 s).
- **Leave open.** Asks for a confirmation; the warning stays in Status.
- **Open again** (when key-only). Puts developer mode's original back (from `.orig`, or developer mode's stock file).
  The keys stay.
- **Add your own key** (when key-only), the same way as before locking.

**The way back from any lock:** on the MPC, switch Developer Panel off and on again (Menu > Preferences >
Enhancements). This wipes `/data/ssh`: SSH is open again, with no keys. *Connect* adds this Mac's key again.

**Using the key yourself.** *Use in Terminal* (in the same place) adds an entry to `~/.ssh/config` after asking:

    Host mpc
        HostName <the MPC's address>
        User root
        IdentityFile "~/Library/Application Support/LiveRemote/mpc_key"
        IdentitiesOnly yes

Then `ssh mpc` (and scp, rsync, ...) reach the MPC. A Host of that name already in `~/.ssh/config` is never
changed: the app offers another name (`mpc-live-remote`, `mpc-2`, ...). The entry goes before the first Host, so a
later `Host *` cannot override it, and an uninstall with its settings removes it again. Without the entry:
`ssh -i ~/Library/Application\ Support/LiveRemote/mpc_key root@<address>`.

In a terminal: `lrsetup mpc ssh [status]`, `lrsetup mpc ssh lock [--key <your .pub file>]`, `lrsetup mpc ssh open`,
`lrsetup mpc ssh add-key <file>`, `lrsetup mpc ssh terminal [<name>]` (`lrsetup mpc lock-ssh` is `ssh lock`).

## Uninstall

In the app, choose Live Remote menu > *Uninstall Live Remote…*, or run
`lrsetup uninstall [computer|mpc|all] [--purge] [--ssh keep|open]`.

It removes:
- the helper and its background item;
- the script;
- the app;
- on the MPC: its programs and the launcher plugin. The MPC app comes back if Live Remote was running.
- on the MPC: this Mac's key line, and only that line, when that leaves nobody locked out (see below).

It keeps:
- your settings, both the MPC's `settings.conf` and `audio.conf` and the Mac's settings. `--purge` removes those
  too: `~/Library/Application Support/LiveRemote` (with this Mac's key, when the MPC no longer needs it),
  `~/.config/live-remote`, the `~/.ssh/config` entry Live Remote added, the helper's log
  (`~/Library/Logs/LiveRemote`), the Max panel cache (`~/Library/Caches/LiveRemote`) and the app's own preferences.
  A Live that is still running keeps the old script loaded until it quits, and may write `~/.config/live-remote`
  again until then: the uninstall says so.
- Live's Control Surface rows. They stay as they are until you change them.

**While the MPC's SSH is key-only** and this Mac's key is one of the keys, removing it from the MPC could lock
everyone out, so the uninstall asks first (the app shows the choice; in a terminal it stops and asks for `--ssh`):
- **Keep the Live Remote key** (`--ssh keep`): the key stays on the MPC and on this Mac
  (`~/Library/Application Support/LiveRemote/mpc_key`, also with `--purge`), so you can still get in with it.
- **Open SSH again** (`--ssh open`): developer mode's open SSH comes back; once a connection without a key gets in,
  this Mac's key line goes, and with `--purge` its files too.

Uninstalling only this Mac with `--purge` keeps the key while the MPC is key-only and lets it in, and when the MPC
does not answer.

## What you allow, once, and why

| Permission | For | Why |
|---|---|---|
| Local Network: **Ableton Live** | Link and audio from Live (Link Audio) | Live itself talks to the MPC's audio receiver (lrlink), which is a Link peer. Without it: "0 Links" in Live, "No Link peer" on the MPC. |
| Local Network: **Live Remote** | The helper and the installer | The helper relays everything between Live and the MPC, and the app finds the MPC (Bonjour) and reaches it over SSH. macOS keys each answer by the signing identifier and the program's path. The installer keeps both the same, so updates keep the answer. Expect the question when the helper first hears the MPC, and possibly once for the app when it first looks for the MPC. |
| Login Items: **Live Remote Helper** | The helper | Allowed by default (macOS only shows a notice). Switching it off stops Live Remote. |
| A firewall on this Mac (if you use one) | The same traffic | Allow Live Remote and Ableton Live on the local network: Live Remote's helper (UDP out 47801/47806, in 47802/47820); the installer's SSH (TCP 22); Live's Link (UDP, and multicast 224.76.78.75:20808). |

Nothing else: no Automation, no Accessibility, no Screen Recording, no file access.
- **No file access** because the script opens audio files inside Live and hands them to the helper already open.
- **Max panels:** the script copies their pictures into the helper's cache.

**Why not SMAppService.** The helper is a plain launchd agent of your user, not an SMAppService agent, because
SMAppService does not work reliably for a helper without a Developer ID signature:
- **Self-made signature:** the system tracks the agent by a checksum of its executable and renews it only long
  after an update. Until then the agent fails to start ("spawn failed").
- **Apple Development certificate:** the background task service cannot evaluate the signature (error -67068) and
  treats the helper as having no Team ID. The same failure follows, and AssociatedBundleIdentifiers is ignored.

A plain agent is loaded again from its plist at once. Local Network does not depend on this choice: macOS keys its
answer by the signing identifier and the program's path, which the installer keeps the same. A Developer ID
certificate (paid Apple Developer Program) would be needed to use SMAppService.

**How the signature stays the same.** `install/signing/identity.sh` signs the app, the helper and lrsetup with one
identity, the same for every build of a kind, so macOS keeps its Local Network answer across updates:
- **A release** (`install/build.sh`, `install/release.sh`): the project's own certificate **TheGreatElemonade**, a
  self-made code signing certificate that names no person, e-mail address or team. It is taken from the login
  keychain if it is there, else created once in its own keychain (`~/Library/Keychains/live-remote-release.keychain-db`),
  with no prompt. Only `--identity NAME` (for example a Developer ID) signs a release with another identity; an Apple
  Development or Apple Distribution certificate is never picked by itself.
- **A development build** (`--dev`): `--identity` or `LR_SIGN_IDENTITY` if given, else an Apple Development or
  Developer ID certificate if the Mac has a valid one, else a local certificate created once in
  `~/Library/Keychains/live-remote-signing.keychain-db`.
- A firewall cannot verify a self-made certificate that no trusted root vouches for: it may warn that the signature is
  faulty and identify the programs by their path only.
- Keep the keychain files: a new certificate means macOS asks Local Network once more. Switching between two
  identities also means one new Local Network question.

## Troubleshooting

The Status page (or `lrsetup status`) names the broken part. Each problem it can report:

| Check says | Cause | Do |
|---|---|---|
| Live Remote helper: installed, but not loaded | The background item was switched off | *Start it*. If it stays off: System Settings > General > Login Items & Extensions: switch Live Remote Helper on. |
| Helper loaded, but not running | The helper crashed or exited | Look in `~/Library/Logs/LiveRemote/helper.log`, then use *Restart it*. |
| MIDI ports: could not create | CoreMIDI | Restart the helper. Live sees new ports only at its start. |
| LiveRemote in Live: Live runs, but the script does not | Not selected, or Live was started before the install | Choose it in Live's settings, or restart Live. |
| Live still runs the script's version X | Live loads scripts at start | Restart Live. |
| Push2: on IAC buses | Push2 runs on IAC buses instead of the helper's ports | It works, but switch both ports to Live Remote Devices and the IAC buses are no longer needed. |
| Push2: Input and Output on the same IAC bus | Live's feedback loops back: parameters run wild | Use Live Remote Devices for both. |
| Push2: Live has not loaded it | The ports were not there when Live started | Start Live after the helper (it starts at login). |
| MIDI input Live Remote: Track is off | The pads play nothing | Switch Track on for the input "Live Remote". |
| Local Network: switched off | A No to macOS's question, or a toggle | System Settings > Privacy & Security > Local Network: switch on Ableton Live and Live Remote. |
| MPC: no route to the MPC | Local Network for Live Remote is off, or the address is wrong | As above, or use *Find the MPC*. |
| MPC: refused SSH, or did not answer | Developer Panel off, MPC off, or on another network | Switch the Developer Panel on. |
| MPC: does not accept this computer's key | Key-only MPC, our key not added | Connect again: it uses your own SSH setup to add the key, or prints the key to add. |
| MPC and computer connected: the helper hears nothing | Local Network for Live Remote, or a firewall on this Mac | Allow Live Remote and Live on the local network. |
| Audio from Live: nothing arrives | Link Audio off in Live, or Live blocked from the network | Switch Link Audio on, and allow Live on the local network (Local Network, and a firewall on this Mac if you use one). |
| (on the MPC) Bluetooth headphones not found | Not in pairing mode, or already connected to a phone | Hold their power or Bluetooth button until a light flashes, then Search Again on the MPC's Bluetooth page. |
| (on the MPC) Headphones: Lost / dropouts on them | Out of reach, or the 2.4 GHz radio is busy (the MPC's Wi-Fi and Bluetooth share one chip) | Come closer; if the router offers 5 GHz, putting the MPC on it frees the 2.4 GHz band for the headphones. The audio plays on the MPC's outputs until the headphones are back. |
| Launcher plugin: no SD card or USB drive | Internal-drive plugins do not show | Insert one, then install on the MPC again. |

**After turning the MPC's developer mode off and on**, `/data/ssh` is wiped: the MPC is open again and this Mac's
key is gone. *Connect* adds the key again (see "SSH access to the MPC").

## From a terminal

`lrsetup` is in `/Applications/Live Remote.app/Contents/MacOS/`.
- **Commands:**
  - `lrsetup status`
  - `lrsetup install [computer|mpc|all]`
  - `lrsetup uninstall ... [--purge] [--ssh keep|open]`
  - `lrsetup mpc find | use <address> | start | stop | restart-app`
  - `lrsetup mpc ssh [status | lock [--key <file>] | open | add-key <file> | terminal [<name>]]`
  - `lrsetup helper restart`
- **`--json`** gives what the app reads.
- **From a build** (`install/build/Live Remote.app`), it installs that build.

## Building

Requirements: macOS 14 or later with the Xcode command line tools (clang, swiftc), Go, Python 3.11 with Pillow, and the
submodules (`git submodule update --init --recursive`). The MPC programs are cross-compiled with zig: `tools/zig` uses `ZIG` or a
`zig` on the PATH, else installs a pinned copy into the SDK's tool folder (`sdk/.sdk-tools`, network needed once).

`sh install/build.sh` builds `install/build/Live Remote.app` with everything it installs: the MPC programs
(`mpc/build.sh`, `mpc/build_audio.sh`), the launcher plugin (`launcher/Live Remote`, built with the SDK), the helper
(`helper/build_mac.sh`), `lrsetup` (Go) and the app (Swift), signed with one identity (`install/signing/identity.sh`).

Font: the MPC's screen uses the open font Inter (`third_party/fonts/inter`).

### Making a release

`sh install/release.sh` builds the release app (`install/build.sh`) and packs it into
`install/build/Live-Remote-<version>.dmg`: a compressed disk image (UDZO) with the volume name
"Live Remote <version>", holding the app and a link to /Applications, nothing else. It prints the image's SHA-256;
publish it with the image on the GitHub Releases page. `install/build/` is not part of the repository.

- **Architectures:** the app's programs (the app, its helper, lrsetup) are universal, arm64 and x86_64; the minimum
  is macOS 14.
- **Signature:** the app is signed with the project's own certificate "TheGreatElemonade" (see "How the signature
  stays the same"; `--identity NAME` for another) and is **not notarized**: downloaded, it is blocked on its first open until it is allowed once
  (step 1 of "Install"). With a Developer ID certificate the image could be notarized (`xcrun notarytool submit
  --wait`, then `xcrun stapler staple`); the release script does not do that.
- Check an image before publishing: `hdiutil attach` it, then `codesign --verify --deep --strict` on the app inside.

### Plug-in presets and macOS permissions

The helper reads the plug-ins' preset folders for the device pages' Presets lists. Folders on another drive (an
external library), in Documents, Desktop or Downloads make macOS ask once whether the Live Remote Helper may read
them; the other folders are listed meanwhile. Declining leaves those presets out (System Settings, Privacy &
Security, Files and Folders, changes it later). The NKS presets come from the NKS database (Komplete Kontrol's), read
with the system's sqlite3.

### Release and development builds

`install/build.sh` builds a **release**: what a user gets, with nothing only development uses. A **development** build
adds, and only it:

| Part | What | Used by |
|---|---|---|
| Script | `devtools.py`: the probe hook (runs `~/.config/live-remote/probe.py` inside Live) and the `describe` command | ad-hoc inspection of Live's objects while developing |
| lrmpc | the test hooks on the MPC's loopback, UDP 47809 (keys, touches, screenshots, state, pads, perf), `lrmpc --map`, `LR_DUMP`, `LR_TRACE` | the test tools |
| lrlink | the commands `cap`, `test buf`, `test drop`, `test tone` (port 47812) | audio measurements |
| MPC tools | `udprelay` (the test tools' path to the hooks), `udpsend`, `udpdump` in `/data/liveremote` | the test tools, lrlink's commands |

Switch with `--dev` (or `LR_DEV=1` in the environment):
- **Development, all of it through the installer:** `sh install/build.sh --dev`, then
  `"install/build/Live Remote.app/Contents/MacOS/lrsetup" install`. Its version ends in `.dev`.
- **Development, quick paths:** `sh mpc/build.sh --dev && sh mpc/build_audio.sh --dev && sh mpc/deploy.sh --mpc <address>`
  (lrmpc, lrlink and the MPC's dev tools over SSH, with the installer's key when there is one; `deploy.sh` refuses a missing or
  stale development build); the script with `devtools.py` comes with the development installer above.
- **Back to the release:** `sh install/build.sh`, then `lrsetup install`. It replaces every program and removes what
  a release does not have: `devtools.py` from the script, `udprelay`, `udpsend`, `udpdump` from the MPC. `lrsetup status`
  warns while any of them is still on the MPC. The build refuses a release payload with a development part.

The builds live apart (`mpc/build/release/`, `mpc/build/dev/`), so neither overwrites the other.

## Tests

The test suites (lrmpc on the Mac against recorded Sets and reference screenshots, the script's and the helper's
unit tests, a fuzzer, the tools for a real MPC) are not part of this repository. Included: the installer core's Go
tests, `cd install/core && go test ./...`.
