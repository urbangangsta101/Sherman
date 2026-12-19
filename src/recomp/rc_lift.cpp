// Sherman - Stage 3: the lifter (see rc_lift.h). A line-for-line port of tools/recomp/lift.py and
// gen.py: the strings it writes are the same, so that the C both produce is identical.
#include "rc_lift.h"
#include <algorithm>
#include <cstdarg>
#include <cctype>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rc {
namespace {

using x86::Op;
using std::string;

enum : uint32_t { CF = 1, PF = 2, AF = 4, ZF = 8, SF = 16, OF = 32, ALLF = 63 };

string S(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof buf) return string(buf, n > 0 ? n : 0);
    string r(n + 1, '\0');
    va_start(ap, fmt); vsnprintf(&r[0], n + 1, fmt, ap); va_end(ap);
    r.resize(n);
    return r;
}

struct Cond { const char* cc; uint32_t flags; const char* expr; };
const Cond kCond[] = {
    { "o", OF, "of" }, { "no", OF, "!of" },
    { "b", CF, "cf" }, { "ae", CF, "!cf" }, { "c", CF, "cf" }, { "nc", CF, "!cf" }, { "nae", CF, "cf" }, { "nb", CF, "!cf" },
    { "e", ZF, "zf" }, { "ne", ZF, "!zf" }, { "z", ZF, "zf" }, { "nz", ZF, "!zf" },
    { "be", CF | ZF, "(cf|zf)" }, { "a", CF | ZF, "!(cf|zf)" }, { "na", CF | ZF, "(cf|zf)" }, { "nbe", CF | ZF, "!(cf|zf)" },
    { "s", SF, "sf" }, { "ns", SF, "!sf" },
    { "p", PF, "pf" }, { "np", PF, "!pf" }, { "pe", PF, "pf" }, { "po", PF, "!pf" },
    { "l", SF | OF, "(sf!=of)" }, { "ge", SF | OF, "(sf==of)" }, { "nge", SF | OF, "(sf!=of)" }, { "nl", SF | OF, "(sf==of)" },
    { "le", ZF | SF | OF, "(zf||sf!=of)" }, { "g", ZF | SF | OF, "(!zf&&sf==of)" }, { "ng", ZF | SF | OF, "(zf||sf!=of)" }, { "nle", ZF | SF | OF, "(!zf&&sf==of)" },
};
const Cond* FindCond(const char* s) {
    for (auto& c : kCond) if (!strcmp(c.cc, s)) return &c;
    return nullptr;
}
bool StartsWith(const char* s, const char* p) { return !strncmp(s, p, strlen(p)); }

const char* Mask(int size) { return size == 1 ? "0xffu" : size == 2 ? "0xffffu" : "0xffffffffu"; }
int SignBit(int size) { return size == 1 ? 7 : size == 2 ? 15 : 31; }
const char* SType(int size) { return size == 1 ? "int8_t" : size == 2 ? "int16_t" : "int32_t"; }
uint64_t MaskOf(int size) { return size >= 8 ? ~0ull : ((1ull << (8 * size)) - 1); }

struct Unsupported { string what; };

struct Flags3 { uint32_t use, def, maybe; };
Flags3 FlagsUseDef(const x86::Insn& i) {
    const char* m = i.mn;
    const Cond* c;
    if (m[0] == 'j' && (c = FindCond(m + 1)) && strcmp(m, "jmp")) return { c->flags, 0, 0 };
    if (StartsWith(m, "set") && (c = FindCond(m + 3))) return { c->flags, 0, 0 };
    auto in = [&](std::initializer_list<const char*> l) { for (auto x : l) if (!strcmp(m, x)) return true; return false; };
    if (in({ "add", "sub", "cmp", "neg", "xadd" })) return { 0, ALLF, 0 };
    if (in({ "adc", "sbb" })) return { CF, ALLF, 0 };
    if (in({ "inc", "dec" })) return { 0, ALLF & ~CF, 0 };
    if (in({ "and", "or", "xor", "test" })) return { 0, ALLF, 0 };
    if (in({ "shl", "sal", "shr", "sar", "shld", "shrd" })) {
        const Op& o = i.op[i.nops - 1];
        if (o.type == x86::OP_IMM && (o.imm & 31)) return { 0, ALLF, 0 };
        if (o.type == x86::OP_IMM) return { 0, 0, 0 };
        return { ALLF, 0, ALLF };
    }
    if (in({ "rol", "ror" })) {
        const Op& o = i.op[i.nops - 1];
        if (o.type == x86::OP_IMM && (o.imm & 31)) return { 0, CF | OF, 0 };
        return { CF | OF, 0, CF | OF };
    }
    if (in({ "rcl", "rcr" })) return { CF | OF, CF | OF, 0 };
    if (in({ "imul", "mul" })) return { 0, ALLF, 0 };
    if (in({ "div", "idiv" })) return { 0, ALLF, 0 };
    if (in({ "lahf", "pushfd", "pushf" })) return { ALLF, 0, 0 };
    if (in({ "sahf" })) return { 0, CF | PF | AF | ZF | SF, 0 };
    if (in({ "popfd", "popf" })) return { 0, ALLF, 0 };
    if (in({ "scasb", "scasw", "scasd", "cmpsb", "cmpsw", "cmpsd" })) return { 0, ALLF, ALLF };
    if (in({ "bt", "bts", "btr", "btc" })) return { 0, CF, 0 };
    if (in({ "call" })) return { 0, ALLF, 0 };
    if (in({ "cmc" })) return { CF, CF, 0 };
    if (in({ "clc", "stc" })) return { 0, CF, 0 };
    if (StartsWith(m, "cmov")) { c = FindCond(m + 4); return { c ? c->flags : 0, 0, 0 }; }
    if (in({ "loop", "jecxz" })) return { 0, 0, 0 };
    if (in({ "loope", "loopne", "loopz", "loopnz" })) return { ZF, 0, 0 };
    return { 0, 0, 0 };
}

bool IsR32(const char* r) {
    static const char* const k[] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
    for (auto x : k) if (!strcmp(r, x)) return true;
    return false;
}
bool Is16(const char* r) {
    static const char* const k[] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" };
    for (auto x : k) if (!strcmp(r, x)) return true;
    return false;
}
bool IsLo8(const char* r) { return !strcmp(r, "al") || !strcmp(r, "cl") || !strcmp(r, "dl") || !strcmp(r, "bl"); }
bool IsHi8(const char* r) { return !strcmp(r, "ah") || !strcmp(r, "ch") || !strcmp(r, "dh") || !strcmp(r, "bh"); }

string RegRead(const char* r) {
    if (IsR32(r)) return r;
    if (Is16(r)) return S("(e%s & 0xffffu)", r);
    if (IsLo8(r)) return S("(e%cx & 0xffu)", r[0]);
    if (IsHi8(r)) return S("((e%cx >> 8) & 0xffu)", r[0]);
    throw Unsupported{ string("register ") + r };
}
string RegWrite(const char* r, const string& v) {
    const char* x = v.c_str();
    if (IsR32(r)) return S("%s = %s;", r, x);
    if (Is16(r)) return S("e%s = (e%s & 0xffff0000u) | ((%s) & 0xffffu);", r, r, x);
    if (IsLo8(r)) return S("e%cx = (e%cx & 0xffffff00u) | ((%s) & 0xffu);", r[0], r[0], x);
    if (IsHi8(r)) return S("e%cx = (e%cx & 0xffff00ffu) | (((%s) & 0xffu) << 8);", r[0], r[0], x);
    throw Unsupported{ string("register ") + r };
}

bool IsTerminator(Kind k) { return k == K_RET || k == K_STOP || k == K_JMP || k == K_JMPI || k == K_JTAB || k == K_JMPR; }

struct Lifter {
    const Image& im;
    uint32_t entry;
    const Func& F;
    const std::map<uint32_t, Func>& funcs;
    const std::map<uint32_t, Table>& tables;
    const std::unordered_set<uint32_t>* callable = nullptr;
    const std::set<uint32_t>* redirect = nullptr;

    std::map<uint32_t, Ins> insns;
    std::vector<uint32_t> order;
    std::unordered_map<uint32_t, uint32_t> liveOut, liveIn;
    std::unordered_set<uint32_t> labels;
    bool fast = false;
    // a comparison (cmp/test) whose flags only the next instruction (a conditional jump) reads:
    // that jump tests its operands itself
    std::unordered_set<uint32_t> fused;
    struct Pending { bool on = false, test = false; int size = 4; string x, y; } pend;
    std::vector<uint32_t> tries;     // places inside this function a catch may continue at (RcTry)
    // (fast) every place in this function any of its jump tables names: an indirect jump in it may
    // go to any of them (MSVC's memcpy indexes one table from another's address, with a negative index)
    std::set<uint32_t> tableTargets;
    std::vector<string>* out = nullptr;
    bool decodeFailed = false;

    Lifter(const Image& i, uint32_t e, const Func& f, const std::map<uint32_t, Func>& fs, const std::map<uint32_t, Table>& ts)
        : im(i), entry(e), F(f), funcs(fs), tables(ts) {}

    bool OtherFunc(uint32_t a) const { return a != entry && funcs.count(a); }
    bool In(uint32_t a) const { return insns.count(a) != 0; }
    bool NoRetCall(const Ins& i) const {
        if (i.kind != K_CALLI) return false;
        auto it = im.imports.find(i.tgt);
        return it != im.imports.end() && IsNoReturn(it->second);
    }

    void Collect() {
        for (uint32_t b : F.blocks) {
            uint32_t a = b;
            while (!insns.count(a)) {
                Ins in;
                if (!im.InText(a) || !x86::Decode(im.At(a), std::min<size_t>(16, im.Avail(a)), a, in.d)) { decodeFailed = true; break; }
                in.kind = KindOf(in.d, &in.tgt);
                insns[a] = in;
                if (IsTerminator(in.kind)) break;
                if (NoRetCall(in)) break;
                a += in.d.len;
                if (a != b && funcs.count(a) && a != entry) break;
            }
        }
        order.clear();
        for (auto& p : insns) order.push_back(p.first);
        tableTargets.clear();
        if (fast) for (auto& p : insns) if (p.second.kind == K_JTAB) for (uint32_t t : JtabTargets(p.second)) if (In(t) && !OtherFunc(t)) tableTargets.insert(t);
    }

    std::vector<uint32_t> JtabTargets(const Ins& i) const {
        std::vector<uint32_t> r;
        auto it = tables.find((uint32_t)i.d.op[0].disp);
        if (it != tables.end()) for (uint32_t k = 0; k < it->second.count; k++) r.push_back(im.U32(it->second.Entry(it->first, k)));
        return r;
    }

    std::vector<uint32_t> Successors(uint32_t a) const {
        const Ins& i = insns.at(a);
        uint32_t n = a + i.d.len;
        Kind k = i.kind;
        std::vector<uint32_t> r;
        if (fast && (k == K_JTAB || k == K_JMPR)) {
            std::set<uint32_t> all(tableTargets);
            if (k == K_JTAB) for (uint32_t t : JtabTargets(i)) if (In(t)) all.insert(t);
            r.assign(all.begin(), all.end());
            return r;
        }
        if (k == K_RET || k == K_STOP || k == K_JMPI || k == K_JMPR) return r;
        if (k == K_JMP) { uint32_t t = (uint32_t)i.d.op[0].imm; if (In(t) && !OtherFunc(t)) r.push_back(t); return r; }
        if (k == K_JTAB) { for (uint32_t t : JtabTargets(i)) if (In(t)) r.push_back(t); return r; }
        if (k == K_JCC) { uint32_t t = (uint32_t)i.d.op[0].imm; if (In(t)) r.push_back(t); if (In(n)) r.push_back(n); return r; }
        if (NoRetCall(i)) return r;
        if (In(n) && !OtherFunc(n)) r.push_back(n);
        return r;
    }

