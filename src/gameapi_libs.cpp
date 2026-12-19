// Sherman - the system functions only the game's own libraries use (the Voxware voice codec,
// vct32150.dll, and its codec plug-in MVoice.vxp; see gamelib.cpp). The game itself does not
// import these; the libraries share all the others with it.
//   KERNEL32   thread-local storage, GetCurrentThreadId, SetLastError, semaphores and
//              WaitForSingleObject, Global* memory, GetSystemInfo, GetSystemDirectoryA,
//              GetLocaleInfoA/W, SetErrorMode
//   USER32     the codec's hidden window for its own recording and playback (RegisterClassA,
//              UnregisterClassA, CreateWindowExA, SetWindowLongA) and wsprintfA
//   WINMM      the wave devices, for the same recording and playback
// The game uses only the codec's compression and decompression; the recording and playback
// parts are there because the libraries ask for them.
#include "common.h"
#include "platform.h"
#include "winabi_mm.h"
#include <cstdarg>
#include <string>

void AddOverride(const char* dll, const char* func, void* fn);
bool IsGameEvent(void* h);
bool IsGameThread(void* h);

// ------------------------------------------------------------------ KERNEL32
static DWORD WINAPI Api_GetCurrentThreadId() { return plat::ThreadCurrentId(); }
static void WINAPI Api_SetLastError(DWORD e) { plat::LastErrorSet(e); }
static DWORD WINAPI Api_TlsAlloc() { return plat::TlsSlotAlloc(); }
static BOOL WINAPI Api_TlsFree(DWORD i) { return plat::TlsSlotFree(i); }
static BOOL WINAPI Api_TlsSetValue(DWORD i, LPVOID v) { return plat::TlsSlotSet(i, v); }
static LPVOID WINAPI Api_TlsGetValue(DWORD i) { return plat::TlsSlotGet(i); }
static HANDLE WINAPI Api_CreateSemaphoreA(LPSECURITY_ATTRIBUTES a, LONG initial, LONG maximum, LPCSTR name) {
    return (HANDLE)plat::SemaphoreCreate(a, initial, maximum, name);
}
static BOOL WINAPI Api_ReleaseSemaphore(HANDLE h, LONG n, LPLONG prev) { return plat::SemaphoreRelease(h, n, (long*)prev); }
static DWORD WINAPI Api_WaitForSingleObject(HANDLE h, DWORD ms) {
    if (IsGameEvent(h)) {                       // (one of the events Sherman makes for the game)
        plat::Event* e = (plat::Event*)h;
        int r = plat::WaitEvents(&e, 1, false, ms == INFINITE ? plat::kWaitForever : ms);
        return r == 0 ? WAIT_OBJECT_0 : r == -1 ? WAIT_TIMEOUT : WAIT_FAILED;
    }
    if (IsGameThread(h)) return plat::ThreadWait((plat::Thread*)h, ms) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
    return plat::HandleWait(h, ms);             // (its semaphores)
}
static HGLOBAL WINAPI Api_GlobalAlloc(UINT f, SIZE_T n) { return (HGLOBAL)plat::GlobalMemAlloc(f, (uint32_t)n); }
static HGLOBAL WINAPI Api_GlobalReAlloc(HGLOBAL h, SIZE_T n, UINT f) { return (HGLOBAL)plat::GlobalMemReAlloc(h, (uint32_t)n, f); }
static HGLOBAL WINAPI Api_GlobalFree(HGLOBAL h) { return (HGLOBAL)plat::GlobalMemFree(h); }
static LPVOID WINAPI Api_GlobalLock(HGLOBAL h) { return plat::GlobalMemLock(h); }
static BOOL WINAPI Api_GlobalUnlock(HGLOBAL h) { return plat::GlobalMemUnlock(h); }
static HGLOBAL WINAPI Api_GlobalHandle(LPCVOID p) { return (HGLOBAL)plat::GlobalMemHandle(p); }
static void WINAPI Api_GetSystemInfo(LPSYSTEM_INFO si) { plat::SystemInfo(si); }
static UINT WINAPI Api_GetSystemDirectoryA(LPSTR buf, UINT n) { return plat::SystemFolder(buf, n); }
static int WINAPI Api_GetLocaleInfoA(LCID lc, LCTYPE t, LPSTR buf, int n) { return plat::LocaleInfo(lc, t, buf, n, false); }
static int WINAPI Api_GetLocaleInfoW(LCID lc, LCTYPE t, LPWSTR buf, int n) { return plat::LocaleInfo(lc, t, buf, n, true); }
static UINT WINAPI Api_SetErrorMode(UINT m) { return plat::ErrorModeSet(m); }

