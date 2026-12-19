// Sherman - the game's code and data, as built into Sherman.exe by sherman_setup.exe.
//
// Only what the game runs from is kept: its three sections (code, constants, data) exactly as
// Windows would place them in memory, and the list of system functions it calls, with the
// address each one goes to. The original file's headers, resources and import tables are not
// kept, and imports of libraries Sherman replaces need no library at all.
//
// Blob layout (little-endian):
//   "SHGAME01"  u32 timestamp  u32 imageSize  u32 sectionCount  u32 importCount
//   per section: u32 rva  u32 size  bytes[size]
//   per import:  u32 iatRva  u16 ordinal (0 = by name)  u8 dllLen  dll  u8 nameLen  name
#pragma once
#include "winabi.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct GameSection { uint32_t rva = 0; std::vector<uint8_t> data; std::string name; };
struct GameImport { uint32_t iatRva = 0; uint16_t ordinal = 0; std::string dll, name; };
struct GameImage {
    uint32_t stamp = 0, size = 0;
    std::vector<GameSection> sections;
    std::vector<GameImport> imports;
};

// RainbowSix.exe v1.04 (the unprotected executable of the digital release) and Eagle Watch's
// RainbowSixMP.exe (English and French; the mission pack's own executable)
static const uint32_t kGameImageBase = 0x400000;
static const uint32_t kGameImageStamp = 0x364c7661;
static const uint32_t kGameImageSize = 0x553000;
static const uint32_t kMissionPackStamp = 0x366eba6c;
static const uint32_t kMissionPackSize = 0x556000;
static const uint32_t kMissionPackStampGerman = 0x3676d5b7;   // the German Eagle Watch (its own build, same size)

// Libraries an import now really comes from. The CD-music mod renamed the game's multimedia
// import to wincd.dll; that is Windows' own winmm.dll again.
inline std::string GameImportLibrary(const std::string& dll) {
    if (_stricmp(dll.c_str(), "wincd.dll") == 0) return "WINMM.dll";
    return dll;
}

// Read the original executable. error: why it cannot be used.
inline bool ParseGameExe(const std::vector<uint8_t>& file, GameImage& img, std::string& error, bool missionPack = false) {
    if (file.size() < 0x400) { error = "the file is too small"; return false; }
    auto dos = (const IMAGE_DOS_HEADER*)file.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > file.size()) { error = "it is not a Windows program"; return false; }
    auto nt = (const IMAGE_NT_HEADERS32*)(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) { error = "it is not a 32-bit Windows program"; return false; }
    const auto& oh = nt->OptionalHeader;
    if (missionPack) {
        if ((nt->FileHeader.TimeDateStamp != kMissionPackStamp && nt->FileHeader.TimeDateStamp != kMissionPackStampGerman) ||
            oh.SizeOfImage != kMissionPackSize || oh.ImageBase != kGameImageBase) {
            error = "it is not the English, French or German Eagle Watch executable"; return false;
        }
    } else if (nt->FileHeader.TimeDateStamp != kGameImageStamp || oh.SizeOfImage != kGameImageSize || oh.ImageBase != kGameImageBase) {
        error = "it is not Rainbow Six v1.04 (the unprotected executable from the digital release)"; return false;
    }
    img = GameImage();
    img.stamp = nt->FileHeader.TimeDateStamp; img.size = oh.SizeOfImage;
    // sections, mapped as the Windows loader does: raw data up to the virtual size rounded up to
    // the section alignment (the digital release keeps patch code past the declared end of .text)
    std::vector<uint8_t> mem(img.size, 0);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        DWORD align = oh.SectionAlignment ? oh.SectionAlignment : 0x1000;
        DWORD vspan = (sec->Misc.VirtualSize + align - 1) & ~(align - 1);
        DWORD raw = sec->SizeOfRawData < vspan ? sec->SizeOfRawData : vspan;
        if (sec->PointerToRawData + raw > file.size()) raw = file.size() > sec->PointerToRawData ? (DWORD)(file.size() - sec->PointerToRawData) : 0;
        if (sec->VirtualAddress < 0x1000 || sec->VirtualAddress + vspan > img.size) { error = "its sections are not where they should be"; return false; }
        if (raw) memcpy(&mem[sec->VirtualAddress], file.data() + sec->PointerToRawData, raw);
        char nm[9] = {}; memcpy(nm, sec->Name, 8);
        if (strcmp(nm, ".rsrc") == 0) continue;        // icons: Sherman has its own
        GameSection gs; gs.rva = sec->VirtualAddress; gs.name = nm;
        gs.data.assign(file.data() + sec->PointerToRawData, file.data() + sec->PointerToRawData + raw);
        while (!gs.data.empty() && gs.data.back() == 0) gs.data.pop_back();   // zeros need not be stored
        img.sections.push_back(gs);
    }
    // imports
    const auto& idir = oh.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!idir.VirtualAddress || idir.VirtualAddress >= img.size) { error = "its import table is missing"; return false; }
    auto at = [&](uint32_t rva) -> const uint8_t* { return rva < img.size ? &mem[rva] : nullptr; };
    for (auto imp = (const IMAGE_IMPORT_DESCRIPTOR*)at(idir.VirtualAddress); imp && imp->Name; imp++) {
        const char* dll = (const char*)at(imp->Name);
        if (!dll) { error = "its import table is damaged"; return false; }
        uint32_t namesRva = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
        for (uint32_t k = 0;; k++) {
            auto t = (const IMAGE_THUNK_DATA32*)at(namesRva + 4 * k);
            if (!t || !t->u1.AddressOfData) break;
            GameImport gi; gi.iatRva = imp->FirstThunk + 4 * k; gi.dll = GameImportLibrary(dll);
            if (IMAGE_SNAP_BY_ORDINAL32(t->u1.Ordinal)) gi.ordinal = (uint16_t)IMAGE_ORDINAL32(t->u1.Ordinal);
            else {
                const char* n = (const char*)at(t->u1.AddressOfData + 2);
                if (!n) { error = "its import table is damaged"; return false; }
                gi.name = n;
            }
            img.imports.push_back(gi);
        }
    }
    return true;
}