    void Liveness() {
        size_t N = order.size();
        std::unordered_map<uint32_t, int> idx; idx.reserve(N * 2);
        for (size_t k = 0; k < N; k++) idx[order[k]] = (int)k;
        std::vector<uint32_t> use(N), dfn(N), live(N, 0);
        std::vector<std::vector<int>> succ(N);
        for (size_t k = 0; k < N; k++) {
            Flags3 f = FlagsUseDef(insns.at(order[k]).d);
            use[k] = f.use | f.maybe; dfn[k] = f.def & ~f.maybe;
            for (uint32_t s : Successors(order[k])) succ[k].push_back(idx.at(s));
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t k = N; k-- > 0;) {
                uint32_t o = 0;
                for (int s : succ[k]) o |= live[s];
                uint32_t li = use[k] | (o & ~dfn[k]);
                if (li != live[k]) { live[k] = li; changed = true; }
            }
        }
        liveOut.clear(); liveOut.reserve(N * 2); liveIn.clear(); liveIn.reserve(N * 2);
        for (size_t k = 0; k < N; k++) {
            uint32_t o = 0;
            for (int s : succ[k]) o |= live[s];
            liveOut[order[k]] = o;
            liveIn[order[k]] = live[k];
        }
    }

    // ------------------------------------------------ operands
    string Ea(const x86::Insn& i, const Op& o) const {
        string parts;
        int np = 0;
        auto add = [&](const string& s) { if (np++) parts += " + "; parts += s; };
        if (o.base) add(x86::RegName(o.base));
        if (o.index) {
            const char* r = x86::RegName(o.index);
            add(o.scale == 1 ? string(r) : S("%s*%du", r, o.scale));
        }
        uint32_t d = (uint32_t)o.disp;
        if (d || !np) add(S("0x%xu", d));
        string e = "(uint32_t)(" + parts + ")";
        if (o.seg == x86::FS) e = "rc_fsbase(c) + " + e;
        else if (o.seg && o.seg != x86::DS && o.seg != x86::ES && o.seg != x86::SS)
            throw Unsupported{ string("segment ") + x86::RegName(o.seg) };
        (void)i;
        return e;
    }
    string Rd(const x86::Insn& i, const Op& o, int size = 0) const {
        if (!size) size = o.size;
        if (o.type == x86::OP_REG) return RegRead(x86::RegName(o.reg));
        if (o.type == x86::OP_IMM) return S("0x%llxu", (unsigned long long)((uint64_t)o.imm & MaskOf(size)));
        if (o.type == x86::OP_MEM) return S("R%d(%s)", 8 * size, Ea(i, o).c_str());
        throw Unsupported{ "operand" };
    }
    string Wr(const x86::Insn& i, const Op& o, const string& v, int size = 0) const {
        if (!size) size = o.size;
        if (o.type == x86::OP_REG) return RegWrite(x86::RegName(o.reg), v);
        if (o.type == x86::OP_MEM) return S("W%d(%s, %s);", 8 * size, Ea(i, o).c_str(), v.c_str());
        throw Unsupported{ "write operand" };
    }

    // ------------------------------------------------ flags
    // cf pf af zf sf of (nullptr: not given)
    string Fl(uint32_t a, uint32_t want, const string* f[6]) const {
        static const char* const nm[6] = { "cf", "pf", "af", "zf", "sf", "of" };
        uint32_t live = liveOut.at(a) & want;
        string s;
        for (int k = 0; k < 6; k++)
            if (live & (1u << k)) {
                if (!s.empty()) s += ' ';
                s += nm[k]; s += " = "; s += *f[k]; s += ';';
            }
        return s;
    }
    string Fl(uint32_t a, uint32_t want, const string& cf, const string& pf, const string& af, const string& zf, const string& sf, const string& of) const {
        const string* f[6] = { &cf, &pf, &af, &zf, &sf, &of };
        return Fl(a, want, f);
    }
    string AllZero(uint32_t a) const { return Fl(a, ALLF, "0", "0", "0", "0", "0", "0"); }

    string ArithFlags(uint32_t a, bool add, int size, const char* x, const char* y, const char* r, const char* cin) const {
        int sb = SignBit(size);
        string cf, of;
        if (add) {
            cf = cin ? S("((%s < %s) || (%s && %s == %s))", r, x, cin, r, x) : S("(%s < %s)", r, x);
            of = S("((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)", x, r, y, r, sb);
        } else {
            cf = cin ? S("((%s < %s) || (%s && %s == %s))", x, y, cin, x, y) : S("(%s < %s)", x, y);
            of = S("((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)", x, y, x, r, sb);
        }
        return Fl(a, ALLF, cf, S("rc_parity(%s)", r), S("(((%s ^ %s ^ %s) >> 4) & 1)", x, y, r), S("(%s == 0)", r),
                  S("((%s >> %d) & 1)", r, sb), of);
    }
    string LogicFlags(uint32_t a, int size, const char* r) const {
        return Fl(a, ALLF, "0", S("rc_parity(%s)", r), "0", S("(%s == 0)", r), S("((%s >> %d) & 1)", r, SignBit(size)), "0");
    }

    void E(const string& s) { out->push_back(s); }

    string Tail(uint32_t t) const {
        if (callable->count(t)) return S("RCF_%x(c);", t);
        if (funcs.count(t)) return S("rc_call(c, 0x%xu);", t);
        return S("rc_jump(c, 0x%xu);", t);
    }

    // ------------------------------------------------ the function
    string Lift() {
        Collect();
        Liveness();
        for (size_t k = 0; k < order.size(); k++) {
            uint32_t a = order[k];
            const Ins& i = insns.at(a);
            for (uint32_t s : Successors(a)) if (s != a + i.d.len) labels.insert(s);
            uint32_t n = a + i.d.len;
            bool hasNext = k + 1 < order.size();
            if (In(n) && !(hasNext && order[k + 1] == n)) labels.insert(n);
            if (i.kind == K_JTAB) for (uint32_t t : JtabTargets(i)) if (In(t)) labels.insert(t);
        }
        {
            std::vector<uint32_t> t2;
            for (uint32_t t : tries) if (In(t) && t != entry) { labels.insert(t); t2.push_back(t); }
            tries.swap(t2);
        }
        if (fast) FindFused();
        // each instruction's C (lines), then the copies of the registers filled in
        std::vector<std::vector<string>> code(order.size());
        string pre;
        if (order[0] != entry) { labels.insert(entry); pre = S("goto L_%x;", entry); }
        for (size_t k = 0; k < order.size(); k++) {
            uint32_t a = order[k];
            const Ins& i = insns.at(a);
            // the x87 locals go back before anything but x87 code, and at a label
            if (fc.active && (labels.count(a) || !(i.d.mn[0] == 'f' && FpCacheable(i.d.mn)))) { out = &code[k - 1]; FpFlush(); }
            out = &code[k];
            try {
                One(a, i);
            } catch (const Unsupported& u) {
                code[k].push_back(S("rc_unsupported(c, 0x%xu, \"%s: %s\"); return;", a, i.d.mn, u.what.c_str()));
                fc.active = false;
            }
            uint32_t n = a + i.d.len;
            if (!IsTerminator(i.kind) && !NoRetCall(i)) {
                bool nxtIsN = k + 1 < order.size() && order[k + 1] == n;
                if (!nxtIsN || OtherFunc(n)) {
                    FpFlush();
                    if (In(n) && !OtherFunc(n)) code[k].push_back(S("goto L_%x;", n));
                    else code[k].push_back("SAVE; " + Tail(n) + " return;");
                }
            }
        }
        if (fc.active) { out = &code[order.size() - 1]; FpFlush(); }
        string head;
        if (fast) {
            head = Registers(code);
            if (fpVars) {
                head += "\n    uint32_t ft; fp_t";
                for (int v = 0; v < fpVars; v++) head += S("%s x%d", v ? "," : "", v);
                head += ";";
            }
        } else head = "    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi;\n"
                    "    uint32_t cf = 0, pf = 0, af = 0, zf = 0, sf = 0, of = 0; uint32_t t0, t1, t2; uint64_t q0; (void)t0; (void)t1; (void)t2; (void)q0;\n"
                    "    (void)cf; (void)pf; (void)af; (void)zf; (void)sf; (void)of;";
        if (!tries.empty()) {
            // a catch's continuation comes back here (rc_jump), with the registers in c
            head += "\n    RcTry tr;\n    if (rt->sj(tr.jb)) {\n        eax = c->eax; ecx = c->ecx; edx = c->edx; ebx = c->ebx; esp = c->esp; ebp = c->ebp; esi = c->esi; edi = c->edi;\n"
                    "        cf = pf = af = zf = sf = of = 0;\n        switch (tr.target) {";
            for (uint32_t t : tries) head += S(" case 0x%xu: goto L_%x;", t, t);
            head += S(" default: rt->unsupported(c, 0x%xu, \"a continuation it has no place for\"); return; }\n    }\n    rt->try_push(c, &tr, 0x%xu);", entry, entry);
            for (auto& v : code) for (auto& l : v) {
                string r; size_t p = 0, q;
                while ((q = l.find("return;", p)) != string::npos) { r += l.substr(p, q - p); r += "{ rt->try_pop(&tr); return; }"; p = q + 7; }
                r += l.substr(p);
                l = r;
            }
        }
        string txt = S("static void RCF_%x(RcCpu* c) {\n", entry) + head;
        if (!pre.empty()) { txt += "\n    "; txt += pre; }
        for (size_t k = 0; k < order.size(); k++) {
            if (labels.count(order[k])) { txt += "\n    "; txt += S("L_%x:;", order[k]); }
            for (auto& l : code[k]) { txt += "\n    "; txt += l; }
        }
        txt += "\n}\n";
        if (fast) HostRegisters(txt);
        return txt;
    }

    // ------------------------------------------------ host registers (fast): Sherman's TinyCC
    // keeps up to three "register" variables in ebx, esi and edi instead of the function's frame
    // (third_party/tinycc/sherman-regvars.patch): the CPU state's pointer c, used by every copy
    // of a register, and the two of the game's registers the function names most (one whose
    // address is taken, for rc_movs, stays in the frame)
    static void HostRegisters(string& txt) {
        static const char* const names[NREG] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
        const string decl = "    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;";
        size_t d = txt.find(decl);
        size_t sig = txt.find("(RcCpu* c) {\n");
        if (d == string::npos || sig == string::npos || sig > d) return;
        int count[NREG] = { 0 }; bool addr[NREG] = { false };
        for (size_t i = d + decl.size(); i < txt.size();) {
            char ch = txt[i];
            if (isalpha((unsigned char)ch) || ch == '_') {
                size_t j = i; while (j < txt.size() && (isalnum((unsigned char)txt[j]) || txt[j] == '_')) j++;
                int r = RegIndex(txt.data() + i, j - i);
                if (r >= 0) { count[r]++; if (i > 0 && txt[i - 1] == '&') addr[r] = true; }
                i = j;
            } else i++;
        }
        int pick[2] = { -1, -1 };
        for (int k = 0; k < 2; k++)
            for (int r = 0; r < NREG; r++)
                if (!addr[r] && r != pick[0] && count[r] > 2 && (pick[k] < 0 || count[r] > count[pick[k]])) pick[k] = r;
        string regs, rest;
        for (int r = 0; r < NREG; r++) {
            string& to = (r == pick[0] || r == pick[1]) ? regs : rest;
            if (!to.empty()) to += ", ";
            to += names[r];
        }
        string nd = "    register RcCpu* c;";
        if (!regs.empty()) nd += " register uint32_t " + regs + ";";
        nd += " uint32_t " + rest + ";";
        txt.replace(d, decl.size(), nd);
        size_t eol = txt.find('\n', d);
        txt.insert(eol, "\n    c = c_;");
        txt.replace(sig, 13, "(RcCpu* c_) {\n");
    }

    // ------------------------------------------------ the registers (fast): copied from the CPU
    // state at entry and after a call only where a later instruction reads them, and to it before
    // a call or a return only where they may have changed since. Worked out from each
    // instruction's own C: every mention of a register reads it, except one assigned as a whole
    // statement of its own ("eax = ...;" at the top of the instruction's code, which always runs:
    // that writes it); a mention that may write it ("eax = " inside a block, "&esi", "ecx--",
    // "esp -= 4") reads and writes it. Anything unclear is taken as a read, which only costs a copy.
    enum { NREG = 8 };
    struct Ev { char k; uint8_t r; };      // u read, k written (all of it, always), d may write, S save+call, L load, R save+exit
    static int RegIndex(const char* p, size_t n) {
        static const char* const names[NREG] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
        if (n != 3) return -1;
        for (int r = 0; r < NREG; r++) if (!memcmp(p, names[r], 3)) return r;
        return -1;
    }
    static void Events(const string& t, std::vector<Ev>& ev) {
        int brace = 0, paren = 0;
        bool stmtStart = true;
        int pendingKill = -1;
        size_t n = t.size();
        for (size_t i = 0; i < n;) {
            char ch = t[i];
            if (ch == '"') { size_t j = i + 1; while (j < n && t[j] != '"') { if (t[j] == '\\') j++; j++; } i = j + 1; stmtStart = false; continue; }
            if (ch == '/' && i + 1 < n && t[i + 1] == '*') { size_t j = t.find("*/", i + 2); i = j == string::npos ? n : j + 2; continue; }
            if (isalpha((unsigned char)ch) || ch == '_') {
                size_t j = i; while (j < n && (isalnum((unsigned char)t[j]) || t[j] == '_')) j++;
                bool member = i >= 2 && t[i - 1] == '>' && t[i - 2] == '-';
                if (!member && i >= 1 && t[i - 1] == '.') member = true;
                int r = member ? -1 : RegIndex(&t[i], j - i);
                if (j - i == 4 && !t.compare(i, 4, "SAVE")) {
                    // a call's (SAVE; ...; LOAD;) or an exit's (SAVE; ...; return;)
                    size_t l = t.find("LOAD", j), rt = t.find("return", j);
                    ev.push_back({ (l != string::npos && (rt == string::npos || l < rt)) ? 'S' : 'R', 0 });
                } else if (j - i == 4 && !t.compare(i, 4, "LOAD")) {
                    ev.push_back({ 'L', 0 });
                } else if (r >= 0) {
                    size_t q = j; while (q < n && t[q] == ' ') q++;
                    bool assign = q < n && t[q] == '=' && (q + 1 >= n || t[q + 1] != '=');
                    bool compound = q + 1 < n && t[q + 1] == '=' && strchr("+-*/|&^%", t[q]) && t[q] != 0;
                    if (q + 2 < n && (t[q] == '<' || t[q] == '>') && t[q + 1] == t[q] && t[q + 2] == '=') compound = true;
                    bool incdec = (q + 1 < n && (t[q] == '+' || t[q] == '-') && t[q + 1] == t[q]) ||
                                  (i >= 2 && (t[i - 1] == '+' || t[i - 1] == '-') && t[i - 2] == t[i - 1]);
                    bool addr = i >= 1 && t[i - 1] == '&' && !(i >= 2 && t[i - 2] == '&');
                    if (assign && brace == 0 && paren == 0 && stmtStart && pendingKill < 0) pendingKill = r;
                    else if (assign) ev.push_back({ 'd', (uint8_t)r });
                    else if (compound || incdec || addr) { ev.push_back({ 'u', (uint8_t)r }); ev.push_back({ 'd', (uint8_t)r }); }
                    else ev.push_back({ 'u', (uint8_t)r });
                }
                stmtStart = false;
                i = j;
                continue;
            }
            if (ch == '(') paren++;
            else if (ch == ')') paren--;
            else if (ch == '{') { brace++; stmtStart = true; i++; continue; }
            else if (ch == '}') { brace--; stmtStart = true; i++; continue; }
            else if (ch == ';' && paren == 0) {
                if (pendingKill >= 0) { ev.push_back({ 'k', (uint8_t)pendingKill }); pendingKill = -1; }
                stmtStart = true; i++; continue;
            }
            if (ch != ' ' && ch != '\n') stmtStart = false;
            i++;
        }
        if (pendingKill >= 0) ev.push_back({ 'u', (uint8_t)pendingKill });   // (not ended: taken as read)
    }
    string Registers(std::vector<std::vector<string>>& code) {
        static const char* const names[NREG] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
        size_t N = order.size();
        std::unordered_map<uint32_t, int> idx; idx.reserve(N * 2);
        for (size_t k = 0; k < N; k++) idx[order[k]] = (int)k;
        std::vector<string> text(N);
        std::vector<std::vector<Ev>> ev(N);
        std::vector<std::vector<int>> succ(N), pred(N);
        for (size_t k = 0; k < N; k++) {
            for (auto& l : code[k]) { text[k] += l; text[k] += '\n'; }
            Events(text[k], ev[k]);
            for (uint32_t s : Successors(order[k])) { int j = idx.at(s); succ[k].push_back(j); pred[j].push_back((int)k); }
        }
        // may have changed since the last copy to the CPU state (forward)
        std::vector<uint32_t> dIn(N, 0), dOut(N, 0);
        int e0 = idx.at(entry);
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t k = 0; k < N; k++) {
                uint32_t d = 0;
                for (int p : pred[k]) d |= dOut[p];
                dIn[k] = d;
                for (auto& e : ev[k]) {
                    if (e.k == 'k' || e.k == 'd') d |= 1u << e.r;
                    else if (e.k == 'S') d = 0;
                }
                if (d != dOut[k]) { dOut[k] = d; changed = true; }
            }
        }
        // the sets at each save (what may have changed there)
        std::vector<std::vector<uint32_t>> saves(N);
        for (size_t k = 0; k < N; k++) {
            uint32_t d = dIn[k];
            for (auto& e : ev[k]) {
                if (e.k == 'k' || e.k == 'd') d |= 1u << e.r;
                else if (e.k == 'S') { saves[k].push_back(d); d = 0; }
                else if (e.k == 'R') saves[k].push_back(d);
            }
        }
        // read later (backward); a save reads what it copies
        std::vector<uint32_t> lIn(N, 0);
        auto transfer = [&](size_t k, uint32_t live, std::vector<uint32_t>* loads) {
            size_t si = saves[k].size();
            for (size_t q = ev[k].size(); q-- > 0;) {
                const Ev& e = ev[k][q];
                switch (e.k) {
                case 'u': case 'd': live |= 1u << e.r; break;     // (a possible write is no write: still read)
                case 'k': live &= ~(1u << e.r); break;
                case 'S': case 'R': live |= saves[k][--si]; break;
                case 'L': if (loads) loads->push_back(live); live = 0; break;
                }
            }
            return live;
        };
        changed = true;
        while (changed) {
            changed = false;
            for (size_t k = N; k-- > 0;) {
                uint32_t o = 0;
                for (int s2 : succ[k]) o |= lIn[s2];
                uint32_t li = transfer(k, o, nullptr);
                if (li != lIn[k]) { lIn[k] = li; changed = true; }
            }
        }
        // fill in the copies
        auto saveList = [&](uint32_t m) { string r; for (int q = 0; q < NREG; q++) if (m & (1u << q)) r += S("c->%s = %s; ", names[q], names[q]); return r; };
        auto loadList = [&](uint32_t m) { string r; for (int q = 0; q < NREG; q++) if (m & (1u << q)) r += S("%s = c->%s; ", names[q], names[q]); return r; };
        for (size_t k = 0; k < N; k++) {
            uint32_t o = 0;
            for (int s2 : succ[k]) o |= lIn[s2];
            std::vector<uint32_t> loads;
            transfer(k, o, &loads);
            std::reverse(loads.begin(), loads.end());
            size_t si = 0, li = 0;
            for (auto& l : code[k]) {
                string r;
                for (size_t p = 0; p < l.size();) {
                    if (!l.compare(p, 5, "SAVE;")) { r += saveList(si < saves[k].size() ? saves[k][si] : 0xff); si++; p += 5; if (p < l.size() && l[p] == ' ') p++; continue; }
                    if (!l.compare(p, 5, "LOAD;")) { r += loadList(li < loads.size() ? loads[li] : 0xff); li++; p += 5; if (p < l.size() && l[p] == ' ') p++; continue; }
                    r += l[p++];
                }
                l = r;
            }
        }
        // the start: the registers read before written, and the flags likewise
        uint32_t in = lIn[e0];
        string h = "    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi; uint32_t cf, pf, af, zf, sf, of; uint32_t t0, t1, t2; uint64_t q0;";
        string ld = loadList(in);
        if (!ld.empty()) h += "\n    " + ld;
        uint32_t fl = liveIn.at(entry);
        static const char* const fn[6] = { "cf", "pf", "af", "zf", "sf", "of" };
        string fz;
        for (int q = 0; q < 6; q++) if (fl & (1u << q)) fz += S("%s = 0; ", fn[q]);
        if (!fz.empty()) h += "\n    " + fz;
        return h;
    }

    // which comparisons go with their jump (see Pending)
    static const char* FusedCond(bool test, const char* cc) {
        static const char* const cmpOk[] = { "e", "ne", "z", "nz", "b", "c", "nae", "ae", "nb", "nc", "be", "na", "a", "nbe",
                                             "l", "nge", "ge", "nl", "le", "ng", "g", "nle", "s", "ns", nullptr };
        for (int k = 0; cmpOk[k]; k++) if (!strcmp(cc, cmpOk[k])) return cc;
        (void)test;
        return nullptr;
    }
    static int RegFamily(x86::Reg r) {
        if (r >= x86::EAX && r <= x86::EDI) return r - x86::EAX;
        if (r >= x86::AX && r <= x86::DI) return r - x86::AX;
        if (r >= x86::AL && r <= x86::BL) return r - x86::AL;
        if (r >= x86::AH && r <= x86::BH) return r - x86::AH;
        return -1;
    }
    // MSVC often puts a move or two between a comparison and its jump: those may stay between
    // when they set no flags and change nothing the comparison reads
    void FindFused() {
        for (size_t k = 0; k + 1 < order.size(); k++) {
            uint32_t a = order[k];
            const Ins& i = insns.at(a);
            if (strcmp(i.d.mn, "cmp") && strcmp(i.d.mn, "test")) continue;
            if (i.d.nops != 2 || i.d.op[0].size > 4) continue;
            uint32_t regs = 0; bool mem = false;
            for (int q = 0; q < 2; q++) {
                const Op& o = i.d.op[q];
                if (o.type == x86::OP_REG) { int f = RegFamily(o.reg); if (f < 0) { regs = ~0u; break; } regs |= 1u << f; }
                if (o.type == x86::OP_MEM) { mem = true; if (o.base) regs |= 1u << RegFamily(o.base); if (o.index) regs |= 1u << RegFamily(o.index); }
            }
            if (regs == ~0u) continue;
            size_t j = k + 1;
            uint32_t at = a + i.d.len;
            bool ok = true;
            for (int between = 0; ok; between++) {
                if (j >= order.size() || order[j] != at || labels.count(at)) { ok = false; break; }
                const Ins& x = insns.at(at);
                if (x.kind == K_JCC) break;
                if (between >= 3 || (strcmp(x.d.mn, "mov") && strcmp(x.d.mn, "lea")) || x.d.nops != 2) { ok = false; break; }
                const Op& dst = x.d.op[0];
                if (dst.type == x86::OP_REG) { int f = RegFamily(dst.reg); if (f < 0 || (regs & (1u << f))) ok = false; }
                else if (dst.type == x86::OP_MEM) { if (mem) ok = false; }
                else ok = false;
                at += x.d.len; j++;
            }
            if (!ok) continue;
            const Ins& jc = insns.at(at);
            if (jc.d.mn[0] != 'j' || !FindCond(jc.d.mn + 1)) continue;
            if (!FusedCond(!strcmp(i.d.mn, "test"), jc.d.mn + 1)) continue;
            if (liveOut.at(at) & ALLF) continue;          // (its flags read further on too)
            fused.insert(a);
        }
    }
    // the condition of a fused jump, from its comparison's operands
    string FusedExpr(const char* cc) const {
        const string& x = pend.x; const string& y = pend.y;
        int sb = SignBit(pend.size);
        string st = pend.size == 4 ? "(int32_t)" : pend.size == 2 ? "(int32_t)(int16_t)" : "(int32_t)(int8_t)";
        auto is = [&](std::initializer_list<const char*> l) { for (auto v : l) if (!strcmp(cc, v)) return true; return false; };
        if (!pend.test) {
            if (is({ "e", "z" })) return "(" + x + " == " + y + ")";
            if (is({ "ne", "nz" })) return "(" + x + " != " + y + ")";
            if (is({ "b", "c", "nae" })) return "(" + x + " < " + y + ")";
            if (is({ "ae", "nb", "nc" })) return "(" + x + " >= " + y + ")";
            if (is({ "be", "na" })) return "(" + x + " <= " + y + ")";
            if (is({ "a", "nbe" })) return "(" + x + " > " + y + ")";
            if (is({ "l", "nge" })) return "(" + st + "(" + x + ") < " + st + "(" + y + "))";
            if (is({ "ge", "nl" })) return "(" + st + "(" + x + ") >= " + st + "(" + y + "))";
            if (is({ "le", "ng" })) return "(" + st + "(" + x + ") <= " + st + "(" + y + "))";
            if (is({ "g", "nle" })) return "(" + st + "(" + x + ") > " + st + "(" + y + "))";
            if (is({ "s" })) return S("((((%s) - (%s)) >> %d) & 1)", x.c_str(), y.c_str(), sb);
            if (is({ "ns" })) return S("!((((%s) - (%s)) >> %d) & 1)", x.c_str(), y.c_str(), sb);
        } else {
            string r = "(" + x + " & " + y + ")";
            if (is({ "e", "z" })) return "(" + r + " == 0)";
            if (is({ "ne", "nz" })) return "(" + r + " != 0)";
            if (is({ "s", "l", "nge" })) return S("((%s >> %d) & 1)", r.c_str(), sb);
            if (is({ "ns", "ge", "nl" })) return S("!((%s >> %d) & 1)", r.c_str(), sb);
            if (is({ "le", "ng" })) return S("(%s == 0 || ((%s >> %d) & 1))", r.c_str(), r.c_str(), sb);
            if (is({ "g", "nle" })) return S("(%s != 0 && !((%s >> %d) & 1))", r.c_str(), r.c_str(), sb);
            if (is({ "b", "c", "nae" })) return "0";
            if (is({ "ae", "nb", "nc" })) return "1";
            if (is({ "be", "na" })) return "(" + r + " == 0)";
            if (is({ "a", "nbe" })) return "(" + r + " != 0)";
        }
        throw Unsupported{ "fused condition" };
    }
    bool NoFlags(uint32_t a, uint32_t want) const { return fast && !(liveOut.at(a) & want); }
    static bool UsesEsp(const Op& o) { return (o.type == x86::OP_REG && (o.reg == x86::ESP || o.reg == x86::SP)) || (o.type == x86::OP_MEM && (o.base == x86::ESP || o.index == x86::ESP)); }

    // ------------------------------------------------ instructions
    void One(uint32_t a, const Ins& I) {
        const x86::Insn& i = I.d;
        const char* m = i.mn;
        const Op* ops = i.op;
        int nops = i.nops;
        uint32_t n = a + i.len;
        bool prefixRep = i.rep == 0xf3 || i.rep == 0xf2;
        int size = nops ? ops[0].size : 4;
        auto is = [&](const char* x) { return !strcmp(m, x); };
        auto any = [&](std::initializer_list<const char*> l) { for (auto x : l) if (!strcmp(m, x)) return true; return false; };

        if (any({ "nop", "wait", "fwait" })) return;
        if (is("mov")) { E(Wr(I.d, ops[0], Rd(I.d, ops[1], size))); return; }
        if (any({ "movzx", "movsx" })) {
            string s = Rd(i, ops[1]);
            string v = is("movzx") ? s : S("(uint32_t)(int32_t)(%s)(%s)", SType(ops[1].size), s.c_str());
            if (ops[0].size == 2) v = "((" + v + ") & 0xffffu)";
            E(Wr(i, ops[0], v)); return;
        }
        if (is("lea")) { E(Wr(i, ops[0], ops[0].size == 4 ? Ea(i, ops[1]) : "((" + Ea(i, ops[1]) + ") & 0xffffu)")); return; }
        if (is("push") && fast && !UsesEsp(ops[0]) && ops[0].size != 2) {
            string v = ops[0].type != x86::OP_IMM ? Rd(i, ops[0], 4) : S("0x%xu", (uint32_t)ops[0].imm);
            E("esp -= 4; W32(esp, " + v + ");"); return;
        }
        if (is("push")) {
            string v = ops[0].type != x86::OP_IMM ? Rd(i, ops[0], 4) : S("0x%xu", (uint32_t)ops[0].imm);
            if (ops[0].size == 2 && ops[0].type != x86::OP_IMM) { E(S("t0 = %s; esp -= 2; W16(esp, t0);", Rd(i, ops[0]).c_str())); return; }
            E(S("t0 = %s; esp -= 4; W32(esp, t0);", v.c_str())); return;
        }
        if (is("pop")) {
            if (ops[0].type == x86::OP_REG && ops[0].reg == x86::ESP) { E("esp = R32(esp);"); return; }
            if (ops[0].type == x86::OP_MEM) { E("t1 = R32(esp); esp += 4; " + Wr(i, ops[0], "t1")); return; }
            E("t0 = R32(esp); esp += 4; " + Wr(i, ops[0], "t0")); return;
        }
        if (is("xchg")) {
            string r0 = Rd(i, ops[0]), r1 = Rd(i, ops[1]);
            string w0 = Wr(i, ops[0], "t1"), w1 = Wr(i, ops[1], "t0");
            E(S("t0 = %s; t1 = %s; %s %s", r0.c_str(), r1.c_str(), w0.c_str(), w1.c_str())); return;
        }
        if (is("leave")) { E("esp = ebp; ebp = R32(esp); esp += 4;"); return; }
        if (fast && is("pushal")) { E("t0 = esp; W32(esp - 4, eax); W32(esp - 8, ecx); W32(esp - 12, edx); W32(esp - 16, ebx); W32(esp - 20, t0); W32(esp - 24, ebp); W32(esp - 28, esi); W32(esp - 32, edi); esp -= 32;"); return; }
        if (fast && is("popal")) { E("edi = R32(esp); esi = R32(esp + 4); ebp = R32(esp + 8); ebx = R32(esp + 16); edx = R32(esp + 20); ecx = R32(esp + 24); eax = R32(esp + 28); esp += 32;"); return; }
        if (fast && (is("cmp") || is("test")) && fused.count(a)) {
            pend.on = true; pend.test = is("test"); pend.size = size;
            pend.x = Rd(i, ops[0]);
            if (ops[1].type == x86::OP_IMM) pend.y = S("0x%llxu", (unsigned long long)((uint64_t)ops[1].imm & MaskOf(size)));
            else pend.y = Rd(i, ops[1], size);
            return;
        }
        if (fast && any({ "add", "sub", "cmp", "and", "or", "xor", "test" }) && NoFlags(a, ALLF)) {
            if (is("cmp") || is("test")) {
                if (ops[0].type != x86::OP_MEM && ops[1].type != x86::OP_MEM) return;     // (nothing reads what it sets)
            } else {
                if (is("xor") && ops[0].type == x86::OP_REG && ops[1].type == x86::OP_REG && ops[0].reg == ops[1].reg) { E(Wr(i, ops[0], "0u")); return; }
                string y = ops[1].type == x86::OP_IMM ? S("0x%llxu", (unsigned long long)((uint64_t)ops[1].imm & MaskOf(size))) : Rd(i, ops[1], size);
                string x = Rd(i, ops[0]);
                const char* op = is("add") ? "+" : is("sub") ? "-" : is("and") ? "&" : is("or") ? "|" : "^";
                string v = "(" + x + " " + op + " " + y + ")";
                if (size != 4 && (is("add") || is("sub"))) v = "(" + v + " & " + Mask(size) + ")";
                E(Wr(i, ops[0], v)); return;
            }
        }
        if (fast && any({ "inc", "dec" }) && NoFlags(a, ALLF & ~CF)) {
            string v = "(" + Rd(i, ops[0]) + (is("inc") ? " + 1u)" : " - 1u)");
            if (size != 4) v = "(" + v + " & " + Mask(size) + ")";
            E(Wr(i, ops[0], v)); return;
        }
        if (fast && any({ "shl", "sal", "shr", "sar" }) && ops[1].type == x86::OP_IMM && NoFlags(a, ALLF)) {
            int cnt = (int)(ops[1].imm & 31);
            if (!cnt) return;
            string x = Rd(i, ops[0]), v;
            if (is("shl") || is("sal")) v = S("((%s << %d) & %s)", x.c_str(), cnt, Mask(size));
            else if (is("shr")) v = S("(%s >> %d)", x.c_str(), cnt);
            else v = S("((uint32_t)((int32_t)(%s)%s >> %d) & %s)", SType(size), x.c_str(), cnt, Mask(size));
            E(Wr(i, ops[0], v)); return;
        }
        if (any({ "add", "sub", "cmp", "adc", "sbb" })) {
            const char* msk = Mask(size);
            string src = Rd(i, ops[1], size);
            if (ops[1].type == x86::OP_IMM) src = S("0x%llxu", (unsigned long long)((uint64_t)ops[1].imm & MaskOf(size)));
            string s = S("t0 = %s; t1 = %s;", Rd(i, ops[0]).c_str(), src.c_str());
            bool add = is("add") || is("adc");
            bool cin = is("adc") || is("sbb");
            s += S(add ? " t2 = (t0 + t1%s) & %s;" : " t2 = (t0 - t1%s) & %s;", cin ? (add ? " + cf" : " - cf") : "", msk);
            string fl = ArithFlags(a, add, size, "t0", "t1", "t2", cin ? "t3c" : nullptr);
            if (cin) s = s + " { uint32_t t3c = cf; " + fl + " }";
            else s += " " + fl;
            if (!is("cmp")) s += " " + Wr(i, ops[0], "t2");
            E(s); return;
        }
        if (any({ "and", "or", "xor", "test" })) {
            const char* op = is("and") || is("test") ? "&" : is("or") ? "|" : "^";
            string s;
            if (is("xor") && ops[0].type == x86::OP_REG && ops[1].type == x86::OP_REG && ops[0].reg == ops[1].reg) s = "t2 = 0;";
            else s = S("t2 = (%s %s %s);", Rd(i, ops[0]).c_str(), op, Rd(i, ops[1], size).c_str());
            s += " " + LogicFlags(a, size, "t2");
            if (!is("test")) s += " " + Wr(i, ops[0], "t2");
            E(s); return;
        }
        if (is("not")) { E(Wr(i, ops[0], S("(~%s & %s)", Rd(i, ops[0]).c_str(), Mask(size)))); return; }
        if (is("neg")) {
            string s = S("t0 = %s; t2 = (0u - t0) & %s;", Rd(i, ops[0]).c_str(), Mask(size));
            s += " " + Fl(a, ALLF, "(t0 != 0)", "rc_parity(t2)", "(((t0 ^ t2) >> 4) & 1)", "(t2 == 0)",
                          S("((t2 >> %d) & 1)", SignBit(size)), S("(t0 == 0x%xu)", 1u << SignBit(size)));
            s += " " + Wr(i, ops[0], "t2");
            E(s); return;
        }
        if (any({ "inc", "dec" })) {
            bool inc = is("inc");
            string s = S("t0 = %s; t2 = (t0 %s 1u) & %s;", Rd(i, ops[0]).c_str(), inc ? "+" : "-", Mask(size));
            uint32_t top = 1u << SignBit(size);
            string of = inc ? S("(t2 == 0x%xu)", top) : S("(t0 == 0x%xu)", top);
            s += " " + Fl(a, ALLF & ~CF, "", "rc_parity(t2)", "(((t0 ^ 1u ^ t2) >> 4) & 1)", "(t2 == 0)", S("((t2 >> %d) & 1)", SignBit(size)), of);
            s += " " + Wr(i, ops[0], "t2");
            E(s); return;
        }
        if (any({ "shl", "sal", "shr", "sar" })) {
            int bits = 8 * size;
            bool imm = ops[1].type == x86::OP_IMM;
            string cnt = !imm ? S("(%s & 31u)", Rd(i, ops[1], 1).c_str()) : S("%du", (int)(ops[1].imm & 31));
            string s = S("t0 = %s; t1 = %s;", Rd(i, ops[0]).c_str(), cnt.c_str());
            string r, cf, of;
            if (is("shl") || is("sal")) {
                r = S("((t0 << t1) & %s)", Mask(size));
                cf = S("(((uint64_t)t0 << t1) >> %d) & 1", bits);
                of = S("(((t2 >> %d) & 1) ^ ((((uint64_t)t0 << t1) >> %d) & 1))", bits - 1, bits);
            } else if (is("shr")) {
                r = "(t0 >> t1)";
                cf = "((t0 >> (t1 - 1)) & 1)";
                of = S("((t0 >> %d) & 1)", bits - 1);
            } else {
                r = S("((uint32_t)((int32_t)(%s)t0 >> t1) & %s)", SType(size), Mask(size));
                cf = S("(((uint32_t)((int32_t)(%s)t0 >> (t1 - 1))) & 1)", SType(size));
                of = "0";
            }
            string body = "t2 = " + r + ";";
            string fls = Fl(a, CF, cf, "", "", "", "", "");
            string fls2 = Fl(a, ALLF & ~CF, "", "rc_parity(t2)", "0", "(t2 == 0)", S("((t2 >> %d) & 1)", bits - 1), of);
            if (imm && (ops[1].imm & 31) == 0) return;
            string wr = Wr(i, ops[0], "t2");
            if (imm) E(s + " " + body + " " + fls + " " + fls2 + " " + wr);
            else E(s + " if (t1) { " + body + " " + fls + " " + fls2 + " " + wr + " }");
            return;
        }
        if (any({ "rol", "ror" })) {
            int bits = 8 * size;
            string cnt = ops[1].type != x86::OP_IMM ? S("(%s & 31u)", Rd(i, ops[1], 1).c_str()) : S("%du", (int)(ops[1].imm & 31));
            string s = S("t0 = %s; t1 = %s %% %d;", Rd(i, ops[0]).c_str(), cnt.c_str(), bits);
            string r, f;
            if (is("rol")) {
                r = S("((t1 ? ((t0 << t1) | (t0 >> (%d - t1))) : t0) & %s)", bits, Mask(size));
                f = Fl(a, CF | OF, "(t2 & 1)", "", "", "", "", S("(((t2 >> %d) ^ t2) & 1)", bits - 1));
            } else {
                r = S("((t1 ? ((t0 >> t1) | (t0 << (%d - t1))) : t0) & %s)", bits, Mask(size));
                f = Fl(a, CF | OF, S("((t2 >> %d) & 1)", bits - 1), "", "", "", "", S("(((t2 >> %d) ^ (t2 >> %d)) & 1)", bits - 1, bits - 2));
            }
            E(s + " t2 = " + r + "; if (" + cnt + ") { " + f + " } " + Wr(i, ops[0], "t2")); return;
        }
        if (is("rcr")) {
            if (ops[1].type != x86::OP_IMM || (ops[1].imm & 31) != 1 || size != 4) throw Unsupported{ "rcr form" };
            string s = S("t0 = %s; t2 = (t0 >> 1) | (cf << 31);", Rd(i, ops[0]).c_str());
            s += " " + Fl(a, OF, "", "", "", "", "", "(((t2 >> 31) ^ (t2 >> 30)) & 1)");
            s += " cf = t0 & 1; " + Wr(i, ops[0], "t2");
            E(s); return;
        }
        if (is("shld")) {
            if (size != 4) throw Unsupported{ "shld size" };
            string cnt = ops[2].type != x86::OP_IMM ? S("(%s & 31u)", Rd(i, ops[2], 1).c_str()) : S("%du", (int)(ops[2].imm & 31));
            string s = S("t0 = %s; t1 = %s; q0 = %s;", Rd(i, ops[0]).c_str(), Rd(i, ops[1]).c_str(), cnt.c_str());
            string f1 = Fl(a, CF, "((t0 >> (32 - q0)) & 1)", "", "", "", "", "");
            string f2 = Fl(a, ALLF & ~CF, "", "rc_parity(t2)", "0", "(t2 == 0)", "(t2 >> 31)", "(((t2 ^ t0) >> 31) & 1)");
            s += " if (q0) { t2 = (t0 << q0) | (t1 >> (32 - q0)); " + f1 + " " + f2 + " " + Wr(i, ops[0], "t2") + " }";
            E(s); return;
        }
        if (is("imul")) {
            if (nops == 1) {
                if (size == 4) {
                    string r = Rd(i, ops[0]);
                    const char* ov = "((int64_t)q0 != (int64_t)(int32_t)eax)";
                    E(S("q0 = (uint64_t)((int64_t)(int32_t)eax * (int64_t)(int32_t)%s); eax = (uint32_t)q0; edx = (uint32_t)(q0 >> 32); %s",
                        r.c_str(), Fl(a, ALLF, ov, "rc_parity(eax)", "0", "0", "((eax >> 31) & 1)", ov).c_str()));
                    return;
                }
                if (size == 1) {
                    string r = Rd(i, ops[0]);
                    const char* ov = "((int32_t)(int16_t)t0 != (int32_t)(int8_t)t0)";
                    E(S("t0 = (uint32_t)((int32_t)(int8_t)eax * (int32_t)(int8_t)%s) & 0xffffu; %s %s", r.c_str(), RegWrite("ax", "t0").c_str(),
                        Fl(a, ALLF, ov, "rc_parity(t0)", "0", "0", "((t0 >> 7) & 1)", ov).c_str()));
                    return;
                }
                throw Unsupported{ "imul size" };
            }
            string x, y;
            if (nops == 2) { x = Rd(i, ops[0]); y = Rd(i, ops[1], size); }
            else { x = Rd(i, ops[1]); y = S("0x%xu", (uint32_t)ops[2].imm); }
            if (size != 4) throw Unsupported{ "imul16" };
            const char* ov = "((int64_t)q0 != (int64_t)(int32_t)t2)";
            E(S("q0 = (uint64_t)((int64_t)(int32_t)%s * (int64_t)(int32_t)%s); t2 = (uint32_t)q0; %s %s", x.c_str(), y.c_str(),
                Fl(a, ALLF, ov, "rc_parity(t2)", "0", "0", "(t2 >> 31)", ov).c_str(), Wr(i, ops[0], "t2").c_str()));
            return;
        }
        if (is("mul")) {
            if (size == 4) {
                E(S("q0 = (uint64_t)eax * (uint64_t)%s; eax = (uint32_t)q0; edx = (uint32_t)(q0 >> 32); %s", Rd(i, ops[0]).c_str(),
                    Fl(a, ALLF, "(edx != 0)", "rc_parity(eax)", "0", "0", "((eax >> 31) & 1)", "(edx != 0)").c_str()));
                return;
            }
            if (size == 1) {
                E(S("t0 = ((eax & 0xffu) * %s) & 0xffffu; %s %s", Rd(i, ops[0]).c_str(), RegWrite("ax", "t0").c_str(),
                    Fl(a, ALLF, "((t0 >> 8) != 0)", "rc_parity(t0)", "0", "0", "((t0 >> 7) & 1)", "((t0 >> 8) != 0)").c_str()));
                return;
            }
            throw Unsupported{ "mul size" };
        }
        if (any({ "div", "idiv" })) {
            if (size != 4) throw Unsupported{ "div size" };
            string v = Rd(i, ops[0]);
            if (is("div"))
                E(S("t1 = %s; q0 = ((uint64_t)edx << 32) | eax; if (!t1 || (q0 / t1) > 0xffffffffull) rc_divide_error(c, 0x%xu); eax = (uint32_t)(q0 / t1); edx = (uint32_t)(q0 %% t1);", v.c_str(), a));
            else
                E(S("t1 = %s; { int64_t n = (int64_t)(((uint64_t)edx << 32) | eax); int64_t d = (int32_t)t1; if (!d || (n == INT64_MIN && d == -1)) rc_divide_error(c, 0x%xu); int64_t qq = n / d; if (qq > INT32_MAX || qq < INT32_MIN) rc_divide_error(c, 0x%xu); eax = (uint32_t)(int32_t)qq; edx = (uint32_t)(int32_t)(n %% d); }", v.c_str(), a, a));
            E(AllZero(a));
            return;
        }
        if (is("cdq")) { E("edx = (uint32_t)((int32_t)eax >> 31);"); return; }
        if (is("cwde")) { E("eax = (uint32_t)(int32_t)(int16_t)eax;"); return; }
        if (is("cbw")) { E(RegWrite("ax", "(uint32_t)(uint16_t)(int16_t)(int8_t)eax")); return; }
        if (StartsWith(m, "set") && FindCond(m + 3)) { E(Wr(i, ops[0], S("(%s ? 1u : 0u)", FindCond(m + 3)->expr))); return; }
        if (is("cld")) { E("c->df = 0;"); return; }
        if (is("std")) { E("c->df = 1;"); return; }
        if (is("clc")) { E("cf = 0;"); return; }
        if (is("stc")) { E("cf = 1;"); return; }
        if (is("cmc")) { E("cf ^= 1;"); return; }
        if (is("lahf")) { E(RegWrite("ah", "(sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf")); return; }
        if (is("sahf")) { E("t0 = (eax >> 8) & 0xffu; sf = (t0 >> 7) & 1; zf = (t0 >> 6) & 1; af = (t0 >> 4) & 1; pf = (t0 >> 2) & 1; cf = t0 & 1;"); return; }
        // (fast: the AC and ID flags as the processor keeps them, so that the game's test for cpuid,
        // which toggles ID, finds it as it does on the processor itself)
        if (any({ "pushfd", "pushf" })) { E(fast ? "esp -= 4; W32(esp, (of << 11) | (c->df << 10) | (sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf | 0x200u | (c->pad & 0x240000u));"
                                                 : "esp -= 4; W32(esp, (of << 11) | (c->df << 10) | (sf << 7) | (zf << 6) | (af << 4) | (pf << 2) | 2u | cf | 0x200u);"); return; }
        if (any({ "popfd", "popf" })) { E(fast ? "t0 = R32(esp); esp += 4; of = (t0 >> 11) & 1; c->df = (t0 >> 10) & 1; sf = (t0 >> 7) & 1; zf = (t0 >> 6) & 1; af = (t0 >> 4) & 1; pf = (t0 >> 2) & 1; cf = t0 & 1; c->pad = t0 & 0x240000u;"
                                                : "t0 = R32(esp); esp += 4; of = (t0 >> 11) & 1; c->df = (t0 >> 10) & 1; sf = (t0 >> 7) & 1; zf = (t0 >> 6) & 1; af = (t0 >> 4) & 1; pf = (t0 >> 2) & 1; cf = t0 & 1;"); return; }
        if (is("xlatb")) { E(RegWrite("al", "R8(ebx + (eax & 0xffu))")); return; }
        if (any({ "movsb", "movsw", "movsd", "stosb", "stosw", "stosd", "lodsb", "lodsw", "lodsd", "scasb", "scasw", "scasd", "cmpsb", "cmpsw", "cmpsd" })) {
            StringOp(i, m, prefixRep); return;
        }
        if (is("rdtsc")) { E("SAVE; rc_rdtsc(c); LOAD;"); return; }
        if (is("cpuid")) { E("SAVE; rc_cpuid(c); LOAD;"); return; }
        if (is("int3") || is("hlt") || is("ud2")) { E(S("SAVE; rc_trap(c, 0x%xu); return;", a)); return; }
        // ------------------------------------------------ control
        if (is("ret")) { int64_t k = nops ? ops[0].imm : 0; E(S("esp += %du; SAVE; return;", (int)(4 + k))); return; }
        if (is("call")) {
            const Op& o = ops[0];
            bool absMem = o.type == x86::OP_MEM && !o.base && !o.index;
            bool isImport = absMem && im.imports.count((uint32_t)o.disp);
            if (o.type != x86::OP_IMM && !isImport) {
                E(S("t0 = %s; esp -= 4; W32(esp, 0x%xu); SAVE; rc_call(c, t0); LOAD;", Rd(i, o, 4).c_str(), n));
                E(AllZero(a));
                return;
            }
            E(S("esp -= 4; W32(esp, 0x%xu);", n));
            if (o.type == x86::OP_IMM && redirect->count(a)) {
                E(S("t0 = 0x%xu + R32(0x%xu); SAVE; rc_call(c, t0); LOAD;", n, a + 1));
            } else if (o.type == x86::OP_IMM) {
                uint32_t t = (uint32_t)o.imm;
                E("SAVE; " + (callable->count(t) ? S("RCF_%x(c);", t) : S("rc_call(c, 0x%xu);", t)) + " LOAD;");
            } else {
                uint32_t slot = (uint32_t)o.disp;
                const string& nm = im.imports.at(slot);
                E(S("SAVE; rc_call(c, R32(0x%xu)); LOAD; /* %s */", slot, nm.c_str()));
                if (IsNoReturn(nm)) E("return;");
            }
            E(AllZero(a));
            return;
        }
        if (is("jmp")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_IMM) {
                uint32_t t = (uint32_t)o.imm;
                if (In(t) && !OtherFunc(t)) E(S("goto L_%x;", t));
                else E("SAVE; " + Tail(t) + " return;");
                return;
            }
            std::vector<uint32_t> tg;
            if (I.kind == K_JTAB) tg = JtabTargets(I);
            E(S("t0 = %s;", Rd(i, o, 4).c_str()));
            std::set<uint32_t> cases;
            for (uint32_t t : tg) if (In(t)) cases.insert(t);
            if (fast && (I.kind == K_JTAB || I.kind == K_JMPR)) cases.insert(tableTargets.begin(), tableTargets.end());
            if (!cases.empty()) {
                string s = "switch (t0) { ";
                bool first = true;
                for (uint32_t t : cases) { if (!first) s += ' '; first = false; s += S("case 0x%xu: goto L_%x;", t, t); }
                s += " default: break; }";
                E(s);
            }
            E("SAVE; rc_jump(c, t0); return;");
            return;
        }
        if (m[0] == 'j' && FindCond(m + 1)) {
            uint32_t t = (uint32_t)ops[0].imm;
            string condS = FindCond(m + 1)->expr;
            if (pend.on) { condS = FusedExpr(m + 1); pend.on = false; }
            const char* cond = condS.c_str();
            if (In(t) && !OtherFunc(t)) E(S("if (%s) goto L_%x;", cond, t));
            else E(S("if (%s) { SAVE; %s return; }", cond, Tail(t).c_str()));
            return;
        }
        if (any({ "jecxz", "loop", "loope", "loopne" })) {
            uint32_t t = (uint32_t)ops[0].imm;
            string go = (In(t) && !OtherFunc(t)) ? S("goto L_%x;", t) : "{ SAVE; " + Tail(t) + " return; }";
            if (is("jecxz")) { E("if (ecx == 0) " + go); return; }
            const char* c2 = is("loop") ? "" : is("loope") ? " && zf" : " && !zf";
            E(S("ecx -= 1; if (ecx != 0%s) %s", c2, go.c_str())); return;
        }
        if (m[0] == 'f') { if (fast && FpCacheable(m)) FpuFast(i, m); else { FpFlush(); Fpu(i, m); } return; }
        throw Unsupported{ "instruction" };
    }

    void StringOp(const x86::Insn& i, const char* m, bool rep) {
        size_t L = strlen(m);
        char last = m[L - 1];
        int sz = last == 'b' ? 1 : last == 'w' ? 2 : 4;
        string base(m, L - 1);
        string step = S("(c->df ? -%du : %du)", sz, sz);
        const char* mk = Mask(sz);
        int R = 8 * sz;
        const char* accName = sz == 1 ? "al" : sz == 2 ? "ax" : "eax";
        string acc = RegRead(accName);
        string op;
        const char* st = step.c_str();
        if (base == "movs") op = S("W%d(edi, R%d(esi)); esi += %s; edi += %s;", R, R, st, st);
        else if (base == "stos") op = S("W%d(edi, %s); edi += %s;", R, acc.c_str(), st);
        else if (base == "lods") op = RegWrite(accName, S("R%d(esi)", R)) + S(" esi += %s;", st);
        else if (base == "scas") op = S("t0 = %s; t1 = R%d(edi); t2 = (t0 - t1) & %s; edi += %s;", acc.c_str(), R, mk, st);
        else if (base == "cmps") op = S("t0 = R%d(esi); t1 = R%d(edi); t2 = (t0 - t1) & %s; esi += %s; edi += %s;", R, R, mk, st, st);
        else throw Unsupported{ "string" };
        string cmpf;
        if (base == "scas" || base == "cmps") {
            int sb = SignBit(sz);
            cmpf = S("cf = (t0 < t1); of = (((t0 ^ t1) & (t0 ^ t2)) >> %d) & 1; zf = (t2 == 0); sf = (t2 >> %d) & 1; pf = rc_parity(t2); af = ((t0 ^ t1 ^ t2) >> 4) & 1;", sb, sb);
        }
        if (!rep) { E(op + " " + cmpf); return; }
        if ((base == "movs" || base == "stos") && (sz == 1 || sz == 4)) {
            string fast = base == "movs" ? S("rc_movs%d(c, &esi, &edi, ecx); ecx = 0;", sz) : S("rc_stos%d(&edi, %s, ecx); ecx = 0;", sz, acc.c_str());
            E("if (ecx) { if (!c->df) { " + fast + " } else { while (ecx) { " + op + " ecx--; } } }");
            return;
        }
        if (base == "scas" || base == "cmps") {
            const char* stop = i.rep == 0xf3 ? "if (!zf) break;" : "if (zf) break;";
            E("while (ecx) { " + op + " " + cmpf + " ecx--; " + stop + " }"); return;
        }
        E("while (ecx) { " + op + " ecx--; }");
    }

    // ------------------------------------------------ x87, fast: within a run of x87 instructions
    // (no label inside it) the stack's values are in locals (x0, x1, ...), by their place counted
    // from the stack's top where the run began; fxch only swaps which local is which place. At the
    // run's end (FpFlush) the changed places, the top and the depth go back to the CPU state.
    struct FpCache { bool active = false; int d = 0; std::map<int, int> pos; std::set<int> dirty; } fc;
    int fpVars = 0;              // locals x0.. this function needs
    static bool FpCacheable(const char* m) {
        static const char* const no[] = { "fnstsw", "fninit", "fldcw", "fnclex", "fptan", "fnsave", "frstor", "fnstenv", "fldenv", nullptr };
        for (int k = 0; no[k]; k++) if (!strcmp(m, no[k])) return false;
        return true;
    }
    void FpBegin() { if (!fc.active) { fc.active = true; fc.d = 0; fc.pos.clear(); fc.dirty.clear(); E("ft = c->ftop;"); } }
    int FpNewVar() {
        std::set<int> used; for (auto& p : fc.pos) used.insert(p.second);
        int v = 0; while (used.count(v)) v++;
        fpVars = std::max(fpVars, v + 1);
        return v;
    }
    int FpVarAt(int k) {                     // ST(k)'s local (read from the CPU state if not yet)
        FpBegin();
        int p = k - fc.d;
        auto it = fc.pos.find(p);
        if (it != fc.pos.end()) return it->second;
        int v = FpNewVar();
        E(S("x%d = c->st[(ft + %du) & 7];", v, (unsigned)(p & 7)));
        fc.pos[p] = v;
        return v;
    }
    string FpSt(int k) { return S("x%d", FpVarAt(k)); }
    void FpSet(int k, const string& v) {
        int var = FpVarAt(k);
        E(S("x%d = %s;", var, v.c_str()));
        fc.dirty.insert(k - fc.d);
    }
    void FpPush(const string& v) {
        FpBegin();
        int var = FpNewVar();
        E(S("x%d = %s;", var, v.c_str()));
        fc.d++;
        fc.pos[-fc.d] = var; fc.dirty.insert(-fc.d);
    }
    void FpPop() {
        FpBegin();
        fc.pos.erase(-fc.d); fc.dirty.erase(-fc.d);
        fc.d--;
    }
    void FpXch(int k) {
        int a = FpVarAt(0), b = FpVarAt(k);
        fc.pos[-fc.d] = b; fc.pos[k - fc.d] = a;
        fc.dirty.insert(-fc.d); fc.dirty.insert(k - fc.d);
    }
    void FpFlush() {
        if (!fc.active) return;
        string r;
        for (auto& p : fc.pos)
            if (fc.dirty.count(p.first) && p.first >= -fc.d) r += S("c->st[(ft + %du) & 7] = x%d; ", (unsigned)(p.first & 7), p.second);
        if (fc.d) r += S("c->ftop = (ft + %du) & 7; c->fdepth += %du;", (unsigned)(-fc.d & 7), (unsigned)fc.d);
        if (!r.empty()) E(r);
        fc.active = false;
    }
    void FpuFast(const x86::Insn& i, const char* m) {
        const Op* ops = i.op;
        int nops = i.nops;
        auto is = [&](const char* x) { return !strcmp(m, x); };
        auto memLoad = [&](const Op& o) -> string {
            string ea = Ea(i, o);
            const char* e = ea.c_str();
            if (StartsWith(m, "fi")) {
                if (o.size == 2) return S("(fp_t)(int16_t)R16(%s)", e);
                if (o.size == 4) return S("(fp_t)(int32_t)R32(%s)", e);
                if (o.size == 8) return S("(fp_t)(int64_t)R64(%s)", e);
            } else {
                if (o.size == 4) return S("(fp_t)RF32(%s)", e);
                if (o.size == 8) return S("(fp_t)RF64(%s)", e);
                if (o.size == 10) return S("RF80(%s)", e);
            }
            throw Unsupported{ "x87 operand size" };
        };
        auto regidx = [](const Op& o) { return x86::StIndex(o.reg); };
        struct A { const char* m; const char* op; };
        static const A arith[] = { { "fadd", "+" }, { "fsub", "-" }, { "fsubr", "-r" }, { "fmul", "*" }, { "fdiv", "/" }, { "fdivr", "/r" },
                                   { "fiadd", "+" }, { "fisub", "-" }, { "fisubr", "-r" }, { "fimul", "*" }, { "fidiv", "/" }, { "fidivr", "/r" } };
        auto findA = [&](const string& s) -> const char* { for (auto& x : arith) if (s == x.m) return x.op; return nullptr; };
        size_t L = strlen(m);
        string mm(m);
        bool pop = L > 1 && m[L - 1] == 'p' && findA(mm.substr(0, L - 1));
        string base = pop ? mm.substr(0, L - 1) : mm;
        if (const char* op = findA(base)) {
            auto comb = [&](int dst, const string& src) {
                string d = FpSt(dst);
                if (op[1] == 'r') FpSet(dst, S("%s %c %s", src.c_str(), op[0], d.c_str()));
                else FpSet(dst, S("%s %s %s", d.c_str(), op, src.c_str()));
            };
            if (nops == 1 && ops[0].type == x86::OP_MEM) { comb(0, memLoad(ops[0])); return; }
            if (nops == 0) { comb(1, FpSt(0)); FpPop(); return; }
            int d, s;
            if (nops == 2) { d = regidx(ops[0]); s = regidx(ops[1]); }
            else if (pop) { d = regidx(ops[0]); s = 0; }
            else { d = 0; s = regidx(ops[0]); }
            comb(d, FpSt(s));
            if (pop) FpPop();
            return;
        }
        if (is("fld") || is("fild")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_MEM) FpPush(memLoad(o));
            else FpPush(FpSt(regidx(o)));
            return;
        }
        if (is("fld1")) { FpPush("1.0L"); return; }
        if (is("fldz")) { FpPush("0.0L"); return; }
        if (is("fldpi")) { FpPush("rc_fldpi()"); return; }
        if (is("fldlg2")) { FpPush("rc_fldlg2()"); return; }
        if (is("fst") || is("fstp")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_MEM) {
                string ea = Ea(i, o), v = FpSt(0);
                if (o.size == 4) E(S("WF32(%s, (float)%s);", ea.c_str(), v.c_str()));
                else if (o.size == 8) E(S("WF64(%s, (double)%s);", ea.c_str(), v.c_str()));
                else if (o.size == 10) E(S("WF80(%s, %s);", ea.c_str(), v.c_str()));
                else throw Unsupported{ "fst size" };
            } else {
                int k = regidx(o);
                if (k != 0) FpSet(k, FpSt(0));
                else FpVarAt(0);             // (fstp st(0): only the pop)
            }
            if (is("fstp")) FpPop();
            return;
        }
        if (is("fist") || is("fistp")) {
            const Op& o = ops[0];
            string ea = Ea(i, o), v = FpSt(0);
            int b = 8 * o.size;
            E(S("W%d(%s, (uint%d_t)rc_fist%d(c, %s));", b, ea.c_str(), b, b, v.c_str()));
            if (is("fistp")) FpPop();
            return;
        }
        if (is("fxch")) {
            int k = 1;
            if (nops) { k = 0; for (int j = 0; j < nops; j++) k = std::max(k, regidx(ops[j])); }
            if (k) FpXch(k);
            return;
        }
        auto un = [&](const char* f) { string v = FpSt(0); FpSet(0, S(f, v.c_str())); };
        if (is("fchs")) { un("-%s"); return; }
        if (is("fabs")) { un("rc_fabs(%s)"); return; }
        if (is("fsqrt")) { un("rc_fsqrt(%s)"); return; }
        if (is("fsin")) { un("rc_fsin(%s)"); return; }
        if (is("fcos")) { un("rc_fcos(%s)"); return; }
        if (is("f2xm1")) { un("rc_f2xm1(%s)"); return; }
        if (is("frndint")) { un("rc_frndint(c, %s)"); return; }
        if (is("fpatan") || is("fyl2x")) {
            string a = FpSt(1), b = FpSt(0);
            FpSet(1, S(is("fpatan") ? "rc_fpatan(%s, %s)" : "rc_fyl2x(%s, %s)", a.c_str(), b.c_str()));
            FpPop();
            return;
        }
        if (is("fscale")) { string a = FpSt(0), b = FpSt(1); FpSet(0, S("rc_fscale(%s, %s)", a.c_str(), b.c_str())); return; }
        if (is("fcom") || is("fcomp") || is("fcompp") || is("ficom") || is("ficomp")) {
            string src;
            if (nops && ops[0].type == x86::OP_MEM) src = memLoad(ops[0]);
            else if (nops) src = FpSt(regidx(ops[0]));
            else src = FpSt(1);
            E("FCOM(" + FpSt(0) + ", " + src + ");");
            if (is("fcomp") || is("ficomp")) FpPop();
            if (is("fcompp")) { FpPop(); FpPop(); }
            return;
        }
        if (is("ftst")) { E("FCOM(" + FpSt(0) + ", 0.0L);"); return; }
        if (is("fxam")) { E("rc_fxam(c, " + FpSt(0) + ");"); return; }
        if (is("fnstcw")) { E(S("W16(%s, c->fcw);", Ea(i, ops[0]).c_str())); return; }
        if (is("fldl2e")) { FpPush("rc_fldl2e()"); return; }
        if (is("fprem")) { string a = FpSt(0), b = FpSt(1); FpSet(0, S("rc_fprem(c, %s, %s)", a.c_str(), b.c_str())); return; }
        throw Unsupported{ "x87" };
    }

    void Fpu(const x86::Insn& i, const char* m) {
        const Op* ops = i.op;
        int nops = i.nops;
        auto is = [&](const char* x) { return !strcmp(m, x); };
        auto memLoad = [&](const Op& o) -> string {
            string ea = Ea(i, o);
            const char* e = ea.c_str();
            if (StartsWith(m, "fi")) {
                if (o.size == 2) return S("(fp_t)(int16_t)R16(%s)", e);
                if (o.size == 4) return S("(fp_t)(int32_t)R32(%s)", e);
                if (o.size == 8) return S("(fp_t)(int64_t)R64(%s)", e);
            } else {
                if (o.size == 4) return S("(fp_t)RF32(%s)", e);
                if (o.size == 8) return S("(fp_t)RF64(%s)", e);
                if (o.size == 10) return S("RF80(%s)", e);
            }
            throw Unsupported{ "x87 operand size" };
        };
        auto st = [](int k) { return S("ST(%d)", k); };
        auto regidx = [](const Op& o) { return x86::StIndex(o.reg); };
        struct A { const char* m; const char* op; };
        static const A arith[] = { { "fadd", "+" }, { "fsub", "-" }, { "fsubr", "-r" }, { "fmul", "*" }, { "fdiv", "/" }, { "fdivr", "/r" },
                                   { "fiadd", "+" }, { "fisub", "-" }, { "fisubr", "-r" }, { "fimul", "*" }, { "fidiv", "/" }, { "fidivr", "/r" } };
        auto findA = [&](const string& s) -> const char* { for (auto& x : arith) if (s == x.m) return x.op; return nullptr; };
        size_t L = strlen(m);
        string mm(m);
        bool pop = L > 1 && m[L - 1] == 'p' && findA(mm.substr(0, L - 1));
        string base = pop ? mm.substr(0, L - 1) : mm;
        if (const char* op = findA(base)) {
            auto comb = [&](const string& dst, const string& src) {
                if (op[1] == 'r') return S("%s = %s %c %s;", dst.c_str(), src.c_str(), op[0], dst.c_str());
                return S("%s = %s %s %s;", dst.c_str(), dst.c_str(), op, src.c_str());
            };
            if (nops == 1 && ops[0].type == x86::OP_MEM) { E(comb("ST(0)", memLoad(ops[0]))); return; }
            if (nops == 0) { E(comb("ST(1)", "ST(0)") + " FPOP;"); return; }
            int d, s;
            if (nops == 2) { d = regidx(ops[0]); s = regidx(ops[1]); }
            else if (pop) { d = regidx(ops[0]); s = 0; }
            else { d = 0; s = regidx(ops[0]); }
            E(comb(st(d), st(s)) + (pop ? " FPOP;" : "")); return;
        }
        if (is("fld") || is("fild")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_MEM) E(S("FPUSH(%s);", memLoad(o).c_str()));
            else E(S("{ fp_t v = ST(%d); FPUSH(v); }", regidx(o)));
            return;
        }
        if (is("fld1")) { E("FPUSH(1.0L);"); return; }
        if (is("fldz")) { E("FPUSH(0.0L);"); return; }
        if (is("fldpi")) { E("FPUSH(rc_fldpi());"); return; }
        if (is("fldlg2")) { E("FPUSH(rc_fldlg2());"); return; }
        if (is("fst") || is("fstp")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_MEM) {
                string ea = Ea(i, o);
                if (o.size == 4) E(S("WF32(%s, (float)ST(0));", ea.c_str()));
                else if (o.size == 8) E(S("WF64(%s, (double)ST(0));", ea.c_str()));
                else if (o.size == 10) E(S("WF80(%s, ST(0));", ea.c_str()));
                else throw Unsupported{ "fst size" };
            } else {
                E(S("ST(%d) = ST(0);", regidx(o)));
            }
            if (is("fstp")) E("FPOP;");
            return;
        }
        if (is("fist") || is("fistp")) {
            const Op& o = ops[0];
            string ea = Ea(i, o);
            int b = 8 * o.size;
            E(S("W%d(%s, (uint%d_t)rc_fist%d(c, ST(0)));", b, ea.c_str(), b, b));
            if (is("fistp")) E("FPOP;");
            return;
        }
        if (is("fxch")) {
            int k = 1;
            if (nops) { k = 0; for (int j = 0; j < nops; j++) k = std::max(k, regidx(ops[j])); }
            E(S("{ fp_t v = ST(0); ST(0) = ST(%d); ST(%d) = v; }", k, k)); return;
        }
        if (is("fchs")) { E("ST(0) = -ST(0);"); return; }
        if (is("fabs")) { E("ST(0) = rc_fabs(ST(0));"); return; }
        if (is("fsqrt")) { E("ST(0) = rc_fsqrt(ST(0));"); return; }
        if (is("fsin")) { E("ST(0) = rc_fsin(ST(0));"); return; }
        if (is("fcos")) { E("ST(0) = rc_fcos(ST(0));"); return; }
        if (is("fptan")) { E("if (rc_fptan_inrange(ST(0))) { ST(0) = rc_fptan(ST(0)); FPUSH(1.0L); c->fcc &= ~0x400u; } else c->fcc |= 0x400u;"); return; }
        if (is("fpatan")) { E("ST(1) = rc_fpatan(ST(1), ST(0)); FPOP;"); return; }
        if (is("fyl2x")) { E("ST(1) = rc_fyl2x(ST(1), ST(0)); FPOP;"); return; }
        if (is("f2xm1")) { E("ST(0) = rc_f2xm1(ST(0));"); return; }
        if (is("fscale")) { E("ST(0) = rc_fscale(ST(0), ST(1));"); return; }
        if (is("frndint")) { E("ST(0) = rc_frndint(c, ST(0));"); return; }
        if (is("fcom") || is("fcomp") || is("fcompp") || is("ficom") || is("ficomp")) {
            string src;
            if (nops && ops[0].type == x86::OP_MEM) src = memLoad(ops[0]);
            else if (nops) src = st(regidx(ops[0]));
            else src = "ST(1)";
            E("FCOM(ST(0), " + src + ");");
            if (is("fcomp") || is("ficomp")) E("FPOP;");
            if (is("fcompp")) E("FPOP; FPOP;");
            return;
        }
        if (is("ftst")) { E("FCOM(ST(0), 0.0L);"); return; }
        if (is("fxam")) { E("rc_fxam(c, ST(0));"); return; }
        if (is("fnstsw")) {
            const Op& o = ops[0];
            if (o.type == x86::OP_REG) E(RegWrite("ax", "FSW"));
            else E(S("W16(%s, FSW);", Ea(i, o).c_str()));
            return;
        }
        if (is("fnstcw")) { E(S("W16(%s, c->fcw);", Ea(i, ops[0]).c_str())); return; }
        if (is("fldcw")) { E(S("rc_fldcw(c, R16(%s));", Ea(i, ops[0]).c_str())); return; }
        if (is("fnclex")) { E("rc_fnclex(c);"); return; }
        if (is("fninit")) { E("rc_fninit(c);"); return; }
        if (fast && is("fnsave")) { E(S("rc_fnsave(c, %s);", Ea(i, ops[0]).c_str())); return; }
        if (fast && is("frstor")) { E(S("rc_frstor(c, %s);", Ea(i, ops[0]).c_str())); return; }
        if (fast && is("fnstenv")) { E(S("rc_fnstenv(c, %s);", Ea(i, ops[0]).c_str())); return; }
        if (fast && is("fldenv")) { E(S("rc_fldenv(c, %s);", Ea(i, ops[0]).c_str())); return; }
        throw Unsupported{ "x87" };
    }
};

}  // namespace