// The codec looks for its plug-ins (*.VXP) only in the system folder and then the Windows folder,
// where the 1998 installer put MVoice.vxp. Installs today keep it in the game's folder (and the
// system folders of 64-bit Windows are not the game's to write), so when neither has one, the
// game's folder is searched too; the codec then asks for it by a path in the Windows folder,
// which LoadLibraryA finds in the game's folder (gamelib.cpp).
void* FindImportOverride(const char* dll, const char* func, WORD ord);
static bool IsPluginSearch(const char* pat, std::string& dir) {
    std::string p = pat ? pat : "";
    size_t s = p.find_last_of("\\/");
    if (s == std::string::npos || _stricmp(p.c_str() + s + 1, "*.VXP") != 0) return false;
    dir = p.substr(0, s);
    return true;
}
static HANDLE WINAPI Api_FindFirstFileA_Lib(LPCSTR pat, LPWIN32_FIND_DATAA d) {
    typedef HANDLE(WINAPI * Find)(LPCSTR, LPWIN32_FIND_DATAA);
    static Find find = (Find)FindImportOverride("KERNEL32.dll", "FindFirstFileA", 0);
    typedef BOOL(WINAPI * Close)(HANDLE);
    static Close close = (Close)FindImportOverride("KERNEL32.dll", "FindClose", 0);
    HANDLE h = find(pat, d);
    std::string dir;
    if (h != INVALID_HANDLE_VALUE || !IsPluginSearch(pat, dir)) return h;
    char win[MAX_PATH], sys[MAX_PATH];
    uint32_t nw = plat::WindowsFolder(win, sizeof win), ns = plat::SystemFolder(sys, sizeof sys);
    if (!nw || nw >= sizeof win || !ns || ns >= sizeof sys || _stricmp(dir.c_str(), win) != 0) return h;   // (the last folder it tries)
    WIN32_FIND_DATAA t;
    HANDLE inSys = find((std::string(sys) + "\\*.VXP").c_str(), &t);
    if (inSys != INVALID_HANDLE_VALUE) { close(inSys); return h; }      // (it found them there)
    HANDLE g = find((GameDir() + "*.VXP").c_str(), d);
    if (g != INVALID_HANDLE_VALUE) Log("libraries: the voice codec's plug-in comes from the game's folder (%s)", d->cFileName);
    return g;
}

