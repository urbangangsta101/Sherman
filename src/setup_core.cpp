// Sherman setup - the installation itself, shared by the Windows setup (setup.cpp) and the Linux
// one (setup_linux.cpp); see setup_core.h. Moved from setup.cpp unchanged but for the file
// functions (sfs::), the messages that name the program, and the parts each setup does its own
// way (writing the program and its libraries, the Eagle Watch launcher).
#include "setup_core.h"
#include "lang.h"
#include "gameimage.h"
#include "gogsetup.h"
#include "discimage.h"
#include "ewfiles.h"
#include "r6files.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <set>
#include <map>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace sfs;

const char* const kSetupLanguages[3] = { "english", "french", "german" };
#define kLanguages kSetupLanguages

// the install's choices, for the code moved from setup.cpp
static std::string s_srcDir, s_dstDir, s_ewDir, s_language, s_defaultDst;
static bool s_doMigrate = false, s_doPlans = false, s_doEW = false, s_doEwSaves = false, s_doEwPlans = false, s_quiet = false;
static const SetupHost* H = nullptr;
static void Status(const std::string& s) { H->status(s, false); }
static void StatusError(const std::string& s) { H->status(s, true); }
static void Progress(int done, int total) { H->progress(done, total); }

// the plans that come with the game (data\plan, v1.04): any other file there is the player's own
static const char* kGamePlans[] = {
    "m12.pln", "citystreet.pln", "deathmatch.pln", "demolitions_area.pln",
    "killhouse_2story.pln", "killhouse_multiple.pln", "killhouse_office.pln", "killhouse_single.pln",
    "m00_fm_door_breaching.pln", "m00_fm_fire_movement.pln", "m00_fm_grenade_practice.pln", "m00_fm_obstacle_course.pln",
    "m00_fm_obtacle_course.pln", "m00_fm_shooting_range_1.pln", "m00_fm_shooting_range_2.pln", "m00_hr_office2.pln",
    "m00_hr_office3.pln", "m00_hr_office_1.pln", "m00_hr_office_2.pln", "m00_hr_office_3.pln",
    "m00_hr_twostory_1.pln", "m00_hr_twostory_2.pln", "m00_hr_twostory_3.pln", "m00_obstacle_course.pln",
    "m00_ot_city_street.pln", "m00_ot_demolitions.pln", "m00_ot_double_room.pln", "m00_ot_office.pln",
    "m00_ot_shooting_range.pln", "m00_ot_single_room.pln", "m00_ot_two_story.pln", "m00_rc_double_room_1.pln",
    "m00_rc_double_room_2.pln", "m00_rc_double_room_3.pln", "m00_rc_single_room_1.pln", "m00_rc_single_room_2.pln",
    "m00_rc_single_room_3.pln", "m01.pln", "m02.pln", "m03.pln",
    "m04.pln", "m05.pln", "m06.pln", "m07.pln",
    "m08.pln", "m09.pln", "m10.pln", "m11.pln",
    "m13.pln", "m14.pln", "m15.pln", "m16.pln",
    "range.pln"
};
static bool IsGamePlan(const std::string& lowerName) {
    for (const char* p : kGamePlans) if (lowerName == p) return true;
    return false;
}

