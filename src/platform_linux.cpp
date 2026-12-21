// Sherman - platform layer, Linux backend (see platform.h).
//
// Paths: the game and Sherman's shared code speak Windows paths in Windows' code page
// (1252): "Z:\home\me\Games\Sherman\data\Missions\..". Here they become the system's own
// (UTF-8, '/'), and as Windows' file system ignores case, each part of a path that is not
// there as written is looked up in its folder whatever its case. Paths handed back (the
// program's, the current folder, a full path) are Windows paths on drive Z:, as Wine gives them.
// The window, its input, the controllers and the message boxes are SDL3's (platform_sdl_window.cpp),
// the game's text drawing Sherman's (textdraw.cpp), the renderer OpenGL's (gpu_gl.cpp), the sound
// SDL3's; the thread blocks and exceptions are in platform_linux_seh.cpp.
#include "common.h"
#include "platform.h"
#include "platform_linux.h"
#include "platform_sdl.h"
#include "platform_text.h"
#include <SDL3/SDL.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <link.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <malloc.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>

extern char** environ;

// Windows' codes this backend answers with (beyond those the shared code names)
#ifndef ERROR_PATH_NOT_FOUND
#define ERROR_PATH_NOT_FOUND 3
#endif
#ifndef ERROR_NOT_ENOUGH_MEMORY
#define ERROR_NOT_ENOUGH_MEMORY 8
#endif
#ifndef ERROR_FILE_EXISTS
#define ERROR_FILE_EXISTS 80
#endif
#ifndef ERROR_DIR_NOT_EMPTY
#define ERROR_DIR_NOT_EMPTY 145
#endif
#ifndef FILE_ATTRIBUTE_READONLY
#define FILE_ATTRIBUTE_READONLY 0x01
#endif
#ifndef FILE_ATTRIBUTE_ARCHIVE
#define FILE_ATTRIBUTE_ARCHIVE 0x20
#endif

namespace plat {

static thread_local uint32_t t_lastError = 0;
static void SetErr(uint32_t e) { t_lastError = e; }

// ------------------------------------------------------------------ text: code page 1252 and UTF-8
static const uint16_t kCp1252High[32] = {      // 0x80-0x9F (the rest is Latin-1)
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178 };
static uint32_t FromCp1252(unsigned char c) { return c >= 0x80 && c < 0xA0 ? kCp1252High[c - 0x80] : c; }
static int ToCp1252(uint32_t u) {               // -1: none
    if (u < 0x80 || (u >= 0xA0 && u < 0x100)) return (int)u;
    for (int i = 0; i < 32; i++) if (kCp1252High[i] == u) return 0x80 + i;
    return -1;
}
static void PutUtf8(std::string& out, uint32_t u) {
    if (u < 0x80) out += (char)u;
    else if (u < 0x800) { out += (char)(0xC0 | (u >> 6)); out += (char)(0x80 | (u & 0x3F)); }
    else if (u < 0x10000) { out += (char)(0xE0 | (u >> 12)); out += (char)(0x80 | ((u >> 6) & 0x3F)); out += (char)(0x80 | (u & 0x3F)); }
    else { out += (char)(0xF0 | (u >> 18)); out += (char)(0x80 | ((u >> 12) & 0x3F)); out += (char)(0x80 | ((u >> 6) & 0x3F)); out += (char)(0x80 | (u & 0x3F)); }
}
static std::string AnsiToUtf8(const std::string& s) {
    std::string out; out.reserve(s.size());
    for (unsigned char c : s) { if (c < 0x80) out += (char)c; else PutUtf8(out, FromCp1252(c)); }
    return out;
}
static bool NextUtf8(const std::string& s, size_t& i, uint32_t& u) {
    unsigned char c = (unsigned char)s[i];
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0 || i + n >= s.size() + (n ? 0 : 1)) { i++; u = 0xFFFD; return true; }
    u = n == 0 ? c : n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k <= n; k++) {
        unsigned char d = (unsigned char)s[i + k];
        if ((d & 0xC0) != 0x80) { i++; u = 0xFFFD; return true; }
        u = (u << 6) | (d & 0x3F);
    }
    i += n + 1;
    return true;
}
static std::string Utf8ToAnsi(const std::string& s) {
    std::string out; out.reserve(s.size());
    for (size_t i = 0; i < s.size();) { uint32_t u; NextUtf8(s, i, u); int c = ToCp1252(u); out += (char)(c < 0 ? '?' : c); }
    return out;
}
std::string TextToUtf8(const std::string& text) { return AnsiToUtf8(text); }
static std::string WideToUtf8String(const WCHAR* t) {
    std::string out;
    for (size_t i = 0; t && t[i]; i++) {
        uint32_t u = t[i];
        if (u >= 0xD800 && u < 0xDC00 && t[i + 1] >= 0xDC00 && t[i + 1] < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (t[i + 1] - 0xDC00); i++; }
        PutUtf8(out, u);
    }
    return out;
}
void WideToUtf8(const WCHAR* t, char* buf, int size) {
    if (size <= 0) return;
    std::string u = WideToUtf8String(t);
    size_t n = std::min(u.size(), (size_t)size - 1);
    while (n > 0 && n < u.size() && ((unsigned char)u[n] & 0xC0) == 0x80) n--;   // (no character cut in two)
    memcpy(buf, u.data(), n); buf[n] = 0;
}
void WideToText(const WCHAR* t, char* buf, int size) {
    if (size <= 0) return;
    int n = 0;
    for (size_t i = 0; t && t[i] && n < size - 1; i++) { int c = ToCp1252(t[i]); buf[n++] = (char)(c < 0 ? '?' : c); }
    buf[n] = 0;
}

// ------------------------------------------------------------------ paths
// "Z:\a\b" or "\a\b" -> "/a/b"; relative paths stay relative (to the current folder)
static bool Lexical(const std::string& win, std::string& out) {
    std::string p = win;
    if (p.size() >= 2 && p[1] == ':' && isalpha((unsigned char)p[0])) {
        if (toupper((unsigned char)p[0]) != 'Z') return false;      // (Linux's files are drive Z:)
        p = p.substr(2);
        if (p.empty() || (p[0] != '\\' && p[0] != '/')) p = "/" + p;  // ("Z:" alone: the root)
    }
    out.clear(); out.reserve(p.size());
    for (char c : p) {
        char d = c == '\\' ? '/' : c;
        if (d == '/' && !out.empty() && out.back() == '/') continue;
        out += d;
    }
    out = AnsiToUtf8(out);
    return true;
}
static std::string ToWindows(const std::string& native) {
    std::string a = Utf8ToAnsi(native);
    for (char& c : a) if (c == '/') c = '\\';
    return a.size() && a[0] == '\\' ? "Z:" + a : a;
}