static bool GenerateSlow(const Image& im, const Analysis& an, const GenOptions& opt, FILE* w, GenStats& stats,
              void (*progress)(int, int)) {
    const auto& funcs = an.funcs;
    const auto& tables = an.tables;
    std::vector<uint32_t> starts;
    for (auto& p : funcs) starts.push_back(p.first);
    std::unordered_set<uint32_t> targets;
    for (auto& p : funcs) for (uint32_t b : p.second.blocks) targets.insert(b);
    auto& why = stats.leftOriginal;
    std::vector<uint32_t> chosen;
    // pass 1: which functions can be recompiled
    for (size_t idx = 0; idx < starts.size(); idx++) {
        uint32_t f = starts[idx];
        if (opt.hooked.count(f)) { why["hooked by Sherman"]++; stats.leftList.push_back({ f, "hooked by Sherman" }); continue; }
        uint32_t nxt = idx + 1 < starts.size() ? starts[idx + 1] : im.textHi;
        if (nxt - f < 5) { why["too short"]++; stats.leftList.push_back({ f, "too short" }); continue; }
        bool near = false;
        for (uint32_t t = f + 1; t < f + 5; t++) if (targets.count(t)) near = true;
        if (near) { why["jumped into near its start"]++; stats.leftList.push_back({ f, "jumped into near its start" }); continue; }
        Lifter L(im, f, funcs.at(f), funcs, tables);
        L.Collect();
        const char* bad = L.decodeFailed ? "odd instruction" : nullptr;
        for (auto& p : L.insns) {
            if (bad) break;
            const x86::Insn& i = p.second.d;
            static const char* const odd[] = { "lcall", "retf", "out", "in", "les", "lds", "fnsave", "frstor", "iretd" };
            for (auto x : odd) if (!strcmp(i.mn, x)) bad = "odd instruction";
            if (bad) break;
            for (int k = 0; k < i.nops; k++) if (i.op[k].type == x86::OP_REG && x86::IsSeg(i.op[k].reg)) bad = "segment register";
            if (bad) break;
            if (p.second.kind == K_JTAB && !tables.count((uint32_t)i.op[0].disp)) bad = "unknown jump table";
        }
        if (bad) { why[bad]++; stats.leftList.push_back({ f, bad }); continue; }
        chosen.push_back(f);
    }
    // pass 2: the ones the lifter can do
    std::unordered_set<uint32_t> none;
    std::vector<uint32_t> order;
    for (size_t k = 0; k < chosen.size(); k++) {
        uint32_t f = chosen[k];
        Lifter L(im, f, funcs.at(f), funcs, tables);
        L.callable = &none; L.redirect = &opt.redirect; L.fast = opt.fast;
        string txt = L.Lift();
        if (txt.find("rc_unsupported(") != string::npos) {
            why["unsupported instruction"]++;
            size_t q = txt.find("rc_unsupported(");
            stats.leftList.push_back({ f, "unsupported instruction: " + txt.substr(q, txt.find(')', q) - q + 1) });
            continue;
        }
        order.push_back(f);
        if (progress && (k & 1023) == 0) progress((int)k, (int)(2 * chosen.size()));
    }
    std::unordered_set<uint32_t> final_(order.begin(), order.end());
    const std::unordered_set<uint32_t>& callable = opt.direct ? final_ : none;
    // the module
    fputs("// The recompiled game, made by Sherman from the player's own copy: not to be distributed.\n", w);
    fputs("#include \"rc_gen.h\"\n", w);
    for (uint32_t f : order) fprintf(w, "static void RCF_%x(RcCpu* c);\n", f);
    for (size_t k = 0; k < order.size(); k++) {
        uint32_t f = order[k];
        Lifter L(im, f, funcs.at(f), funcs, tables);
        L.callable = &callable; L.redirect = &opt.redirect; L.fast = opt.fast;
        string txt = L.Lift();
        fwrite(txt.data(), 1, txt.size(), w);
        if (progress && (k & 1023) == 0) progress((int)(chosen.size() + k), (int)(2 * chosen.size()));
    }
    fputs("static const RcEntry rc_fns[] = {\n", w);
    for (uint32_t f : order) fprintf(w, "    {0x%xu, RCF_%x},\n", f, f);
    fputs("};\nstatic const uint32_t rc_all[] = {\n", w);
    for (size_t k = 0; k < starts.size(); k += 8) {
        fputs("    ", w);
        for (size_t j = k; j < std::min(starts.size(), k + 8); j++) fprintf(w, j == k ? "0x%xu" : ", 0x%xu", starts[j]);
        fputs(",\n", w);
    }
    fputs("};\n", w);
    fputs("static void rc_bind(const RcRuntime* r) { rt = r; }\n", w);
    fprintf(w, "static const RcModule rc_mod = { RC_ABI_VERSION, 0x%xu, 0x%xu, %zuu, rc_fns, %zuu, rc_all, rc_bind };\n",
            im.stamp, im.imageSize, order.size(), starts.size());
    fputs("RC_EXPORT const RcModule* rc_module(void) { return &rc_mod; }\n", w);
    stats.recompiled = order.size();
    stats.total = starts.size();
    return !ferror(w);
}


