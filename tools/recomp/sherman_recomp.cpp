// Stage 3 test tool: the setup's recompiler from the command line (the same code: src/recomp).
#include <set>
//   sherman-recomp <game.exe> <out.c> [--slow]   writes the recompiled game as C (rc_game.c);
//   --slow: the plain C of tools/recomp/lift.py (to check the two against each other)
#include "../../src/recomp/rc_game.h"
#include "../../src/recomp/rc_retire.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "sherman-recomp <game.exe> <out.c>\n"); return 2; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "%s: not found\n", argv[1]); return 1; }
    std::vector<uint8_t> d; char b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
    fclose(f);
    rc::Image im; std::string err;
    if (!im.Load(d, err)) { fprintf(stderr, "%s: %s\n", argv[1], err.c_str()); return 1; }
    const GameAddrs* g = RcGameByStamp(im.stamp);
    if (!g) { fprintf(stderr, "%s: not a game Sherman knows (timestamp %08x)\n", argv[1], im.stamp); return 1; }
    auto t0 = std::chrono::steady_clock::now();
    rc::Analysis an; rc::Analyze(im, an);
    auto t1 = std::chrono::steady_clock::now();
    if (getenv("RECOMP_LIST")) { printf("inner entries: %zu\n", an.inner.size()); for (auto& p : an.inner) printf("   inner %08x in %08x\n", p.first, p.second); }
    if (getenv("RECOMP_CONT")) {
        // catch continuations: mov eax, imm32; ret (B8 xx xx xx xx C3) in the code
        int fn = 0, inner = 0, none = 0;
        for (uint32_t a = im.textLo; a + 6 < im.textHi; a++) {
            if (im.U8(a) != 0xB8 || im.U8(a + 5) != 0xC3) continue;
            uint32_t v = im.U32(a + 1);
            if (v != a + 6) continue;                  // (the continuation right after: the common layout)
            if (an.funcs.count(v)) { fn++; printf("   cont %08x is a function (%s)\n", v, an.funcs.at(v).why.c_str()); }
            else if (an.inner.count(v)) inner++;
            else none++;
        }
        printf("continuations right after: %d functions, %d inner, %d neither\n", fn, inner, none);
    }
    if (const char* w = getenv("RECOMP_WHY")) for (auto& p : an.funcs) if (p.first >= strtoul(w, nullptr, 16) - 0x40 && p.first <= strtoul(w, nullptr, 16) + 0x40) printf("   func %08x why %s\n", p.first, p.second.why.c_str());
    FILE* w = fopen(argv[2], "wb");
    if (!w) { fprintf(stderr, "%s: cannot write\n", argv[2]); return 1; }
    rc::GenStats st;
    rc::GenOptions opt = RcOptionsFor(*g);
    if (argc > 3 && !strcmp(argv[3], "--slow")) opt.fast = false;
    bool ok = rc::Generate(im, an, opt, w, st);
    ok = fclose(w) == 0 && ok;
    auto t2 = std::chrono::steady_clock::now();
    printf("%s: %zu of %zu functions recompiled, and %zu entries inside them (analysis %.1f s, C %.1f s); notes:\n", g->name, st.recompiled, st.total, st.inner,
           std::chrono::duration<double>(t1 - t0).count(), std::chrono::duration<double>(t2 - t1).count());
    for (auto& p : st.leftOriginal) printf("   %6d  %s\n", p.second, p.first.c_str());
    if (getenv("RECOMP_LIST")) for (auto& p : st.leftList) printf("   %08x  %s\n", p.first, p.second.c_str());
    if (getenv("RECOMP_LIST")) {
        // what of the code section the game reads as data (the instructions RetireCode keeps for it)
        auto at = [&](uint32_t a) -> int { return a >= st.codeLo && a - st.codeLo < st.code.size() ? st.code[a - st.codeLo] : -1; };
        for (auto& r : st.memRefs) if (at(r.first) > 0) printf("   data read of code at %08x (%u bytes)\n", r.first, (unsigned)r.second);
        for (uint32_t a : st.immRefs) if (at(a) == 2 || at(a) == 4) printf("   pointer into an instruction: %08x\n", a);
        // addresses the code names that are no function and no place in one: code nothing reaches
        // in recompiled form, should anything call it (the atexit thunk case)
        {
            std::set<uint32_t> seen;
            int n = 0;
            for (uint32_t a : st.immRefs) {
                if (!seen.insert(a).second || an.funcs.count(a) || an.inner.count(a) || at(a) != 0) continue;
                uint8_t pb = im.U8(a - 1), b0 = im.U8(a);
                if (!(pb == 0xc3 || pb == 0x90 || pb == 0xcc) || b0 == 0x90 || b0 == 0xcc || b0 == 0) continue;
                printf("   orphan code? %08x (bytes %02x %02x %02x)\n", a, b0, im.U8(a + 1), im.U8(a + 2)); n++;
            }
            printf("orphans: %d\n", n);
        }
        std::vector<uint8_t> text(st.code.size(), 0x90);
        rc::RetireStats rs; rc::RetireCode(st, opt, st.codeLo, text, rs);
        printf("retire: %zu instruction bytes, %zu left out; kept %zu data, %zu hooks, %zu redirects, %zu unpatched\n",
               rs.code, rs.retired, rs.keptData, rs.keptHooks, rs.keptRedirects, rs.keptUnpatched);
    }
    return ok ? 0 : 1;
}
