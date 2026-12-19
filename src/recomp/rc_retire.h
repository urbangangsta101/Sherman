// Sherman - Stage 3: the game's original code taken out of the copy Sherman carries.
//
// Sherman runs the game only from its recompiled code, so the instructions of the game's code
// section are not needed in Sherman.exe: the setup writes them as 0xF4 bytes (HLT, which a
// program cannot run: should anything ever reach one, Sherman stops and says where). What stays
// is what is read as data or by Sherman itself:
//   - every byte that is not an instruction (jump tables, data and padding in the code section);
//   - instructions whose bytes the game names as data (a memory operand or a pointer into them);
//   - the first bytes of the functions Sherman hooks (it checks them before it hooks) and the
//     call instructions it redirects (the recompiled code follows the call's target);
//   - the functions whose entry the recompiled game does not patch (too short for the jump).
// Each function's entry gets the jump to its recompiled code when Sherman starts, as before.
#pragma once
#include "rc_lift.h"
#include <string>
#include <vector>

namespace rc {

struct RetireStats {
    size_t code = 0;        // instruction bytes
    size_t retired = 0;     // of them, written as 0xF4
    size_t keptHooks = 0, keptRedirects = 0, keptUnpatched = 0, keptData = 0;
};

// text: the code section's bytes as stored (from the section's start, sectionVa; the stored data
// may stop short of the section's end: what is past it is zeros, which stay)
void RetireCode(const GenStats& st, const GenOptions& opt, uint32_t sectionVa, std::vector<uint8_t>& text, RetireStats& rs);

static const uint8_t kRetiredByte = 0xF4;   // HLT

}  // namespace rc
