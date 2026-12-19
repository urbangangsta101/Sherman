# Checks the lifter instruction by instruction against the processor itself: every form of
# instruction the game uses (by mnemonic and operand kinds) runs on random registers, flags and
# memory both ways; registers, flags and the memory it touched must come out the same.
#   python3 insntest.py <RainbowSix.exe> <analysis.pkl> build/insntest.c
#   gcc -m32 -O1 -no-pie -fno-pie -w -Itest -o build/insntest build/insntest.c test/recomp_insntest_main.c src/recomp/rc_ops.c -lm
#   build/insntest <RainbowSix.exe> 200
import sys, pickle, random, collections
import capstone
from capstone import x86 as X
import pe, lift

SKIP_KINDS = ('ret', 'stop', 'jmp', 'jmpi', 'jtab', 'jmpr', 'jcc', 'call', 'calli', 'callr')
SKIP = {'rdtsc', 'cpuid', 'out', 'les', 'lcall', 'retf', 'int3', 'hlt', 'fnsave', 'frstor', 'leave', 'pushfd', 'popfd',
        'cld', 'std', 'wait', 'nop', 'fninit', 'fnclex', 'fldcw', 'fnstcw'}

def form(i):
    k = [i.mnemonic]
    for o in i.operands:
        if o.type == X.X86_OP_REG: k.append('r%d%s' % (o.size, 'st' if i.reg_name(o.reg).startswith('st') else ''))
        elif o.type == X.X86_OP_IMM: k.append('i%d' % o.size)
        else: k.append('m%d%s' % (o.size, 'fs' if o.mem.segment and i.reg_name(o.mem.segment) == 'fs' else ''))
    return ' '.join(k)

def main():
    im = pe.Image(sys.argv[1])
    an = pickle.load(open(sys.argv[2], 'rb'))
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.detail = True
    seen = collections.defaultdict(list)
    for f, F in an['funcs'].items():
        for b in F['blocks']:
            a = b
            for _ in range(40):
                try: i = next(md.disasm(im.bytes_at(a, 16), a, 1))
                except StopIteration: break
                k = lift.kind(i, im)
                if k in SKIP_KINDS: break
                fm = form(i)
                if len(seen[fm]) < 4 and i.mnemonic not in SKIP and 'fs' not in fm:
                    if not any(x[0] == a for x in seen[fm]): seen[fm].append((a, i))
                a += i.size
    tests = []
    for fm, lst in sorted(seen.items()):
        for a, i in lst:
            try:
                _, code = lift.lift_single(im, md, a)
            except lift.Unsupported as e:
                print('UNSUPPORTED', fm, hex(a), e); continue
            tests.append((fm, a, i, code))
    out = open(sys.argv[3], 'w')
    w = out.write
    w('#include "recomp_insntest.h"\n')
    for n, (fm, a, i, code) in enumerate(tests):
        w('static const uint8_t code_%d[] = {%s};\n' % (n, ','.join('0x%02x' % b for b in im.bytes_at(a, i.size))))
        w('static void lifted_%d(RcCpu* c, uint32_t* flags) {\n' % n)
        w('    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi;\n')
        w('    uint32_t cf = *flags & 1, pf = (*flags >> 2) & 1, af = (*flags >> 4) & 1, zf = (*flags >> 6) & 1, sf = (*flags >> 7) & 1, of = (*flags >> 11) & 1;\n')
        w('    uint32_t t0, t1, t2; uint64_t q0; (void)t0; (void)t1; (void)t2; (void)q0;\n')
        w('    ' + code.replace('\n', '\n    ') + '\n')
        w('    SAVE; *flags = cf | (pf << 2) | (af << 4) | (zf << 6) | (sf << 7) | (of << 11);\n}\n')
    w('const RcTest rc_tests[] = {\n')
    for n, (fm, a, i, code) in enumerate(tests):
        um = undefined_mask(i)
        ptr, idx = reg_roles(i)
        w('    {"%s", 0x%x, "%s %s", code_%d, %d, lifted_%d, 0x%x, 0x%x, 0x%x, %d, %d},\n' % (fm, a, i.mnemonic, i.op_str, n, i.size, n, um, ptr, idx, special(i), x87kind(i)))
    w('};\nconst int rc_test_count = %d;\n' % len(tests))
    print('%d forms, %d tests' % (len(seen), len(tests)))

REGBIT = {'eax': 1, 'ecx': 2, 'edx': 4, 'ebx': 8, 'esp': 16, 'ebp': 32, 'esi': 64, 'edi': 128}
def reg_roles(i):
    ptr = 16 | 32        # esp, ebp always point at the scratch memory
    idx = 0
    m = i.mnemonic
    for o in i.operands:
        if o.type == X.X86_OP_MEM:
            if o.mem.base:
                if (o.mem.disp & 0xffffffff) >= 0x400000 and (o.mem.disp & 0xffffffff) < 0x1000000: idx |= REGBIT.get(i.reg_name(o.mem.base), 0)
                else: ptr |= REGBIT.get(i.reg_name(o.mem.base), 0)
            if o.mem.index: idx |= REGBIT.get(i.reg_name(o.mem.index), 0)
    if any(x in m for x in ('movs', 'stos', 'lods', 'scas', 'cmps')): ptr |= 64 | 128; idx |= 2   # esi, edi; ecx a count
    if m == 'xlatb': ptr |= 8
    return ptr, idx
def x87kind(i):
    m = i.mnemonic
    if not m.startswith('f'): return 0
    if m in ('fcom', 'fcomp', 'fcompp', 'ficom', 'ficomp', 'ftst', 'fxam', 'fucom', 'fucomp', 'fucompp'): return 2   # compare: C0 C2 C3 count
    if m == 'fnstsw': return 3
    return 1
def special(i):
    m = i.mnemonic
    if m.startswith('f'):
        need = 0
        for o in i.operands:
            if o.type == X.X86_OP_REG and i.reg_name(o.reg).startswith('st('): need = max(need, int(i.reg_name(o.reg)[3]) + 1)
        return 100 + need
    if m == 'idiv': return 1
    if m == 'div': return 2
    return 0

def undefined_mask(i):
    """flags the processor leaves undefined for this instruction: not compared"""
    m = i.mnemonic
    CF, PF, AF, ZF, SF, OF = 1, 4, 16, 64, 128, 2048
    if m in ('and', 'or', 'xor', 'test'): return AF
    if m in ('shl', 'sal', 'shr', 'sar', 'shld', 'shrd'):
        o = i.operands[-1]
        if o.type == X.X86_OP_IMM and (o.imm & 31) == 1: return AF
        return AF | OF
    if m in ('rol', 'ror', 'rcl', 'rcr'):
        o = i.operands[-1]
        if o.type == X.X86_OP_IMM and (o.imm & 31) == 1: return 0
        return OF
    if m in ('imul', 'mul'): return PF | AF | ZF | SF
    if m in ('div', 'idiv'): return CF | PF | AF | ZF | SF | OF
    return 0

if __name__ == '__main__':
    main()
