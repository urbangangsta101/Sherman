// Sherman - Stage 3: running the game's recompiled functions in place of the original ones
// (32-bit x86 builds: the original code stays loaded, so the two can be mixed function by
// function, and any function can go back to the original to find a fault).
//
// Each recompiled function's entry in the game's code gets a jump to a small stub, so that
// calls from the original code, from Sherman (window procedures, callbacks) and through
// pointers all arrive in the recompiled one. The recompiled code works on the game's own stack;
// its C frames are on a stack of their own (one per thread), as the game's pushes and pops go
// below the game's stack pointer. Calls from the recompiled code to anything else (Sherman, the
// system, original code) switch to the game's stack and back.
#include "../common.h"
#include "../gameaddrs.h"
#include "../platform.h"
#include "rc.h"
#include "rc_game.h"
#include <algorithm>
#include <cstdarg>
#include <mutex>
#include <atomic>
#include <vector>
#include <map>
#include "rc_elf.h"
#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#endif

// A call from the recompiled code to other code (Sherman, the system, original code): where it
// left the game's stack (x: the arguments' address), its registers and its place on this thread's
// own stack. A C++ exception or a longjmp can leave such calls without their returning (the game
// jumps from deep inside to a catch's continuation further up): a call that comes back finds its
// own record by the game's stack (the outermost one at or below the stack pointer it comes back
// with), and any deeper ones are dropped.
struct RcCall { uint32_t x; RcCpu* c; uint32_t hostsp; uint32_t prevHostsp; uint32_t ret; };
static const int kMaxCalls = 512;

// a thread's state; the stubs use these places
struct RcThread {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;   // 0x00..0x1c the game's registers at an entry or a return
    uint32_t ret;                                       // 0x20 where an entry goes back to
    uint32_t hostsp;                                    // 0x24 where C frames go on this thread's own stack
    uint32_t scratch;                                   // 0x28 the top of a small stack for the stubs' own C calls
    uint32_t fn;                                        // 0x2c the recompiled function being entered
    uint8_t* stack;
    int ncalls;
    RcTry* tries;                                       // activations of functions with catch continuations (newest first)
    RcCall calls[kMaxCalls];
};
static_assert(offsetof(RcThread, ret) == 0x20 && offsetof(RcThread, fn) == 0x2c, "RcThread");
static_assert(offsetof(RcCpu, df) == 0x20, "RcCpu");
// the library is TinyCC's i386 code (rc_elf.cpp): its long double is the x87's 80 bits in 12 bytes,
// as GCC's for 32-bit Linux and MinGW's for 32-bit Windows
static_assert(sizeof(fp_t) == 12 && offsetof(RcCpu, st) == 0x38 && sizeof(RcCpu) == 0x38 + 96, "RcCpu as TinyCC lays it out");

// the place in the thread block (fs:) holding the thread's RcThread: one of Windows' TLS slots
// (TlsSlots at 0xE10, 64 of them): on Windows one the system gives, on Linux the 64th, which
// Sherman's own thread block keeps unused
extern "C" uint32_t rc_slot_offset;
uint32_t rc_slot_offset = 0xF0C;
static const uint32_t kHostStack = 8u << 20;
static const uint32_t kScratch = 64u << 10;

extern "C" {
RcThread* rc_enter(RcThread* t);
uint32_t rc_entry_hostsp(RcThread* t);
uint32_t rc_native_return(RcThread* t);
void rc_entry_common();
void rc_native_asm(RcThread* t, RcCpu* c, uint32_t target, RcCall* rec);
void rc_native_back();
void rc_native_jump(RcCpu* c, uint32_t target) __attribute__((noreturn));
RcThread* rc_thread_here();
int rc_sj(uint32_t* jb);
void rc_lj(uint32_t* jb, int v) __attribute__((noreturn));
}

#if defined(__i386__)
// (Windows' C names carry a leading underscore, and its object files no symbol types)
#if defined(_WIN32)
#define RC_SYM(x) "_" #x
#define RC_FUNC(x) ".globl _" #x "\n_" #x ":\n"
#else
#define RC_SYM(x) #x
#define RC_FUNC(x) ".globl " #x "\n.type " #x ",@function\n" #x ":\n"
#endif
// the thread's RcThread into ecx (from the thread block: fs:[0x18] is its own address); a thread
// that has none yet (one the game started on Windows) gets it here, on the game's stack
#define RC_SELF_ECX \
    "    movl %fs:0x18, %ecx\n" \
    "    addl " RC_SYM(rc_slot_offset) ", %ecx\n" \
    "    movl (%ecx), %ecx\n"
