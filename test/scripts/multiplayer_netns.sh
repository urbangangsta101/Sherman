#!/bin/sh
# Two "computers" on one Linux machine for multiplayer tests: network namespaces hostA
# (10.9.0.1) and hostB (10.9.0.2) joined by a virtual Ethernet link, with a broadcast address
# so the game's LAN game list works. Needs root.
# Usage: multiplayer_netns.sh up | down
#        multiplayer_netns.sh run <hostA|hostB> <display> <install folder>   (runs Sherman there;
#        RECORD=<file> records hostB's sound to a file through SDL's disk output)
case $1 in
up)
    ip netns add hostA; ip netns add hostB
    ip link add vA type veth peer name vB
    ip link set vA netns hostA; ip link set vB netns hostB
    ip -n hostA addr add 10.9.0.1/24 brd 10.9.0.255 dev vA
    ip -n hostB addr add 10.9.0.2/24 brd 10.9.0.255 dev vB
    for n in hostA hostB; do ip -n $n link set lo up; done
    ip -n hostA link set vA up; ip -n hostB link set vB up
    ip -n hostA route add default dev vA; ip -n hostB route add default dev vB ;;
down)
    ip netns del hostA; ip netns del hostB ;;
run)
    cd "$4" || exit 1; rm -f ShermanCore.log
    if [ "$2" = hostB ] && [ -n "${RECORD:-}" ]; then AUDIO="SDL_AUDIO_DRIVER=disk SDL_AUDIO_DISK_OUTPUT_FILE=$RECORD"; else AUDIO="SDL_AUDIO_DRIVER=dummy"; fi
    exec ip netns exec "$2" env DISPLAY="$3" XDG_RUNTIME_DIR=/tmp $AUDIO timeout 1800 ./Sherman > /tmp/sherman_$2.txt 2>&1 ;;
*) echo "usage: $0 up | down | run <hostA|hostB> <display> <install folder>"; exit 1 ;;
esac
