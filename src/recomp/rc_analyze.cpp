// Sherman - Stage 3: the analysis (see rc_analyze.h). Follows tools/recomp/analyze.py step for
// step, so that both find the same functions.
#include "rc_analyze.h"
#include <algorithm>
#include <cstring>
#include <deque>

namespace rc {

const char* const kNoReturn[] = { "KERNEL32.dll!ExitProcess", "KERNEL32.dll!ExitThread", "KERNEL32.dll!FatalAppExitA",
                                  "KERNEL32.dll!RaiseException", "KERNEL32.dll!TerminateProcess", nullptr };
bool IsNoReturn(const std::string& s) {
    for (int k = 0; kNoReturn[k]; k++) if (s == kNoReturn[k]) return true;
    return false;
}

// ------------------------------------------------------------------ the image
static uint32_t Rd32(const std::vector<uint8_t>& d, size_t o) { return o + 4 <= d.size() ? (uint32_t)d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24 : 0; }
static uint16_t Rd16(const std::vector<uint8_t>& d, size_t o) { return o + 2 <= d.size() ? (uint16_t)(d[o] | d[o + 1] << 8) : 0; }

uint32_t Image::U32(uint32_t va) const { uint32_t o = va - base; return Rd32(mem, o); }

bool Image::Load(const std::vector<uint8_t>& d, std::string& err) {
    uint32_t pe = Rd32(d, 0x3c);
    if (pe + 24 > d.size() || memcmp(&d[pe], "PE\0\0", 4)) { err = "not a Windows program"; return false; }
    uint16_t nsec = Rd16(d, pe + 6), optsz = Rd16(d, pe + 20);
    uint32_t opt = pe + 24;
    stamp = Rd32(d, pe + 8);
    uint32_t entryRva = Rd32(d, opt + 16);
    base = Rd32(d, opt + 28);
    imageSize = Rd32(d, opt + 56);
    entry = base + entryRva;
    uint32_t so = opt + optsz, top = 0;
    for (int i = 0; i < nsec; i++) {
        size_t s = so + 40 * i;
        if (s + 40 > d.size()) { err = "damaged section table"; return false; }
        Section sec;
        char nm[9] = {}; memcpy(nm, &d[s], 8); sec.name = nm;
        sec.vsize = Rd32(d, s + 8); sec.va = base + Rd32(d, s + 12); sec.rsize = Rd32(d, s + 16);
        uint32_t roff = Rd32(d, s + 20);
        sections.push_back(sec);
        top = std::max(top, sec.va + std::max(sec.vsize, sec.rsize));
        (void)roff;
    }
    mem.assign(top - base, 0);
    memcpy(mem.data(), d.data(), std::min<size_t>(0x400, d.size()));
    for (int i = 0; i < nsec; i++) {
        size_t s = so + 40 * i;
        const Section& sec = sections[i];
        uint32_t roff = Rd32(d, s + 20);
        // (as Windows maps it: the file's data up to the section's size rounded up to a page; the
        // GOG RainbowSix.exe has code past .text's VirtualSize there, which its own code jumps to)
        uint32_t n = sec.vsize ? std::min(sec.rsize, (sec.vsize + 0xfffu) & ~0xfffu) : sec.rsize;
        if (roff + (size_t)n > d.size()) n = roff < d.size() ? (uint32_t)(d.size() - roff) : 0;
        memcpy(&mem[sec.va - base], &d[roff], n);
    }
    const Section* text = nullptr;
    for (auto& s : sections) if (s.name == ".text") text = &s;
    if (!text) { err = "no code section"; return false; }
    textLo = text->va; textHi = text->va + std::max(text->vsize, text->rsize);
    // imports
    uint32_t impRva = Rd32(d, opt + 96 + 8);
    if (impRva) {
        auto cstr = [&](uint32_t va) { std::string r; for (uint32_t o = va - base; o < mem.size() && mem[o]; o++) r += (char)mem[o]; return r; };
        for (uint32_t o = impRva;; o += 20) {
            uint32_t oft = Rd32(mem, o), nameRva = Rd32(mem, o + 12), ft = Rd32(mem, o + 16);
            if (!ft) break;
            std::string dll = cstr(base + nameRva);
            uint32_t t = oft ? oft : ft;
            for (uint32_t i = 0;; i++) {
                uint32_t ent = Rd32(mem, t + 4 * i);
                if (!ent) break;
                std::string nm = (ent & 0x80000000u) ? "#" + std::to_string(ent & 0xffff) : cstr(base + ent + 2);
                imports[base + ft + 4 * i] = dll + "!" + nm;
            }
        }
    }
    return true;
}

// ------------------------------------------------------------------ instruction kinds
Kind KindOf(const x86::Insn& d, uint32_t* tgt) {
    const char* m = d.mn;
    const x86::Op& o = d.op[0];
    *tgt = 0;
    if (!strcmp(m, "ret") || !strcmp(m, "retf")) return K_RET;
    if (!strcmp(m, "int3") || !strcmp(m, "hlt") || !strcmp(m, "ud2")) return K_STOP;
    if (!strcmp(m, "call")) {
        if (o.type == x86::OP_IMM) { *tgt = (uint32_t)o.imm; return K_CALL; }
        if (o.type == x86::OP_MEM && !o.base && !o.index) { *tgt = (uint32_t)o.disp; return K_CALLI; }
        return K_CALLR;
    }
    if (!strcmp(m, "jmp")) {
        if (o.type == x86::OP_IMM) { *tgt = (uint32_t)o.imm; return K_JMP; }
        if (o.type == x86::OP_MEM && !o.base && !o.index) { *tgt = (uint32_t)o.disp; return K_JMPI; }
        if (o.type == x86::OP_MEM && o.index && o.scale == 4) { *tgt = (uint32_t)o.disp; return K_JTAB; }
        return K_JMPR;
    }
    if ((m[0] == 'j' && strcmp(m, "jmp")) || !strncmp(m, "loop", 4)) { *tgt = (uint32_t)o.imm; return K_JCC; }
    return K_OP;
}

// ------------------------------------------------------------------ the analyser
namespace {
enum Prob { P_OUTSIDE, P_UNDECODABLE, P_OVERLAP, P_JTABBAD, P_JMPI, P_JMPR, P_JTABUNB };
static bool BadKind(Prob p) { return p == P_OUTSIDE || p == P_UNDECODABLE || p == P_OVERLAP || p == P_JTABBAD; }

struct Undo { char k; uint32_t v; };

struct Analyzer {
    const Image& im;
    std::unordered_map<uint32_t, Ins> insns;     // the decode cache (never undone, as in analyze.py)
    std::unordered_map<uint32_t, uint32_t> owner;
    std::map<uint32_t, Func> funcs;
    std::map<uint32_t, Table> tables;
    std::vector<Prob> problems;
    std::deque<uint32_t> queue;
    std::vector<uint32_t> start;                 // byte -> start of its instruction (1: data)
    std::vector<Undo>* log = nullptr;
    std::set<uint32_t> noData;                   // words of the data not taken as functions (see Analyze)
    std::multimap<uint32_t, uint32_t> extraRoots; // function -> catch continuations of its own (see Analyze)
    std::set<uint32_t> noFunc;                   // places not taken as functions of their own (those continuations)

