# Stage 3, step 1: find the game's functions, their blocks and their jump tables.
#   python3 analyze.py <RainbowSix.exe> <out.json>
import sys, json, struct, collections
import capstone
from capstone import x86 as X
import pe

NORETURN_IMPORTS = {'KERNEL32.dll!ExitProcess', 'KERNEL32.dll!ExitThread', 'KERNEL32.dll!FatalAppExitA',
                    'KERNEL32.dll!RaiseException', 'KERNEL32.dll!TerminateProcess'}

class Insn:
    __slots__ = ('a', 'n', 'mn', 'ops', 'kind', 'tgt', 'raw')

class Analyzer:
    def __init__(self, im, data_ranges=()):
        self.im = im
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True
        self.insns = {}             # address -> Insn
        self.owner = {}             # instruction address -> function entry (first that reached it)
        self.funcs = {}             # entry -> dict(blocks=set, calls=set, tables=[], tail=set, ends)
        self.tables = {}            # table address -> (count, targets, function)
        self.noreturn = set()       # function entries that never return
        self.problems = []
        self.queue = collections.deque()
        import array
        self.start = array.array('I', bytes(4 * (im.text_hi - im.text_lo)))   # byte -> start of its instruction
        self.log = None             # a trial's undo list
        self.trial_bad = None
        # bytes known to be data inside the code (jump tables found by an earlier run): marked 1
        for lo, hi in data_ranges:
            for x in range(max(lo, im.text_lo), min(hi, im.text_hi)): self.start[x - im.text_lo] = 1

    def decode(self, a):
        i = self.insns.get(a)
        if i: return i
        if not self.im.in_text(a): return None
        code = self.im.bytes_at(a, 16)
        try:
            c = next(self.md.disasm(code, a, 1))
        except StopIteration:
            return None
        if c.mnemonic == 'int1': return None     # (no compiler writes it; the setup's decoder, src/recomp/x86dec.cpp, does not take it)
        i = Insn(); i.a = a; i.n = c.size; i.mn = c.mnemonic; i.raw = code[:c.size]
        i.ops = c.op_str; i.tgt = None; i.kind = 'op'
        g = set(c.groups)
        if c.id in (X.X86_INS_RET, X.X86_INS_RETF):
            i.kind = 'ret'
        elif c.id == X.X86_INS_CALL:
            o = c.operands[0]
            if o.type == X.X86_OP_IMM: i.kind = 'call'; i.tgt = o.imm & 0xffffffff
            elif o.type == X.X86_OP_MEM and o.mem.base == 0 and o.mem.index == 0:
                i.kind = 'calli'; i.tgt = o.mem.disp & 0xffffffff        # call [abs]
            else: i.kind = 'callr'
        elif c.id == X.X86_INS_JMP:
            o = c.operands[0]
            if o.type == X.X86_OP_IMM: i.kind = 'jmp'; i.tgt = o.imm & 0xffffffff
            elif o.type == X.X86_OP_MEM and o.mem.base == 0 and o.mem.index == 0:
                i.kind = 'jmpi'; i.tgt = o.mem.disp & 0xffffffff
            elif o.type == X.X86_OP_MEM and o.mem.index != 0 and o.mem.scale == 4:
                i.kind = 'jtab'; i.tgt = o.mem.disp & 0xffffffff
                i.ops = (c.op_str, c.reg_name(o.mem.index), c.reg_name(o.mem.base) if o.mem.base else None)
            else: i.kind = 'jmpr'
        elif capstone.CS_GRP_JUMP in g:            # conditional (jcc, loop, jecxz)
            i.kind = 'jcc'; i.tgt = c.operands[0].imm & 0xffffffff
        elif c.id in (X.X86_INS_INT3, X.X86_INS_HLT, X.X86_INS_UD2):
            i.kind = 'stop'
        self.insns[a] = i
        return i

    def add_func(self, a, why):
        if a in self.funcs or not self.im.in_text(a): return
        if self.log is not None: self.log.append(('f', a))
        self.funcs[a] = dict(blocks=set(), calls=set(), tables=[], tail=set(), why=why, rets=0, imports=set())
        self.queue.append(a)

    def prev_insn(self, a):
        for k in range(1, 16):
            q = self.insns.get(a - k)
            if q and q.a + q.n == a: return q
        return None

    def table_bound(self, jt):
        # MSVC: cmp r, N ; ja default ; [movzx/mov r8, byte [r + idx]] ; jmp [r*4 + table]
        # (and r, N: N+1 entries). Only instructions on the index register count.
        _, ireg, _ = jt.ops
        regs = {ireg, {'eax':'al','ebx':'bl','ecx':'cl','edx':'dl'}.get(ireg, '?')}
        a = jt.a; idx = None
        for _ in range(8):
            p = self.prev_insn(a)
            if not p: break
            a = p.a
            dst = p.ops.split(',')[0].strip() if isinstance(p.ops, str) else ''
            if dst not in regs: continue
            if p.mn in ('movzx', 'mov') and 'byte ptr [' in p.ops and '+' in p.ops and idx is None:
                inner = p.ops.split('[')[1].rstrip(']').split('+')
                try: idx = int(inner[-1].strip(), 16)
                except ValueError: return None, None
                src = inner[0].strip()
                regs = {src}
                continue
            if p.mn == 'cmp':
                try: return int(p.ops.split(',')[1].strip(), 0) + 1, idx
                except ValueError: return None, idx
            if p.mn == 'and':
                try: return int(p.ops.split(',')[1].strip(), 0) + 1, idx
                except ValueError: return None, idx
            if p.mn in ('xor',) : continue
            break
        return None, idx

    def explore(self, f):
        F = self.funcs[f]
        work = [f]; seen = F['blocks']
        while work:
            b = work.pop()
            if b in seen: continue
            if not self.im.in_text(b): self.problems.append(('outside', f, b)); continue
            seen.add(b)
            a = b
            while True:
                i = self.decode(a)
                if i is None: self.problems.append(('undecodable', f, a)); break
                if a not in self.owner:
                    o = a - self.im.text_lo
                    for k in range(i.n):
                        st = self.start[o + k]
                        if st and st != a:
                            self.problems.append(('overlap', f, a, st)); break
                        if not st:
                            self.start[o + k] = a
                            if self.log is not None: self.log.append(('b', o + k))
                    self.owner[a] = f
                    if self.log is not None: self.log.append(('o', a))
                nxt = a + i.n
                k = i.kind
                if k == 'ret': F['rets'] += 1; break
                if k == 'stop': break
                if k == 'jcc': work.append(i.tgt); work.append(nxt); break
                if k == 'jmp':
                    if i.tgt in self.funcs and i.tgt != f: F['tail'].add(i.tgt)
                    else: work.append(i.tgt)
                    break
                if k == 'jmpi':
                    if i.tgt in self.im.imports: F['imports'].add(self.im.imports[i.tgt])
                    else: self.problems.append(('jmpi', f, a))
                    break
                if k == 'jmpr': self.problems.append(('jmpr', f, a)); break
                if k == 'jtab':
                    t = i.tgt; n, idx = self.table_bound(i)
                    if n is None:
                        # unbounded: read while the entries point into this area of code
                        n = 0
                        while n < 512 and self.im.in_text(self.im.u32(t + 4 * n)): n += 1
                        self.problems.append(('jtab-unbounded', f, a, n))
                    if idx is not None:
                        ib = self.im.bytes_at(idx, n)
                        cnt = max(ib) + 1
                    else: cnt = n
                    tg = [self.im.u32(t + 4 * j) for j in range(cnt)]
                    if self.log is not None and t not in self.tables: self.log.append(('t', t))
                    self.tables[t] = dict(count=cnt, idx=idx, idxn=n if idx is not None else 0, func=f, at=a)
                    F['tables'].append(t)
                    for x in tg:
                        if self.im.in_text(x): work.append(x)
                        else: self.problems.append(('jtab-bad', f, a, x))
                    break
                if k == 'call':
                    self.add_func(i.tgt, 'call'); F['calls'].add(i.tgt)
                    if i.tgt in self.noreturn: break
                elif k == 'calli':
                    if i.tgt in self.im.imports:
                        nm = self.im.imports[i.tgt]; F['imports'].add(nm)
                        if nm in NORETURN_IMPORTS: break
                a = nxt
                if a in seen: break          # ran into a block already seen
                if a in self.funcs and a != f: F['tail'].add(a); break   # fell into another function

    def bad_kinds(self): return ('undecodable', 'outside', 'overlap', 'jtab-bad')

    def plausible_start(self, a):
        # functions start 16-byte aligned (MSVC), or right after padding or the end of code;
        # never on padding itself (data that looks like an address into it: text, "nnn")
        if self.im.bytes_at(a, 1)[0] in (0x90, 0xcc): return False
        lo = self.im.text_lo
        if a <= lo: return True
        st = self.start[a - 1 - lo]
        if st > 1:          # the code before is known: it must end there
            return self.insns[st].kind in ('ret', 'jmp', 'jmpi', 'jtab', 'stop') and st + self.insns[st].n == a
        if st == 1: return a % 4 == 0           # after a jump table
        # not known: what is just before must look like padding or the end of a function
        b = self.im.bytes_at(a - 5, 5)
        if b[4] in (0xcc, 0x90, 0xc3): return True
        if b[2] == 0xc2 or b[0] == 0xe9 or b[3] == 0xeb: return True
        return False

    def trial(self, a, why):
        # explore a candidate (a pointer found in the data); keep it only if all it reaches is
        # clean code that does not overlap code already found
        if a in self.funcs or not self.im.in_text(a): return False
        if self.start[a - self.im.text_lo]: return False          # inside known code
        if not self.plausible_start(a): return False
        self.log = []; np = len(self.problems)
        self.add_func(a, why)
        while self.queue: self.explore(self.queue.popleft())
        bad = any(p[0] in self.bad_kinds() for p in self.problems[np:])
        if bad:
            for k, v in reversed(self.log):
                if k == 'b': self.start[v] = 0
                elif k == 'o': del self.owner[v]
                elif k == 'f': del self.funcs[v]
                elif k == 't': self.tables.pop(v, None)
            self.rejected.append((a, why, [p for p in self.problems[np:] if p[0] in self.bad_kinds()][:1]))
            del self.problems[np:]
        self.log = None
        return not bad

    def run(self):
        self.rejected = []
        self.add_func(self.im.entry, 'entry')
        while self.queue: self.explore(self.queue.popleft())
        while True:
            new = 0
            for s in self.im.sections:
                if s['name'] == '.text': continue
                lo = s['va']; hi = lo + s['vsize']
                for va in range(lo, hi - 3, 4):
                    v = self.im.u32(va)
                    if self.im.in_text(v) and not self.in_table(va) and self.trial(v, 'data@%x' % va): new += 1
            for a, i in sorted(self.insns.items()):
                if a in self.owner and i.kind == 'op' and i.mn in ('push', 'mov') and isinstance(i.ops, str):
                    tok = i.ops.split(',')[-1].strip()          # the immediate (mov [x], imm too)
                    if tok.startswith('0x') and '[' not in tok:
                        v = int(tok, 16)
                        if self.im.in_text(v) and self.trial(v, 'imm@%x' % a): new += 1
            print('pass: %d new functions, %d in all' % (new, len(self.funcs)), file=sys.stderr)
            if not new: break
        # code nothing points to (dead code, or reached through pointers made at run time):
        # each 16-byte aligned start in what is left, after padding or the end of code
        lo = self.im.text_lo; n = 0
        for a in range(lo, self.im.text_hi, 16):
            if self.start[a - lo]: continue
            b = self.im.bytes_at(a, 1)[0]
            if b in (0xcc, 0x90, 0x00): continue
            pb = self.im.bytes_at(a - 1, 1)[0] if a > lo else 0xcc
            prev_end = self.start[a - 1 - lo] if a > lo else 0
            if prev_end == 1: prev_end = 0
            ok = pb in (0xcc, 0x90) or (prev_end and self.insns[prev_end].kind in ('ret', 'jmp', 'jmpi', 'jtab', 'stop'))
            if ok and self.trial(a, 'gap'): n += 1
        print('gaps: %d functions, %d in all' % (n, len(self.funcs)), file=sys.stderr)

    def in_table(self, va):
        for t, T in self.tables.items():
            if t <= va < t + 4 * T['count']: return True
        return False

