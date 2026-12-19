// Sherman - platform layer, Windows backend (see platform.h).
#include "common.h"
#include "platform.h"
#include "platform_sdl.h"
#include "platform_text.h"
#include <mmsystem.h>
#include <winsock.h>
#include <atomic>
#include <map>
#include <mutex>

namespace plat {

// ------------------------------------------------------------------ time
static LARGE_INTEGER s_freq, s_start;
static uint32_t s_millisBase;
static std::once_flag s_timeOnce;
static void InitTime() {
    std::call_once(s_timeOnce, [] {
        QueryPerformanceFrequency(&s_freq); QueryPerformanceCounter(&s_start);
        s_millisBase = timeGetTime();      // the millisecond clock carries on from the system's
    });
}
uint64_t Micros() {
    InitTime();
    LARGE_INTEGER n; QueryPerformanceCounter(&n);
    uint64_t d = (uint64_t)(n.QuadPart - s_start.QuadPart);
    return d / (uint64_t)s_freq.QuadPart * 1000000ull + d % (uint64_t)s_freq.QuadPart * 1000000ull / (uint64_t)s_freq.QuadPart;
}
uint32_t Millis() { return s_millisBase + (uint32_t)(Micros() / 1000); }
uint32_t TickCount() { return GetTickCount(); }
void SetTimerResolution(uint32_t ms, bool on) { if (on) timeBeginPeriod(ms); else timeEndPeriod(ms); }

// timers: one thread each, waiting on a high-resolution waitable timer where Windows has one
struct Timer { uint32_t id; uint32_t delay; bool periodic; TimerCallback cb; uintptr_t user; HANDLE stop, thread; std::atomic<bool> ownStop{ false }; };
static std::mutex s_timersMx;
static std::map<uint32_t, Timer*> s_timers;
static std::atomic<uint32_t> s_nextTimer{ 1 };
static DWORD WINAPI TimerThread(LPVOID p) {
    Timer* t = (Timer*)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE wt = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!wt) wt = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    uint64_t next = Micros() + (uint64_t)t->delay * 1000;
    for (;;) {
        int64_t wait = (int64_t)next - (int64_t)Micros();
        if (wait > 0) {
            LARGE_INTEGER due; due.QuadPart = -(wait * 10);          // relative, 100 ns units
            SetWaitableTimer(wt, &due, 0, nullptr, nullptr, FALSE);
            HANDLE hs[2] = { t->stop, wt };
            if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0) break;
        } else if (WaitForSingleObject(t->stop, 0) == WAIT_OBJECT_0) break;
        t->cb(t->id, t->user);
        if (!t->periodic) break;
        next += (uint64_t)t->delay * 1000;
        if ((int64_t)(Micros() - next) > 250000) next = Micros();       // far behind: do not race to catch up
    }
    CloseHandle(wt);
    if (t->ownStop) { CloseHandle(t->thread); CloseHandle(t->stop); delete t; }   // stopped from its own callback
    return 0;
}
uint32_t TimerStart(uint32_t delayMs, bool periodic, TimerCallback cb, uintptr_t user) {
    if (!cb || (periodic && !delayMs)) return 0;
    Timer* t = new Timer();
    t->id = s_nextTimer++; t->delay = delayMs; t->periodic = periodic; t->cb = cb; t->user = user;
    t->stop = CreateEventA(nullptr, TRUE, FALSE, nullptr); t->thread = nullptr;
    { std::lock_guard<std::mutex> l(s_timersMx); s_timers[t->id] = t; }
    t->thread = CreateThread(nullptr, 0, TimerThread, t, 0, nullptr);
    if (!t->thread) { std::lock_guard<std::mutex> l(s_timersMx); s_timers.erase(t->id); CloseHandle(t->stop); delete t; return 0; }
    return t->id;
}
bool TimerStop(uint32_t id) {
    Timer* t = nullptr;
    { std::lock_guard<std::mutex> l(s_timersMx); auto it = s_timers.find(id); if (it == s_timers.end()) return false; t = it->second; s_timers.erase(it); }
    if (GetCurrentThreadId() == GetThreadId(t->thread)) { t->ownStop = true; SetEvent(t->stop); return true; }   // (its thread cleans up)
    SetEvent(t->stop);
    WaitForSingleObject(t->thread, 2000);
    CloseHandle(t->thread); CloseHandle(t->stop);
    delete t;
    return true;
}

// ------------------------------------------------------------------ files
struct File { HANDLE h; };
struct Find { HANDLE h; };

File* FileOpen(const std::string& path, int access, int share, OpenMode mode, uint32_t attrs, uint32_t& err) {
    static const DWORD disp[] = { OPEN_EXISTING, CREATE_ALWAYS, CREATE_NEW, OPEN_ALWAYS, TRUNCATE_EXISTING };
    DWORD acc = ((access & 1) ? GENERIC_READ : 0) | ((access & 2) ? GENERIC_WRITE : 0);
    HANDLE h = CreateFileA(path.c_str(), acc, (DWORD)share, nullptr, disp[mode], attrs ? attrs : FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); return nullptr; }
    err = GetLastError();                  // (ERROR_ALREADY_EXISTS for OpenAlways / CreateAlways)
    return new File{ h };
}
bool FileRead(File* f, void* buf, uint32_t n, uint32_t& got) { DWORD g = 0; BOOL ok = ReadFile(f->h, buf, n, &g, nullptr); got = g; return ok != 0; }
bool FileWrite(File* f, const void* buf, uint32_t n, uint32_t& put) { DWORD p = 0; BOOL ok = WriteFile(f->h, buf, n, &p, nullptr); put = p; return ok != 0; }
bool FileSeek(File* f, int64_t off, int whence, uint64_t& pos) {
    LARGE_INTEGER d; d.QuadPart = off; LARGE_INTEGER np;
    if (!SetFilePointerEx(f->h, d, &np, whence == 0 ? FILE_BEGIN : whence == 1 ? FILE_CURRENT : FILE_END)) return false;
    pos = (uint64_t)np.QuadPart; return true;
}
bool FileSize(File* f, uint64_t& size) { LARGE_INTEGER s; if (!GetFileSizeEx(f->h, &s)) return false; size = (uint64_t)s.QuadPart; return true; }
bool FileFlush(File* f) { return FlushFileBuffers(f->h) != 0; }
bool FileTruncate(File* f) { return SetEndOfFile(f->h) != 0; }
void FileClose(File* f) { if (f) { CloseHandle(f->h); delete f; } }