    Analyzer(const Image& i, const std::vector<std::pair<uint32_t, uint32_t>>& ranges) : im(i) {
        start.assign(im.textHi - im.textLo, 0);
        for (auto& r : ranges)
            for (uint32_t x = std::max(r.first, im.textLo); x < std::min(r.second, im.textHi); x++) start[x - im.textLo] = 1;
    }

    const Ins* Decode(uint32_t a) {
        auto it = insns.find(a);
        if (it != insns.end()) return &it->second;
        if (!im.InText(a)) return nullptr;
        Ins in;
        if (!x86::Decode(im.At(a), std::min<size_t>(16, im.Avail(a)), a, in.d)) return nullptr;
        in.kind = KindOf(in.d, &in.tgt);
        return &(insns[a] = in);
    }
    void AddFunc(uint32_t a, const std::string& why) {
        if (funcs.count(a) || !im.InText(a)) return;
        if (log) log->push_back({ 'f', a });
        Func& F = funcs[a]; F.why = why;
        queue.push_back(a);
    }
    const Ins* Prev(uint32_t a) {
        for (uint32_t k = 1; k < 16; k++) {
            auto it = insns.find(a - k);
            if (it != insns.end() && it->first + it->second.d.len == a) return &it->second;
        }
        return nullptr;
    }
    static x86::Reg Low8(x86::Reg r) {
        switch (r) { case x86::EAX: return x86::AL; case x86::EBX: return x86::BL; case x86::ECX: return x86::CL; case x86::EDX: return x86::DL; default: return x86::R_NONE; }
    }
    // MSVC: cmp r, N ; ja default ; [movzx/mov r8, byte [r + idx]] ; jmp [r*4 + table]
    // (analyze.py reads Capstone's text of the operands; the same rules on the operands)
    bool TableBound(const Ins& jt, bool& haveN, uint32_t& n, bool& haveIdx, uint32_t& idx) {
        haveN = false; haveIdx = false;
        // regs: names compared as text in analyze.py; here registers, plus "reg*scale" sources
        struct Want { x86::Reg r; int scale; };     // scale 0: a plain register
        std::vector<Want> regs = { { jt.d.op[0].index, 0 } };
        if (Low8(jt.d.op[0].index)) regs.push_back({ Low8(jt.d.op[0].index), 0 });
        uint32_t a = jt.d.addr;
        for (int s = 0; s < 8; s++) {
            const Ins* p = Prev(a);
            if (!p) break;
            a = p->d.addr;
            const x86::Insn& d = p->d;
            // the first operand as Capstone writes it, if it is a register
            if (!(d.nops >= 1 && d.op[0].type == x86::OP_REG)) continue;
            bool in = false;
            for (auto& w : regs) if (w.scale == 0 && w.r == d.op[0].reg) in = true;
            if (!in) continue;
            const char* m = d.mn;
            if ((!strcmp(m, "movzx") || !strcmp(m, "mov")) && d.nops == 2 && d.op[1].type == x86::OP_MEM && d.op[1].size == 1 && !d.op[1].seg && !haveIdx) {
                // Capstone writes "byte ptr [base + index*s + disp]": with a '+' in it, the last
                // part must be the (positive) displacement, else analyze.py gives up on the table
                const x86::Op& o = d.op[1];
                bool plus = (o.base && o.index) || ((o.base || o.index) && o.disp > 0);
                if (plus) {
                    if (o.disp <= 0) return false;
                    haveIdx = true; idx = (uint32_t)o.disp;
                    regs.clear();
                    if (o.base) regs.push_back({ o.base, 0 });
                    else regs.push_back({ o.index, o.scale == 1 ? 0 : (int)o.scale });
                    continue;
                }
            }
            if (!strcmp(m, "cmp") || !strcmp(m, "and")) {
                if (d.nops == 2 && d.op[1].type == x86::OP_IMM) {
                    uint64_t mk = d.op[1].size >= 8 ? ~0ull : ((1ull << (8 * d.op[1].size)) - 1);
                    n = (uint32_t)(((uint64_t)d.op[1].imm & mk) + 1); haveN = true;
                }
                return true;
            }
            if (!strcmp(m, "xor")) continue;
            break;
        }
        return true;
    }

