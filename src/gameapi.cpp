// Sherman - the game's operating-system calls.
//
// Time, timers and files: the game's Windows calls are answered by Sherman on its platform
// layer (platform.h). Everything else the game still takes from Windows goes through a small
// routing stub that counts its use; the log lists what was used (the list of what a port to
// another system still has to provide).
#include "common.h"
#include "platform.h"
#include "winabi_mm.h"
#include <mutex>
#include <atomic>
#include <set>
#include <map>
#include <algorithm>
#include <string>
#include <vector>

void AddOverride(const char* dll, const char* func, void* fn);
std::string ConstantsFallback();

// ------------------------------------------------------------------ time
// The game's clocks stand still while Sherman pauses it (the GOCODE MENU): the time spent paused
// is taken off all three, so the game carries on as if no time had passed.
static std::atomic<uint64_t> s_pausedUs{ 0 };       // total time paused before
static std::atomic<uint64_t> s_pauseStart{ 0 };     // non-zero while paused
static uint64_t GameMicros() {
    uint64_t now = plat::Micros(), ps = s_pauseStart.load();
    return (ps ? ps : now) - s_pausedUs.load();
}
void GameClockPause(bool pause) {
    uint64_t now = plat::Micros();
    if (pause) { if (!s_pauseStart.load()) s_pauseStart = now ? now : 1; }
    else if (uint64_t ps = s_pauseStart.exchange(0)) s_pausedUs += now - ps;
}
static DWORD PausedMs() { uint64_t ps = s_pauseStart.load(); return (DWORD)((s_pausedUs.load() + (ps ? plat::Micros() - ps : 0)) / 1000); }
static DWORD WINAPI Api_timeGetTime() { return plat::Millis() - PausedMs(); }
static DWORD WINAPI Api_GetTickCount() { return plat::TickCount() - PausedMs(); }
static BOOL WINAPI Api_QueryPerformanceCounter(LARGE_INTEGER* c) { if (!c) return FALSE; c->QuadPart = (LONGLONG)GameMicros(); return TRUE; }
static BOOL WINAPI Api_QueryPerformanceFrequency(LARGE_INTEGER* f) { if (!f) return FALSE; f->QuadPart = 1000000; return TRUE; }
static MMRESULT WINAPI Api_timeBeginPeriod(UINT ms) { if (!ms) return TIMERR_NOCANDO; plat::SetTimerResolution(ms, true); return TIMERR_NOERROR; }
static MMRESULT WINAPI Api_timeEndPeriod(UINT ms) { if (!ms) return TIMERR_NOCANDO; plat::SetTimerResolution(ms, false); return TIMERR_NOERROR; }

struct GameTimer { LPTIMECALLBACK cb; DWORD_PTR user; UINT flags; };
static std::mutex s_gtMx;
static std::vector<std::pair<uint32_t, GameTimer>> s_gameTimers;
static void TimerFired(uint32_t id, uintptr_t) {
    GameTimer t;
    { std::lock_guard<std::mutex> l(s_gtMx); bool found = false;
      for (auto& e : s_gameTimers) if (e.first == id) { t = e.second; found = true; break; }
      if (!found) return; }
    if (t.flags & TIME_CALLBACK_EVENT_SET) GameSetEvent((void*)t.cb);
    else if (t.flags & TIME_CALLBACK_EVENT_PULSE) {
        LogOnce("api-pulse", "platform: a game timer pulses an event (signalled instead)");
        GameSetEvent((void*)t.cb);
    }
    else t.cb(id, 0, t.user, 0, 0);
}
static MMRESULT WINAPI Api_timeSetEvent(UINT delay, UINT, LPTIMECALLBACK cb, DWORD_PTR user, UINT flags) {
    if (!cb) return 0;
    std::lock_guard<std::mutex> l(s_gtMx);       // (held while starting, so a quick first firing finds its entry)
    uint32_t id = plat::TimerStart(delay ? delay : 1, (flags & TIME_PERIODIC) != 0, TimerFired, 0);
    if (!id) return 0;
    s_gameTimers.push_back({ id, GameTimer{ cb, user, flags } });
    LogOnce("api-timer", "platform: game timer every %u ms (Sherman's timer)", delay);
    return id;
}
static MMRESULT WINAPI Api_timeKillEvent(UINT id) {
    { std::lock_guard<std::mutex> l(s_gtMx);
      bool found = false;
      for (size_t i = 0; i < s_gameTimers.size(); i++) if (s_gameTimers[i].first == id) { s_gameTimers.erase(s_gameTimers.begin() + i); found = true; break; }
      if (!found) return MMSYSERR_INVALPARAM; }
    plat::TimerStop(id);
    return TIMERR_NOERROR;
}