static void Fill(const WIN32_FIND_DATAA& d, FindEntry& e) {
    e.name = d.cFileName; e.dir = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0; e.attrs = d.dwFileAttributes;
    e.size = ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    auto ft = [](const FILETIME& t) { return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime; };
    e.created = ft(d.ftCreationTime); e.accessed = ft(d.ftLastAccessTime); e.written = ft(d.ftLastWriteTime);
}
Find* FindFirst(const std::string& pattern, FindEntry& e, uint32_t& err) {
    WIN32_FIND_DATAA d;
    HANDLE h = FindFirstFileA(pattern.c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); return nullptr; }
    Fill(d, e); return new Find{ h };
}
bool FindNext(Find* f, FindEntry& e, uint32_t& err) {
    WIN32_FIND_DATAA d;
    if (!FindNextFileA(f->h, &d)) { err = GetLastError(); return false; }
    Fill(d, e); return true;
}
void FindClose(Find* f) { if (f) { ::FindClose(f->h); delete f; } }

uint32_t Attributes(const std::string& path, uint32_t& err) { DWORD a = GetFileAttributesA(path.c_str()); if (a == INVALID_FILE_ATTRIBUTES) err = GetLastError(); return a; }
bool Exists(const std::string& path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool MakeDir(const std::string& path, uint32_t& err) { if (CreateDirectoryA(path.c_str(), nullptr)) return true; err = GetLastError(); return false; }
bool RemoveDir(const std::string& path, uint32_t& err) { if (RemoveDirectoryA(path.c_str())) return true; err = GetLastError(); return false; }
bool Rename(const std::string& from, const std::string& to, uint32_t& err) { if (MoveFileA(from.c_str(), to.c_str())) return true; err = GetLastError(); return false; }
bool Remove(const std::string& path, uint32_t& err) { if (DeleteFileA(path.c_str())) return true; err = GetLastError(); return false; }
bool Copy(const std::string& from, const std::string& to, bool failIfExists, uint32_t& err) { if (CopyFileA(from.c_str(), to.c_str(), failIfExists)) return true; err = GetLastError(); return false; }
std::string FullPath(const std::string& path) { char b[MAX_PATH * 2]; DWORD n = GetFullPathNameA(path.c_str(), sizeof b, b, nullptr); return n && n < sizeof b ? std::string(b, n) : path; }
std::string CurrentDir() { char b[MAX_PATH * 2]; DWORD n = GetCurrentDirectoryA(sizeof b, b); return n && n < sizeof b ? std::string(b, n) : std::string(); }

// ------------------------------------------------------------------ date and time
uint64_t SystemTime() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}
int32_t LocalOffsetMinutes() {
    uint64_t now = SystemTime();
    FILETIME u, l; u.dwLowDateTime = (DWORD)now; u.dwHighDateTime = (DWORD)(now >> 32);
    if (!FileTimeToLocalFileTime(&u, &l)) return 0;
    int64_t d = (int64_t)((uint64_t)l.dwHighDateTime << 32 | l.dwLowDateTime) - (int64_t)now;
    return (int32_t)(d / 600000000);
}

// ------------------------------------------------------------------ threads, locks and events
struct Mutex { CRITICAL_SECTION cs; };
Mutex* MutexCreate(uint32_t spin) {
    Mutex* m = new Mutex;
    if (spin) InitializeCriticalSectionAndSpinCount(&m->cs, spin); else InitializeCriticalSection(&m->cs);
    return m;
}
void MutexLock(Mutex* m) { EnterCriticalSection(&m->cs); }
void MutexUnlock(Mutex* m) { LeaveCriticalSection(&m->cs); }
void MutexDestroy(Mutex* m) { if (m) { DeleteCriticalSection(&m->cs); delete m; } }

struct Event { HANDLE h; };
Event* EventCreate(bool manualReset, bool initiallySet) {
    HANDLE h = CreateEventA(nullptr, manualReset, initiallySet, nullptr);
    if (!h) return nullptr;
    return new Event{ h };
}
void EventSet(Event* e) { SetEvent(e->h); }
void EventReset(Event* e) { ResetEvent(e->h); }
void EventDestroy(Event* e) { if (e) { CloseHandle(e->h); delete e; } }
int WaitEvents(Event* const* events, int n, bool all, uint32_t timeoutMs) {
    if (n <= 0 || n > MAXIMUM_WAIT_OBJECTS) return -2;
    HANDLE hs[MAXIMUM_WAIT_OBJECTS];
    for (int i = 0; i < n; i++) hs[i] = events[i]->h;
    DWORD r = WaitForMultipleObjects((DWORD)n, hs, all, timeoutMs == kWaitForever ? INFINITE : timeoutMs);
    if (r < WAIT_OBJECT_0 + (DWORD)n) return (int)(r - WAIT_OBJECT_0);
    if (r == WAIT_TIMEOUT) return -1;
    return -2;
}

struct Thread { HANDLE h; ThreadProc fn; void* arg; };
static DWORD WINAPI ThreadMain(LPVOID p) {
    Thread* t = (Thread*)p;
    ThreadProc fn = t->fn; void* arg = t->arg;
    return fn(arg);
}
Thread* ThreadStart(ThreadProc fn, void* arg, uint32_t& id) {
    Thread* t = new Thread{ nullptr, fn, arg };
    DWORD tid = 0;
    t->h = CreateThread(nullptr, 0, ThreadMain, t, 0, &tid);
    if (!t->h) { delete t; return nullptr; }
    id = tid;
    return t;
}
// (the Thread record stays: ThreadMain may still be reading it; one small record per thread)
void ThreadClose(Thread* t) { if (t && t->h) { CloseHandle(t->h); t->h = nullptr; } }
bool ThreadWait(Thread* t, uint32_t ms) { return !t || !t->h || WaitForSingleObject(t->h, ms) == WAIT_OBJECT_0; }
void SleepMs(uint32_t ms) { Sleep(ms); }
void ThreadBackground() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
void* ThreadNativeHandle(Thread* t) { return t ? t->h : nullptr; }