    void Explore(uint32_t f) {
        std::vector<uint32_t> work = { f };
        // (its catch continuations: code of its own that only an exception reaches)
        for (auto r = extraRoots.equal_range(f); r.first != r.second; ++r.first) work.push_back(r.first->second);
        while (!work.empty()) {
            uint32_t b = work.back(); work.pop_back();
            Func& F = funcs[f];
            if (F.blocks.count(b)) continue;
            if (!im.InText(b)) { problems.push_back(P_OUTSIDE); continue; }
            F.blocks.insert(b);
            uint32_t a = b;
            for (;;) {
                const Ins* i = Decode(a);
                if (!i) { problems.push_back(P_UNDECODABLE); break; }
                if (!owner.count(a)) {
                    uint32_t o = a - im.textLo;
                    for (uint32_t k = 0; k < i->d.len; k++) {
                        if (o + k >= start.size()) break;
                        uint32_t st = start[o + k];
                        if (st && st != a) { problems.push_back(P_OVERLAP); break; }
                        if (!st) { start[o + k] = a; if (log) log->push_back({ 'b', o + k }); }
                    }
                    owner[a] = f;
                    if (log) log->push_back({ 'o', a });
                }
                uint32_t nxt = a + i->d.len;
                Kind k = i->kind;
                Func& G = funcs[f];
                if (k == K_RET) { G.rets++; break; }
                if (k == K_STOP) break;
                if (k == K_JCC) { work.push_back(i->tgt); work.push_back(nxt); break; }
                if (k == K_JMP) {
                    if (funcs.count(i->tgt) && i->tgt != f) G.tail.insert(i->tgt);
                    else work.push_back(i->tgt);
                    break;
                }
                if (k == K_JMPI) { if (!im.imports.count(i->tgt)) problems.push_back(P_JMPI); break; }
                if (k == K_JMPR) { problems.push_back(P_JMPR); break; }
                if (k == K_JTAB) {
                    uint32_t t = i->tgt;
                    bool haveN, haveIdx; uint32_t n = 0, idx = 0;
                    Ins copy = *i;
                    // neg index; jmp [index*4 + t]: the table runs downwards from t
                    const Ins* pv = Prev(a);
                    bool back = pv && !strcmp(pv->d.mn, "neg") && pv->d.op[0].type == x86::OP_REG && pv->d.op[0].reg == i->d.op[0].index;
                    if (back) {
                        uint32_t cnt = 0;
                        while (cnt < 64 && im.InText(im.U32(t - 4 * cnt))) cnt++;
                        if (log && !tables.count(t)) log->push_back({ 't', t });
                        Table T; T.count = cnt; T.back = true; T.func = f; T.at = a;
                        tables[t] = T;
                        funcs[f].tables.push_back(t);
                        for (uint32_t j = 0; j < cnt; j++) work.push_back(im.U32(t - 4 * j));
                        break;
                    }
                    if (!TableBound(copy, haveN, n, haveIdx, idx)) { haveN = false; haveIdx = false; }
                    if (!haveN) {
                        n = 0;
                        while (n < 512 && im.InText(im.U32(t + 4 * n))) n++;
                        problems.push_back(P_JTABUNB);
                    }
                    uint32_t cnt = n;
                    if (haveIdx) {
                        uint32_t mx = 0; bool any = false;
                        for (uint32_t j = 0; j < n; j++) { mx = std::max<uint32_t>(mx, im.U8(idx + j)); any = true; }
                        cnt = any ? mx + 1 : 0;
                        if (!any) cnt = 0;     // (max() of nothing: analyze.py would stop; does not happen)
                    }
                    if (log && !tables.count(t)) log->push_back({ 't', t });
                    Table T; T.count = cnt; T.hasIdx = haveIdx; T.idx = idx; T.idxn = haveIdx ? n : 0; T.func = f; T.at = a;
                    tables[t] = T;
                    funcs[f].tables.push_back(t);
                    for (uint32_t j = 0; j < cnt; j++) {
                        uint32_t x = im.U32(t + 4 * j);
                        if (im.InText(x)) work.push_back(x);
                        else problems.push_back(P_JTABBAD);
                    }
                    break;
                }
                if (k == K_CALL) {
                    uint32_t t = i->tgt;
                    AddFunc(t, "call"); funcs[f].calls.insert(t);
                } else if (k == K_CALLI) {
                    auto it = im.imports.find(i->tgt);
                    if (it != im.imports.end() && IsNoReturn(it->second)) break;
                }
                a = nxt;
                if (funcs[f].blocks.count(a)) break;
                if (funcs.count(a) && a != f) { funcs[f].tail.insert(a); break; }
            }
        }
    }

