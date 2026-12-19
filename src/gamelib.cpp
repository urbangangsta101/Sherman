// Sherman - the game's own libraries, loaded by Sherman instead of by Windows.
//
// Rainbow Six and Eagle Watch use one library of their own: the Voxware voice codec
// (vct32150.dll), which finds its codec plug-in (MVoice.vxp) and loads that in turn. Both come
// with the game. Sherman maps them itself, as it does the game: their sections are copied in,
// moved to where they landed (relocations), and every system function they use is bound to
// Sherman's own (the game's, or for the few only they use, gameapi_libs.cpp), never to Windows.
// Their own startup runs as Windows would run it (DLL_PROCESS_ATTACH).
//
// The game asks for vct32150.dll through its import table (loader.cpp); the codec asks for its
// plug-ins with LoadLibraryA and GetProcAddress, which come here for these files
// (gameapi_system.cpp).
#include "common.h"
#include "platform.h"
#include <mutex>
#include <vector>

void* FindImportOverride(const char* dll, const char* func, WORD ord);

namespace {
struct Library {
    std::string name, path;
    uint8_t* base = nullptr;
    uint32_t size = 0;
    const IMAGE_NT_HEADERS32* nt = nullptr;
    int refs = 1;                         // LoadLibrary less FreeLibrary, as Windows counts
};
std::vector<Library*> s_libs;
std::recursive_mutex s_libsMx;            // (a library's startup may load another)

// Calls counted per import, for the voice self-test ([Debug] VoiceSelfTest): each import goes
// through a small piece of code that counts, then jumps on.
struct Counted { std::string what; volatile LONG count = 0; void* target = nullptr; };
std::vector<Counted*> s_counted;
bool s_count = false;

void* CountingThunk(const std::string& what, void* target) {
    Counted* c = new Counted; c->what = what; c->target = target;
    uint8_t* code = (uint8_t*)plat::CodeAllocate(16);
    if (!code) return target;
    uint32_t cnt = (uint32_t)(uintptr_t)&c->count, tgt = (uint32_t)(uintptr_t)&c->target;
    code[0] = 0xf0; code[1] = 0xff; code[2] = 0x05; memcpy(code + 3, &cnt, 4);     // lock inc dword [count]
    code[7] = 0xff; code[8] = 0x25; memcpy(code + 9, &tgt, 4);                    // jmp [target]
    s_counted.push_back(c);
    return code;
}

std::string BaseName(const std::string& p) {
    size_t s = p.find_last_of("\\/");
    return s == std::string::npos ? p : p.substr(s + 1);
}

bool ReadWhole(const std::string& path, std::vector<uint8_t>& out) {
    uint32_t err = 0;
    plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, err);
    if (!f) return false;
    uint64_t size = 0; uint32_t got = 0;
    bool ok = plat::FileSize(f, size) && size > 0 && size < (64u << 20);
    if (ok) { out.resize((size_t)size); ok = plat::FileRead(f, out.data(), (uint32_t)size, got) && got == size; }
    plat::FileClose(f);
    return ok;
}

// where Windows would find a library given by name only: the program's folder, the current
// folder, the system folders and the Windows folder (the game's folder comes first: Sherman
// may be run from elsewhere)
std::string Locate(const std::string& name) {
    if (name.find_first_of("\\/:") != std::string::npos) {
        if (plat::Exists(name)) return name;
        // (a plug-in the codec found in the game's folder, asked for by a Windows-folder path:
        // see gameapi_libs.cpp)
        std::string b = BaseName(name);
        if (b.size() > 4 && _stricmp(b.c_str() + b.size() - 4, ".vxp") == 0 && plat::Exists(GameDir() + b)) return GameDir() + b;
        return "";
    }
    std::vector<std::string> dirs;
    dirs.push_back(GameDir());
    std::string prog = plat::ProgramPath();
    size_t s = prog.find_last_of("\\/");
    if (s != std::string::npos) dirs.push_back(prog.substr(0, s + 1));
    std::string cur = plat::CurrentDir();
    if (!cur.empty()) dirs.push_back(cur + (cur.back() == '\\' ? "" : "\\"));
    char buf[MAX_PATH];
    uint32_t n = plat::SystemFolder(buf, sizeof buf);
    if (n && n < sizeof buf) dirs.push_back(std::string(buf) + "\\");
    n = plat::WindowsFolder(buf, sizeof buf);
    if (n && n < sizeof buf) { dirs.push_back(std::string(buf) + "\\System\\"); dirs.push_back(std::string(buf) + "\\"); }
    for (auto& d : dirs) if (plat::Exists(d + name)) return d + name;
    return "";
}