// ------------------------------------------------------------------ Eagle Watch
static bool EagleWatchInstalledIn(const std::string& r6) {   // the mission pack installed into the Rainbow Six folder
    return IsFile(Slash(r6) + "RainbowSixMP.exe") && IsDir(Slash(r6) + "data\\map\\mp01");
}
static std::string EagleWatchMediaExe(const std::string& dir, const std::string& lang) {
    std::string d = Slash(dir);
    std::string sub = lang == "german" ? "GERMAN" : lang == "french" ? "FRENCH" : "ENGLISH";
    if (IsFile(d + sub + "\\RainbowSixMP.exe")) return d + sub + "\\RainbowSixMP.exe";
    if (IsFile(d + "ENGLISH\\RainbowSixMP.exe") && lang != "german") return d + "ENGLISH\\RainbowSixMP.exe";
    if (IsFile(d + "RainbowSixMP.exe")) return d + "RainbowSixMP.exe";
    return "";
}
static bool EagleWatchMedia(const std::string& dir) {
    if (dir.empty() || !IsDir(Slash(dir) + "data")) return false;
    for (const char* l : kLanguages) if (!EagleWatchMediaExe(dir, l).empty()) return true;
    return false;
}
// an image of the Eagle Watch CD (a .cue and its .bin files, a .bin, an .iso): its data folder and
// RainbowSixMP.exe where the CD has them (see EagleWatchMediaExe)
static bool EagleWatchImage(const std::string& path) {
    if (path.empty() || !IsFile(FullPath(path)) || !disc::IsImageName(path)) return false;
    std::vector<disc::Entry> list; std::string err;
    if (!disc::List(FullPath(path), list, err)) return false;
    bool data = false, exe = false;
    for (auto& e : list) {
        std::string l = Lower(e.path);
        if (e.dir && l == "data") data = true;
        if (!e.dir && (l == "english\\rainbowsixmp.exe" || l == "french\\rainbowsixmp.exe" || l == "german\\rainbowsixmp.exe" || l == "rainbowsixmp.exe")) exe = true;
    }
    return data && exe;
}
// the languages a Rainbow Six folder has text in (data\text\interface\<language>); the GOG
// installer: English (the only one GOG's has)
static const char* const kLanguageNames[3] = { "English", "French", "German" };
static void RainbowSixLanguages(const std::string& r6, bool have[3]) {
    for (int i = 0; i < 3; i++) have[i] = false;
    if (r6.empty()) return;
    std::string full = FullPath(r6);
    if (IsFile(full)) { have[0] = true; return; }
    for (int i = 0; i < 3; i++) have[i] = IsDir(Slash(full) + "data\\text\\interface\\" + kLanguages[i]) || IsDir(Slash(full) + "data\\text\\mission\\" + kLanguages[i]);
}
// what the Rainbow Six box points at: 0 nothing usable found, 1 a folder with a usable v1.04
// RainbowSix.exe, 2 the GOG installer, 3 a folder whose RainbowSix.exe cannot be used (why: the
// reason). (The last answer is kept: the window asks with each change to the box.)
static int RainbowSixKind(const std::string& path, std::string* why) {
    static std::string lastPath; static uint64_t lastSize = 0; static int lastKind = 0; static std::string lastWhy;
    if (path.empty()) return 0;
    std::string full = FullPath(path), exe = Slash(full) + "RainbowSix.exe";
    bool file = IsFile(full);
    std::vector<uint8_t> b;
    if (!file && !IsFile(exe)) return 0;
    if (file) {
        if (full == lastPath) { if (why) *why = lastWhy; return lastKind; }
        lastPath = full; lastWhy.clear(); lastKind = GogIsInstaller(full) ? 2 : 0;
        return lastKind;
    }
    if (!ReadAll(exe, b)) return 0;
    if (exe == lastPath && b.size() == lastSize) { if (why) *why = lastWhy; return lastKind; }
    GameImage img; std::string w;
    lastPath = exe; lastSize = b.size();
    lastKind = ParseGameExe(b, img, w) ? 1 : 3; lastWhy = w;
    if (why) *why = w;
    return lastKind;
}
// the language of a Rainbow Six folder: its text folders
static std::string DetectLanguage(const std::string& r6) {
    for (const char* l : kLanguages) if (IsDir(Slash(r6) + "data\\text\\interface\\" + l)) return l;
    return "english";
}
// A plan of the player's for an Eagle Watch mission: its first line names the map, one of Eagle
// Watch's own (not one Rainbow Six has too)
static bool PlanForEagleWatch(const std::string& path) {
    static std::set<std::string> maps;
    if (maps.empty()) {
        std::set<std::string> r6;
        for (const char* f : kRainbowSixFiles) { std::string l = f; if (l.size() > 4 && l.compare(l.size() - 4, 4, ".map") == 0) r6.insert(l.substr(l.find_last_of('\\') + 1)); }
        for (const char* e : kEagleWatchFiles) {
            std::string l = e[0] == '*' ? e + 1 : e;
            if (l.size() > 4 && l.compare(l.size() - 4, 4, ".map") == 0) { std::string b = l.substr(l.find_last_of('\\') + 1); if (!r6.count(b)) maps.insert(b); }
        }
    }
    std::vector<uint8_t> d;
    if (!ReadAll(path, d)) return false;
    std::string first;
    for (size_t i = 0; i < d.size() && i < 200 && d[i] != '\r' && d[i] != '\n'; i++) first += (char)tolower(d[i]);
    while (!first.empty() && first.back() == ' ') first.pop_back();
    return maps.count(first) != 0;
}
// a path in a language folder (text\...\german\..., sound\German\...): which language ("" if none)
static std::string PathLanguage(const std::string& lowerPath) {
    for (const char* l : kLanguages) {
        std::string seg = std::string("\\") + l + "\\";
        if (lowerPath.find(seg) != std::string::npos || lowerPath.compare(0, strlen(l) + 1, std::string(l) + "\\") == 0) return l;
    }
    return "";
}
// Eagle Watch installed in the Rainbow Six folder: the language (or languages) its own text and
// speech are there in. counts[i]: how many of Eagle Watch's files in kLanguages[i] are present.
static std::string DetectEwLanguage(const std::string& r6, int* languagesPresent = nullptr) {
    // (by the share of each language's files that are there: the languages have different counts;
    // a tie goes to the language of Rainbow Six's own text)
    int counts[3] = {}, totals[3] = {};
    std::string d = Slash(r6) + "data\\";
    for (const char* e : kEagleWatchFiles) {
        std::string f = e[0] == '*' ? e + 1 : e;
        std::string l = PathLanguage(f);
        for (int i = 0; i < 3; i++) if (l == kLanguages[i]) { totals[i]++; if (IsFile(d + f)) counts[i]++; }
    }
    std::string r6Lang = DetectLanguage(r6);
    int best = -1, present = 0;
    auto share = [&](int i) { return totals[i] ? (double)counts[i] / totals[i] : 0.0; };
    for (int i = 0; i < 3; i++) {
        if (!counts[i]) continue;
        present++;
        if (best < 0 || share(i) > share(best) + 1e-9 || (fabs(share(i) - share(best)) <= 1e-9 && r6Lang == kLanguages[i])) best = i;
    }
    if (languagesPresent) *languagesPresent = present;
    return best < 0 ? r6Lang : kLanguages[best];
}

// ------------------------------------------------------------------ the installation
// rel (lower case, under base) as the folder spells it, one name at a time
static std::string SourceSpelling(const std::string& base, const std::string& rel) {
    std::string out, at = base;
    size_t i = 0;
    while (i <= rel.size()) {
        size_t j = rel.find('\\', i);
        if (j == std::string::npos) j = rel.size();
        std::string part = rel.substr(i, j - i);
        std::string found = ActualName(at + part);
        if (!found.empty() && Lower(found) == Lower(part)) part = found;
        out += part; at += part;
        if (j < rel.size()) { out += '\\'; at += '\\'; }
        i = j + 1;
    }
    return out;
}

// The language chosen goes into the new Sherman.ini ([Game] Language, the game's own setting: its
// place in data\\text\\languages.dir), so the game shows that language's text even where the copy
// has others too (Sherman otherwise takes the first one it finds installed). Nothing else of the
// file is changed; the rest of it Sherman writes when it first runs.
static void WriteLanguage(const std::string& dst, const std::string& src, const std::string& lang) {
    std::vector<std::string> names;
    std::vector<uint8_t> b;
    if (ReadAll(src + "data\\text\\languages.dir", b)) {
        std::string t(b.begin(), b.end());
        size_t pos = 0;
        while (pos < t.size()) {
            size_t e = t.find('\n', pos); std::string line = t.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            pos = e == std::string::npos ? t.size() : e + 1;
            size_t q = line.find('"'), c = line.find("//");
            if (q == std::string::npos || (c != std::string::npos && c < q)) continue;
            size_t q2 = line.find('"', q + 1);
            if (q2 != std::string::npos && q2 > q + 1) names.push_back(Lower(line.substr(q + 1, q2 - q - 1)));
        }
    }
    if (names.empty()) names = { "english", "french", "german", "spanish" };
    int index = -1;
    for (size_t i = 0; i < names.size(); i++) if (names[i] == lang) { index = (int)i; break; }
    if (index < 0) return;
    std::string ini = dst + "Sherman.ini", value = "Language=dword:" + std::to_string(index);
    std::vector<uint8_t> old; std::string text;
    if (ReadAll(ini, old)) text.assign(old.begin(), old.end());
    // the [Game] section's Language line replaced, or added under [Game] (the section added if missing)
    std::vector<std::string> lines; size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos); std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line); pos = e == std::string::npos ? text.size() : e + 1;
    }
    bool inGame = false, done = false; int gameAt = -1;
    for (size_t i = 0; i < lines.size() && !done; i++) {
        std::string l = Lower(lines[i]);
        if (!l.empty() && l[0] == '[') { inGame = l.compare(0, 6, "[game]") == 0; if (inGame) gameAt = (int)i; continue; }
        if (inGame && l.compare(0, 9, "language=") == 0) { lines[i] = value; done = true; }
    }
    if (!done) {
        if (gameAt >= 0) lines.insert(lines.begin() + gameAt + 1, value);
        else { if (!lines.empty() && !lines.back().empty()) lines.push_back(""); lines.push_back("[Game]"); lines.push_back(value); }
    }
    std::string out;
    for (auto& l : lines) out += l + "\r\n";
    if (WriteAll(ini, out.data(), out.size())) Status(TRF("  Language: %s (Sherman.ini)", lang.c_str()));
    else StatusError(TRF("Could not write %s", ini.c_str()));
}