// ------------------------------------------------------------------ memory
struct Heap { HANDLE h; };
Heap* HeapNew() { HANDLE h = HeapCreate(0, 0, 0); return h ? new Heap{ h } : nullptr; }
void* HeapAllocate(Heap* h, size_t n, bool zero) { return HeapAlloc(h->h, zero ? HEAP_ZERO_MEMORY : 0, n); }
void* HeapResize(Heap* h, void* p, size_t n, bool zero, bool inPlaceOnly) {
    return HeapReAlloc(h->h, (zero ? HEAP_ZERO_MEMORY : 0) | (inPlaceOnly ? HEAP_REALLOC_IN_PLACE_ONLY : 0), p, n);
}
bool HeapRelease(Heap* h, void* p) { return HeapFree(h->h, 0, p) != 0; }
size_t HeapBlockSize(Heap* h, const void* p) { return HeapSize(h->h, 0, p); }
bool HeapDelete(Heap* h) { bool ok = HeapDestroy(h->h) != 0; delete h; return ok; }
void* MemReserve(void* at, size_t n) { return VirtualAlloc(at, n, MEM_RESERVE, PAGE_READWRITE); }
void* MemCommit(void* at, size_t n) { return VirtualAlloc(at, n, MEM_COMMIT, PAGE_READWRITE); }
void* MemReserveCommit(void* at, size_t n) { return VirtualAlloc(at, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
bool MemDecommit(void* at, size_t n) { return VirtualFree(at, n, MEM_DECOMMIT) != 0; }
bool MemRelease(void* base) { return VirtualFree(base, 0, MEM_RELEASE) != 0; }

// ------------------------------------------------------------------ system
std::string CommandLine() { const char* c = GetCommandLineA(); return c ? c : ""; }
std::string ProgramPath() { char b[MAX_PATH * 2]; DWORD n = GetModuleFileNameA(nullptr, b, sizeof b); return n && n < sizeof b ? std::string(b, n) : std::string(); }
std::string EnvironmentBlock() {
    std::string out;
    char* e = GetEnvironmentStringsA();
    if (!e) return std::string(1, '\0');
    const char* p = e;
    while (*p) { size_t n = strlen(p); out.append(p, n + 1); p += n + 1; }
    FreeEnvironmentStringsA(e);
    out.push_back('\0');
    return out;
}
bool SetEnvironment(const std::string& name, const std::string* value) {
    return SetEnvironmentVariableA(name.c_str(), value ? value->c_str() : nullptr) != 0;
}
void OneCpuOnly() {
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) return;
    SetProcessAffinityMask(GetCurrentProcess(), proc & (~proc + 1));      // (the first core it may use)
}
uint32_t SystemVersion() { return GetVersion(); }
void ExitNow(uint32_t code) { TerminateProcess(GetCurrentProcess(), code); for (;;) Sleep(INFINITE); }
bool MemAccessible(const void* p, size_t n, MemAccess how) {
    if (n == 0) return true;
    if (!p) return false;
    uintptr_t a = (uintptr_t)p, end = a + n;
    if (end < a) return false;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((LPCVOID)a, &mi, sizeof mi) || mi.State != MEM_COMMIT) return false;
        DWORD pr = mi.Protect & 0xff;
        if (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        bool ok = how == MemRead ? pr != PAGE_NOACCESS && pr != PAGE_EXECUTE
                : how == MemWrite ? (pr == PAGE_READWRITE || pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY)
                : (pr == PAGE_EXECUTE || pr == PAGE_EXECUTE_READ || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY);
        if (!ok) return false;
        a = (uintptr_t)mi.BaseAddress + mi.RegionSize;
    }
    return true;
}
int SystemMetric(int index) { return GetSystemMetrics(index); }
uint16_t RegisterWindowClass(const void* wc) { if (sdlw::g_on) return sdlw::RegisterWindowClass(wc); return RegisterClassExA((const WNDCLASSEXA*)wc); }
bool WindowShow(void* w, int how) { if (sdlw::g_on) return sdlw::WindowShow(w, how); return ShowWindow((HWND)w, how) != 0; }
bool WindowUpdate(void* w) { if (sdlw::g_on) return sdlw::WindowUpdate(w); return UpdateWindow((HWND)w) != 0; }
void* WindowFocus(void* w) { if (sdlw::g_on) return sdlw::WindowFocus(w); return SetFocus((HWND)w); }
bool WindowDestroy(void* w) { if (sdlw::g_on) return sdlw::WindowDestroy(w); return DestroyWindow((HWND)w) != 0; }
long WindowLong(void* w, int index) { if (sdlw::g_on) return sdlw::WindowLong(w, index); return GetWindowLongA((HWND)w, index); }
uint32_t SetWindowClassLong(void* w, int index, long v) { if (sdlw::g_on) return sdlw::SetWindowClassLong(w, index, v); return SetClassLongA((HWND)w, index, v); }
void* SetPointerShape(void* c) { if (sdlw::g_on) return sdlw::SetPointerShape(c); return SetCursor((HCURSOR)c); }
void* PaintBegin(void* w, void* ps) { if (sdlw::g_on) return sdlw::PaintBegin(w, ps); return BeginPaint((HWND)w, (PAINTSTRUCT*)ps); }
bool PaintEnd(void* w, const void* ps) { if (sdlw::g_on) return sdlw::PaintEnd(w, ps); return EndPaint((HWND)w, (const PAINTSTRUCT*)ps) != 0; }
bool TranslateMessageKeys(const void* m) { if (sdlw::g_on) return sdlw::TranslateMessageKeys(m); return TranslateMessage((const MSG*)m) != 0; }
intptr_t DispatchWindowMessage(const void* m) { if (sdlw::g_on) return sdlw::DispatchWindowMessage(m); return DispatchMessageA((const MSG*)m); }
intptr_t DefaultWindowProc(void* w, uint32_t msg, uintptr_t wp, intptr_t lp) { if (sdlw::g_on) return sdlw::DefaultWindowProc(w, msg, wp, lp); return DefWindowProcA((HWND)w, msg, wp, lp); }
void PostQuit(int code) { if (sdlw::g_on) { sdlw::PostQuit(code); return; } PostQuitMessage(code); }
bool WindowPost(void* wnd, uint32_t msg, uintptr_t wp, intptr_t lp) { if (sdlw::g_on) return sdlw::WindowPost(wnd, msg, wp, lp); return PostMessageA((HWND)wnd, msg, wp, lp) != 0; }
int MessageBoxText(void* owner, const char* text, const char* caption, uint32_t flags) { if (sdlw::g_on) return sdlw::MessageBoxText(owner, text, caption, flags); return MessageBoxA((HWND)owner, text, caption, flags); }
static void* WinDcFor(void* w) { return GetDC((HWND)w); }
static int WinDcRelease(void* w, void* dc) { return ReleaseDC((HWND)w, (HDC)dc); }
static void* WinDcLike(void* dc) { return CreateCompatibleDC((HDC)dc); }
static bool WinDcDelete(void* dc) { return DeleteDC((HDC)dc) != 0; }
static void* WinBmpLike(void* dc, int w, int h) { return CreateCompatibleBitmap((HDC)dc, w, h); }
static void* WinBmpBits(void* dc, const void* info, uint32_t usage, void** bits, void* section, uint32_t offset) {
    return CreateDIBSection((HDC)dc, (const BITMAPINFO*)info, usage, bits, (HANDLE)section, offset);
}
static int WinGetBits(void* dc, void* bmp, uint32_t start, uint32_t lines, void* bits, void* info, uint32_t usage) {
    return GetDIBits((HDC)dc, (HBITMAP)bmp, start, lines, bits, (BITMAPINFO*)info, usage);
}
static void* WinFont(const void* lf) { return CreateFontIndirectA((const LOGFONTA*)lf); }
static void* WinSelect(void* dc, void* obj) { return SelectObject((HDC)dc, (HGDIOBJ)obj); }
static bool WinDelete(void* obj) { return DeleteObject((HGDIOBJ)obj) != 0; }
static uint32_t WinBack(void* dc, uint32_t c) { return SetBkColor((HDC)dc, c); }
static uint32_t WinFore(void* dc, uint32_t c) { return SetTextColor((HDC)dc, c); }
static int WinDraw(void* dc, const char* text, int count, void* rect, uint32_t format) { return DrawTextA((HDC)dc, text, count, (RECT*)rect, format); }
static void WinFlush() { GdiFlush(); }
void TextCompareWithWindows() {
    textdraw::Ops w = { WinDcFor, WinDcRelease, WinDcLike, WinDcDelete, WinBmpLike, WinBmpBits, WinGetBits, WinFont, WinSelect, WinDelete, WinBack, WinFore, WinDraw, WinFlush };
    textdraw::Compare(w);
}
void* DrawContextFor(void* w) { if (textdraw::g_on) return textdraw::DrawContextFor(w); return WinDcFor(w); }
int DrawContextRelease(void* w, void* dc) { if (textdraw::g_on) return textdraw::DrawContextRelease(w, dc); return WinDcRelease(w, dc); }
void* DrawContextLike(void* dc) { if (textdraw::g_on) return textdraw::DrawContextLike(dc); return WinDcLike(dc); }
bool DrawContextDelete(void* dc) { if (textdraw::g_on) return textdraw::DrawContextDelete(dc); return WinDcDelete(dc); }
void* BitmapLike(void* dc, int w, int h) { if (textdraw::g_on) return textdraw::BitmapLike(dc, w, h); return WinBmpLike(dc, w, h); }
void* BitmapWithBits(void* dc, const void* info, uint32_t usage, void** bits, void* section, uint32_t offset) {
    if (textdraw::g_on) return textdraw::BitmapWithBits(dc, info, usage, bits, section, offset);
    return WinBmpBits(dc, info, usage, bits, section, offset);
}
int BitmapBits(void* dc, void* bmp, uint32_t start, uint32_t lines, void* bits, void* info, uint32_t usage) {
    if (textdraw::g_on) return textdraw::BitmapBits(dc, bmp, start, lines, bits, info, usage);
    return WinGetBits(dc, bmp, start, lines, bits, info, usage);
}
void* FontFrom(const void* lf) { if (textdraw::g_on) return textdraw::FontFrom(lf); return WinFont(lf); }
void* DrawSelect(void* dc, void* obj) { if (textdraw::g_on) return textdraw::DrawSelect(dc, obj); return WinSelect(dc, obj); }
bool DrawDelete(void* obj) { if (textdraw::g_on) return textdraw::DrawDelete(obj); return WinDelete(obj); }
uint32_t DrawBackColour(void* dc, uint32_t c) { if (textdraw::g_on) return textdraw::DrawBackColour(dc, c); return WinBack(dc, c); }
uint32_t DrawTextColour(void* dc, uint32_t c) { if (textdraw::g_on) return textdraw::DrawTextColour(dc, c); return WinFore(dc, c); }
int DrawTextIn(void* dc, const char* text, int count, void* rect, uint32_t format) { if (textdraw::g_on) return textdraw::DrawTextIn(dc, text, count, rect, format); return WinDraw(dc, text, count, rect, format); }
int DrawCaps(void* dc, int index) { if (textdraw::g_on) return textdraw::DrawCaps(dc, index); return GetDeviceCaps((HDC)dc, index); }
uint32_t SystemPalette(void* dc, uint32_t start, uint32_t count, void* entries) {
    if (textdraw::g_on) return textdraw::SystemPalette(dc, start, count, entries);
    return GetSystemPaletteEntries((HDC)dc, start, count, (PALETTEENTRY*)entries);
}
void* LibraryLoad(const char* n) { return (void*)LoadLibraryA(n); }
void* LibrarySymbol(void* l, const char* n) { return (void*)GetProcAddress((HMODULE)l, n); }
bool LibraryFree(void* l) { return FreeLibrary((HMODULE)l) != 0; }
void* ModuleFind(const char* n) { return (void*)GetModuleHandleA(n); }
uint32_t LastError() { return GetLastError(); }
uint32_t ErrorText(uint32_t f, const void* src, uint32_t code, uint32_t lang, char* buf, uint32_t size, void* args) {
    return FormatMessageA(f, src, code, lang, buf, size, (va_list*)args);
}
uint32_t TimeZone(void* info) { return GetTimeZoneInformation((TIME_ZONE_INFORMATION*)info); }
uint32_t WindowsFolder(char* buf, uint32_t size) { return GetWindowsDirectoryA(buf, size); }