// The whole game: every function the analysis found (those Sherman hooks too: Sherman's own code
// replaces them, but calls on to them through its trampolines, which then go to the recompiled
// ones), and the places inside functions that code may jump to (Analysis::inner). An instruction
// the lifter cannot do (found only in what the analysis took for code past a misread jump table)
// becomes a stop with a message, should it ever be reached.
static bool GenerateFast(const Image& im, const Analysis& an, const GenOptions& opt, FILE* w, GenStats& stats,
              void (*progress)(int, int)) {
    const auto& funcs = an.funcs;
    const auto& tables = an.tables;
    std::vector<uint32_t> starts;
    for (auto& p : funcs) starts.push_back(p.first);
    // entries not patched in the game's image: functions too short for the 5-byte jump, and the inner ones
    std::vector<std::pair<uint32_t, uint32_t>> inner;      // entry, the function whose code it is
    std::unordered_set<uint32_t> shortFns;
    for (size_t idx = 0; idx < starts.size(); idx++) {
        uint32_t nxt = idx + 1 < starts.size() ? starts[idx + 1] : im.textHi;
        if (nxt - starts[idx] < 5) shortFns.insert(starts[idx]);
    }
    for (auto& p : an.inner) inner.push_back(p);
    std::unordered_set<uint32_t> callable;
    if (opt.direct) for (uint32_t f : starts) if (!opt.hooked.count(f)) callable.insert(f);
    size_t total = starts.size() + inner.size(), done = 0;
    int traps = 0;
    fputs("// The recompiled game, made by Sherman from the player's own copy: not to be distributed.\n", w);
    fputs("#include \"rc_gen.h\"\n", w);
    for (uint32_t f : starts) fprintf(w, "static void RCF_%x(RcCpu* c);\n", f);
    for (auto& p : inner) fprintf(w, "static void RCF_%x(RcCpu* c);\n", p.first);
    std::map<uint32_t, std::vector<uint32_t>> innerOf;
    for (auto& p : inner) innerOf[p.second].push_back(p.first);
    stats.codeLo = im.textLo;
    stats.code.assign(im.textHi - im.textLo, 0);
    for (auto& t : tables) {
        if (im.InText(t.second.Lo(t.first))) stats.memRefs.push_back({ t.second.Lo(t.first), 4 * std::max<uint32_t>(t.second.count, 1) });
        if (t.second.hasIdx && im.InText(t.second.idx)) stats.memRefs.push_back({ t.second.idx, std::max<uint32_t>(t.second.idxn, 1) });
    }
    auto one = [&](uint32_t entry, uint32_t fn) {
        Lifter L(im, entry, funcs.at(fn), funcs, tables);
        L.callable = &callable; L.redirect = &opt.redirect; L.fast = true;
        if (entry == fn) { auto it = innerOf.find(fn); if (it != innerOf.end()) L.tries = it->second; }
        string txt = L.Lift();
        // (the code map: which bytes are instructions, and what they name as data in the code section)
        bool unpatched = shortFns.count(fn) != 0;
        for (auto& p : L.insns) {
            const x86::Insn& d = p.second.d;
            for (uint32_t b = 0; b < d.len; b++) {
                uint32_t a = d.addr + b;
                if (!im.InText(a)) continue;
                uint8_t& m = stats.code[a - im.textLo];
                uint8_t v = (uint8_t)((b == 0 ? 1 : 2) + (unpatched ? 2 : 0));
                if (m == 0 || (unpatched && m < 3)) m = v;
            }
            bool branch = p.second.kind != K_OP;
            for (int k = 0; k < d.nops; k++) {
                const x86::Op& o = d.op[k];
                if (o.type == x86::OP_MEM && o.seg != x86::FS && o.seg != x86::GS && im.InText((uint32_t)o.disp))
                    stats.memRefs.push_back({ (uint32_t)o.disp, o.size });
                else if (o.type == x86::OP_IMM && !branch && im.InText((uint32_t)o.imm))
                    stats.immRefs.push_back((uint32_t)o.imm);
            }
        }
        if (txt.find("rc_unsupported(") != string::npos) {
            traps++;
            size_t q = txt.find("rc_unsupported(");
            stats.leftList.push_back({ entry, "has an instruction it cannot do (a stop if reached): " + txt.substr(q, txt.find(')', q) - q + 1) });
        }
        fwrite(txt.data(), 1, txt.size(), w);
        if (progress && (++done & 1023) == 0) progress((int)done, (int)total);
    };
    for (uint32_t f : starts) one(f, f);
    for (auto& p : inner) one(p.first, p.second);
    fputs("static const RcEntry rc_fns[] = {\n", w);
    size_t nfns = 0;
    for (uint32_t f : starts) if (!shortFns.count(f)) { fprintf(w, "    {0x%xu, RCF_%x},\n", f, f); nfns++; }
    fputs("};\nstatic const RcEntry rc_inner[] = {\n", w);
    size_t ninner = 0;
    for (uint32_t f : starts) if (shortFns.count(f)) { fprintf(w, "    {0x%xu, RCF_%x},\n", f, f); ninner++; }
    for (auto& p : inner) { fprintf(w, "    {0x%xu, RCF_%x},\n", p.first, p.first); ninner++; }
    if (!ninner) fputs("    {0, 0},\n", w);
    fputs("};\nstatic const uint32_t rc_inner_parent[] = {\n", w);
    for (uint32_t f : starts) if (shortFns.count(f)) fputs("    0,\n", w);
    for (auto& p : inner) fprintf(w, "    0x%xu,\n", p.second);
    if (!ninner) fputs("    0,\n", w);
    fputs("};\nstatic const uint32_t rc_all[] = {\n", w);
    for (size_t k = 0; k < starts.size(); k += 8) {
        fputs("    ", w);
        for (size_t j = k; j < std::min(starts.size(), k + 8); j++) fprintf(w, j == k ? "0x%xu" : ", 0x%xu", starts[j]);
        fputs(",\n", w);
    }
    fputs("};\n", w);
    fputs("static void rc_bind(const RcRuntime* r) { rt = r; }\n", w);
    fprintf(w, "static const RcModule rc_mod = { RC_ABI_VERSION, 0x%xu, 0x%xu, %zuu, rc_fns, %zuu, rc_all, %zuu, rc_inner, rc_inner_parent, rc_bind };\n",
            im.stamp, im.imageSize, nfns, starts.size(), ninner);
    fputs("RC_EXPORT const RcModule* rc_module(void) { return &rc_mod; }\n", w);
    stats.recompiled = starts.size();
    stats.total = starts.size();
    stats.inner = inner.size();
    if (traps) stats.leftOriginal["recompiled with a stop for an instruction it cannot do"] = traps;
    return !ferror(w);
}

bool Generate(const Image& im, const Analysis& an, const GenOptions& opt, FILE* w, GenStats& stats,
              void (*progress)(int, int)) {
    return opt.fast ? GenerateFast(im, an, opt, w, stats, progress) : GenerateSlow(im, an, opt, w, stats, progress);
}

}  // namespace rc