// A map's room file (map\<name>.SHT, which the game works out from the map and keeps) is read
// when it is dated no older than its map (<name>.map); an older one the game makes again, at
// some 10 seconds on a Steam Deck, the first time the mission loads. The game's own files come
// together: unpacked from the GOG installer (dated in the order they come out) or copied from a
// folder whose dates are in another order, a room file can be a moment older than its map, so it
// is dated after it, and the game uses the one it came with.
static void RoomFilesAfterMaps(const std::string& mapDir) {
    if (!sfs::IsDir(mapDir)) return;
    std::vector<std::string> files, dirs;
    sfs::ListTree(mapDir, "", files, dirs);
    std::map<std::string, std::string> maps;            // (lower case, without ".map") -> its name
    for (auto& f : files) { std::string l = sfs::Lower(f); if (l.size() > 4 && l.compare(l.size() - 4, 4, ".map") == 0) maps[l.substr(0, l.size() - 4)] = f; }
    int n = 0;
    for (auto& f : files) {
        std::string l = sfs::Lower(f);
        if (l.size() <= 4 || l.compare(l.size() - 4, 4, ".sht") != 0) continue;
        auto m = maps.find(l.substr(0, l.size() - 4));
        if (m != maps.end() && sfs::DateAfter(mapDir + f, mapDir + m->second)) n++;
    }
    if (n) Status(TRF("  %d map room files (.SHT) dated after their maps, so the game uses them as they come.", n));
}