bool FileStamp(const std::string& path, uint64_t& size, uint64_t& written) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &a)) return false;
    size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    written = ((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return true;
}
std::string TextToUtf8(const std::string& text) {
    int n = MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, nullptr, 0);
    if (n <= 0) return std::string();
    std::vector<wchar_t> w(n);
    MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, w.data(), n);
    int m = WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, nullptr, 0, nullptr, nullptr);
    if (m <= 0) return std::string();
    std::vector<char> u(m);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, u.data(), m, nullptr, nullptr);
    return std::string(u.data());
}
FILE* StdioOpen(const std::string& path, const char* mode) { return fopen(path.c_str(), mode); }
std::string NativePath(const std::string& path) { return TextToUtf8(path); }
bool HandleSignal(void* h) { return SetEvent((HANDLE)h) != 0; }
uint32_t HandlesWait(uint32_t n, void* const* hs, bool all, uint32_t ms) { return WaitForMultipleObjects(n, (const HANDLE*)hs, all, ms); }
uint32_t ModuleFileName(void* m, char* buf, uint32_t size) { return GetModuleFileNameA((HMODULE)m, buf, size); }

void DrawFlush() { GdiFlush(); }

bool SysRead(void* h, void* buf, uint32_t n, uint32_t* got, void* ov) { return ReadFile((HANDLE)h, buf, n, (DWORD*)got, (OVERLAPPED*)ov) != 0; }
bool SysWrite(void* h, const void* buf, uint32_t n, uint32_t* put, void* ov) { return WriteFile((HANDLE)h, buf, n, (DWORD*)put, (OVERLAPPED*)ov) != 0; }
uint32_t SysSeek(void* h, int32_t lo, int32_t* hi, uint32_t method) { return SetFilePointer((HANDLE)h, lo, (PLONG)hi, method); }
uint32_t SysSize(void* h, uint32_t* hi) { return GetFileSize((HANDLE)h, (DWORD*)hi); }
uint32_t SysFileType(void* h) { return GetFileType((HANDLE)h); }
bool SysFlush(void* h) { return FlushFileBuffers((HANDLE)h) != 0; }
bool SysTruncate(void* h) { return SetEndOfFile((HANDLE)h) != 0; }
bool SysClose(void* h) { return CloseHandle((HANDLE)h) != 0; }
bool SysFindNext(void* h, void* d) { return ::FindNextFileA((HANDLE)h, (WIN32_FIND_DATAA*)d) != 0; }
bool SysFindClose(void* h) { return ::FindClose((HANDLE)h) != 0; }
void CodeFlush(void* at, size_t n) { FlushInstructionCache(GetCurrentProcess(), at, n); }
void ProcessExit(uint32_t code) { ExitProcess(code); }