inline std::vector<uint8_t> SerializeGameImage(const GameImage& img) {
    std::vector<uint8_t> o;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) o.push_back((uint8_t)(v >> (8 * i))); };
    auto str = [&](const std::string& s) { o.push_back((uint8_t)s.size()); o.insert(o.end(), s.begin(), s.end()); };
    const char magic[8] = { 'S', 'H', 'G', 'A', 'M', 'E', '0', '1' };
    o.insert(o.end(), magic, magic + 8);
    u32(img.stamp); u32(img.size); u32((uint32_t)img.sections.size()); u32((uint32_t)img.imports.size());
    for (auto& s : img.sections) { u32(s.rva); u32((uint32_t)s.data.size()); o.insert(o.end(), s.data.begin(), s.data.end()); }
    for (auto& i : img.imports) { u32(i.iatRva); o.push_back((uint8_t)i.ordinal); o.push_back((uint8_t)(i.ordinal >> 8)); str(i.dll); str(i.name); }
    return o;
}

inline bool DeserializeGameImage(const uint8_t* p, size_t n, GameImage& img) {
    size_t pos = 0;
    auto u32 = [&](uint32_t& v) { if (pos + 4 > n) return false; v = p[pos] | (p[pos + 1] << 8) | (p[pos + 2] << 16) | ((uint32_t)p[pos + 3] << 24); pos += 4; return true; };
    auto str = [&](std::string& s) { if (pos + 1 > n) return false; size_t l = p[pos++]; if (pos + l > n) return false; s.assign((const char*)p + pos, l); pos += l; return true; };
    if (n < 8 || memcmp(p, "SHGAME01", 8) != 0) return false;
    pos = 8;
    uint32_t ns = 0, ni = 0;
    if (!u32(img.stamp) || !u32(img.size) || !u32(ns) || !u32(ni) || ns > 16 || ni > 4096) return false;
    img.sections.clear(); img.imports.clear();
    for (uint32_t i = 0; i < ns; i++) {
        GameSection s; uint32_t sz = 0;
        if (!u32(s.rva) || !u32(sz) || pos + sz > n || s.rva + sz > img.size) return false;
        s.data.assign(p + pos, p + pos + sz); pos += sz;
        img.sections.push_back(std::move(s));
    }
    for (uint32_t i = 0; i < ni; i++) {
        GameImport g;
        if (!u32(g.iatRva) || pos + 2 > n) return false;
        g.ordinal = (uint16_t)(p[pos] | (p[pos + 1] << 8)); pos += 2;
        if (!str(g.dll) || !str(g.name) || g.iatRva + 4 > img.size) return false;
        img.imports.push_back(std::move(g));
    }
    return true;
}
