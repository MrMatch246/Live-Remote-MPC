#!/bin/sh
# Build lrmpc for the MPC (armv7 hard-float, glibc 2.31) with zig (tools/zig).
#   build.sh          release: mpc/build/release/lrmpc (what the installer ships: install/build.sh)
#   build.sh --dev    development: mpc/build/dev/lrmpc with the test hooks (LR_DEV: keys, touches, screenshots and
#                     state for the test tools, lrmpc --map, LR_DUMP, LR_TRACE), and the MPC's dev tools
#                     udprelay (mpc/tools/udprelay.c: the test tools' path to the hooks), udpsend and udpdump (mpc/tools)
#   --ableton-font    the screen font from this Mac's own Ableton Live (Ableton Sans) instead of Inter: a local build
#                     only. Ableton's font may not be distributed: install/build.sh refuses it in a payload.
# LR_DEV=1 in the environment is the same as --dev.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
ZIGCC="$DIR/../tools/zig"
MODE=release; [ "${LR_DEV:-0}" != 0 ] && MODE=dev
FONTARG=""
for a in "$@"; do case "$a" in --dev) MODE=dev;; --release) MODE=release;; --ableton-font) FONTARG=--ableton-font;;
    *) echo "build.sh [--dev|--release] [--ableton-font]"; exit 2;; esac; done
OUT="$DIR/build/$MODE"
mkdir -p "$OUT"
GEN="$DIR/build/gen"   # fonts and icons (make_headers.sh), shared by both modes
sh "$DIR/make_headers.sh" "$GEN" $FONTARG
# the version Settings > About shows: the product's (install/build.sh passes it), else the commit of this folder
VERSION="$LR_VERSION"
if [ -z "$VERSION" ]; then
    VERSION="$(git -C "$DIR" describe --always 2>/dev/null || echo unknown)"
    if [ -n "$(git -C "$DIR/.." status --porcelain -- . 2>/dev/null)" ]; then VERSION="$VERSION-dirty"; fi
fi
T="-target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 -O2 -Wall"
[ $MODE = release ] && T="$T -s"   # a release carries no debug information (and with it no build paths)
BUILD="$VERSION"; if [ $MODE = dev ] && [ -z "$LR_VERSION" ]; then BUILD="$VERSION-dev"; fi   # (a product version of a dev build ends in .dev)
if [ $MODE = dev ]; then
    "$ZIGCC" cc $T -Wno-misleading-indentation -DLR_DEV=1 -DLR_BUILD="\"$BUILD\"" -I"$GEN" -o "$OUT/lrmpc" "$DIR/lrmpc.c" -lm -lpthread
    "$ZIGCC" cc $T -o "$OUT/udprelay" "$DIR/tools/udprelay.c"
    "$ZIGCC" cc $T -o "$OUT/udpsend" "$DIR/tools/udpsend.c"
    "$ZIGCC" cc $T -o "$OUT/udpdump" "$DIR/tools/udpdump.c"
    echo "built $OUT: lrmpc (development: test hooks), udprelay, udpsend, udpdump"
else
    "$ZIGCC" cc $T -Wno-misleading-indentation -DLR_BUILD="\"$VERSION\"" -I"$GEN" -o "$OUT/lrmpc" "$DIR/lrmpc.c" -lm -lpthread
    echo "built $OUT/lrmpc (release)"
fi
