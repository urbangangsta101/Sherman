// Sherman - the game's runtime calls on Sherman's own layer (see platform.h):
//   threads, locks and events      CreateThread, critical sections, CreateEventA, SetEvent, WaitForMultipleObjects
//   memory                         HeapCreate/Alloc/ReAlloc/Size/Free/Destroy, VirtualAlloc/VirtualFree
//   text and locale                code pages, character types, case mapping, comparison
//   start-up and environment       command line, start-up info, program path, version, environment
//   date and time                  GetSystemTime, GetLocalTime, file time conversions, MulDiv
//   process and checks             GetCurrentProcess/TerminateProcess (the end), IsBad*Ptr, standard handles
//   window sizes                   GetSystemMetrics, AdjustWindowRect(Ex)
// The game's C runtime (statically linked, single-threaded) is the main user of most of these;
// the game itself uses the threads, locks and events for its sound streaming.
#include "common.h"
#include "platform.h"
#include <map>
#include <mutex>
#include <set>
#include <vector>

void AddOverride(const char* dll, const char* func, void* fn);
void NoteGameThread(void* nativeHandle);       // loader.cpp: for the load profiler

// ------------------------------------------------------------------ threads, locks and events
// Events and threads the game creates are Sherman objects; their pointers are the game's
// handles. CloseHandle (gameapi.cpp) asks here first.
static std::mutex s_objMx;
static std::set<void*> s_events, s_threads;

bool IsGameEvent(void* h) { std::lock_guard<std::mutex> l(s_objMx); return s_events.count(h) != 0; }
bool IsGameThread(void* h) { std::lock_guard<std::mutex> l(s_objMx); return s_threads.count(h) != 0; }

// Sherman's own code signals the game's events (sound notifications, the timer's event mode)
// through here; anything that is not one of the game's events is a Windows handle.
bool GameSetEvent(void* h) {
    if (!h) return false;
    if (IsGameEvent(h)) { plat::EventSet((plat::Event*)h); return true; }
    return plat::HandleSignal(h);
}
bool GameCloseObject(void* h) {
    {
        std::lock_guard<std::mutex> l(s_objMx);
        if (s_events.erase(h)) { plat::EventDestroy((plat::Event*)h); return true; }
        if (s_threads.erase(h)) { plat::ThreadClose((plat::Thread*)h); return true; }
    }
    return false;
}

static HANDLE WINAPI Api_CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR name) {
    if (name && *name) LogOnce("api-namedevent", "platform: the game asked for a named event (%s): made as an unnamed one", name);
    plat::Event* e = plat::EventCreate(manual != 0, initial != 0);
    if (!e) return nullptr;
    std::lock_guard<std::mutex> l(s_objMx);
    s_events.insert(e);
    return (HANDLE)e;
}
static BOOL WINAPI Api_SetEvent(HANDLE h) { return GameSetEvent(h) ? TRUE : FALSE; }
static DWORD WINAPI Api_WaitForMultipleObjects(DWORD n, const HANDLE* hs, BOOL all, DWORD ms) {
    if (!hs || n == 0 || n > 64) return WAIT_FAILED;
    plat::Event* evs[64];
    for (DWORD i = 0; i < n; i++) {
        if (!IsGameEvent(hs[i])) {
            LogOnce("api-waitforeign", "platform: the game waited on a handle that is not one of its events");
            return plat::HandlesWait(n, (void* const*)hs, all != 0, ms);   // (not expected: all its waits are on its events)
        }
        evs[i] = (plat::Event*)hs[i];
    }
    int r = plat::WaitEvents(evs, (int)n, all != 0, ms == INFINITE ? plat::kWaitForever : ms);
    if (r >= 0) return WAIT_OBJECT_0 + (DWORD)r;
    return r == -1 ? WAIT_TIMEOUT : WAIT_FAILED;
}