// ------------------------------------------------------------------ files
// The game gets Sherman file objects as its handles; every handle function checks whether a
// handle is one of them (anything else, such as the console, events or threads, is Windows').
static std::mutex s_fMx;
static std::set<HANDLE> s_files, s_finds;
static bool IsFile(HANDLE h) { std::lock_guard<std::mutex> l(s_fMx); return s_files.count(h) != 0; }
static bool IsFind(HANDLE h) { std::lock_guard<std::mutex> l(s_fMx); return s_finds.count(h) != 0; }
static plat::File* F(HANDLE h) { return (plat::File*)h; }
// files whose contents Sherman gives the game from memory (training.cpp: the training hints with
// the player's keys)
struct MemFile { std::string d; size_t pos = 0; };
static std::set<HANDLE> s_mem;
static MemFile* Mem(HANDLE h) { std::lock_guard<std::mutex> l(s_fMx); return s_mem.count(h) ? (MemFile*)h : nullptr; }
std::string TrainingHintText(const std::string& path, const std::string& original);
static std::string SmallFileText(const std::string& path) {          // (up to 4 KB; "" if bigger or missing)
    uint32_t err = 0; std::string out;
    plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, err);
    if (!f) return out;
    uint64_t size = 0;
    if (plat::FileSize(f, size) && size > 0 && size <= 4096) {
        out.resize((size_t)size); uint32_t got = 0;
        if (!plat::FileRead(f, &out[0], (uint32_t)size, got) || got != size) out.clear();
    }
    plat::FileClose(f);
    return out;
}
// Eagle Watch's files over Rainbow Six's (missionpack.cpp; nothing changes without -missionpack)
std::string OverlayRead(const std::string& path);
std::string ReadPath(const std::string& path);   // missionpack.cpp: mods\data (USE ALTERNATIVE ASSETS), Eagle Watch's files
std::string OverlayWrite(const std::string& path, bool copyFirst);
bool OverlayRemove(const std::string& path, uint32_t& err);
bool OverlayMakeDir(const std::string& path, uint32_t& err);
bool OverlayFind(const std::string& pattern, std::vector<plat::FindEntry>& out, uint32_t& err);
struct OvFind { std::vector<plat::FindEntry> e; size_t next = 0; };
static std::set<HANDLE> s_ovFinds;