asm(".text\n" RC_FUNC(rc_entry_common)
    // eax: the recompiled function; -4(%esp): the game's eax; (%esp): its return address
    "    movl %ecx, -8(%esp)\n"
    RC_SELF_ECX
    "    testl %ecx, %ecx\n"
    "    jnz 1f\n"
    "    subl $8, %esp\n    pushl %eax\n    pushl %edx\n"
    "    call " RC_SYM(rc_thread_here) "\n"
    "    movl %eax, %ecx\n"
    "    popl %edx\n    popl %eax\n    addl $8, %esp\n"
    "1:\n"
    "    movl %eax, 0x2c(%ecx)\n"
    "    movl -4(%esp), %eax\n    movl %eax, 0x00(%ecx)\n"
    "    movl -8(%esp), %eax\n    movl %eax, 0x04(%ecx)\n"
    "    movl %edx, 0x08(%ecx)\n    movl %ebx, 0x0c(%ecx)\n    movl %esp, 0x10(%ecx)\n"
    "    movl %ebp, 0x14(%ecx)\n    movl %esi, 0x18(%ecx)\n    movl %edi, 0x1c(%ecx)\n"
    // where on this thread's stack (calls left without returning are dropped first)
    "    movl 0x28(%ecx), %esp\n"
    "    subl $12, %esp\n    pushl %ecx\n"
    "    call " RC_SYM(rc_entry_hostsp) "\n"
    "    movl (%esp), %ecx\n"
    "    movl %eax, %esp\n"
    "    andl $-16, %esp\n"
    "    subl $12, %esp\n    pushl %ecx\n"
    "    call " RC_SYM(rc_enter) "\n"
    "    movl %eax, %ecx\n"
    "    movl 0x10(%ecx), %esp\n"
    "    pushl 0x20(%ecx)\n"
    "    movl 0x00(%ecx), %eax\n    movl 0x08(%ecx), %edx\n    movl 0x0c(%ecx), %ebx\n"
    "    movl 0x14(%ecx), %ebp\n    movl 0x18(%ecx), %esi\n    movl 0x1c(%ecx), %edi\n"
    "    movl 0x04(%ecx), %ecx\n"
    "    ret\n");

asm(".text\n" RC_FUNC(rc_native_asm)
    "    pushl %ebp\n    pushl %ebx\n    pushl %esi\n    pushl %edi\n"
    "    movl 20(%esp), %eax\n    movl 24(%esp), %esi\n    movl 28(%esp), %edi\n    movl 32(%esp), %edx\n"
    "    movl %esp, 8(%edx)\n"          // rec->hostsp
    "    movl %esp, 0x24(%eax)\n"       // t->hostsp: entries from the callee go below
    "    movl 0x10(%esi), %esp\n"
    "    pushl $" RC_SYM(rc_native_back) "\n    pushl %edi\n"
    "    movl 0x00(%esi), %eax\n    movl 0x04(%esi), %ecx\n    movl 0x08(%esi), %edx\n    movl 0x0c(%esi), %ebx\n"
    "    movl 0x14(%esi), %ebp\n    movl 0x1c(%esi), %edi\n    movl 0x18(%esi), %esi\n"
    "    ret\n"
    RC_FUNC(rc_native_back)
    "    movl %eax, -4(%esp)\n    movl %ecx, -8(%esp)\n"
    RC_SELF_ECX
    "    movl %edx, 0x08(%ecx)\n    movl %ebx, 0x0c(%ecx)\n    movl %esp, 0x10(%ecx)\n"
    "    movl %ebp, 0x14(%ecx)\n    movl %esi, 0x18(%ecx)\n    movl %edi, 0x1c(%ecx)\n"
    "    movl -4(%esp), %edx\n    movl %edx, 0x00(%ecx)\n"
    "    movl -8(%esp), %edx\n    movl %edx, 0x04(%ecx)\n"
    "    movl 0x28(%ecx), %esp\n"
    "    subl $12, %esp\n    pushl %ecx\n"
    "    call " RC_SYM(rc_native_return) "\n"       // -> the host stack of the call that came back
    "    movl %eax, %esp\n"
    "    popl %edi\n    popl %esi\n    popl %ebx\n    popl %ebp\n"
    "    ret\n");

// setjmp / longjmp for the recompiled code's catch continuations (RcTry)
asm(".text\n" RC_FUNC(rc_sj)
    "    movl 4(%esp), %edx\n"
    "    movl %ebx, 0(%edx)\n    movl %esi, 4(%edx)\n    movl %edi, 8(%edx)\n    movl %ebp, 12(%edx)\n"
    "    leal 4(%esp), %ecx\n    movl %ecx, 16(%edx)\n"
    "    movl (%esp), %ecx\n    movl %ecx, 20(%edx)\n"
    "    xorl %eax, %eax\n    ret\n");
asm(".text\n" RC_FUNC(rc_lj)
    "    movl 4(%esp), %edx\n    movl 8(%esp), %eax\n"
    "    movl 0(%edx), %ebx\n    movl 4(%edx), %esi\n    movl 8(%edx), %edi\n    movl 12(%edx), %ebp\n"
    "    movl 16(%edx), %esp\n    jmp *20(%edx)\n");

