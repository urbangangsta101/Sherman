// Sherman - Stage 3: the game's image, and the analysis that finds its functions (the setup's
// recompiler; the same as tools/recomp/analyze.py, which it is checked against).
#pragma once
#include "x86dec.h"
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace rc {

struct Section { std::string name; uint32_t va, vsize, rsize; };

struct Image {
    std::vector<uint8_t> mem;           // as loaded (zero past each section's data)
    uint32_t base = 0, entry = 0, stamp = 0, imageSize = 0;
    uint32_t textLo = 0, textHi = 0;
    std::vector<Section> sections;
    std::map<uint32_t, std::string> imports;    // IAT slot -> "DLL!name"
    bool Load(const std::vector<uint8_t>& file, std::string& err);
    bool InText(uint32_t a) const { return a >= textLo && a < textHi; }
    uint32_t U32(uint32_t va) const;
    uint8_t U8(uint32_t va) const { uint32_t o = va - base; return o < mem.size() ? mem[o] : 0; }
    const uint8_t* At(uint32_t va) const { return mem.data() + (va - base); }
    size_t Avail(uint32_t va) const { uint32_t o = va - base; return o < mem.size() ? mem.size() - o : 0; }
};

enum Kind : uint8_t { K_OP, K_RET, K_STOP, K_CALL, K_CALLI, K_CALLR, K_JMP, K_JMPI, K_JTAB, K_JMPR, K_JCC };

struct Ins {
    x86::Insn d;
    Kind kind = K_OP;
    uint32_t tgt = 0;
};
Kind KindOf(const x86::Insn& d, uint32_t* tgt);

struct Table { uint32_t count = 0; bool hasIdx = false; uint32_t idx = 0, idxn = 0; uint32_t func = 0, at = 0;
               bool back = false;     // read downwards from its address (neg index; jmp [index*4 + t]: MSVC's memmove)
               uint32_t Lo(uint32_t t) const { return back ? t - 4 * (count ? count - 1 : 0) : t; }
               uint32_t Entry(uint32_t t, uint32_t k) const { return back ? t - 4 * k : t + 4 * k; } };

struct Func {
    std::set<uint32_t> blocks;
    std::set<uint32_t> calls, tail;
    std::vector<uint32_t> tables;
    std::string why;
    int rets = 0;
};

struct Analysis {
    std::map<uint32_t, Func> funcs;
    std::map<uint32_t, Table> tables;
    std::vector<std::pair<uint32_t, uint32_t>> tableOrder;   // (unused: tables in the order found)
    int runs = 0;
    size_t instructions = 0;
    // places inside functions the code may jump to from elsewhere (a catch's continuation, which
    // a catch block returns in a register; addresses of code in the data): each gets an entry of
    // its own in the recompiled game, so that such a jump goes on in recompiled code.
    // place -> the function whose code it is in
    std::map<uint32_t, uint32_t> inner;
};

// the whole analysis (repeated while new jump tables turn up, as analyze.py)
void Analyze(const Image& im, Analysis& out, void (*progress)(const char*) = nullptr);

extern const char* const kNoReturn[];
bool IsNoReturn(const std::string& import);

}  // namespace rc