static HANDLE WINAPI Api_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES, DWORD disp, DWORD flags, HANDLE) {
    if (!name) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    std::string path = name;
    // Constants.txt: the one beside Sherman.exe, else data\Constants.txt (the game opens it with
    // OPEN_ALWAYS, which would otherwise leave an empty file behind)
    if (!(access & GENERIC_WRITE) && !plat::Exists(path)) {
        const char* b = name + strlen(name);
        while (b > name && b[-1] != '\\' && b[-1] != '/' && b[-1] != ':') b--;
        if (_stricmp(b, "Constants.txt") == 0) { std::string alt = ConstantsFallback(); if (!alt.empty()) { path = alt; disp = OPEN_EXISTING; } }
    }
    plat::OpenMode mode;
    switch (disp) {
    case CREATE_NEW: mode = plat::CreateNew; break;
    case CREATE_ALWAYS: mode = plat::CreateAlways; break;
    case OPEN_EXISTING: mode = plat::OpenExisting; break;
    case OPEN_ALWAYS: mode = plat::OpenAlways; break;
    case TRUNCATE_EXISTING: mode = plat::TruncateExisting; break;
    default: plat::LastErrorSet(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    int acc = ((access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA)) ? 1 : 0) | ((access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA)) ? 2 : 0);
    {
        bool writes = (acc & 2) || mode == plat::CreateAlways || mode == plat::CreateNew || mode == plat::TruncateExisting;
        if (!writes) {
            path = ReadPath(path);
            size_t n = path.size();
            if (n > 4 && _stricmp(path.c_str() + n - 4, ".txt") == 0 && (mode == plat::OpenExisting || mode == plat::OpenAlways)) {
                std::string orig = SmallFileText(path);
                std::string now = orig.empty() ? std::string() : TrainingHintText(path, orig);
                if (!now.empty()) {
                    MemFile* m = new MemFile{ now, 0 };
                    plat::LastErrorSet(NO_ERROR);
                    std::lock_guard<std::mutex> l(s_fMx); s_mem.insert((HANDLE)m);
                    return (HANDLE)m;
                }
            }
        }
        else if (g_missionPack) path = OverlayWrite(path, mode == plat::OpenExisting || mode == plat::OpenAlways);
    }
    uint32_t err = 0;
    plat::File* f = plat::FileOpen(path, acc, (int)share, mode, flags, err);
    plat::LastErrorSet(err);
    if (!f) return INVALID_HANDLE_VALUE;
    std::lock_guard<std::mutex> l(s_fMx); s_files.insert((HANDLE)f);
    return (HANDLE)f;
}
static BOOL WINAPI Api_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    if (MemFile* m = Mem(h)) {
        size_t k = m->pos < m->d.size() ? (std::min)((size_t)n, m->d.size() - m->pos) : 0;
        if (k) memcpy(buf, m->d.data() + m->pos, k);
        m->pos += k;
        if (got) *got = (DWORD)k;
        return TRUE;
    }
    if (!IsFile(h)) return plat::SysRead(h, buf, n, (uint32_t*)got, ov);
    uint32_t g = 0; bool ok = plat::FileRead(F(h), buf, n, g);
    if (got) *got = g;
    return ok;
}
static BOOL WINAPI Api_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov) {
    if (!IsFile(h)) return plat::SysWrite(h, buf, n, (uint32_t*)put, ov);
    uint32_t p = 0; bool ok = plat::FileWrite(F(h), buf, n, p);
    if (put) *put = p;
    return ok;
}
static DWORD WINAPI Api_SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD method) {
    if (MemFile* m = Mem(h)) {
        int64_t off = hi ? (int64_t)(((uint64_t)(uint32_t)*hi << 32) | (uint32_t)lo) : (int64_t)lo;
        int64_t p = (method == FILE_BEGIN ? 0 : method == FILE_CURRENT ? (int64_t)m->pos : (int64_t)m->d.size()) + off;
        if (p < 0) { plat::LastErrorSet(ERROR_NEGATIVE_SEEK); return INVALID_SET_FILE_POINTER; }
        m->pos = (size_t)p;
        if (hi) *hi = 0;
        plat::LastErrorSet(NO_ERROR);
        return (DWORD)p;
    }
    if (!IsFile(h)) return plat::SysSeek(h, lo, (int32_t*)hi, method);
    int64_t off = hi ? (int64_t)(((uint64_t)(uint32_t)*hi << 32) | (uint32_t)lo) : (int64_t)lo;
    uint64_t pos = 0;
    if (!plat::FileSeek(F(h), off, method == FILE_BEGIN ? 0 : method == FILE_CURRENT ? 1 : 2, pos)) { plat::LastErrorSet(ERROR_NEGATIVE_SEEK); return INVALID_SET_FILE_POINTER; }
    if (hi) *hi = (LONG)(pos >> 32);
    plat::LastErrorSet(NO_ERROR);
    return (DWORD)pos;
}
static DWORD WINAPI Api_GetFileSize(HANDLE h, LPDWORD hi) {
    if (MemFile* m = Mem(h)) { if (hi) *hi = 0; plat::LastErrorSet(NO_ERROR); return (DWORD)m->d.size(); }
    if (!IsFile(h)) return plat::SysSize(h, (uint32_t*)hi);
    uint64_t s = 0;
    if (!plat::FileSize(F(h), s)) return INVALID_FILE_SIZE;
    if (hi) *hi = (DWORD)(s >> 32);
    plat::LastErrorSet(NO_ERROR);
    return (DWORD)s;
}
static DWORD WINAPI Api_GetFileType(HANDLE h) { return IsFile(h) || Mem(h) ? FILE_TYPE_DISK : plat::SysFileType(h); }
static BOOL WINAPI Api_FlushFileBuffers(HANDLE h) { return IsFile(h) ? plat::FileFlush(F(h)) : plat::SysFlush(h); }
static BOOL WINAPI Api_SetEndOfFile(HANDLE h) { return IsFile(h) ? plat::FileTruncate(F(h)) : plat::SysTruncate(h); }
static BOOL WINAPI Api_CloseHandle(HANDLE h) {
    {
        std::lock_guard<std::mutex> l(s_fMx);
        auto it = s_files.find(h);
        if (it != s_files.end()) { s_files.erase(it); plat::FileClose(F(h)); return TRUE; }
        if (s_mem.erase(h)) { delete (MemFile*)h; return TRUE; }
    }
    bool GameCloseObject(void* h);                    // the game's events and threads (gameapi_runtime.cpp)
    if (GameCloseObject(h)) return TRUE;
    return plat::SysClose(h);
}

