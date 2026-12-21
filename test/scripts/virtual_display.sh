#!/bin/sh
# Starts a virtual X display for scripted testing (the click positions in these scripts assume
# 1280x720 and Sherman's default settings). Usage: virtual_display.sh [display number, default 5]
N=${1:-5}
if ! DISPLAY=:$N xdotool getdisplaygeometry >/dev/null 2>&1; then
    rm -f /tmp/.X$N-lock /tmp/.X11-unix/X$N
    (Xvfb :$N -screen 0 1280x720x24 >/dev/null 2>&1 &)
    sleep 2
fi
DISPLAY=:$N xdotool getdisplaygeometry
