// Sherman - Stage 3: the x86 decoder (see x86dec.h)
#include "x86dec.h"
#include <cstring>

namespace x86 {

static const char* const kRegNames[R_COUNT] = {
    "", "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi",
    "ax", "cx", "dx", "bx", "sp", "bp", "si", "di",
    "al", "cl", "dl", "bl", "ah", "ch", "dh", "bh",
    "st(0)", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)",
    "es", "cs", "ss", "ds", "fs", "gs",
};
const char* RegName(Reg r) { return r < R_COUNT ? kRegNames[r] : "?"; }

static Reg Gpr(int n, int size) {
    if (size == 4) return (Reg)(EAX + n);
    if (size == 2) return (Reg)(AX + n);
    return (Reg)(AL + n);        // al cl dl bl ah ch dh bh: the same order
}

namespace {
struct Rd {
    const uint8_t* p; size_t n; size_t i = 0; bool bad = false;
    uint8_t u8() { if (i >= n) { bad = true; return 0; } return p[i++]; }
    int8_t s8() { return (int8_t)u8(); }
    uint16_t u16() { uint16_t a = u8(); a |= (uint16_t)u8() << 8; return a; }
    int16_t s16() { return (int16_t)u16(); }
    uint32_t u32() { uint32_t a = u8(); a |= (uint32_t)u8() << 8; a |= (uint32_t)u8() << 16; a |= (uint32_t)u8() << 24; return a; }
};
struct ModRM { int mod, reg, rm; Op mem; };
}

// the ModR/M byte (and SIB, displacement); mem filled when mod != 3
static bool ReadModRM(Rd& r, ModRM& m, Reg seg) {
    uint8_t b = r.u8();
    m.mod = b >> 6; m.reg = (b >> 3) & 7; m.rm = b & 7;
    if (m.mod == 3) return !r.bad;
    Op& o = m.mem; o = Op(); o.type = OP_MEM; o.seg = seg;
    if (m.rm == 4) {
        uint8_t sib = r.u8();
        int ss = sib >> 6, idx = (sib >> 3) & 7, base = sib & 7;
        o.scale = (uint8_t)(1 << ss);
        if (idx != 4) o.index = (Reg)(EAX + idx);
        if (base == 5 && m.mod == 0) { o.disp = (int32_t)r.u32(); }
        else o.base = (Reg)(EAX + base);
    } else if (m.rm == 5 && m.mod == 0) {
        o.disp = (int32_t)r.u32();
    } else o.base = (Reg)(EAX + m.rm);
    if (m.mod == 1) o.disp = r.s8();
    else if (m.mod == 2) o.disp = (int32_t)r.u32();
    return !r.bad;
}

static Op RegOp(Reg reg, int size) { Op o; o.type = OP_REG; o.reg = reg; o.size = (uint8_t)size; return o; }
static Op ImmOp(int64_t v, int size) { Op o; o.type = OP_IMM; o.imm = v; o.size = (uint8_t)size; return o; }
static Op RmOp(const ModRM& m, int size) {
    if (m.mod == 3) return RegOp(Gpr(m.rm, size), size);
    Op o = m.mem; o.size = (uint8_t)size; return o;
}

static const char* const kAlu[8] = { "add", "or", "adc", "sbb", "and", "sub", "xor", "cmp" };
static const char* const kShift[8] = { "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar" };
static const char* const kCc[16] = { "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g" };
static char s_jcc[16][8], s_setcc[16][8];
static bool s_init = false;
static void Init() {
    for (int k = 0; k < 16; k++) {
        strcpy(s_jcc[k], "j"); strcat(s_jcc[k], kCc[k]);
        strcpy(s_setcc[k], "set"); strcat(s_setcc[k], kCc[k]);
    }
    s_init = true;
}

