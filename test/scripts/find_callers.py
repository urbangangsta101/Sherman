#!/usr/bin/env python3
# Reverse-engineering help: the direct calls (E8) to a function in the game's executable, and a
# disassembly. Needs pefile and capstone (pip install pefile capstone).
# Usage: find_callers.py <RainbowSix.exe> callers <hex address> [...]
#        find_callers.py <RainbowSix.exe> dis <hex address> <hex length>
import struct, sys
import capstone, pefile

p = pefile.PE(sys.argv[1])
base = p.OPTIONAL_HEADER.ImageBase
text = [s for s in p.sections if s.Name.startswith(b'.text')][0]
data, va = text.get_data(), base + text.VirtualAddress
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

def callers(t):
    return [va + i for i in range(len(data) - 5)
            if data[i] == 0xE8 and va + i + 5 + struct.unpack('<i', data[i + 1:i + 5])[0] == t]

if sys.argv[2] == 'callers':
    for a in sys.argv[3:]:
        print(a, [hex(c) for c in callers(int(a, 16))])
else:
    a, n = int(sys.argv[3], 16), int(sys.argv[4], 16)
    for ins in md.disasm(data[a - va:a - va + n], a):
        print(hex(ins.address), ins.mnemonic, ins.op_str)