asm(".text\n" RC_FUNC(rc_native_jump)
    "    movl 4(%esp), %esi\n    movl 8(%esp), %edi\n"
    "    movl 0x10(%esi), %esp\n"
    "    pushl %edi\n"
    "    movl 0x00(%esi), %eax\n    movl 0x04(%esi), %ecx\n    movl 0x08(%esi), %edx\n    movl 0x0c(%esi), %ebx\n"
    "    movl 0x14(%esi), %ebp\n    movl 0x1c(%esi), %edi\n    movl 0x18(%esi), %esi\n"
    "    ret\n");
#endif

static void Fatal(const char* fmt, ...) __attribute__((noreturn));
static void Fatal(const char* fmt, ...) {
    char buf[512];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    Log("FATAL: %s", buf);
    plat::ExitNow(1);
}

static inline RcThread* Self() {
    uint32_t teb;
    __asm__ __volatile__("movl %%fs:0x18, %0" : "=r"(teb));
    return *(RcThread**)(uintptr_t)(teb + rc_slot_offset);
}
static uint32_t s_dropped = 0;

// how many values are on the processor's x87 stack: from its tag word (registers in use), not
// from TOP: code may leave TOP anywhere with the stack empty (a graphics driver did, on the Steam
// Deck: the recompiled code then took values that were not there)
static int X87Depth() {
    uint32_t env[7];
    __asm__ __volatile__("fnstenv %0\n\tfldcw %0" : "=m"(env) : : "memory");   // (fnstenv masks exceptions: the control word put back)
    uint32_t tw = env[2] & 0xffff;
    int n = 0;
    for (int r = 0; r < 8; r++) if (((tw >> (2 * r)) & 3) != 3) n++;
    return n;
}

// an entry: calls whose arguments are at or above the game's stack pointer are over
extern "C" uint32_t rc_entry_hostsp(RcThread* t) {
    while (t->ncalls && t->calls[t->ncalls - 1].x <= t->esp) {
        t->hostsp = t->calls[t->ncalls - 1].prevHostsp;
        t->ncalls--; s_dropped++;
    }
    return t->hostsp;
}
// a call came back (with the game's registers in t): its record, the outermost at or below the
// stack pointer it came back with; deeper ones were left without returning
extern "C" uint32_t rc_native_return(RcThread* t) {
    int k = t->ncalls - 1;
    while (k > 0 && t->calls[k - 1].x <= t->esp) k--;
    if (k < 0 || t->calls[k].x > t->esp) {
        Log("recomp: a call came back that was not made (esp %08x, %d calls)", t->esp, t->ncalls);
        plat::ExitNow(1);
    }
    s_dropped += (uint32_t)(t->ncalls - 1 - k);
    RcCall& r = t->calls[k];
    RcCpu* c = r.c;
    c->eax = t->eax; c->ecx = t->ecx; c->edx = t->edx; c->ebx = t->ebx;
    c->esp = t->esp; c->ebp = t->ebp; c->esi = t->esi; c->edi = t->edi;
    t->hostsp = r.prevHostsp;
    t->ncalls = k;
    return r.hostsp;
}

// ------------------------------------------------------------------ the functions
static bool s_on = false;
static std::vector<RcEntry> s_live;             // the recompiled functions in use, by address
static uint32_t s_nativeCalls = 0, s_jumps = 0;

// the recompiled game: the library the setup made
static const RcEntry* s_fns = nullptr; static uint32_t s_nfns = 0;
static const uint32_t* s_all = nullptr; static uint32_t s_nall = 0;

// (by address, for the game's calls through pointers, virtual functions above all: a table at
// most half full, looked up at the address's hash and on, s_live filled once at the start)
static std::vector<RcEntry> s_hash; static uint32_t s_hashMask = 0;
static inline uint32_t HashOf(uint32_t a) { return (a * 0x9E3779B1u) >> 8; }
static void BuildHash() {
    uint32_t n = 1;
    while (n < 2 * (uint32_t)s_live.size() + 2) n <<= 1;
    s_hash.assign(n, RcEntry{ 0, nullptr }); s_hashMask = n - 1;
    for (auto& e : s_live) {
        uint32_t h = HashOf(e.addr) & s_hashMask;
        while (s_hash[h].addr && s_hash[h].addr != e.addr) h = (h + 1) & s_hashMask;
        if (!s_hash[h].addr) s_hash[h] = e;            // (an address twice: the first, as the sorted search found)
    }
}
static RcFn Find(uint32_t a) {
    if (!s_hashMask || !a) return nullptr;
    for (uint32_t h = HashOf(a) & s_hashMask;; h = (h + 1) & s_hashMask) {
        const RcEntry& e = s_hash[h];
        if (e.addr == a) return e.fn;
        if (!e.addr) return nullptr;
    }
}