// Critical sections: the game's CRITICAL_SECTION holds a pointer to Sherman's lock (in its
// first field; the game never looks inside).
static void WINAPI Api_InitializeCriticalSection(LPCRITICAL_SECTION cs) {
    memset(cs, 0, sizeof *cs);
    *(plat::Mutex**)cs = plat::MutexCreate();
}
// A deleted section stays usable for a while: the game's streaming-sound object deletes its section
// and frees itself without waiting for its thread (0x44a1d0), which may still take the section a
// moment later. Windows lets that pass, so the lock is only destroyed some seconds after.
static void WINAPI Api_DeleteCriticalSection(LPCRITICAL_SECTION cs) {
    struct Retired { plat::Mutex* m; uint32_t at; };
    static std::vector<Retired> retired;
    static std::mutex retiredLock;
    plat::Mutex* m = *(plat::Mutex**)cs;
    if (!m) return;
    std::lock_guard<std::mutex> g(retiredLock);
    uint32_t now = plat::TickCount();
    size_t k = 0;
    for (auto& r : retired) { if (now - r.at >= 10000) plat::MutexDestroy(r.m); else retired[k++] = r; }
    retired.resize(k);
    retired.push_back({ m, now });                 // (the pointer stays in the section, as Windows leaves its fields)
}
static void WINAPI Api_EnterCriticalSection(LPCRITICAL_SECTION cs) { if (plat::Mutex* m = *(plat::Mutex**)cs) plat::MutexLock(m); }
static void WINAPI Api_LeaveCriticalSection(LPCRITICAL_SECTION cs) { if (plat::Mutex* m = *(plat::Mutex**)cs) plat::MutexUnlock(m); }

// The game's thread functions end with a plain 'ret' (they leave their argument on the stack),
// where Windows expects 'ret 4'; Windows' own thread start does not mind, so neither may
// Sherman: the stack pointer is put back after the call whichever way the function returns.
struct ThreadStartArgs { LPTHREAD_START_ROUTINE fn; void* arg; };
static uint32_t CallThreadFunction(void* fn, void* arg) {
    uint32_t r;
    __asm__ __volatile__(
        "movl %%esp, %%esi\n\t"
        "pushl %2\n\t"
        "call *%1\n\t"
        "movl %%esi, %%esp"
        : "=a"(r) : "r"(fn), "r"(arg) : "esi", "ecx", "edx", "memory", "cc");
    return r;
}
static uint32_t RunGameThread(void* p) {
    ThreadStartArgs a = *(ThreadStartArgs*)p;
    delete (ThreadStartArgs*)p;
    return CallThreadFunction((void*)a.fn, a.arg);
}
static HANDLE WINAPI Api_CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE start, LPVOID param, DWORD flags, LPDWORD id) {
    if (flags & CREATE_SUSPENDED) LogOnce("api-suspended", "platform: the game asked for a suspended thread (started at once)");
    uint32_t tid = 0;
    plat::Thread* t = plat::ThreadStart(RunGameThread, new ThreadStartArgs{ start, param }, tid);
    if (!t) return nullptr;
    if (id) *id = tid;
    { std::lock_guard<std::mutex> l(s_objMx); s_threads.insert(t); }
    NoteGameThread(plat::ThreadNativeHandle(t));
    Log("game started a thread at %08lx (id %u)", (unsigned long)(uintptr_t)start, tid);
    return (HANDLE)t;
}

// ------------------------------------------------------------------ memory
// The heap: the game's own private heap(s) from Sherman's layer.
static plat::Heap* H(HANDLE h) { return (plat::Heap*)h; }
static HANDLE WINAPI Api_HeapCreate(DWORD, SIZE_T, SIZE_T) { return (HANDLE)plat::HeapNew(); }
static BOOL WINAPI Api_HeapDestroy(HANDLE h) { return h && plat::HeapDelete(H(h)); }
static LPVOID WINAPI Api_HeapAlloc(HANDLE h, DWORD flags, SIZE_T n) {
    return h ? plat::HeapAllocate(H(h), n, (flags & HEAP_ZERO_MEMORY) != 0) : nullptr;
}
static BOOL WINAPI Api_HeapFree(HANDLE h, DWORD, LPVOID p) {
    if (!p) return TRUE;
    return h && plat::HeapRelease(H(h), p);
}
static SIZE_T WINAPI Api_HeapSize(HANDLE h, DWORD, LPCVOID p) { return h && p ? plat::HeapBlockSize(H(h), p) : (SIZE_T)-1; }
static LPVOID WINAPI Api_HeapReAlloc(HANDLE h, DWORD flags, LPVOID p, SIZE_T n) {
    if (!h || !p) return nullptr;
    return plat::HeapResize(H(h), p, n, (flags & HEAP_ZERO_MEMORY) != 0, (flags & HEAP_REALLOC_IN_PLACE_ONLY) != 0);
}