static bool Install() {
    std::string src = Slash(FullPath(s_srcDir)), dst = Slash(FullPath(s_dstDir));
    if (s_srcDir.empty() || s_dstDir.empty()) { StatusError(TR("Choose the Rainbow Six folder and the folder to install Sherman in.")); return false; }
    std::string ls = Lower(src), ld = Lower(dst);
    if (ls == ld) { StatusError(TR("The destination must be a different folder from the Rainbow Six folder.")); return false; }
    if (ld.compare(0, ls.size(), ls) == 0) { StatusError(TR("The destination cannot be inside the Rainbow Six folder.")); return false; }

    // 1. the game itself
    Status(TRF("Checking %s ...", (src + "RainbowSix.exe").c_str()));
    std::vector<uint8_t> exe;
    if (!ReadAll(src + "RainbowSix.exe", exe)) { StatusError(TRF("RainbowSix.exe was not found in %s", src.c_str())); return false; }
    GameImage img; std::string why;
    if (!ParseGameExe(exe, img, why)) {
        // a different build (the SafeDisc-protected v1.04 from the official patch, the v1.00 from
        // the retail CD, ...) gets the plain advice; a damaged file also says what is wrong
        bool other = why.find("not Rainbow Six v1.04") == std::string::npos;
        StatusError(std::string(TR("Please use an unprotected v1.04 RainbowSix.exe, such as the one in the GOG version of the game.")) +
               (other ? TRF(" (This RainbowSix.exe cannot be used: %s.)", TR(why.c_str())) : std::string()));
        return false;
    }
    if (!IsDir(src + "data")) { StatusError(TRF("The data folder was not found in %s", src.c_str())); return false; }
    std::string constants = IsFile(src + "Constants.txt") ? src + "Constants.txt" : IsFile(src + "data\\Constants.txt") ? src + "data\\Constants.txt" : "";
    if (constants.empty()) { StatusError(TRF("Constants.txt was not found in %s", src.c_str())); return false; }
    // the suggested folder (Sherman, beside the setup) is made if needed; a folder of the user's
    // own choosing must already exist (Browse can make one)
    if (!IsDir(dst)) {
        bool suggested = !s_defaultDst.empty() && Lower(dst) == Lower(Slash(FullPath(s_defaultDst)));
        if (!suggested && !s_quiet) { StatusError(TRF("The folder %s does not exist. Choose an existing folder (Browse can make a new one).", dst.c_str())); return false; }
        if (!MakeDirs(dst)) { StatusError(TRF("Could not create %s", dst.c_str())); return false; }
        Status(TRF("Created %s", dst.c_str()));
    }

    // Eagle Watch's program (checked first: the recompiling comes before anything is written)
    std::string ewData;                  // where its files come from (...\data\)
    bool ewInstalled = EagleWatchInstalledIn(src);
    std::vector<uint8_t> ewProgram;      // its RainbowSixMP.exe (for the recompiled code)
    GameImage mpImg;
    std::string lang = !s_language.empty() ? s_language : ewInstalled ? DetectEwLanguage(src) : DetectLanguage(src);
    {   // the language's own text must be in this copy (only its text and speech are copied: another
        // language's would leave the game none to show)
        bool have[3]; RainbowSixLanguages(src, have);
        std::string list;
        for (int i = 0; i < 3; i++) if (have[i]) { if (!list.empty()) list += ", "; list += TR(kLanguageNames[i]); }
        int li = -1; for (int i = 0; i < 3; i++) if (lang == kLanguages[i]) li = i;
        if (!list.empty() && (li < 0 || !have[li])) {
            StatusError(TRF("This copy of Rainbow Six has no %s text (it has: %s). Choose its language, or a copy of Rainbow Six in that language.",
                            li >= 0 ? TR(kLanguageNames[li]) : lang.c_str(), list.c_str()));
            return false;
        }
    }
    if (s_doEW) {
        std::string ewExe;
        if (ewInstalled) { ewExe = src + "RainbowSixMP.exe"; ewData = src + "data\\"; }
        else if (EagleWatchMedia(s_ewDir)) { ewExe = EagleWatchMediaExe(s_ewDir, lang); ewData = Slash(FullPath(s_ewDir)) + "data\\"; }
        else { StatusError(TR("Eagle Watch was not found: choose the Eagle Watch CD (or a copy of it: the folder with ENGLISH\\RainbowSixMP.exe and data), or its disc image, or untick Install Eagle Watch.")); return false; }
        Status(TRF("Checking %s ...", ewExe.c_str()));
        std::string mpWhy;
        if (!ReadAll(ewExe, ewProgram)) { StatusError(TRF("Could not read %s", ewExe.c_str())); return false; }
        if (!ParseGameExe(ewProgram, mpImg, mpWhy, true)) {
            StatusError(TRF("This RainbowSixMP.exe cannot be used: %s.", TR(mpWhy.c_str())));
            return false;
        }
    }
    if (!H->writeLibraries(dst)) return false;
    // the game's code recompiled: Sherman runs the game only from it, so the copies of the game
    // written into Sherman below leave its original instructions out
    if (!SetupRecompile(dst, exe, s_doEW ? &ewProgram : nullptr, *H, img, s_doEW ? &mpImg : nullptr)) return false;

    Status(TRF("Writing %s ...", H->programName));
    std::vector<uint8_t> out;                                       // (what follows the program)
    std::vector<uint8_t> blob = SerializeGameImage(img);
    out.insert(out.end(), blob.begin(), blob.end());                // the game, after Sherman's own program
    uint32_t n = (uint32_t)blob.size();
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)(n >> (8 * i)));
    const char tail[8] = { 'S', 'H', 'G', 'A', 'M', 'E', 'O', 'V' };
    out.insert(out.end(), tail, tail + 8);
    // Eagle Watch's after it: [image][u32 size]["SHGAMEMP"]
    if (s_doEW) {
        std::vector<uint8_t> mpBlob = SerializeGameImage(mpImg);
        out.insert(out.end(), mpBlob.begin(), mpBlob.end());
        uint32_t m = (uint32_t)mpBlob.size();
        for (int i = 0; i < 4; i++) out.push_back((uint8_t)(m >> (8 * i)));
        const char mpTail[8] = { 'S', 'H', 'G', 'A', 'M', 'E', 'M', 'P' };
        out.insert(out.end(), mpTail, mpTail + 8);
    }
    if (!H->writeProgram(dst, out)) return false;
    Status(s_doEW ? TRF("  %s written (the game's data: %u KB, and Eagle Watch's).", H->programName, (unsigned)(blob.size() / 1024))
                  : TRF("  %s written (the game's data: %u KB).", H->programName, (unsigned)(blob.size() / 1024)));

    // 2. the data folder
    Status(TR("Copying the data folder ..."));
    std::vector<std::string> files, dirs;
    ListTree(src + "data\\", "", files, dirs);
    // saved campaigns: data\save\<name>.cmp, with the campaign's own folder data\save\<name>
    std::vector<std::string> campaigns;
    for (auto& f : files) {
        std::string lf = Lower(f);
        if (lf.compare(0, 5, "save\\") == 0 && lf.find('\\', 5) == std::string::npos && lf.size() > 9 && lf.compare(lf.size() - 4, 4, ".cmp") == 0)
            campaigns.push_back(lf.substr(5, lf.size() - 9));
    }
    auto inCampaign = [&](const std::string& lpath) {     // lpath: lower case, the part after "save\"
        for (auto& c : campaigns)
            if (lpath == c + ".cmp" || lpath == c || lpath.compare(0, c.size() + 1, c + "\\") == 0) return true;
        return false;
    };
    // Eagle Watch's own files (in a Rainbow Six folder it was installed into) stay out of
    // Rainbow Six's data; they go to mpack (text in the language folders is harmless
    // and stays)
    std::vector<std::string> ewOnly;
    for (const char* e : kEagleWatchFiles) if (e[0] != '*' && PathLanguage(e).empty()) ewOnly.push_back(e);
    auto isEwOnly = [&](const std::string& lf) { for (auto& e : ewOnly) if (e == lf) return true; return false; };
    // Only the game's own files (kRainbowSixFiles), so the copy is exactly the game as it ships:
    // anything else in its folders (a file someone left there, a mod) stays out. A language other
    // than English (text and speech in folders named after it) comes as it is.
    std::set<std::string> inventory(std::begin(kRainbowSixFiles), std::end(kRainbowSixFiles));
    auto otherLanguage = [](const std::string& lf) { std::string l = PathLanguage(lf); return !l.empty() && l != "english"; };
    std::vector<std::string> todo;
    int saves = 0, plans = 0, skippedEw = 0, extra = 0;
    for (auto& f : files) {
        std::string lf = Lower(f);
        if (ewInstalled && isEwOnly(lf)) { skippedEw++; continue; }
        bool own = inventory.count(lf) || otherLanguage(lf) || lf == "save\\dummy.sav";
        bool mine = lf.compare(0, 5, "save\\") == 0 || (lf.compare(0, 5, "plan\\") == 0 && !IsGamePlan(lf.substr(5)));
        if (!own && !mine) { extra++; continue; }
        if (lf.compare(0, 5, "save\\") == 0 && lf != "save\\dummy.sav") {
            if (!s_doMigrate || !inCampaign(lf.substr(5))) continue;
            saves++;
        }
        if (lf.compare(0, 5, "plan\\") == 0 && !IsGamePlan(lf.substr(5))) {      // the player's own plans
            if (!s_doPlans) continue;
            if (PlanForEagleWatch(src + "data\\" + f)) continue;                    // (Eagle Watch's: with Eagle Watch)
            plans++;
        }
        todo.push_back(f);
    }
    if (!MakeDirs(dst + "data")) { StatusError(TRF("Could not create %s", (dst + "data").c_str())); return false; }
    // the folders of the files copied, and the game's own empty ones
    for (const char* d : { "save", "temp", "shell\\general", "plan" }) MakeDirs(dst + "data\\" + d);
    MakeDirs(dst + "mods\\data");                  // (Sherman's: alternative files, laid out as data is)
    for (auto& f : todo) { size_t sl = f.find_last_of('\\'); if (sl != std::string::npos) MakeDirs(dst + "data\\" + f.substr(0, sl)); }
    int done = 0, failed = 0;
    for (auto& f : todo) {
        if (!Copy(src + "data\\" + f, dst + "data\\" + f)) { failed++; StatusError(TRF("  could not copy %s", ("data\\" + f).c_str())); }
        if (++done % 25 == 0 || done == (int)todo.size()) Progress(done, (int)todo.size());
    }
    if (failed) { StatusError(TR("Some files could not be copied.")); return false; }
    Status(TRF("  %d files copied.", done));
    if (skippedEw) Status(TRF("  (%d of Eagle Watch's files left out of data: they are its own)", skippedEw));
    if (extra) Status(TRF("  (%d files that are not the game's own left out)", extra));
    {
        std::set<std::string> have; for (auto& f : files) have.insert(Lower(f));
        int missing = 0; for (const char* f : kRainbowSixFiles) if (!have.count(f)) missing++;
        if (missing) Status(TRF("  (%d of the game's own files are not in this copy of Rainbow Six)", missing));
    }
    if (s_doMigrate) {
        Status(TRF("  saved campaigns migrated: %d (%d files)", (int)campaigns.size(), saves));
    } else if (!IsFile(src + "data\\save\\dummy.sav")) Status(TR("  (no data\\save\\dummy.sav in the source)"));
    if (s_doPlans) Status(TRF("  custom plans migrated: %d", plans));

    RoomFilesAfterMaps(dst + "data\\map\\");

    // 3. music
    Status(TR("Copying music ..."));
    std::vector<std::string> mfiles, mdirs;
    if (IsDir(src + "MUSIC")) ListTree(src + "MUSIC\\", "", mfiles, mdirs);
    {   // the folder is "music", in lower case like the others; an earlier install's "MUSIC" is renamed
        std::string name = ActualName(dst + "music");
        if (!name.empty() && name != "music" && IsDir(dst + name)) {
            std::string tmp = dst + "music.renaming";
            if (Rename(dst + name, tmp) && Rename(tmp, dst + "music"))
                Status(TRF("  the %s folder is now called music", name.c_str()));
        }
    }
    MakeDirs(dst + "music");
    if (!mfiles.empty()) {
        for (auto& d : mdirs) MakeDirs(dst + "music\\" + d);
        int ok = 0;
        for (auto& f : mfiles) if (Copy(src + "MUSIC\\" + f, dst + "music\\" + f)) ok++; else StatusError(TRF("  could not copy %s", ("music\\" + f).c_str()));
        Status(TRF("  %d music files copied.", ok));
        Remove(dst + "music\\PUT MUSIC TRACKS HERE.txt");
    } else {
        const char* note =
            "Put the Rainbow Six soundtrack in this folder to hear it in the game.\r\n\r\n"
            "Name the files after the CD's audio tracks: Track02.ogg, Track03.ogg and so on\r\n"
            "(track 1 of the CD is the game's data). .ogg, .mp3, .flac and .wav all work.\r\n";
        WriteAll(dst + "music\\PUT MUSIC TRACKS HERE.txt", note, strlen(note));
        Status(TR("  no music in the source: made an empty music folder."));
    }

    // 4. Constants.txt, into data
    if (!Copy(constants, dst + "data\\Constants.txt")) { StatusError(TR("Could not copy Constants.txt")); return false; }
    Status(TR("  Constants.txt copied to data."));
    if (H->copyVoiceCodec) {
        int n = 0;
        for (const char* f : { "VCT32150.dll", "MVoice.vxp" }) {
            std::string from = src + f;
            if (!IsFile(from)) continue;
            if (Copy(from, dst + ActualName(from))) n++; else StatusError(TRF("  could not copy %s", f));
        }
        if (n == 2) Status(TR("  The voice codec (VCT32150.dll, MVoice.vxp) copied."));
        else Status(TR("  (the voice codec, VCT32150.dll and MVoice.vxp, is not in the Rainbow Six folder: voice chat works without compression)"));
    }

    // 5. Eagle Watch's files
    if (s_doEW) {
        Status(TRF("Copying Eagle Watch (%s) ...", lang.c_str()));
        std::string mpd = dst + "mpack\\";
        std::vector<std::string> list;
        for (const char* e : kEagleWatchFiles) {
            std::string f = e[0] == '*' ? e + 1 : e;
            std::string fl = PathLanguage(f);
            if (!fl.empty() && fl != lang) continue;           // another language's text and speech
            list.push_back(f);
        }
        int n = 0, missing = 0, bad = 0;
        for (auto& f : list) {
            // the source's own spelling of the name (the list is lower case)
            std::string from = ewData + f;
            if (!IsFile(from)) { missing++; continue; }
            // copied under the source's own spelling: the game compares some names with their
            // letter case (a plan's operatives by their .act file name, "Johnston.act")
            std::string g = SourceSpelling(ewData, f);
            size_t sl = g.find_last_of('\\');
            if (sl != std::string::npos) MakeDirs(mpd + g.substr(0, sl));
            if (!Copy(from, mpd + g)) { bad++; StatusError(TRF("  could not copy %s", g.c_str())); }
            else n++;
            if ((n + missing) % 25 == 0) Progress(n + missing, (int)list.size());
        }
        Progress((int)list.size(), (int)list.size());
        if (bad) { StatusError(TR("Some of Eagle Watch's files could not be copied.")); return false; }
        if (n < (int)list.size() / 2) { StatusError(TRF("Only %d of Eagle Watch's %d files were found: is this the Eagle Watch CD?", n, (int)list.size())); return false; }
        Status(missing ? TRF("  %d Eagle Watch files copied to mpack (some of the CD's optional files are not in this copy).", n) : TRF("  %d Eagle Watch files copied to mpack.", n));
        RoomFilesAfterMaps(mpd + "map\\");
        // the player's Eagle Watch campaigns (save\<name>.mpc and its folder) and plans
        if (s_doEwSaves || s_doEwPlans) {
            std::vector<std::string> ef, ed;
            if (IsDir(ewData + "save")) ListTree(ewData + "save\\", "", ef, ed);
            std::vector<std::string> camps;
            for (auto& f : ef) { std::string l = Lower(f); if (l.find('\\') == std::string::npos && l.size() > 4 && l.compare(l.size() - 4, 4, ".mpc") == 0) camps.push_back(l.substr(0, l.size() - 4)); }
            int sc = 0, pc = 0;
            if (s_doEwSaves) {
                for (auto& f : ef) {
                    std::string l = Lower(f);
                    bool in = false;
                    for (auto& c : camps) if (l == c + ".mpc" || l.compare(0, c.size() + 1, c + "\\") == 0) in = true;
                    if (!in) continue;
                    size_t sl = f.find_last_of('\\');
                    MakeDirs(mpd + "save\\" + (sl != std::string::npos ? f.substr(0, sl) : ""));
                    if (Copy(ewData + "save\\" + f, mpd + "save\\" + f)) sc++; else StatusError(TRF("  could not copy %s", ("save\\" + f).c_str()));
                }
                Status(TRF("  Eagle Watch campaigns migrated: %d (%d files)", (int)camps.size(), sc));
            }
            if (s_doEwPlans) {
                std::vector<std::string> pf, pd;
                if (IsDir(ewData + "plan")) ListTree(ewData + "plan\\", "", pf, pd);
                std::set<std::string> own(std::begin(kEagleWatchFiles), std::end(kEagleWatchFiles));
                MakeDirs(mpd + "plan");
                for (auto& f : pf) {
                    std::string l = Lower(f);
                    if (l.find('\\') != std::string::npos || own.count("plan\\" + l) || own.count("*plan\\" + l)) continue;
                    if (!PlanForEagleWatch(ewData + "plan\\" + f)) continue;
                    if (Copy(ewData + "plan\\" + f, mpd + "plan\\" + f)) pc++; else StatusError(TRF("  could not copy %s", ("plan\\" + f).c_str()));
                }
                Status(TRF("  Eagle Watch custom plans migrated: %d", pc));
            }
        }
        MakeDirs(dst + "mods\\mpack");                           // (Sherman's, for Eagle Watch's alternative files)
    }
    {
        std::string made = H->makeLaunchers(dst, s_doEW);
        if (!made.empty()) Status(made);
    }

    WriteLanguage(dst, src, lang);
    Status("");
    Status(TRF("Sherman is installed in %s", dst.c_str()));
    Status(TR(s_doEW ? H->runTextEw : H->runText));
    return true;
}

