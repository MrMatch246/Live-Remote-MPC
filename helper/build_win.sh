#!/bin/sh
# Cross-compile the helper for Windows (x86_64 and arm64) with the SDK's zig, from macOS. Output: build/win/
# What runs on Windows today and what needs a Windows machine: helper/win/README.md.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
ZIGCC="$DIR/../tools/zig"
VERSION="${1:-dev}"
mkdir -p "$DIR/build/win"
for T in x86_64-windows-gnu aarch64-windows-gnu; do
    "$ZIGCC" cc -target $T -std=gnu11 -O2 -Wall -Wno-unused-parameter -DLRH_VERSION="\"$VERSION\"" \
      -o "$DIR/build/win/lrhelper-${T%%-*}.exe" "$DIR"/core/*.c "$DIR/win/plat_win.c" \
      "$DIR/../third_party/zlib/inflate.c" "$DIR/../third_party/zlib/inftrees.c" "$DIR/../third_party/zlib/inffast.c" "$DIR/../third_party/zlib/zutil.c" "$DIR/../third_party/zlib/adler32.c" "$DIR/../third_party/zlib/crc32.c" -lws2_32
done
echo "built $DIR/build/win/lrhelper-x86_64.exe, lrhelper-aarch64.exe"
