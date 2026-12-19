// Sherman - Stage 3: the game's original code taken out of the copy Sherman carries (rc_retire.h).
#include "rc_retire.h"

namespace rc {

void RetireCode(const GenStats& st, const GenOptions& opt, uint32_t sectionVa, std::vector<uint8_t>& text, RetireStats& rs) {
    const uint32_t lo = st.codeLo, n = (uint32_t)st.code.size();
    std::vector<uint8_t> keep(n, 0);
    auto at = [&](uint32_t a) -> int { return a >= lo && a - lo < n ? (int)st.code[a - lo] : -1; };
    // the whole instruction around a byte
    auto keepInsn = [&](uint32_t a) -> size_t {
        if (at(a) <= 0) return 0;
        uint32_t s = a;
        while (s > lo && at(s) != 1 && at(s) != 3) s--;
        size_t k = 0;
        for (uint32_t b = s; b - lo < n && (b == s || at(b) == 2 || at(b) == 4); b++) { if (!keep[b - lo]) k++; keep[b - lo] = 1; }
        return k;
    };
    // what the game names as data
    for (auto& r : st.memRefs) {
        uint32_t size = r.second ? r.second : 1;      // (a jump table's first entry can lie in the instruction before it: MSVC's memmove)
        for (uint32_t b = r.first; b < r.first + size; b++) rs.keptData += keepInsn(b);
    }
    for (uint32_t a : st.immRefs) if (at(a) == 2 || at(a) == 4) rs.keptData += keepInsn(a);
    // what Sherman reads: its hooks' expected first bytes, the calls it redirects
    for (uint32_t f : opt.hooked)
        for (uint32_t b = f; b < f + 16; b++) if (at(b) > 0 && !keep[b - lo]) { keep[b - lo] = 1; rs.keptHooks++; }
    for (uint32_t c : opt.redirect)
        for (uint32_t b = c; b < c + 5; b++) if (at(b) > 0 && !keep[b - lo]) { keep[b - lo] = 1; rs.keptRedirects++; }
    // functions whose entry is not patched
    for (uint32_t i = 0; i < n; i++) if ((st.code[i] == 3 || st.code[i] == 4) && !keep[i]) { keep[i] = 1; rs.keptUnpatched++; }
    // the rest of the instructions
    for (uint32_t i = 0; i < n; i++) {
        if (!st.code[i]) continue;
        rs.code++;
        if (keep[i]) continue;
        uint32_t va = lo + i;
        if (va < sectionVa || va - sectionVa >= text.size()) continue;    // (past the stored bytes: zeros)
        text[va - sectionVa] = kRetiredByte;
        rs.retired++;
    }
}

}  // namespace rc
