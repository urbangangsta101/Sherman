# Stage 3, step 2: the game's x86 code as C.
#
# Each function becomes   void RCF_<address>(RcCpu* c)   working on the guest's registers (kept in
# locals inside the function, written back to *c around calls and on return), the guest's own
# stack and memory (the same addresses: the game's image stays where it is), x87 in c->st.
# Flags are computed only where something reads them (liveness over the function's code).
#
# The output is a set of C files and a table of the functions; runtime: src/recomp/rc.h.
import capstone
from capstone import x86 as X

R32 = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']
CF, PF, AF, ZF, SF, OF = 1, 2, 4, 8, 16, 32
ALLF = 63
FNAME = {CF: 'cf', PF: 'pf', AF: 'af', ZF: 'zf', SF: 'sf', OF: 'of'}

# condition codes: flags read, C expression
COND = {
    'o': (OF, 'of'), 'no': (OF, '!of'),
    'b': (CF, 'cf'), 'ae': (CF, '!cf'), 'c': (CF, 'cf'), 'nc': (CF, '!cf'), 'nae': (CF, 'cf'), 'nb': (CF, '!cf'),
    'e': (ZF, 'zf'), 'ne': (ZF, '!zf'), 'z': (ZF, 'zf'), 'nz': (ZF, '!zf'),
    'be': (CF | ZF, '(cf|zf)'), 'a': (CF | ZF, '!(cf|zf)'), 'na': (CF | ZF, '(cf|zf)'), 'nbe': (CF | ZF, '!(cf|zf)'),
    's': (SF, 'sf'), 'ns': (SF, '!sf'),
    'p': (PF, 'pf'), 'np': (PF, '!pf'), 'pe': (PF, 'pf'), 'po': (PF, '!pf'),
    'l': (SF | OF, '(sf!=of)'), 'ge': (SF | OF, '(sf==of)'), 'nge': (SF | OF, '(sf!=of)'), 'nl': (SF | OF, '(sf==of)'),
    'le': (ZF | SF | OF, '(zf||sf!=of)'), 'g': (ZF | SF | OF, '(!zf&&sf==of)'), 'ng': (ZF | SF | OF, '(zf||sf!=of)'), 'nle': (ZF | SF | OF, '(!zf&&sf==of)'),
}

class Unsupported(Exception):
    pass

MASK = {1: '0xffu', 2: '0xffffu', 4: '0xffffffffu'}
SIGN = {1: 7, 2: 15, 4: 31}
UT = {1: 'uint8_t', 2: 'uint16_t', 4: 'uint32_t'}
ST = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t'}

def flags_use_def(i):
    """(flags read, flags written, flags written only perhaps) for one capstone instruction"""
    m = i.mnemonic
    if m.startswith('rep') and ' ' in m: m = m.split(' ', 1)[1]
    if m.startswith('j') and m[1:] in COND and m != 'jmp': return COND[m[1:]][0], 0, 0
    if m.startswith('set') and m[3:] in COND: return COND[m[3:]][0], 0, 0
    if m in ('add', 'sub', 'cmp', 'neg', 'xadd'): return 0, ALLF, 0
    if m in ('adc', 'sbb'): return CF, ALLF, 0
    if m in ('inc', 'dec'): return 0, ALLF & ~CF, 0
    if m in ('and', 'or', 'xor', 'test'): return 0, ALLF, 0
    if m in ('shl', 'sal', 'shr', 'sar', 'shld', 'shrd'):
        o = i.operands[-1]
        if o.type == X.X86_OP_IMM and (o.imm & 31): return 0, ALLF, 0
        if o.type == X.X86_OP_IMM: return 0, 0, 0
        return ALLF, 0, ALLF          # by cl: unchanged when cl is 0
    if m in ('rol', 'ror'):
        o = i.operands[-1]
        if o.type == X.X86_OP_IMM and (o.imm & 31): return 0, CF | OF, 0
        return CF | OF, 0, CF | OF
    if m in ('rcl', 'rcr'): return CF | OF, CF | OF, 0
    if m in ('imul', 'mul'): return 0, ALLF, 0
    if m in ('div', 'idiv'): return 0, ALLF, 0
    if m in ('lahf', 'pushfd', 'pushf'): return ALLF, 0, 0
    if m in ('sahf',): return 0, CF | PF | AF | ZF | SF, 0
    if m in ('popfd', 'popf'): return 0, ALLF, 0
    if m in ('scasb', 'scasw', 'scasd', 'cmpsb', 'cmpsw', 'cmpsd'): return 0, ALLF, ALLF
    if m in ('bt', 'bts', 'btr', 'btc'): return 0, CF, 0
    if m in ('call',): return 0, ALLF, 0          # the callee leaves the flags undefined
    if m in ('cmc',): return CF, CF, 0
    if m in ('clc', 'stc'): return 0, CF, 0
    if m.startswith('cmov'): return COND[m[4:]][0], 0, 0
    if m == 'loop' or m == 'jecxz': return 0, 0, 0
    if m in ('loope', 'loopne', 'loopz', 'loopnz'): return ZF, 0, 0
    return 0, 0, 0