// folder listings, kept while the folder is unchanged (case-insensitive look-ups)
struct Listing { struct timespec mtime; ino_t ino; std::vector<std::string> names; };
static std::mutex s_listMx;
static std::map<std::string, Listing> s_lists;
static bool CaseMatch(const std::string& dir, const std::string& name, std::string& found) {
    struct stat st;
    if (stat(dir.empty() ? "." : dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    std::lock_guard<std::mutex> l(s_listMx);
    Listing& L = s_lists[dir];
    if (L.ino != st.st_ino || L.mtime.tv_sec != st.st_mtim.tv_sec || L.mtime.tv_nsec != st.st_mtim.tv_nsec || L.names.empty()) {
        L.names.clear(); L.ino = st.st_ino; L.mtime = st.st_mtim;
        if (DIR* d = opendir(dir.empty() ? "." : dir.c_str())) {
            while (dirent* e = readdir(d)) L.names.push_back(e->d_name);
            closedir(d);
        }
    }
    for (auto& n : L.names) if (strcasecmp(n.c_str(), name.c_str()) == 0) { found = n; return true; }
    return false;
}
static void ListingChanged(const std::string&) {}     // (listings check the folder's time themselves)

// The system's path for a Windows one. missing: 0 all there, 1 only the last part is missing,
// 2 a folder on the way is missing.
static bool Resolve(const std::string& win, std::string& out, int& missing) {
    std::string lex;
    missing = 0;
    if (!Lexical(win, lex)) { out.clear(); missing = 2; return false; }
    bool abs = !lex.empty() && lex[0] == '/';
    std::vector<std::string> parts;
    size_t i = abs ? 1 : 0;
    while (i <= lex.size()) {
        size_t j = lex.find('/', i);
        if (j == std::string::npos) j = lex.size();
        if (j > i) parts.push_back(lex.substr(i, j - i));
        i = j + 1;
    }
    std::string cur = abs ? "" : "";
    std::string sep = abs ? "/" : "";
    for (size_t k = 0; k < parts.size(); k++) {
        const std::string& p = parts[k];
        std::string base = cur.empty() ? (abs ? "/" : "") : cur;
        std::string cand = cur.empty() ? (abs ? "/" + p : p) : cur + "/" + p;
        if (missing) { cur = cand; continue; }
        if (p == "." || p == "..") { cur = cand; continue; }
        struct stat st;
        if (lstat(cand.c_str(), &st) == 0) { cur = cand; continue; }
        std::string found;
        if (CaseMatch(cur.empty() ? (abs ? "/" : "") : cur, p, found)) { cur = cur.empty() ? (abs ? "/" + found : found) : cur + "/" + found; continue; }
        missing = k + 1 == parts.size() ? 1 : 2;
        cur = cand;
        (void)base;
    }
    if (cur.empty()) cur = abs ? "/" : ".";
    out = cur;
    return true;
}
static std::string Native(const std::string& win) { std::string n; int m; Resolve(win, n, m); return n; }
std::string NativePath(const std::string& path) { return Native(path); }
FILE* StdioOpen(const std::string& path, const char* mode) {
    std::string n; int m;
    if (!Resolve(path, n, m)) { errno = ENOENT; return nullptr; }
    return fopen(n.c_str(), mode);
}

static uint32_t ErrFromErrno(int e, int missing = 0) {
    switch (e) {
    case ENOENT: return missing == 2 ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EISDIR: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_FILE_EXISTS;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case ENOSPC: return 112;                       // ERROR_DISK_FULL
    case EMFILE: case ENFILE: return 4;            // ERROR_TOO_MANY_OPEN_FILES
    case ENAMETOOLONG: return 206;                 // ERROR_FILENAME_EXCED_RANGE
    case EROFS: return 19;                         // ERROR_WRITE_PROTECT
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    default: return 31;                            // ERROR_GEN_FAILURE
    }
}
static uint64_t FileTimeOf(const struct timespec& t) { return ((uint64_t)t.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)t.tv_nsec / 100; }
static uint32_t AttrsOf(const std::string& native, const struct stat& st, const std::string& name) {
    uint32_t a = 0;
    if (S_ISDIR(st.st_mode)) a |= FILE_ATTRIBUTE_DIRECTORY;
    else a |= FILE_ATTRIBUTE_ARCHIVE;
    if (access(native.c_str(), W_OK) != 0 && !S_ISDIR(st.st_mode)) a |= FILE_ATTRIBUTE_READONLY;
    (void)name;
    return a ? a : FILE_ATTRIBUTE_NORMAL;
}

// ------------------------------------------------------------------ time
static uint64_t MonoMicros() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000; }
static uint64_t s_startMicros = MonoMicros();
static uint32_t s_millisBase = (uint32_t)(s_startMicros / 1000);
uint64_t Micros() { return MonoMicros() - s_startMicros; }
uint32_t Millis() { return s_millisBase + (uint32_t)(Micros() / 1000); }
uint32_t TickCount() { return (uint32_t)(MonoMicros() / 1000); }
void SetTimerResolution(uint32_t, bool) {}         // (Linux's sleeps and timers are fine already)

// one sleep that can be cut short: everything that waits (events, timers' stops) waits here
static pthread_mutex_t s_waitMx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_waitCv;
static std::once_flag s_waitOnce;
static void WaitInit() {
    std::call_once(s_waitOnce, [] {
        pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
        pthread_cond_init(&s_waitCv, &a);
    });
}
static timespec Deadline(uint32_t ms) {
    timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return t;
}
static timespec DeadlineMicros(uint64_t atMicros) {          // (on the Micros() clock)
    uint64_t abs = atMicros + s_startMicros;
    timespec t; t.tv_sec = (time_t)(abs / 1000000); t.tv_nsec = (long)(abs % 1000000) * 1000;
    return t;
}

// ------------------------------------------------------------------ waitable objects
// Events, semaphores and threads: one lock and one condition for all (few threads, light use)
enum { kEvent = 0x45564E54, kSemaphore = 0x53454D41, kThread = 0x54485244 };
struct Waitable { uint32_t kind; bool manual = false, set = false; long count = 0, max = 0; };
struct Event : Waitable {};
static bool Signalled(Waitable* w) { return w->kind == kEvent ? w->set : w->kind == kSemaphore ? w->count > 0 : w->set; }
static void Consume(Waitable* w) {
    if (w->kind == kEvent && !w->manual) w->set = false;
    else if (w->kind == kSemaphore) w->count--;
}
static bool IsWaitable(void* h) {
    if (!h || (uintptr_t)h < 0x10000) return false;
    if (!MemAccessible(h, sizeof(Waitable), MemRead)) return false;
    uint32_t k = ((Waitable*)h)->kind;
    return k == kEvent || k == kSemaphore || k == kThread;
}
// -1 timed out, -2 failed, else the index (0 when all)
static bool TryTake(Waitable* const* ws, int n, bool all, int& r) {
    if (all) {
        for (int i = 0; i < n; i++) if (!Signalled(ws[i])) return false;
        for (int i = 0; i < n; i++) Consume(ws[i]);
        r = 0; return true;
    }
    for (int i = 0; i < n; i++) if (Signalled(ws[i])) { Consume(ws[i]); r = i; return true; }
    return false;
}
static int WaitMany(Waitable* const* ws, int n, bool all, uint32_t ms) {
    if (n <= 0 || n > 64) return -2;
    WaitInit();
    timespec dl = Deadline(ms == kWaitForever ? 0 : ms);
    pthread_mutex_lock(&s_waitMx);
    int r = -1;
    while (!TryTake(ws, n, all, r) && ms != 0) {
        int e = ms == kWaitForever ? pthread_cond_wait(&s_waitCv, &s_waitMx) : pthread_cond_timedwait(&s_waitCv, &s_waitMx, &dl);
        if (e == ETIMEDOUT) { TryTake(ws, n, all, r); break; }   // (one more look: it may have come with the time-out)
    }
    pthread_mutex_unlock(&s_waitMx);
    return r;
}
static void Wake() { pthread_cond_broadcast(&s_waitCv); }

Event* EventCreate(bool manualReset, bool initiallySet) {
    WaitInit();
    Event* e = new Event; e->kind = kEvent; e->manual = manualReset; e->set = initiallySet;
    return e;
}
void EventSet(Event* e) { if (!e) return; pthread_mutex_lock(&s_waitMx); e->set = true; Wake(); pthread_mutex_unlock(&s_waitMx); }
void EventReset(Event* e) { if (!e) return; pthread_mutex_lock(&s_waitMx); e->set = false; pthread_mutex_unlock(&s_waitMx); }
void EventDestroy(Event* e) { if (e) { e->kind = 0; delete e; } }
int WaitEvents(Event* const* events, int n, bool all, uint32_t timeoutMs) {
    Waitable* ws[64];
    if (n <= 0 || n > 64) return -2;
    for (int i = 0; i < n; i++) ws[i] = events[i];
    return WaitMany(ws, n, all, timeoutMs);
}
void* SemaphoreCreate(void*, long initial, long maximum, const char*) {
    if (maximum <= 0 || initial < 0 || initial > maximum) { SetErr(ERROR_INVALID_PARAMETER); return nullptr; }
    WaitInit();
    Waitable* s = new Waitable; s->kind = kSemaphore; s->count = initial; s->max = maximum;
    return s;
}
bool SemaphoreRelease(void* h, long count, long* previous) {
    if (!IsWaitable(h) || ((Waitable*)h)->kind != kSemaphore || count <= 0) { SetErr(ERROR_INVALID_HANDLE); return false; }
    Waitable* s = (Waitable*)h;
    pthread_mutex_lock(&s_waitMx);
    bool ok = s->count + count <= s->max;
    if (previous) *previous = s->count;
    if (ok) { s->count += count; Wake(); }
    pthread_mutex_unlock(&s_waitMx);
    if (!ok) SetErr(298);                  // ERROR_TOO_MANY_POSTS
    return ok;
}
bool HandleSignal(void* h) {
    if (!IsWaitable(h) || ((Waitable*)h)->kind != kEvent) { SetErr(ERROR_INVALID_HANDLE); return false; }
    EventSet((Event*)h);
    return true;
}
uint32_t HandleWait(void* h, uint32_t ms) { return HandlesWait(1, &h, false, ms); }
uint32_t HandlesWait(uint32_t n, void* const* hs, bool all, uint32_t ms) {
    Waitable* ws[64];
    if (n == 0 || n > 64) { SetErr(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    for (uint32_t i = 0; i < n; i++) { if (!IsWaitable(hs[i])) { SetErr(ERROR_INVALID_HANDLE); return WAIT_FAILED; } ws[i] = (Waitable*)hs[i]; }
    int r = WaitMany(ws, (int)n, all, ms);
    return r >= 0 ? WAIT_OBJECT_0 + (uint32_t)r : r == -1 ? WAIT_TIMEOUT : WAIT_FAILED;
}

// ------------------------------------------------------------------ locks
struct Mutex { pthread_mutex_t m; };
Mutex* MutexCreate(uint32_t) {
    Mutex* m = new Mutex;
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&m->m, &a); pthread_mutexattr_destroy(&a);
    return m;
}
void MutexLock(Mutex* m) { pthread_mutex_lock(&m->m); }
void MutexUnlock(Mutex* m) { pthread_mutex_unlock(&m->m); }
void MutexDestroy(Mutex* m) { if (m) { pthread_mutex_destroy(&m->m); delete m; } }

// ------------------------------------------------------------------ threads
// Every thread Sherman starts gets Windows' thread block (fs) and floating-point settings, as
// any of them may run the game's code (the game's own threads, and its sound callbacks).
struct Thread : Waitable { pthread_t th = 0; ThreadProc fn = nullptr; void* arg = nullptr; uint32_t id = 0; uint32_t result = 0; };
static thread_local Thread* t_self = nullptr;
static void* ThreadMain(void* p) {
    Thread* t = (Thread*)p;
    t_self = t;
    __atomic_store_n(&t->id, (uint32_t)syscall(SYS_gettid), __ATOMIC_RELEASE);
    pthread_attr_t a; void* lo = nullptr; size_t size = 0;
    if (pthread_getattr_np(pthread_self(), &a) == 0) { pthread_attr_getstack(&a, &lo, &size); pthread_attr_destroy(&a); }
    ThreadBlockStart((uint32_t)(uintptr_t)lo, (uint32_t)((uintptr_t)lo + size));
    uint32_t r = t->fn(t->arg);
    ThreadBlockEnd();
    pthread_mutex_lock(&s_waitMx);
    t->result = r; t->set = true; Wake();
    pthread_mutex_unlock(&s_waitMx);
    return nullptr;
}
static Thread* NewThread(ThreadProc fn, void* arg, size_t stack) {
    WaitInit();
    Thread* t = new Thread; t->kind = kThread; t->manual = true; t->fn = fn; t->arg = arg;
    pthread_attr_t a; pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, stack);
    pthread_mutex_lock(&s_waitMx);
    int e = pthread_create(&t->th, &a, ThreadMain, t);
    pthread_mutex_unlock(&s_waitMx);
    pthread_attr_destroy(&a);
    if (e) { delete t; SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    for (int i = 0; i < 2000 && !__atomic_load_n(&t->id, __ATOMIC_ACQUIRE); i++) usleep(50);
    return t;
}
Thread* ThreadStart(ThreadProc fn, void* arg, uint32_t& id) {
    Thread* t = NewThread(fn, arg, 4u << 20);
    if (t) id = t->id;
    return t;
}
void ThreadClose(Thread*) {}               // (the record stays: one small record per thread)
bool ThreadWait(Thread* t, uint32_t ms) { if (!t) return true; Waitable* w = t; return WaitMany(&w, 1, false, ms) == 0; }
void SleepMs(uint32_t ms) {
    if (!ms) { sched_yield(); return; }
    timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}
void ThreadBackground() { setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5); }
void* ThreadNativeHandle(Thread* t) { return t; }
void* ThreadSelf() { return t_self; }
void* ThreadDuplicate(void* t) { return t; }
uint32_t ThreadCurrentId() { return (uint32_t)syscall(SYS_gettid); }
bool ThreadSample(void* t, uint32_t& eip, uint32_t* stack, int maxWords, int& words) {
    Thread* th = (Thread*)t;
    if (!th || th->kind != kThread || th->set) return false;
    return SampleThread((unsigned long)th->th, eip, stack, maxWords, words);
}

// timers: a thread each
struct Timer { uint32_t id, delay; bool periodic; TimerCallback cb; uintptr_t user; std::atomic<bool> stop{ false }; Thread* thread = nullptr; };
static std::mutex s_timersMx;
static std::map<uint32_t, Timer*> s_timers;
static std::atomic<uint32_t> s_nextTimer{ 1 };
static thread_local Timer* t_timer = nullptr;
static uint32_t TimerThread(void* p) {
    Timer* t = (Timer*)p;
    t_timer = t;
    uint64_t next = Micros() + (uint64_t)t->delay * 1000;
    for (;;) {
        pthread_mutex_lock(&s_waitMx);
        timespec dl = DeadlineMicros(next);
        while (!t->stop && (int64_t)(next - Micros()) > 0)
            if (pthread_cond_timedwait(&s_waitCv, &s_waitMx, &dl) == ETIMEDOUT) break;
        bool stop = t->stop;
        pthread_mutex_unlock(&s_waitMx);
        if (stop) break;
        if ((int64_t)(next - Micros()) > 0) continue;
        t->cb(t->id, t->user);
        if (!t->periodic || t->stop) break;
        next += (uint64_t)t->delay * 1000;
        if ((int64_t)(Micros() - next) > 250000) next = Micros();   // far behind: do not race to catch up
    }
    return 0;
}
uint32_t TimerStart(uint32_t delayMs, bool periodic, TimerCallback cb, uintptr_t user) {
    if (!cb || (periodic && !delayMs)) return 0;
    Timer* t = new Timer();
    t->id = s_nextTimer++; t->delay = delayMs; t->periodic = periodic; t->cb = cb; t->user = user;
    { std::lock_guard<std::mutex> l(s_timersMx); s_timers[t->id] = t; }
    uint32_t tid;
    t->thread = ThreadStart(TimerThread, t, tid);
    if (!t->thread) { std::lock_guard<std::mutex> l(s_timersMx); s_timers.erase(t->id); delete t; return 0; }
    return t->id;
}
bool TimerStop(uint32_t id) {
    Timer* t = nullptr;
    { std::lock_guard<std::mutex> l(s_timersMx); auto it = s_timers.find(id); if (it == s_timers.end()) return false; t = it->second; s_timers.erase(it); }
    pthread_mutex_lock(&s_waitMx); t->stop = true; Wake(); pthread_mutex_unlock(&s_waitMx);
    if (t_timer == t) return true;          // (stopped from its own callback: it ends after it)
    ThreadWait(t->thread, 2000);
    return true;                            // (the record stays, as its thread may still be leaving)
}

// ------------------------------------------------------------------ files
struct File { int fd; };
File* FileOpen(const std::string& path, int access, int, OpenMode mode, uint32_t, uint32_t& err) {
    std::string n; int missing;
    if (!Resolve(path, n, missing) || missing == 2) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return nullptr; }
    struct stat st;
    bool existed = stat(n.c_str(), &st) == 0;
    if (existed && S_ISDIR(st.st_mode)) { err = ERROR_ACCESS_DENIED; SetErr(err); return nullptr; }
    int fl = (access & 3) == 3 ? O_RDWR : (access & 2) ? O_WRONLY : O_RDONLY;
    switch (mode) {
    case OpenExisting: if (!existed) { err = ERROR_FILE_NOT_FOUND; SetErr(err); return nullptr; } break;
    case CreateAlways: fl |= O_CREAT | O_TRUNC; break;
    case CreateNew: if (existed) { err = ERROR_FILE_EXISTS; SetErr(err); return nullptr; } fl |= O_CREAT | O_EXCL; break;
    case OpenAlways: fl |= O_CREAT; break;
    case TruncateExisting: if (!existed) { err = ERROR_FILE_NOT_FOUND; SetErr(err); return nullptr; } fl |= O_TRUNC; break;
    }
    if ((fl & O_TRUNC) && (fl & O_ACCMODE) == O_RDONLY) fl = (fl & ~O_ACCMODE) | O_RDWR;   // (Windows truncates whatever the access)
    int fd = open(n.c_str(), fl | O_CLOEXEC, 0644);
    if (fd < 0) { err = ErrFromErrno(errno, missing); SetErr(err); return nullptr; }
    err = existed && (mode == CreateAlways || mode == OpenAlways) ? ERROR_ALREADY_EXISTS : 0;
    SetErr(err);
    if (!existed) ListingChanged(n);
    return new File{ fd };
}
bool FileRead(File* f, void* buf, uint32_t n, uint32_t& got) {
    got = 0;
    while (got < n) {
        ssize_t r = read(f->fd, (char*)buf + got, n - got);
        if (r < 0) { if (errno == EINTR) continue; SetErr(ErrFromErrno(errno)); return false; }
        if (r == 0) break;
        got += (uint32_t)r;
    }
    return true;
}
bool FileWrite(File* f, const void* buf, uint32_t n, uint32_t& put) {
    put = 0;
    while (put < n) {
        ssize_t r = write(f->fd, (const char*)buf + put, n - put);
        if (r < 0) { if (errno == EINTR) continue; SetErr(ErrFromErrno(errno)); return false; }
        put += (uint32_t)r;
    }
    return true;
}
bool FileSeek(File* f, int64_t off, int whence, uint64_t& pos) {
    off64_t r = lseek64(f->fd, off, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { SetErr(errno == EINVAL ? 131 /* ERROR_NEGATIVE_SEEK */ : ErrFromErrno(errno)); return false; }
    pos = (uint64_t)r; return true;
}
bool FileSize(File* f, uint64_t& size) { struct stat st; if (fstat(f->fd, &st) != 0) { SetErr(ErrFromErrno(errno)); return false; } size = (uint64_t)st.st_size; return true; }
bool FileFlush(File* f) { return fsync(f->fd) == 0 || errno == EINVAL; }
bool FileTruncate(File* f) {
    off64_t at = lseek64(f->fd, 0, SEEK_CUR);
    if (at < 0 || ftruncate64(f->fd, at) != 0) { SetErr(ErrFromErrno(errno)); return false; }
    return true;
}
void FileClose(File* f) { if (f) { close(f->fd); delete f; } }

// Windows' wildcards: * and ?, case ignored; "*.*" is everything, "name.*" also matches "name"
static bool WildMatch(const char* m, const char* s) {
    for (;;) {
        if (!*m) return !*s;
        if (*m == '*') {
            while (*m == '*') m++;
            if (!*m) return true;
            for (; *s; s++) if (WildMatch(m, s)) return true;
            return WildMatch(m, s);
        }
        if (!*s) return (m[0] == '.' && m[1] == '*' && !m[2]);
        if (*m != '?' && tolower((unsigned char)*m) != tolower((unsigned char)*s)) return false;
        m++; s++;
    }
}
static bool MaskMatch(const std::string& mask, const std::string& name) {
    if (mask == "*" || mask == "*.*") return true;
    return WildMatch(mask.c_str(), name.c_str());
}
struct Find { std::vector<FindEntry> entries; size_t next = 0; };
static bool UpperLess(const std::string& a, const std::string& b) {
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)toupper((unsigned char)a[i]), y = (unsigned char)toupper((unsigned char)b[i]);
        if (x != y) return x < y;
    }
    return a.size() < b.size();
}
Find* FindFirst(const std::string& pattern, FindEntry& e, uint32_t& err) {
    size_t s = pattern.find_last_of("\\/");
    std::string dirWin = s == std::string::npos ? "" : pattern.substr(0, s + 1), mask = s == std::string::npos ? pattern : pattern.substr(s + 1);
    std::string dir; int missing = 0;
    if (!Resolve(dirWin.empty() ? "." : dirWin, dir, missing) || missing) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return nullptr; }
    struct stat ds;
    if (stat(dir.c_str(), &ds) != 0 || !S_ISDIR(ds.st_mode)) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return nullptr; }
    Find* f = new Find;
    bool root = dir == "/";
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* de = readdir(d)) {
            std::string un = de->d_name, name = Utf8ToAnsi(un);
            if (root && (un == "." || un == "..")) continue;
            if (!MaskMatch(mask, name)) continue;
            std::string full = dir + (root ? "" : "/") + un;
            struct stat st;
            if (stat(full.c_str(), &st) != 0 && lstat(full.c_str(), &st) != 0) continue;
            FindEntry x;
            x.name = name; x.dir = S_ISDIR(st.st_mode); x.size = x.dir ? 0 : (uint64_t)st.st_size;
            x.attrs = AttrsOf(full, st, name);
            x.written = FileTimeOf(st.st_mtim); x.accessed = FileTimeOf(st.st_atim); x.created = std::min(x.written, FileTimeOf(st.st_ctim));
            f->entries.push_back(x);
        }
        closedir(d);
    }
    // in the order NTFS lists them: "." and ".." first, then by name, case ignored
    std::sort(f->entries.begin(), f->entries.end(), [](const FindEntry& a, const FindEntry& b) {
        int ra = a.name == "." ? 0 : a.name == ".." ? 1 : 2, rb = b.name == "." ? 0 : b.name == ".." ? 1 : 2;
        if (ra != rb) return ra < rb;
        return UpperLess(a.name, b.name);
    });
    if (f->entries.empty()) { delete f; err = ERROR_FILE_NOT_FOUND; SetErr(err); return nullptr; }
    e = f->entries[0]; f->next = 1;
    return f;
}
bool FindNext(Find* f, FindEntry& e, uint32_t& err) {
    if (!f || f->next >= f->entries.size()) { err = ERROR_NO_MORE_FILES; SetErr(err); return false; }
    e = f->entries[f->next++];
    return true;
}
void FindClose(Find* f) { delete f; }

