#!/usr/bin/env python3
# Puts a newly built Sherman program into an existing install, keeping the game's code and data
# that the setup appended to the installed one. The setup writes Sherman.exe (and Sherman on
# Linux) as Sherman's program followed by "overlays": blocks each ending in a 4-byte length and
# the tag SHGAMEOV (Rainbow Six) or SHGAMEMP (Eagle Watch). Swapping only the program part lets a
# build be tested on an install without running the setup again.
#
# Only valid while the recompiler and the list of hooked functions (src/recomp/rc_game.h,
# tools/recomp/gameaddrs.py) are unchanged: those are fixed when the setup recompiles, so after
# changing them make a fresh install with the new setup instead.
#
# Usage: swap_program.py <installed Sherman.exe or Sherman> <new program> [<output>]
#   e.g. swap_program.py ~/inst/Sherman build/linux/Sherman      (Linux)
#        swap_program.py ~/inst/Sherman.exe build/Sherman.exe    (Windows)
import struct, sys

installed, program = sys.argv[1], sys.argv[2]
out = sys.argv[3] if len(sys.argv) > 3 else installed
d = open(installed, 'rb').read()
end, parts = len(d), []
while end > 12 and d[end - 8:end] in (b'SHGAMEOV', b'SHGAMEMP'):
    n = struct.unpack('<I', d[end - 12:end - 8])[0]
    parts.append(d[end - 12 - n:end])
    end -= 12 + n
if not parts:
    sys.exit('no game overlays found in ' + installed)
data = open(program, 'rb').read() + b''.join(reversed(parts))
open(out, 'wb').write(data)
print('%s: program %d bytes + %d overlay(s), %d bytes' % (out, len(data) - sum(map(len, parts)), len(parts), sum(map(len, parts))))
