#!/bin/sh
# Development deploy: copy the development build (mpc/build.sh --dev, mpc/build_audio.sh --dev) to the MPC with the dev
# tools (udprelay, udpsend, udpdump) and (re)start Live Remote there as the live-remote service, as the launcher plugin
# does. A release goes through the installer (install/build.sh, lrsetup install mpc), which also removes the dev tools.
# Usage: deploy.sh --mpc HOST [lrmpc args]   (or MPC_HOST=HOST deploy.sh [lrmpc args])
#   HOST: the MPC's address or an ssh host alias; "root@" is added when it names no user. MPC_SSH_KEY picks a key
#   (default: the installer's, ~/Library/Application Support/LiveRemote/mpc_key, if it exists; else ssh's own setup).
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
H="$MPC_HOST"
if [ "$1" = --mpc ]; then H="$2"; shift 2; fi
[ -n "$H" ] || { echo "usage: deploy.sh --mpc HOST [lrmpc args]  (or set MPC_HOST)"; exit 2; }
case "$H" in *@*) ;; *) H="root@$H";; esac
KEY="${MPC_SSH_KEY:-$HOME/Library/Application Support/LiveRemote/mpc_key}"
if [ -f "$KEY" ]; then
    sshx() { ssh -i "$KEY" "$@"; }; scpx() { scp -i "$KEY" "$@"; }
else
    sshx() { ssh "$@"; }; scpx() { scp "$@"; }
fi
B="$DIR/build/dev"
for f in lrmpc udprelay; do
    [ -f "$B/$f" ] || { echo "no development build: sh mpc/build.sh --dev"; exit 1; }
done
# never a stale binary: lrmpc must be newer than every source it is built from
STALE="$(find "$DIR" -maxdepth 1 \( -name '*.c' -o -name '*.h' \) ! -name lrplay.c ! -name lrwifi.c -newer "$B/lrmpc" | head -3; find "$DIR/../extensions" \( -name '*.c' -o -name '*.h' \) -newer "$B/lrmpc" | head -3)"
if [ -n "$STALE" ]; then echo "mpc/build/dev/lrmpc is older than $(echo $STALE): sh mpc/build.sh --dev"; exit 1; fi
if [ -f "$B/lrlink" ] && [ -n "$(find "$DIR/lrlink.cpp" "$DIR/lrbt.c" "$DIR/a2dp.c" "$DIR/a2dp_conf.c" "$DIR/a2dp.h" "$DIR/sdbus.h" -newer "$B/lrlink")" ]; then
    echo "mpc/build/dev/lrlink or lrbt is stale: sh mpc/build_audio.sh --dev"; exit 1; fi
scpx -q "$B/lrmpc" "$H":/data/liveremote/lrmpc.new
scpx -q "$DIR/lrmpc.sh" "$H":/data/liveremote/lrmpc.sh
if [ -f "$B/lrlink" ]; then scpx -q "$B/lrlink" "$H":/data/liveremote/lrlink.new; fi
if [ -f "$B/lrbt" ]; then scpx -q "$B/lrbt" "$H":/data/liveremote/lrbt.new; fi
for f in lrwifi udprelay udpsend udpdump; do if [ -f "$B/$f" ]; then scpx -q "$B/$f" "$H":/data/liveremote/$f; fi; done
VERSION="$(git -C "$DIR" describe --always --dirty 2>/dev/null || echo unknown)-dev"
sshx "$H" "cd /data/liveremote && mv lrmpc.new lrmpc && { [ -f lrlink.new ] && mv lrlink.new lrlink; true; } && { [ -f lrbt.new ] && mv lrbt.new lrbt; true; } && echo $VERSION > VERSION && \
  systemctl stop live-remote 2>/dev/null; if pidof lrmpc >/dev/null; then kill \$(pidof lrmpc); sleep 15; fi; \
  systemctl reset-failed live-remote 2>/dev/null; systemd-run --unit=live-remote --collect --quiet /data/liveremote/lrmpc.sh $*; \
  sleep 7; pidof lrmpc >/dev/null && echo 'lrmpc running (development build)' || cat /tmp/lrmpc.out"