class FuncLifter:
    def __init__(self, im, md, entry, info, funcs, tables, natives, hooks):
        self.im = im; self.md = md; self.entry = entry; self.F = info
        self.funcs = funcs; self.tables = tables; self.natives = natives; self.hooks = hooks
        self.out = []
        self.labels = set()
        self.needs_tmp = False
        self.redirect = set()
        self.callable = funcs           # functions called directly (the others through rc_call)

    # ---------------------------------------------------------------- decoding
    def decode(self, a):
        code = self.im.bytes_at(a, 16)
        return next(self.md.disasm(code, a, 1))

    def collect(self):
        """every instruction of the function: linear runs from each block start"""
        insns = {}
        for b in self.F['blocks']:
            a = b
            while a not in insns:
                i = self.decode(a); insns[a] = i
                k = kind(i, self.im)
                if k in ('ret', 'stop', 'jmp', 'jmpi', 'jtab', 'jmpr'): break
                if k == 'calli' and self.im.imports.get(mem_abs(i)) in NORETURN: break
                a += i.size
                if a != b and a in self.funcs and a != self.entry: break     # falls into another function
        self.insns = insns
        self.order = sorted(insns)
        self.blockstarts = set(self.F['blocks'])

    # ---------------------------------------------------------------- flags liveness
    def successors(self, a):
        i = self.insns[a]; k = kind(i, self.im); n = a + i.size
        if k in ('ret', 'stop', 'jmpi', 'jmpr'): return []
        if k == 'jmp':
            t = i.operands[0].imm & 0xffffffff
            return [t] if (t in self.insns and not (t in self.funcs and t != self.entry)) else []
        if k == 'jtab': return [t for t in self.jtab_targets(i) if t in self.insns]
        if k == 'jcc':
            t = i.operands[0].imm & 0xffffffff
            return [x for x in (t, n) if x in self.insns]
        if k == 'calli' and self.im.imports.get(mem_abs(i)) in NORETURN: return []
        return [n] if n in self.insns and not (n in self.funcs and n != self.entry) else []

    def liveness(self):
        use = {}; dfn = {}
        for a, i in self.insns.items():
            u, d, maybe = flags_use_def(i)
            use[a] = u | maybe; dfn[a] = d & ~maybe
        live_in = {a: 0 for a in self.insns}
        succ = {a: self.successors(a) for a in self.insns}
        changed = True
        order = list(reversed(self.order))
        while changed:
            changed = False
            for a in order:
                out = 0
                for s in succ[a]: out |= live_in[s]
                li = use[a] | (out & ~dfn[a])
                if li != live_in[a]: live_in[a] = li; changed = True
        self.live_out = {}
        for a in self.insns:
            out = 0
            for s in succ[a]: out |= live_in[s]
            self.live_out[a] = out

    # ---------------------------------------------------------------- operands
    def ea(self, i, o):
        m = o.mem
        parts = []
        if m.base: parts.append(i.reg_name(m.base))
        if m.index:
            r = i.reg_name(m.index)
            parts.append(r if m.scale == 1 else '%s*%du' % (r, m.scale))
        d = m.disp & 0xffffffff
        if d or not parts: parts.append('0x%xu' % d)
        e = '(uint32_t)(' + ' + '.join(parts) + ')'
        if m.segment and i.reg_name(m.segment) == 'fs':
            e = 'rc_fsbase(c) + ' + e
        elif m.segment and i.reg_name(m.segment) not in ('ds', 'es', 'ss'):
            raise Unsupported('segment ' + i.reg_name(m.segment))
        return e

    def rd(self, i, o, size=None):
        size = size or o.size
        if o.type == X.X86_OP_REG: return reg_read(i.reg_name(o.reg))
        if o.type == X.X86_OP_IMM: return '0x%xu' % (o.imm & ((1 << (8 * size)) - 1))
        if o.type == X.X86_OP_MEM: return 'R%d(%s)' % (8 * size, self.ea(i, o))
        raise Unsupported('operand')

    def wr(self, i, o, v, size=None):
        size = size or o.size
        if o.type == X.X86_OP_REG: return reg_write(i.reg_name(o.reg), v)
        if o.type == X.X86_OP_MEM: return 'W%d(%s, %s);' % (8 * size, self.ea(i, o), v)
        raise Unsupported('write operand')

    # ---------------------------------------------------------------- flags code
    def fl(self, a, want, **f):
        """assignments for the flags in want that are live after a; f: name -> C expression"""
        live = self.live_out[a] & want
        s = []
        for bit in (CF, PF, AF, ZF, SF, OF):
            if live & bit:
                s.append('%s = %s;' % (FNAME[bit], f[FNAME[bit]]))
        return ' '.join(s)

    def arith_flags(self, a, op, size, x, y, r, cin=None):
        """flags of x op y = r (all of size; as uint32 C expressions already masked)"""
        sb = SIGN[size]
        if op == 'add':
            cf = '(%s < %s)' % (r, x) if cin is None else '((%s < %s) || (%s && %s == %s))' % (r, x, cin, r, x)
            of = '((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)' % (x, r, y, r, sb)
        else:   # sub
            cf = '(%s < %s)' % (x, y) if cin is None else '((%s < %s) || (%s && %s == %s))' % (x, y, cin, x, y)
            of = '((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)' % (x, y, x, r, sb)
        return self.fl(a, ALLF, cf=cf, of=of, zf='(%s == 0)' % r, sf='((%s >> %d) & 1)' % (r, sb),
                       pf='rc_parity(%s)' % r, af='(((%s ^ %s ^ %s) >> 4) & 1)' % (x, y, r))

    def logic_flags(self, a, size, r):
        return self.fl(a, ALLF, cf='0', of='0', af='0', zf='(%s == 0)' % r,
                       sf='((%s >> %d) & 1)' % (r, SIGN[size]), pf='rc_parity(%s)' % r)

    # ---------------------------------------------------------------- the function
    def emit(self, s): self.out.append(s)

    def jtab_targets(self, i):
        t = mem_abs_any(i)
        T = self.tables.get(t)
        if T: return [self.im.u32(t + 4 * k) for k in range(T['count'])]
        return []

    def lift(self):
        self.collect()
        self.liveness()
        # labels: jump targets
        for idx, a in enumerate(self.order):
            i = self.insns[a]
            for s in self.successors(a):
                if s != a + i.size: self.labels.add(s)
            n = a + i.size
            nxt = self.order[idx + 1] if idx + 1 < len(self.order) else None
            if n in self.insns and nxt != n: self.labels.add(n)
            if kind(i, self.im) == 'jtab':
                for t in self.jtab_targets(i):
                    if t in self.insns: self.labels.add(t)
        name = 'RCF_%x' % self.entry
        body = []
        self.out = body
        if self.order[0] != self.entry:        # code before the entry (shared tails): start at the entry
            self.labels.add(self.entry)
            body.append('goto L_%x;' % self.entry)
        for a in self.order:
            i = self.insns[a]
            if a in self.labels: body.append('L_%x:;' % a)
            try:
                self.one(a, i)
            except Unsupported as e:
                body.append('rc_unsupported(c, 0x%xu, "%s %s: %s"); return;' % (a, i.mnemonic, i.op_str.replace('"', ''), e))
            # falls through into an instruction that is not next in our order, or out of the function
            n = a + i.size
            k = kind(i, self.im)
            if k not in ('ret', 'stop', 'jmp', 'jmpi', 'jtab', 'jmpr') and not (k == 'calli' and self.im.imports.get(mem_abs(i)) in NORETURN):
                idx = self.order.index(a)
                nxt = self.order[idx + 1] if idx + 1 < len(self.order) else None
                if nxt != n or (n in self.funcs and n != self.entry):
                    if n in self.insns and not (n in self.funcs and n != self.entry): body.append('goto L_%x;' % n)
                    else: body.append('SAVE; %s return;' % self.tail(n))
        head = ['static void %s(RcCpu* c) {' % name,
                '    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi;',
                '    uint32_t cf = 0, pf = 0, af = 0, zf = 0, sf = 0, of = 0; uint32_t t0, t1, t2; uint64_t q0; (void)t0; (void)t1; (void)t2; (void)q0;',
                '    (void)cf; (void)pf; (void)af; (void)zf; (void)sf; (void)of;']
        # labels added late (fall-through gotos) need to be present
        final = []
        for line in body:
            final.append('    ' + line)
        txt = '\n'.join(head + final) + '\n}\n'
        # labels referenced but never placed (should not happen)
        return txt

    def tail(self, t):
        """a call of t, or a jump to a function's start: SAVE done"""
        if t in self.callable: return 'RCF_%x(c);' % t
        if t in self.funcs: return 'rc_call(c, 0x%xu);' % t
        return 'rc_jump(c, 0x%xu);' % t

    # ---------------------------------------------------------------- instructions
    def one(self, a, i):
        m = i.mnemonic; ops = i.operands; e = self.emit; n = a + i.size
        prefix_rep = i.prefix[0] in (0xf3, 0xf2)
        if m.startswith('rep') and ' ' in m: m = m.split(' ', 1)[1]
        size = ops[0].size if ops else 4

        if a in self.hooks:
            e(self.hooks[a]); return
        if m == 'nop' or m == 'wait' or m == 'fwait': return
        if m == 'mov':
            e(self.wr(i, ops[0], self.rd(i, ops[1], size))); return
        if m in ('movzx', 'movsx'):
            s = self.rd(i, ops[1])
            v = s if m == 'movzx' else '(uint32_t)(int32_t)(%s)(%s)' % (ST[ops[1].size], s)
            if ops[0].size == 2: v = '((%s) & 0xffffu)' % v
            e(self.wr(i, ops[0], v)); return
        if m == 'lea':
            e(self.wr(i, ops[0], self.ea(i, ops[1]) if ops[0].size == 4 else '((%s) & 0xffffu)' % self.ea(i, ops[1]))); return
        if m == 'push':
            v = self.rd(i, ops[0], 4) if ops[0].type != X.X86_OP_IMM else '0x%xu' % (ops[0].imm & 0xffffffff)
            if ops[0].size == 2 and ops[0].type != X.X86_OP_IMM:
                e('t0 = %s; esp -= 2; W16(esp, t0);' % self.rd(i, ops[0])); return
            e('t0 = %s; esp -= 4; W32(esp, t0);' % v); return
        if m == 'pop':
            if ops[0].type == X.X86_OP_REG and i.reg_name(ops[0].reg) == 'esp': e('esp = R32(esp);'); return
            if ops[0].type == X.X86_OP_MEM:   # pop [mem]: esp is incremented before the address is formed
                e('t1 = R32(esp); esp += 4; %s' % self.wr(i, ops[0], 't1')); return
            e('t0 = R32(esp); esp += 4; %s' % self.wr(i, ops[0], 't0')); return
        if m == 'xchg':
            e('t0 = %s; t1 = %s; %s %s' % (self.rd(i, ops[0]), self.rd(i, ops[1]), self.wr(i, ops[0], 't1'), self.wr(i, ops[1], 't0'))); return
        if m == 'leave':
            e('esp = ebp; ebp = R32(esp); esp += 4;'); return
        if m in ('add', 'sub', 'cmp', 'adc', 'sbb'):
            msk = MASK[size]
            x = 't0'; y = 't1'
            src = self.rd(i, ops[1], size)
            if ops[1].type == X.X86_OP_IMM:
                src = '0x%xu' % (ops[1].imm & ((1 << (8 * size)) - 1))
            s = 't0 = %s; t1 = %s;' % (self.rd(i, ops[0]), src)
            if m in ('add', 'adc'):
                cin = 'cf' if m == 'adc' else None
                s += ' t2 = (t0 + t1%s) & %s;' % (' + cf' if cin else '', msk)
                fl = self.arith_flags(a, 'add', size, x, y, 't2', 't3c' if cin else None)
                if cin: s = s + ' { uint32_t t3c = cf; ' + fl + ' }'
                else: s += ' ' + fl
            else:
                cin = 'cf' if m == 'sbb' else None
                s += ' t2 = (t0 - t1%s) & %s;' % (' - cf' if cin else '', msk)
                fl = self.arith_flags(a, 'sub', size, x, y, 't2', 't3c' if cin else None)
                if cin: s = s + ' { uint32_t t3c = cf; ' + fl + ' }'
                else: s += ' ' + fl
            if m != 'cmp': s += ' ' + self.wr(i, ops[0], 't2')
            e(s); return
        if m in ('and', 'or', 'xor', 'test'):
            op = {'and': '&', 'or': '|', 'xor': '^', 'test': '&'}[m]
            if m == 'xor' and ops[0].type == X.X86_OP_REG and ops[1].type == X.X86_OP_REG and ops[0].reg == ops[1].reg:
                s = 't2 = 0;'
            else:
                s = 't2 = (%s %s %s);' % (self.rd(i, ops[0]), op, self.rd(i, ops[1], size))
            s += ' ' + self.logic_flags(a, size, 't2')
            if m != 'test': s += ' ' + self.wr(i, ops[0], 't2')
            e(s); return
        if m == 'not':
            e(self.wr(i, ops[0], '(~%s & %s)' % (self.rd(i, ops[0]), MASK[size]))); return
        if m == 'neg':
            s = 't0 = %s; t2 = (0u - t0) & %s;' % (self.rd(i, ops[0]), MASK[size])
            s += ' ' + self.fl(a, ALLF, cf='(t0 != 0)', of='(t0 == %su)' % hex(1 << SIGN[size]), zf='(t2 == 0)',
                                sf='((t2 >> %d) & 1)' % SIGN[size], pf='rc_parity(t2)', af='(((t0 ^ t2) >> 4) & 1)')
            s += ' ' + self.wr(i, ops[0], 't2')
            e(s); return
        if m in ('inc', 'dec'):
            d = '+' if m == 'inc' else '-'
            s = 't0 = %s; t2 = (t0 %s 1u) & %s;' % (self.rd(i, ops[0]), d, MASK[size])
            top = 1 << SIGN[size]
            of = '(t2 == 0x%xu)' % top if m == 'inc' else '(t0 == 0x%xu)' % top
            s += ' ' + self.fl(a, ALLF & ~CF, of=of, zf='(t2 == 0)', sf='((t2 >> %d) & 1)' % SIGN[size],
                                pf='rc_parity(t2)', af='(((t0 ^ 1u ^ t2) >> 4) & 1)')
            s += ' ' + self.wr(i, ops[0], 't2')
            e(s); return
        if m in ('shl', 'sal', 'shr', 'sar'):
            bits = 8 * size
            cnt = '(%s & 31u)' % self.rd(i, ops[1], 1) if ops[1].type != X.X86_OP_IMM else '%du' % (ops[1].imm & 31)
            s = 't0 = %s; t1 = %s;' % (self.rd(i, ops[0]), cnt)
            if m in ('shl', 'sal'):
                r = '((t0 << t1) & %s)' % MASK[size]
                cf = '(((uint64_t)t0 << t1) >> %d) & 1' % bits
                of = '(((t2 >> %d) & 1) ^ ((((uint64_t)t0 << t1) >> %d) & 1))' % (bits - 1, bits)
            elif m == 'shr':
                r = '(t0 >> t1)'
                cf = '((t0 >> (t1 - 1)) & 1)'
                of = '((t0 >> %d) & 1)' % (bits - 1)
            else:
                r = '((uint32_t)((int32_t)(%s)t0 >> t1) & %s)' % (ST[size], MASK[size])
                cf = '(((uint32_t)((int32_t)(%s)t0 >> (t1 - 1))) & 1)' % ST[size]
                of = '0'
            body = 't2 = %s;' % r
            # cf first (of of shl uses the new cf)
            fls = self.fl(a, CF, cf=cf)
            fls2 = self.fl(a, ALLF & ~CF, of=of, zf='(t2 == 0)', sf='((t2 >> %d) & 1)' % (bits - 1), pf='rc_parity(t2)', af='0')
            if ops[1].type == X.X86_OP_IMM and (ops[1].imm & 31) == 0: return
            wr = self.wr(i, ops[0], 't2')
            if ops[1].type == X.X86_OP_IMM:
                e(s + ' ' + body + ' ' + fls + ' ' + fls2 + ' ' + wr)
            else:
                e(s + ' if (t1) { ' + body + ' ' + fls + ' ' + fls2 + ' ' + wr + ' }')
            return
        if m in ('rol', 'ror'):
            bits = 8 * size
            cnt = '(%s & 31u)' % self.rd(i, ops[1], 1) if ops[1].type != X.X86_OP_IMM else '%du' % (ops[1].imm & 31)
            s = 't0 = %s; t1 = %s %% %d;' % (self.rd(i, ops[0]), cnt, bits)
            if m == 'rol':
                r = '((t1 ? ((t0 << t1) | (t0 >> (%d - t1))) : t0) & %s)' % (bits, MASK[size])
                f = self.fl(a, CF | OF, cf='(t2 & 1)', of='(((t2 >> %d) ^ t2) & 1)' % (bits - 1))
            else:
                r = '((t1 ? ((t0 >> t1) | (t0 << (%d - t1))) : t0) & %s)' % (bits, MASK[size])
                f = self.fl(a, CF | OF, cf='((t2 >> %d) & 1)' % (bits - 1), of='(((t2 >> %d) ^ (t2 >> %d)) & 1)' % (bits - 1, bits - 2))
            e(s + ' t2 = %s; if (%s) { %s } %s' % (r, cnt, f, self.wr(i, ops[0], 't2'))); return
        if m == 'rcr':
            if ops[1].type != X.X86_OP_IMM or (ops[1].imm & 31) != 1 or size != 4: raise Unsupported('rcr form')
            s = 't0 = %s; t2 = (t0 >> 1) | (cf << 31);' % self.rd(i, ops[0])
            s += ' ' + self.fl(a, OF, of='(((t2 >> 31) ^ (t2 >> 30)) & 1)')
            s += ' cf = t0 & 1; ' + self.wr(i, ops[0], 't2')
            e(s); return
        if m == 'shld':
            if size != 4: raise Unsupported('shld size')
            cnt = '(%s & 31u)' % self.rd(i, ops[2], 1) if ops[2].type != X.X86_OP_IMM else '%du' % (ops[2].imm & 31)
            s = 't0 = %s; t1 = %s; q0 = %s;' % (self.rd(i, ops[0]), self.rd(i, ops[1]), cnt)
            s += ' if (q0) { t2 = (t0 << q0) | (t1 >> (32 - q0)); %s %s %s }' % (
                self.fl(a, CF, cf='((t0 >> (32 - q0)) & 1)'),
                self.fl(a, ALLF & ~CF, of='(((t2 ^ t0) >> 31) & 1)', zf='(t2 == 0)', sf='(t2 >> 31)', pf='rc_parity(t2)', af='0'),
                self.wr(i, ops[0], 't2'))
            e(s); return
        if m == 'imul':
            if len(ops) == 1:
                if size == 4:
                    e('q0 = (uint64_t)((int64_t)(int32_t)eax * (int64_t)(int32_t)%s); eax = (uint32_t)q0; edx = (uint32_t)(q0 >> 32); %s' % (
                        self.rd(i, ops[0]), self.fl(a, ALLF, cf='((int64_t)q0 != (int64_t)(int32_t)eax)', of='((int64_t)q0 != (int64_t)(int32_t)eax)', zf='0', sf='((eax >> 31) & 1)', pf='rc_parity(eax)', af='0')))
                    return
                if size == 1:
                    e('t0 = (uint32_t)((int32_t)(int8_t)eax * (int32_t)(int8_t)%s) & 0xffffu; %s %s' % (
                        self.rd(i, ops[0]), reg_write('ax', 't0'), self.fl(a, ALLF, cf='((int32_t)(int16_t)t0 != (int32_t)(int8_t)t0)', of='((int32_t)(int16_t)t0 != (int32_t)(int8_t)t0)', zf='0', sf='((t0 >> 7) & 1)', pf='rc_parity(t0)', af='0')))
                    return
                raise Unsupported('imul size')
            if len(ops) == 2: x, y = self.rd(i, ops[0]), self.rd(i, ops[1], size)
            else: x, y = self.rd(i, ops[1]), '0x%xu' % (ops[2].imm & 0xffffffff)
            if size != 4: raise Unsupported('imul16')
            e('q0 = (uint64_t)((int64_t)(int32_t)%s * (int64_t)(int32_t)%s); t2 = (uint32_t)q0; %s %s' % (
                x, y, self.fl(a, ALLF, cf='((int64_t)q0 != (int64_t)(int32_t)t2)', of='((int64_t)q0 != (int64_t)(int32_t)t2)', zf='0', sf='(t2 >> 31)', pf='rc_parity(t2)', af='0'),
                self.wr(i, ops[0], 't2')))
            return
        if m == 'mul':
            if size == 4:
                e('q0 = (uint64_t)eax * (uint64_t)%s; eax = (uint32_t)q0; edx = (uint32_t)(q0 >> 32); %s' % (
                    self.rd(i, ops[0]), self.fl(a, ALLF, cf='(edx != 0)', of='(edx != 0)', zf='0', sf='((eax >> 31) & 1)', pf='rc_parity(eax)', af='0')))
                return
            if size == 1:
                e('t0 = ((eax & 0xffu) * %s) & 0xffffu; %s %s' % (self.rd(i, ops[0]), reg_write('ax', 't0'),
                    self.fl(a, ALLF, cf='((t0 >> 8) != 0)', of='((t0 >> 8) != 0)', zf='0', sf='((t0 >> 7) & 1)', pf='rc_parity(t0)', af='0')))
                return
            raise Unsupported('mul size')
        if m in ('div', 'idiv'):
            if size != 4: raise Unsupported('div size')
            v = self.rd(i, ops[0])
            if m == 'div':
                e('t1 = %s; q0 = ((uint64_t)edx << 32) | eax; if (!t1 || (q0 / t1) > 0xffffffffull) rc_divide_error(c, 0x%xu); eax = (uint32_t)(q0 / t1); edx = (uint32_t)(q0 %% t1);' % (v, a))
            else:
                e('t1 = %s; { int64_t n = (int64_t)(((uint64_t)edx << 32) | eax); int64_t d = (int32_t)t1; if (!d || (n == INT64_MIN && d == -1)) rc_divide_error(c, 0x%xu); int64_t qq = n / d; if (qq > INT32_MAX || qq < INT32_MIN) rc_divide_error(c, 0x%xu); eax = (uint32_t)(int32_t)qq; edx = (uint32_t)(int32_t)(n %% d); }' % (v, a, a))
            e(self.fl(a, ALLF, cf='0', of='0', zf='0', sf='0', pf='0', af='0'))
            return
        if m == 'cdq': e('edx = (uint32_t)((int32_t)eax >> 31);'); return
        if m == 'cwde': e('eax = (uint32_t)(int32_t)(int16_t)eax;'); return
        if m == 'cbw': e(reg_write('ax', '(uint32_t)(uint16_t)(int16_t)(int8_t)eax')); return
        if m.startswith('set') and m[3:] in COND:
            e(self.wr(i, ops[0], '(%s ? 1u : 0u)' % COND[m[3:]][1])); return
        if m == 'cld': e('c->df = 0;'); return
        if m == 'std': e('c->df = 1;'); return
        if m in ('clc',): e('cf = 0;'); return
        if m in ('stc',): e('cf = 1;'); return
        if m == 'cmc': e('cf ^= 1;'); return
        if m == 'lahf':
            e(reg_write('ah', '(sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf')); return
        if m == 'sahf':
            e('t0 = (eax >> 8) & 0xffu; sf = (t0 >> 7) & 1; zf = (t0 >> 6) & 1; af = (t0 >> 4) & 1; pf = (t0 >> 2) & 1; cf = t0 & 1;'); return
        if m in ('pushfd', 'pushf'):
            e('esp -= 4; W32(esp, (of << 11) | (c->df << 10) | (sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf | 0x200u);'); return
        if m in ('popfd', 'popf'):
            e('t0 = R32(esp); esp += 4; of = (t0 >> 11) & 1; c->df = (t0 >> 10) & 1; sf = (t0 >> 7) & 1; zf = (t0 >> 6) & 1; af = (t0 >> 4) & 1; pf = (t0 >> 2) & 1; cf = t0 & 1;'); return
        if m == 'xlatb':
            e(reg_write('al', 'R8(ebx + (eax & 0xffu))')); return
        if m in ('movsb', 'movsw', 'movsd', 'stosb', 'stosw', 'stosd', 'lodsb', 'lodsw', 'lodsd', 'scasb', 'scasw', 'scasd', 'cmpsb', 'cmpsw', 'cmpsd'):
            self.string_op(a, i, m, prefix_rep); return
        if m == 'rdtsc': e('SAVE; rc_rdtsc(c); LOAD;'); return
        if m == 'cpuid': e('SAVE; rc_cpuid(c); LOAD;'); return
        if m == 'int3': e('SAVE; rc_trap(c, 0x%xu); return;' % a); return
        if m in ('hlt', 'ud2'): e('SAVE; rc_trap(c, 0x%xu); return;' % a); return
        # ------------------------------------------------ control
        if m == 'ret':
            k = ops[0].imm if ops else 0
            e('esp += %du; SAVE; return;' % (4 + k)); return
        if m == 'call':
            o = ops[0]
            # an indirect target is read before the return address is pushed ([esp+n] means the old esp)
            if o.type != X.X86_OP_IMM and not (o.type == X.X86_OP_MEM and not o.mem.base and not o.mem.index and (o.mem.disp & 0xffffffff) in self.im.imports):
                e('t0 = %s; esp -= 4; W32(esp, 0x%xu); SAVE; rc_call(c, t0); LOAD;' % (self.rd(i, o, 4), n))
                e(self.fl(a, ALLF, cf='0', of='0', zf='0', sf='0', pf='0', af='0'))
                return
            e('esp -= 4; W32(esp, 0x%xu);' % n)
            if o.type == X.X86_OP_IMM and a in self.redirect:
                # Sherman may redirect this call (camera.cpp): where it goes is read from the code
                e('t0 = 0x%xu + R32(0x%xu); SAVE; rc_call(c, t0); LOAD;' % (n, a + 1))
            elif o.type == X.X86_OP_IMM:
                t = o.imm & 0xffffffff
                e('SAVE; %s LOAD;' % (('RCF_%x(c);' % t) if t in self.callable else ('rc_call(c, 0x%xu);' % t)))
            else:
                if o.type == X.X86_OP_MEM and not o.mem.base and not o.mem.index and (o.mem.disp & 0xffffffff) in self.im.imports:
                    slot = o.mem.disp & 0xffffffff
                    e('SAVE; rc_call(c, R32(0x%xu)); LOAD; /* %s */' % (slot, self.im.imports[slot]))
                    if self.im.imports[slot] in NORETURN: e('return;')
                else:
                    e('t0 = %s; SAVE; rc_call(c, t0); LOAD;' % self.rd(i, o, 4))
            e(self.fl(a, ALLF, cf='0', of='0', zf='0', sf='0', pf='0', af='0'))
            return
        if m == 'jmp':
            o = ops[0]
            if o.type == X.X86_OP_IMM:
                t = o.imm & 0xffffffff
                if t in self.insns and not (t in self.funcs and t != self.entry): e('goto L_%x;' % t)
                else: e('SAVE; %s return;' % self.tail(t))
                return
            # indirect: a jump table, or anything
            tg = self.jtab_targets(i) if kind(i, self.im) == 'jtab' else []
            e('t0 = %s;' % self.rd(i, o, 4))
            cases = sorted(set(t for t in tg if t in self.insns))
            if cases:
                e('switch (t0) { ' + ' '.join('case 0x%xu: goto L_%x;' % (t, t) for t in cases) + ' default: break; }')
            e('SAVE; rc_jump(c, t0); return;')
            return
        if m.startswith('j') and m[1:] in COND:
            t = ops[0].imm & 0xffffffff
            cond = COND[m[1:]][1]
            if t in self.insns and not (t in self.funcs and t != self.entry): e('if (%s) goto L_%x;' % (cond, t))
            else: e('if (%s) { SAVE; %s return; }' % (cond, self.tail(t)))
            return
        if m in ('jecxz', 'loop', 'loope', 'loopne'):
            t = ops[0].imm & 0xffffffff
            go = ('goto L_%x;' % t) if (t in self.insns and not (t in self.funcs and t != self.entry)) else ('{ SAVE; %s return; }' % self.tail(t))
            if m == 'jecxz': e('if (ecx == 0) %s' % go); return
            c2 = {'loop': '', 'loope': ' && zf', 'loopne': ' && !zf'}[m]
            e('ecx -= 1; if (ecx != 0%s) %s' % (c2, go)); return
        if m[0] == 'f':
            self.fpu(a, i, m); return
        raise Unsupported('instruction')

    def string_op(self, a, i, m, rep):
        e = self.emit
        sz = {'b': 1, 'w': 2, 'd': 4}[m[-1]]
        base = m[:-1]
        step = '(c->df ? -%du : %du)' % (sz, sz)
        mk = MASK[sz]
        R = 'R%d' % (8 * sz); W = 'W%d' % (8 * sz)
        acc = reg_read({1: 'al', 2: 'ax', 4: 'eax'}[sz])
        if base == 'movs': op = '%s(edi, %s(esi)); esi += %s; edi += %s;' % (W, R, step, step)
        elif base == 'stos': op = '%s(edi, %s); edi += %s;' % (W, acc, step)
        elif base == 'lods': op = '%s esi += %s;' % (reg_write({1: 'al', 2: 'ax', 4: 'eax'}[sz], '%s(esi)' % R), step)
        elif base == 'scas': op = 't0 = %s; t1 = %s(edi); t2 = (t0 - t1) & %s; edi += %s;' % (acc, R, mk, step)
        elif base == 'cmps': op = 't0 = %s(esi); t1 = %s(edi); t2 = (t0 - t1) & %s; esi += %s; edi += %s;' % (R, R, mk, step, step)
        else: raise Unsupported('string')
        cmpf = ''
        if base in ('scas', 'cmps'):
            # the flags of the last comparison, all of them (cheap enough here)
            sb = SIGN[sz]
            cmpf = ('cf = (t0 < t1); of = (((t0 ^ t1) & (t0 ^ t2)) >> %d) & 1; zf = (t2 == 0); sf = (t2 >> %d) & 1; pf = rc_parity(t2); af = ((t0 ^ t1 ^ t2) >> 4) & 1;' % (sb, sb))
        if not rep:
            e(op + ' ' + cmpf); return
        if base in ('movs', 'stos') and sz in (1, 4):
            e('if (ecx) { if (!c->df) { %s } else { while (ecx) { %s ecx--; } } }' % (
                ('rc_movs%d(c, &esi, &edi, ecx); ecx = 0;' % sz) if base == 'movs' else ('rc_stos%d(&edi, %s, ecx); ecx = 0;' % (sz, acc)), op))
            return
        p = i.prefix[0]
        if base in ('scas', 'cmps'):
            stop = 'if (!zf) break;' if p == 0xf3 else 'if (zf) break;'
            e('while (ecx) { %s %s ecx--; %s }' % (op, cmpf, stop)); return
        e('while (ecx) { %s ecx--; }' % op)

    # ---------------------------------------------------------------- x87
    def fpu(self, a, i, m):
        e = self.emit; ops = i.operands
        def mem_load(o):
            ea = self.ea(i, o)
            if m.startswith('fi'):
                return {2: '(fp_t)(int16_t)R16(%s)', 4: '(fp_t)(int32_t)R32(%s)', 8: '(fp_t)(int64_t)R64(%s)'}[o.size] % ea
            return {4: '(fp_t)RF32(%s)', 8: '(fp_t)RF64(%s)', 10: 'RF80(%s)'}[o.size] % ea
        def st(k): return 'ST(%d)' % k
        def sreg(o): return int(i.reg_name(o.reg)[3:-1]) if i.reg_name(o.reg) != 'st(0)' else 0
        def regidx(o):
            nm = i.reg_name(o.reg)          # st(3)
            return int(nm[3])
        arith = {'fadd': '+', 'fsub': '-', 'fsubr': '-r', 'fmul': '*', 'fdiv': '/', 'fdivr': '/r',
                 'fiadd': '+', 'fisub': '-', 'fisubr': '-r', 'fimul': '*', 'fidiv': '/', 'fidivr': '/r'}
        base = m[:-1] if (m.endswith('p') and m[:-1] in arith) else m
        pop = m.endswith('p') and m[:-1] in arith
        if base in arith:
            op = arith[base]
            def comb(dst, src):
                if op.endswith('r'): return '%s = %s %s %s;' % (dst, src, op[0], dst)
                return '%s = %s %s %s;' % (dst, dst, op, src)
            if len(ops) == 1 and ops[0].type == X.X86_OP_MEM:
                e(comb('ST(0)', mem_load(ops[0]))); return
            if len(ops) == 0:   # faddp with no operands: st(1) = st(1) op st(0), pop
                e(comb('ST(1)', 'ST(0)') + ' FPOP;'); return
            if len(ops) == 2: d, s = regidx(ops[0]), regidx(ops[1])
            elif pop: d, s = regidx(ops[0]), 0          # fmulp st(i): st(i) = st(i) op st(0), pop
            else: d, s = 0, regidx(ops[0])              # fmul st(i): st(0) = st(0) op st(i)
            e(comb(st(d), st(s)) + (' FPOP;' if pop else '')); return
        if m in ('fld', 'fild'):
            o = ops[0]
            if o.type == X.X86_OP_MEM: e('FPUSH(%s);' % mem_load(o))
            else: e('{ fp_t v = ST(%d); FPUSH(v); }' % regidx(o))
            return
        if m == 'fld1': e('FPUSH(1.0L);'); return
        if m == 'fldz': e('FPUSH(0.0L);'); return
        if m == 'fldpi': e('FPUSH(rc_fldpi());'); return
        if m == 'fldlg2': e('FPUSH(rc_fldlg2());'); return
        if m in ('fst', 'fstp'):
            o = ops[0]
            if o.type == X.X86_OP_MEM:
                ea = self.ea(i, o)
                if o.size == 4: e('WF32(%s, (float)ST(0));' % ea)
                elif o.size == 8: e('WF64(%s, (double)ST(0));' % ea)
                elif o.size == 10: e('WF80(%s, ST(0));' % ea)
                else: raise Unsupported('fst size')
            else:
                e('ST(%d) = ST(0);' % regidx(o))
            if m == 'fstp': e('FPOP;')
            return
        if m in ('fist', 'fistp'):
            o = ops[0]; ea = self.ea(i, o)
            e('W%d(%s, (uint%d_t)rc_fist%d(c, ST(0)));' % (8 * o.size, ea, 8 * o.size, 8 * o.size))
            if m == 'fistp': e('FPOP;')
            return
        if m == 'fxch':
            k = max(regidx(o) for o in ops) if ops else 1
            e('{ fp_t v = ST(0); ST(0) = ST(%d); ST(%d) = v; }' % (k, k)); return
        if m == 'fchs': e('ST(0) = -ST(0);'); return
        if m == 'fabs': e('ST(0) = rc_fabs(ST(0));'); return
        if m == 'fsqrt': e('ST(0) = rc_fsqrt(ST(0));'); return
        if m == 'fsin': e('ST(0) = rc_fsin(ST(0));'); return
        if m == 'fcos': e('ST(0) = rc_fcos(ST(0));'); return
        if m == 'fptan': e('if (rc_fptan_inrange(ST(0))) { ST(0) = rc_fptan(ST(0)); FPUSH(1.0L); c->fcc &= ~0x400u; } else c->fcc |= 0x400u;'); return
        if m == 'fpatan': e('ST(1) = rc_fpatan(ST(1), ST(0)); FPOP;'); return
        if m == 'fyl2x': e('ST(1) = rc_fyl2x(ST(1), ST(0)); FPOP;'); return
        if m == 'f2xm1': e('ST(0) = rc_f2xm1(ST(0));'); return
        if m == 'fscale': e('ST(0) = rc_fscale(ST(0), ST(1));'); return
        if m == 'frndint': e('ST(0) = rc_frndint(c, ST(0));'); return
        if m in ('fcom', 'fcomp', 'fcompp', 'ficom', 'ficomp'):
            if ops and ops[0].type == X.X86_OP_MEM: src = mem_load(ops[0])
            elif ops: src = st(regidx(ops[0]))
            else: src = 'ST(1)'
            e('FCOM(ST(0), %s);' % src)
            if m in ('fcomp', 'ficomp'): e('FPOP;')
            if m == 'fcompp': e('FPOP; FPOP;')
            return
        if m == 'ftst': e('FCOM(ST(0), 0.0L);'); return
        if m == 'fxam': e('rc_fxam(c, ST(0));'); return
        if m == 'fnstsw':
            o = ops[0]
            if o.type == X.X86_OP_REG: e(reg_write('ax', 'FSW'))
            else: e('W16(%s, FSW);' % self.ea(i, o))
            return
        if m == 'fnstcw': e('W16(%s, c->fcw);' % self.ea(i, ops[0])); return
        if m == 'fldcw': e('rc_fldcw(c, R16(%s));' % self.ea(i, ops[0])); return
        if m == 'fnclex': e('rc_fnclex(c);'); return
        if m == 'fninit': e('rc_fninit(c);'); return
        raise Unsupported('x87')