static LPVOID WINAPI Api_VirtualAlloc(LPVOID at, SIZE_T n, DWORD type, DWORD protect) {
    if (protect != PAGE_READWRITE) LogOnce("api-vprot", "platform: VirtualAlloc protection %lx (read/write used)", protect);
    type &= MEM_RESERVE | MEM_COMMIT;
    if (type == (MEM_RESERVE | MEM_COMMIT)) return plat::MemReserveCommit(at, n);
    if (type == MEM_RESERVE) return plat::MemReserve(at, n);
    if (type == MEM_COMMIT) return plat::MemCommit(at, n);
    return nullptr;
}
static BOOL WINAPI Api_VirtualFree(LPVOID at, SIZE_T n, DWORD type) {
    if (type == MEM_RELEASE) return n == 0 && plat::MemRelease(at);
    if (type == MEM_DECOMMIT) return plat::MemDecommit(at, n);
    return FALSE;
}

// ------------------------------------------------------------------ text and locale
// The game's text is Windows-1252 ("ANSI"): its code page is 1252 everywhere.
static const uint16_t kCp1252High[32] = {    // 0x80-0x9F
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178 };
static size_t WLen(const WCHAR* s) { size_t n = 0; while (s[n]) n++; return n; }   // (wcslen: WCHAR is 16 bits on every system)
static WCHAR ToWide(uint8_t c) { return c >= 0x80 && c < 0xA0 ? (WCHAR)kCp1252High[c - 0x80] : (WCHAR)c; }
static int ToNarrow(WCHAR w) {        // -1: no such character in 1252
    if (w < 0x80 || (w >= 0xA0 && w <= 0xFF)) return (int)w;
    for (int i = 0; i < 32; i++) if (kCp1252High[i] == w) return 0x80 + i;
    return -1;
}
static WCHAR WUpper(WCHAR c) {
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) return (WCHAR)(c - 32);
    if (c == 0xFF) return 0x178;
    if (c == 0x161 || c == 0x17E || c == 0x153) return (WCHAR)(c - 1);
    return c;
}
static WCHAR WLower(WCHAR c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return (WCHAR)(c + 32);
    if (c == 0x178) return 0xFF;
    if (c == 0x160 || c == 0x17D || c == 0x152) return (WCHAR)(c + 1);
    return c;
}
static WORD CType1(WCHAR c) {
    WORD t = C1_DEFINED;
    bool up = WLower(c) != c, lo = WUpper(c) != c || c == 0xDF || c == 0xB5;
    if (up) t |= C1_UPPER | C1_ALPHA;
    if (lo) t |= C1_LOWER | C1_ALPHA;
    if (c == 0xAA || c == 0xBA) t |= C1_ALPHA | C1_LOWER;
    if (c >= '0' && c <= '9') t |= C1_DIGIT | C1_XDIGIT;
    if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) t |= C1_XDIGIT;
    if (c == ' ' || (c >= 9 && c <= 13) || c == 0xA0) t |= C1_SPACE;
    if (c == ' ' || c == 9 || c == 0xA0) t |= C1_BLANK;
    if (c < 32 || c == 127 || (c >= 0x80 && c < 0xA0)) t |= C1_CNTRL;
    if (!(t & (C1_ALPHA | C1_DIGIT | C1_SPACE | C1_CNTRL)) && c != 0) t |= C1_PUNCT;
    return t;
}
static bool KnownCodePage(UINT cp) { return cp == CP_ACP || cp == CP_OEMCP || cp == 1252 || cp == CP_THREAD_ACP; }