const IMAGE_DATA_DIRECTORY& Dir(const Library* l, int i) { return l->nt->OptionalHeader.DataDirectory[i]; }

// maps, relocates and binds a library and runs its startup. why: the reason when it cannot.
Library* Map(const std::string& path, std::string& why) {
    std::vector<uint8_t> file;
    if (!ReadWhole(path, file)) { why = "it could not be read"; return nullptr; }
    if (file.size() < 0x400) { why = "it is too small"; return nullptr; }
    auto dos = (const IMAGE_DOS_HEADER*)file.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > file.size()) {
        why = "it is not a Windows library"; return nullptr;
    }
    auto nt = (const IMAGE_NT_HEADERS32*)(file.data() + dos->e_lfanew);
    const auto& oh = nt->OptionalHeader;
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        !(nt->FileHeader.Characteristics & IMAGE_FILE_DLL) || oh.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        why = "it is not a 32-bit Windows library"; return nullptr;
    }
    if (oh.SizeOfImage < oh.SizeOfHeaders || oh.SizeOfImage > (64u << 20) || oh.SizeOfHeaders > file.size()) { why = "its layout is invalid"; return nullptr; }
    if (oh.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].Size) { why = "it has thread-local data, which Sherman does not load"; return nullptr; }

    uint8_t* base = (uint8_t*)plat::CodeAllocate(oh.SizeOfImage);
    if (!base) { why = "there was no memory for it"; return nullptr; }
    memset(base, 0, oh.SizeOfImage);
    memcpy(base, file.data(), oh.SizeOfHeaders);
    auto sec = IMAGE_FIRST_SECTION(nt);
    if ((const uint8_t*)(sec + nt->FileHeader.NumberOfSections) > file.data() + file.size()) { why = "its section table is invalid"; return nullptr; }
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        const auto& s = sec[i];
        uint32_t vsize = s.Misc.VirtualSize ? s.Misc.VirtualSize : s.SizeOfRawData;
        if (s.VirtualAddress + vsize > oh.SizeOfImage) { why = "a section lies outside it"; return nullptr; }
        uint32_t raw = s.SizeOfRawData < vsize ? s.SizeOfRawData : vsize;
        if (raw) {
            if ((size_t)s.PointerToRawData + raw > file.size()) { why = "a section is cut short"; return nullptr; }
            memcpy(base + s.VirtualAddress, file.data() + s.PointerToRawData, raw);
        }
    }
    Library* l = new Library;
    l->name = BaseName(path); l->path = path; l->base = base; l->size = oh.SizeOfImage;
    l->nt = (const IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);

    // relocations: everything that holds an address of its own moves with it
    uint32_t delta = (uint32_t)(uintptr_t)base - oh.ImageBase;
    const auto& rd = Dir(l, IMAGE_DIRECTORY_ENTRY_BASERELOC);
    if (delta) {
        if (!rd.Size || (nt->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED)) { why = "it cannot be moved (no relocations)"; return nullptr; }
        uint32_t at = rd.VirtualAddress, end = rd.VirtualAddress + rd.Size;
        if (end > oh.SizeOfImage) { why = "its relocations are invalid"; return nullptr; }
        while (at + 8 <= end) {
            auto blk = (const IMAGE_BASE_RELOCATION*)(base + at);
            if (blk->SizeOfBlock < 8 || at + blk->SizeOfBlock > end) break;
            auto e = (const uint16_t*)(blk + 1);
            for (uint32_t k = 0; k < (blk->SizeOfBlock - 8) / 2; k++) {
                int type = e[k] >> 12; uint32_t off = blk->VirtualAddress + (e[k] & 0xfff);
                if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
                if (type != IMAGE_REL_BASED_HIGHLOW || off + 4 > oh.SizeOfImage) { why = "it has a relocation Sherman does not know"; return nullptr; }
                *(uint32_t*)(base + off) += delta;
            }
            at += blk->SizeOfBlock;
        }
    }

    // imports: Sherman's own, only (a library's own versions first: "lib:" in the table)
    const auto& id = Dir(l, IMAGE_DIRECTORY_ENTRY_IMPORT);
    int bound = 0;
    std::string missing;
    if (id.Size) {
        for (auto d = (const IMAGE_IMPORT_DESCRIPTOR*)(base + id.VirtualAddress); d->Name; d++) {
            const char* dll = (const char*)(base + d->Name);
            auto names = (const uint32_t*)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
            auto iat = (uint32_t*)(base + d->FirstThunk);
            for (int k = 0; names[k]; k++) {
                WORD ord = 0; const char* fname = nullptr;
                if (names[k] & IMAGE_ORDINAL_FLAG32) ord = (WORD)(names[k] & 0xffff);
                else fname = (const char*)(base + names[k] + 2);
                std::string libKey = std::string("lib:") + dll;
                void* fn = FindImportOverride(libKey.c_str(), fname, ord);
                if (!fn) fn = FindImportOverride(dll, fname, ord);
                if (!fn) { missing += std::string(" ") + dll + ":" + (fname ? fname : ("#" + std::to_string(ord)).c_str()); continue; }
                if (s_count) fn = CountingThunk(l->name + " " + (fname ? fname : ("#" + std::to_string(ord))), fn);
                iat[k] = (uint32_t)(uintptr_t)fn;
                bound++;
            }
        }
    }
    if (!missing.empty()) { why = "it uses system functions Sherman does not have:" + missing; return nullptr; }
    Log("libraries: %s at %p, %lu bytes, %d imports (all handled by Sherman)", l->name.c_str(), base, (unsigned long)l->size, bound);

    // its startup (the C runtime's, then its own)
    if (oh.AddressOfEntryPoint) {
        typedef BOOL(WINAPI * Entry)(HINSTANCE, DWORD, LPVOID);
        {
            std::lock_guard<std::recursive_mutex> g(s_libsMx);
            s_libs.push_back(l);                    // (findable by its startup)
        }
        BOOL ok = ((Entry)(base + oh.AddressOfEntryPoint))((HINSTANCE)base, DLL_PROCESS_ATTACH, nullptr);
        if (!ok) {
            std::lock_guard<std::recursive_mutex> g(s_libsMx);
            s_libs.pop_back();
            why = "its startup failed"; return nullptr;
        }
    } else {
        std::lock_guard<std::recursive_mutex> g(s_libsMx);
        s_libs.push_back(l);
    }
    return l;
}