def table_ranges(A):
    r = []
    for t, T in A.tables.items():
        r.append((t, t + 4 * T['count']))
        if T['idx'] is not None: r.append((T['idx'], T['idx'] + T['idxn']))
    return sorted(set(r))

def main():
    im = pe.Image(sys.argv[1])
    ranges = []
    for run in range(4):
        A = Analyzer(im, ranges); A.run()
        nr = table_ranges(A)
        if nr == ranges: break
        print('run %d: %d tables; again with them as data' % (run + 1, len(nr)), file=sys.stderr)
        ranges = sorted(set(ranges) | set(nr))
    covered = set()
    for a, i in A.insns.items():
        if a in A.owner: covered.update(range(a, a + i.n))
    ntext = im.text['vsize']
    print('functions %d, instructions %d, tables %d' % (len(A.funcs), len(A.insns), len(A.tables)))
    print('code covered %d of %d bytes (%.2f%%)' % (len(covered), ntext, 100.0 * len(covered) / ntext))
    pc = collections.Counter(p[0] for p in A.problems)
    print('problems', dict(pc))
    # the gaps: what isn't reached
    gaps = []; a = im.text_lo
    while a < im.text_hi:
        if a in covered: a += 1; continue
        b = a
        while b < im.text_hi and b not in covered: b += 1
        gaps.append((a, b)); a = b
    real = []
    for a, b in gaps:
        g = im.bytes_at(a, b - a)
        if all(x in (0xcc, 0x90) for x in g) : continue
        real.append((a, b))
    print('gaps not padding: %d, %d bytes' % (len(real), sum(b - a for a, b in real)))
    out = dict(funcs={('%x' % f): dict(blocks=sorted(F['blocks']), calls=sorted(F['calls']), tables=F['tables'],
                                       tail=sorted(F['tail']), why=F['why'], rets=F['rets'], imports=sorted(F['imports']))
                      for f, F in A.funcs.items()},
               tables={('%x' % t): T for t, T in A.tables.items()},
               problems=A.problems, gaps=real)
    json.dump(out, open(sys.argv[2], 'w'))
    if len(sys.argv) > 3:
        import pickle
        pickle.dump(dict(funcs=A.funcs, tables=A.tables), open(sys.argv[3], 'wb'))

if __name__ == '__main__':
    main()
