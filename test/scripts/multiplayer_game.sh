#!/bin/sh
# A scripted multiplayer game between two installs in the namespaces of multiplayer_netns.sh
# (displays :5 and :6, both from virtual_display.sh): hostA creates a game, hostB joins it by
# address (MANUAL JOIN, port 2346), they take teams BLUE and GOLD and the mission starts.
# Screenshots: /tmp/mp_joined.png (after joining), /tmp/mp_mission.png (in the mission).
# Usage: multiplayer_game.sh <hostA install> <hostB install>
set -u
A=$1; B=$2; HERE=$(cd "$(dirname "$0")" && pwd)
pkill -9 -x Sherman; sleep 1
(sh "$HERE/multiplayer_netns.sh" run hostA :5 "$A" &); (sh "$HERE/multiplayer_netns.sh" run hostB :6 "$B" &)
for i in $(seq 1 60); do sleep 2
    a=$(grep -c "title screen" "$A/ShermanCore.log" 2>/dev/null); b=$(grep -c "title screen" "$B/ShermanCore.log" 2>/dev/null)
    [ "${a:-0}" -ge 1 ] && [ "${b:-0}" -ge 1 ] && break
    DISPLAY=:5 xdotool mousemove 640 360 click 1; DISPLAY=:6 xdotool mousemove 640 360 click 1
done
sleep 3
for d in :5 :6; do DISPLAY=$d xdotool mousemove 450 384 click 1; done; sleep 5     # MULTIPLAYER
DISPLAY=:5 xdotool mousemove 296 190 click 1; sleep 4                              # host: CREATE GAME
DISPLAY=:6 xdotool mousemove 296 236 click 1; sleep 3                              # join: MANUAL JOIN
DISPLAY=:6 xdotool mousemove 600 362 click 1; sleep 0.5; DISPLAY=:6 xdotool type --delay 80 10.9.0.1
DISPLAY=:6 xdotool mousemove 600 401 click 1; sleep 0.5; DISPLAY=:6 xdotool type --delay 80 2346; sleep 0.5
DISPLAY=:6 xdotool mousemove 640 443 click 1; sleep 10
for d in 5 6; do DISPLAY=:$d xwd -root -silent | convert xwd:- -resize 50% /tmp/mp_$d.png; done
convert /tmp/mp_5.png /tmp/mp_6.png +append /tmp/mp_joined.png
DISPLAY=:5 xdotool mousemove 902 486 click 1; sleep 1                              # BLUE
DISPLAY=:6 xdotool mousemove 1022 486 click 1; sleep 3                             # GOLD
DISPLAY=:5 xdotool mousemove 962 575 click 1                                       # START MISSION
for i in $(seq 1 90); do sleep 3
    a=$(grep -c "mission loaded" "$A/ShermanCore.log" 2>/dev/null); b=$(grep -c "mission loaded" "$B/ShermanCore.log" 2>/dev/null)
    [ "${a:-0}" -ge 1 ] && [ "${b:-0}" -ge 1 ] && break
done
sleep 15
for d in 5 6; do DISPLAY=:$d xwd -root -silent | convert xwd:- -resize 50% /tmp/mp_$d.png; done
convert /tmp/mp_5.png /tmp/mp_6.png +append /tmp/mp_mission.png
grep -h "network:" "$A/ShermanCore.log" "$B/ShermanCore.log" | head -20