// Eagle Watch from a disc image (a .cue and its .bin files, a .bin, an .iso): the files of its
// data track are copied into a folder inside the destination first, installed from there as
// from the CD, and that folder is deleted afterwards (as the GOG installer's files are, below).
// The destination is made first if it is the suggested one; false: it has said why.
static bool MakeDestination(const std::string& dst) {
    if (IsDir(dst)) return true;
    bool suggested = !s_defaultDst.empty() && Lower(dst) == Lower(Slash(FullPath(s_defaultDst)));
    if (!suggested && !s_quiet) { StatusError(TRF("The folder %s does not exist. Choose an existing folder (Browse can make a new one).", dst.c_str())); return false; }
    if (!MakeDirs(dst)) { StatusError(TRF("Could not create %s", dst.c_str())); return false; }
    Status(TRF("Created %s", dst.c_str()));
    return true;
}
static bool InstallWithEwImage() {
    std::string image = s_ewDir.empty() ? std::string() : FullPath(s_ewDir);
    if (!s_doEW || image.empty() || !IsFile(image) || EagleWatchInstalledIn(Slash(FullPath(s_srcDir)))) return Install();
    if (s_dstDir.empty()) { StatusError(TR("Choose the folder to install Sherman in.")); return false; }
    if (!disc::IsImageName(image)) { StatusError(TRF("%s is not a disc image (.cue, .bin or .iso). Choose the Eagle Watch CD, a copy of it, or its disc image.", image.c_str())); return false; }
    std::string dst = Slash(FullPath(s_dstDir));
    if (!MakeDestination(dst)) return false;
    std::string tmp = dst + "Sherman setup - unpacked Eagle Watch disc";
    if (IsDir(tmp)) DeleteTree(tmp);                 // (left by a setup that was stopped)
    if (!MakeDirs(tmp)) { StatusError(TRF("Could not create %s", tmp.c_str())); return false; }
    Status(TRF("Copying Eagle Watch's files from the disc image %s ...", image.c_str()));
    std::string err;
    bool ok = disc::Extract(image, tmp, [](int d, int t) { Progress(d, t); }, err);
    if (!ok) StatusError(TRF("The disc image could not be read: %s.", err.c_str()));
    else if (!EagleWatchMedia(tmp)) { StatusError(TR("The disc image is not the Eagle Watch CD (no data folder and RainbowSixMP.exe on it).")); ok = false; }
    else {
        Status(TR("  Copied."));
        std::string keep = s_ewDir;
        s_ewDir = tmp;
        ok = Install();
        s_ewDir = keep;
    }
    DeleteTree(tmp);
    return ok;
}

