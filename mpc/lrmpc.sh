#!/bin/sh
# Stop the MPC app, run Live Remote, then bring the MPC app back when it ends (however it ends), or, after Home > Power
# off, switch the MPC off.
cd /data/liveremote
systemctl stop acvs
# The MPC app renders plugin filmstrips into temp files on every start and never removes them (they sit on
# /data via the /var overlay). Restarting it for Live Remote would fill /data over time; while it is stopped,
# none of them is in use.
rm -f /var/tmp/filmstrips/temp_*.img
# Wi-Fi power saving off while Live Remote runs: with it on, the access point holds the MPC's packets and hands them
# over once per beacon (~100 ms), so Live's audio and state would arrive in bursts. Put back as it was afterwards.
PS=""; [ -x ./lrwifi ] && PS=$(./lrwifi 2>/dev/null | awk '{print $NF}') && ./lrwifi off >/dev/null 2>&1
# Audio from Live (Link Audio) on the MPC's own card, which is free while the MPC app is stopped; lrmpc drives it.
[ -x ./lrlink ] && { ./lrlink > /tmp/lrlink.out 2>&1 & LRLINK=$!; }
# Bluetooth headphones (Settings > Audio from Live > Output): lrbt pairs and connects them and hands them to lrlink. It
# switches the radio on only while it is needed and puts the MPC app's Bluetooth back as it was when it ends.
[ -x ./lrbt ] && { ./lrbt > /tmp/lrbt.out 2>&1 & LRBT=$!; }
./lrmpc "$@" > /tmp/lrmpc.out 2>&1
RC=$?
# lrbt disconnects the headphones and restores the MPC app's Bluetooth (also after a crash: "lrbt restore")
if [ -n "$LRBT" ]; then
    kill $LRBT 2>/dev/null
    for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do kill -0 $LRBT 2>/dev/null || break; sleep 0.1; done
    kill -9 $LRBT 2>/dev/null
    ./lrbt restore > /dev/null 2>&1
fi
# lrlink lets go of the audio card before anything else takes it
if [ -n "$LRLINK" ]; then
    kill $LRLINK 2>/dev/null
    for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 $LRLINK 2>/dev/null || break; sleep 0.1; done
fi
[ "$PS" = on ] && ./lrwifi on >/dev/null 2>&1
# Home > Power off (lrmpc's LR_EXIT_POWEROFF, view_home.c): as the MPC app's own Shut down, which ends and runs
# poweroff. systemd stops every service, unmounts every drive (the SD card too) and the PMIC cuts the power. The MPC
# app was stopped cleanly when Live Remote started and stays stopped: nothing of it is lost, and it starts as usual
# at the next power on. LR_POWEROFF replaces the command for a test (e.g. "echo poweroff" or "reboot").
if [ "$RC" = 10 ]; then
    echo "$(date '+%F %T') power off" >> /tmp/lrmpc.out
    sync
    ${LR_POWEROFF:-poweroff} >> /tmp/lrmpc.out 2>&1 && exit 0
    echo "$(date '+%F %T') power off failed: the MPC app comes back" >> /tmp/lrmpc.out
fi
systemctl start acvs
