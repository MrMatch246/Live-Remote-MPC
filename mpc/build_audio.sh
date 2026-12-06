#!/bin/sh
# Build the MPC audio tools: lrlink (Link Audio receiver, needs Ableton's Link SDK), lrbt (Bluetooth headphones) and
# lrwifi (Wi-Fi power saving).
#   build_audio.sh          release: mpc/build/release/
#   build_audio.sh --dev    development: mpc/build/dev/, lrlink with its test commands and capture (LR_DEV: "cap",
#                           "test buf", "test drop": audio measurements), and lrplay (UDP PCM test player)
# LR_DEV=1 in the environment is the same as --dev.
# Link SDK: the submodule live-remote/third_party/link (pinned; after a fresh clone:
#   git submodule update --init --recursive live-remote/third_party/link). Link is GPLv2.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
ZIGCC="$DIR/../tools/zig"
LINK="${LINK_SDK:-$DIR/../third_party/link}"
MODE=release; [ "${LR_DEV:-0}" != 0 ] && MODE=dev
for a in "$@"; do case "$a" in --dev) MODE=dev;; --release) MODE=release;; *) echo "build_audio.sh [--dev|--release]"; exit 2;; esac; done
OUT="$DIR/build/$MODE"
T="-target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 -O2"
[ $MODE = release ] && T="$T -s"   # a release carries no debug information (and with it no build paths)
DEF=""; [ $MODE = dev ] && DEF="-DLR_DEV=1"
mkdir -p "$OUT"
"$ZIGCC" cc $T -Wall -o "$OUT/lrwifi" "$DIR/lrwifi.c"
# SBC (Bluetooth headphones): BlueZ's libsbc, the submodule live-remote/third_party/sbc (LGPL-2.1-or-later; its NEON
# code runs on the Cortex-A17), and a2dp.c on it
SBC="$DIR/../third_party/sbc/sbc"
[ -f "$SBC/sbc.c" ] || { echo "no libsbc: git submodule update --init live-remote/third_party/sbc"; exit 1; }
OBJ="$OUT/obj"; mkdir -p "$OBJ"
for f in sbc sbc_primitives sbc_primitives_neon sbc_primitives_armv6 sbc_primitives_iwmmxt sbc_primitives_mmx sbc_primitives_sse; do
  "$ZIGCC" cc $T -w -I"$SBC" -c -o "$OBJ/$f.o" "$SBC/$f.c"
done
"$ZIGCC" cc $T -Wall -c -o "$OBJ/a2dp.o" "$DIR/a2dp.c"
"$ZIGCC" cc $T -Wall -c -o "$OBJ/a2dp_conf.o" "$DIR/a2dp_conf.c"
"$ZIGCC" c++ $T -std=c++17 $DEF -DLINK_PLATFORM_LINUX=1 -DLINK_PLATFORM_UNIX=1 -I"$LINK/include" \
  -I"$LINK/modules/asio-standalone/include" -o "$OUT/lrlink" "$DIR/lrlink.cpp" "$OBJ"/a2dp.o "$OBJ"/a2dp_conf.o "$OBJ"/sbc*.o -lpthread
# lrbt: BlueZ over D-Bus (the MPC's libsystemd, loaded at run time)
"$ZIGCC" cc $T -Wall -Wextra -Wno-unused-parameter -o "$OUT/lrbt" "$DIR/lrbt.c" "$OBJ/a2dp_conf.o" -ldl -lm
[ $MODE = dev ] && "$ZIGCC" cc $T -Wall -o "$OUT/lrplay" "$DIR/lrplay.c" -lm
echo "built $OUT: lrwifi lrlink lrbt$([ $MODE = dev ] && echo ' (development) lrplay')"
