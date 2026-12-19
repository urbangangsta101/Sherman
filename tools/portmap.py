#!/usr/bin/env python3
"""Find the Eagle Watch (RainbowSixMP.exe) addresses of the Rainbow Six 1.04 addresses Sherman uses.

Code: the instructions around an address are matched with every absolute address (into the
image) and every relative branch target masked out, so the same code at a new place matches.
Data (globals, vtables): read from an instruction that uses it, at the mapped place of that
instruction.  usage: portmap.py RainbowSix.exe RainbowSixMP.exe addr[:code|data] ...
"""
import re, struct, sys
import capstone
from capstone import x86

def load(path):
    e = open(path, 'rb').read()
    pe = struct.unpack_from('<I', e, 0x3c)[0]
    n = struct.unpack_from('<H', e, pe + 6)[0]
    oh = pe + 24
    so = oh + struct.unpack_from('<H', e, pe + 20)[0]
    base = struct.unpack_from('<I', e, oh + 28)[0]
    size = struct.unpack_from('<I', e, oh + 56)[0]
    img = bytearray(size)
    text = None
    for i in range(n):
        nm, vs, va, rs, ro = struct.unpack_from('<8sIIII', e, so + 40 * i)
        img[va:va + rs] = e[ro:ro + rs]
        if text is None: text = (base + va, base + va + max(vs, rs))
    return bytes(img), base, size, text

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = True

def pattern(img, base, lo, hi, addr, count):
    """regex bytes for `count` instructions from addr, absolute/relative addresses masked"""
    code = img[addr - base: addr - base + count * 16]
    out = b''; n = 0; insns = []
    for ins in md.disasm(code, addr):
        b = bytearray(ins.bytes)
        mask = [False] * len(b)
        # relative branches
        if ins.group(capstone.CS_GRP_JUMP) or ins.group(capstone.CS_GRP_CALL):
            for op in ins.operands:
                if op.type == x86.X86_OP_IMM and len(b) >= 5 and (b[0] in (0xE8, 0xE9) or (b[0] == 0x0F and 0x80 <= b[1] <= 0x8F)):
                    for k in range(len(b) - 4, len(b)): mask[k] = True
        # absolute addresses in the image (immediates, displacements)
        for k in range(len(b) - 3):
            v = struct.unpack_from('<I', b, k)[0]
            if lo <= v < hi + 0x10000:
                for j in range(k, k + 4): mask[j] = True
        for k in range(len(b)):
            out += b'.' if mask[k] else re.escape(bytes([b[k]]))
        insns.append(ins)
        n += 1
        if n >= count: break
    return out, insns

def find_code(r6, mp, addr, before=0):
    img, base, size, text = r6
    mimg, mbase, msize, mtext = mp
    lo, hi = base, base + size
    # start a few instructions before (for addresses inside a function: return addresses, calls)
    start = addr
    if before:
        # walk back by disassembling from a nearby earlier point that decodes onto addr
        for back in range(1, 64):
            cand = addr - back
            seq = list(md.disasm(img[cand - base: addr - base + 16], cand))
            addrs = [i.address for i in seq]
            if addr in addrs and addrs.index(addr) >= before:
                start = addrs[addrs.index(addr) - before]; break
    for count in (24, 16, 32, 48, 12, 8):
        pat, insns = pattern(img, base, lo, hi, start, count)
        hits = [m.start() for m in re.finditer(pat, mimg[mtext[0] - mbase: mtext[1] - mbase], re.S)]
        if len(hits) == 1:
            return mtext[0] + hits[0] + (addr - start)
    return None

def data_refs(r6, addr):
    """R6 code addresses of instructions that use `addr`"""
    img, base, size, text = r6
    needle = struct.pack('<I', addr)
    t0 = text[0] - base
    refs = []
    for m in re.finditer(re.escape(needle), img[t0: text[1] - base]):
        refs.append((text[0] + m.start()))
    return refs

def find_data(r6, mp, addr):
    img, base, size, text = r6
    mimg, mbase, msize, mtext = mp
    votes = {}
    for ref in data_refs(r6, addr)[:40]:
        # the instruction containing ref: try starts up to 10 bytes back
        for back in range(1, 11):
            ia = ref - back
            ins = next(md.disasm(img[ia - base: ia - base + 16], ia), None)
            if ins and ins.address + ins.size > ref and ins.address + ins.size >= ref + 4:
                off = ref - ia
                m = find_code(r6, mp, ia, before=4)
                if m is not None:
                    v = struct.unpack_from('<I', mimg, m - mbase + off)[0]
                    votes[v] = votes.get(v, 0) + 1
                break
    if not votes: return None, votes
    best = max(votes, key=votes.get)
    return best, votes

if __name__ == '__main__':
    r6 = load(sys.argv[1]); mp = load(sys.argv[2])
    for a in sys.argv[3:]:
        kind = 'code'
        if ':' in a: a, kind = a.split(':')
        v = int(a, 16)
        if kind == 'code':
            m = find_code(r6, mp, v) or find_code(r6, mp, v, before=6)
            print(f'{v:#x} code -> {m:#x}' if m else f'{v:#x} code -> NOT FOUND')
        else:
            m, votes = find_data(r6, mp, v)
            print(f'{v:#x} data -> {m:#x}  votes {dict(sorted(votes.items(), key=lambda x: -x[1])[:3])}' if m is not None else f'{v:#x} data -> NOT FOUND')