// ---- Sherman's start-up and its diagnostics
bool ResourceData(const char* name, int type, const void*& data, uint32_t& size) {
    HRSRC r = FindResourceA(nullptr, name, MAKEINTRESOURCEA(type));
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    size = r ? SizeofResource(nullptr, r) : 0;
    data = g ? LockResource(g) : nullptr;
    return data && size;
}
std::string TempFolder() { char t[MAX_PATH]; DWORD n = GetTempPathA(MAX_PATH, t); return n && n < MAX_PATH ? std::string(t) : std::string(".\\"); }
void* LibraryLoadAsData(const std::string& path) { return LoadLibraryExA(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE); }
void DpiAware() { SetProcessDPIAware(); }
bool CurrentDirSet(const std::string& dir) { return SetCurrentDirectoryA(dir.c_str()) != 0; }
static void (*s_crashWatch)(const CrashInfo&) = nullptr;
static LONG CALLBACK CrashWatchHandler(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (s_crashWatch) {
        const CONTEXT* c = ep->ContextRecord;
        CrashInfo i = { code, (uint32_t)c->Eip, (uint32_t)c->Esp, (uint32_t)c->Ebp, (uint32_t)c->Eax, (uint32_t)c->Ebx, (uint32_t)c->Ecx,
                        (uint32_t)c->Edx, (uint32_t)c->Esi, (uint32_t)c->Edi,
                        (uint32_t)(ep->ExceptionRecord->NumberParameters > 0 ? ep->ExceptionRecord->ExceptionInformation[0] : 0),
                        (uint32_t)(ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0) };
        s_crashWatch(i);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
void CrashWatch(void (*fn)(const CrashInfo&)) { s_crashWatch = fn; AddVectoredExceptionHandler(1, CrashWatchHandler); }
void* ThreadSelf() {
    HANDLE h = nullptr;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return h;
}
void* ThreadDuplicate(void* t) {
    HANDLE h = nullptr;
    DuplicateHandle(GetCurrentProcess(), (HANDLE)t, GetCurrentProcess(), &h, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return h;
}
bool ThreadSample(void* t, uint32_t& eip, uint32_t* stack, int maxWords, int& words) {
    // While the thread is stopped nothing here may take a lock (no heap, no loader calls)
    HANDLE th = (HANDLE)t;
    CONTEXT c = {}; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (SuspendThread(th) == (DWORD)-1) return false;
    bool ok = GetThreadContext(th, &c) != 0;
    words = 0;
    if (ok) {
        eip = c.Eip;
        const DWORD* sp = (const DWORD*)c.Esp;
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
            size_t avail = ((const uint8_t*)mbi.BaseAddress + mbi.RegionSize - (const uint8_t*)sp) / 4;
            words = (int)(avail < (size_t)maxWords ? avail : (size_t)maxWords);
            memcpy(stack, sp, words * 4);
        }
    }
    ResumeThread(th);
    return ok;
}
std::string ModuleAt(uint32_t address, uint32_t& base) {
    HMODULE mod = nullptr; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)address, &mod) && mod)
        GetModuleFileNameA(mod, name, sizeof name);
    base = (uint32_t)(uintptr_t)mod;
    return name;
}

