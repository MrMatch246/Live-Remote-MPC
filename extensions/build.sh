#!/bin/sh
# Build a Live Remote extension (extensions/lrx.h) for the MPC: a shared object for armv7 hard-float, glibc 2.31,
# built with the zig toolchain the MPC build uses (tools/zig).
#   build.sh OUT.so SOURCE...   C (.c) and C++ (.cpp, .cc) sources; extra flags in $LRX_CFLAGS
# The object exports lrx_entry only; everything else stays inside it. C++ code is linked with its standard library
# statically, so the extension needs nothing on the MPC beyond glibc. Install: copy OUT.so to /data/liveremote/ext/
# and restart Live Remote.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
ZIG="$DIR/../tools/zig"
[ $# -ge 2 ] || { echo "usage: build.sh OUT.so SOURCE..."; exit 2; }
OUT="$1"; shift
T="-target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 -O2 -fPIC -fvisibility=hidden -Wall -I$DIR"
CXX=0
for s in "$@"; do case "$s" in *.cpp|*.cc|*.cxx) CXX=1;; esac; done
if [ $CXX = 1 ]; then
    "$ZIG" c++ $T $LRX_CFLAGS -shared -s -o "$OUT" "$@" -lm
else
    "$ZIG" cc $T $LRX_CFLAGS -shared -s -o "$OUT" "$@" -lm
fi
echo "built $OUT"
