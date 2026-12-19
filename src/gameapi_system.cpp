// Sherman - the game's remaining system calls on Sherman's own layer (see platform.h):
//   libraries        LoadLibraryA / GetProcAddress / GetModuleHandleA / FreeLibrary (the dial-up
//                    connection check for multiplayer, Rasapi32.dll; the C runtime's MessageBox
//                    and IsProcessorFeaturePresent look-ups)
//   errors           GetLastError, FormatMessageA (the options' "error getting current directory")
//   system           GetTimeZoneInformation (the C runtime's local time), GetWindowsDirectoryA
//                    (the TEMP folder), CreateProcessA (the game starting another program)
//   exceptions       RaiseException, SetUnhandledExceptionFilter, UnhandledExceptionFilter (the
//                    C runtime's); RtlUnwind: it unwinds to its caller's own frame, so the game
//                    reaches it by a plain jump (no frame of Sherman's in between) to the address
//                    Sherman's layer gives
//   volume, beep     GetVolumeInformationA, MessageBeep (as Windows answers them; nothing else
//                    changes)
//   COM              CoInitialize, CoUninitialize (Eagle Watch's)
#include "common.h"
#include "platform.h"

void AddOverride(const char* dll, const char* func, void* fn);

// The game's own libraries (the voice codec and its plug-ins) are Sherman's to load (gamelib.cpp);
// anything else is the system's.
bool IsGameLibraryName(const char* name);
void* GameLibraryLoad(const char* name);
bool IsGameLibrary(const void* handle);
void* GameLibraryFind(const char* name);
void* GameLibrarySymbol(const void* handle, const char* name);
static HMODULE WINAPI Api_LoadLibraryA(LPCSTR n) {
    if (IsGameLibraryName(n)) {
        void* l = GameLibraryLoad(n);
        Log("libraries: %s %s", n, l ? "loaded by Sherman" : "could not be loaded");
        if (!l) plat::LastErrorSet(ERROR_MOD_NOT_FOUND);
        return (HMODULE)l;
    }
    void* l = plat::LibraryLoad(n);
    Log("game: loads %s%s", n ? n : "(null)", l ? "" : " (not found)");
    return (HMODULE)l;
}
static FARPROC WINAPI Api_GetProcAddress(HMODULE m, LPCSTR n) {
    if (IsGameLibrary(m)) {
        void* f = GameLibrarySymbol(m, n);
        if (!f) plat::LastErrorSet(ERROR_PROC_NOT_FOUND);
        return (FARPROC)f;
    }
    return (FARPROC)plat::LibrarySymbol(m, n);
}
static HMODULE WINAPI Api_GetModuleHandleA(LPCSTR n) {
    if (n && IsGameLibraryName(n)) {
        void* l = GameLibraryFind(n);
        if (!l) plat::LastErrorSet(ERROR_MOD_NOT_FOUND);
        return (HMODULE)l;
    }
    return (HMODULE)plat::ModuleFind(n);
}
static BOOL WINAPI Api_FreeLibrary(HMODULE m) {
    bool GameLibraryRelease(const void* handle);
    if (IsGameLibrary(m)) return GameLibraryRelease(m) ? TRUE : FALSE;
    return plat::LibraryFree(m);
}
static DWORD WINAPI Api_GetLastError() { return plat::LastError(); }
static DWORD WINAPI Api_FormatMessageA(DWORD f, LPCVOID src, DWORD code, DWORD lang, LPSTR buf, DWORD size, va_list* args) {
    return plat::ErrorText(f, src, code, lang, buf, size, args);
}
static DWORD WINAPI Api_GetTimeZoneInformation(LPTIME_ZONE_INFORMATION i) { return plat::TimeZone(i); }
static UINT WINAPI Api_GetWindowsDirectoryA(LPSTR b, UINT n) { return plat::WindowsFolder(b, n); }
static BOOL WINAPI Api_CreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit,
                                      DWORD f, LPVOID env, LPCSTR dir, LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi) {
    Log("game: starts %s", cmd ? cmd : app ? app : "(null)");
    return plat::ProcessStart(app, cmd, pa, ta, inherit != 0, f, env, dir, si, pi);
}
static void WINAPI Api_RaiseException(DWORD code, DWORD f, DWORD n, const ULONG_PTR* args) { plat::RaiseError(code, f, n, (const uintptr_t*)args); }
static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI Api_SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER fn) {
    return (LPTOP_LEVEL_EXCEPTION_FILTER)plat::CrashHandlerSet((void*)fn);
}
static LONG WINAPI Api_UnhandledExceptionFilter(EXCEPTION_POINTERS* ep) { return plat::CrashHandlerDefault(ep); }

extern "C" { void* g_unwindEntry = nullptr; void Api_RtlUnwind(); }
#ifdef _WIN32
asm(".text\n.globl _Api_RtlUnwind\n_Api_RtlUnwind:\n    jmp *_g_unwindEntry\n");
#else   // (no leading underscore on ELF symbols)
asm(".text\n.globl Api_RtlUnwind\nApi_RtlUnwind:\n    jmp *g_unwindEntry\n");
#endif
static BOOL WINAPI Api_GetVolumeInformationA(LPCSTR root, LPSTR name, DWORD ns, LPDWORD serial, LPDWORD mc, LPDWORD f, LPSTR fs, DWORD fss) {
    return plat::VolumeInfo(root, name, ns, (uint32_t*)serial, (uint32_t*)mc, (uint32_t*)f, fs, fss);
}
static BOOL WINAPI Api_MessageBeep(UINT t) { return plat::Beep(t); }
static HRESULT WINAPI Api_CoInitialize(LPVOID r) { return plat::ComStart(r); }
static void WINAPI Api_CoUninitialize() { plat::ComStop(); }

void RegisterSystemApi() {
    g_unwindEntry = plat::UnwindEntry();
    if (g_unwindEntry) AddOverride("KERNEL32.dll", "RtlUnwind", (void*)Api_RtlUnwind);
    AddOverride("KERNEL32.dll", "GetVolumeInformationA", (void*)Api_GetVolumeInformationA);
    AddOverride("USER32.dll", "MessageBeep", (void*)Api_MessageBeep);
    AddOverride("OLE32.dll", "CoInitialize", (void*)Api_CoInitialize);       // (Eagle Watch)
    AddOverride("OLE32.dll", "CoUninitialize", (void*)Api_CoUninitialize);
    const char* k = "KERNEL32.dll";
    AddOverride(k, "LoadLibraryA", (void*)Api_LoadLibraryA);
    AddOverride(k, "GetProcAddress", (void*)Api_GetProcAddress);
    AddOverride(k, "GetModuleHandleA", (void*)Api_GetModuleHandleA);
    AddOverride(k, "FreeLibrary", (void*)Api_FreeLibrary);
    AddOverride(k, "GetLastError", (void*)Api_GetLastError);
    AddOverride(k, "FormatMessageA", (void*)Api_FormatMessageA);
    AddOverride(k, "GetTimeZoneInformation", (void*)Api_GetTimeZoneInformation);
    AddOverride(k, "GetWindowsDirectoryA", (void*)Api_GetWindowsDirectoryA);
    AddOverride(k, "CreateProcessA", (void*)Api_CreateProcessA);
    AddOverride(k, "RaiseException", (void*)Api_RaiseException);
    AddOverride(k, "SetUnhandledExceptionFilter", (void*)Api_SetUnhandledExceptionFilter);
    AddOverride(k, "UnhandledExceptionFilter", (void*)Api_UnhandledExceptionFilter);
}
