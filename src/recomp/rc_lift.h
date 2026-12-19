// Sherman - Stage 3: the game's functions as C (the setup's recompiler; the same as
// tools/recomp/lift.py and gen.py, whose output it reproduces byte for byte).
#pragma once
#include "rc_analyze.h"
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rc {

struct GenOptions {
    std::set<uint32_t> hooked;      // functions Sherman hooks: they stay original
    std::set<uint32_t> redirect;    // call sites Sherman redirects: followed at run time
    bool direct = true;             // false: every call through rc_call (to find faults)
    // true: the C made for speed with TinyCC (registers copied to and from the CPU state only
    // where needed, flags nobody reads not computed, a comparison and its jump as one test);
    // false: the C of tools/recomp/lift.py, line for line (to check the two against each other)
    bool fast = true;
};

struct GenStats {
    size_t recompiled = 0, total = 0, inner = 0;
    std::map<std::string, int> leftOriginal;    // reason -> functions
    std::vector<std::pair<uint32_t, std::string>> leftList;     // each function left, and why
    // what of the game's code section is code (for RetireCode, rc_retire.h): per byte of
    // [codeLo, codeLo + code.size()): 0 not an instruction (data, tables, padding), 1 the first
    // byte of an instruction, 2 another byte of one; 3/4 the same in a function whose entry is not
    // patched (too short for the jump: it may still run as it is)
    uint32_t codeLo = 0;
    std::vector<uint8_t> code;
    // the code section's places that instructions name as data: a memory operand's address
    // (with its size; a jump table: all of it), or an immediate that is not a place in the code
    std::vector<std::pair<uint32_t, uint32_t>> memRefs;
    std::vector<uint32_t> immRefs;
};

// writes the recompiled game as one C file (rc_game.c); false on a write error
bool Generate(const Image& im, const Analysis& an, const GenOptions& opt, FILE* out, GenStats& stats,
              void (*progress)(int done, int total) = nullptr);

}  // namespace rc
