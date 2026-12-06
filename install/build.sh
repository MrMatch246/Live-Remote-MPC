#!/bin/sh
# Build the Live Remote app (the installer, its status screen and the helper's home) with everything it installs:
#   install/build/Live Remote.app
#     Contents/MacOS/Live Remote        the installer app (install/mac, SwiftUI)
#     Contents/MacOS/lrsetup            its core (install/core, Go): install, update, uninstall, status
#     Contents/MacOS/Live Remote Helper the helper (helper/; lrsetup installs its launchd agent)
#     Contents/Resources/payload/       script/LiveRemote, mpc/bin (lrmpc, lrlink, lrmpc.sh), mpc/plugin (the launcher)
# signed with a stable identity (install/signing/identity.sh: a release with the project's own "TheGreatElemonade",
# a development build with this Mac's). Then:
#   open "install/build/Live Remote.app"                      the guided setup (installs itself to Applications)
#   "install/build/Live Remote.app/Contents/MacOS/lrsetup" install|status|uninstall ...   the same from a terminal
# Options: --skip-mpc (reuse the MPC programs already built), --skip-plugin (reuse the launcher plugin's build),
#   --identity NAME (sign with that identity instead, e.g. a Developer ID),
#   --dev (or LR_DEV=1): a development build. A release (the default) carries nothing that only development uses; a
#   development build adds the LiveRemote script's devtools.py (the probe hook and the "describe" command), lrmpc's and
#   lrlink's test hooks (mpc/build.sh --dev), the MPC's dev tools udprelay, udpsend, udpdump and the app's demo state (--demo, for
#   the README's pictures). Its version ends in ".dev". Installing a release over it removes all of
#   these again (lrsetup removes the files it owns that the new payload does not have).
#   --ableton-font: lrmpc's screen font from this Mac's own Ableton Live instead of Inter. For your own Mac only: an
#   app built with it must not be given to anyone (Ableton's font is not ours to distribute). Its version ends in
#   "+ableton-font"; without the flag the build refuses an lrmpc that carries Ableton's font.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
LR="$(cd "$HERE/.." && pwd)"   # the repository
OUT="$HERE/build"
APP="$OUT/Live Remote.app"
SKIP_MPC=0; SKIP_PLUGIN=0; MODE=release; [ "${LR_DEV:-0}" != 0 ] && MODE=dev; FONT=open
IDENTITY=""
while [ $# -gt 0 ]; do case "$1" in --skip-mpc) SKIP_MPC=1;; --skip-plugin) SKIP_PLUGIN=1;; --dev) MODE=dev;; --release) MODE=release;;
    --ableton-font) FONT=ableton;;
    --identity) IDENTITY="$2"; shift;;
    *) echo "build.sh [--dev] [--skip-mpc] [--skip-plugin] [--ableton-font] [--identity NAME]"; exit 2;; esac; shift; done
FONTARG=""; [ $FONT = ableton ] && FONTARG=--ableton-font
MB="$LR/mpc/build/$MODE"   # the MPC programs of this mode

# ---- the version: install/VERSION + the commit; a build from changed files gets the time too (each build differs) ----
BASE="$(cat "$HERE/VERSION")"
REV="$(git -C "$LR" rev-parse --short HEAD 2>/dev/null || echo 0)"
DEVTAG=""; [ $MODE = dev ] && DEVTAG=".dev"
if [ -n "$(git -C "$LR" status --porcelain -- . 2>/dev/null)" ]; then VERSION="$BASE+$REV$DEVTAG.$(date +%Y%m%d%H%M%S)"; else VERSION="$BASE+$REV$DEVTAG"; fi
[ $FONT = ableton ] && VERSION="$VERSION+ableton-font"
BUILDNO="$(git -C "$LR" rev-list --count HEAD 2>/dev/null || echo 1)"
echo "Live Remote $VERSION ($MODE)"
mkdir -p "$OUT"
STAGE="$OUT/stage"
rm -rf "$STAGE"; mkdir -p "$STAGE"

# ---- the MPC's programs ----
if [ $SKIP_MPC = 0 ]; then
    LR_VERSION="$VERSION" sh "$LR/mpc/build.sh" --$MODE $FONTARG   # Settings > About on the MPC shows this version
    if [ ! -f "$MB/lrlink" ] || [ ! -f "$MB/lrbt" ] || [ -n "$(find "$LR/mpc/lrlink.cpp" "$LR/mpc/lrbt.c" "$LR/mpc/a2dp.c" "$LR/mpc/a2dp_conf.c" \
        "$LR/mpc/a2dp.h" "$LR/mpc/sdbus.h" "$LR/mpc/lrwifi.c" -newer "$MB/lrlink" 2>/dev/null)" ]; then sh "$LR/mpc/build_audio.sh" --$MODE; fi
fi
MPCBIN="lrmpc lrlink lrbt lrwifi"; [ $MODE = dev ] && MPCBIN="$MPCBIN udprelay udpsend udpdump"
for f in $MPCBIN; do [ -f "$MB/$f" ] || { echo "missing mpc/build/$MODE/$f (run without --skip-mpc)"; exit 1; }; done
grep -q "LR_FONT_SOURCE=$FONT" "$MB/lrmpc" || { echo "mpc/build/$MODE/lrmpc was not built with the $FONT font (run without --skip-mpc)"; exit 1; }