uint32_t Attributes(const std::string& path, uint32_t& err) {
    std::string n; int missing;
    struct stat st;
    if (!Resolve(path, n, missing) || missing || stat(n.c_str(), &st) != 0) {
        err = missing == 2 || !n.size() ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND; SetErr(err); return INVALID_FILE_ATTRIBUTES;
    }
    return AttrsOf(n, st, path);
}
bool FileStamp(const std::string& path, uint64_t& size, uint64_t& written) {
    std::string n = Native(path); struct stat st;
    if (stat(n.c_str(), &st) != 0) return false;
    size = (uint64_t)st.st_size; written = FileTimeOf(st.st_mtim);
    return true;
}
bool Exists(const std::string& path) { std::string n; int m; struct stat st; return Resolve(path, n, m) && !m && stat(n.c_str(), &st) == 0; }
static std::string TrimSlash(const std::string& p) {
    std::string s = p;
    while (s.size() > 1 && (s.back() == '\\' || s.back() == '/') && !(s.size() == 3 && s[1] == ':')) s.pop_back();
    return s;
}
bool MakeDir(const std::string& path, uint32_t& err) {
    std::string n; int missing;
    if (!Resolve(TrimSlash(path), n, missing) || missing == 2) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return false; }
    if (!missing) { err = ERROR_ALREADY_EXISTS; SetErr(err); return false; }
    if (mkdir(n.c_str(), 0755) != 0) { err = errno == EEXIST ? ERROR_ALREADY_EXISTS : ErrFromErrno(errno, missing); SetErr(err); return false; }
    return true;
}
bool RemoveDir(const std::string& path, uint32_t& err) {
    std::string n; int missing;
    if (!Resolve(TrimSlash(path), n, missing) || missing) { err = missing == 1 ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND; SetErr(err); return false; }
    struct stat st;
    if (lstat(n.c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) { err = 267; SetErr(err); return false; }   // ERROR_DIRECTORY
    if (rmdir(n.c_str()) != 0) { err = ErrFromErrno(errno); SetErr(err); return false; }
    return true;
}
bool Rename(const std::string& from, const std::string& to, uint32_t& err) {
    std::string a, b; int ma, mb;
    if (!Resolve(from, a, ma) || ma) { err = ma == 2 ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND; SetErr(err); return false; }
    if (!Resolve(to, b, mb) || mb == 2) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return false; }
    if (!mb && strcasecmp(a.c_str(), b.c_str()) != 0) { err = ERROR_ALREADY_EXISTS; SetErr(err); return false; }
    if (rename(a.c_str(), b.c_str()) != 0) { err = ErrFromErrno(errno); SetErr(err); return false; }
    return true;
}
bool Remove(const std::string& path, uint32_t& err) {
    std::string n; int missing;
    if (!Resolve(path, n, missing) || missing) { err = missing == 2 ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND; SetErr(err); return false; }
    struct stat st;
    if (lstat(n.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) { err = ERROR_ACCESS_DENIED; SetErr(err); return false; }
    if (unlink(n.c_str()) != 0) { err = ErrFromErrno(errno); SetErr(err); return false; }
    return true;
}
bool Copy(const std::string& from, const std::string& to, bool failIfExists, uint32_t& err) {
    std::string a, b; int ma, mb;
    if (!Resolve(from, a, ma) || ma) { err = ma == 2 ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND; SetErr(err); return false; }
    if (!Resolve(to, b, mb) || mb == 2) { err = ERROR_PATH_NOT_FOUND; SetErr(err); return false; }
    if (!mb && failIfExists) { err = ERROR_FILE_EXISTS; SetErr(err); return false; }
    int in = open(a.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) { err = ErrFromErrno(errno); SetErr(err); return false; }
    struct stat st; fstat(in, &st);
    int out = open(b.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) { err = ErrFromErrno(errno); close(in); SetErr(err); return false; }
    char buf[65536]; bool ok = true;
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r < 0) { if (errno == EINTR) continue; ok = false; break; }
        if (r == 0) break;
        for (ssize_t w = 0; w < r;) { ssize_t k = write(out, buf + w, (size_t)(r - w)); if (k < 0) { if (errno == EINTR) continue; ok = false; break; } w += k; }
        if (!ok) break;
    }
    if (!ok) err = ErrFromErrno(errno);
    close(in);
    timespec ts[2] = { st.st_atim, st.st_mtim };
    futimens(out, ts);                      // (CopyFile keeps the time it was last written)
    close(out);
    if (!ok) { SetErr(err); return false; }
    return true;
}
std::string CurrentDir() { char b[4096]; return getcwd(b, sizeof b) ? ToWindows(b) : std::string(); }
bool CurrentDirSet(const std::string& dir) { std::string n; int m; return Resolve(dir, n, m) && !m && chdir(n.c_str()) == 0; }
// Windows' GetFullPathName: made absolute, "." and ".." taken out, '/' made '\' (the case as given)
std::string FullPath(const std::string& path) {
    std::string p = path;
    for (char& c : p) if (c == '/') c = '\\';
    std::string drive = "Z:";
    if (p.size() >= 2 && p[1] == ':') { drive = p.substr(0, 2); drive[0] = (char)toupper((unsigned char)drive[0]); p = p.substr(2); if (p.empty() || p[0] != '\\') p = "\\" + p; }
    else if (p.empty() || p[0] != '\\') { std::string cwd = CurrentDir(); p = cwd.substr(2) + (cwd.size() > 3 ? "\\" : "") + p; }
    bool trailing = p.size() > 1 && p.back() == '\\';
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < p.size()) {
        size_t j = p.find('\\', i); if (j == std::string::npos) j = p.size();
        std::string c = p.substr(i, j - i);
        if (c == "..") { if (!parts.empty()) parts.pop_back(); }
        else if (!c.empty() && c != ".") parts.push_back(c);
        i = j + 1;
    }
    std::string out = drive;
    for (auto& c : parts) out += "\\" + c;
    if (parts.empty() || trailing) out += "\\";
    return out;
}

// ------------------------------------------------------------------ date and time
uint64_t SystemTime() { timespec t; clock_gettime(CLOCK_REALTIME, &t); return FileTimeOf(t); }
int32_t LocalOffsetMinutes() { time_t now = time(nullptr); struct tm l; localtime_r(&now, &l); return (int32_t)(l.tm_gmtoff / 60); }
uint32_t TimeZone(void* info) {
    // TIME_ZONE_INFORMATION: the offset in use now, no change dates (the C runtime then takes the
    // time it gets as local time as it is now, summer time included)
    struct TZI { int32_t bias; WCHAR stdName[32]; uint16_t stdDate[8]; int32_t stdBias; WCHAR dstName[32]; uint16_t dstDate[8]; int32_t dstBias; };
    static_assert(sizeof(TZI) == 172, "TIME_ZONE_INFORMATION");
    TZI* z = (TZI*)info;
    memset(z, 0, sizeof *z);
    z->bias = -LocalOffsetMinutes();
    tzset();
    for (int i = 0; i < 31 && tzname[0] && tzname[0][i]; i++) z->stdName[i] = (WCHAR)(unsigned char)tzname[0][i];
    for (int i = 0; i < 31 && tzname[1] && tzname[1][i]; i++) z->dstName[i] = (WCHAR)(unsigned char)tzname[1][i];
    return 0;                                // TIME_ZONE_ID_UNKNOWN
}

