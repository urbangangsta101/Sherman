# Stage 3: writes the recompiled game as C (for a test build of Sherman: make linux-recomp).
#   python3 gen.py <game.exe> <analysis.pkl> <gameaddrs.h> <game: kRainbowSix|...> <out dir>
# Functions left out (kept original, called through rc_call): the ones Sherman hooks, the ones
# with structured exception frames (fs:), the ones with code the lifter cannot do or the
# analysis could not follow, and the ones too short for the jump to their stub.
import sys, os, pickle, collections
import capstone
from capstone import x86 as X
import pe, lift, gameaddrs

PER_FILE = 1500

def write_module(path, im, order, texts, allf):
    """the recompiled game as one C file (its functions static: the library needs no symbol for
    each), with the table Sherman reads through rc_module()"""
    with open(path, 'w') as w:
        w.write('// The recompiled game, made by Sherman from the player\'s own copy: not to be distributed.\n')
        w.write('#include "rc_gen.h"\n')
        for f in order: w.write('static void RCF_%x(RcCpu* c);\n' % f)
        for f in order: w.write(texts[f])
        w.write('static const RcEntry rc_fns[] = {\n')
        for f in order: w.write('    {0x%xu, RCF_%x},\n' % (f, f))
        w.write('};\nstatic const uint32_t rc_all[] = {\n')
        for k in range(0, len(allf), 8): w.write('    ' + ', '.join('0x%xu' % f for f in allf[k:k + 8]) + ',\n')
        w.write('};\n')
        w.write('static void rc_bind(const RcRuntime* r) { rt = r; }\n')
        w.write('static const RcModule rc_mod = { RC_ABI_VERSION, 0x%xu, 0x%xu, %du, rc_fns, %du, rc_all, rc_bind };\n' % (im.stamp, im.image_size, len(order), len(allf)))
        w.write('RC_EXPORT const RcModule* rc_module(void) { return &rc_mod; }\n')

def main():
    exe, anp, gah, game, out = sys.argv[1:6]
    direct = '--no-direct' not in sys.argv       # (--no-direct: every call through rc_call, to find faults)
    im = pe.Image(exe)
    an = pickle.load(open(anp, 'rb'))
    ga = gameaddrs.load(gah)[game]
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.detail = True
    funcs = an['funcs']; tables = an['tables']
    hooked = set(ga[f] for f in gameaddrs.HOOKED_FUNCTIONS)
    redirect = set(ga[f] for f in gameaddrs.REDIRECTED_CALLS)
    starts = sorted(funcs)
    # every jump target anywhere (no function may have one within its first 5 bytes)
    targets = set()
    for f, F in funcs.items():
        for b in F['blocks']: targets.add(b)
    why = collections.Counter()
    chosen = []
    lifted = {}
    # pass 1: which functions can be recompiled
    for idx, f in enumerate(starts):
        F = funcs[f]
        if f in hooked: why['hooked by Sherman'] += 1; continue
        nxt = starts[idx + 1] if idx + 1 < len(starts) else im.text_hi
        if nxt - f < 5: why['too short'] += 1; continue
        if any(t in targets for t in range(f + 1, f + 5)): why['jumped into near its start'] += 1; continue
        L = lift.FuncLifter(im, md, f, F, funcs, tables, {}, {})
        L.collect()
        bad = None
        for a, i in L.insns.items():
            if i.mnemonic in ('lcall', 'retf', 'out', 'in', 'les', 'lds', 'fnsave', 'frstor', 'iretd'): bad = 'odd instruction'; break
            for o in i.operands:
                if o.type == X.X86_OP_REG and i.reg_name(o.reg) in ('cs', 'ds', 'es', 'fs', 'gs', 'ss'): bad = 'segment register'; break
            if bad: break
            k = lift.kind(i, im)
            if k == 'jtab' and lift.mem_abs_any(i) not in tables: bad = 'unknown jump table'; break
        if bad: why[bad] += 1; continue
        chosen.append(f)
    chosen_set = set(chosen)
    # pass 2: lift
    texts = {}
    for f in chosen:
        L = lift.FuncLifter(im, md, f, funcs[f], funcs, tables, {}, {})
        L.callable = chosen_set; L.redirect = redirect
        try:
            txt = L.lift()
        except lift.Unsupported as e:
            why['lifter: ' + str(e)] += 1; continue
        if 'rc_unsupported(' in txt: why['unsupported instruction'] += 1; continue
        texts[f] = txt
    # functions dropped in pass 2 are called through rc_call from the others: re-lift those that named them directly
    final = set(texts)
    if final != chosen_set or not direct:
        for f in list(texts):
            L = lift.FuncLifter(im, md, f, funcs[f], funcs, tables, {}, {})
            L.callable = final if direct else set(); L.redirect = redirect
            texts[f] = L.lift()
    os.makedirs(out, exist_ok=True)
    order = sorted(texts)
    write_module(os.path.join(out, 'rc_game.c'), im, order, texts, sorted(funcs))
    nfiles = 1
    print('%d functions recompiled into %d files; left original:' % (len(order), nfiles))
    for k, v in why.most_common(): print('   %6d  %s' % (v, k))

if __name__ == '__main__':
    main()