# ---- the launcher plugin (launcher/Live Remote, built with the MPC Plugin SDK) ----
PLUG="$LR/launcher/Live Remote/build/TheGreatElemonade - VST - Live Remote"
if [ $SKIP_PLUGIN = 0 ] && { [ ! -d "$PLUG" ] || [ -n "$(find "$LR/launcher/Live Remote/src" "$LR/launcher/Live Remote/plugin.json" -newer "$PLUG/VST/live-remote-arm32.so" 2>/dev/null)" ]; }; then
    [ -f "$LR/sdk/tools/build.py" ] || { echo "the SDK submodule is missing: git submodule update --init sdk"; exit 1; }
    (cd "$LR" && python3 sdk/tools/build.py "launcher/Live Remote")
fi
[ -d "$PLUG" ] || { echo "missing the launcher plugin's build"; exit 1; }

# ---- the payload ----
P="$STAGE/payload"
mkdir -p "$P/script" "$P/mpc/bin" "$P/mpc/plugin"
DEVX=""; [ $MODE = release ] && DEVX="--exclude devtools.py"   # the probe hook: never in a release
rsync -a --exclude __pycache__ --exclude '*.pyc' --exclude .DS_Store $DEVX "$LR/live/LiveRemote" "$P/script/"
for f in $MPCBIN; do cp "$MB/$f" "$P/mpc/bin/"; done
cp "$LR/mpc/lrmpc.sh" "$P/mpc/bin/"
if [ $MODE = release ]; then   # a release carries no development part: checked, not assumed
    [ ! -e "$P/script/LiveRemote/devtools.py" ] || { echo "release payload has devtools.py"; exit 1; }
    ! grep -q "Q sel=" "$P/mpc/bin/lrmpc" || { echo "release lrmpc has the test hooks (built with --dev?)"; exit 1; }
    ! grep -q "lrcap_in" "$P/mpc/bin/lrlink" || { echo "release lrlink has the test commands (built with --dev?)"; exit 1; }
fi
rsync -a --exclude .DS_Store "$PLUG" "$P/mpc/plugin/"
(cd "$P" && find . -type f ! -name manifest.json | LC_ALL=C sort | while read -r f; do
    printf '%s\t%s\n' "${f#./}" "$(shasum -a 256 "$f" | cut -d' ' -f1)"; done) > "$STAGE/sums"
python3 - "$STAGE/sums" "$P/manifest.json" "$VERSION" "$MODE" <<'EOF'
import json, sys, datetime
files = dict(l.rstrip("\n").split("\t") for l in open(sys.argv[1]) if l.strip())
json.dump({"version": sys.argv[3], "built": datetime.datetime.now().isoformat(timespec="seconds"), "dev": sys.argv[4] == "dev",
           "files": files}, open(sys.argv[2], "w"), indent=1, sort_keys=True)
EOF

# ---- the programs (universal: Apple silicon and Intel) ----
sh "$LR/helper/build_mac.sh" "$STAGE/lrhelper" "$VERSION"
(cd "$HERE/core" && GOOS=darwin GOARCH=arm64 CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" -o "$STAGE/lrsetup-arm64" . &&
    GOOS=darwin GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" -o "$STAGE/lrsetup-amd64" .)
lipo -create -output "$STAGE/lrsetup" "$STAGE/lrsetup-arm64" "$STAGE/lrsetup-amd64"
SWIFTDEV=""; [ $MODE = dev ] && SWIFTDEV="-D LR_DEV"   # the demo state (mac/Sources/Demo.swift): development builds only
for A in arm64 x86_64; do
    swiftc -O $SWIFTDEV -target $A-apple-macos14.0 -o "$STAGE/app-$A" "$HERE"/mac/Sources/*.swift 2>&1 | grep -v '^$' || true
    [ -f "$STAGE/app-$A" ] || { echo "the app did not build"; exit 1; }
done
lipo -create -output "$STAGE/app" "$STAGE/app-arm64" "$STAGE/app-x86_64"
[ -f "$OUT/AppIcon.icns" ] || swift "$HERE/mac/make_icon.swift" "$OUT/AppIcon.icns"

# ---- the bundle ----
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
sed -e "s|LR_VERSION|$VERSION|" -e "s|LR_BUILD_NUMBER|$BUILDNO|" "$HERE/mac/Info.plist" > "$APP/Contents/Info.plist"
printf 'APPL????' > "$APP/Contents/PkgInfo"
cp "$STAGE/app" "$APP/Contents/MacOS/Live Remote"
cp "$STAGE/lrsetup" "$APP/Contents/MacOS/"
cp "$STAGE/lrhelper" "$APP/Contents/MacOS/Live Remote Helper"
cp "$OUT/AppIcon.icns" "$APP/Contents/Resources/"
cp -R "$P" "$APP/Contents/Resources/payload"

# ---- one signature for all three programs: one identity for macOS (Local Network) ----
ID="$(sh "$HERE/signing/identity.sh" $([ $MODE = release ] && echo --release) ${IDENTITY:+--identity "$IDENTITY"})"
NAME="$(printf '%s' "$ID" | cut -f1)"; KC="$(printf '%s' "$ID" | cut -f2)"
KCARG=""; [ -n "$KC" ] && KCARG="--keychain $KC"
for X in "Live Remote Helper" lrsetup; do
    codesign --force --timestamp=none --options runtime -s "$NAME" $KCARG -i com.thegreatelemonade.liveremote "$APP/Contents/MacOS/$X"
done
codesign --force --timestamp=none --options runtime -s "$NAME" $KCARG "$APP"
codesign --verify --strict --deep "$APP"
rm -rf "$STAGE"
echo "built $APP ($VERSION, $MODE), signed by \"$NAME\""
