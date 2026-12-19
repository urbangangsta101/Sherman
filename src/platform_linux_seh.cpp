// Sherman - Linux backend: each thread's Windows thread block and the game's exceptions.
//
// The game's code (and its C runtime, statically linked) keeps a chain of exception frames at
// fs:[0], Windows' thread block: every function with a __try or C++ object to clean up links a
// frame on entry. On Linux the fs register is free (the C library keeps its own thread data
// at gs), so each thread gets a small block of its own through set_thread_area, its fs pointing
// at it as on Windows. Exceptions are then dispatched as Windows does: RaiseException (C++'s
// throw, the C runtime's own) walks the chain calling each frame's handler; RtlUnwind calls the
// handlers of the frames being left and takes them off; a fault (SIGSEGV, SIGILL, SIGFPE)
// becomes an exception with Windows' code, dispatched on the faulting thread's own stack after
// the signal handler returns, and the thread carries on from the context a handler leaves.
#include "common.h"
#include "platform.h"
#include "platform_linux.h"
#include <asm/ldt.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <cstddef>

// Windows' structures (i386)
struct _EXCEPTION_RECORD {
    uint32_t ExceptionCode, ExceptionFlags;
    _EXCEPTION_RECORD* ExceptionRecord;
    uint32_t ExceptionAddress, NumberParameters;
    uint32_t ExceptionInformation[15];
};
struct _CONTEXT {
    uint32_t ContextFlags, Dr0, Dr1, Dr2, Dr3, Dr6, Dr7;
    struct { uint32_t ControlWord, StatusWord, TagWord, ErrorOffset, ErrorSelector, DataOffset, DataSelector;
             uint8_t RegisterArea[80]; uint32_t Cr0NpxState; } FloatSave;
    uint32_t SegGs, SegFs, SegEs, SegDs, Edi, Esi, Ebx, Edx, Ecx, Eax, Ebp, Eip, SegCs, EFlags, Esp, SegSs;
    uint8_t ExtendedRegisters[512];
};
static_assert(sizeof(_EXCEPTION_RECORD) == 80, "EXCEPTION_RECORD");
static_assert(offsetof(_CONTEXT, SegGs) == 0x8C && offsetof(_CONTEXT, Edi) == 0x9C && offsetof(_CONTEXT, Eip) == 0xB8 &&
              offsetof(_CONTEXT, Esp) == 0xC4 && sizeof(_CONTEXT) == 0x2CC, "CONTEXT");
typedef _EXCEPTION_RECORD ExRecord;
typedef _CONTEXT ExContext;

namespace {
const uint32_t kEndOfChain = 0xFFFFFFFFu;
const uint32_t kUnwinding = 2, kExitUnwind = 4, kNonContinuable = 1, kNestedCall = 0x10;
struct Frame { Frame* next; void* handler; };
// the thread block: only the start is Windows' (the game reads fs:[0] alone; the rest is kept
// as Windows has it for anything that looks)
struct ThreadBlock {
    uint32_t exceptList;            // 0x00
    uint32_t stackBase, stackLimit; // 0x04, 0x08
    uint32_t subSystemTib, fiberData, arbitrary;
    ThreadBlock* self;              // 0x18
    uint32_t envPointer, processId, threadId;   // 0x1c, 0x20, 0x24
    uint32_t rest[1014];
};
static_assert(offsetof(ThreadBlock, self) == 0x18 && sizeof(ThreadBlock) == 4096, "thread block");

thread_local ThreadBlock* t_block = nullptr;
thread_local uint32_t t_stackLow = 0, t_stackHigh = 0;
int s_entry = -1;                   // the GDT thread-storage entry used for fs (the same in every thread)
void (*s_crashWatch)(const plat::CrashInfo&) = nullptr;
void* s_topFilter = nullptr;

inline ThreadBlock* Block() { return t_block; }
}

// calls a frame's handler (cdecl, four arguments) keeping every register of the caller's, and
// putting the stack pointer back whatever the handler does with it
extern "C" int sh_call_handler(void* fn, void* rec, void* frame, void* ctx, void* disp);
asm(".text\n.globl sh_call_handler\n.type sh_call_handler,@function\nsh_call_handler:\n"
    "    pushl %ebp\n    movl %esp, %ebp\n    pushl %ebx\n    pushl %esi\n    pushl %edi\n"
    "    pushl 24(%ebp)\n    pushl 20(%ebp)\n    pushl 16(%ebp)\n    pushl 12(%ebp)\n"
    "    call *8(%ebp)\n"
    "    leal -12(%ebp), %esp\n    popl %edi\n    popl %esi\n    popl %ebx\n    popl %ebp\n    ret\n");