// ------------------------------------------------------------------ memory
// the game's heaps: each block carries its size (HeapSize is the size asked for) and its heap
struct Heap;
struct BlockHead { Heap* heap; BlockHead* prev; BlockHead* next; uint32_t size; };   // 16 bytes: blocks stay 16-aligned
static_assert(sizeof(BlockHead) == 16, "block header");
struct Heap { pthread_mutex_t mx; BlockHead* first = nullptr; uint32_t magic = 0x48454150; };
Heap* HeapNew() {
    Heap* h = new Heap;
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&h->mx, &a);
    return h;
}
static BlockHead* HeadOf(Heap* h, const void* p) {
    if (!p) return nullptr;
    BlockHead* b = (BlockHead*)p - 1;
    return b->heap == h ? b : nullptr;
}
// Blocks always come zeroed (and the part a block grows by): the game reads some of its own blocks
// before writing them (Angel Wire's sea: the texture animation's speeds), and Windows' heaps,
// handing out fresh memory, give it zeros there; this C library's heap hands back blocks still
// holding what was in them before (on Angel Wire, a speed of 10^13 and a NaN: the sea drawn black)
void* HeapAllocate(Heap* h, size_t n, bool zero) {
    (void)zero;
    BlockHead* b = (BlockHead*)calloc(1, sizeof(BlockHead) + n);
    if (!b) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    b->heap = h; b->size = (uint32_t)n; b->prev = nullptr;
    pthread_mutex_lock(&h->mx);
    b->next = h->first; if (h->first) h->first->prev = b; h->first = b;
    pthread_mutex_unlock(&h->mx);
    return b + 1;
}
void* HeapResize(Heap* h, void* p, size_t n, bool zero, bool inPlaceOnly) {
    pthread_mutex_lock(&h->mx);
    BlockHead* b = HeadOf(h, p);
    if (!b) { pthread_mutex_unlock(&h->mx); SetErr(ERROR_INVALID_PARAMETER); return nullptr; }
    size_t old = b->size;
    if (inPlaceOnly) {
        bool fits = n + sizeof(BlockHead) <= malloc_usable_size(b);
        if (fits) { if (n > old) memset((char*)p + old, 0, n - old); b->size = (uint32_t)n; }
        pthread_mutex_unlock(&h->mx);
        if (!fits) SetErr(ERROR_NOT_ENOUGH_MEMORY);
        return fits ? p : nullptr;
    }
    BlockHead* prev = b->prev; BlockHead* next = b->next;
    BlockHead* nb = (BlockHead*)realloc(b, sizeof(BlockHead) + n);
    if (!nb) { pthread_mutex_unlock(&h->mx); SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    if (prev) prev->next = nb; else h->first = nb;
    if (next) next->prev = nb;
    nb->size = (uint32_t)n;
    if (n > old) memset((char*)(nb + 1) + old, 0, n - old);
    pthread_mutex_unlock(&h->mx);
    return nb + 1;
}
bool HeapRelease(Heap* h, void* p) {
    pthread_mutex_lock(&h->mx);
    BlockHead* b = HeadOf(h, p);
    if (!b) { pthread_mutex_unlock(&h->mx); SetErr(ERROR_INVALID_PARAMETER); return false; }
    if (b->prev) b->prev->next = b->next; else h->first = b->next;
    if (b->next) b->next->prev = b->prev;
    b->heap = nullptr;
    pthread_mutex_unlock(&h->mx);
    free(b);
    return true;
}
size_t HeapBlockSize(Heap* h, const void* p) {
    pthread_mutex_lock(&h->mx);
    BlockHead* b = HeadOf(h, p);
    size_t n = b ? b->size : (size_t)-1;
    pthread_mutex_unlock(&h->mx);
    return n;
}
bool HeapDelete(Heap* h) {
    pthread_mutex_lock(&h->mx);
    for (BlockHead* b = h->first; b;) { BlockHead* n = b->next; b->heap = nullptr; free(b); b = n; }
    h->first = nullptr;
    pthread_mutex_unlock(&h->mx);
    pthread_mutex_destroy(&h->mx);
    delete h;
    return true;
}

static void MapChanged();
// address space: reservations on 64 KB boundaries, as Windows gives them
static std::mutex s_vmMx;
static std::map<uintptr_t, size_t> s_reserved;
static size_t PageUp(size_t n) { return (n + 4095) & ~(size_t)4095; }
static void* ReserveAligned(void* at, size_t n) {
    n = PageUp(n);
    if (at) {
        uintptr_t a = (uintptr_t)at & ~(uintptr_t)0xFFFF;
        size_t len = PageUp((uintptr_t)at + n - a);
        void* r = mmap((void*)a, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (r == MAP_FAILED) return nullptr;
        if ((uintptr_t)r != a) { munmap(r, len); return nullptr; }
        std::lock_guard<std::mutex> l(s_vmMx); s_reserved[a] = len;
        return r;
    }
    size_t len = n + 0x10000;
    void* r = mmap(nullptr, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (r == MAP_FAILED) return nullptr;
    uintptr_t a = ((uintptr_t)r + 0xFFFF) & ~(uintptr_t)0xFFFF;
    if (a > (uintptr_t)r) munmap(r, a - (uintptr_t)r);
    uintptr_t end = (uintptr_t)r + len;
    if (end > a + n) munmap((void*)(a + n), end - (a + n));
    std::lock_guard<std::mutex> l(s_vmMx); s_reserved[a] = n;
    return (void*)a;
}
void* MemReserve(void* at, size_t n) { void* r = ReserveAligned(at, n); if (!r) SetErr(ERROR_NOT_ENOUGH_MEMORY); return r; }
void* MemCommit(void* at, size_t n) {
    MapChanged();
    if (!at) return MemReserveCommit(nullptr, n);
    uintptr_t a = (uintptr_t)at & ~(uintptr_t)4095, e = PageUp((uintptr_t)at + n);
    if (mprotect((void*)a, e - a, PROT_READ | PROT_WRITE) != 0) { SetErr(487 /* ERROR_INVALID_ADDRESS */); return nullptr; }
    return at;
}
void* MemReserveCommit(void* at, size_t n) {
    void* r = ReserveAligned(at, n);
    if (!r) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    uintptr_t a = at ? (uintptr_t)at & ~(uintptr_t)4095 : (uintptr_t)r;
    mprotect((void*)a, PageUp((at ? (uintptr_t)at : (uintptr_t)r) + n) - a, PROT_READ | PROT_WRITE);
    return at ? (void*)a : r;
}
bool MemDecommit(void* at, size_t n) {
    MapChanged();
    uintptr_t a = (uintptr_t)at & ~(uintptr_t)4095, e = PageUp((uintptr_t)at + n);
    // fresh, unused pages again (zero when committed next)
    return mmap((void*)a, e - a, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED;
}
bool MemRelease(void* base) {
    MapChanged();
    size_t n = 0;
    { std::lock_guard<std::mutex> l(s_vmMx); auto it = s_reserved.find((uintptr_t)base); if (it == s_reserved.end()) { SetErr(487 /* ERROR_INVALID_ADDRESS */); return false; } n = it->second; s_reserved.erase(it); }
    return munmap(base, n) == 0;
}

// The game's C runtime and the voice codec check pointers often (IsBadReadPtr, IsBadWritePtr):
// readable is asked of the system page by page (a read that cannot fault); writable and
// runnable from a copy of the map, read again whenever it does not say yes (or is out of date)
struct MapRegion { uintptr_t lo, hi; int prot; };
static std::mutex s_mapMx;
static std::vector<MapRegion> s_map;
static bool s_mapStale = true;
static void MapChanged() { std::lock_guard<std::mutex> l(s_mapMx); s_mapStale = true; }
static void MapRead() {
    s_map.clear();
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi; char p[5];
        if (sscanf(line, "%lx-%lx %4s", &lo, &hi, p) != 3) continue;
        s_map.push_back({ lo, hi, (p[0] == 'r' ? PROT_READ : 0) | (p[1] == 'w' ? PROT_WRITE : 0) | (p[2] == 'x' ? PROT_EXEC : 0) });
    }
    fclose(f);
    s_mapStale = false;
}
static int MapProt(uintptr_t a, uintptr_t& end, bool fresh) {
    std::lock_guard<std::mutex> l(s_mapMx);
    if (s_mapStale || fresh) MapRead();
    for (auto& r : s_map) if (a >= r.lo && a < r.hi) { end = r.hi; return r.prot; }
    return -1;
}
static bool RegionAt(uintptr_t a, uintptr_t& end, int& prot) { prot = MapProt(a, end, true); return prot >= 0; }
static bool PageReadable(uintptr_t a) {
    static int usable = 1;                             // (0 once the system refuses: then the map alone)
    if (usable) {
        char b; iovec local = { &b, 1 }, remote = { (void*)a, 1 };
        if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == 1) return true;
        if (errno == EFAULT) return false;
        usable = 0;
    }
    uintptr_t end; int prot = MapProt(a, end, true);
    return prot >= 0 && (prot & PROT_READ);
}
bool MemAccessible(const void* p, size_t n, MemAccess how) {
    if (n == 0) return true;
    if (!p) return false;
    uintptr_t a = (uintptr_t)p, end = a + n;
    if (end < a) return false;
    if (how == MemRead) {
        for (uintptr_t pg = a & ~(uintptr_t)4095; pg < end; pg += 4096) if (!PageReadable(pg < a ? a : pg)) return false;
        return true;
    }
    int need = how == MemWrite ? PROT_WRITE : PROT_EXEC;
    while (a < end) {
        uintptr_t re = 0;
        int prot = MapProt(a, re, false);
        if (prot < 0 || !(prot & need)) prot = MapProt(a, re, true);
        if (prot < 0 || !(prot & need)) return false;
        a = re;
    }
    return true;
}
void* CodeAllocate(size_t n) {
    void* r = mmap(nullptr, PageUp(n), PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (r == MAP_FAILED) return nullptr;
    std::lock_guard<std::mutex> l(s_vmMx); s_reserved[(uintptr_t)r] = PageUp(n);
    return r;
}
void CodeFree(void* at) { if (at) MemRelease(at); }
bool CodePatch(void* at, const void* bytes, size_t n) {
    MapChanged();
    uintptr_t a = (uintptr_t)at & ~(uintptr_t)4095, e = PageUp((uintptr_t)at + n);
    uintptr_t re = 0; int prot = PROT_READ | PROT_EXEC;
    RegionAt((uintptr_t)at, re, prot);
    if (mprotect((void*)a, e - a, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return false;
    memcpy(at, bytes, n);
    if (!(prot & PROT_WRITE)) mprotect((void*)a, e - a, prot);
    __builtin___clear_cache((char*)at, (char*)at + n);
    return true;
}
bool CodeOpen(void* at, size_t n) {
    MapChanged();
    uintptr_t a = (uintptr_t)at & ~(uintptr_t)4095, e = PageUp((uintptr_t)at + n);
    if (mprotect((void*)a, e - a, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) { SetErr(ErrFromErrno(errno)); return false; }
    return true;
}
void CodeFlush(void*, size_t) {}           // (x86: nothing to do)

// movable memory (GlobalAlloc): a movable block's handle is its record; a fixed block is its memory
struct GlobalRec { uint32_t magic; void* mem; uint32_t size, flags; int locks; };
static std::mutex s_globalMx;
static std::set<GlobalRec*> s_globals;
static std::map<void*, GlobalRec*> s_globalByMem;
void* GlobalMemAlloc(uint32_t flags, uint32_t size) {
    void* m = (flags & 0x40) ? calloc(1, size ? size : 1) : malloc(size ? size : 1);
    if (!m) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    if (!(flags & 2)) return m;                                   // GMEM_FIXED
    GlobalRec* r = new GlobalRec{ 0x474C4F42, m, size, flags, 0 };
    std::lock_guard<std::mutex> l(s_globalMx); s_globals.insert(r); s_globalByMem[m] = r;
    return r;
}
static GlobalRec* GRec(void* h) { std::lock_guard<std::mutex> l(s_globalMx); return s_globals.count((GlobalRec*)h) ? (GlobalRec*)h : nullptr; }
void* GlobalMemReAlloc(void* h, uint32_t size, uint32_t flags) {
    if (GlobalRec* r = GRec(h)) {
        if (flags & 0x80) return h;                                      // GMEM_MODIFY
        void* m = realloc(r->mem, size ? size : 1);
        if (!m) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
        if ((flags & 0x40) && size > r->size) memset((char*)m + r->size, 0, size - r->size);
        std::lock_guard<std::mutex> l(s_globalMx); s_globalByMem.erase(r->mem); r->mem = m; r->size = size; s_globalByMem[m] = r;
        return r;
    }
    if (flags & 0x80) return h;                                          // GMEM_MODIFY: (attributes only)
    size_t old = malloc_usable_size(h);
    if (!(flags & 2)) {                                                  // a fixed block may move only with GMEM_MOVEABLE
        if (size > old) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
        return h;
    }
    void* m = realloc(h, size ? size : 1);
    if (!m) { SetErr(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    if ((flags & 0x40) && size > old) memset((char*)m + old, 0, size - old);
    return m;
}
void* GlobalMemFree(void* h) {
    if (GlobalRec* r = GRec(h)) {
        std::lock_guard<std::mutex> l(s_globalMx); s_globals.erase(r); s_globalByMem.erase(r->mem); free(r->mem); r->magic = 0; delete r;
        return nullptr;
    }
    free(h);
    return nullptr;
}
void* GlobalMemLock(void* h) { if (GlobalRec* r = GRec(h)) { r->locks++; return r->mem; } return h; }
bool GlobalMemUnlock(void* h) { if (GlobalRec* r = GRec(h)) { if (r->locks > 0) r->locks--; return r->locks > 0; } return true; }
void* GlobalMemHandle(const void* p) { std::lock_guard<std::mutex> l(s_globalMx); auto it = s_globalByMem.find((void*)p); return it != s_globalByMem.end() ? (void*)it->second : (void*)p; }

// ------------------------------------------------------------------ system
static std::string s_cmdLine, s_programPath;
std::string CommandLine() { return s_cmdLine; }
std::string ProgramPath() { return s_programPath; }
std::string EnvironmentBlock() {
    std::string out;
    for (char** e = environ; e && *e; e++) { out += Utf8ToAnsi(*e); out.push_back('\0'); }
    out.push_back('\0');
    return out;
}
bool SetEnvironment(const std::string& name, const std::string* value) {
    std::string n = AnsiToUtf8(name);
    return value ? setenv(n.c_str(), AnsiToUtf8(*value).c_str(), 1) == 0 : unsetenv(n.c_str()) == 0;
}
void OneCpuOnly() {
    cpu_set_t set; CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) != 0) return;
    for (int i = 0; i < CPU_SETSIZE; i++) if (CPU_ISSET(i, &set)) { cpu_set_t one; CPU_ZERO(&one); CPU_SET(i, &one); sched_setaffinity(0, sizeof one, &one); break; }
}
uint32_t SystemVersion() { return 0x23F00206; }   // Windows' answer to a program without a manifest (6.2, build 9200)
[[noreturn]] void ExitNow(uint32_t code) { fflush(nullptr); _exit((int)code); }
void ProcessExit(uint32_t code) { ExitNow(code); }
int SystemMetric(int index) {
    switch (index) {
    case 0: case 1: case 16: case 17: case 78: case 79: {           // the screen
        if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);
        const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        if (!m) return index & 1 ? 480 : 640;
        return (index == 0 || index == 16 || index == 78) ? m->w : m->h;
    }
    case 2: case 3: case 20: case 21: return 17;   // scroll bars
    case 11: case 12: case 13: case 14: return 32; // icons, cursors
    case 19: return 1;                             // a mouse
    case 43: return 3;                             // its buttons
    case 49: case 50: return 16;                   // small icons
    case 80: return 1;                             // monitors
    default: return 0;                             // (window frames: the desktop's own, outside the window)
    }
}
// the window's outside is its inside: the desktop draws any frame around it
bool WindowRectForClient(int32_t[4], uint32_t, uint32_t, bool) { return true; }

// ------------------------------------------------------------------ settings files (as Windows' profile functions)
static std::string ReadAll(const std::string& win) {
    std::string out;
    FILE* f = StdioOpen(win, "rb");
    if (!f) return out;
    char buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}
static std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
struct IniLine { std::string raw, section, key, value; bool isSection = false, isKey = false; };
static std::vector<IniLine> ParseIni(const std::string& text) {
    std::vector<IniLine> lines;
    std::string sec;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find('\n', i); if (j == std::string::npos) j = text.size();
        IniLine L; L.raw = text.substr(i, j - i);
        if (!L.raw.empty() && L.raw.back() == '\r') L.raw.pop_back();
        std::string t = Trim(L.raw);
        if (!t.empty() && t[0] == '[') {
            size_t e = t.find(']');
            sec = Trim(t.substr(1, e == std::string::npos ? std::string::npos : e - 1));
            L.isSection = true; L.section = sec;
        } else if (!t.empty() && t[0] != ';') {
            size_t eq = t.find('=');
            L.section = sec;
            if (eq != std::string::npos) { L.isKey = true; L.key = Trim(t.substr(0, eq)); L.value = Trim(t.substr(eq + 1)); }
        } else L.section = sec;
        lines.push_back(L);
        i = j + 1;
    }
    return lines;
}
static std::mutex s_iniMx;
std::string IniGet(const std::string& file, const char* sec, const char* key, const char* def) {
    std::lock_guard<std::mutex> l(s_iniMx);
    for (auto& L : ParseIni(ReadAll(file))) {
        if (L.isKey && strcasecmp(L.section.c_str(), sec) == 0 && strcasecmp(L.key.c_str(), key) == 0) {
            std::string v = L.value;
            if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
            return v;
        }
    }
    return def ? def : "";
}
int IniGetInt(const std::string& file, const char* sec, const char* key, int def) {
    std::string v = IniGet(file, sec, key, nullptr);
    if (v.empty()) return def;
    // as GetPrivateProfileInt: a decimal number (or 0x...), up to the first character that is not part of it
    const char* p = v.c_str(); bool neg = false;
    if (*p == '-') { neg = true; p++; }
    long r = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) r = strtol(p + 2, nullptr, 16);
    else { while (isdigit((unsigned char)*p)) { r = r * 10 + (*p - '0'); p++; } }
    return (int)(neg ? -r : r);
}
std::string IniSection(const std::string& file, const char* section) {
    std::lock_guard<std::mutex> l(s_iniMx);
    std::string out;
    for (auto& L : ParseIni(ReadAll(file)))
        if (L.isKey && strcasecmp(L.section.c_str(), section) == 0) { out += L.key + "=" + L.value; out.push_back('\0'); }
    return out;
}
bool IniSet(const std::string& file, const char* sec, const char* key, const char* value) {
    std::lock_guard<std::mutex> l(s_iniMx);
    std::vector<IniLine> lines = ParseIni(ReadAll(file));
    int secAt = -1, keyAt = -1, lastInSec = -1;
    for (int i = 0; i < (int)lines.size(); i++) {
        auto& L = lines[i];
        if (L.isSection && secAt < 0 && strcasecmp(L.section.c_str(), sec) == 0) { secAt = i; lastInSec = i; continue; }
        if (secAt >= 0 && !L.isSection && strcasecmp(L.section.c_str(), sec) == 0 && L.section.size() == strlen(sec)) {
            if (!Trim(L.raw).empty()) lastInSec = i;
            if (L.isKey && keyAt < 0 && key && strcasecmp(L.key.c_str(), key) == 0) keyAt = i;
        }
        if (L.isSection && secAt >= 0 && i > secAt) break;
    }
    std::vector<std::string> out;
    for (auto& L : lines) out.push_back(L.raw);
    if (!key) {                                         // the whole section goes
        if (secAt < 0) return true;
        int end = secAt + 1;
        while (end < (int)lines.size() && !lines[end].isSection) end++;
        out.erase(out.begin() + secAt, out.begin() + end);
    } else if (!value) {                                // the key goes
        if (keyAt < 0) return true;
        out.erase(out.begin() + keyAt);
    } else if (keyAt >= 0) {
        out[keyAt] = std::string(key) + "=" + value;
    } else if (secAt >= 0) {
        out.insert(out.begin() + lastInSec + 1, std::string(key) + "=" + value);
    } else {
        if (!out.empty() && out.back().empty()) out.pop_back();
        out.push_back(std::string("[") + sec + "]");
        out.push_back(std::string(key) + "=" + value);
    }
    std::string text;
    for (auto& s : out) text += s + "\r\n";
    std::string n; int missing;
    if (!Resolve(file, n, missing) || missing == 2) { SetErr(ERROR_PATH_NOT_FOUND); return false; }
    std::string tmp = n + ".sherman-new";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { SetErr(ErrFromErrno(errno)); return false; }
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp.c_str(), n.c_str()) != 0) { unlink(tmp.c_str()); SetErr(ERROR_ACCESS_DENIED); return false; }
    return true;
}

// ------------------------------------------------------------------ window, input, text: SDL3's and Sherman's
uint16_t RegisterWindowClass(const void* wc) { return sdlw::RegisterWindowClass(wc); }
bool WindowShow(void* w, int how) { return sdlw::WindowShow(w, how); }
bool WindowUpdate(void* w) { return sdlw::WindowUpdate(w); }
void* WindowFocus(void* w) { return sdlw::WindowFocus(w); }
bool WindowDestroy(void* w) { return sdlw::WindowDestroy(w); }
long WindowLong(void* w, int index) { return sdlw::WindowLong(w, index); }
uint32_t SetWindowClassLong(void* w, int index, long v) { return sdlw::SetWindowClassLong(w, index, v); }
void* SetPointerShape(void* c) { return sdlw::SetPointerShape(c); }
void* PaintBegin(void* w, void* ps) { return sdlw::PaintBegin(w, ps); }
bool PaintEnd(void* w, const void* ps) { return sdlw::PaintEnd(w, ps); }
bool TranslateMessageKeys(const void* m) { return sdlw::TranslateMessageKeys(m); }
intptr_t DispatchWindowMessage(const void* m) { return sdlw::DispatchWindowMessage(m); }
intptr_t DefaultWindowProc(void* w, uint32_t msg, uintptr_t wp, intptr_t lp) { return sdlw::DefaultWindowProc(w, msg, wp, lp); }
void PostQuit(int code) { sdlw::PostQuit(code); }
bool WindowPost(void* w, uint32_t msg, uintptr_t wp, intptr_t lp) { return sdlw::WindowPost(w, msg, wp, lp); }
int MessageBoxText(void* owner, const char* text, const char* caption, uint32_t flags) {
    return sdlw::MessageBoxText(owner, text ? AnsiToUtf8(text).c_str() : nullptr, caption ? AnsiToUtf8(caption).c_str() : nullptr, flags);
}
void* DrawContextFor(void* w) { return textdraw::DrawContextFor(w); }
int DrawContextRelease(void* w, void* dc) { return textdraw::DrawContextRelease(w, dc); }
void* DrawContextLike(void* dc) { return textdraw::DrawContextLike(dc); }
bool DrawContextDelete(void* dc) { return textdraw::DrawContextDelete(dc); }
void* BitmapLike(void* dc, int w, int h) { return textdraw::BitmapLike(dc, w, h); }
void* BitmapWithBits(void* dc, const void* info, uint32_t usage, void** bits, void* section, uint32_t offset) { return textdraw::BitmapWithBits(dc, info, usage, bits, section, offset); }
int BitmapBits(void* dc, void* bmp, uint32_t start, uint32_t lines, void* bits, void* info, uint32_t usage) { return textdraw::BitmapBits(dc, bmp, start, lines, bits, info, usage); }
void* FontFrom(const void* lf) { return textdraw::FontFrom(lf); }
void* DrawSelect(void* dc, void* obj) { return textdraw::DrawSelect(dc, obj); }
bool DrawDelete(void* obj) { return textdraw::DrawDelete(obj); }
void DrawFlush() {}
uint32_t DrawBackColour(void* dc, uint32_t c) { return textdraw::DrawBackColour(dc, c); }
uint32_t DrawTextColour(void* dc, uint32_t c) { return textdraw::DrawTextColour(dc, c); }
int DrawTextIn(void* dc, const char* text, int count, void* rect, uint32_t format) { return textdraw::DrawTextIn(dc, text, count, rect, format); }
int DrawCaps(void* dc, int index) { return textdraw::DrawCaps(dc, index); }
uint32_t SystemPalette(void* dc, uint32_t start, uint32_t count, void* entries) { return textdraw::SystemPalette(dc, start, count, entries); }
void TextCompareWithWindows() {}
void KeysCompareWithWindows() {}
bool PointerPos(int32_t& x, int32_t& y) { return sdlw::PointerPos(x, y); }
bool PointerMove(int32_t x, int32_t y) { return sdlw::PointerMove(x, y); }
bool ClientToScreenPoint(void* w, int32_t& x, int32_t& y) { return sdlw::ClientToScreenPoint(w, x, y); }
bool ScreenToClientPoint(void* w, int32_t& x, int32_t& y) { return sdlw::ScreenToClientPoint(w, x, y); }
bool WindowClientRect(void* w, int32_t r[4]) { return sdlw::WindowClientRect(w, r); }
bool WindowScreenRect(void* w, int32_t r[4]) { return sdlw::WindowScreenRect(w, r); }
bool WindowPlace(void* w, void* after, int x, int y, int cx, int cy, uint32_t flags) { return sdlw::WindowPlace(w, after, x, y, cx, cy, flags); }
void* WindowForeground() { return sdlw::WindowForeground(); }
bool WindowExists(void* w) { return sdlw::WindowExists(w); }
bool WindowIsOurs(void* w) { return sdlw::WindowIsOurs(w); }
bool WindowOfThisThread(void* w) { return sdlw::WindowOfThisThread(w); }
bool WindowTitleSet(void* w, const char* t) { return sdlw::WindowTitleSet(w, t ? AnsiToUtf8(t).c_str() : nullptr); }
bool RunningOnWine() { return false; }
bool WindowMonitor(void* w, int32_t mon[4], int32_t work[4]) { return sdlw::WindowMonitor(w, mon, work); }
bool MessagePeek(void* m, void* w, uint32_t a, uint32_t b, uint32_t f) { return sdlw::MessagePeek(m, w, a, b, f); }
intptr_t MessageSend(void* w, uint32_t m, uintptr_t wp, intptr_t lp) { return sdlw::MessageSend(w, m, wp, lp); }
void* WindowProcReplace(void* w, void* proc) { return sdlw::WindowProcReplace(w, proc); }
intptr_t WindowProcCall(void* proc, void* w, uint32_t m, uintptr_t wp, intptr_t lp) { return sdlw::WindowProcCall(proc, w, m, wp, lp); }
uint32_t KeyScanCode(uint32_t vk) { return sdlw::KeyScanCode(vk); }
uint32_t KeyVirtualFromScan(uint32_t scan, bool ext) { return sdlw::KeyVirtualFromScan(scan, ext); }
bool KeyNameText(uint32_t scan, bool ext, char* buf, int size) { return sdlw::KeyNameText(scan, ext, buf, size); }
void DisplayModes(std::vector<std::pair<int, int>>& sizes) { sdlw::DisplayModes(sizes); }
bool RawMouseRegister(void* w) { return sdlw::RawMouseRegister(w); }
bool RawMouseRead(intptr_t lp, int32_t& dx, int32_t& dy) { return sdlw::RawMouseRead(lp, dx, dy); }
bool PointerLock(void* w, bool on) { return sdlw::PointerLock(w, on); }
bool ScreenKeyboard(void* w, bool show, int x, int y, int cx, int cy) { return sdlw::ScreenKeyboard(w, show, x, y, cx, cy); }
bool RawMouseTestFeed(int dx, int dy) { return sdlw::RawMouseTestFeed(dx, dy); }
bool PadRead(int slot, PadState& s) { return sdlw::PadRead(slot, s); }
void PadVibrate(int slot, float low, float high) { sdlw::PadVibrate(slot, low, high); }
bool PadTestFeed(const PadState& t) { return sdlw::PadTestFeed(t); }
uint16_t RegisterWindowClassPlain(const void* wc) { return sdlw::RegisterWindowClassPlain(wc); }
bool UnregisterWindowClass(const char* name, void* inst) { return sdlw::UnregisterWindowClass(name, inst); }
void* WindowCreatePlain(uint32_t ex, const char* cls, const char* name, uint32_t style, int x, int y, int w, int h,
                        void* parent, void* menu, void* inst, void* param) { return sdlw::WindowCreatePlain(ex, cls, name, style, x, y, w, h, parent, menu, inst, param); }
long WindowLongSet(void* w, int index, long value) { return sdlw::WindowLongSet(w, index, value); }
void DpiAware() {}

// icons and cursors: the window's icon is the desktop's business and Sherman draws the game's
// pointer itself, so these are handles to hand back and nothing more
static char s_iconHandle, s_cursorHandle, s_imageHandle;
void* ProgramModule() { return (void*)(uintptr_t)0x400000; }
void* IconLoad(void*, const char*) { return &s_iconHandle; }
void* CursorLoad(void*, const char*) { return &s_cursorHandle; }
void* ImageLoad(void*, const char*, uint32_t, int, int, uint32_t) { return &s_imageHandle; }
bool ResourceData(const char*, int, const void*& data, uint32_t& size) { data = nullptr; size = 0; return false; }
void* LibraryLoadAsData(const std::string&) { return nullptr; }

// ------------------------------------------------------------------ libraries
// FFmpeg's Windows names ("dir\avcodec-61.dll") become Linux's ("dir/libavcodec.so.61", then the
// system's); nothing else the game might ask for (Windows' own libraries) exists here
static std::string SoName(const std::string& dll) {
    std::string base = dll;
    size_t s = base.find_last_of("\\/");
    std::string dir = s == std::string::npos ? "" : base.substr(0, s + 1);
    base = s == std::string::npos ? base : base.substr(s + 1);
    if (base.size() < 5 || strcasecmp(base.c_str() + base.size() - 4, ".dll") != 0) return "";
    base.resize(base.size() - 4);
    size_t dash = base.rfind('-');
    if (dash == std::string::npos || dash + 1 >= base.size() || !isdigit((unsigned char)base[dash + 1])) return "";
    return dir + "lib" + base.substr(0, dash) + ".so." + base.substr(dash + 1);
}
void* LibraryLoad(const char* n) {
    if (!n) return nullptr;
    std::string so = SoName(n);
    if (so.empty()) { SetErr(126); return nullptr; }          // ERROR_MOD_NOT_FOUND
    void* h = nullptr;
    if (so.find_first_of("\\/") != std::string::npos) h = dlopen(Native(so).c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { size_t s = so.find_last_of("\\/"); h = dlopen((s == std::string::npos ? so : so.substr(s + 1)).c_str(), RTLD_NOW | RTLD_LOCAL); }
    if (!h) SetErr(126);
    return h;
}
void* LibrarySymbol(void* l, const char* n) {
    if (!l || !n || (uintptr_t)n < 0x10000) { SetErr(127); return nullptr; }   // ERROR_PROC_NOT_FOUND
    void* f = dlsym(l, n);
    if (!f) SetErr(127);
    return f;
}
bool LibraryFree(void* l) { return l && dlclose(l) == 0; }
void* ModuleFind(const char* n) { if (!n) return ProgramModule(); SetErr(126); return nullptr; }
uint32_t ModuleFileName(void* m, char* buf, uint32_t size) {
    std::string p;
    if (!m || m == ProgramModule()) p = s_programPath;
    else { link_map* lm = nullptr; if (dlinfo(m, RTLD_DI_LINKMAP, &lm) == 0 && lm && lm->l_name) p = ToWindows(lm->l_name); }
    if (!size) return 0;
    uint32_t n = (uint32_t)std::min(p.size(), (size_t)size - 1);
    memcpy(buf, p.data(), n); buf[n] = 0;
    return n;
}
std::string ModuleAt(uint32_t address, uint32_t& base) {
    if (address >= 0x400000 && address < 0x956000) { base = 0x400000; return s_programPath; }
    Dl_info i;
    if (dladdr((void*)(uintptr_t)address, &i) && i.dli_fname) { base = (uint32_t)(uintptr_t)i.dli_fbase; return ToWindows(i.dli_fname); }
    base = 0; return "?";
}

// ------------------------------------------------------------------ errors, folders, the rest of the system
uint32_t LastError() { return t_lastError; }
void LastErrorSet(uint32_t code) { t_lastError = code; }
uint32_t ErrorText(uint32_t f, const void*, uint32_t code, uint32_t, char* buf, uint32_t size, void*) {
    char text[128];
    snprintf(text, sizeof text, "Error %u.\r\n", code);
    uint32_t n = (uint32_t)strlen(text);
    if (f & 0x100) {                                  // FORMAT_MESSAGE_ALLOCATE_BUFFER
        char* m = (char*)malloc(n + 1); if (!m) return 0;
        memcpy(m, text, n + 1); *(char**)buf = m; return n;
    }
    if (!buf || size <= n) { SetErr(122); return 0; }   // ERROR_INSUFFICIENT_BUFFER
    memcpy(buf, text, n + 1);
    return n;
}
static std::string s_windowsDir;
// the temporary folder: the TEMP in Sherman's "Windows folder" (inside Sherman's own folder)
std::string TempFolder() { return ToWindows(s_windowsDir + "/TEMP") + "\\"; }
static uint32_t CopyOut(const std::string& s, char* buf, uint32_t size) {
    if (s.size() + 1 > size) return (uint32_t)s.size() + 1;
    memcpy(buf, s.c_str(), s.size() + 1);
    return (uint32_t)s.size();
}
// the "Windows folder" (with its TEMP, where the game keeps its temporary files) and its "system
// folder": Sherman's own, the folder "windows" in Sherman's folder, made at start-up (everything
// Sherman writes stays in its folder). Both exist and are empty as on a Windows of today: the
// voice codec looks in the system folder and then the Windows folder for its plug-ins, and
// gameapi_libs.cpp finds them in the game's. The graphics drivers' shader caches go there too.
static void WindowsDirStart(const std::string& programDir) {
    std::string d = programDir + "windows";
    mkdir(d.c_str(), 0755);
    mkdir((d + "/system32").c_str(), 0755);
    mkdir((d + "/TEMP").c_str(), 0755);
    struct stat st;
    if (stat((d + "/TEMP").c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {       // (a folder Sherman cannot write to)
        const char* t = getenv("TMPDIR");
        d = std::string(t && *t ? t : "/tmp") + "/sherman-windows";
        mkdir(d.c_str(), 0755); mkdir((d + "/system32").c_str(), 0755); mkdir((d + "/TEMP").c_str(), 0755);
    }
    s_windowsDir = d;
    mkdir((d + "/cache").c_str(), 0755);
    setenv("MESA_SHADER_CACHE_DIR", (d + "/cache/mesa").c_str(), 0);        // (Mesa: AMD, Intel, the Steam Deck)
    setenv("__GL_SHADER_DISK_CACHE_PATH", (d + "/cache").c_str(), 0);       // (NVIDIA's)
}
uint32_t WindowsFolder(char* buf, uint32_t size) { return CopyOut(ToWindows(s_windowsDir), buf, size); }
uint32_t SystemFolder(char* buf, uint32_t size) { return CopyOut(ToWindows(s_windowsDir) + "\\system32", buf, size); }
static uint32_t s_errorMode = 0;
uint32_t ErrorModeSet(uint32_t mode) { uint32_t o = s_errorMode; s_errorMode = mode; return o; }
void SystemInfo(void* info) {
    struct SI { uint16_t arch, reserved; uint32_t pageSize; uint32_t minAddr, maxAddr; uint32_t mask, count, type, granularity; uint16_t level, revision; };
    static_assert(sizeof(SI) == 36, "SYSTEM_INFO");
    SI* s = (SI*)info;
    long n = sysconf(_SC_NPROCESSORS_ONLN); if (n < 1) n = 1; if (n > 32) n = 32;
    *s = SI{ 0, 0, 4096, 0x10000, 0x7FFEFFFF, n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1, (uint32_t)n, 586, 0x10000, 6, 0 };
}
int LocaleInfo(uint32_t, uint32_t type, void* buf, int size, bool wide) {
    // United States English, as the game's C runtime asks for it
    static const char* days[7] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
    static const char* months[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    char tmp[64]; const char* v = nullptr;
    type &= ~0x80000000u;                              // LOCALE_NOUSEROVERRIDE
    switch (type) {
    case 0x1: v = "0409"; break; case 0x2: v = "English (United States)"; break; case 0x3: v = "ENU"; break;
    case 0x5: v = "1"; break; case 0x6: v = "United States"; break; case 0x7: v = "USA"; break;
    case 0x9: v = "0409"; break; case 0xA: v = "1"; break; case 0xB: v = "437"; break; case 0x1004: v = "1252"; break;
    case 0xC: v = ","; break; case 0xD: v = "1"; break;
    case 0xE: v = "."; break; case 0xF: v = ","; break; case 0x10: v = "3;0"; break; case 0x11: v = "2"; break; case 0x12: v = "1"; break;
    case 0x14: v = "$"; break; case 0x15: v = "USD"; break; case 0x16: v = "."; break; case 0x17: v = ","; break; case 0x18: v = "3;0"; break;
    case 0x19: v = "2"; break; case 0x1A: v = "2"; break; case 0x1B: v = "0"; break; case 0x1C: v = "0"; break;
    case 0x1D: v = "/"; break; case 0x1E: v = ":"; break; case 0x1F: v = "M/d/yyyy"; break; case 0x20: v = "dddd, MMMM d, yyyy"; break;
    case 0x21: v = "0"; break; case 0x22: v = "0"; break; case 0x23: v = "0"; break; case 0x24: v = "1"; break; case 0x25: v = "0"; break; case 0x26: v = "0"; break;
    case 0x28: v = "AM"; break; case 0x29: v = "PM"; break;
    case 0x50: v = ""; break; case 0x51: v = "-"; break; case 0x52: v = "3"; break; case 0x53: v = "0"; break;
    case 0x54: v = "1"; break; case 0x55: v = "0"; break; case 0x56: v = "1"; break; case 0x57: v = "0"; break;
    case 0x1001: v = "English"; break; case 0x1002: v = "United States"; break; case 0x1003: v = "h:mm:ss tt"; break;
    case 0x100C: v = "0"; break; case 0x100D: v = "6"; break;
    default:
        if (type >= 0x2A && type <= 0x30) v = days[type - 0x2A];
        else if (type >= 0x31 && type <= 0x37) { snprintf(tmp, sizeof tmp, "%.3s", days[type - 0x31]); v = tmp; }
        else if (type >= 0x38 && type <= 0x43) v = months[type - 0x38];
        else if (type >= 0x44 && type <= 0x4F) { snprintf(tmp, sizeof tmp, "%.3s", months[type - 0x44]); v = tmp; }
        break;
    }
    if (!v) { SetErr(ERROR_INVALID_PARAMETER); return 0; }
    int n = (int)strlen(v) + 1;
    if (size == 0) return n;
    if (size < n) { SetErr(122); return 0; }
    if (wide) for (int i = 0; i < n; i++) ((WCHAR*)buf)[i] = (WCHAR)(unsigned char)v[i];
    else memcpy(buf, v, (size_t)n);
    return n;
}
// thread slots (TlsAlloc): Windows' 1088
static const uint32_t kTlsSlots = 1088;
static std::mutex s_tlsMx;
static bool s_tlsUsed[kTlsSlots];
static thread_local void* t_tls[kTlsSlots];
uint32_t TlsSlotAlloc() {
    std::lock_guard<std::mutex> l(s_tlsMx);
    for (uint32_t i = 0; i < kTlsSlots; i++) if (!s_tlsUsed[i]) { s_tlsUsed[i] = true; return i; }
    SetErr(18);
    return 0xFFFFFFFFu;
}
bool TlsSlotFree(uint32_t s) { std::lock_guard<std::mutex> l(s_tlsMx); if (s >= kTlsSlots || !s_tlsUsed[s]) { SetErr(ERROR_INVALID_PARAMETER); return false; } s_tlsUsed[s] = false; return true; }
bool TlsSlotSet(uint32_t s, void* v) { if (s >= kTlsSlots) { SetErr(ERROR_INVALID_PARAMETER); return false; } t_tls[s] = v; return true; }
void* TlsSlotGet(uint32_t s) { if (s >= kTlsSlots) { SetErr(ERROR_INVALID_PARAMETER); return nullptr; } SetErr(0); return t_tls[s]; }

// handles of the system's own: the game has none here (its files, finds, events and threads are Sherman's)
bool SysRead(void*, void*, uint32_t, uint32_t* got, void*) { if (got) *got = 0; SetErr(ERROR_INVALID_HANDLE); return false; }
bool SysWrite(void*, const void*, uint32_t, uint32_t* put, void*) { if (put) *put = 0; SetErr(ERROR_INVALID_HANDLE); return false; }
uint32_t SysSeek(void*, int32_t, int32_t*, uint32_t) { SetErr(ERROR_INVALID_HANDLE); return 0xFFFFFFFFu; }
uint32_t SysSize(void*, uint32_t*) { SetErr(ERROR_INVALID_HANDLE); return 0xFFFFFFFFu; }
uint32_t SysFileType(void*) { return 0; }        // FILE_TYPE_UNKNOWN
bool SysFlush(void*) { SetErr(ERROR_INVALID_HANDLE); return false; }
bool SysTruncate(void*) { SetErr(ERROR_INVALID_HANDLE); return false; }
bool SysClose(void* h) {
    if (IsWaitable(h) && ((Waitable*)h)->kind == kSemaphore) { ((Waitable*)h)->kind = 0; delete (Waitable*)h; return true; }
    if (IsWaitable(h)) return true;              // (a thread: its record stays)
    SetErr(ERROR_INVALID_HANDLE); return false;
}
bool SysFindNext(void*, void*) { SetErr(ERROR_INVALID_HANDLE); return false; }
bool SysFindClose(void*) { SetErr(ERROR_INVALID_HANDLE); return false; }
bool ProcessStart(const char* app, char* cmd, void*, void*, bool, uint32_t, void*, const char*, void*, void*) {
    Log("platform: the game asked to start %s: not on Linux", cmd ? cmd : app ? app : "(null)");
    SetErr(ERROR_FILE_NOT_FOUND);
    return false;
}
void RaiseError(uint32_t code, uint32_t f, uint32_t n, const uintptr_t* args) { RaiseGameException(code, f, n, args); }
void* CrashHandlerSet(void* fn) { return TopFilterSet(fn); }
long CrashHandlerDefault(void*) { return 1; }    // EXCEPTION_EXECUTE_HANDLER: the program ends
void* UnwindEntry() { return UnwindFunction(); }
void CrashWatch(void (*fn)(const CrashInfo&)) { CrashWatchSet(fn); }
bool VolumeInfo(const char* root, char* name, uint32_t ns, uint32_t* serial, uint32_t* mc, uint32_t* f, char* fs, uint32_t fss) {
    std::string n; int m;
    struct statvfs v;
    if (!Resolve(root ? root : "\\", n, m) || m || statvfs(n.c_str(), &v) != 0) { SetErr(ERROR_PATH_NOT_FOUND); return false; }
    if (name && ns) name[0] = 0;
    if (serial) *serial = (uint32_t)v.f_fsid;
    if (mc) *mc = 255;
    if (f) *f = 0x3;                               // FILE_CASE_SENSITIVE_SEARCH | FILE_CASE_PRESERVED_NAMES
    if (fs && fss) { snprintf(fs, fss, "NTFS"); }
    return true;
}
bool Beep(uint32_t) { return true; }
long ComStart(void*) { return 0; }
long ComCreate(const void*, void*, uint32_t, const void*, void** out) { if (out) *out = nullptr; return (long)0x80040154; }   // REGDB_E_CLASSNOTREG
void ComStop() {}

// the codec's own wave devices: none (the game does its own recording and playback)
uint32_t WaveOpen(bool, void** dev, uint32_t, const void*, uintptr_t, uintptr_t, uint32_t) { if (dev) *dev = nullptr; return 6; }   // MMSYSERR_NODRIVER
uint32_t WaveClose(bool, void*) { return 5; }   // MMSYSERR_INVALHANDLE
uint32_t WaveHeader(bool, void*, void*, uint32_t, int) { return 5; }
uint32_t WaveControl(bool, void*, int) { return 5; }

// ------------------------------------------------------------------ sound: SDL3's default output
void AudioThreadBegin() {}
void AudioThreadEnd() {}
int AudioDeviceRun(AudioFill fill, const std::atomic<bool>* stop) {
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) { Log("sound: SDL audio could not start: %s", SDL_GetError()); return 0; }
    SDL_AudioSpec want = { SDL_AUDIO_F32, 2, 48000 };
    SDL_AudioSpec dev; int devFrames = 0;
    bool haveDev = SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, &devFrames);
    if (haveDev && dev.freq > 0) want.freq = dev.freq;
    // surround ([Audio] Speakers=Surround, an output of 4, 6 or 8 channels or more): the mix in SDL's
    // layout for that many (4: FL FR BL BR; 6: FL FR FC LFE BL BR; 8: FL FR FC LFE BL BR SL SR)
    const int speakersSetting = g_cfg.speakers;
    int devCh = haveDev ? dev.channels : 2;
    if (speakersSetting == 0) want.channels = devCh >= 8 ? 8 : devCh >= 6 ? 6 : devCh >= 4 ? 4 : 2;
    const uint32_t mask = want.channels == 4 ? 0x33 : want.channels == 6 ? 0x3F : want.channels == 8 ? 0x63F : 0x3;
    SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (!s) { Log("sound: no output device: %s", SDL_GetError()); return 0; }
    Log("sound: Sherman's mixer -> SDL3 (%s), %d Hz, %s", SDL_GetCurrentAudioDriver(), want.freq,
        want.channels > 2 ? (want.channels == 4 ? "4 speakers (surround)" : want.channels == 6 ? "5.1 (surround)" : "7.1 (surround)")
        : devCh > 2 ? "stereo ([Audio] Speakers=Stereo)" : "stereo");
    SDL_ResumeAudioStreamDevice(s);
    const int nch = want.channels;
    const int block = want.freq / 100;                 // 10 ms a block, kept 30 ms ahead
    const int ahead = block * 3 * nch * (int)sizeof(float);
    std::vector<float> mix((size_t)block * nch);
    while (!*stop) {
        if (g_cfg.speakers != speakersSetting) { Log("sound: SPEAKERS changed: the output opened again"); SDL_DestroyAudioStream(s); return 1; }
        int queued = SDL_GetAudioStreamQueued(s);
        if (queued < 0) { Log("sound: output device lost"); SDL_DestroyAudioStream(s); return 1; }
        if (queued >= ahead) { SleepMs(2); continue; }
        fill(mix.data(), block, want.freq, nch, mask);
        for (float& v : mix) v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
        SDL_PutAudioStreamData(s, mix.data(), (int)(mix.size() * sizeof(float)));
    }
    SDL_DestroyAudioStream(s);
    return 2;
}

// ------------------------------------------------------------------ networking (Winsock 1.1 on BSD sockets)
static thread_local int t_netError = 0;
static int NetErr(int e) {
    switch (e) {
    case EWOULDBLOCK: return 10035; case EINPROGRESS: return 10036; case EALREADY: return 10037; case ENOTSOCK: return 10038;
    case EDESTADDRREQ: return 10039; case EMSGSIZE: return 10040; case EPROTOTYPE: return 10041; case ENOPROTOOPT: return 10042;
    case EPROTONOSUPPORT: return 10043; case EOPNOTSUPP: return 10045; case EAFNOSUPPORT: return 10047; case EADDRINUSE: return 10048;
    case EADDRNOTAVAIL: return 10049; case ENETDOWN: return 10050; case ENETUNREACH: return 10051; case ECONNABORTED: return 10053;
    case ECONNRESET: return 10054; case ENOBUFS: return 10055; case EISCONN: return 10056; case ENOTCONN: return 10057;
    case ETIMEDOUT: return 10060; case ECONNREFUSED: return 10061; case EHOSTUNREACH: return 10065; case EBADF: return 10038;
    case EINVAL: return 10022; case EACCES: return 10013; case EINTR: return 10004; case EFAULT: return 10014; case EMFILE: return 10024;
    default: return 10022;
    }
}
template <class T> static T NetResult(T r) { if (r == (T)-1) t_netError = NetErr(errno); return r; }
static bool s_netStarted = false;
int NetStartup(uint16_t v, void* d) {
    struct WSAData { uint16_t version, highVersion; char description[257], status[129]; uint16_t maxSockets, maxUdp; char* vendor; };
    static_assert(sizeof(WSAData) == 400, "WSADATA");
    if (d) {
        WSAData* w = (WSAData*)d; memset(w, 0, sizeof *w);
        w->version = v < 0x0101 ? v : 0x0101; w->highVersion = 0x0202;
        snprintf(w->description, sizeof w->description, "Sherman sockets");
        snprintf(w->status, sizeof w->status, "Running");
        w->maxSockets = 32767; w->maxUdp = 65467;
    }
    s_netStarted = true;
    return 0;
}
int NetCleanup() { s_netStarted = false; return 0; }
int NetLastError() { return t_netError; }
uintptr_t NetSocket(int f, int t, int p) { int s = socket(f, t | SOCK_CLOEXEC, p); if (s < 0) { t_netError = NetErr(errno); return (uintptr_t)~0u; } return (uintptr_t)s; }
// A UDP socket bound to one of this computer's addresses (the game binds its game sockets to
// its own address: NetHostByName) receives broadcasts on Windows, not on Linux; a host's
// announcements to everyone on the network (its game in the Multiplayer screen's list) were
// missed. So such a socket is bound to any address, at the same port, and still says it is at
// the one the game gave (NetSockName).
static std::mutex s_udpMx;
static std::map<int, uint32_t> s_udpAt;               // socket -> the address the game bound it to
int NetClose(uintptr_t s) { { std::lock_guard<std::mutex> l(s_udpMx); s_udpAt.erase((int)s); } return NetResult(close((int)s)); }
int NetBind(uintptr_t s, const void* a, int l) {
    if (a && l >= (int)sizeof(sockaddr_in) && ((const sockaddr_in*)a)->sin_family == AF_INET) {
        sockaddr_in in = *(const sockaddr_in*)a;
        uint32_t host = ntohl(in.sin_addr.s_addr);
        int type = 0; socklen_t tl = sizeof type;
        if (host != INADDR_ANY && (host >> 24) != 127 && host != INADDR_BROADCAST &&
            getsockopt((int)s, SOL_SOCKET, SO_TYPE, &type, &tl) == 0 && type == SOCK_DGRAM) {
            uint32_t wanted = in.sin_addr.s_addr;
            in.sin_addr.s_addr = htonl(INADDR_ANY);
            int r = bind((int)s, (const sockaddr*)&in, sizeof in);
            if (r == 0) { std::lock_guard<std::mutex> g(s_udpMx); s_udpAt[(int)s] = wanted; return 0; }
            // (fall back to the address as given)
        }
    }
    return NetResult(bind((int)s, (const sockaddr*)a, (socklen_t)l));
}
int NetListen(uintptr_t s, int b) { return NetResult(listen((int)s, b)); }
uintptr_t NetAccept(uintptr_t s, void* a, int* l) {
    socklen_t sl = l ? (socklen_t)*l : 0;
    // (Winsock: the new socket is non-blocking if the listening one is, as the game expects;
    // Linux's accept doesn't carry that over, and a blocking one would stop the game in recv)
    int fl = fcntl((int)s, F_GETFL);
    int r = accept4((int)s, (sockaddr*)a, l ? &sl : nullptr, SOCK_CLOEXEC | (fl >= 0 && (fl & O_NONBLOCK) ? SOCK_NONBLOCK : 0));
    if (r < 0) { t_netError = NetErr(errno); return (uintptr_t)~0u; }
    if (l) *l = (int)sl;
    return (uintptr_t)r;
}
// (a connection that is under way on a non-blocking socket: Linux says EINPROGRESS, Winsock
// WSAEWOULDBLOCK, the only one the game takes as "under way"; Winsock's own WSAEINPROGRESS is
// something else, which the game takes as a failure)
int NetConnect(uintptr_t s, const void* a, int l) {
    int r = connect((int)s, (const sockaddr*)a, (socklen_t)l);
    if (r < 0) t_netError = errno == EINPROGRESS ? 10035 : NetErr(errno);
    return r;
}
int NetSend(uintptr_t s, const char* b, int l, int f) { return NetResult((int)send((int)s, b, (size_t)l, (f & 3) | MSG_NOSIGNAL)); }
int NetRecv(uintptr_t s, char* b, int l, int f) { return NetResult((int)recv((int)s, b, (size_t)l, f & 3)); }
int NetSendTo(uintptr_t s, const char* b, int l, int f, const void* to, int tl) { return NetResult((int)sendto((int)s, b, (size_t)l, (f & 3) | MSG_NOSIGNAL, (const sockaddr*)to, (socklen_t)tl)); }
int NetRecvFrom(uintptr_t s, char* b, int l, int f, void* from, int* fl) {
    socklen_t sl = fl ? (socklen_t)*fl : 0;
    int r = (int)recvfrom((int)s, b, (size_t)l, f & 3, (sockaddr*)from, fl ? &sl : nullptr);
    if (r < 0) { t_netError = NetErr(errno); return -1; }
    if (fl) *fl = (int)sl;
    return r;
}
int NetSetOption(uintptr_t s, int lv, int n, const char* v, int l) {
    // Winsock's option numbers to Linux's
    if (lv == 0xFFFF) {                                // SOL_SOCKET
        int ln = n == 0x0004 ? SO_REUSEADDR : n == 0x0020 ? SO_BROADCAST : n == 0x1001 ? SO_SNDBUF : n == 0x1002 ? SO_RCVBUF
               : n == 0x0008 ? SO_KEEPALIVE : n == 0x0080 ? SO_LINGER : n == 0x0010 ? SO_DONTROUTE : n == 0x0100 ? SO_OOBINLINE : -1;
        if (ln < 0) { t_netError = 10042; return -1; }
        if (ln == SO_LINGER && l >= 4) { struct linger lg = { ((const uint16_t*)v)[0], ((const uint16_t*)v)[1] }; return NetResult(setsockopt((int)s, SOL_SOCKET, ln, &lg, sizeof lg)); }
        int iv = l >= 4 ? *(const int*)v : l >= 1 ? (unsigned char)*v : 0;
        return NetResult(setsockopt((int)s, SOL_SOCKET, ln, &iv, sizeof iv));
    }
    if (lv == IPPROTO_TCP && n == 1) { int iv = l >= 4 ? *(const int*)v : (unsigned char)*v; return NetResult(setsockopt((int)s, IPPROTO_TCP, TCP_NODELAY, &iv, sizeof iv)); }
    if (lv == IPPROTO_IP) {
        int ln = n == 4 ? IP_TTL : n == 9 ? IP_MULTICAST_IF : n == 10 ? IP_MULTICAST_TTL : n == 11 ? IP_MULTICAST_LOOP : n == 12 ? IP_ADD_MEMBERSHIP : n == 13 ? IP_DROP_MEMBERSHIP : -1;
        if (ln < 0) { t_netError = 10042; return -1; }
        return NetResult(setsockopt((int)s, IPPROTO_IP, ln, v, (socklen_t)l));
    }
    t_netError = 10042; return -1;
}
int NetIoctl(uintptr_t s, long c, unsigned long* a) {
    if ((uint32_t)c == 0x8004667Eu) {                  // FIONBIO
        int fl = fcntl((int)s, F_GETFL);
        if (fl < 0) { t_netError = NetErr(errno); return -1; }
        return NetResult(fcntl((int)s, F_SETFL, a && *a ? fl | O_NONBLOCK : fl & ~O_NONBLOCK));
    }
    if ((uint32_t)c == 0x4004667Fu) { int n = 0; int r = NetResult(ioctl((int)s, FIONREAD, &n)); if (r == 0 && a) *a = (unsigned long)n; return r; }   // FIONREAD
    t_netError = 10045; return -1;
}
int NetPeerName(uintptr_t s, void* a, int* l) { socklen_t sl = (socklen_t)*l; int r = NetResult(getpeername((int)s, (sockaddr*)a, &sl)); *l = (int)sl; return r; }
int NetSockName(uintptr_t s, void* a, int* l) {
    socklen_t sl = (socklen_t)*l; int r = NetResult(getsockname((int)s, (sockaddr*)a, &sl)); *l = (int)sl;
    if (r == 0 && sl >= sizeof(sockaddr_in) && ((sockaddr_in*)a)->sin_addr.s_addr == htonl(INADDR_ANY)) {
        std::lock_guard<std::mutex> g(s_udpMx);
        auto it = s_udpAt.find((int)s);
        if (it != s_udpAt.end()) ((sockaddr_in*)a)->sin_addr.s_addr = it->second;
    }
    return r;
}
int NetHostName(char* n, int l) { return NetResult(gethostname(n, (size_t)l)); }
// Winsock's hostent has 16-bit type and length fields: copied into one of those, per thread
struct WinHostent { char* name; char** aliases; int16_t type, length; char** addrs; };
static void* WinHost(hostent* h) {
    static thread_local WinHostent w; static thread_local char name[256]; static thread_local char* none[1];
    static thread_local char addrs[16][16]; static thread_local char* list[17];
    if (!h) { t_netError = 11001; return nullptr; }      // WSAHOST_NOT_FOUND
    snprintf(name, sizeof name, "%s", h->h_name ? h->h_name : "");
    int i = 0;
    for (; h->h_addr_list && h->h_addr_list[i] && i < 16; i++) { memcpy(addrs[i], h->h_addr_list[i], std::min(h->h_length, 16)); list[i] = addrs[i]; }
    list[i] = nullptr; none[0] = nullptr;
    w.name = name; w.aliases = none; w.type = (int16_t)h->h_addrtype; w.length = (int16_t)h->h_length; w.addrs = list;
    return &w;
}
// This computer's own name: Windows gives the addresses of its network connections (the game
// binds its server and its game sockets to the first of them), Linux usually 127.0.0.1 or
// 127.0.1.1 (/etc/hosts), which no other computer can reach. So for that name Sherman gives the
// IPv4 addresses of the connections that are up, the one with the default route first, and
// 127.0.0.1 only if there is none.
static void* OwnHost(const char* n) {
    static thread_local hostent h; static thread_local char name[256]; static thread_local char addrs[16][4]; static thread_local char* list[17];
    char defIf[IFNAMSIZ] = "";
    if (FILE* f = fopen("/proc/net/route", "r")) {     // the default route's connection
        char line[256], ifn[64]; unsigned long dest, gw, flags;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "%63s %lx %lx %lx", ifn, &dest, &gw, &flags) == 4 && dest == 0 && (flags & 1)) { snprintf(defIf, sizeof defIf, "%.15s", ifn); break; }
        fclose(f);
    }
    int count = 0;
    ifaddrs* ifs = nullptr;
    if (getifaddrs(&ifs) == 0) {
        for (int pass = 0; pass < 2; pass++)
            for (ifaddrs* i = ifs; i && count < 16; i = i->ifa_next) {
                if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
                if ((pass == 0) != (defIf[0] && !strcmp(i->ifa_name, defIf))) continue;
                memcpy(addrs[count], &((sockaddr_in*)i->ifa_addr)->sin_addr, 4); list[count] = addrs[count]; count++;
            }
        freeifaddrs(ifs);
    }
    if (count == 0) { uint32_t lo = htonl(INADDR_LOOPBACK); memcpy(addrs[0], &lo, 4); list[0] = addrs[0]; count = 1; }
    list[count] = nullptr;
    snprintf(name, sizeof name, "%s", n);
    h.h_name = name; h.h_aliases = nullptr; h.h_addrtype = AF_INET; h.h_length = 4; h.h_addr_list = list;
    static bool logged = false;
    if (!logged) {
        logged = true;
        char t[16 * 20] = ""; size_t o = 0;
        for (int k = 0; k < count && o < sizeof t; k++) { const uint8_t* b = (const uint8_t*)addrs[k]; o += (size_t)snprintf(t + o, sizeof t - o, "%s%u.%u.%u.%u", k ? ", " : "", b[0], b[1], b[2], b[3]); }
        Log("network: this computer's addresses (for its name \"%s\"): %s", n, t);
    }
    return &h;
}
void* NetHostByName(const char* n) {
    char own[256] = "";
    if (n && gethostname(own, sizeof own) == 0 && own[0] && !strcasecmp(n, own)) return WinHost((hostent*)OwnHost(n));
    return WinHost(gethostbyname(n));
}
void* NetHostByAddr(const char* a, int l, int t) { return WinHost(gethostbyaddr(a, (socklen_t)l, t)); }
uint32_t NetParseAddress(const char* t) { return inet_addr(t); }
char* NetAddressText(uint32_t a) { in_addr ia; ia.s_addr = a; return inet_ntoa(ia); }

// ------------------------------------------------------------------ start-up
// The upper 2 GB of addresses are kept out of use, as Windows keeps them from a program that
// does not say it can take them (the game and Sherman.exe do not): nothing of the game's ever
// gets an address with the top bit set, which its code may take for a negative number.
static void KeepUpperHalfFree() {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return;
    std::vector<std::pair<unsigned long, unsigned long>> used;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi;
        if (sscanf(line, "%lx-%lx", &lo, &hi) == 2) used.push_back({ lo, hi });
        if (strstr(line, "[stack]")) used.back().first = lo > (64ul << 20) ? lo - (64ul << 20) : 0;   // (room for the first thread's stack to grow)
    }
    fclose(f);
    std::sort(used.begin(), used.end());
    unsigned long at = 0x80000000ul;
    const unsigned long top = 0xFFFF0000ul;
    for (auto& u : used) {
        if (u.second <= at) continue;
        if (u.first > at) { unsigned long end = std::min(u.first, top); if (end > at) mmap((void*)at, end - at, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0); }
        at = std::max(at, u.second);
        if (at >= top) break;
    }
    if (at < top) mmap((void*)at, top - at, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
}

static int (*s_main)(const char*) = nullptr;
static std::string s_args;
static uint32_t GameMain(void*) { return (uint32_t)s_main(s_args.c_str()); }

[[noreturn]] void LinuxMain(int argc, char** argv, int (*fn)(const char*)) {
    // the game's own address range (0x400000-0x956000), before anything else can take it
    if (mmap((void*)0x400000, 0x556000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) != (void*)0x400000) {
        fprintf(stderr, "Sherman: the game's address range (0x400000) is not free\n");
        _exit(1);
    }
    mprotect((void*)0x400000, 0x1000, PROT_READ);      // (where Windows has the program's header: readable)
    KeepUpperHalfFree();
    char exe[4096]; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    exe[n > 0 ? n : 0] = 0;
    s_programPath = ToWindows(exe);
    s_cmdLine = "\"" + s_programPath + "\"";
    for (int i = 1; i < argc; i++) {
        std::string a = Utf8ToAnsi(argv[i]);
        s_args += (i > 1 ? " " : "") + (a.find(' ') != std::string::npos ? "\"" + a + "\"" : a);
    }
    if (!s_args.empty()) s_cmdLine += " " + s_args;
    WaitInit();
    { std::string e = exe; WindowsDirStart(e.substr(0, e.find_last_of('/') + 1)); }
    ExceptionsStart();
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");     // (SIGTERM and SIGINT end the program, as for any other)
    // X11 first (XWayland on a Wayland desktop, and SteamOS's gamescope): the game moves the
    // pointer itself, which Wayland allows only in part; SDL_VIDEO_DRIVER still chooses
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
    s_main = fn;
    // the game's first thread, its stack below 2 GB as on Windows
    Thread* t = NewThread(GameMain, nullptr, 8u << 20);
    if (!t) { fprintf(stderr, "Sherman: could not start\n"); _exit(1); }
    ThreadWait(t, kWaitForever);
    ExitNow(t->result);
}

}  // namespace plat
