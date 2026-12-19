// Sherman - what only the Linux build's start-up needs from its platform layer
// (platform_linux.cpp, platform_linux_seh.cpp).
#pragma once
#include <cstdint>

namespace plat {
// Prepares the process as Windows would have it for the game (the game's address range kept
// free, the upper 2 GB of addresses kept out of use, the thread block and exception chain of
// each thread, Windows' floating-point settings), then runs fn on a thread of the game's own,
// with its stack where Windows would put it, and ends the program with its result.
[[noreturn]] void LinuxMain(int argc, char** argv, int (*fn)(const char* cmdLine));

// ---- the game's exceptions (platform_linux_seh.cpp): Windows' structured exception handling,
// for the game's code and its C runtime (its frames chained from the thread block's first word)
void ThreadBlockStart(uint32_t stackLow, uint32_t stackHigh);   // this thread's block (fs:) and FPU
void ThreadBlockEnd();
void ExceptionsStart();                     // the fault signals become Windows' exceptions
void* UnwindFunction();                     // Windows' RtlUnwind
struct CrashInfo;
void CrashWatchSet(void (*fn)(const CrashInfo&));
void* TopFilterSet(void* fn);               // the game's SetUnhandledExceptionFilter
void RaiseGameException(uint32_t code, uint32_t flags, uint32_t n, const uintptr_t* args);
// stops a thread for a moment (a signal) and copies where it is
bool SampleThread(unsigned long pthread, uint32_t& eip, uint32_t* stack, int maxWords, int& words);
}
