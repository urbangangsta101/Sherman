// Sherman - checks the Linux build's Windows exception handling (platform_linux_seh.cpp):
// RaiseException dispatched to a frame on fs:[0] and continued, a fault (a read of address 0)
// turned into an access violation whose handler moves the thread on, and RtlUnwind calling the
// handlers of the frames it takes off the chain.
//   g++ -m32 -O2 -mincoming-stack-boundary=2 -std=c++17 -fno-exceptions -Isrc test/seh_linux.cpp src/platform_linux_seh.cpp -lpthread -o /tmp/seh && /tmp/seh
#include "common.h"
#include "platform.h"
#include "platform_linux.h"
#include <pthread.h>
#include <unistd.h>
#include <cstdarg>

void Log(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
void LogOnce(const char*, const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
namespace plat { [[noreturn]] void ExitNow(uint32_t code) { printf("ExitNow(0x%x)\n", code); fflush(stdout); _exit(1); } }

struct Rec { uint32_t code, flags; void* rec; uint32_t addr, n; uint32_t info[15]; };
struct Frame { Frame* next; void* handler; };
static uint32_t ReadFs0() { uint32_t v; __asm__ __volatile__("movl %%fs:0, %0" : "=r"(v)); return v; }
static void WriteFs0(uint32_t v) { __asm__ __volatile__("movl %0, %%fs:0" : : "r"(v) : "memory"); }

static int s_calls = 0; static uint32_t s_seenCode = 0, s_seenFlags = 0;
extern "C" int __cdecl H_continue(Rec* r, Frame*, void*, void*) { s_calls++; s_seenCode = r->code; s_seenFlags = r->flags; return 0; }
extern "C" int __cdecl H_skipFault(Rec* r, Frame*, uint8_t* ctx, void*) {
    s_calls++; s_seenCode = r->code;
    if (r->code != 0xC0000005) return 1;
    *(uint32_t*)(ctx + 0xB8) += 5;                     // past "mov eax, [0]" (5 bytes)
    *(uint32_t*)(ctx + 0xB0) = 42;                     // eax
    return 0;
}
static int s_unwound = 0;
extern "C" int __cdecl H_unwind(Rec* r, Frame*, void*, void*) { if (r->flags & 2) s_unwound++; return 1; }

static int s_fail = 0;
static void Check(bool ok, const char* what) { printf("%s: %s\n", ok ? "ok  " : "FAIL", what); if (!ok) s_fail++; }

static void* Run(void*) {
    pthread_attr_t a; void* lo; size_t size; pthread_getattr_np(pthread_self(), &a); pthread_attr_getstack(&a, &lo, &size);
    plat::ThreadBlockStart((uint32_t)(uintptr_t)lo, (uint32_t)((uintptr_t)lo + size));
    Check(ReadFs0() == 0xFFFFFFFFu, "a new thread's chain is empty (fs:[0] = -1)");
    uint16_t cw; __asm__ __volatile__("fnstcw %0" : "=m"(cw));
    Check(cw == 0x27F, "Windows' floating-point control word (0x27f)");

    // 1. RaiseException, continued by the handler
    Frame f1 = { (Frame*)(uintptr_t)ReadFs0(), (void*)H_continue };
    WriteFs0((uint32_t)(uintptr_t)&f1);
    uintptr_t args[2] = { 7, 9 };
    plat::RaiseGameException(0xE0001234, 0, 2, args);
    Check(s_calls == 1 && s_seenCode == 0xE0001234 && s_seenFlags == 0, "RaiseException reaches the handler and continues");
    WriteFs0((uint32_t)(uintptr_t)f1.next);

    // 2. a fault, handled: the thread goes on past the faulting instruction with eax = 42
    s_calls = 0;
    Frame f2 = { (Frame*)(uintptr_t)ReadFs0(), (void*)H_skipFault };
    WriteFs0((uint32_t)(uintptr_t)&f2);
    uint32_t eax;
    __asm__ __volatile__(".byte 0xa1, 0, 0, 0, 0" : "=a"(eax) : : "memory");    // mov eax, [0]
    Check(s_calls == 1 && s_seenCode == 0xC0000005 && eax == 42, "a fault becomes an access violation and is continued");
    WriteFs0((uint32_t)(uintptr_t)f2.next);

    // 3. RtlUnwind to the older of two frames: the newer one's handler is told, and taken off
    Frame older = { (Frame*)(uintptr_t)ReadFs0(), (void*)H_unwind };
    Frame newer = { &older, (void*)H_unwind };
    WriteFs0((uint32_t)(uintptr_t)&newer);
    typedef uint32_t (__attribute__((stdcall)) *Unwind)(Frame*, void*, void*, uint32_t);
    uint32_t r = ((Unwind)plat::UnwindFunction())(&older, nullptr, nullptr, 0x55);
    Check(s_unwound == 1 && ReadFs0() == (uint32_t)(uintptr_t)&older && r == 0x55, "RtlUnwind leaves the newer frame, tells its handler");
    WriteFs0((uint32_t)(uintptr_t)older.next);
    return nullptr;
}

int main() {
    plat::ExceptionsStart();
    pthread_t t; pthread_create(&t, nullptr, Run, nullptr); pthread_join(t, nullptr);
    printf(s_fail ? "%d FAILED\n" : "all passed\n", s_fail);
    return s_fail != 0;
}