static void ToFindData(const plat::FindEntry& e, LPWIN32_FIND_DATAA d) {
    memset(d, 0, sizeof *d);
    d->dwFileAttributes = e.attrs ? e.attrs : (e.dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL);
    auto ft = [](uint64_t v, FILETIME& t) { t.dwLowDateTime = (DWORD)v; t.dwHighDateTime = (DWORD)(v >> 32); };
    ft(e.created, d->ftCreationTime); ft(e.accessed, d->ftLastAccessTime); ft(e.written, d->ftLastWriteTime);
    d->nFileSizeHigh = (DWORD)(e.size >> 32); d->nFileSizeLow = (DWORD)e.size;
    strncpy(d->cFileName, e.name.c_str(), MAX_PATH - 1);
}
// USE ALTERNATIVE ASSETS: a listing of a folder in the game's data, with the files in the same
// folder of mods added (missionpack.cpp: ModFindPattern). The game's own files first, as they
// always came (the game numbers some things by that order); a file mods replaces stays in its
// place with the mods file's size and times; then the files only mods has, by name.
std::string ModFindPattern(const std::string& pattern);
static bool ListAll(const std::string& pat, std::vector<plat::FindEntry>& out, uint32_t& err) {
    plat::FindEntry e; err = 0;
    plat::Find* f = plat::FindFirst(pat, e, err);
    if (!f) return false;
    do out.push_back(e); while (plat::FindNext(f, e, err));
    plat::FindClose(f);
    return true;
}
static bool ModMerge(const char* pat, std::vector<plat::FindEntry>& base) {
    std::string mp = ModFindPattern(pat);
    if (mp.empty()) return false;
    std::vector<plat::FindEntry> mods; uint32_t err = 0;
    if (!ListAll(mp, mods, err) || mods.empty()) return false;
    auto up = [](std::string a) { for (auto& c : a) c = (char)toupper((unsigned char)c); return a; };
    std::map<std::string, size_t> at;
    for (size_t i = 0; i < base.size(); i++) at[up(base[i].name)] = i;
    std::vector<plat::FindEntry> added;
    for (auto& m : mods) {
        if (m.name == "." || m.name == "..") continue;
        auto it = at.find(up(m.name));
        if (it != at.end()) {
            plat::FindEntry& b = base[it->second];
            if (!b.dir && !m.dir) { b.size = m.size; b.created = m.created; b.accessed = m.accessed; b.written = m.written; }
        } else added.push_back(m);
    }
    std::sort(added.begin(), added.end(), [&](const plat::FindEntry& a, const plat::FindEntry& b) { return up(a.name) < up(b.name); });
    static int logged = 0;
    if (!added.empty() && logged++ < 10) Log("mods: %s lists %d more file(s) from mods (%s...)", pat, (int)added.size(), added[0].name.c_str());
    base.insert(base.end(), added.begin(), added.end());
    return true;
}
static HANDLE WINAPI Api_FindFirstFileA(LPCSTR pat, LPWIN32_FIND_DATAA d) {
    if (!pat || !d) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    // (the question asked without touching the thread's last error, which the voice codec reads
    // after its search for its plug-in: Windows path calls may change it)
    uint32_t keepErr = plat::LastError();
    bool modded = g_cfg.useMods && !ModFindPattern(pat).empty();
    plat::LastErrorSet(keepErr);
    if (modded) {
        OvFind* o = new OvFind(); uint32_t err = ERROR_FILE_NOT_FOUND;
        if (!(g_missionPack && OverlayFind(pat, o->e, err))) { o->e.clear(); ListAll(pat, o->e, err); }
        ModMerge(pat, o->e);
        if (o->e.empty()) { delete o; plat::LastErrorSet(err ? err : ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
        ToFindData(o->e[0], d); o->next = 1;
        plat::LastErrorSet(keepErr);
        std::lock_guard<std::mutex> l(s_fMx); s_ovFinds.insert((HANDLE)o);
        return (HANDLE)o;
    }
    if (g_missionPack) {
        OvFind* o = new OvFind(); uint32_t err = 0;
        if (OverlayFind(pat, o->e, err)) {
            if (g_cfg.logLevel >= 2) { std::string n; for (auto& e : o->e) n += e.name + " "; Log("mission pack: list %s: %s", pat, n.c_str()); }
            if (o->e.empty()) { delete o; plat::LastErrorSet(err); return INVALID_HANDLE_VALUE; }
            ToFindData(o->e[0], d); o->next = 1;
            std::lock_guard<std::mutex> l(s_fMx); s_ovFinds.insert((HANDLE)o);
            return (HANDLE)o;
        }
        delete o;
    }
    plat::FindEntry e; uint32_t err = 0;
    plat::Find* f = plat::FindFirst(pat, e, err);
    if (!f) { plat::LastErrorSet(err); return INVALID_HANDLE_VALUE; }
    ToFindData(e, d);
    std::lock_guard<std::mutex> l(s_fMx); s_finds.insert((HANDLE)f);
    return (HANDLE)f;
}
static BOOL WINAPI Api_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA d) {
    {
        std::lock_guard<std::mutex> l(s_fMx);
        if (s_ovFinds.count(h)) {
            OvFind* o = (OvFind*)h;
            if (o->next >= o->e.size()) { plat::LastErrorSet(ERROR_NO_MORE_FILES); return FALSE; }
            ToFindData(o->e[o->next++], d);
            return TRUE;
        }
    }
    if (!IsFind(h)) return plat::SysFindNext(h, d);
    plat::FindEntry e; uint32_t err = 0;
    if (!plat::FindNext((plat::Find*)h, e, err)) { plat::LastErrorSet(err); return FALSE; }
    ToFindData(e, d);
    return TRUE;
}
static BOOL WINAPI Api_FindClose(HANDLE h) {
    {
        std::lock_guard<std::mutex> l(s_fMx);
        auto it = s_finds.find(h);
        if (it != s_finds.end()) { s_finds.erase(it); plat::FindClose((plat::Find*)h); return TRUE; }
        auto ov = s_ovFinds.find(h);
        if (ov != s_ovFinds.end()) { s_ovFinds.erase(ov); delete (OvFind*)h; return TRUE; }
    }
    return plat::SysFindClose(h);
}
static DWORD WINAPI Api_GetFileAttributesA(LPCSTR p) { if (!p) return INVALID_FILE_ATTRIBUTES; uint32_t err = 0; DWORD a = plat::Attributes(ReadPath(p), err); if (a == INVALID_FILE_ATTRIBUTES) plat::LastErrorSet(err); return a; }
static BOOL WINAPI Api_DeleteFileA(LPCSTR p) { uint32_t err = 0; if (p && (g_missionPack ? OverlayRemove(p, err) : plat::Remove(p, err))) return TRUE; plat::LastErrorSet(p ? err : ERROR_INVALID_PARAMETER); return FALSE; }
static BOOL WINAPI Api_CreateDirectoryA(LPCSTR p, LPSECURITY_ATTRIBUTES) { uint32_t err = 0; if (p && (g_missionPack ? OverlayMakeDir(p, err) : plat::MakeDir(p, err))) return TRUE; plat::LastErrorSet(p ? err : ERROR_INVALID_PARAMETER); return FALSE; }
static BOOL WINAPI Api_RemoveDirectoryA(LPCSTR p) { uint32_t err = 0; if (p && plat::RemoveDir(g_missionPack ? OverlayWrite(p, false) : std::string(p), err)) return TRUE; plat::LastErrorSet(p ? err : ERROR_INVALID_PARAMETER); return FALSE; }
static BOOL WINAPI Api_CopyFileA(LPCSTR a, LPCSTR b, BOOL failIfExists) { uint32_t err = 0; if (a && b && plat::Copy(ReadPath(a), g_missionPack ? OverlayWrite(b, false) : std::string(b), failIfExists != 0, err)) return TRUE; plat::LastErrorSet(a && b ? err : ERROR_INVALID_PARAMETER); return FALSE; }
static DWORD WINAPI Api_GetFullPathNameA(LPCSTR p, DWORD n, LPSTR buf, LPSTR* filePart) {
    if (!p) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    std::string full = plat::FullPath(p);
    if (full.size() + 1 > n) return (DWORD)full.size() + 1;
    memcpy(buf, full.c_str(), full.size() + 1);
    if (filePart) { char* s = strrchr(buf, '\\'); *filePart = s && s[1] ? s + 1 : nullptr; }
    return (DWORD)full.size();
}
static DWORD WINAPI Api_GetCurrentDirectoryA(DWORD n, LPSTR buf) {
    std::string d = plat::CurrentDir();
    if (d.size() + 1 > n) return (DWORD)d.size() + 1;
    memcpy(buf, d.c_str(), d.size() + 1);
    return (DWORD)d.size();
}

// ------------------------------------------------------------------ everything else: routed and counted
// Each import Sherman does not answer itself gets a 14-byte stub: count the call, then jump to
// the Windows function (mov eax, &count; lock inc [eax]; jmp [&target]). Windows functions do not
// take arguments in eax, so using it here is safe.
struct Route { std::string dll, name; volatile LONG count; void* target; bool reported; };
static std::vector<Route*> s_routes;
static uint8_t* s_stubs = nullptr; static size_t s_stubUsed = 0;
static const size_t kStubSize = 14, kStubBytes = 64 * 1024;

void* RouteImport(const char* dll, const char* name, WORD ord, void* fn) {
    if (!fn) return fn;
    if (!s_stubs) s_stubs = (uint8_t*)plat::CodeAllocate(kStubBytes);
    if (!s_stubs || s_stubUsed + kStubSize > kStubBytes) return fn;
    Route* r = new Route{ dll, name ? name : ("#" + std::to_string(ord)), 0, fn, false };
    s_routes.push_back(r);
    uint8_t* p = s_stubs + s_stubUsed; s_stubUsed += kStubSize;
    uint32_t cnt = (uint32_t)(uintptr_t)&r->count, tgt = (uint32_t)(uintptr_t)&r->target;
    p[0] = 0xB8; memcpy(p + 1, &cnt, 4);                    // mov eax, &count
    p[5] = 0xF0; p[6] = 0xFF; p[7] = 0x00;                  // lock inc dword [eax]
    p[8] = 0xFF; p[9] = 0x25; memcpy(p + 10, &tgt, 4);      // jmp [target]
    plat::CodeFlush(p, kStubSize);
    return p;
}

// newly used Windows functions since the last report (all of them at exit)
void ReportPlatformUse(bool final) {
    std::string line; int n = 0, used = 0;
    for (Route* r : s_routes) {
        if (r->count) used++;
        if (r->count && (!r->reported || final)) {
            if (final) line += r->dll + ":" + r->name + "=" + std::to_string(r->count) + " ";
            else line += r->dll + ":" + r->name + " ";
            r->reported = true; n++;
        }
    }
    if (final) Log("platform: Windows functions the game used this session (%d of %d routed): %s", used, (int)s_routes.size(), line.c_str());
    else if (n) Log("platform: game now also uses %s", line.c_str());
}
void WaveTempCleanup();     // wavefile.cpp: sound swap files left
static void WINAPI Api_ExitProcess(UINT code) {
    ReportPlatformUse(true);
    WaveTempCleanup();
    plat::ProcessExit(code);
}

void RegisterRuntimeApi();      // gameapi_runtime.cpp
void RegisterWindowApi();       // gameapi_window.cpp
void RegisterTextDrawingApi();  // gameapi_window.cpp
void RegisterNetApi();          // gameapi_net.cpp
void RegisterSystemApi();       // gameapi_system.cpp
void RegisterWaveFileApi();     // wavefile.cpp
void RegisterGameApi() {
    RegisterRuntimeApi();
    RegisterWindowApi();
    RegisterTextDrawingApi();
    RegisterNetApi();
    RegisterSystemApi();
    RegisterWaveFileApi();
    const char* k = "KERNEL32.dll"; const char* mm = "WINMM.dll";
    AddOverride(mm, "timeGetTime", (void*)Api_timeGetTime);
    AddOverride(mm, "timeBeginPeriod", (void*)Api_timeBeginPeriod);
    AddOverride(mm, "timeEndPeriod", (void*)Api_timeEndPeriod);
    AddOverride(mm, "timeSetEvent", (void*)Api_timeSetEvent);
    AddOverride(mm, "timeKillEvent", (void*)Api_timeKillEvent);
    AddOverride(k, "GetTickCount", (void*)Api_GetTickCount);
    AddOverride(k, "QueryPerformanceCounter", (void*)Api_QueryPerformanceCounter);
    AddOverride(k, "QueryPerformanceFrequency", (void*)Api_QueryPerformanceFrequency);
    AddOverride(k, "CreateFileA", (void*)Api_CreateFileA);
    AddOverride(k, "ReadFile", (void*)Api_ReadFile);
    AddOverride(k, "WriteFile", (void*)Api_WriteFile);
    AddOverride(k, "SetFilePointer", (void*)Api_SetFilePointer);
    AddOverride(k, "GetFileSize", (void*)Api_GetFileSize);
    AddOverride(k, "GetFileType", (void*)Api_GetFileType);
    AddOverride(k, "FlushFileBuffers", (void*)Api_FlushFileBuffers);
    AddOverride(k, "SetEndOfFile", (void*)Api_SetEndOfFile);
    AddOverride(k, "CloseHandle", (void*)Api_CloseHandle);
    AddOverride(k, "FindFirstFileA", (void*)Api_FindFirstFileA);
    AddOverride(k, "FindNextFileA", (void*)Api_FindNextFileA);
    AddOverride(k, "FindClose", (void*)Api_FindClose);
    AddOverride(k, "GetFileAttributesA", (void*)Api_GetFileAttributesA);
    AddOverride(k, "DeleteFileA", (void*)Api_DeleteFileA);
    AddOverride(k, "CreateDirectoryA", (void*)Api_CreateDirectoryA);
    AddOverride(k, "RemoveDirectoryA", (void*)Api_RemoveDirectoryA);
    AddOverride(k, "CopyFileA", (void*)Api_CopyFileA);
    AddOverride(k, "GetFullPathNameA", (void*)Api_GetFullPathNameA);
    AddOverride(k, "GetCurrentDirectoryA", (void*)Api_GetCurrentDirectoryA);
    AddOverride(k, "ExitProcess", (void*)Api_ExitProcess);
}