static RcThread* NewThread() {
    RcThread* t = new RcThread();
#if defined(_WIN32)
    t->stack = (uint8_t*)VirtualAlloc(nullptr, kHostStack, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    t->stack = (uint8_t*)mmap(nullptr, kHostStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (t->stack == (uint8_t*)MAP_FAILED) t->stack = nullptr;
#endif
    if (!t->stack) Fatal("No memory for the recompiled code's stack.");
#if !defined(_WIN32)
    { void ProfThreadStart(); ProfThreadStart(); }
#endif
    t->hostsp = (uint32_t)(uintptr_t)(t->stack + kHostStack - kScratch - 64);
    t->scratch = (uint32_t)(uintptr_t)(t->stack + kHostStack - 64);
    return t;
}
extern "C" void rc_thread_start(void* teb) {
    if (!s_on) return;
    *(RcThread**)((uint8_t*)teb + rc_slot_offset) = NewThread();
}
// a thread with no state yet entering recompiled code (Windows: threads the game starts itself)
extern "C" RcThread* rc_thread_here() {
    uint32_t teb;
    __asm__ __volatile__("movl %%fs:0x18, %0" : "=r"(teb));
    RcThread* t = NewThread();
    *(RcThread**)(uintptr_t)(teb + rc_slot_offset) = t;
    return t;
}

extern "C" RcThread* rc_enter(RcThread* t) {
    RcCpu c;
    memset(&c, 0, sizeof c);
    c.eax = t->eax; c.ecx = t->ecx; c.edx = t->edx; c.ebx = t->ebx;
    c.esp = t->esp; c.ebp = t->ebp; c.esi = t->esi; c.edi = t->edi;
    { uint16_t cw; __asm__ __volatile__("fnstcw %0" : "=m"(cw)); c.fcw = cw; }    // (the thread's own, as the game left it)
    // values on the processor's x87 stack (arguments: the C runtime's _ftol, _CIpow... take st(0)) onto ours
    {
        int n = X87Depth();
        c.ftop = (8 - n) & 7; c.fdepth = n;
        for (int k = 0; k < n; k++) __asm__ __volatile__("fstpt %0" : "=m"(c.st[(c.ftop + k) & 7]));
    }
    RcFn fn = (RcFn)(uintptr_t)t->fn;
    uint32_t ret = R32(c.esp);
    fn(&c);
    t->eax = c.eax; t->ecx = c.ecx; t->edx = c.edx; t->ebx = c.ebx;
    t->esp = c.esp; t->ebp = c.ebp; t->esi = c.esi; t->edi = c.edi;
    t->ret = ret;
    // a value left on the x87 stack (a float returned): on the processor's own, for the caller
    for (int k = (int)c.fdepth - 1; k >= 0; k--) __asm__ __volatile__("fldt %0" : : "m"(c.st[(c.ftop + k) & 7]));
    return t;
}

static std::map<uint32_t, uint8_t*> s_hookStubs;      // the functions Sherman hooks: their recompiled ones' stubs

// calls into the game's original code (functions not recompiled): counted, the most called logged
static std::mutex s_origMx;
static std::vector<std::pair<uint32_t, uint32_t>> s_orig;      // address, count
static uint32_t s_origTotal = 0;
static void NoteOriginal(uint32_t target) {
    std::lock_guard<std::mutex> l(s_origMx);
    bool found = false;
    for (auto& p : s_orig) if (p.first == target) { p.second++; found = true; break; }
    if (!found && s_orig.size() < 4096) { s_orig.push_back({ target, 1 }); Log("recomp: first call into original code at %08x", target); }
    if ((++s_origTotal & 0xfffff) == 0 || s_origTotal == 1000) {
        auto v = s_orig;
        std::sort(v.begin(), v.end(), [](const std::pair<uint32_t, uint32_t>& a, const std::pair<uint32_t, uint32_t>& b) { return a.second > b.second; });
        std::string line;
        for (size_t k = 0; k < v.size() && k < 16; k++) { char b[32]; snprintf(b, sizeof b, " %08x:%u", v[k].first, v[k].second); line += b; }
        Log("recomp: %u calls into original game code (%u places); most:%s", s_origTotal, (unsigned)s_orig.size(), line.c_str());
    }
}

static void Native(RcCpu* c, uint32_t target) {
    uint32_t gameRet = R32(c->esp);
    c->esp += 4;                        // (the return address pushed: the call pushes its own)
    RcThread* t = Self();
    s_nativeCalls++;
    if (target >= 0x401000 && target < 0x841000 && !s_hookStubs.count(target)) NoteOriginal(target);
    if (t->ncalls >= kMaxCalls) { Log("recomp: calls nested too deep"); plat::ExitNow(1); }
    if (c->fdepth > 1) { static int n = 0; if (n++ < 20) Log("recomp: a call to %08x with %u values on the x87 stack (from %08x)", target, c->fdepth, R32(c->esp - 4)); }
    RcCall* rec = &t->calls[t->ncalls++];
    rec->x = c->esp; rec->c = c; rec->prevHostsp = t->hostsp; rec->hostsp = 0; rec->ret = gameRet;
    // the recompiled code's x87 stack onto the processor's (st(0) is an argument for some: _ftol)
    for (int k = (int)c->fdepth - 1; k >= 0; k--) __asm__ __volatile__("fldt %0" : : "m"(c->st[(c->ftop + k) & 7]));
    c->ftop = (c->ftop + c->fdepth) & 7; c->fdepth = 0;
    rc_native_asm(t, c, target, rec);
    { uint16_t cw; __asm__ __volatile__("fnstcw %0" : "=m"(cw)); c->fcw = cw; }    // (the called code may have set it: Direct3D does)
    // and back (a float returned)
    int n = X87Depth();
    c->ftop = (c->ftop - n) & 7; c->fdepth = n;
    for (int k = 0; k < n; k++) __asm__ __volatile__("fstpt %0" : "=m"(c->st[(c->ftop + k) & 7]));
}

extern "C" void rc_call(RcCpu* c, uint32_t target) {
    if (RcFn f = Find(target)) { f(c); return; }
    Native(c, target);
}

// activations of functions with catch continuations
extern "C" void rc_try_push(RcCpu* c, RcTry* tr, uint32_t fn) {
    RcThread* t = Self();
    while (t->tries && t->tries->esp < c->esp) t->tries = t->tries->prev;      // (left by an exception: their frames are gone)
    tr->fn = fn; tr->esp = c->esp; tr->target = 0; tr->c = c;
    tr->ncalls = (uint32_t)t->ncalls; tr->hostsp = t->hostsp;
    tr->prev = t->tries; t->tries = tr;
}
extern "C" void rc_try_pop(RcTry* tr) {
    RcThread* t = Self();
    for (RcTry* p = t->tries; p; p = p->prev) if (p == tr) { t->tries = tr->prev; return; }
}
static std::vector<std::pair<uint32_t, uint32_t>> s_innerParent;      // place inside a function, the function
static uint32_t s_continued = 0;

// where Sherman's code was called from in the game: for a call from recompiled code, the return
// address the game's code pushed (Sherman's code itself returns to rc_native_back)
uint32_t RecompGameCaller(void* returnAddress) {
    if (returnAddress != (void*)rc_native_back || !s_on) return (uint32_t)(uintptr_t)returnAddress;
    RcThread* t = Self();
    return t && t->ncalls ? t->calls[t->ncalls - 1].ret : 0;
}

extern "C" int rc_is_function(uint32_t a) {
    return std::binary_search(s_all, s_all + s_nall, a);
}
extern "C" void rc_jump(RcCpu* c, uint32_t target) {
    // a place inside a function (a catch's continuation): on in that function's own activation,
    // its C frame (what lies between is left, as the game's code leaves its frames)
    auto ip = std::lower_bound(s_innerParent.begin(), s_innerParent.end(), std::make_pair(target, 0u));
    if (ip != s_innerParent.end() && ip->first == target && ip->second) {
        RcThread* t = Self();
        for (RcTry* p = t->tries; p; p = p->prev) {
            if (p->fn != ip->second || p->esp < c->esp) continue;
            if (p->c != c) *p->c = *c;
            p->target = target;
            t->tries = p;
            if ((uint32_t)t->ncalls > p->ncalls) { s_dropped += (uint32_t)t->ncalls - p->ncalls; t->ncalls = (int)p->ncalls; }
            t->hostsp = p->hostsp;
            if (++s_continued <= 16) Log("recomp: a catch continues at %08x (in %08x)", target, p->fn);
            rc_lj(p->jb, 1);
        }
    }
    if (RcFn f = Find(target)) { f(c); return; }
    if (rc_is_function(target)) { Native(c, target); return; }
    // to code outside the game (an import's thunk, jmp [__imp_X], to Sherman or the system): as a
    // call with the return address already pushed, so that its return comes back here
    if (target < 0x400000u || target - 0x400000u >= g_game->imageSize) { Native(c, target); return; }
    // into the middle of a function, at a place the recompiled game has no entry for: the game
    // runs only recompiled, so this stops it, with what to send (so that the place can be added)
    s_jumps++;
    char msg[400];
    snprintf(msg, sizeof msg, "The recompiled game jumped to %08x, a place inside one of the game's functions that it has no entry for, and has to stop.\n\n"
             "Please send ShermanCore.log (in Sherman's folder) to Sherman's author: it says where this happened.", target);
    Log("FATAL: recomp: a jump into the middle of code at %08x (esp %08x eax %08x ecx %08x edx %08x ebp %08x)", target, c->esp, c->eax, c->ecx, c->edx, c->ebp);
    plat::MessageBoxText(nullptr, msg, "Sherman", MB_ICONERROR | MB_OK);
    plat::ExitNow(1);
}

extern "C" uint32_t rc_fsbase(RcCpu* c) {
    (void)c;
    uint32_t teb;
    __asm__ __volatile__("movl %%fs:0x18, %0" : "=r"(teb));
    return teb;
}

extern "C" void rc_unsupported(RcCpu* c, uint32_t at, const char* what) {
    Log("recomp: an instruction it cannot do at %08x: %s (esp %08x)", at, what, c->esp);
    Fatal("Recompiled code stopped at %08x (%s).", at, what);
}
extern "C" void rc_trap(RcCpu* c, uint32_t at) {
    Log("recomp: int3/hlt at %08x (esp %08x)", at, c->esp);
    Fatal("Recompiled code stopped at %08x.", at);
}
extern "C" void rc_divide_error(RcCpu* c, uint32_t at) {
    Log("recomp: divide error at %08x (esp %08x)", at, c->esp);
    Fatal("Recompiled code: divide error at %08x.", at);
}
extern "C" void rc_rdtsc(RcCpu* c) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    c->eax = lo; c->edx = hi;
}
extern "C" void rc_cpuid(RcCpu* c) {
    uint32_t a = c->eax, b, cc = c->ecx, d;
    __asm__ __volatile__("cpuid" : "+a"(a), "=b"(b), "+c"(cc), "=d"(d));
    c->eax = a; c->ebx = b; c->ecx = cc; c->edx = d;
}

// the library the setup makes for each game (Rainbow Six, Eagle Watch: each its own)
std::string RecompLibraryName() { return RcLibraryName(g_missionPack); }

// ------------------------------------------------------------------ the table the recompiled code calls
static const RcRuntime s_runtime = {
    sizeof(RcRuntime), rc_call, rc_jump, rc_fsbase, rc_unsupported, rc_trap, rc_divide_error, rc_rdtsc, rc_cpuid,
    rc_movs1, rc_movs4, rc_stos1, rc_stos4, RF80, WF80, rc_fcom, rc_fxam, rc_fldcw, rc_fninit, rc_fsw, rc_fnclex,
    rc_fist16, rc_fist32, rc_fist64, rc_fabs, rc_fsqrt, rc_fsin, rc_fcos, rc_fptan_inrange, rc_fptan, rc_fpatan,
    rc_fyl2x, rc_f2xm1, rc_fscale, rc_frndint, rc_fldpi, rc_fldlg2, rc_fldl2e, rc_fprem, rc_fnsave, rc_frstor, rc_fnstenv, rc_fldenv,
    rc_sj, rc_try_push, rc_try_pop,
};

static uint8_t* s_libBase = nullptr; static uint32_t s_libSpan = 0;     // the library, where it was loaded

// ------------------------------------------------------------------ a sampling profiler (Linux,
// [Debug] RecompProfile=1): where the processor is, 1000 times a second of CPU time, logged every 20 s
#if !defined(_WIN32)
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
static const uint32_t kSamples = 1u << 20;
static uint32_t* s_samples = nullptr;
static std::atomic<uint32_t> s_nSamples{ 0 };
static void ProfSignal(int, siginfo_t*, void* uc) {
    uint32_t n = s_nSamples.fetch_add(1);
    if (n < kSamples) s_samples[n] = (uint32_t)((ucontext_t*)uc)->uc_mcontext.gregs[REG_EIP];
}
static void ProfReport(uint32_t, uintptr_t) {
    uint32_t n = std::min(s_nSamples.exchange(0), kSamples);
    if (!n) return;
    // recompiled functions by where their C is
    static std::vector<std::pair<uint32_t, uint32_t>> byFn;     // fn pointer, guest address
    if (byFn.empty()) { for (uint32_t k = 0; k < s_nfns; k++) byFn.push_back({ (uint32_t)(uintptr_t)s_fns[k].fn, s_fns[k].addr }); std::sort(byFn.begin(), byFn.end()); }
    std::vector<std::pair<uint32_t, uint32_t>> count;          // key, samples
    std::vector<uint32_t> keys(n);
    uint32_t inLib = 0, inGame = 0, other = 0;
    uint32_t lo = (uint32_t)(uintptr_t)s_libBase;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t e = s_samples[k], key;
        if (e >= lo && e < lo + s_libSpan) {
            inLib++;
            auto it = std::upper_bound(byFn.begin(), byFn.end(), std::make_pair(e, 0xffffffffu));
            key = it == byFn.begin() ? 0 : (it - 1)->second;
        } else if (e >= 0x401000 && e < 0x956000) { inGame++; key = e; }
        else { other++; key = 0x80000000u | (e & ~0xffu); }      // (Sherman, the system: by 256-byte block)
        keys[k] = key;
    }
    // (each sample also to ShermanProfile.txt, beside Sherman: a recompiled function by its guest
    // address, anything else by its own; /proc/self/maps once, to name them)
    {
        static bool maps = false;
        if (FILE* f = fopen("ShermanProfile.txt", "a")) {
            if (!maps) {
                maps = true;
                if (FILE* m = fopen("/proc/self/maps", "r")) { char l[512]; while (fgets(l, sizeof l, m)) fprintf(f, "map %s", l); fclose(m); }
            }
            fprintf(f, "window %u\n", n);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t e = s_samples[k];
                fprintf(f, "%c%08x\n", (keys[k] & 0x80000000u) ? 'x' : 'g', (keys[k] & 0x80000000u) ? e : keys[k]);
            }
            fclose(f);
        }
    }
    std::sort(keys.begin(), keys.end());
    for (uint32_t k = 0; k < n;) { uint32_t j = k; while (j < n && keys[j] == keys[k]) j++; count.push_back({ keys[k], j - k }); k = j; }
    std::sort(count.begin(), count.end(), [](const std::pair<uint32_t, uint32_t>& a, const std::pair<uint32_t, uint32_t>& b) { return a.second > b.second; });
    Log("recomp profile: %u samples: recompiled %u, original %u, other %u", n, inLib, inGame, other);
    std::string line;
    for (size_t k = 0; k < count.size() && k < 48; k++) {
        char b[40]; snprintf(b, sizeof b, " %s%08x:%u", (count[k].first & 0x80000000u) ? "x" : "", count[k].first & 0x7fffffffu, count[k].second);
        line += b;
        if (k % 8 == 7) { Log("recomp profile:%s", line.c_str()); line.clear(); }
    }
    if (!line.empty()) Log("recomp profile:%s", line.c_str());
}
// (the game's threads only, each by the time of its own processor use)
static bool s_prof = false;
static void ProfThread() {
    clockid_t clk;
    if (pthread_getcpuclockid(pthread_self(), &clk) != 0) return;
    sigevent ev = {}; ev.sigev_notify = SIGEV_THREAD_ID; ev.sigev_signo = SIGPROF; ev._sigev_un._tid = (pid_t)syscall(SYS_gettid);
    timer_t tm;
    if (timer_create(clk, &ev, &tm) != 0) { Log("recomp profile: no timer"); return; }
    itimerspec ts = {}; ts.it_interval.tv_nsec = 250000; ts.it_value.tv_nsec = 250000;
    timer_settime(tm, 0, &ts, nullptr);
}
void ProfThreadStart() { if (s_prof) ProfThread(); }
static void ProfStart() {
    s_samples = (uint32_t*)mmap(nullptr, kSamples * 4, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    struct sigaction sa = {}; sa.sa_sigaction = ProfSignal; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, nullptr);
    s_prof = true;
    ProfThread();
    plat::TimerStart(5000, true, ProfReport, 0);
    Log("recomp profile: on (the game's thread, 4000 samples a second of its time)");
}
#endif