Library* Find(const void* handle) {
    std::lock_guard<std::recursive_mutex> g(s_libsMx);
    for (auto l : s_libs) if (l->base == handle) return l;
    return nullptr;
}
Library* FindByName(const std::string& name) {
    std::string b = BaseName(name);
    std::lock_guard<std::recursive_mutex> g(s_libsMx);
    for (auto l : s_libs) if (_stricmp(l->name.c_str(), b.c_str()) == 0) return l;
    // (a name without an extension means .dll)
    if (b.find('.') == std::string::npos) for (auto l : s_libs) if (_stricmp(l->name.c_str(), (b + ".dll").c_str()) == 0) return l;
    return nullptr;
}
}  // namespace

// Is this one of the game's libraries (loaded by Sherman, not by Windows)? The Voxware codec
// and its plug-ins.
bool IsGameLibraryName(const char* name) {
    if (!name) return false;
    std::string b = BaseName(name);
    if (_stricmp(b.c_str(), "vct32150.dll") == 0 || _stricmp(b.c_str(), "vct32150") == 0) return true;
    return b.size() > 4 && _stricmp(b.c_str() + b.size() - 4, ".vxp") == 0;
}

void GameLibraryCountCalls(bool on) { s_count = on; }

// loads (once) one of the game's libraries; null when it is missing or cannot be used (logged)
void* GameLibraryLoad(const char* name) {
    std::lock_guard<std::recursive_mutex> g(s_libsMx);
    if (Library* l = FindByName(name)) { l->refs++; return l->base; }
    std::string path = Locate(name);
    if (path.empty()) return nullptr;
    std::string why;
    Library* l = Map(path, why);
    if (!l) { Log("libraries: %s cannot be used: %s", path.c_str(), why.c_str()); return nullptr; }
    return l->base;
}