// Deletes a folder this setup made, with everything in it.
// The source can be the GOG installer itself (setup_tom_clancys_rainbow_six_*.exe): its game files
// are unpacked into a folder inside the destination first, installed from there as from a
// Rainbow Six folder, and that folder is deleted afterwards.
static bool InstallFromSource() {
    std::string src = FullPath(s_srcDir);
    if (s_srcDir.empty() || !IsFile(src)) return InstallWithEwImage();
    if (s_dstDir.empty()) { StatusError(TR("Choose the folder to install Sherman in.")); return false; }
    if (!GogIsInstaller(src)) { StatusError(TRF("%s is not the GOG installer of Rainbow Six. Choose the installer, or your Rainbow Six folder.", src.c_str())); return false; }
    std::string dst = Slash(FullPath(s_dstDir));
    if (!MakeDestination(dst)) return false;
    std::string tmp = dst + "Sherman setup - unpacked GOG files";
    if (IsDir(tmp)) DeleteTree(tmp);                 // (left by a setup that was stopped)
    if (!MakeDirs(tmp)) { StatusError(TRF("Could not create %s", tmp.c_str())); return false; }
    Status(TRF("Unpacking the game's files from %s ...", src.c_str()));
    std::string err;
    bool ok = GogExtract(src, tmp, [](int d, int t) { Progress(d, t); }, err);
    if (!ok) StatusError(TRF("The GOG installer could not be read: %s.", err.c_str()));
    else {
        Status(TR("  Unpacked."));
        std::string keep = s_srcDir;
        s_srcDir = tmp;
        ok = InstallWithEwImage();
        s_srcDir = keep;
    }
    DeleteTree(tmp);
    return ok;
}



bool SetupInstall(const SetupOptions& o, const SetupHost& h) {
    H = &h;
    s_srcDir = o.src; s_dstDir = o.dst; s_ewDir = o.ewDir; s_language = o.language; s_defaultDst = o.defaultDst;
    s_doMigrate = o.migrate; s_doPlans = o.plans; s_doEW = o.ew; s_doEwSaves = o.ewSaves; s_doEwPlans = o.ewPlans; s_quiet = o.quiet;
    return InstallFromSource();
}
bool SetupEagleWatchInstalledIn(const std::string& r6) { return EagleWatchInstalledIn(r6); }
bool SetupEagleWatchMedia(const std::string& dir) { return EagleWatchMedia(dir); }
bool SetupEagleWatchImage(const std::string& path) { return EagleWatchImage(path); }
int SetupRainbowSixKind(const std::string& path, std::string* why) { return RainbowSixKind(path, why); }
void SetupRainbowSixLanguages(const std::string& path, bool have[3]) { RainbowSixLanguages(path, have); }
std::string SetupDetectLanguage(const std::string& r6) { return DetectLanguage(r6); }
std::string SetupDetectEwLanguage(const std::string& r6, int* n) { return DetectEwLanguage(r6, n); }