NORETURN = {'KERNEL32.dll!ExitProcess', 'KERNEL32.dll!ExitThread', 'KERNEL32.dll!FatalAppExitA',
            'KERNEL32.dll!RaiseException', 'KERNEL32.dll!TerminateProcess'}

def mem_abs(i):
    o = i.operands[0]
    if o.type == X.X86_OP_MEM and not o.mem.base and not o.mem.index: return o.mem.disp & 0xffffffff
    return None

def mem_abs_any(i):
    o = i.operands[0]
    if o.type == X.X86_OP_MEM: return o.mem.disp & 0xffffffff
    return None

def kind(i, im):
    m = i.mnemonic
    if m in ('ret', 'retf'): return 'ret'
    if m in ('int3', 'hlt', 'ud2'): return 'stop'
    o = i.operands[0] if i.operands else None
    if m == 'call':
        if o.type == X.X86_OP_IMM: return 'call'
        if o.type == X.X86_OP_MEM and not o.mem.base and not o.mem.index: return 'calli'
        return 'callr'
    if m == 'jmp':
        if o.type == X.X86_OP_IMM: return 'jmp'
        if o.type == X.X86_OP_MEM and not o.mem.base and not o.mem.index: return 'jmpi'
        if o.type == X.X86_OP_MEM and o.mem.index and o.mem.scale == 4: return 'jtab'
        return 'jmpr'
    if m.startswith('j') or m.startswith('loop') or m == 'jecxz': return 'jcc'
    return 'op'