// ---- the game's window: pointer, place and size, messages
bool PointerPos(int32_t& x, int32_t& y) { if (sdlw::g_on) return sdlw::PointerPos(x, y); POINT p; if (!GetCursorPos(&p)) return false; x = p.x; y = p.y; return true; }
bool PointerMove(int32_t x, int32_t y) { if (sdlw::g_on) return sdlw::PointerMove(x, y); return SetCursorPos(x, y) != 0; }
bool ClientToScreenPoint(void* w, int32_t& x, int32_t& y) { if (sdlw::g_on) return sdlw::ClientToScreenPoint(w, x, y); POINT p = { x, y }; if (!ClientToScreen((HWND)w, &p)) return false; x = p.x; y = p.y; return true; }
bool ScreenToClientPoint(void* w, int32_t& x, int32_t& y) { if (sdlw::g_on) return sdlw::ScreenToClientPoint(w, x, y); POINT p = { x, y }; if (!ScreenToClient((HWND)w, &p)) return false; x = p.x; y = p.y; return true; }
bool WindowClientRect(void* w, int32_t r[4]) { if (sdlw::g_on) return sdlw::WindowClientRect(w, r); RECT c; if (!GetClientRect((HWND)w, &c)) return false; r[0] = c.left; r[1] = c.top; r[2] = c.right; r[3] = c.bottom; return true; }
bool WindowScreenRect(void* w, int32_t r[4]) { if (sdlw::g_on) return sdlw::WindowScreenRect(w, r); RECT c; if (!GetWindowRect((HWND)w, &c)) return false; r[0] = c.left; r[1] = c.top; r[2] = c.right; r[3] = c.bottom; return true; }
bool WindowPlace(void* w, void* after, int x, int y, int cx, int cy, uint32_t flags) { if (sdlw::g_on) return sdlw::WindowPlace(w, after, x, y, cx, cy, flags); return SetWindowPos((HWND)w, (HWND)after, x, y, cx, cy, flags) != 0; }
void* WindowForeground() { if (sdlw::g_on) return sdlw::WindowForeground(); return GetForegroundWindow(); }
bool WindowExists(void* w) { if (sdlw::g_on) return sdlw::WindowExists(w); return IsWindow((HWND)w) != 0; }
bool WindowOfThisThread(void* w) { if (sdlw::g_on) return sdlw::WindowOfThisThread(w); return GetWindowThreadProcessId((HWND)w, nullptr) == GetCurrentThreadId(); }
bool WindowTitleSet(void* w, const char* t) { if (sdlw::g_on) return sdlw::WindowTitleSet(w, t); return SetWindowTextA((HWND)w, t) != 0; }
bool RunningOnWine() { HMODULE n = GetModuleHandleA("ntdll.dll"); return n && GetProcAddress(n, "wine_get_version") != nullptr; }
void WideToUtf8(const WCHAR* t, char* buf, int size) { if (size > 0) { buf[0] = 0; WideCharToMultiByte(CP_UTF8, 0, t, -1, buf, size, nullptr, nullptr); } }
void WideToText(const WCHAR* t, char* buf, int size) { if (size > 0) { buf[0] = 0; WideCharToMultiByte(CP_ACP, 0, t, -1, buf, size, nullptr, nullptr); } }
bool WindowIsOurs(void* w) { if (sdlw::g_on) return sdlw::WindowIsOurs(w); DWORD pid = 0; GetWindowThreadProcessId((HWND)w, &pid); return pid == GetCurrentProcessId(); }
bool WindowMonitor(void* w, int32_t mon[4], int32_t work[4]) { if (sdlw::g_on) return sdlw::WindowMonitor(w, mon, work);
    MONITORINFO mi = { sizeof mi };
    if (!GetMonitorInfoA(MonitorFromWindow((HWND)w, MONITOR_DEFAULTTOPRIMARY), &mi)) return false;
    mon[0] = mi.rcMonitor.left; mon[1] = mi.rcMonitor.top; mon[2] = mi.rcMonitor.right; mon[3] = mi.rcMonitor.bottom;
    work[0] = mi.rcWork.left; work[1] = mi.rcWork.top; work[2] = mi.rcWork.right; work[3] = mi.rcWork.bottom;
    return true;
}
bool MessagePeek(void* m, void* w, uint32_t a, uint32_t b, uint32_t f) { if (sdlw::g_on) return sdlw::MessagePeek(m, w, a, b, f); return PeekMessageA((MSG*)m, (HWND)w, a, b, f) != 0; }
intptr_t MessageSend(void* w, uint32_t m, uintptr_t wp, intptr_t lp) { if (sdlw::g_on) return sdlw::MessageSend(w, m, wp, lp); return SendMessageA((HWND)w, m, wp, lp); }
void* WindowProcReplace(void* w, void* proc) { if (sdlw::g_on) return sdlw::WindowProcReplace(w, proc); return (void*)(LONG_PTR)SetWindowLongA((HWND)w, GWL_WNDPROC, (LONG)(LONG_PTR)proc); }
intptr_t WindowProcCall(void* proc, void* w, uint32_t m, uintptr_t wp, intptr_t lp) { if (sdlw::g_on) return sdlw::WindowProcCall(proc, w, m, wp, lp); return CallWindowProcA((WNDPROC)proc, (HWND)w, m, wp, lp); }
static uint32_t WinKeyScanCode(uint32_t vk) { return MapVirtualKeyA(vk, 0); }
static uint32_t WinKeyVirtualFromScan(uint32_t scan, bool ext) { return MapVirtualKeyA(scan | (ext ? 0xE000 : 0), 3 /* MAPVK_VSC_TO_VK_EX */); }
static bool WinKeyNameText(uint32_t scan, bool extended, char* buf, int size) {
    return GetKeyNameTextA((LONG)((scan << 16) | (extended ? 1u << 24 : 0)), buf, size) != 0;
}
void KeysCompareWithWindows() { sdlw::KeysCompare(WinKeyVirtualFromScan, WinKeyScanCode, WinKeyNameText); }
// (Windows' own, also on the SDL window: Sherman's key tables are for the Linux build, where
// there is no Windows keyboard layout to ask; KeysCompareWithWindows logs how they differ)
uint32_t KeyScanCode(uint32_t vk) { return WinKeyScanCode(vk); }
uint32_t KeyVirtualFromScan(uint32_t scan, bool ext) { return WinKeyVirtualFromScan(scan, ext); }
bool RawMouseTestFeed(int dx, int dy) { return sdlw::g_on && sdlw::RawMouseTestFeed(dx, dy); }
bool PointerLock(void* w, bool on) { if (sdlw::g_on) return sdlw::PointerLock(w, on); return false; }
bool ScreenKeyboard(void*, bool, int, int, int, int) { return false; }     // (the Steam Deck's keyboard: the Linux version)
bool PadTestFeed(const PadState& t) { if (sdlw::g_on) return sdlw::PadTestFeed(t); return false; }
bool KeyNameText(uint32_t scan, bool extended, char* buf, int size) {
    return WinKeyNameText(scan, extended, buf, size);
}
void DisplayModes(std::vector<std::pair<int, int>>& sizes) { if (sdlw::g_on) { sdlw::DisplayModes(sizes); return; }
    DEVMODEA dm = {}; dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsA(nullptr, i, &dm); i++) sizes.push_back({ (int)dm.dmPelsWidth, (int)dm.dmPelsHeight });
}
bool RawMouseRegister(void* w) { if (sdlw::g_on) return sdlw::RawMouseRegister(w);
    RAWINPUTDEVICE d = {};
    d.usUsagePage = 1; d.usUsage = 2;            // generic desktop: mouse
    d.dwFlags = 0; d.hwndTarget = (HWND)w;       // (the usual mouse messages keep coming)
    return RegisterRawInputDevices(&d, 1, sizeof d) != FALSE;
}
bool RawMouseRead(intptr_t lp, int32_t& dx, int32_t& dy) { if (sdlw::g_on) return sdlw::RawMouseRead(lp, dx, dy);
    RAWINPUT ri; UINT sz = sizeof ri;
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) == (UINT)-1) return false;
    if (ri.header.dwType != RIM_TYPEMOUSE || (ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) return false;
    dx = ri.data.mouse.lLastX; dy = ri.data.mouse.lLastY;
    return true;
}
void* ProgramModule() { return GetModuleHandleA(nullptr); }
void* IconLoad(void* m, const char* n) { return LoadIconA((HINSTANCE)m, n); }
void* CursorLoad(void* m, const char* n) { return LoadCursorA((HINSTANCE)m, n); }
void* ImageLoad(void* m, const char* n, uint32_t type, int cx, int cy, uint32_t f) { return LoadImageA((HINSTANCE)m, n, type, cx, cy, f); }