// What there is to migrate (the boxes are greyed when there is nothing): saved campaigns
// (save\<name>.cmp, Eagle Watch's .mpc) and the player's own plans (Rainbow Six's or Eagle Watch's)
#ifdef _WIN32
bool SetupHasCampaigns(const std::string& data, const char* ext) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((data + "save\\*" + ext).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool any = false;
    do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) any = true; while (!any && FindNextFileA(h, &fd));
    FindClose(h);
    return any;
}
bool SetupHasOwnPlans(const std::string& data, bool eagleWatch) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((data + "plan\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool any = false;
    std::set<std::string> ewOwn;
    if (eagleWatch) for (const char* e : kEagleWatchFiles) ewOwn.insert(e[0] == '*' ? e + 1 : e);
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string l = Lower(fd.cFileName);
        if (eagleWatch ? ewOwn.count("plan\\" + l) != 0 : IsGamePlan(l)) continue;
        if (PlanForEagleWatch(data + "plan\\" + fd.cFileName) == eagleWatch) any = true;
    } while (!any && FindNextFileA(h, &fd));
    FindClose(h);
    return any;
}
#else
bool SetupHasCampaigns(const std::string& data, const char* ext) {
    std::vector<std::string> files, dirs;
    List(data + "save", files, dirs);
    size_t el = strlen(ext);
    for (auto& f : files) if (f.size() > el && strcasecmp(f.c_str() + f.size() - el, ext) == 0) return true;
    return false;
}
bool SetupHasOwnPlans(const std::string& data, bool eagleWatch) {
    std::vector<std::string> files, dirs;
    List(data + "plan", files, dirs);
    std::set<std::string> ewOwn;
    if (eagleWatch) for (const char* e : kEagleWatchFiles) ewOwn.insert(e[0] == '*' ? e + 1 : e);
    for (auto& f : files) {
        std::string l = Lower(f);
        if (eagleWatch ? ewOwn.count("plan\\" + l) != 0 : IsGamePlan(l)) continue;
        if (PlanForEagleWatch(data + "plan\\" + f) == eagleWatch) return true;
    }
    return false;
}
#endif

