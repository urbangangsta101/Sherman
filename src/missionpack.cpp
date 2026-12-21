// Sherman - Eagle Watch (Sherman.exe -missionpack): its files over Rainbow Six's.
//
// The mission pack's installer copied its files into the Rainbow Six folder, over seven of the
// game's own (text tables with entries added), and the mission pack ran from that one data
// folder. Sherman keeps the two apart: the setup puts Eagle Watch's own and changed files in
// mpack (laid out as data is: mpack\actor, mpack\bitmap...), and while Eagle Watch runs, every
// file the game asks for under data\ is looked for there first and then in data\ itself; folder
// listings show both. What the game writes (saved games, plans, its temporary files) goes to
// mpack, so Rainbow Six's
// own files are never changed by Eagle Watch. Deleting a file that only Rainbow Six has hides it
// from Eagle Watch for the rest of the session instead.
#include "common.h"
#include "platform.h"
#include <algorithm>
#include <map>
#include <mutex>
#include <set>

static std::string s_baseLow, s_mpRoot;   // "...\data\" (lower case), "...\mpack\"
static std::mutex s_ovMx;
static std::set<std::string> s_hidden;     // lower-case full paths deleted from Rainbow Six's side

static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

void MissionPackStart(const std::string& dir) {
    std::string d = dir;
    if (!d.empty() && d.back() != '\\') d += '\\';
    s_baseLow = Lower(d + "data\\");
    s_mpRoot = d + "mpack\\";
    Log("mission pack: Eagle Watch, its files in %s over %sdata", s_mpRoot.c_str(), d.c_str());
}

// the part of a path under the base data folder ("" if it is not there)
static bool UnderData(const std::string& path, std::string& rel) {
    if (!g_missionPack || s_baseLow.empty()) return false;
    std::string full = plat::FullPath(path);
    std::string low = Lower(full);
    if (low.compare(0, s_baseLow.size(), s_baseLow) != 0) {
        // the data folder itself
        if (low + "\\" == s_baseLow) { rel = ""; return true; }
        return false;
    }
    rel = full.substr(s_baseLow.size());
    return true;
}

static void MakeParents(const std::string& path) {
    for (size_t i = s_mpRoot.size() - 1; i < path.size(); i++)
        if (path[i] == '\\') { uint32_t e; plat::MakeDir(path.substr(0, i), e); }
    { uint32_t e; size_t k = s_mpRoot.find_last_of('\\', s_mpRoot.size() - 2); if (k != std::string::npos) plat::MakeDir(s_mpRoot.substr(0, k), e); plat::MakeDir(s_mpRoot.substr(0, s_mpRoot.size() - 1), e); }
}

// a file to read: Eagle Watch's own if it has one
std::string OverlayRead(const std::string& path) {
    std::string rel;
    if (!UnderData(path, rel)) return path;
    std::string mp = s_mpRoot + rel;
    if (plat::Exists(mp)) return mp;
    std::lock_guard<std::mutex> l(s_ovMx);
    if (s_hidden.count(Lower(plat::FullPath(path)))) return mp;     // deleted: answer with the missing one
    return path;
}

// a file to write (create, change): always Eagle Watch's; copy: start from Rainbow Six's copy
std::string OverlayWrite(const std::string& path, bool copyFirst) {
    std::string rel;
    if (!UnderData(path, rel)) return path;
    std::string mp = s_mpRoot + rel;
    MakeParents(mp);
    std::string low = Lower(plat::FullPath(path));
    bool hidden;
    { std::lock_guard<std::mutex> l(s_ovMx); hidden = s_hidden.count(low) != 0; s_hidden.erase(low); }
    if (copyFirst && !hidden && !plat::Exists(mp) && plat::Exists(path)) { uint32_t e; plat::Copy(path, mp, true, e); }
    if (g_cfg.logLevel >= 2) Log("mission pack: write %s -> %s", path.c_str(), mp.c_str());
    return mp;
}

// delete: Eagle Watch's copy; Rainbow Six's is only hidden
bool OverlayRemove(const std::string& path, uint32_t& err) {
    std::string rel;
    if (!UnderData(path, rel)) return plat::Remove(path, err);
    std::string mp = s_mpRoot + rel;
    bool any = false;
    if (plat::Exists(mp)) { if (!plat::Remove(mp, err)) return false; any = true; }
    if (plat::Exists(path)) { std::lock_guard<std::mutex> l(s_ovMx); s_hidden.insert(Lower(plat::FullPath(path))); any = true; }
    if (!any) err = ERROR_FILE_NOT_FOUND;
    return any;
}

bool OverlayMakeDir(const std::string& path, uint32_t& err) {
    std::string rel;
    if (!UnderData(path, rel)) return plat::MakeDir(path, err);
    std::string mp = s_mpRoot + rel;
    MakeParents(mp);                            // (its parents, not itself)
    if (plat::Exists(mp)) { err = ERROR_ALREADY_EXISTS; return false; }
    return plat::MakeDir(mp, err);
}

