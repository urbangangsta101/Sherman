#!/usr/bin/env python3
# Where a game function's recompiled version is in a running Sherman (Linux), for gdb: e.g.
# "break *<host address>" then "ignore 1 100000000" and "info breakpoints" counts its calls.
# It searches Sherman's memory for the recompiled library's table entries (game address followed
# by the address of its code). Run as the same user as Sherman (or root).
# Usage: find_recompiled.py <pid> <hex game address> [...]
import re, struct, sys

pid = int(sys.argv[1]); targets = [int(x, 16) for x in sys.argv[2:]]
regs = []
for l in open('/proc/%d/maps' % pid):
    m = l.split(); a, b = [int(x, 16) for x in m[0].split('-')]
    regs.append((a, b, m[1], m[5] if len(m) > 5 else ''))
ex = [(a, b) for a, b, p, n in regs if 'x' in p]
mem = open('/proc/%d/mem' % pid, 'rb')
for a, b, p, n in regs:
    if 'r' not in p or b - a > 300_000_000 or n.startswith('/usr') or n.startswith('['): continue
    try:
        mem.seek(a); d = mem.read(b - a)
    except Exception:
        continue
    for t in targets:
        for m in re.finditer(re.escape(struct.pack('<I', t)), d):
            o = m.start()
            if o % 4 or o + 8 > len(d): continue
            q = struct.unpack_from('<I', d, o + 4)[0]
            if any(x <= q < y for x, y in ex) and not (0x400000 <= q < 0x900000):
                print(hex(t), '->', hex(q))