// FreeLibrary: when the last user lets go, the library's shutdown runs (DLL_PROCESS_DETACH) and
// it is unloaded; loaded again later, it starts afresh, as with Windows. (The codec loads its
// plug-in for each session and frees it after, and the plug-in keeps state in its globals.)
bool GameLibraryRelease(const void* handle) {
    std::lock_guard<std::recursive_mutex> g(s_libsMx);
    Library* l = Find(handle);
    if (!l) return false;
    if (--l->refs > 0) return true;
    if (l->nt->OptionalHeader.AddressOfEntryPoint) {
        typedef BOOL(WINAPI * Entry)(HINSTANCE, DWORD, LPVOID);
        ((Entry)(l->base + l->nt->OptionalHeader.AddressOfEntryPoint))((HINSTANCE)l->base, DLL_PROCESS_DETACH, nullptr);
    }
    for (size_t i = 0; i < s_libs.size(); i++) if (s_libs[i] == l) { s_libs.erase(s_libs.begin() + i); break; }
    plat::CodeFree(l->base);
    delete l;
    return true;
}

bool IsGameLibrary(const void* handle) { return handle && Find(handle) != nullptr; }
void* GameLibraryFind(const char* name) { Library* l = name ? FindByName(name) : nullptr; return l ? l->base : nullptr; }
std::string GameLibraryPath(const void* handle) { Library* l = Find(handle); return l ? l->path : std::string(); }

// an export, by name or by ordinal (a "name" below 0x10000)
void* GameLibrarySymbol(const void* handle, const char* name) {
    Library* l = Find(handle);
    if (!l) return nullptr;
    const auto& ed = Dir(l, IMAGE_DIRECTORY_ENTRY_EXPORT);
    if (!ed.Size) return nullptr;
    auto e = (const IMAGE_EXPORT_DIRECTORY*)(l->base + ed.VirtualAddress);
    auto funcs = (const uint32_t*)(l->base + e->AddressOfFunctions);
    uint32_t index = 0xffffffff;
    if ((uintptr_t)name < 0x10000) {
        uint32_t ord = (uint32_t)(uintptr_t)name;
        if (ord >= e->Base && ord - e->Base < e->NumberOfFunctions) index = ord - e->Base;
    } else {
        auto names = (const uint32_t*)(l->base + e->AddressOfNames);
        auto ords = (const uint16_t*)(l->base + e->AddressOfNameOrdinals);
        for (uint32_t i = 0; i < e->NumberOfNames; i++)
            if (strcmp((const char*)(l->base + names[i]), name) == 0) { index = ords[i]; break; }
    }
    if (index == 0xffffffff || index >= e->NumberOfFunctions || !funcs[index]) return nullptr;
    uint32_t rva = funcs[index];
    if (rva >= ed.VirtualAddress && rva < ed.VirtualAddress + ed.Size) return nullptr;   // (forwarded: none in these)
    return l->base + rva;
}

// the calls the libraries made, per import (voice self-test)
void GameLibraryLogCalls() {
    for (auto c : s_counted) if (c->count) Log("  %-40s %ld", c->what.c_str(), (long)c->count);
}