// ---- what the game's own libraries need (the voice codec and its plug-in)
void LastErrorSet(uint32_t code) { ::SetLastError(code); }
uint32_t ThreadCurrentId() { return GetCurrentThreadId(); }
uint32_t SystemFolder(char* buf, uint32_t size) { return GetSystemDirectoryA(buf, size); }
uint32_t ErrorModeSet(uint32_t mode) { return SetErrorMode(mode); }
void SystemInfo(void* info) { GetSystemInfo((SYSTEM_INFO*)info); }
int LocaleInfo(uint32_t lcid, uint32_t type, void* buf, int size, bool wide) {
    return wide ? GetLocaleInfoW(lcid, type, (LPWSTR)buf, size) : GetLocaleInfoA(lcid, type, (LPSTR)buf, size);
}
uint32_t TlsSlotAlloc() { return TlsAlloc(); }
bool TlsSlotFree(uint32_t slot) { return TlsFree(slot) != 0; }
bool TlsSlotSet(uint32_t slot, void* value) { return TlsSetValue(slot, value) != 0; }
void* TlsSlotGet(uint32_t slot) { return TlsGetValue(slot); }
void* SemaphoreCreate(void* attrs, long initial, long maximum, const char* name) {
    return CreateSemaphoreA((SECURITY_ATTRIBUTES*)attrs, initial, maximum, name);
}
bool SemaphoreRelease(void* sem, long count, long* previous) { return ReleaseSemaphore((HANDLE)sem, count, previous) != 0; }
uint32_t HandleWait(void* h, uint32_t ms) { return WaitForSingleObject((HANDLE)h, ms); }
void* GlobalMemAlloc(uint32_t flags, uint32_t size) { return GlobalAlloc(flags, size); }
void* GlobalMemReAlloc(void* mem, uint32_t size, uint32_t flags) { return GlobalReAlloc((HGLOBAL)mem, size, flags); }
void* GlobalMemFree(void* mem) { return GlobalFree((HGLOBAL)mem); }
void* GlobalMemLock(void* mem) { return GlobalLock((HGLOBAL)mem); }
bool GlobalMemUnlock(void* mem) { return GlobalUnlock((HGLOBAL)mem) != 0; }
void* GlobalMemHandle(const void* p) { return GlobalHandle(p); }
uint16_t RegisterWindowClassPlain(const void* wc) { if (sdlw::g_on) return sdlw::RegisterWindowClassPlain(wc); return RegisterClassA((const WNDCLASSA*)wc); }
bool UnregisterWindowClass(const char* name, void* inst) { if (sdlw::g_on) return sdlw::UnregisterWindowClass(name, inst); return UnregisterClassA(name, (HINSTANCE)inst) != 0; }
void* WindowCreatePlain(uint32_t ex, const char* cls, const char* name, uint32_t style, int x, int y, int w, int h,
                        void* parent, void* menu, void* inst, void* param) { if (sdlw::g_on) return sdlw::WindowCreatePlain(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    return CreateWindowExA(ex, cls, name, style, x, y, w, h, (HWND)parent, (HMENU)menu, (HINSTANCE)inst, param);
}
long WindowLongSet(void* w, int index, long value) { if (sdlw::g_on) return sdlw::WindowLongSet(w, index, value); return SetWindowLongA((HWND)w, index, value); }
uint32_t WaveOpen(bool in, void** dev, uint32_t id, const void* fmt, uintptr_t cb, uintptr_t user, uint32_t flags) {
    return in ? waveInOpen((HWAVEIN*)dev, id, (const WAVEFORMATEX*)fmt, cb, user, flags)
              : waveOutOpen((HWAVEOUT*)dev, id, (const WAVEFORMATEX*)fmt, cb, user, flags);
}
uint32_t WaveClose(bool in, void* dev) { return in ? waveInClose((HWAVEIN)dev) : waveOutClose((HWAVEOUT)dev); }
uint32_t WaveHeader(bool in, void* dev, void* hdr, uint32_t size, int op) {
    WAVEHDR* h = (WAVEHDR*)hdr;
    if (in) return op == 0 ? waveInPrepareHeader((HWAVEIN)dev, h, size) : op == 1 ? waveInUnprepareHeader((HWAVEIN)dev, h, size)
                                                                                  : waveInAddBuffer((HWAVEIN)dev, h, size);
    return op == 0 ? waveOutPrepareHeader((HWAVEOUT)dev, h, size) : op == 1 ? waveOutUnprepareHeader((HWAVEOUT)dev, h, size)
                                                                             : waveOutWrite((HWAVEOUT)dev, h, size);
}
uint32_t WaveControl(bool in, void* dev, int op) {
    if (in) return op == 0 ? waveInReset((HWAVEIN)dev) : op == 3 ? waveInStart((HWAVEIN)dev) : MMSYSERR_NOTSUPPORTED;
    return op == 0 ? waveOutReset((HWAVEOUT)dev) : op == 1 ? waveOutPause((HWAVEOUT)dev)
         : op == 2 ? waveOutRestart((HWAVEOUT)dev) : MMSYSERR_NOTSUPPORTED;
}
bool ProcessStart(const char* app, char* cmd, void* pa, void* ta, bool inherit, uint32_t f, void* env, const char* dir, void* si, void* pi) {
    return CreateProcessA(app, cmd, (SECURITY_ATTRIBUTES*)pa, (SECURITY_ATTRIBUTES*)ta, inherit, f, env, dir, (STARTUPINFOA*)si, (PROCESS_INFORMATION*)pi) != 0;
}
void RaiseError(uint32_t code, uint32_t f, uint32_t n, const uintptr_t* args) { RaiseException(code, f, n, (const ULONG_PTR*)args); }
void* CrashHandlerSet(void* fn) { return (void*)SetUnhandledExceptionFilter((LPTOP_LEVEL_EXCEPTION_FILTER)fn); }
long CrashHandlerDefault(void* ep) { return UnhandledExceptionFilter((EXCEPTION_POINTERS*)ep); }
void* CodeAllocate(size_t n) { return VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); }
void CodeFree(void* at) { if (at) VirtualFree(at, 0, MEM_RELEASE); }
bool CodePatch(void* at, const void* bytes, size_t n) {
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}
bool CodeOpen(void* at, size_t n) { DWORD old; return VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old) != 0; }
std::string IniGet(const std::string& file, const char* sec, const char* key, const char* def) {
    std::string b(4096, '\0');
    DWORD n = GetPrivateProfileStringA(sec, key, def ? def : "", &b[0], (DWORD)b.size(), file.c_str());
    b.resize(n);
    return b;
}
int IniGetInt(const std::string& file, const char* sec, const char* key, int def) { return (int)GetPrivateProfileIntA(sec, key, def, file.c_str()); }
std::string IniSection(const std::string& file, const char* section) {
    std::vector<char> buf(1 << 16);
    for (;;) {
        DWORD n = GetPrivateProfileSectionA(section, buf.data(), (DWORD)buf.size(), file.c_str());
        if (n < buf.size() - 2 || buf.size() >= (16u << 20)) return std::string(buf.data(), n);
        buf.resize(buf.size() * 2);                // (cut short: try with more room)
    }
}
bool IniSet(const std::string& file, const char* sec, const char* key, const char* value) {
    return WritePrivateProfileStringA(sec, key, value, file.c_str()) != 0;
}
void* UnwindEntry() { return (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "RtlUnwind"); }
bool VolumeInfo(const char* root, char* name, uint32_t ns, uint32_t* serial, uint32_t* mc, uint32_t* f, char* fs, uint32_t fss) {
    return GetVolumeInformationA(root, name, ns, (DWORD*)serial, (DWORD*)mc, (DWORD*)f, fs, fss) != 0;
}
bool Beep(uint32_t type) { return MessageBeep(type) != 0; }
long ComStart(void* r) { return CoInitialize(r); }
long ComCreate(const void* clsid, void* outer, uint32_t ctx, const void* iid, void** out) {
    return CoCreateInstance(*(const CLSID*)clsid, (IUnknown*)outer, ctx, *(const IID*)iid, out);
}
void ComStop() { CoUninitialize(); }
int NetStartup(uint16_t v, void* d) { return WSAStartup(v, (WSADATA*)d); }
int NetCleanup() { return WSACleanup(); }
int NetLastError() { return WSAGetLastError(); }
uintptr_t NetSocket(int f, int t, int p) { return socket(f, t, p); }
int NetClose(uintptr_t s) { return closesocket(s); }
int NetBind(uintptr_t s, const void* a, int l) { return bind(s, (const sockaddr*)a, l); }
int NetListen(uintptr_t s, int b) { return listen(s, b); }
uintptr_t NetAccept(uintptr_t s, void* a, int* l) { return accept(s, (sockaddr*)a, l); }
int NetConnect(uintptr_t s, const void* a, int l) { return connect(s, (const sockaddr*)a, l); }
int NetSend(uintptr_t s, const char* b, int l, int f) { return send(s, b, l, f); }
int NetRecv(uintptr_t s, char* b, int l, int f) { return recv(s, b, l, f); }
int NetSendTo(uintptr_t s, const char* b, int l, int f, const void* to, int tl) { return sendto(s, b, l, f, (const sockaddr*)to, tl); }
int NetRecvFrom(uintptr_t s, char* b, int l, int f, void* from, int* fl) { return recvfrom(s, b, l, f, (sockaddr*)from, fl); }
int NetSetOption(uintptr_t s, int lv, int n, const char* v, int l) { return setsockopt(s, lv, n, v, l); }
int NetIoctl(uintptr_t s, long c, unsigned long* a) { return ioctlsocket(s, c, a); }
int NetPeerName(uintptr_t s, void* a, int* l) { return getpeername(s, (sockaddr*)a, l); }
int NetSockName(uintptr_t s, void* a, int* l) { return getsockname(s, (sockaddr*)a, l); }
int NetHostName(char* n, int l) { return gethostname(n, l); }
void* NetHostByName(const char* n) { return gethostbyname(n); }
void* NetHostByAddr(const char* a, int l, int t) { return gethostbyaddr(a, l, t); }
uint32_t NetParseAddress(const char* t) { return inet_addr(t); }
char* NetAddressText(uint32_t a) { in_addr ia; ia.s_addr = a; return inet_ntoa(ia); }
bool WindowRectForClient(int32_t rect[4], uint32_t style, uint32_t exStyle, bool menu) {
    RECT r = { rect[0], rect[1], rect[2], rect[3] };
    if (!AdjustWindowRectEx(&r, style, menu, exStyle)) return false;
    rect[0] = r.left; rect[1] = r.top; rect[2] = r.right; rect[3] = r.bottom;
    return true;
}