// carries on from a context: every integer register, the flags, the stack pointer and eip
extern "C" void sh_resume(const ExContext* c) __attribute__((noreturn));
asm(".text\n.globl sh_resume\n.type sh_resume,@function\nsh_resume:\n"
    "    movl 4(%esp), %eax\n"
    "    movl 0xC4(%eax), %ecx\n    subl $16, %ecx\n"            // the new stack, four words below its top:
    "    movl 0xAC(%eax), %edx\n    movl %edx, 0(%ecx)\n"         //   ecx
    "    movl 0xB0(%eax), %edx\n    movl %edx, 4(%ecx)\n"         //   eax
    "    movl 0xC0(%eax), %edx\n    movl %edx, 8(%ecx)\n"         //   eflags
    "    movl 0xB8(%eax), %edx\n    movl %edx, 12(%ecx)\n"        //   eip
    "    movl 0xA8(%eax), %edx\n    movl 0xA4(%eax), %ebx\n    movl 0xA0(%eax), %esi\n"
    "    movl 0x9C(%eax), %edi\n    movl 0xB4(%eax), %ebp\n"
    "    movl %ecx, %esp\n    popl %ecx\n    popl %eax\n    popfl\n    ret\n");

extern "C" void rc_thread_start(void*);

namespace plat {

void ThreadBlockStart(uint32_t stackLow, uint32_t stackHigh) {
    if (t_block) return;
    void* m = mmap(nullptr, sizeof(ThreadBlock), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return;
    ThreadBlock* b = (ThreadBlock*)m;
    b->exceptList = kEndOfChain;
    b->stackBase = stackHigh; b->stackLimit = stackLow;
    b->self = b;
    b->processId = (uint32_t)getpid(); b->threadId = (uint32_t)syscall(SYS_gettid);
    user_desc d = {};
    d.entry_number = (unsigned)s_entry;
    d.base_addr = (unsigned)(uintptr_t)b;
    d.limit = sizeof(ThreadBlock) - 1;
    d.seg_32bit = 1; d.contents = 0; d.read_exec_only = 0; d.limit_in_pages = 0; d.seg_not_present = 0; d.useable = 1;
    if (syscall(SYS_set_thread_area, &d) != 0) { munmap(m, sizeof(ThreadBlock)); return; }
    if (s_entry < 0) s_entry = (int)d.entry_number;       // (the first thread: the kernel's choice)
    uint16_t sel = (uint16_t)((d.entry_number << 3) | 3);
    __asm__ __volatile__("movw %0, %%fs" : : "r"(sel));
    t_block = b; t_stackLow = stackLow; t_stackHigh = stackHigh;
    rc_thread_start(b);       // (Stage 3: the recompiled code's thread state, when it runs)
    // Windows' floating point: 53-bit precision, all exceptions masked (Linux starts at 64-bit)
    uint16_t cw = 0x27F;
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}
void ThreadBlockEnd() {
    // (the block stays mapped: anything of the thread's still pointing at it stays valid)
    t_block = nullptr;
}

// Windows calls each handler with a frame of its own on top of the chain (RtlpExecuteHandler2):
// an exception raised while the handler runs meets it first and is told it is nested (its
// handler answers ExceptionNestedException, naming the frame whose handler was running). The C
// runtime counts on that frame: a catch's _UnwindNestedFrames keeps it (the chain's top as it
// starts) and puts it back on top once RtlUnwind has taken off the frames above the catching one,
// and _JumpToContinuation takes it off again. Without it, the catching frame itself was put back
// on top of itself (its next pointing at itself) when it was the chain's top, and the C runtime's
// next steps read a broken chain (a crash after "HUMANPLAN: Error reading plan" in training).
struct NestedFrame { Frame f; Frame* establisher; };
extern "C" int sh_nested_handler(ExRecord* rec, Frame* frame, ExContext*, uint32_t* disp) {
    if (rec->ExceptionFlags & (kUnwinding | kExitUnwind)) return 1;      // ExceptionContinueSearch
    if (disp) *disp = (uint32_t)(uintptr_t)((NestedFrame*)frame)->establisher;
    return 2;                                                            // ExceptionNestedException
}

static bool Dispatch(ExRecord* rec, ExContext* ctx) {
    ThreadBlock* b = Block();
    if (!b) return false;
    Frame* f = (Frame*)(uintptr_t)b->exceptList;
    uint32_t nested = 0;                // (a frame up to which the exception is nested in another's handling)
    int guard = 0;
    while ((uint32_t)(uintptr_t)f != kEndOfChain && f && guard++ < 100000) {
        if ((uint32_t)(uintptr_t)f < t_stackLow || (uint32_t)(uintptr_t)f >= t_stackHigh) {
            Log("exceptions: a frame (%p) outside the thread's stack ends the search", (void*)f);
            return false;
        }
        if ((uint32_t)(uintptr_t)f == nested) { rec->ExceptionFlags &= ~kNestedCall; nested = 0; }
        uint32_t disp = 0;
        NestedFrame nf;
        nf.f.handler = (void*)sh_nested_handler; nf.establisher = f;
        nf.f.next = (Frame*)(uintptr_t)b->exceptList; b->exceptList = (uint32_t)(uintptr_t)&nf;
        int r = sh_call_handler(f->handler, rec, f, ctx, &disp);
        b->exceptList = (uint32_t)(uintptr_t)nf.f.next;     // (as Windows: the chain under its frame, as it is now)
        if (r == 0) {                       // ExceptionContinueExecution
            if (rec->ExceptionFlags & kNonContinuable) {
                Log("exceptions: a handler continued after an exception that cannot be continued (0x%08x)", rec->ExceptionCode);
                plat::ExitNow(rec->ExceptionCode);
            }
            return true;
        }
        if (r == 2) { rec->ExceptionFlags |= kNestedCall; if (disp > nested) nested = disp; }   // ExceptionNestedException
        else if (r != 1) { Log("exceptions: a handler answered %d", r); plat::ExitNow(rec->ExceptionCode); }
        f = f->next;
    }
    return false;
}

// no handler took it: the game's top-level filter (its C runtime's), as Windows' UnhandledExceptionFilter
static void Unhandled(ExRecord* rec, ExContext* ctx) {
    Log("exceptions: 0x%08x at %08x was not handled", rec->ExceptionCode, rec->ExceptionAddress);
    if (s_topFilter) {
        EXCEPTION_POINTERS ep = { rec, ctx };
        int r = sh_call_handler(s_topFilter, &ep, nullptr, nullptr, nullptr);
        if (r == -1) sh_resume(ctx);        // EXCEPTION_CONTINUE_EXECUTION
    }
    plat::ExitNow(rec->ExceptionCode);
}

void RaiseGameException(uint32_t code, uint32_t flags, uint32_t n, const uintptr_t* args) {
    ExRecord rec = {};
    rec.ExceptionCode = code; rec.ExceptionFlags = flags & kNonContinuable;
    rec.ExceptionAddress = (uint32_t)(uintptr_t)__builtin_return_address(0);
    if (n > 15) n = 15;
    rec.NumberParameters = args ? n : 0;
    for (uint32_t i = 0; i < rec.NumberParameters; i++) rec.ExceptionInformation[i] = (uint32_t)args[i];
    ExContext ctx = {};
    ctx.ContextFlags = 0x10007;
    ctx.Eip = rec.ExceptionAddress;
    ctx.Esp = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    ctx.Ebp = ctx.Esp;
    if (Dispatch(&rec, &ctx)) return;      // continued: RaiseException returns
    Unhandled(&rec, &ctx);
}

}  // namespace plat

// RtlUnwind(target frame, target ip, record, return value), stdcall: the frames above the target
// are told they are being left (their handlers called with the unwinding flag) and taken off the
// chain; it then returns to its caller (the target ip the game's C runtime gives is that return
// address) with eax set to the return value
extern "C" uint32_t __attribute__((stdcall)) sh_rtl_unwind(Frame* target, void* ip, ExRecord* rec, uint32_t ret) {
    ThreadBlock* b = Block();
    void* back = __builtin_return_address(0);
    if (ip && ip != back) LogOnce("seh-unwind-ip", "exceptions: RtlUnwind asked to go on at %p (its caller is at %p)", ip, back);
    ExRecord local = {};
    if (!rec) { local.ExceptionCode = 0xC0000027; local.ExceptionAddress = (uint32_t)(uintptr_t)back; rec = &local; }
    rec->ExceptionFlags |= kUnwinding | (target ? 0 : kExitUnwind);
    ExContext ctx = {};
    ctx.ContextFlags = 0x10007; ctx.Eax = ret; ctx.Eip = (uint32_t)(uintptr_t)back;
    if (!b) return ret;
    Frame* f = (Frame*)(uintptr_t)b->exceptList;
    while ((uint32_t)(uintptr_t)f != kEndOfChain && f && f != target) {
        uint32_t disp = 0;
        sh_call_handler(f->handler, rec, f, &ctx, &disp);
        b->exceptList = (uint32_t)(uintptr_t)f->next;
        f = f->next;
    }
    return ret;
}

namespace plat {
void* UnwindFunction() { return (void*)sh_rtl_unwind; }
void CrashWatchSet(void (*fn)(const CrashInfo&)) { s_crashWatch = fn; }
void* TopFilterSet(void* fn) { void* old = s_topFilter; s_topFilter = fn; return old; }
}

// ---- faults
namespace {
struct FaultBlock {                 // laid on the faulting thread's stack
    uint32_t returnAddress;         // (none: the dispatch never returns)
    FaultBlock* arg;
    ExRecord rec;
    ExContext ctx;
};
}
extern "C" void sh_fault_dispatch(FaultBlock* b) {
    if (plat::Dispatch(&b->rec, &b->ctx)) sh_resume(&b->ctx);
    plat::Unhandled(&b->rec, &b->ctx);
}

static void OnFault(int sig, siginfo_t* si, void* ucv) {
    ucontext_t* uc = (ucontext_t*)ucv;
    greg_t* g = uc->uc_mcontext.gregs;
    uint32_t code = 0xC0000005, access = 0, address = (uint32_t)(uintptr_t)si->si_addr;
    if (sig == SIGSEGV || sig == SIGBUS) {
        uint32_t err = (uint32_t)g[REG_ERR];
        access = (err & 2) ? 1 : (g[REG_TRAPNO] == 14 && (err & 16)) ? 8 : 0;
    } else if (sig == SIGILL) code = 0xC000001D;
    else if (sig == SIGFPE) {
        switch (si->si_code) {
        case FPE_INTDIV: code = 0xC0000094; break;
        case FPE_INTOVF: code = 0xC0000095; break;
        case FPE_FLTDIV: code = 0xC000008E; break;
        case FPE_FLTOVF: code = 0xC0000091; break;
        case FPE_FLTUND: code = 0xC0000093; break;
        case FPE_FLTRES: code = 0xC000008F; break;
        case FPE_FLTINV: default: code = 0xC0000090; break;
        }
    }
    if (s_crashWatch) {
        plat::CrashInfo i = { code, (uint32_t)g[REG_EIP], (uint32_t)g[REG_ESP], (uint32_t)g[REG_EBP], (uint32_t)g[REG_EAX], (uint32_t)g[REG_EBX],
                              (uint32_t)g[REG_ECX], (uint32_t)g[REG_EDX], (uint32_t)g[REG_ESI], (uint32_t)g[REG_EDI], access, address };
        s_crashWatch(i);
    }
    uint32_t esp = (uint32_t)g[REG_ESP];
    if (!t_block || esp < t_stackLow + 16384 || esp > t_stackHigh) {
        // not a thread of the game's (or its stack is used up): the system's own end of the program
        signal(sig, SIG_DFL);
        return;
    }
    FaultBlock* b = (FaultBlock*)(uintptr_t)((esp - sizeof(FaultBlock) - 64) & ~15u);
    memset(b, 0, sizeof *b);
    b->arg = b;
    b->rec.ExceptionCode = code;
    b->rec.ExceptionAddress = (uint32_t)g[REG_EIP];
    if (code == 0xC0000005) { b->rec.NumberParameters = 2; b->rec.ExceptionInformation[0] = access; b->rec.ExceptionInformation[1] = address; }
    ExContext& c = b->ctx;
    c.ContextFlags = 0x1001F;      // CONTEXT_FULL | CONTEXT_FLOATING_POINT | CONTEXT_DEBUG_REGISTERS
    c.SegGs = (uint32_t)g[REG_GS] & 0xFFFF; c.SegFs = (uint32_t)g[REG_FS] & 0xFFFF;
    c.SegEs = (uint32_t)g[REG_ES] & 0xFFFF; c.SegDs = (uint32_t)g[REG_DS] & 0xFFFF;
    c.Edi = (uint32_t)g[REG_EDI]; c.Esi = (uint32_t)g[REG_ESI]; c.Ebx = (uint32_t)g[REG_EBX]; c.Edx = (uint32_t)g[REG_EDX];
    c.Ecx = (uint32_t)g[REG_ECX]; c.Eax = (uint32_t)g[REG_EAX]; c.Ebp = (uint32_t)g[REG_EBP]; c.Eip = (uint32_t)g[REG_EIP];
    c.SegCs = (uint32_t)g[REG_CS] & 0xFFFF; c.EFlags = (uint32_t)g[REG_EFL]; c.Esp = esp; c.SegSs = (uint32_t)g[REG_SS] & 0xFFFF;
    if (uc->uc_mcontext.fpregs) {
        c.FloatSave.ControlWord = uc->uc_mcontext.fpregs->cw; c.FloatSave.StatusWord = uc->uc_mcontext.fpregs->sw;
        c.FloatSave.TagWord = uc->uc_mcontext.fpregs->tag;
        memcpy(c.FloatSave.RegisterArea, uc->uc_mcontext.fpregs->_st, 80);
    }
    // the thread goes on in the dispatch, on its own stack, once this handler returns
    g[REG_ESP] = (greg_t)(uintptr_t)b;
    g[REG_EIP] = (greg_t)(uintptr_t)sh_fault_dispatch;
    g[REG_EFL] &= ~(greg_t)0x400;          // (direction flag clear, as a function expects)
}

// ---- thread samples (the load profiler): the thread copies its own place on a signal
namespace {
sem_t s_sampleDone;
volatile uint32_t s_sampleEip; uint32_t* volatile s_sampleStack; volatile int s_sampleMax, s_sampleWords;
pthread_mutex_t s_sampleMx = PTHREAD_MUTEX_INITIALIZER;
int SampleSignal() { return SIGRTMIN + 4; }
}
static void OnSample(int, siginfo_t*, void* ucv) {
    greg_t* g = ((ucontext_t*)ucv)->uc_mcontext.gregs;
    s_sampleEip = (uint32_t)g[REG_EIP];
    uint32_t sp = (uint32_t)g[REG_ESP], top = t_stackHigh;
    int n = 0;
    if (top > sp) { uint32_t avail = (top - sp) / 4; n = (int)(avail < (uint32_t)s_sampleMax ? avail : (uint32_t)s_sampleMax); memcpy(s_sampleStack, (const void*)(uintptr_t)sp, (size_t)n * 4); }
    s_sampleWords = n;
    sem_post(&s_sampleDone);
}

namespace plat {
void ExceptionsStart() {
    struct sigaction sa = {};
    sa.sa_sigaction = OnFault;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr); sigaction(SIGFPE, &sa, nullptr);
    sem_init(&s_sampleDone, 0, 0);
    struct sigaction ss = {};
    ss.sa_sigaction = OnSample; ss.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&ss.sa_mask);
    sigaction(SampleSignal(), &ss, nullptr);
    signal(SIGPIPE, SIG_IGN);              // (a closed connection is an error code, as on Windows)
}
bool SampleThread(unsigned long th, uint32_t& eip, uint32_t* stack, int maxWords, int& words) {
    pthread_mutex_lock(&s_sampleMx);
    s_sampleStack = stack; s_sampleMax = maxWords; s_sampleWords = 0;
    while (sem_trywait(&s_sampleDone) == 0) {}
    bool ok = pthread_kill((pthread_t)th, SampleSignal()) == 0;
    if (ok) {
        timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 200000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        ok = sem_timedwait(&s_sampleDone, &ts) == 0;
    }
    if (ok) { eip = s_sampleEip; words = s_sampleWords; }
    pthread_mutex_unlock(&s_sampleMx);
    return ok;
}
}
