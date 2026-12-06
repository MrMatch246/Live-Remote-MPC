#!/bin/sh
# Build the helper for macOS (arm64 + x86_64). Usage: build_mac.sh <output> [version]
# Normally run by install/build.sh, which puts it into the Live Remote app and signs it.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$DIR/build/lrhelper}"; VERSION="${2:-dev}"
mkdir -p "$(dirname "$OUT")"
cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -mmacosx-version-min=14.0 \
  -arch arm64 -arch x86_64 -DLRH_VERSION="\"$VERSION\"" -o "$OUT" "$DIR"/core/*.c "$DIR/mac/plat_mac.c" \
      "$DIR/../third_party/zlib/inflate.c" "$DIR/../third_party/zlib/inftrees.c" "$DIR/../third_party/zlib/inffast.c" "$DIR/../third_party/zlib/zutil.c" "$DIR/../third_party/zlib/adler32.c" "$DIR/../third_party/zlib/crc32.c" \
  -framework CoreMIDI -framework CoreFoundation -framework AudioToolbox -framework ImageIO -framework CoreGraphics