// ------------------------------------------------------------------ game controllers
// XInput is loaded when first needed (the newest of its versions present). Asking XInput about
// an empty slot can take a long time on some systems, so an empty slot is asked again only
// every two seconds.
namespace {
struct XPad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XState { DWORD packet; XPad pad; };
typedef DWORD (WINAPI* XGetStateFn)(DWORD, XState*);
struct XVibration { WORD left, right; };
typedef DWORD (WINAPI* XSetStateFn)(DWORD, XVibration*);
XGetStateFn s_xGetState = nullptr;
XSetStateFn s_xSetState = nullptr;
bool s_xTried = false;
uint32_t s_xEmptySince[kPadSlots] = {};
bool s_xEmpty[kPadSlots] = {};
float Axis(SHORT v) { return v < 0 ? v / 32768.0f : v / 32767.0f; }
}

bool PadRead(int slot, PadState& s) {
    if (sdlw::g_on) return sdlw::PadRead(slot, s);
    s = PadState();
    if (slot < 0 || slot >= kPadSlots) return false;
    if (!s_xTried) {
        s_xTried = true;
        const char* dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        for (const char* d : dlls) {
            HMODULE m = LoadLibraryA(d);
            if (m && (s_xGetState = (XGetStateFn)(void*)GetProcAddress(m, "XInputGetState"))) {
                s_xSetState = (XSetStateFn)(void*)GetProcAddress(m, "XInputSetState");
                Log("controllers: %s", d);
                break;
            }
        }
        if (!s_xGetState) Log("controllers: XInput not found; game controllers are not available");
    }
    if (!s_xGetState) return false;
    uint32_t now = GetTickCount();
    if (s_xEmpty[slot] && now - s_xEmptySince[slot] < 2000) return false;
    XState x = {};
    if (s_xGetState((DWORD)slot, &x) != ERROR_SUCCESS) {
        if (!s_xEmpty[slot]) { s_xEmpty[slot] = true; }
        s_xEmptySince[slot] = now;
        return false;
    }
    s_xEmpty[slot] = false;
    s.connected = true;
    s.buttons = x.pad.buttons & 0xF3FF;
    s.lx = Axis(x.pad.lx); s.ly = Axis(x.pad.ly); s.rx = Axis(x.pad.rx); s.ry = Axis(x.pad.ry);
    s.lt = x.pad.lt / 255.0f; s.rt = x.pad.rt / 255.0f;
    return true;
}
void PadVibrate(int slot, float low, float high) {
    if (sdlw::g_on) { sdlw::PadVibrate(slot, low, high); return; }
    if (!s_xSetState || slot < 0 || slot >= kPadSlots || s_xEmpty[slot]) return;
    auto w = [](float v) { return (WORD)(v <= 0 ? 0 : v >= 1 ? 65535 : v * 65535.0f); };
    XVibration v = { w(low), w(high) };
    s_xSetState((DWORD)slot, &v);
}

}  // namespace plat