    bool PlausibleStart(uint32_t a) {
        uint8_t b0 = im.U8(a);
        if (b0 == 0x90 || b0 == 0xcc) return false;
        uint32_t lo = im.textLo;
        if (a <= lo) return true;
        uint32_t st = start[a - 1 - lo];
        if (st > 1) {
            const Ins& p = insns.at(st);
            Kind k = p.kind;
            return (k == K_RET || k == K_JMP || k == K_JMPI || k == K_JTAB || k == K_STOP) && st + p.d.len == a;
        }
        if (st == 1) return a % 4 == 0;
        uint8_t b[5]; for (int k = 0; k < 5; k++) b[k] = im.U8(a - 5 + k);
        if (b[4] == 0xcc || b[4] == 0x90 || b[4] == 0xc3) return true;
        if (b[2] == 0xc2 || b[0] == 0xe9 || b[3] == 0xeb) return true;
        return false;
    }

    bool Trial(uint32_t a, const std::string& why) {
        if (funcs.count(a) || !im.InText(a) || noFunc.count(a)) return false;
        if (start[a - im.textLo]) return false;
        if (!PlausibleStart(a)) return false;
        std::vector<Undo> L; log = &L;
        size_t np = problems.size();
        AddFunc(a, why);
        while (!queue.empty()) { uint32_t f = queue.front(); queue.pop_front(); Explore(f); }
        bool bad = false;
        for (size_t k = np; k < problems.size(); k++) if (BadKind(problems[k])) bad = true;
        if (bad) {
            for (size_t k = L.size(); k-- > 0;) {
                const Undo& u = L[k];
                if (u.k == 'b') start[u.v] = 0;
                else if (u.k == 'o') owner.erase(u.v);
                else if (u.k == 'f') funcs.erase(u.v);
                else if (u.k == 't') tables.erase(u.v);
            }
            problems.resize(np);
        }
        log = nullptr;
        return !bad;
    }