def reg_read(r):
    if r in R32: return r
    if r in ('ax', 'cx', 'dx', 'bx', 'sp', 'bp', 'si', 'di'): return '(e%s & 0xffffu)' % r
    if r in ('al', 'cl', 'dl', 'bl'): return '(e%sx & 0xffu)' % r[0]
    if r in ('ah', 'ch', 'dh', 'bh'): return '((e%sx >> 8) & 0xffu)' % r[0]
    raise Unsupported('register ' + r)

def reg_write(r, v):
    if r in R32: return '%s = %s;' % (r, v)
    if r in ('ax', 'cx', 'dx', 'bx', 'sp', 'bp', 'si', 'di'): return 'e%s = (e%s & 0xffff0000u) | ((%s) & 0xffffu);' % (r, r, v)
    if r in ('al', 'cl', 'dl', 'bl'): return 'e%sx = (e%sx & 0xffffff00u) | ((%s) & 0xffu);' % (r[0], r[0], v)
    if r in ('ah', 'ch', 'dh', 'bh'): return 'e%sx = (e%sx & 0xffff00ffu) | (((%s) & 0xffu) << 8);' % (r[0], r[0], v)
    raise Unsupported('register ' + r)


def lift_single(im, md, a, tables=None):
    """one instruction as C (all flags written that it writes), for tests"""
    class FakeF(dict): pass
    L = FuncLifter(im, md, a, {'blocks': [a]}, {}, tables or {}, {}, {})
    i = L.decode(a)
    L.insns = {a: i}; L.order = [a]
    L.live_out = {a: ALLF}
    L.out = []
    L.one(a, i)
    return i, '\n'.join(L.out)