// ------------------------------------------------------------------ USER32
static ATOM WINAPI Api_RegisterClassA(const WNDCLASSA* wc) { return wc ? plat::RegisterWindowClassPlain(wc) : 0; }
static BOOL WINAPI Api_UnregisterClassA(LPCSTR name, HINSTANCE inst) { return plat::UnregisterWindowClass(name, inst); }
// (a plain window: the game's CreateWindowExA makes the game's window, input.cpp)
static HWND WINAPI Api_CreateWindowExA_Lib(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                           HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    Log("libraries: a window of class %s", ((uintptr_t)cls >> 16) ? cls : "(atom)");
    return (HWND)plat::WindowCreatePlain(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
}
static LONG WINAPI Api_SetWindowLongA(HWND h, int i, LONG v) { return plat::WindowLongSet(h, i, v); }

// wsprintfA: Windows' own small printf (at most 1024 characters out; integers, characters and
// strings, no floating point). Each conversion is handed to snprintf with Windows' meaning.
static int __cdecl Api_wsprintfA(LPSTR out, LPCSTR fmt, ...) {
    va_list ap; va_start(ap, fmt);
    std::string o;
    for (const char* p = fmt; p && *p; ) {
        if (*p != '%') { o += *p++; continue; }
        const char* start = p++;
        std::string spec = "%";
        while (*p == '-' || *p == '#' || *p == '0') spec += *p++;
        while (*p >= '0' && *p <= '9') spec += *p++;
        if (*p == '.') { spec += *p++; while (*p >= '0' && *p <= '9') spec += *p++; }
        bool wide = false, narrow = false;
        if (*p == 'l' || *p == 'L') { wide = true; p++; }          // (l: long for numbers, wide for s/c)
        else if (*p == 'h') { narrow = true; p++; }
        char c = *p ? *p++ : 0;
        char buf[1100];
        switch (c) {
        case 'd': case 'i': snprintf(buf, sizeof buf, (spec + "d").c_str(), va_arg(ap, int)); o += buf; break;
        case 'u': snprintf(buf, sizeof buf, (spec + "u").c_str(), va_arg(ap, unsigned)); o += buf; break;
        case 'x': case 'X': snprintf(buf, sizeof buf, (spec + c).c_str(), va_arg(ap, unsigned)); o += buf; break;
        case 'c': case 'C': {
            unsigned v = va_arg(ap, unsigned);
            bool w = (c == 'C') ? !narrow : wide;
            int ch = w ? (v < 256 ? (int)v : '?') : (int)(uint8_t)v;
            snprintf(buf, sizeof buf, (spec + "c").c_str(), ch); o += buf; break;
        }
        case 's': case 'S': {
            bool w = (c == 'S') ? !narrow : wide;
            std::string s;
            if (w) { const WCHAR* ws = va_arg(ap, const WCHAR*); if (!ws) s = "(null)"; else for (; *ws; ws++) s += (*ws < 256) ? (char)*ws : '?'; }
            else { const char* ns = va_arg(ap, const char*); s = ns ? ns : "(null)"; }
            snprintf(buf, sizeof buf, (spec + "s").c_str(), s.c_str()); o += buf; break;
        }
        case '%': o += '%'; break;
        case 0: o.append(start, p - start); break;
        default: o.append(start, p - start); break;                // (unknown: written as it is)
        }
    }
    va_end(ap);
    if (o.size() > 1024) o.resize(1024);
    memcpy(out, o.c_str(), o.size() + 1);
    return (int)o.size();
}

// ------------------------------------------------------------------ WINMM: wave devices
static MMRESULT WINAPI Api_waveOutOpen(LPHWAVEOUT h, UINT id, LPCWAVEFORMATEX f, DWORD_PTR cb, DWORD_PTR u, DWORD fl) {
    return plat::WaveOpen(false, (void**)h, id, f, cb, u, fl);
}
static MMRESULT WINAPI Api_waveOutClose(HWAVEOUT h) { return plat::WaveClose(false, h); }
static MMRESULT WINAPI Api_waveOutPrepareHeader(HWAVEOUT h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(false, h, w, n, 0); }
static MMRESULT WINAPI Api_waveOutUnprepareHeader(HWAVEOUT h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(false, h, w, n, 1); }
static MMRESULT WINAPI Api_waveOutWrite(HWAVEOUT h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(false, h, w, n, 2); }
static MMRESULT WINAPI Api_waveOutReset(HWAVEOUT h) { return plat::WaveControl(false, h, 0); }
static MMRESULT WINAPI Api_waveOutPause(HWAVEOUT h) { return plat::WaveControl(false, h, 1); }
static MMRESULT WINAPI Api_waveOutRestart(HWAVEOUT h) { return plat::WaveControl(false, h, 2); }
static MMRESULT WINAPI Api_waveInOpen(LPHWAVEIN h, UINT id, LPCWAVEFORMATEX f, DWORD_PTR cb, DWORD_PTR u, DWORD fl) {
    return plat::WaveOpen(true, (void**)h, id, f, cb, u, fl);
}
static MMRESULT WINAPI Api_waveInClose(HWAVEIN h) { return plat::WaveClose(true, h); }
static MMRESULT WINAPI Api_waveInPrepareHeader(HWAVEIN h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(true, h, w, n, 0); }
static MMRESULT WINAPI Api_waveInUnprepareHeader(HWAVEIN h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(true, h, w, n, 1); }
static MMRESULT WINAPI Api_waveInAddBuffer(HWAVEIN h, LPWAVEHDR w, UINT n) { return plat::WaveHeader(true, h, w, n, 2); }
static MMRESULT WINAPI Api_waveInReset(HWAVEIN h) { return plat::WaveControl(true, h, 0); }
static MMRESULT WINAPI Api_waveInStart(HWAVEIN h) { return plat::WaveControl(true, h, 3); }

void RegisterLibraryApi() {
    const char* k = "KERNEL32.dll";
    AddOverride(k, "GetCurrentThreadId", (void*)Api_GetCurrentThreadId);
    AddOverride(k, "SetLastError", (void*)Api_SetLastError);
    AddOverride(k, "TlsAlloc", (void*)Api_TlsAlloc);
    AddOverride(k, "TlsFree", (void*)Api_TlsFree);
    AddOverride(k, "TlsSetValue", (void*)Api_TlsSetValue);
    AddOverride(k, "TlsGetValue", (void*)Api_TlsGetValue);
    AddOverride(k, "CreateSemaphoreA", (void*)Api_CreateSemaphoreA);
    AddOverride(k, "ReleaseSemaphore", (void*)Api_ReleaseSemaphore);
    AddOverride(k, "WaitForSingleObject", (void*)Api_WaitForSingleObject);
    AddOverride(k, "GlobalAlloc", (void*)Api_GlobalAlloc);
    AddOverride(k, "GlobalReAlloc", (void*)Api_GlobalReAlloc);
    AddOverride(k, "GlobalFree", (void*)Api_GlobalFree);
    AddOverride(k, "GlobalLock", (void*)Api_GlobalLock);
    AddOverride(k, "GlobalUnlock", (void*)Api_GlobalUnlock);
    AddOverride(k, "GlobalHandle", (void*)Api_GlobalHandle);
    AddOverride(k, "GetSystemInfo", (void*)Api_GetSystemInfo);
    AddOverride(k, "GetSystemDirectoryA", (void*)Api_GetSystemDirectoryA);
    AddOverride(k, "GetLocaleInfoA", (void*)Api_GetLocaleInfoA);
    AddOverride(k, "GetLocaleInfoW", (void*)Api_GetLocaleInfoW);
    AddOverride(k, "SetErrorMode", (void*)Api_SetErrorMode);
    AddOverride("lib:KERNEL32.dll", "FindFirstFileA", (void*)Api_FindFirstFileA_Lib);
    const char* u = "USER32.dll";
    AddOverride(u, "RegisterClassA", (void*)Api_RegisterClassA);
    AddOverride(u, "UnregisterClassA", (void*)Api_UnregisterClassA);
    AddOverride("lib:USER32.dll", "CreateWindowExA", (void*)Api_CreateWindowExA_Lib);
    AddOverride(u, "SetWindowLongA", (void*)Api_SetWindowLongA);
    AddOverride(u, "wsprintfA", (void*)Api_wsprintfA);
    const char* m = "WINMM.dll";
    AddOverride(m, "waveOutOpen", (void*)Api_waveOutOpen);
    AddOverride(m, "waveOutClose", (void*)Api_waveOutClose);
    AddOverride(m, "waveOutPrepareHeader", (void*)Api_waveOutPrepareHeader);
    AddOverride(m, "waveOutUnprepareHeader", (void*)Api_waveOutUnprepareHeader);
    AddOverride(m, "waveOutWrite", (void*)Api_waveOutWrite);
    AddOverride(m, "waveOutReset", (void*)Api_waveOutReset);
    AddOverride(m, "waveOutPause", (void*)Api_waveOutPause);
    AddOverride(m, "waveOutRestart", (void*)Api_waveOutRestart);
    AddOverride(m, "waveInOpen", (void*)Api_waveInOpen);
    AddOverride(m, "waveInClose", (void*)Api_waveInClose);
    AddOverride(m, "waveInPrepareHeader", (void*)Api_waveInPrepareHeader);
    AddOverride(m, "waveInUnprepareHeader", (void*)Api_waveInUnprepareHeader);
    AddOverride(m, "waveInAddBuffer", (void*)Api_waveInAddBuffer);
    AddOverride(m, "waveInReset", (void*)Api_waveInReset);
    AddOverride(m, "waveInStart", (void*)Api_waveInStart);
}