static UINT WINAPI Api_GetACP() { return 1252; }
static UINT WINAPI Api_GetOEMCP() { return 437; }
static BOOL WINAPI Api_GetCPInfo(UINT cp, LPCPINFO info) {
    if (!info) return FALSE;
    if (!KnownCodePage(cp) && cp != 437) LogOnce("api-cp", "platform: code page %u asked for (1252 used)", cp);
    memset(info, 0, sizeof *info);
    info->MaxCharSize = 1; info->DefaultChar[0] = '?';
    return TRUE;
}
static int WINAPI Api_MultiByteToWideChar(UINT cp, DWORD, LPCSTR src, int n, LPWSTR dst, int room) {
    if (!src || n == 0 || room < 0) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    if (!KnownCodePage(cp)) LogOnce("api-cp2", "platform: text in code page %u (read as 1252)", cp);
    if (n < 0) n = (int)strlen(src) + 1;
    if (room == 0) return n;
    if (room < n) { plat::LastErrorSet(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < n; i++) dst[i] = ToWide((uint8_t)src[i]);
    return n;
}
static int WINAPI Api_WideCharToMultiByte(UINT cp, DWORD, LPCWSTR src, int n, LPSTR dst, int room, LPCSTR def, LPBOOL usedDef) {
    if (!src || n == 0 || room < 0) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    if (!KnownCodePage(cp)) LogOnce("api-cp3", "platform: text for code page %u (written as 1252)", cp);
    if (n < 0) n = (int)WLen(src) + 1;
    if (usedDef) *usedDef = FALSE;
    if (room == 0) return n;
    if (room < n) { plat::LastErrorSet(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < n; i++) {
        int c = ToNarrow(src[i]);
        if (c < 0) { c = def ? (uint8_t)*def : '?'; if (usedDef) *usedDef = TRUE; }
        dst[i] = (char)c;
    }
    return n;
}
// LCMapString: upper or lower case (the only mappings the C runtime asks for)
static int WINAPI Api_LCMapStringW(LCID, DWORD flags, LPCWSTR src, int n, LPWSTR dst, int room) {
    if (!src || n == 0 || room < 0) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    if (flags & ~(LCMAP_UPPERCASE | LCMAP_LOWERCASE)) {
        LogOnce("api-lcmap", "platform: LCMapString flags %lx not supported", flags);
        plat::LastErrorSet(ERROR_INVALID_FLAGS); return 0;
    }
    if (n < 0) n = (int)WLen(src) + 1;
    if (room == 0) return n;
    if (room < n) { plat::LastErrorSet(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < n; i++) dst[i] = (flags & LCMAP_UPPERCASE) ? WUpper(src[i]) : (flags & LCMAP_LOWERCASE) ? WLower(src[i]) : src[i];
    return n;
}
static int WINAPI Api_LCMapStringA(LCID lc, DWORD flags, LPCSTR src, int n, LPSTR dst, int room) {
    if (!src || n == 0 || room < 0) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    if (n < 0) n = (int)strlen(src) + 1;
    std::vector<WCHAR> w(n), o(n);
    for (int i = 0; i < n; i++) w[i] = ToWide((uint8_t)src[i]);
    int r = Api_LCMapStringW(lc, flags, w.data(), n, o.data(), n);
    if (!r) return 0;
    if (room == 0) return n;
    if (room < n) { plat::LastErrorSet(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < n; i++) { int c = ToNarrow(o[i]); dst[i] = (char)(c < 0 ? (uint8_t)src[i] : c); }
    return n;
}
static int CompareW(DWORD flags, const WCHAR* a, int na, const WCHAR* b, int nb) {
    if (na < 0) na = (int)WLen(a);
    if (nb < 0) nb = (int)WLen(b);
    for (int i = 0; i < na && i < nb; i++) {
        WCHAR x = a[i], y = b[i];
        if (flags & NORM_IGNORECASE) { x = WLower(x); y = WLower(y); }
        if (x != y) return x < y ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    }
    return na == nb ? CSTR_EQUAL : na < nb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}
static int WINAPI Api_CompareStringW(LCID, DWORD flags, LPCWSTR a, int na, LPCWSTR b, int nb) {
    if (!a || !b) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    return CompareW(flags, a, na, b, nb);
}
static int WINAPI Api_CompareStringA(LCID, DWORD flags, LPCSTR a, int na, LPCSTR b, int nb) {
    if (!a || !b) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return 0; }
    if (na < 0) na = (int)strlen(a);
    if (nb < 0) nb = (int)strlen(b);
    std::vector<WCHAR> wa(na + 1), wb(nb + 1);
    for (int i = 0; i < na; i++) wa[i] = ToWide((uint8_t)a[i]);
    for (int i = 0; i < nb; i++) wb[i] = ToWide((uint8_t)b[i]);
    return CompareW(flags, wa.data(), na, wb.data(), nb);
}
static BOOL WINAPI Api_GetStringTypeW(DWORD type, LPCWSTR src, int n, LPWORD out) {
    if (!src || !out || type != CT_CTYPE1) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return FALSE; }
    if (n < 0) n = (int)WLen(src) + 1;
    for (int i = 0; i < n; i++) out[i] = CType1(src[i]);
    return TRUE;
}
static BOOL WINAPI Api_GetStringTypeA(LCID, DWORD type, LPCSTR src, int n, LPWORD out) {
    if (!src || !out || type != CT_CTYPE1) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return FALSE; }
    if (n < 0) n = (int)strlen(src) + 1;
    for (int i = 0; i < n; i++) out[i] = CType1(ToWide((uint8_t)src[i]));
    return TRUE;
}

// ------------------------------------------------------------------ start-up and environment
static std::string s_cmdLine;
static LPSTR WINAPI Api_GetCommandLineA() {
    static std::once_flag once;
    std::call_once(once, [] {
        s_cmdLine = plat::CommandLine();
        // Sherman's own -missionpack is not the game's
        for (;;) {
            std::string low = s_cmdLine; for (auto& c : low) c = (char)tolower((unsigned char)c);
            size_t at = low.find("-missionpack");
            if (at == std::string::npos) break;
            size_t e = at + 12;
            if (at > 0 && s_cmdLine[at - 1] == ' ') at--;
            s_cmdLine.erase(at, e - at);
        }
    });
    return (LPSTR)s_cmdLine.c_str();
}
static void WINAPI Api_GetStartupInfoA(LPSTARTUPINFOA si) {
    // started normally: no window placement, no inherited handles
    memset(si, 0, sizeof *si);
    si->cb = sizeof *si;
}
static DWORD WINAPI Api_GetVersion() { return plat::SystemVersion(); }
bool IsGameLibrary(const void* handle);
std::string GameLibraryPath(const void* handle);
static DWORD WINAPI Api_GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD size) {
    if (m && !IsGameLibrary(m)) return plat::ModuleFileName(m, buf, size);      // (another module: the system's)
    std::string p = m ? GameLibraryPath(m) : plat::ProgramPath();    // (the game, or one of its libraries)
    if (!buf || !size) return 0;
    DWORD n = (DWORD)p.size() < size ? (DWORD)p.size() : size - 1;
    memcpy(buf, p.data(), n); buf[n] = 0;
    if ((DWORD)p.size() >= size) { plat::LastErrorSet(ERROR_INSUFFICIENT_BUFFER); return size; }
    return n;
}
// the environment: Sherman's copy (taken from the system once), handed out as copies
static std::mutex s_envMx;
static std::string s_env;
static bool s_envTaken = false;
static void TakeEnvironment() { if (!s_envTaken) { s_env = plat::EnvironmentBlock(); s_envTaken = true; } }
static LPCH WINAPI Api_GetEnvironmentStrings() {
    std::lock_guard<std::mutex> l(s_envMx); TakeEnvironment();
    char* c = (char*)malloc(s_env.size());
    if (c) memcpy(c, s_env.data(), s_env.size());
    return c;
}
static LPWCH WINAPI Api_GetEnvironmentStringsW() {
    std::lock_guard<std::mutex> l(s_envMx); TakeEnvironment();
    WCHAR* w = (WCHAR*)malloc(s_env.size() * sizeof(WCHAR));
    if (w) for (size_t i = 0; i < s_env.size(); i++) w[i] = ToWide((uint8_t)s_env[i]);
    return w;
}
static BOOL WINAPI Api_FreeEnvironmentStringsA(LPCH p) { free(p); return TRUE; }
static BOOL WINAPI Api_FreeEnvironmentStringsW(LPWCH p) { free(p); return TRUE; }
static BOOL WINAPI Api_SetEnvironmentVariableA(LPCSTR name, LPCSTR value) {
    if (!name || !*name || strchr(name, '=')) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return FALSE; }
    std::lock_guard<std::mutex> l(s_envMx); TakeEnvironment();
    // rebuild the block without the name, then with the new value
    std::string out, key = std::string(name) + "=";
    for (size_t p = 0; p < s_env.size() && s_env[p];) {
        size_t e = s_env.find('\0', p);
        std::string entry = s_env.substr(p, e - p);
        if (_strnicmp(entry.c_str(), key.c_str(), key.size()) != 0) { out += entry; out.push_back('\0'); }
        p = e + 1;
    }
    if (value) { out += key + value; out.push_back('\0'); }
    out.push_back('\0');
    s_env = out;
    std::string v = value ? value : "";
    plat::SetEnvironment(name, value ? &v : nullptr);      // (for programs the game starts)
    return TRUE;
}

