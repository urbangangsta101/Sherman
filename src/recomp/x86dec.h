// Sherman - Stage 3: a decoder for the 32-bit x86 code of the games (the instructions a 1998
// compiler and its C runtime use: integer, string and x87). Names and operands as Capstone gives
// them (the tools in tools/recomp were written with Capstone; this one is checked against it
// over all of the games' code). Anything else is not decoded (MMX, SSE and so on: none of it in
// the games), which the analysis takes as "not code".
#pragma once
#include <cstdint>
#include <cstddef>

namespace x86 {

enum Reg : uint8_t {
    R_NONE = 0,
    EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI,
    AX, CX, DX, BX, SP, BP, SI, DI,
    AL, CL, DL, BL, AH, CH, DH, BH,
    ST0, ST1, ST2, ST3, ST4, ST5, ST6, ST7,
    ES, CS, SS, DS, FS, GS,
    R_COUNT
};
const char* RegName(Reg r);
inline bool IsSt(Reg r) { return r >= ST0 && r <= ST7; }
inline int StIndex(Reg r) { return r - ST0; }
inline bool IsSeg(Reg r) { return r >= ES && r <= GS; }

enum OpType : uint8_t { OP_NONE = 0, OP_REG = 1, OP_IMM = 2, OP_MEM = 3 };

struct Op {
    OpType type = OP_NONE;
    uint8_t size = 0;           // bytes
    Reg reg = R_NONE;           // OP_REG
    Reg base = R_NONE, index = R_NONE, seg = R_NONE;   // OP_MEM (seg: only when an override was given)
    uint8_t scale = 1;
    int32_t disp = 0;
    int64_t imm = 0;            // OP_IMM (sign-extended as Capstone gives it)
};

struct Insn {
    uint32_t addr = 0;
    uint8_t len = 0;
    const char* mn = "";        // the mnemonic, as Capstone's (without a rep prefix)
    uint8_t rep = 0;            // 0xf3 or 0xf2 when given (a string instruction's rep / repne)
    uint8_t nops = 0;
    Op op[3];
};

// decodes one instruction from at most 16 bytes; false: not an instruction this decoder knows
bool Decode(const uint8_t* p, size_t avail, uint32_t addr, Insn& out);

}  // namespace x86