// ------------------------------------------------------------------ the file functions
namespace sfs {
std::string Lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
#ifdef _WIN32
// (as setup.cpp had them)
std::string Slash(std::string p) { while (!p.empty() && (p.back() == '\\' || p.back() == '/')) p.pop_back(); return p + "\\"; }
bool IsDir(const std::string& p) { DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
bool IsFile(const std::string& p) { DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
std::string FullPath(const std::string& p) { char b[MAX_PATH * 2]; DWORD n = GetFullPathNameA(p.c_str(), sizeof b, b, nullptr); return n ? std::string(b, n) : p; }
bool MakeDirs(const std::string& p) { return SHCreateDirectoryExA(nullptr, FullPath(p).c_str(), nullptr) == ERROR_SUCCESS || IsDir(p); }
bool ReadAll(const std::string& p, std::vector<uint8_t>& out) {
    HANDLE f = CreateFileA(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    out.resize(size);
    bool ok = ReadFile(f, out.data(), size, &got, nullptr) && got == size;
    CloseHandle(f);
    return ok;
}
bool WriteAll(const std::string& p, const void* data, size_t n) {
    HANDLE f = CreateFileA(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(f, data, (DWORD)n, &w, nullptr) && w == n;
    CloseHandle(f);
    return ok;
}
// copy a file; read-only flags from a CD install are not carried over (the game writes to data)
bool Copy(const std::string& from, const std::string& to) {
    SetFileAttributesA(to.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileA(from.c_str(), to.c_str(), FALSE)) return false;
    SetFileAttributesA(to.c_str(), FILE_ATTRIBUTE_NORMAL);
    return true;
}
bool DateAfter(const std::string& file, const std::string& other) {
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    if (!GetFileAttributesExA(file.c_str(), GetFileExInfoStandard, &a) || !GetFileAttributesExA(other.c_str(), GetFileExInfoStandard, &b)) return false;
    if (CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) >= 0) return false;
    ULARGE_INTEGER t; t.LowPart = b.ftLastWriteTime.dwLowDateTime; t.HighPart = b.ftLastWriteTime.dwHighDateTime;
    t.QuadPart += 2ull * 10000000ull;                       // (2 s, in 100 ns)
    FILETIME ft; ft.dwLowDateTime = t.LowPart; ft.dwHighDateTime = t.HighPart;
    HANDLE h = CreateFileA(file.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = SetFileTime(h, nullptr, nullptr, &ft) != 0;
    CloseHandle(h);
    return ok;
}
bool Remove(const std::string& p) { return DeleteFileA(p.c_str()) != 0; }
bool Rename(const std::string& from, const std::string& to) { return MoveFileA(from.c_str(), to.c_str()) != 0; }
std::string ActualName(const std::string& p) {
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    FindClose(h);
    return fd.cFileName;
}
// the files of a folder tree, as paths relative to it
void ListTree(const std::string& root, const std::string& rel, std::vector<std::string>& files, std::vector<std::string>& dirs) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((root + rel + "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string n = fd.cFileName;
        if (n == "." || n == "..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { dirs.push_back(rel + n); ListTree(root, rel + n + "\\", files, dirs); }
        else files.push_back(rel + n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
void List(const std::string& dir, std::vector<std::string>& files, std::vector<std::string>& dirs) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((Slash(dir) + "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string n = fd.cFileName;
        if (n == "." || n == "..") continue;
        (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? dirs : files).push_back(n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
// Deletes a folder this setup made, with everything in it.
void DeleteTree(const std::string& dir) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string n = fd.cFileName;
            if (n == "." || n == "..") continue;
            std::string p = dir + "\\" + n;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTree(p);
            else { SetFileAttributesA(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileA(p.c_str()); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir.c_str());
}
std::string Native(const std::string& p) { return p; }
#else
// Linux: '\' is '/', and each part of a path is found whatever its letter case (the game's
// folders come from Windows, where "Data" and "data" are one); a part that is not there keeps
// the spelling given (a file or folder about to be made)
std::string Slash(std::string p) { while (p.size() > 1 && (p.back() == '\\' || p.back() == '/')) p.pop_back(); return p == "/" ? p : p + "/"; }
static bool Exact(const std::string& p, struct stat& st) { return stat(p.c_str(), &st) == 0; }
std::string Native(const std::string& win) {
    std::string p;
    for (char c : win) { char d = c == '\\' ? '/' : c; if (d == '/' && !p.empty() && p.back() == '/') continue; p += d; }
    if (p.empty()) return p;
    struct stat st;
    if (Exact(p, st)) return p;
    bool abs = p[0] == '/';
    std::string cur = abs ? "" : ".";
    size_t i = abs ? 1 : 0;
    std::string out = abs ? "" : "";
    bool missing = false;
    std::string built = abs ? "" : "";
    while (i <= p.size()) {
        size_t j = p.find('/', i); if (j == std::string::npos) j = p.size();
        std::string part = p.substr(i, j - i);
        i = j + 1;
        if (part.empty()) continue;
        std::string dir = built.empty() ? (abs ? "/" : ".") : built;
        std::string cand = (built.empty() ? (abs ? "/" : "") : built + "/") + part;
        if (!missing && !Exact(cand, st) && part != "." && part != "..") {
            if (DIR* d = opendir(dir.c_str())) {
                while (dirent* e = readdir(d)) if (strcasecmp(e->d_name, part.c_str()) == 0) { cand = (built.empty() ? (abs ? "/" : "") : built + "/") + e->d_name; break; }
                closedir(d);
            }
            if (!Exact(cand, st)) missing = true;
        }
        built = cand;
    }
    if (!win.empty() && (win.back() == '/' || win.back() == '\\') && (built.empty() || built.back() != '/')) built += "/";
    return built.empty() ? p : built;
}
bool IsDir(const std::string& p) { struct stat st; return stat(Native(p).c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
bool IsFile(const std::string& p) { struct stat st; return stat(Native(p).c_str(), &st) == 0 && S_ISREG(st.st_mode); }
std::string FullPath(const std::string& win) {
    std::string p;
    for (char c : win) p += c == '\\' ? '/' : c;
    if (p.size() >= 2 && p[0] == '~' && (p[1] == '/')) { const char* h = getenv("HOME"); if (h) p = std::string(h) + p.substr(1); }
    if (p.empty() || p[0] != '/') { char b[4096]; if (getcwd(b, sizeof b)) p = std::string(b) + "/" + p; }
    bool trailing = p.size() > 1 && p.back() == '/';
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < p.size()) {
        size_t j = p.find('/', i); if (j == std::string::npos) j = p.size();
        std::string c = p.substr(i, j - i);
        if (c == "..") { if (!parts.empty()) parts.pop_back(); } else if (!c.empty() && c != ".") parts.push_back(c);
        i = j + 1;
    }
    std::string out;
    for (auto& c : parts) out += "/" + c;
    if (out.empty()) out = "/";
    else if (trailing) out += "/";
    return out;
}
bool MakeDirs(const std::string& win) {
    std::string p = Native(FullPath(win));
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') { std::string d = p.substr(0, i); if (!d.empty()) mkdir(d.c_str(), 0755); }
    return IsDir(win);
}
bool ReadAll(const std::string& p, std::vector<uint8_t>& out) {
    FILE* f = fopen(Native(p).c_str(), "rb");
    if (!f) return false;
    fseeko(f, 0, SEEK_END); off_t n = ftello(f); fseeko(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    bool ok = n >= 0 && fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}
bool WriteAll(const std::string& p, const void* data, size_t n) {
    FILE* f = fopen(Native(p).c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    return ok;
}
bool Copy(const std::string& from, const std::string& to) {
    int in = open(Native(from).c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return false;
    struct stat st; fstat(in, &st);
    std::string t = Native(to);
    unlink(t.c_str());                                  // (a read-only one from before)
    int out = open(t.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) { close(in); return false; }
    char buf[1 << 16]; bool ok = true;
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r < 0) { if (errno == EINTR) continue; ok = false; break; }
        if (r == 0) break;
        for (ssize_t w = 0; w < r;) { ssize_t k = write(out, buf + w, (size_t)(r - w)); if (k < 0) { if (errno == EINTR) continue; ok = false; break; } w += k; }
        if (!ok) break;
    }
    close(in);
    struct timespec ts[2] = { st.st_atim, st.st_mtim };
    futimens(out, ts);
    ok = close(out) == 0 && ok;
    return ok;
}
bool DateAfter(const std::string& file, const std::string& other) {
    struct stat a, b;
    std::string f = Native(file);
    if (stat(f.c_str(), &a) != 0 || stat(Native(other).c_str(), &b) != 0) return false;
    if (a.st_mtim.tv_sec > b.st_mtim.tv_sec || (a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec >= b.st_mtim.tv_nsec)) return false;
    struct timespec ts[2] = { { 0, UTIME_OMIT }, b.st_mtim };
    ts[1].tv_sec += 2;
    return utimensat(AT_FDCWD, f.c_str(), ts, 0) == 0;
}
bool Remove(const std::string& p) { return unlink(Native(p).c_str()) == 0; }
bool Rename(const std::string& from, const std::string& to) { return rename(Native(from).c_str(), Native(to).c_str()) == 0; }
std::string ActualName(const std::string& p) {
    std::string n = Native(p);
    struct stat st;
    if (stat(n.c_str(), &st) != 0) return "";
    while (n.size() > 1 && n.back() == '/') n.pop_back();
    size_t s = n.find_last_of('/');
    return s == std::string::npos ? n : n.substr(s + 1);
}
void List(const std::string& dir, std::vector<std::string>& files, std::vector<std::string>& dirs) {
    std::string d = Native(dir);
    DIR* h = opendir(d.c_str());
    if (!h) return;
    std::vector<std::string> names;
    while (dirent* e = readdir(h)) { std::string n = e->d_name; if (n != "." && n != "..") names.push_back(n); }
    closedir(h);
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
    for (auto& n : names) {
        struct stat st;
        if (stat((Slash(d) + n).c_str(), &st) != 0) continue;
        (S_ISDIR(st.st_mode) ? dirs : files).push_back(n);
    }
}
void ListTree(const std::string& root, const std::string& rel, std::vector<std::string>& files, std::vector<std::string>& dirs) {
    std::vector<std::string> f, d;
    List(root + rel, f, d);
    // (in the order Windows lists a folder: by name, files and folders together)
    std::vector<std::pair<std::string, bool>> all;
    for (auto& n : f) all.push_back({ n, false });
    for (auto& n : d) all.push_back({ n, true });
    std::sort(all.begin(), all.end(), [](const std::pair<std::string, bool>& a, const std::pair<std::string, bool>& b) { return Lower(a.first) < Lower(b.first); });
    for (auto& e : all) {
        if (e.second) { dirs.push_back(rel + e.first); ListTree(root, rel + e.first + "\\", files, dirs); }
        else files.push_back(rel + e.first);
    }
}
void DeleteTree(const std::string& dir) {
    std::vector<std::string> f, d;
    List(dir, f, d);
    for (auto& n : d) DeleteTree(Slash(dir) + n);
    for (auto& n : f) Remove(Slash(dir) + n);
    rmdir(Native(dir).c_str());
}
#endif
}  // namespace sfs