// ------------------------------------------------------------------ date and time
static void ToSystemTime(uint64_t ft, SYSTEMTIME* st) {
    uint64_t ms = ft / 10000;
    uint64_t days = ms / 86400000ull; uint32_t msOfDay = (uint32_t)(ms % 86400000ull);
    st->wMilliseconds = (WORD)(msOfDay % 1000);
    st->wSecond = (WORD)(msOfDay / 1000 % 60);
    st->wMinute = (WORD)(msOfDay / 60000 % 60);
    st->wHour = (WORD)(msOfDay / 3600000);
    st->wDayOfWeek = (WORD)((days + 1) % 7);              // 1 January 1601 was a Monday
    // civil date from days since 1601-01-01 (Howard Hinnant's algorithm, counting from 0000-03-01;
    // 1601-01-01 is day 584694 of that count)
    int64_t z = (int64_t)days + 584694;
    int64_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    st->wYear = (WORD)(y + (m <= 2 ? 1 : 0)); st->wMonth = (WORD)m; st->wDay = (WORD)d;
}
static void WINAPI Api_GetSystemTime(LPSYSTEMTIME st) { ToSystemTime(plat::SystemTime(), st); }
static void WINAPI Api_GetLocalTime(LPSYSTEMTIME st) {
    ToSystemTime(plat::SystemTime() + (int64_t)plat::LocalOffsetMinutes() * 600000000ll, st);
}
static BOOL WINAPI Api_FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st) {
    if (!ft || !st) return FALSE;
    uint64_t t = (uint64_t)ft->dwHighDateTime << 32 | ft->dwLowDateTime;
    if (t >= 0x8000000000000000ull) { plat::LastErrorSet(ERROR_INVALID_PARAMETER); return FALSE; }
    ToSystemTime(t, st);
    return TRUE;
}
static BOOL WINAPI Api_FileTimeToLocalFileTime(const FILETIME* u, LPFILETIME l) {
    if (!u || !l) return FALSE;
    uint64_t t = (uint64_t)u->dwHighDateTime << 32 | u->dwLowDateTime;
    t += (int64_t)plat::LocalOffsetMinutes() * 600000000ll;   // (Windows too uses today's offset)
    l->dwLowDateTime = (DWORD)t; l->dwHighDateTime = (DWORD)(t >> 32);
    return TRUE;
}
static int WINAPI Api_MulDiv(int a, int b, int c) {
    if (c == 0) return -1;
    int64_t p = (int64_t)a * b;
    bool neg = (p < 0) != (c < 0);
    uint64_t ap = (uint64_t)(p < 0 ? -p : p), ac = (uint64_t)(c < 0 ? -(int64_t)c : c);
    uint64_t q = (ap + ac / 2) / ac;                       // rounded half away from zero
    if (q > 0x7FFFFFFFull + (neg ? 1 : 0)) return -1;
    return neg ? -(int)(int64_t)q : (int)q;
}