// a place in the recompiled code (for the crash log): the game function it was made from, and
// how far into that function's code it is; 0 if not in it
uint32_t RecompGuestOf(uint32_t host, uint32_t* off) {
    uint32_t lo = (uint32_t)(uintptr_t)s_libBase;
    if (!s_libBase || host < lo || host >= lo + s_libSpan || !s_nfns) return 0;
    uint32_t best = 0, bestFn = 0;
    for (uint32_t k = 0; k < s_nfns; k++) {
        uint32_t f = (uint32_t)(uintptr_t)s_fns[k].fn;
        if (f <= host && f >= bestFn) { bestFn = f; best = s_fns[k].addr; }
    }
    if (off) *off = host - bestFn;
    return best;
}

// Sherman's hooks (camera.cpp): a trampoline (the hooked function's first instructions, then a
// jump back into it) made to go to the recompiled function instead
std::vector<std::pair<uint32_t, uint8_t*>> g_hookTrampolines;
bool RecompRedirectTrampoline(uint32_t at, uint8_t* tramp) {
    auto it = s_hookStubs.find(at);
    if (it == s_hookStubs.end() || !tramp) return false;
    uint8_t j[5] = { 0xE9 };
    int32_t rel = (int32_t)((uintptr_t)it->second - ((uintptr_t)tramp + 5)); memcpy(j + 1, &rel, 4);
    memcpy(tramp, j, 5);
    Log("recomp: Sherman's hook of %08x goes on to the recompiled function", at);
    return true;
}