static bool Fpu(Rd& r, uint8_t opc, Reg seg, Insn& d) {
    ModRM m;
    if (!ReadModRM(r, m, seg)) return false;
    auto st = [](int i) { return RegOp((Reg)(ST0 + i), 10); };
    auto mem = [&](int size) { Op o = m.mem; o.size = (uint8_t)size; return o; };
    if (m.mod != 3) {
        static const char* const arith[8] = { "fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr" };
        static const char* const iarith[8] = { "fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr" };
        switch (opc) {
        case 0xd8: d.mn = arith[m.reg]; d.op[0] = mem(4); d.nops = 1; return true;
        case 0xdc: d.mn = arith[m.reg]; d.op[0] = mem(8); d.nops = 1; return true;
        case 0xda: d.mn = iarith[m.reg]; d.op[0] = mem(4); d.nops = 1; return true;
        case 0xde: d.mn = iarith[m.reg]; d.op[0] = mem(2); d.nops = 1; return true;
        case 0xd9: {
            static const char* const n[8] = { "fld", nullptr, "fst", "fstp", "fldenv", "fldcw", "fnstenv", "fnstcw" };
            static const int sz[8] = { 4, 0, 4, 4, 28, 2, 28, 2 };
            if (!n[m.reg]) return false;
            d.mn = n[m.reg]; d.op[0] = mem(sz[m.reg]); d.nops = 1; return true;
        }
        case 0xdb: {
            static const char* const n[8] = { "fild", "fisttp", "fist", "fistp", nullptr, "fld", nullptr, "fstp" };
            static const int sz[8] = { 4, 4, 4, 4, 0, 10, 0, 10 };
            if (!n[m.reg]) return false;
            d.mn = n[m.reg]; d.op[0] = mem(sz[m.reg]); d.nops = 1; return true;
        }
        case 0xdd: {
            static const char* const n[8] = { "fld", "fisttp", "fst", "fstp", "frstor", nullptr, "fnsave", "fnstsw" };
            static const int sz[8] = { 8, 8, 8, 8, 108, 0, 108, 2 };
            if (!n[m.reg]) return false;
            d.mn = n[m.reg]; d.op[0] = mem(sz[m.reg]); d.nops = 1; return true;
        }
        case 0xdf: {
            static const char* const n[8] = { "fild", "fisttp", "fist", "fistp", "fbld", "fild", "fbstp", "fistp" };
            static const int sz[8] = { 2, 2, 2, 2, 10, 8, 10, 8 };
            d.mn = n[m.reg]; d.op[0] = mem(sz[m.reg]); d.nops = 1; return true;
        }
        }
        return false;
    }
    int i = m.rm;
    switch (opc) {
    case 0xd8: {
        static const char* const n[8] = { "fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr" };
        d.mn = n[m.reg]; d.op[0] = st(i); d.nops = 1; return true;
    }
    case 0xdc: {
        static const char* const n[8] = { "fadd", "fmul", nullptr, nullptr, "fsubr", "fsub", "fdivr", "fdiv" };
        if (!n[m.reg]) return false;
        d.mn = n[m.reg]; d.op[0] = st(i); d.op[1] = st(0); d.nops = 2; return true;
    }
    case 0xde: {
        if (m.reg == 3) { if (i != 1) return false; d.mn = "fcompp"; return true; }
        static const char* const n[8] = { "faddp", "fmulp", nullptr, nullptr, "fsubrp", "fsubp", "fdivrp", "fdivp" };
        if (!n[m.reg]) return false;
        d.mn = n[m.reg]; d.op[0] = st(i); d.nops = 1; return true;
    }
    case 0xd9:
        switch (m.reg) {
        case 0: d.mn = "fld"; d.op[0] = st(i); d.nops = 1; return true;
        case 1: d.mn = "fxch"; d.op[0] = st(0); d.op[1] = st(i); d.nops = 2; return true;
        case 2: if (i == 0) { d.mn = "fnop"; return true; } return false;
        case 3: return false;
        }
        {
            static const char* const n[32] = {
                "fchs", "fabs", nullptr, nullptr, "ftst", "fxam", nullptr, nullptr,
                "fld1", "fldl2t", "fldl2e", "fldpi", "fldlg2", "fldln2", "fldz", nullptr,
                "f2xm1", "fyl2x", "fptan", "fpatan", "fxtract", "fprem1", "fdecstp", "fincstp",
                "fprem", "fyl2xp1", "fsqrt", "fsincos", "frndint", "fscale", "fsin", "fcos" };
            const char* nm = n[(m.reg - 4) * 8 + i];
            if (!nm) return false;
            d.mn = nm; return true;
        }
    case 0xda: if (m.reg == 5 && i == 1) { d.mn = "fucompp"; return true; } return false;
    case 0xdb:
        if (m.reg == 4 && i == 2) { d.mn = "fnclex"; return true; }
        if (m.reg == 4 && i == 3) { d.mn = "fninit"; return true; }
        return false;
    case 0xdd:
        switch (m.reg) {
        case 0: d.mn = "ffree"; d.op[0] = st(i); d.nops = 1; return true;
        case 2: d.mn = "fst"; d.op[0] = st(i); d.nops = 1; return true;
        case 3: d.mn = "fstp"; d.op[0] = st(i); d.nops = 1; return true;
        case 4: d.mn = "fucom"; d.op[0] = st(i); d.nops = 1; return true;
        case 5: d.mn = "fucomp"; d.op[0] = st(i); d.nops = 1; return true;
        }
        return false;
    case 0xdf:
        if (m.reg == 4 && i == 0) { d.mn = "fnstsw"; d.op[0] = RegOp(AX, 2); d.nops = 1; return true; }
        return false;
    }
    return false;
}