// Win32 has no limit on open files, and SetHandleCount only reports the number asked for
static UINT WINAPI Api_SetHandleCount(UINT n) { return n; }
// The game has no console: no standard input, output or error (its C runtime then uses none)
static HANDLE WINAPI Api_GetStdHandle(DWORD) { return INVALID_HANDLE_VALUE; }
// ... and setting them changes nothing
static BOOL WINAPI Api_SetStdHandle(DWORD, HANDLE) { return TRUE; }
// the game's own process: its C runtime ends with TerminateProcess(GetCurrentProcess(), code)
static HANDLE WINAPI Api_GetCurrentProcess() { return (HANDLE)(intptr_t)-1; }
static BOOL WINAPI Api_TerminateProcess(HANDLE h, UINT code) {
    if (h == (HANDLE)(intptr_t)-1) { void WaveTempCleanup(); WaveTempCleanup(); Log("game: ends (exit code %u)", code); plat::ExitNow(code); }
    plat::LastErrorSet(ERROR_ACCESS_DENIED); return FALSE;    // (the game ends no other process)
}
// the C runtime's pointer checks (IsBadReadPtr and kin: TRUE when the memory is NOT accessible)
static BOOL WINAPI Api_IsBadReadPtr(const void* p, UINT_PTR n) { return !plat::MemAccessible(p, n, plat::MemRead); }
static BOOL WINAPI Api_IsBadWritePtr(void* p, UINT_PTR n) { return !plat::MemAccessible(p, n, plat::MemWrite); }
static BOOL WINAPI Api_IsBadCodePtr(FARPROC p) { return !plat::MemAccessible((const void*)p, 1, plat::MemExecute); }
// the window's size (windowed mode in the original): the screen, the caption and frame sizes
static int WINAPI Api_GetSystemMetrics(int i) { return plat::SystemMetric(i); }
static BOOL WINAPI Api_AdjustWindowRectEx(LPRECT r, DWORD style, BOOL menu, DWORD ex) {
    if (!r) return FALSE;
    int32_t v[4] = { r->left, r->top, r->right, r->bottom };
    if (!plat::WindowRectForClient(v, style, ex, menu != 0)) return FALSE;
    r->left = v[0]; r->top = v[1]; r->right = v[2]; r->bottom = v[3];
    return TRUE;
}
static BOOL WINAPI Api_AdjustWindowRect(LPRECT r, DWORD style, BOOL menu) { return Api_AdjustWindowRectEx(r, style, menu, 0); }
static BOOL WINAPI Api_SetRect(LPRECT r, int l, int t, int rt, int b) {
    if (!r) return FALSE;
    r->left = l; r->top = t; r->right = rt; r->bottom = b;
    return TRUE;
}

