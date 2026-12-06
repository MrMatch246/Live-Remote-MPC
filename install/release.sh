#!/bin/sh
# Release: build the release app (install/build.sh) and pack it into a disk image for download:
#   install/build/Live-Remote-<version>.dmg   (UDZO, volume "Live Remote <version>": the app and a link to /Applications)
# and print the image's SHA-256, to publish with the release. The app is universal (arm64 and x86_64) and signed with
# the project's own identity "TheGreatElemonade" (install/signing/identity.sh --release), which names no person, e-mail
# or team; only --identity NAME (e.g. a Developer ID) signs with another. It is not notarized (docs/install.md,
# "Making a release").
# Usage: release.sh [--identity NAME] [--skip-mpc] [--skip-plugin]   (never --dev)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
GIVEN=""; prev=""
for a in "$@"; do
    [ "$a" = --dev ] && { echo "release.sh makes releases only (no --dev)"; exit 2; }
    [ "$a" = --ableton-font ] && { echo "a release carries the open font only (no --ableton-font)"; exit 2; }
    [ "$prev" = --identity ] && GIVEN="$a"; prev="$a"
done
sh "$HERE/build.sh" --release "$@"
APP="$HERE/build/Live Remote.app"
VERSION="$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$APP/Contents/Info.plist")"
case "$VERSION" in *.dev*) echo "not a release build: $VERSION"; exit 1;; esac
# the signature names only what it should: without --identity the project's own identity, never a personal one
AUTH="$(codesign -dvv "$APP" 2>&1 | grep '^Authority=' | head -n 1 | cut -d= -f2-)"
if [ -z "$GIVEN" ] && [ "$AUTH" != "TheGreatElemonade" ]; then echo "signed by \"$AUTH\", not TheGreatElemonade"; exit 1; fi
case "$AUTH" in *@*) echo "the signature names an e-mail address: $AUTH"; exit 1;; esac
echo "signed by: $AUTH"
DMG="$HERE/build/Live-Remote-$VERSION.dmg"
SRC="$HERE/build/dmg"
rm -rf "$SRC" "$DMG"
mkdir -p "$SRC"
ditto "$APP" "$SRC/Live Remote.app"   # ditto keeps the signature's extended attributes
ln -s /Applications "$SRC/Applications"
hdiutil create -quiet -volname "Live Remote $VERSION" -srcfolder "$SRC" -fs HFS+ -format UDZO -ov "$DMG"
rm -rf "$SRC"
hdiutil verify -quiet "$DMG"
echo "built $DMG ($(du -h "$DMG" | cut -f1 | tr -d ' '))"
echo "SHA-256: $(shasum -a 256 "$DMG" | cut -d' ' -f1)"