bool Decode(const uint8_t* p, size_t avail, uint32_t addr, Insn& d) {
    if (!s_init) Init();
    d = Insn(); d.addr = addr;
    Rd r{ p, avail < 16 ? avail : 16 };
    Reg seg = R_NONE; bool o16 = false; uint8_t rep = 0; bool lock = false;
    uint8_t opc;
    for (;;) {
        opc = r.u8();
        if (r.bad) return false;
        if (opc == 0x66) { o16 = true; continue; }
        if (opc == 0xf2 || opc == 0xf3) { rep = opc; continue; }
        if (opc == 0xf0) { lock = true; continue; }
        if (opc == 0x26) { seg = ES; continue; }
        if (opc == 0x2e) { seg = CS; continue; }
        if (opc == 0x36) { seg = SS; continue; }
        if (opc == 0x3e) { seg = DS; continue; }
        if (opc == 0x64) { seg = FS; continue; }
        if (opc == 0x65) { seg = GS; continue; }
        if (opc == 0x67) return false;              // 16-bit addressing: not in the games
        break;
    }
    if (lock) return false;
    int osz = o16 ? 2 : 4;
    ModRM m;
    auto done = [&]() { if (r.bad) return false; d.len = (uint8_t)r.i; return true; };
    auto two = [&](Op a, Op b) { d.op[0] = a; d.op[1] = b; d.nops = 2; };
    auto one = [&](Op a) { d.op[0] = a; d.nops = 1; };
    bool strOk = false;     // a rep prefix belongs only on string instructions

    if (opc < 0x40 && (opc & 7) < 6) {             // the eight ALU operations
        int op = opc >> 3, form = opc & 7;
        d.mn = kAlu[op];
        if (form < 4) {
            if (!ReadModRM(r, m, seg)) return false;
            int sz = (form & 1) ? osz : 1;
            Op rm = RmOp(m, sz), rg = RegOp(Gpr(m.reg, sz), sz);
            if (form < 2) two(rm, rg); else two(rg, rm);
        } else if (form == 4) two(RegOp(AL, 1), ImmOp(r.s8(), 1));
        else two(RegOp(Gpr(0, osz), osz), ImmOp(o16 ? r.s16() : (int32_t)r.u32(), osz));
        if (rep) return false;
        return done();
    }
    switch (opc) {
    case 0x06: d.mn = "push"; one(RegOp(ES, 2)); break;
    case 0x07: d.mn = "pop"; one(RegOp(ES, 2)); break;
    case 0x0e: d.mn = "push"; one(RegOp(CS, 2)); break;
    case 0x16: d.mn = "push"; one(RegOp(SS, 2)); break;
    case 0x17: d.mn = "pop"; one(RegOp(SS, 2)); break;
    case 0x1e: d.mn = "push"; one(RegOp(DS, 2)); break;
    case 0x1f: d.mn = "pop"; one(RegOp(DS, 2)); break;
    case 0x27: d.mn = "daa"; break;
    case 0x2f: d.mn = "das"; break;
    case 0x37: d.mn = "aaa"; break;
    case 0x3f: d.mn = "aas"; break;
    case 0x0f: {
        uint8_t b = r.u8();
        if (b >= 0x80 && b <= 0x8f) { d.mn = s_jcc[b - 0x80]; one(ImmOp((uint32_t)(addr + 0), 4)); int32_t rel = (int32_t)r.u32(); d.op[0].imm = (uint32_t)(addr + r.i + rel); if (o16) return false; break; }
        if (b >= 0x90 && b <= 0x9f) { if (!ReadModRM(r, m, seg)) return false; d.mn = s_setcc[b - 0x90]; one(RmOp(m, 1)); break; }
        switch (b) {
        case 0xa2: d.mn = "cpuid"; break;
        case 0x31: d.mn = "rdtsc"; break;
        case 0x0b: d.mn = "ud2"; break;
        case 0xaf: if (!ReadModRM(r, m, seg)) return false; d.mn = "imul"; two(RegOp(Gpr(m.reg, osz), osz), RmOp(m, osz)); break;
        case 0xb6: case 0xbe: if (!ReadModRM(r, m, seg)) return false; d.mn = b == 0xb6 ? "movzx" : "movsx"; two(RegOp(Gpr(m.reg, osz), osz), RmOp(m, 1)); break;
        case 0xb7: case 0xbf: if (!ReadModRM(r, m, seg)) return false; d.mn = b == 0xb7 ? "movzx" : "movsx"; two(RegOp(Gpr(m.reg, osz), osz), RmOp(m, 2)); break;
        case 0xa4: case 0xac: {
            if (!ReadModRM(r, m, seg)) return false;
            d.mn = b == 0xa4 ? "shld" : "shrd";
            d.op[0] = RmOp(m, osz); d.op[1] = RegOp(Gpr(m.reg, osz), osz); d.op[2] = ImmOp(r.u8(), 1); d.nops = 3; break;
        }
        case 0xa5: case 0xad: {
            if (!ReadModRM(r, m, seg)) return false;
            d.mn = b == 0xa5 ? "shld" : "shrd";
            d.op[0] = RmOp(m, osz); d.op[1] = RegOp(Gpr(m.reg, osz), osz); d.op[2] = RegOp(CL, 1); d.nops = 3; break;
        }
        default: return false;
        }
        if (rep) return false;
        return done();
    }
    default: break;
    }
    if (d.mn[0]) { if (rep) return false; return done(); }

    if (opc >= 0x40 && opc <= 0x4f) { d.mn = opc < 0x48 ? "inc" : "dec"; one(RegOp(Gpr(opc & 7, osz), osz)); }
    else if (opc >= 0x50 && opc <= 0x57) { d.mn = "push"; one(RegOp(Gpr(opc & 7, osz), osz)); }
    else if (opc >= 0x58 && opc <= 0x5f) { d.mn = "pop"; one(RegOp(Gpr(opc & 7, osz), osz)); }
    else if (opc >= 0x70 && opc <= 0x7f) { d.mn = s_jcc[opc - 0x70]; int8_t rel = r.s8(); one(ImmOp((uint32_t)(addr + r.i + rel), 4)); }
    else if (opc >= 0x91 && opc <= 0x97) { d.mn = "xchg"; two(RegOp(Gpr(opc & 7, osz), osz), RegOp(Gpr(0, osz), osz)); }
    else if (opc >= 0xb0 && opc <= 0xb7) { d.mn = "mov"; two(RegOp(Gpr(opc & 7, 1), 1), ImmOp(r.u8(), 1)); }
    else if (opc >= 0xb8 && opc <= 0xbf) { d.mn = "mov"; two(RegOp(Gpr(opc & 7, osz), osz), ImmOp(o16 ? r.u16() : r.u32(), osz)); }
    else if (opc >= 0xd8 && opc <= 0xdf) { if (o16 || rep) return false; if (!Fpu(r, opc, seg, d)) return false; return done(); }
    else switch (opc) {
    case 0x60: d.mn = o16 ? "pushaw" : "pushal"; break;
    case 0x61: d.mn = o16 ? "popaw" : "popal"; break;
    case 0x68: d.mn = "push"; one(ImmOp(o16 ? r.s16() : (int32_t)r.u32(), osz)); break;
    case 0x6a: d.mn = "push"; one(ImmOp(r.s8(), osz)); break;
    case 0x69: case 0x6b: {
        if (!ReadModRM(r, m, seg)) return false;
        d.mn = "imul";
        d.op[0] = RegOp(Gpr(m.reg, osz), osz); d.op[1] = RmOp(m, osz);
        int64_t v = opc == 0x6b ? (int64_t)r.s8() : (o16 ? (int64_t)r.s16() : (int64_t)(int32_t)r.u32());
        d.op[2] = ImmOp(v, osz); d.nops = 3; break;
    }
    case 0x80: case 0x81: case 0x83: {
        if (!ReadModRM(r, m, seg)) return false;
        int sz = opc == 0x80 ? 1 : osz;
        d.mn = kAlu[m.reg];
        int64_t v = opc == 0x81 ? (o16 ? (int64_t)r.s16() : (int64_t)(int32_t)r.u32()) : (int64_t)r.s8();
        two(RmOp(m, sz), ImmOp(v, sz)); break;
    }
    case 0x84: case 0x85: { if (!ReadModRM(r, m, seg)) return false; int sz = opc == 0x84 ? 1 : osz; d.mn = "test"; two(RmOp(m, sz), RegOp(Gpr(m.reg, sz), sz)); break; }
    case 0x86: case 0x87: { if (!ReadModRM(r, m, seg)) return false; int sz = opc == 0x86 ? 1 : osz; d.mn = "xchg"; two(RmOp(m, sz), RegOp(Gpr(m.reg, sz), sz)); break; }
    case 0x88: case 0x89: { if (!ReadModRM(r, m, seg)) return false; int sz = opc == 0x88 ? 1 : osz; d.mn = "mov"; two(RmOp(m, sz), RegOp(Gpr(m.reg, sz), sz)); break; }
    case 0x8a: case 0x8b: { if (!ReadModRM(r, m, seg)) return false; int sz = opc == 0x8a ? 1 : osz; d.mn = "mov"; two(RegOp(Gpr(m.reg, sz), sz), RmOp(m, sz)); break; }
    case 0x8c: { if (!ReadModRM(r, m, seg)) return false; if (m.reg > 5) return false; d.mn = "mov"; two(RmOp(m, m.mod == 3 ? osz : 2), RegOp((Reg)(ES + m.reg), 2)); break; }
    case 0x8e: { if (!ReadModRM(r, m, seg)) return false; if (m.reg > 5 || m.reg == 1) return false; d.mn = "mov"; two(RegOp((Reg)(ES + m.reg), 2), RmOp(m, m.mod == 3 ? osz : 2)); break; }
    case 0x8d: { if (!ReadModRM(r, m, seg)) return false; if (m.mod == 3) return false; d.mn = "lea"; two(RegOp(Gpr(m.reg, osz), osz), RmOp(m, osz)); break; }
    case 0x8f: { if (!ReadModRM(r, m, seg)) return false; if (m.reg != 0) return false; d.mn = "pop"; one(RmOp(m, osz)); break; }
    case 0x90: d.mn = "nop"; if (rep == 0xf3) return false; break;
    case 0x98: d.mn = o16 ? "cbw" : "cwde"; break;
    case 0x99: d.mn = o16 ? "cwd" : "cdq"; break;
    case 0x9a: { d.mn = "lcall"; r.u32(); r.u16(); break; }
    case 0x9b: d.mn = "wait"; break;
    case 0x9c: d.mn = o16 ? "pushf" : "pushfd"; break;
    case 0x9d: d.mn = o16 ? "popf" : "popfd"; break;
    case 0x9e: d.mn = "sahf"; break;
    case 0x9f: d.mn = "lahf"; break;
    case 0xa0: case 0xa1: { int sz = opc == 0xa0 ? 1 : osz; Op mo; mo.type = OP_MEM; mo.seg = seg; mo.disp = (int32_t)r.u32(); mo.size = (uint8_t)sz; d.mn = "mov"; two(RegOp(Gpr(0, sz), sz), mo); break; }
    case 0xa2: case 0xa3: { int sz = opc == 0xa2 ? 1 : osz; Op mo; mo.type = OP_MEM; mo.seg = seg; mo.disp = (int32_t)r.u32(); mo.size = (uint8_t)sz; d.mn = "mov"; two(mo, RegOp(Gpr(0, sz), sz)); break; }
    case 0xa4: d.mn = "movsb"; strOk = true; break;
    case 0xa5: d.mn = o16 ? "movsw" : "movsd"; strOk = true; break;
    case 0xa6: d.mn = "cmpsb"; strOk = true; break;
    case 0xa7: d.mn = o16 ? "cmpsw" : "cmpsd"; strOk = true; break;
    case 0xa8: d.mn = "test"; two(RegOp(AL, 1), ImmOp(r.u8(), 1)); break;
    case 0xa9: d.mn = "test"; two(RegOp(Gpr(0, osz), osz), ImmOp(o16 ? r.s16() : (int32_t)r.u32(), osz)); break;
    case 0xaa: d.mn = "stosb"; strOk = true; break;
    case 0xab: d.mn = o16 ? "stosw" : "stosd"; strOk = true; break;
    case 0xac: d.mn = "lodsb"; strOk = true; break;
    case 0xad: d.mn = o16 ? "lodsw" : "lodsd"; strOk = true; break;
    case 0xae: d.mn = "scasb"; strOk = true; break;
    case 0xaf: d.mn = o16 ? "scasw" : "scasd"; strOk = true; break;
    case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        if (!ReadModRM(r, m, seg)) return false;
        int sz = (opc & 1) ? osz : 1;
        d.mn = kShift[m.reg];
        Op cnt = opc <= 0xc1 ? ImmOp(r.u8(), 1) : opc <= 0xd1 ? ImmOp(1, 1) : RegOp(CL, 1);
        two(RmOp(m, sz), cnt); break;
    }
    case 0xc2: d.mn = "ret"; one(ImmOp(r.u16(), 2)); break;
    case 0xc3: d.mn = "ret"; if (rep == 0xf3) { rep = 0; strOk = true; } break;    // (rep ret: Capstone reads "ret"... kept as ret)
    case 0xc4: case 0xc5: { if (!ReadModRM(r, m, seg)) return false; if (m.mod == 3) return false; d.mn = opc == 0xc4 ? "les" : "lds"; two(RegOp(Gpr(m.reg, osz), osz), RmOp(m, 6)); break; }
    case 0xc6: case 0xc7: { if (!ReadModRM(r, m, seg)) return false; if (m.reg != 0) return false; int sz = opc == 0xc6 ? 1 : osz;
        int64_t v = sz == 1 ? (int64_t)r.u8() : (o16 ? (int64_t)r.u16() : (int64_t)r.u32()); d.mn = "mov"; two(RmOp(m, sz), ImmOp(v, sz)); break; }
    case 0xc8: d.mn = "enter"; r.u16(); r.u8(); break;
    case 0xc9: d.mn = "leave"; break;
    case 0xca: d.mn = "retf"; one(ImmOp(r.u16(), 2)); break;
    case 0xcb: d.mn = "retf"; break;
    case 0xcc: d.mn = "int3"; break;
    case 0xcd: d.mn = "int"; one(ImmOp(r.u8(), 1)); break;
    case 0xce: d.mn = "into"; break;
    case 0xcf: d.mn = "iretd"; break;
    case 0xd4: d.mn = "aam"; r.u8(); break;
    case 0xd5: d.mn = "aad"; r.u8(); break;
    case 0xd7: d.mn = "xlatb"; break;
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: {
        static const char* const n[4] = { "loopne", "loope", "loop", "jecxz" };
        d.mn = n[opc - 0xe0]; int8_t rel = r.s8(); one(ImmOp((uint32_t)(addr + r.i + rel), 4));
        if (o16) return false;
        break;
    }
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: d.mn = opc < 0xe6 ? "in" : "out"; r.u8(); break;
    case 0xec: case 0xed: case 0xee: case 0xef: d.mn = opc < 0xee ? "in" : "out"; break;
    case 0xe8: { d.mn = "call"; int32_t rel = (int32_t)r.u32(); one(ImmOp((uint32_t)(addr + r.i + rel), 4)); if (o16) return false; break; }
    case 0xe9: { d.mn = "jmp"; int32_t rel = (int32_t)r.u32(); one(ImmOp((uint32_t)(addr + r.i + rel), 4)); if (o16) return false; break; }
    case 0xea: d.mn = "ljmp"; r.u32(); r.u16(); break;
    case 0xeb: { d.mn = "jmp"; int8_t rel = r.s8(); one(ImmOp((uint32_t)(addr + r.i + rel), 4)); break; }
    case 0xf4: d.mn = "hlt"; break;
    case 0xf5: d.mn = "cmc"; break;
    case 0xf6: case 0xf7: {
        if (!ReadModRM(r, m, seg)) return false;
        int sz = opc == 0xf6 ? 1 : osz;
        static const char* const n[8] = { "test", "test", "not", "neg", "mul", "imul", "div", "idiv" };
        d.mn = n[m.reg];
        if (m.reg < 2) two(RmOp(m, sz), ImmOp(sz == 1 ? (int64_t)r.u8() : (o16 ? (int64_t)r.s16() : (int64_t)(int32_t)r.u32()), sz));
        else one(RmOp(m, sz));
        break;
    }
    case 0xf8: d.mn = "clc"; break;
    case 0xf9: d.mn = "stc"; break;
    case 0xfa: d.mn = "cli"; break;
    case 0xfb: d.mn = "sti"; break;
    case 0xfc: d.mn = "cld"; break;
    case 0xfd: d.mn = "std"; break;
    case 0xfe: { if (!ReadModRM(r, m, seg)) return false; if (m.reg > 1) return false; d.mn = m.reg ? "dec" : "inc"; one(RmOp(m, 1)); break; }
    case 0xff: {
        if (!ReadModRM(r, m, seg)) return false;
        switch (m.reg) {
        case 0: d.mn = "inc"; one(RmOp(m, osz)); break;
        case 1: d.mn = "dec"; one(RmOp(m, osz)); break;
        case 2: d.mn = "call"; one(RmOp(m, 4)); break;
        case 4: d.mn = "jmp"; one(RmOp(m, 4)); break;
        case 6: d.mn = "push"; one(RmOp(m, osz)); break;
        default: return false;     // far call/jmp through memory
        }
        break;
    }
    default: return false;
    }
    if (rep && !strOk) return false;
    d.rep = rep;
    return done();
}

}  // namespace x86