void RegisterRuntimeApi() {
    const char* k = "KERNEL32.dll";
    AddOverride(k, "SetHandleCount", (void*)Api_SetHandleCount);
    AddOverride(k, "GetStdHandle", (void*)Api_GetStdHandle);
    AddOverride("USER32.dll", "SetRect", (void*)Api_SetRect);
    AddOverride(k, "SetStdHandle", (void*)Api_SetStdHandle);
    AddOverride(k, "GetCurrentProcess", (void*)Api_GetCurrentProcess);
    AddOverride(k, "TerminateProcess", (void*)Api_TerminateProcess);
    AddOverride(k, "IsBadReadPtr", (void*)Api_IsBadReadPtr);
    AddOverride(k, "IsBadWritePtr", (void*)Api_IsBadWritePtr);
    AddOverride(k, "IsBadCodePtr", (void*)Api_IsBadCodePtr);
    AddOverride("USER32.dll", "GetSystemMetrics", (void*)Api_GetSystemMetrics);
    AddOverride("USER32.dll", "AdjustWindowRect", (void*)Api_AdjustWindowRect);
    AddOverride("USER32.dll", "AdjustWindowRectEx", (void*)Api_AdjustWindowRectEx);
    AddOverride(k, "CreateThread", (void*)Api_CreateThread);
    AddOverride(k, "CreateEventA", (void*)Api_CreateEventA);
    AddOverride(k, "SetEvent", (void*)Api_SetEvent);
    AddOverride(k, "WaitForMultipleObjects", (void*)Api_WaitForMultipleObjects);
    AddOverride(k, "InitializeCriticalSection", (void*)Api_InitializeCriticalSection);
    AddOverride(k, "DeleteCriticalSection", (void*)Api_DeleteCriticalSection);
    AddOverride(k, "EnterCriticalSection", (void*)Api_EnterCriticalSection);
    AddOverride(k, "LeaveCriticalSection", (void*)Api_LeaveCriticalSection);
    AddOverride(k, "HeapCreate", (void*)Api_HeapCreate);
    AddOverride(k, "HeapDestroy", (void*)Api_HeapDestroy);
    AddOverride(k, "HeapAlloc", (void*)Api_HeapAlloc);
    AddOverride(k, "HeapFree", (void*)Api_HeapFree);
    AddOverride(k, "HeapSize", (void*)Api_HeapSize);
    AddOverride(k, "HeapReAlloc", (void*)Api_HeapReAlloc);
    AddOverride(k, "VirtualAlloc", (void*)Api_VirtualAlloc);
    AddOverride(k, "VirtualFree", (void*)Api_VirtualFree);
    AddOverride(k, "GetACP", (void*)Api_GetACP);
    AddOverride(k, "GetOEMCP", (void*)Api_GetOEMCP);
    AddOverride(k, "GetCPInfo", (void*)Api_GetCPInfo);
    AddOverride(k, "MultiByteToWideChar", (void*)Api_MultiByteToWideChar);
    AddOverride(k, "WideCharToMultiByte", (void*)Api_WideCharToMultiByte);
    AddOverride(k, "LCMapStringA", (void*)Api_LCMapStringA);
    AddOverride(k, "LCMapStringW", (void*)Api_LCMapStringW);
    AddOverride(k, "CompareStringA", (void*)Api_CompareStringA);
    AddOverride(k, "CompareStringW", (void*)Api_CompareStringW);
    AddOverride(k, "GetStringTypeA", (void*)Api_GetStringTypeA);
    AddOverride(k, "GetStringTypeW", (void*)Api_GetStringTypeW);
    AddOverride(k, "GetCommandLineA", (void*)Api_GetCommandLineA);
    AddOverride(k, "GetStartupInfoA", (void*)Api_GetStartupInfoA);
    AddOverride(k, "GetVersion", (void*)Api_GetVersion);
    AddOverride(k, "GetModuleFileNameA", (void*)Api_GetModuleFileNameA);
    AddOverride(k, "GetEnvironmentStrings", (void*)Api_GetEnvironmentStrings);
    AddOverride(k, "GetEnvironmentStringsW", (void*)Api_GetEnvironmentStringsW);
    AddOverride(k, "FreeEnvironmentStringsA", (void*)Api_FreeEnvironmentStringsA);
    AddOverride(k, "FreeEnvironmentStringsW", (void*)Api_FreeEnvironmentStringsW);
    AddOverride(k, "SetEnvironmentVariableA", (void*)Api_SetEnvironmentVariableA);
    AddOverride(k, "GetSystemTime", (void*)Api_GetSystemTime);
    AddOverride(k, "GetLocalTime", (void*)Api_GetLocalTime);
    AddOverride(k, "FileTimeToSystemTime", (void*)Api_FileTimeToSystemTime);
    AddOverride(k, "FileTimeToLocalFileTime", (void*)Api_FileTimeToLocalFileTime);
    AddOverride(k, "MulDiv", (void*)Api_MulDiv);
}
