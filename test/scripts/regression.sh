#!/bin/sh
# The byte-for-byte check: plays the regression mission with a new build, starting from a saved
# copy of an install, and compares every file the game wrote with those a known-good build wrote
# from the same start.
#
# Making a reference (once, with a known-good build), for each of linux, windows and eaglewatch:
#   1. Install with the setup (Eagle Watch: with Eagle Watch). For Rainbow Six, make one campaign
#      by hand and leave it at Steel Wind (play_mission.sh resumes it).
#   2. Copy that install untouched: this is the START folder.
#   3. Copy START to an EXPECTED folder and run play_mission.sh on it with the known-good build.
#      (For Rainbow Six, START and EXPECTED can be one folder: resuming the same campaign rewrites
#      the same files. Eagle Watch makes a new campaign each run, so it needs both.)
# Checking a build:
#   regression.sh <start> <expected> <scratch folder> <kind> <new program> [<new recompiled library>]
#   It copies START to the scratch folder, puts the new program in it (swap_program.py), plays the
#   mission and compares data (and mpack) with EXPECTED. Give the new library
#   (Sherman-recomp-*.so from a fresh install made with the new setup) when the recompiler or the
#   hooks changed, or when START has none; otherwise START's own is kept.
#   Result: IDENTICAL, DIFFERENT, or FAILED (no valid run) when the mission did not really run.
set -u
START=$1; EXP=$2; WORK=$3; KIND=$4; PROG=$5; LIB=${6:-}
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$WORK" && cp -a "$START" "$WORK" || exit 1
if [ "$KIND" = windows ]; then EXE="$WORK/Sherman.exe"; else EXE="$WORK/Sherman"; fi
python3 "$HERE/swap_program.py" "$EXE" "$PROG" || exit 1
chmod +x "$EXE"
[ -n "$LIB" ] && cp "$LIB" "$WORK/"
touch "$WORK/.regression-start"; sleep 1
sh "$HERE/play_mission.sh" "$WORK" "$KIND" > "$WORK/.regression-play.txt" 2>&1
cat "$WORK/.regression-play.txt"
# The comparison counts only if the mission really ran: its load time was logged, nothing fatal
# happened and the game wrote its files (an untouched copy would otherwise compare as identical).
RAN=1
grep -q "^LOAD TIME" "$WORK/.regression-play.txt" || { echo "the mission did not load"; RAN=0; }
grep -a "first call\|first jump\|EXCEPTION\|FATAL" "$WORK/ShermanCore.log" | head -5 | grep . && RAN=0
W=$(find "$WORK/data" "$WORK/mpack" -type f -newer "$WORK/.regression-start" 2>/dev/null | wc -l)
[ "$W" -gt 0 ] || { echo "the game wrote no files"; RAN=0; }
[ $RAN = 1 ] || { echo "FAILED (no valid run)"; exit 1; }
echo "$W files written by the game"
OK=1
diff -rq "$EXP/data" "$WORK/data" || OK=0
[ -d "$EXP/mpack" ] && { diff -rq "$EXP/mpack" "$WORK/mpack" || OK=0; }
[ $OK = 1 ] && echo IDENTICAL || echo DIFFERENT
