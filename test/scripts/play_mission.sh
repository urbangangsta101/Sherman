#!/bin/sh
# Plays the regression mission by script: Steel Wind (mission 1) from a saved campaign, through
# the briefing pages, the default plan and the kit screen, into the mission, which then plays
# itself for about 50 s (the teams follow the default plan) while screenshots are taken. The
# game writes its save files as it goes; regression.sh compares them.
#
# Usage: play_mission.sh <install folder> <linux|windows|eaglewatch> [display, default :5]
#   linux       ./Sherman            (the install must hold one saved campaign, at mission 1,
#                                     first in the campaign list: make it once by hand)
#   windows     wine Sherman.exe     (WINEPREFIX as set in the environment; same campaign)
#   eaglewatch  ./Sherman -missionpack  (makes a new campaign named "ewtest" each run)
# Needs xdotool, ImageMagick (screenshots) and a virtual display (virtual_display.sh).
# Prints "LOAD TIME n s": from starting the mission to its 3D view.
set -u
DIR=$1; KIND=$2; export DISPLAY=${3:-:5} XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp}
cd "$DIR" || exit 1
rm -f ShermanCore.log
case $KIND in
    windows) pkill -9 -x Sherman.exe; wineserver -k 2>/dev/null; sleep 2
             (timeout 1500 wine Sherman.exe > /tmp/play_mission.txt 2>&1 &) ;;
    eaglewatch) pkill -9 -x Sherman; sleep 1
             (timeout 1500 ./Sherman -missionpack > /tmp/play_mission.txt 2>&1 &) ;;
    *)       pkill -9 -x Sherman; sleep 1
             (timeout 1500 ./Sherman > /tmp/play_mission.txt 2>&1 &) ;;
esac
# the title screen (clicks skip the films)
for i in $(seq 1 60); do sleep 2; n=$(grep -c "stats:" ShermanCore.log 2>/dev/null); [ "${n:-0}" -ge 2 ] && break; xdotool mousemove 640 360 click 1; done
sleep 4
xdotool mousemove 460 328 click 1; sleep 5                 # SINGLE PLAYER
if [ "$KIND" = eaglewatch ]; then
    xdotool mousemove 295 141 click 1; sleep 6             # NEW CAMPAIGN
    xdotool mousemove 560 176 click 1; sleep 1; xdotool type --delay 120 ewtest; sleep 1
    xdotool mousemove 496 380 click 1; sleep 20            # OK
else
    xdotool mousemove 295 141 click 1; sleep 30            # RESUME CAMPAIGN
fi
xdotool mousemove 629 47 click 1; sleep 6                  # briefing: next page
xdotool mousemove 629 47 click 1; sleep 6
xdotool mousemove 919 433 click 1; sleep 1                 # load the default plan: yes
xdotool mousemove 1017 647 click 1; sleep 4
xdotool mousemove 933 213 click 1; sleep 5
for i in 1 2 3 4 5 6; do xdotool mousemove 629 47 click 1; sleep 6; done
date +%s.%N > /tmp/play_mission.click; xdotool mousemove 823 433 click 1   # start the mission
for i in $(seq 1 60); do sleep 2; grep -q "widescreen 3D view" ShermanCore.log && break; done
sleep 8
xdotool mousemove 795 458 click 1; sleep 2                 # the start prompt's OK
for i in 1 2 3 4 5 6; do sleep 8; xwd -root -silent | convert xwd:- -resize 50% /tmp/play_mission_$i.png; done
convert /tmp/play_mission_[1-6].png -append /tmp/play_mission.png
python3 - <<'PY'
import re
t0 = float(open('/tmp/play_mission.click').read())
for l in open('ShermanCore.log', errors='replace'):
    m = re.search(r'3D view shown again \(unix time ([0-9.]+)\)', l)
    if m and float(m.group(1)) > t0:
        print('LOAD TIME %.1f s' % (float(m.group(1)) - t0)); break
PY
case $KIND in windows) pkill -9 -x Sherman.exe; wineserver -k 2>/dev/null ;; *) pkill -9 -x Sherman ;; esac
