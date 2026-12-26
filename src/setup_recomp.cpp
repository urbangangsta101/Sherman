// Sherman setup - the game's code recompiled for the player's own computer (Stage 3; the same on
// Windows and Linux). From the player's own RainbowSix.exe (and RainbowSixMP.exe): its functions
// found (src/recomp/rc_analyze.cpp), written as C (rc_lift.cpp), and compiled by TinyCC, which
// comes with the setup, into Sherman-recomp-<game>.so beside Sherman. Sherman runs the game only
// from that: an installation without it is not finished (the setup stops with the reason), and
// Sherman will not start without it. Nothing of it is in the setup itself: it is made from the
// player's copy.
#include "lang.h"
#include "setup_core.h"
#include "recomp/rc_game.h"
#include "recomp/rc_retire.h"
#include "gameimage.h"
#include "rc_headers.h"
#include <algorithm>
#include <cstdio>

using namespace sfs;

static const SetupHost* s_h;
static int s_passes, s_base, s_total;
static void AnalysisProgress(const char*) { s_passes++; s_h->progress(s_base + std::min(s_passes, 12) * 3, s_total); }
static void GenProgress(int done, int total) { s_h->progress(s_base + 36 + (total ? done * 54 / total : 0), s_total); }

static bool WriteC(const std::string& path, const rc::Image& im, const rc::Analysis& an, const GameAddrs& g, rc::GenStats& st) {
    FILE* w = fopen(Native(path).c_str(), "wb");
    if (!w) return false;
    static char buf[1 << 20];
    setvbuf(w, buf, _IOFBF, sizeof buf);
    bool ok = rc::Generate(im, an, RcOptionsFor(g), w, st, GenProgress);
    return (fclose(w) == 0) && ok;
}

// The game's instructions taken out of the copy Sherman carries (rc_retire.h): Sherman runs only
// the recompiled code, so only what is read as data stays
static void Retire(GameImage& img, const rc::GenStats& st, const GameAddrs& g, bool eagleWatch) {
    for (auto& sec : img.sections) {
        uint32_t va = kGameImageBase + sec.rva;
        if (va > st.codeLo || va + sec.data.size() <= st.codeLo) continue;     // (the code section only)
        rc::RetireStats rs;
        rc::RetireCode(st, RcOptionsFor(g), va, sec.data, rs);
        s_h->status(TRF("  %s: the original code left out (%u KB of its %u KB of instructions; kept: %u bytes the game reads as data, %u that Sherman checks).",
                        eagleWatch ? "Eagle Watch" : "Rainbow Six", (unsigned)(rs.retired / 1024), (unsigned)(rs.code / 1024),
                        (unsigned)rs.keptData, (unsigned)(rs.keptHooks + rs.keptRedirects + rs.keptUnpatched)), false);
        return;
    }
}

// one game; false (why: what went wrong) leaves no library
static bool RecompileOne(const std::string& dst, const std::vector<uint8_t>& exe, bool eagleWatch, int step, std::string& why, GameImage& img) {
    const char* lib = RcLibraryName(eagleWatch);
    Remove(dst + lib);
    rc::Image im;
    if (!im.Load(exe, why)) return false;
    const GameAddrs* g = RcGameByStamp(im.stamp);
    if (!g) { why = TR("not a game Sherman knows"); return false; }
    s_passes = 0; s_base = step * 100;
    rc::Analysis an;
    rc::Analyze(im, an, AnalysisProgress);
    std::string work = dst + "Sherman setup - recompiling\\";
    if (IsDir(work)) DeleteTree(work);
    if (!MakeDirs(work)) { why = TRF("could not create %s", work.c_str()); return false; }
    bool ok = false;
    rc::GenStats st;
    std::string out;
    if (!WriteAll(work + "rc_abi.h", kRcAbiH, sizeof kRcAbiH - 1) || !WriteAll(work + "rc_gen.h", kRcGenH, sizeof kRcGenH - 1))
        why = TRF("could not write in %s", work.c_str());
    else if (!WriteC(work + "rc_game.c", im, an, *g, st))
        why = TRF("could not write %s (is the disk full?)", (work + "rc_game.c").c_str());
    else if (!s_h->writeCompiler(work))
        why = TR("this setup program is damaged (TinyCC is missing from it)");
    else {
        s_h->progress(s_base + 90, s_total);
        ok = s_h->runCompiler(work, { "-nostdinc", "-nostdlib", "-shared", "-I.", "rc_game.c", "libtcc1.a", "-o", "recompiled.so" }, out);
        if (!ok) {
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
            why = std::string(TR("TinyCC stopped")) + (out.empty() ? std::string() : ": " + out.substr(0, 300));
        } else if (!IsFile(work + "recompiled.so") || !Rename(work + "recompiled.so", dst + lib)) {
            ok = false; why = TRF("could not write %s", (dst + lib).c_str());
        }
    }
    DeleteTree(work);
    if (!ok) return false;
    s_h->progress(s_base + 100, s_total);
    s_h->status(TRF("  %s: %u of the game's %u functions recompiled (%s).", eagleWatch ? "Eagle Watch" : "Rainbow Six",
                    (unsigned)st.recompiled, (unsigned)st.total, lib), false);
    Retire(img, st, *g, eagleWatch);
    return true;
}

bool SetupRecompile(const std::string& dst, const std::vector<uint8_t>& exe, const std::vector<uint8_t>* ewExe, const SetupHost& h,
                    GameImage& img, GameImage* ewImg) {
    s_h = &h;
    s_total = ewExe ? 200 : 100;
    h.status(ewExe ? TR("Recompiling the game's code for this computer (Rainbow Six, then Eagle Watch) ...") : TR("Recompiling the game's code for this computer ..."), false);
    std::string why;
    if (!RecompileOne(dst, exe, false, 0, why, img)) {
        h.status(TRF("Rainbow Six could not be recompiled: %s. Sherman runs the game only from its recompiled code, so it is not installed.", why.c_str()), true);
        return false;
    }
    if (ewExe && ewImg && !RecompileOne(dst, *ewExe, true, 1, why, *ewImg)) {
        h.status(TRF("Eagle Watch could not be recompiled: %s. Sherman runs the game only from its recompiled code, so Eagle Watch is not installed.", why.c_str()), true);
        return false;
    }
    h.progress(s_total, s_total);
    return true;
}