    bool InTable(uint32_t va) {
        for (auto& t : tables) if (t.second.Lo(t.first) <= va && va < t.second.Lo(t.first) + 4 * t.second.count) return true;
        return false;
    }

    void Run(void (*progress)(const char*)) {
        AddFunc(im.entry, "entry");
        while (!queue.empty()) { uint32_t f = queue.front(); queue.pop_front(); Explore(f); }
        for (;;) {
            int added = 0;
            for (auto& s : im.sections) {
                if (s.name == ".text") continue;
                uint32_t lo = s.va, hi = lo + s.vsize;
                for (uint32_t va = lo; va + 3 < hi; va += 4) {
                    uint32_t v = im.U32(va);
                    if (im.InText(v) && !InTable(va) && !noData.count(v) && Trial(v, "data")) added++;
                }
            }
            std::vector<uint32_t> addrs; addrs.reserve(insns.size());
            for (auto& p : insns) addrs.push_back(p.first);
            std::sort(addrs.begin(), addrs.end());
            for (uint32_t a : addrs) {
                const Ins& i = insns.at(a);
                if (!owner.count(a) || i.kind != K_OP) continue;
                if (strcmp(i.d.mn, "push") && strcmp(i.d.mn, "mov")) continue;
                if (!i.d.nops) continue;
                const x86::Op& o = i.d.op[i.d.nops - 1];
                if (o.type != x86::OP_IMM) continue;
                uint64_t mk = o.size >= 8 ? ~0ull : ((1ull << (8 * o.size)) - 1);
                uint64_t v = (uint64_t)o.imm & mk;
                if (v <= 9) continue;                      // (Capstone writes these as decimals: "0x" not there)
                if (im.InText((uint32_t)v) && v == (uint32_t)v && Trial((uint32_t)v, "imm")) added++;
            }
            if (progress) progress("analysis pass");
            if (!added) break;
        }
        uint32_t lo = im.textLo;
        for (uint32_t a = lo; a < im.textHi; a += 16) {
            if (start[a - lo]) continue;
            uint8_t b = im.U8(a);
            if (b == 0xcc || b == 0x90 || b == 0x00) continue;
            uint8_t pb = a > lo ? im.U8(a - 1) : 0xcc;
            uint32_t prevEnd = a > lo ? start[a - 1 - lo] : 0;
            if (prevEnd == 1) prevEnd = 0;
            bool ok = pb == 0xcc || pb == 0x90;
            if (!ok && prevEnd) { Kind k = insns.at(prevEnd).kind; ok = k == K_RET || k == K_JMP || k == K_JMPI || k == K_JTAB || k == K_STOP; }
            if (ok) Trial(a, "gap");
        }
    }
};
}  // namespace

void Analyze(const Image& im, Analysis& out, void (*progress)(const char*)) {
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    std::set<uint32_t> noData;
    std::multimap<uint32_t, uint32_t> extraRoots; std::set<uint32_t> noFunc;
    for (int run = 0; run < 8; run++) {
        Analyzer A(im, ranges);
        A.noData = noData; A.extraRoots = extraRoots; A.noFunc = noFunc;
        A.Run(progress);
        // catch continuations: MSVC's catch block (a funclet) ends "mov eax, continuation; ret",
        // the continuation being code of the function the try is in, often reached by nothing but
        // the exception (taken for a function of its own, a catch there went on in the wrong
        // place). Found from the function's exception data: its prologue pushes its handler, a
        // thunk "mov eax, FuncInfo; jmp __CxxFrameHandler"; the FuncInfo's try blocks list their
        // catch blocks; each catch block's "mov eax, X; ret" gives a continuation X
        size_t hadRoots = extraRoots.size();
        for (auto& p : A.insns) {
            auto ow = A.owner.find(p.first);
            if (ow == A.owner.end() || p.second.kind != K_OP) continue;
            const x86::Insn& d = p.second.d;
            if (strcmp(d.mn, "push") || d.nops != 1 || d.op[0].type != x86::OP_IMM) continue;
            uint32_t thunk = (uint32_t)d.op[0].imm;
            if (!im.InText(thunk) || !im.InText(thunk + 10) || im.U8(thunk) != 0xB8 || im.U8(thunk + 5) != 0xE9) continue;
            uint32_t fi = im.U32(thunk + 1);
            bool inData = false;
            for (auto& sec : im.sections) if (sec.name != ".text" && fi >= sec.va && fi + 20 <= sec.va + sec.vsize) inData = true;
            if (!inData || (im.U32(fi) & ~0xfu) != 0x19930520u) continue;
            uint32_t ntry = im.U32(fi + 12), tmap = im.U32(fi + 16);
            if (ntry > 256) continue;
            uint32_t parent = ow->second;
            for (uint32_t t = 0; t < ntry; t++) {
                uint32_t nc = im.U32(tmap + 20 * t + 12), harr = im.U32(tmap + 20 * t + 16);
                if (nc > 64) continue;
                for (uint32_t h = 0; h < nc; h++) {
                    uint32_t handler = im.U32(harr + 16 * h + 12);
                    if (!im.InText(handler)) continue;
                    // the catch block's code, straight on and by its jumps (as decoded), up to its rets
                    std::vector<uint32_t> work = { handler }; std::set<uint32_t> seen;
                    while (!work.empty() && seen.size() < 4096) {
                        uint32_t a = work.back(); work.pop_back();
                        for (int k = 0; k < 4096 && im.InText(a) && seen.insert(a).second; k++) {
                            auto q = A.insns.find(a);
                            if (q == A.insns.end()) break;
                            const Ins& in = q->second;
                            if (in.kind == K_RET || in.kind == K_STOP || in.kind == K_JMPI || in.kind == K_JMPR || in.kind == K_JTAB) break;
                            if (in.kind == K_JCC) { work.push_back(in.tgt); }
                            if (in.kind == K_JMP) { work.push_back(in.tgt); break; }
                            uint32_t nx = a + in.d.len;
                            if (!strcmp(in.d.mn, "mov") && in.d.nops == 2 && in.d.op[0].type == x86::OP_REG && in.d.op[0].reg == x86::EAX &&
                                in.d.op[1].type == x86::OP_IMM) {
                                auto r = A.insns.find(nx);
                                uint32_t x = (uint32_t)in.d.op[1].imm;
                                if (r != A.insns.end() && r->second.kind == K_RET && im.InText(x)) {
                                    auto o2 = A.owner.find(x);
                                    if (o2 == A.owner.end() || o2->second != parent) {
                                        bool have = false;
                                        for (auto e = extraRoots.equal_range(parent); e.first != e.second; ++e.first) if (e.first->second == x) have = true;
                                        if (!have) { extraRoots.insert({ parent, x }); noFunc.insert(x); }
                                    }
                                }
                            }
                            a = nx;
                        }
                    }
                }
            }
        }
        if (extraRoots.size() != hadRoots && run < 7) {
            if (progress) progress("analysis: again, with the catch continuations in their functions");
            continue;
        }
        // a function taken only at a word of the data that lies over an address an instruction
        // pushes or moves (a function there, kept out by it): that word was a number, not an
        // address; again without it (Eagle Watch: 006e6f69 over the atexit thunk at 006e6f60)
        size_t had = noData.size();
        for (auto& p : A.insns) {
            if (!A.owner.count(p.first) || p.second.kind != K_OP) continue;
            const x86::Insn& d = p.second.d;
            if ((strcmp(d.mn, "push") && strcmp(d.mn, "mov")) || !d.nops) continue;
            const x86::Op& o = d.op[d.nops - 1];
            if (o.type != x86::OP_IMM) continue;
            uint64_t mk = o.size >= 8 ? ~0ull : ((1ull << (8 * o.size)) - 1);
            uint32_t v = (uint32_t)((uint64_t)o.imm & mk);
            if (v <= 9 || !im.InText(v) || A.funcs.count(v) || A.owner.count(v)) continue;
            // (its first instructions, as decoded when it was tried: one of them over such a function's start)
            uint32_t a = v;
            for (int k = 0; k < 16; k++) {
                auto q = A.insns.find(a);
                if (q == A.insns.end() || !q->second.d.len) break;
                for (uint32_t f = a + 1; f < a + q->second.d.len; f++) {
                    auto F = A.funcs.find(f);
                    if (F != A.funcs.end() && F->second.why == "data") noData.insert(f);
                }
                Kind kd = q->second.kind;
                if (kd == K_RET || kd == K_JMP || kd == K_JMPI || kd == K_JTAB || kd == K_STOP) break;
                a += q->second.d.len;
            }
        }
        if (noData.size() != had && run < 7) {
            if (progress) progress("analysis: again, without numbers taken for code");
            continue;
        }
        std::set<std::pair<uint32_t, uint32_t>> nr;
        for (auto& t : A.tables) {
            nr.insert({ t.second.Lo(t.first), t.second.Lo(t.first) + 4 * t.second.count });
            if (t.second.hasIdx) nr.insert({ t.second.idx, t.second.idx + t.second.idxn });
        }
        std::vector<std::pair<uint32_t, uint32_t>> nv(nr.begin(), nr.end());
        out.runs = run + 1;
        if (nv == ranges || run == 7) {
            // inner entries: code addresses in instructions' immediates or in the data that are an
            // instruction of a function, not its start
            auto note = [&](uint32_t v) {
                if (!im.InText(v) || A.funcs.count(v)) return;
                auto o = A.owner.find(v);
                if (o != A.owner.end()) out.inner[v] = o->second;
            };
            for (auto& p : A.insns) {
                if (!A.owner.count(p.first) || p.second.kind != K_OP) continue;
                const x86::Insn& d = p.second.d;
                if ((strcmp(d.mn, "push") && strcmp(d.mn, "mov")) || !d.nops) continue;
                const x86::Op& o = d.op[d.nops - 1];
                if (o.type != x86::OP_IMM) continue;
                uint64_t mk = o.size >= 8 ? ~0ull : ((1ull << (8 * o.size)) - 1);
                note((uint32_t)((uint64_t)o.imm & mk));
            }
            for (auto& sec : im.sections) {
                if (sec.name == ".text") continue;
                for (uint32_t va = sec.va; va + 3 < sec.va + sec.vsize; va += 4) {
                    bool inTable = false;
                    for (auto& t : A.tables) if (t.second.Lo(t.first) <= va && va < t.second.Lo(t.first) + 4 * t.second.count) { inTable = true; break; }
                    if (!inTable) note(im.U32(va));
                }
            }
            out.funcs = std::move(A.funcs); out.tables = std::move(A.tables); out.instructions = A.insns.size();
            return;
        }
        std::set<std::pair<uint32_t, uint32_t>> u(ranges.begin(), ranges.end());
        u.insert(nv.begin(), nv.end());
        ranges.assign(u.begin(), u.end());
        if (progress) progress("analysis: again, with the jump tables found");
    }
}

}  // namespace rc