// folder listings: both folders, Eagle Watch's entries first and winning on equal names
bool OverlayFind(const std::string& pattern, std::vector<plat::FindEntry>& out, uint32_t& err) {
    std::string rel;
    if (!UnderData(pattern, rel)) return false;     // not ours: the caller lists normally
    std::string full = plat::FullPath(pattern);
    std::map<std::string, plat::FindEntry> seen;
    std::vector<std::string> order;
    std::set<std::string> inBase;
    std::string dirFull = full.substr(0, full.find_last_of('\\') + 1);
    auto list = [&](const std::string& pat, bool base) {
        plat::FindEntry e; uint32_t er = 0;
        plat::Find* f = plat::FindFirst(pat, e, er);
        if (!f) return;
        do {
            std::string k = Lower(e.name);
            if (base) inBase.insert(k);
            if (seen.count(k)) continue;
            if (base && e.name != "." && e.name != "..") {
                std::lock_guard<std::mutex> l(s_ovMx);
                if (s_hidden.count(Lower(dirFull + e.name))) continue;
            }
            seen[k] = e; order.push_back(k);
        } while (plat::FindNext(f, e, er));
        plat::FindClose(f);
    };
    list(s_mpRoot + rel, false);
    list(pattern, true);
    std::set<std::string> mpOnly;                    // Eagle Watch's own: not in the base folder
    for (auto& k : order) if (!inBase.count(k)) mpOnly.insert(k);
    // In the order the original installation listed a folder: Rainbow Six's files by name (letter
    // case folded), then the files Eagle Watch added, by name. Eagle Watch was installed on top of
    // Rainbow Six (on FAT, which lists in the order files were made), and the game numbers some
    // things by that order: the operatives in a plan are an index into the actor folder listing,
    // with Eagle Watch's four new operatives after the original twenty. Listing them among the
    // others gave every plan the wrong operatives (and a crash loading the mission).
    auto key = [](const std::string& a) { std::string u = a; for (auto& c : u) c = (char)toupper((unsigned char)c); return u; };
    std::sort(order.begin(), order.end(), [&](const std::string& a, const std::string& b) {
        if (a == "." || a == "..") return b != "." && b != ".." ? true : a.size() < b.size();
        if (b == "." || b == "..") return false;
        bool ma = mpOnly.count(a) != 0, mb = mpOnly.count(b) != 0;
        if (ma != mb) return mb;
        return key(a) < key(b);
    });
    out.clear();
    for (auto& k : order) out.push_back(seen[k]);
    if (out.empty()) { err = ERROR_FILE_NOT_FOUND; }
    return true;
}



// ------------------------------------------------------------------ USE ALTERNATIVE ASSETS
// A file the game reads from its data folder is read from mods\data instead when there is one of
// the same name in the same place there (mods\data\texture\x.RSB for data\texture\x.RSB; Eagle
// Watch: mods\mpack, for its own files and Rainbow Six's alike, laid out as mpack and data are).
// Saved games are never redirected; writes go where they always went.
static std::string ModPath(const std::string& path) {
    std::string full = plat::FullPath(path), low = Lower(full);
    std::string dir = Lower(GameDir());
    std::string rel;
    for (const char* base : { "mpack\\", "data\\" }) {
        std::string b = dir + base;
        if (low.compare(0, b.size(), b) == 0) { rel = full.substr(b.size()); break; }
    }
    if (rel.empty()) return "";
    std::string lr = Lower(rel);
    if (lr.compare(0, 5, "save\\") == 0) return "";
    std::string m = GameDir() + (g_missionPack ? "mods\\mpack\\" : "mods\\data\\") + rel;
    if (!plat::Exists(m)) return "";
    static int logged = 0;
    if (logged++ < 20) Log("mods: %s", m.c_str());
    return m;
}
// A folder listing the game asks for in its data folder (data\bitmap\famasg2.*): the same
// listing in mods\data, for files the game finds by listing (a weapon mod's pictures). "" if
// none (alternative assets off, a folder outside data, saved games, no such folder in mods).
std::string ModFindPattern(const std::string& pattern) {
    if (!g_cfg.useMods) return "";
    std::string full = plat::FullPath(pattern), low = Lower(full);
    std::string dir = Lower(GameDir());
    std::string rel;
    for (const char* base : { "mpack\\", "data\\" }) {
        std::string b = dir + base;
        if (low.compare(0, b.size(), b) == 0) { rel = full.substr(b.size()); break; }
    }
    if (rel.empty()) return "";
    if (Lower(rel).compare(0, 5, "save\\") == 0) return "";
    std::string m = GameDir() + (g_missionPack ? "mods\\mpack\\" : "mods\\data\\") + rel;
    size_t slash = m.find_last_of('\\');
    if (slash == std::string::npos || !plat::Exists(m.substr(0, slash))) return "";
    return m;
}
// the file to read for a path the game gave
void NoteModTexture(const std::string& modPath, const std::string& origPath);   // enhance.cpp
void ExpNoteMap(const std::string& path);   // pixellight.cpp
std::string ReadPath(const std::string& path) {
    if (path.size() > 4 && _stricmp(path.c_str() + path.size() - 4, ".map") == 0)   // PIXEL LIGHTING: the map's lights (read when wanted)
        ExpNoteMap(g_missionPack ? OverlayRead(path) : path);
    if (g_cfg.useMods) {
        std::string m = ModPath(path);
        if (!m.empty()) {
            // a texture: treated as the original it replaces (enhance.cpp)
            if (m.size() > 4 && _stricmp(m.c_str() + m.size() - 4, ".rsb") == 0) NoteModTexture(m, g_missionPack ? OverlayRead(path) : path);
            return m;
        }
    }
    return g_missionPack ? OverlayRead(path) : path;
}