// ------------------------------------------------------------------ start
// Sherman runs the game only from its recompiled code: the library the setup made from the
// player's own copy (Sherman-recomp-RainbowSix.so, Sherman-recomp-EagleWatch.so). Without it,
// or with one made from another copy, the game does not start, and says what to do.
static void Refuse(const std::string& why) {
    std::string t = why + "\n\nRun Sherman's setup again: it makes this file from your own copy of the game, and Sherman runs the game from it.";
    Log("FATAL: recomp: %s", why.c_str());
    plat::MessageBoxText(nullptr, t.c_str(), "Sherman", MB_ICONERROR | MB_OK);
    plat::ExitNow(1);
}
void RecompStart(const std::string& ini) {
    std::string lib = plat::IniGet(ini, "Debug", "RecompLibrary", "");      // (for testing: another file)
    size_t sl = ini.find_last_of("/\\");
    std::string name = RecompLibraryName();
    if (lib.empty()) lib = ini.substr(0, sl + 1) + name;
    if (!plat::Exists(lib)) Refuse("The recompiled game (" + name + ") is missing from Sherman's folder.");
    std::string err;
    void* f = RcElfLoad(lib, err, &s_libBase, &s_libSpan);
    if (!f) Refuse("The recompiled game (" + name + ") " + err + ".");
    typedef const RcModule* (*ModFn)(void);
    const RcModule* mod = ((ModFn)f)();
    if (!mod || !mod->count || !mod->fns) Refuse("The recompiled game (" + name + ") is damaged.");
    if (mod->abi != RC_ABI_VERSION) Refuse("The recompiled game (" + name + ") was made by the setup of another version of Sherman.");
    if (mod->gameStamp != g_game->stamp || mod->gameSize != g_game->imageSize)
        Refuse("The recompiled game (" + name + ") was made from another copy of the game than the one in Sherman.");
    s_fns = mod->fns; s_nfns = mod->count; s_all = mod->all; s_nall = mod->nall;
    mod->bind(&s_runtime);
    Log("recomp: %u recompiled functions (%s)", s_nfns, lib.c_str());
#if defined(_WIN32)
    DWORD slot = TlsAlloc();
    if (slot == TLS_OUT_OF_INDEXES || slot >= 64) Refuse("Windows gave Sherman no thread slot for the recompiled game.");
    rc_slot_offset = 0xE10 + 4 * slot;
#endif
    s_on = true;
    // stubs: mov [esp-4], eax ; mov eax, fn ; jmp rc_entry_common
    uint8_t* stubs = (uint8_t*)plat::CodeAllocate(16 * s_nfns);
    if (!stubs) Refuse("There was no memory for the recompiled game.");
    int n = 0;
    // the game's code writable once (one call per function took seconds)
    uint32_t lo = s_fns[0].addr & ~4095u, hi = (s_fns[s_nfns - 1].addr + 4096 + 4095) & ~4095u;
    if (!plat::CodeOpen((void*)(uintptr_t)lo, hi - lo)) Refuse("The game's code could not be made writable, for the recompiled game.");
    // the functions Sherman hooks keep its jump: calls to them go to Sherman's own code, and the
    // hook's trampoline (its way on to the game's function) goes to the recompiled one
    rc::GenOptions go = RcOptionsFor(*g_game);
    for (uint32_t k = 0; k < s_nfns; k++) {
        const RcEntry& e = s_fns[k];
        uint8_t* s = stubs + 16 * k;
        s[0] = 0x89; s[1] = 0x44; s[2] = 0x24; s[3] = 0xFC;
        s[4] = 0xB8; uint32_t fn = (uint32_t)(uintptr_t)e.fn; memcpy(s + 5, &fn, 4);
        s[9] = 0xE9; int32_t rel = (int32_t)((uintptr_t)rc_entry_common - ((uintptr_t)s + 14)); memcpy(s + 10, &rel, 4);
        if (go.hooked.count(e.addr) && *(uint8_t*)(uintptr_t)e.addr == 0xE9) { s_hookStubs[e.addr] = s; continue; }   // (hooked: Sherman's jump there)
        uint8_t j[5] = { 0xE9 };
        int32_t r2 = (int32_t)((uintptr_t)s - (e.addr + 5)); memcpy(j + 1, &r2, 4);
        memcpy((void*)(uintptr_t)e.addr, j, 5);
        s_live.push_back(e);
        n++;
    }
    // places inside functions (a catch's continuation...) and functions too short for the jump:
    // entries for the recompiled code's own jumps and calls, nothing patched
    for (uint32_t k = 0; k < mod->ninner; k++) if (mod->inner[k].fn) {
        s_live.push_back(mod->inner[k]);
        s_innerParent.push_back({ mod->inner[k].addr, mod->innerParent[k] });
    }
    std::sort(s_innerParent.begin(), s_innerParent.end());
    for (auto& h : g_hookTrampolines) RecompRedirectTrampoline(h.first, h.second);
    std::sort(s_live.begin(), s_live.end(), [](const RcEntry& a, const RcEntry& b) { return a.addr < b.addr; });
    BuildHash();
    // this thread (the game's first) and every one started from now on
    uint32_t teb; __asm__ __volatile__("movl %%fs:0x18, %0" : "=r"(teb));
    rc_thread_start((void*)(uintptr_t)teb);
    Log("recomp: %d recompiled functions in use, %u entries inside them, %u hooked by Sherman", n, mod->ninner, (unsigned)s_hookStubs.size());
#if !defined(_WIN32)
    if (plat::IniGetInt(ini, "Debug", "RecompProfile", 0)) ProfStart();
#endif
}
void RecompReport() {
    if (s_on) Log("recomp: %u calls from recompiled code to other code, %u catch continuations, %u jumps into original code, %u calls left without returning", s_nativeCalls, s_continued, s_jumps, s_dropped);
}
