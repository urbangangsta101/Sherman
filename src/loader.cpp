// Sherman.exe entry point.
//
// Sherman reserves the address range the original game was built for (0x400000) inside its
// own executable, copies the user's RainbowSix.exe (v1.04) into it at start-up, and binds the
// game's imports itself. Imports that Sherman replaces (DirectDraw, the registry, window and
// cursor functions, ...) are bound straight to Sherman's code; everything else goes to the
// normal Windows DLLs. No game file is shipped with Sherman or modified on disk.
#include "objects.h"
#include "platform.h"
#include "platform_sdl.h"
#include "platform_text.h"
#include "gpu.h"
#include "gameimage.h"
#include "winabi_mm.h"

// defined by sherman.ld (i686 symbols carry a leading underscore)
extern "C" char _game_area_start[], _game_area_end[];

static const DWORD kGameBase = 0x400000;
// the game running: Rainbow Six v1.04 (RainbowSix.exe, Nov 1998), or with -missionpack the
// Eagle Watch mission pack (RainbowSixMP.exe, Dec 1998); see gameaddrs.h
const GameAddrs* g_game = &kRainbowSix;
bool g_missionPack = false;
#define kGameStamp (g_game->stamp)
#define kGameSize (g_game->imageSize)

struct Override { std::string dll, func; WORD ordinal; void* fn; };
static std::vector<Override> s_overrides;

void AddOverride(const char* dll, const char* func, void* fn) { s_overrides.push_back({ dll, func, 0, fn }); }
void AddOverrideOrdinal(const char* dll, WORD ord, void* fn) { s_overrides.push_back({ dll, "", ord, fn }); }

static void* FindOverride(const char* dll, const char* func, WORD ord) {
    for (auto& o : s_overrides) {
        if (_stricmp(o.dll.c_str(), dll) != 0) continue;
        if (func && !o.func.empty() && strcmp(o.func.c_str(), func) == 0) return o.fn;
        if (!func && o.ordinal && o.ordinal == ord) return o.fn;
    }
    return nullptr;
}

void* FindImportOverride(const char* dll, const char* func, WORD ord) { return FindOverride(dll, func, ord); }

static HMODULE s_gameRes = nullptr;              // RainbowSix.exe mapped as data, for its icon/cursors
HMODULE GameResourceModule() { return s_gameRes; }
DWORD GameImageBase() { return kGameBase; }

// The game writes a lot of debug text while loading missions; with no debugger attached this
// is wasted time (and very slow under Wine/Proton). Keep it only for verbose logging.
static void WINAPI Hook_OutputDebugStringA(LPCSTR s) {
    if (g_cfg.logLevel >= 3 && s) Log("game: %s", s);
}

void RegisterDDrawOverrides();
void RegisterRegistryOverrides();
void RegisterInputOverrides();
void RegisterCDAudioOverrides();
void RegisterVoiceStubs();

static void Fatal(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    Log("FATAL: %s", buf);
    plat::MessageBoxText(nullptr, buf, "Sherman", MB_ICONERROR | MB_OK);
    plat::ExitNow(1);
}

static std::string Lower(std::string v) { for (char& c : v) c = (char)tolower((unsigned char)c); return v; }
static bool FileExists(const std::string& p) {
    uint32_t err, a = plat::Attributes(p, err);
    return a != 0xFFFFFFFFu && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// Which real DLL serves a game import (the ones Sherman replaces never get here).
bool IsGameLibraryName(const char* name);
void* GameLibraryLoad(const char* name);
void* GameLibrarySymbol(const void* handle, const char* name);
static HMODULE ResolveModule(const char* dll) { return (HMODULE)plat::LibraryLoad(dll); }

// The game's code and data: built into Sherman.exe by sherman_setup.exe, or (for a copy of
// Sherman dropped into a game folder) read from RainbowSix.exe beside it.
static bool s_embedded = false;
bool GameIsEmbedded() { return s_embedded; }

static void LoadGameImage(const std::string& path) {
    GameImage img;
    std::string from;
    // the setup puts the game after Sherman's own program: [image][u32 size]["SHGAMEOV"], and
    // Eagle Watch's after that: [image][u32 size]["SHGAMEMP"]
    std::vector<uint8_t> embedded;
    bool hasMissionPack = false, anyEmbedded = false;
    // (the Linux build also takes the game built into a Windows Sherman.exe beside it: the
    // folder the Windows setup makes, run through Proton or Wine, serves both)
    std::vector<std::string> carriers = { plat::ProgramPath() };
#ifndef _WIN32
    carriers.push_back(GameDir() + "Sherman.exe");
#endif
    for (const std::string& carrier : carriers) {
        if (anyEmbedded) break;
        uint32_t ferr = 0;
        plat::File* f = plat::FileOpen(carrier, 1, 1, plat::OpenExisting, 0, ferr);
        uint64_t fsize = 0, fpos = 0;
        if (f && plat::FileSize(f, fsize) && fsize < 0xFFFFFFFFu) {
            uint32_t got = 0;
            DWORD end = (DWORD)fsize;   // the end of the part still to look at
            for (int part = 0; part < 2 && end > 12; part++) {
                uint8_t tail[12];
                if (!plat::FileSeek(f, end - 12, 0, fpos) || !plat::FileRead(f, tail, 12, got) || got != 12) break;
                bool mp = memcmp(tail + 4, "SHGAMEMP", 8) == 0, r6 = memcmp(tail + 4, "SHGAMEOV", 8) == 0;
                if (!mp && !r6) break;
                anyEmbedded = true;
                DWORD n = tail[0] | (tail[1] << 8) | (tail[2] << 16) | ((DWORD)tail[3] << 24);
                if (!n || n > end - 12) Fatal("The game built into Sherman.exe could not be read.\n\nRun the Sherman setup again.");
                if (mp) hasMissionPack = true;
                if (mp == g_missionPack) {
                    embedded.resize(n);
                    if (!plat::FileSeek(f, end - 12 - n, 0, fpos) || !plat::FileRead(f, embedded.data(), n, got) || got != n) embedded.clear();
                    if (embedded.empty()) Fatal("The game built into Sherman.exe could not be read.\n\nRun the Sherman setup again.");
                    break;
                }
                end -= 12 + n;
            }
        }
        if (f) plat::FileClose(f);
    }
    if (g_missionPack && embedded.empty() && anyEmbedded && !hasMissionPack)
        Fatal("Eagle Watch is not installed in this copy of Sherman.\n\nRun the Sherman setup again with \"Install Eagle Watch\" ticked.");
    if (!embedded.empty()) {
        if (!DeserializeGameImage(embedded.data(), embedded.size(), img))
            Fatal("The game built into Sherman.exe is damaged.\n\nRun sherman_setup.exe again.");
        s_embedded = true; from = "built into Sherman.exe";
    } else {
        uint32_t ferr = 0;
        plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, ferr);
        if (!f)
            Fatal("Could not find the game.\n\nRun sherman_setup.exe to install Sherman from your Rainbow Six folder, "
                  "or place Sherman.exe in your Rainbow Six folder, next to RainbowSix.exe.");
        uint64_t size64 = 0; uint32_t got = 0;
        bool sized = plat::FileSize(f, size64) && size64 < (256u << 20);
        std::vector<uint8_t> file(sized ? (size_t)size64 : 0);
        if (sized) plat::FileRead(f, file.data(), (uint32_t)file.size(), got);
        plat::FileClose(f);
        if (!sized || got != file.size()) Fatal("Could not read %s.", path.c_str());
        std::string why;
        if (!ParseGameExe(file, img, why, g_missionPack)) Fatal("%s cannot be used: %s.", path.c_str(), why.c_str());
        from = path;
        // its icon resources, for a game that asks for them (Sherman shows its own anyway)
        s_gameRes = (HMODULE)plat::LibraryLoadAsData(path);
    }
    Log("game: %s, timestamp 0x%08lx, image 0x%lx bytes at 0x%lx", from.c_str(), (unsigned long)img.stamp, (unsigned long)img.size, (unsigned long)kGameBase);
    if (g_missionPack && img.stamp == kEagleWatchGerman.stamp) g_game = &kEagleWatchGerman;
    if (img.stamp != kGameStamp || img.size != kGameSize)
        Fatal(g_missionPack ? "This is not a version of Eagle Watch that Sherman supports (English, French or German)." : "This is not the version of Rainbow Six that Sherman supports (v1.04).");
    Log("game: %s", g_game->name);

    // the reserved area must be exactly where Sherman's linker script put it
    if ((DWORD)(uintptr_t)_game_area_start != kGameBase + 0x1000 ||
        (DWORD)(uintptr_t)(_game_area_end - _game_area_start) < kGameSize - 0x1000)
        Fatal("Internal error: game area at %p is not where it must be.", _game_area_start);

    uint8_t* base = (uint8_t*)(uintptr_t)kGameBase;
    if (!plat::CodeOpen(base + 0x1000, kGameSize - 0x1000))
        Fatal("Could not prepare memory for the game (error %lu).", (unsigned long)plat::LastError());
    for (auto& sec : img.sections) {
        if (sec.rva < 0x1000 || sec.rva + sec.data.size() > kGameSize) Fatal("Unexpected section layout.");
        memcpy(base + sec.rva, sec.data.data(), sec.data.size());
        Log("  section %-8s at 0x%08lx, %lu bytes", sec.name.empty() ? "" : sec.name.c_str(), (unsigned long)(kGameBase + sec.rva), (unsigned long)sec.data.size());
    }

    // bind imports: Sherman's own replacements first, otherwise the system library
    int bound = 0, replaced = 0;
    std::string leftToWindows;                   // (the Stage 1 list: imports still bound to Windows)
    std::string curDll; HMODULE mod = nullptr; bool triedMod = false;
    for (auto& im : img.imports) {
        const char* dll = im.dll.c_str();
        const char* fname = im.ordinal ? nullptr : im.name.c_str();
        void* fn = FindOverride(dll, fname, im.ordinal);
        if (!fn && IsGameLibraryName(dll)) {
            // the game's own library (the voice codec): Sherman loads it itself (gamelib.cpp);
            // without it (or if it cannot be used), Sherman's stand-in
            static void* lib = nullptr; static bool tried = false;
            if (!tried) {
                tried = true; lib = GameLibraryLoad(dll);
                if (!lib) Log("%s not found or not usable: using Sherman's stand-in (no voice compression)", dll);
            }
            fn = lib ? GameLibrarySymbol(lib, fname ? fname : (const char*)(uintptr_t)im.ordinal)
                     : FindOverride("vct32150.dll#stub", nullptr, im.ordinal);
            if (!fn) Fatal("The game needs %s from %s, which is missing.", fname ? fname : "(ordinal)", dll);
        }
        if (fn) replaced++;
        else {
            if (_stricmp(curDll.c_str(), dll) != 0) { curDll = dll; triedMod = false; mod = nullptr; }
            if (!triedMod) {
                triedMod = true;
                mod = ResolveModule(dll);
                if (!mod) Fatal("The game needs %s, which could not be loaded.", dll);
            }
            fn = plat::LibrarySymbol(mod, fname ? fname : (const char*)(uintptr_t)im.ordinal);
            if (!fn) Fatal("The game needs %s from %s, which is missing.", fname ? fname : "(ordinal)", dll);
            leftToWindows += std::string(" ") + dll + ":" + (fname ? fname : ("#" + std::to_string(im.ordinal)).c_str());
            void* RouteImport(const char* dll, const char* name, WORD ord, void* fn);
            fn = RouteImport(dll, fname, im.ordinal, fn);         // still Windows: counted (see gameapi.cpp)
        }
        *(DWORD*)(base + im.iatRva) = (DWORD)(uintptr_t)fn;
        bound++;
    }
    Log("bound %d imports (%d handled by Sherman)", bound, replaced);
    if (!leftToWindows.empty()) Log("imports still bound to Windows:%s", leftToWindows.c_str());
    plat::CodeFlush(base, kGameSize);
}

// The game writes into its own data folder while loading levels. Inside Program Files,
// Windows silently diverts those writes to a hidden "VirtualStore" copy, which is what makes
// some characters vanish (e.g. the missing hostage in Ghost Dance).
static void CheckInstallFolder(const std::string& dir) {
    std::string lower = dir;
    for (char& c : lower) c = (char)tolower((unsigned char)c);
    if (lower.find("\\program files") == std::string::npos) return;
    std::string ini = dir + "Sherman.ini";
    if (plat::IniGetInt(ini, "Sherman", "ProgramFilesWarningShown", 0)) return;
    plat::IniSet(ini, "Sherman", "ProgramFilesWarningShown", "1");
    Log("warning: game is installed under Program Files");
    plat::MessageBoxText(nullptr,
        "Rainbow Six is installed inside Program Files.\n\n"
        "Windows does not let programs write there normally, and the game writes to its own data "
        "folder while loading missions. That is the cause of characters going missing (for example "
        "the fifth hostage in Ghost Dance).\n\n"
        "For best results, move the whole game folder somewhere else, such as C:\\Games\\Rainbow Six.\n\n"
        "This message is shown once.", "Sherman", MB_ICONWARNING | MB_OK);
}

// Crash reporter: logs serious exceptions with registers and the top of the stack, so a
// crash on any PC can be traced back to the exact place in the game or in Sherman.
static void CrashLogger(const plat::CrashInfo& c) {
    static int count = 0;
    if (++count > 8) return;
    Log("EXCEPTION 0x%08lx at eip=%08lx (%s) access %lu address %08lx", (unsigned long)c.code, (unsigned long)c.eip,
        c.eip >= 0x401000 && c.eip < 0x956000 ? "game" : "other", (unsigned long)c.accessKind, (unsigned long)c.address);
    Log("  eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx",
        (unsigned long)c.eax, (unsigned long)c.ebx, (unsigned long)c.ecx, (unsigned long)c.edx, (unsigned long)c.esi,
        (unsigned long)c.edi, (unsigned long)c.ebp, (unsigned long)c.esp);
    const uint32_t* sp = (const uint32_t*)(uintptr_t)c.esp;
    char line[512]; int n = 0;
    for (int i = 0; i < 48; i++) {
        if (!plat::MemAccessible(sp + i, 4, plat::MemRead)) break;
        n += snprintf(line + n, sizeof line - n, " %08lx", (unsigned long)sp[i]);
        if (i % 8 == 7) { Log("  stack+%02x:%s", (i - 7) * 4, line); n = 0; }
    }
    // in the recompiled code: which of the game's functions (the place, and those on the stack)
    {
        uint32_t RecompGuestOf(uint32_t host, uint32_t* off);
        uint32_t off = 0, g = RecompGuestOf(c.eip, &off);
        if (g) Log("  in the recompiled code of %08x (+%x)", g, off);
        std::string fs;
        for (int i = 0; i < 64; i++) {
            if (!plat::MemAccessible(sp + i, 4, plat::MemRead)) break;
            uint32_t o2 = 0, g2 = RecompGuestOf(sp[i], &o2);
            if (g2) { char b[40]; snprintf(b, sizeof b, " %08x(+%x)", g2, o2); fs += b; }
        }
        if (!fs.empty()) Log("  recompiled code on the stack:%s", fs.c_str());
    }
    // a place of the game's original code that Sherman no longer carries (0xF4, rc_retire.h):
    // the recompiled game has no way there, so it stops, saying where
    if (c.eip >= 0x401000 && c.eip < kGameBase + 0x1000 + (DWORD)(_game_area_end - _game_area_start) &&
        plat::MemAccessible((const void*)(uintptr_t)c.eip, 1, plat::MemRead) && *(const uint8_t*)(uintptr_t)c.eip == 0xF4) {
        Fatal("The game reached its original code at %08lx, which Sherman no longer carries (it runs the game only from its recompiled code), and has to stop.\n\n"
              "Please send ShermanCore.log (in Sherman's folder) to Sherman's author: it says where this happened.", (unsigned long)c.eip);
    }
}

// Hang reporter (Sherman.ini [Debug] HangReport=1): if the game stops showing new frames for 60 seconds, log where its main
// thread is, so a freeze can be traced without a debugger.
volatile DWORD g_lastPresentTick = 0;
volatile DWORD g_lastSteadyTick = 0;       // the last picture that came soon after the one before (renderer.cpp)
static int s_profileGap = 1500;
static void* s_mainThread = nullptr;
// Threads the game starts itself, so the load profiler can look at them as well.
static void* s_gameThreads[16]; static int s_gameThreadCount = 0;
// Constants.txt: the copy beside Sherman.exe always wins. If there is none, Data\Constants.txt is
// used, and failing that a copy built into Sherman.exe, if whoever compiled it embedded their own
// (make CONSTANTS=path; the published build carries none, being bring-your-own-files).
std::string ConstantsFallback() {
    static std::string chosen; static bool done = false;
    if (done) return chosen;
    done = true;
    std::string data = GameDir() + "Data\\Constants.txt";
    if (FileExists(data)) { chosen = data; Log("Constants.txt: using %s", data.c_str()); return chosen; }
    const void* g = nullptr; uint32_t n = 0;
    if (plat::ResourceData("CONSTANTS", 10, g, n)) {
        std::string out = plat::TempFolder() + "Sherman-Constants.txt";
        uint32_t err = 0, w = 0;
        plat::File* f = plat::FileOpen(out, 2, 0, plat::CreateAlways, 0, err);
        if (f) { plat::FileWrite(f, g, n, w); plat::FileClose(f); }
        if (w == n) { chosen = out; Log("Constants.txt: using the copy built into Sherman.exe"); return chosen; }
    }
    Log("Constants.txt: not found beside Sherman.exe or in Data");
    plat::MessageBoxText(nullptr, "Constants.txt was not found.\n\nCopy it from your Rainbow Six folder into the folder with Sherman.exe (or into its Data folder).",
                "Sherman", MB_OK | MB_ICONERROR);
    return chosen;
}
// The game's threads (started by Sherman, gameapi_runtime.cpp): kept for the load profiler.
void NoteGameThread(void* h) {
    if (h && s_gameThreadCount < 16) {
        s_gameThreads[s_gameThreadCount++] = plat::ThreadDuplicate(h);
    }
}
static uint32_t Watchdog(void*) {
    // Load profiler: whenever no frame has been shown for 1.5 s, sample the main thread and
    // log where it is (module of the current instruction, Sherman's own caller, game callers).
    // (Each sample is taken while the thread is stopped: plat::ThreadSample copies the raw
    // registers and stack, examined here after it resumes.)
    static uint32_t stackCopy[40][1024];
    static uint32_t eips[40]; static int words[40];
    for (;;) {
        plat::SleepMs(500);
        // (a stall: no picture for the gap, or pictures only now and then, as while the game
        // loads and only its half-second timer redraws: g_lastSteadyTick is the last picture that
        // came within a quarter of a second of the one before)
        extern volatile DWORD g_lastSteadyTick;
        DWORD last = g_lastSteadyTick;
        if (!last || plat::TickCount() - last < (DWORD)s_profileGap) continue;
        static int reports = 0;
        if (++reports > 40) continue;                     // (a window left minimised: not the whole log)
        int samples = 0;
        static int tids[40];
        for (int i = 0; i < 40; i++) {
            int ti = i % (s_gameThreadCount + 1);
            void* th = ti == 0 ? s_mainThread : s_gameThreads[ti - 1];
            tids[samples] = ti;
            if (plat::ThreadSample(th, eips[samples], stackCopy[samples], 1024, words[samples])) samples++;
            plat::SleepMs(25);
        }
        std::map<std::string, int> hist;
        for (int i = 0; i < samples; i++) {
            uint32_t eip = eips[i];
            char b[200]; int n = snprintf(b, sizeof b, "T%d ", tids[i]);
            uint32_t mbase = 0;
            std::string mname = plat::ModuleAt(eip, mbase);
            size_t sl = mname.find_last_of("\\/");
            std::string base = sl == std::string::npos ? mname : mname.substr(sl + 1);
            n += snprintf(b + n, sizeof b - n, "%s+%lx", base.c_str(), (unsigned long)(mbase ? eip - mbase : eip));
            bool own = eip >= 0x956000 && eip < 0x99b000; int found = 0;
            // (the game's functions: in its recompiled code, the function and those on the stack)
            uint32_t RecompGuestOf(uint32_t host, uint32_t* off);
            uint32_t goff = 0, gfn = RecompGuestOf(eip, &goff);
            if (gfn) { n += snprintf(b + n, sizeof b - n, " in %08lx", (unsigned long)gfn); found++; }
            for (int k = 0; k < words[i] && found < 4; k++) {
                uint32_t v = stackCopy[i][k];
                if (!own && v >= 0x956000 && v < 0x99b000) { n += snprintf(b + n, sizeof b - n, " <sherman:%08lx", (unsigned long)v); own = true; }
                if (v >= 0x401000 && v < 0x841000) { n += snprintf(b + n, sizeof b - n, " <%08lx", (unsigned long)v); found++; continue; }
                uint32_t o2 = 0, g2 = RecompGuestOf(v, &o2);
                if (g2 && g2 != gfn) { n += snprintf(b + n, sizeof b - n, " <%08lx", (unsigned long)g2); found++; gfn = g2; }
            }
            hist[b]++;
        }
        std::string out;
        for (auto& h : hist) { char b[240]; snprintf(b, sizeof b, "\n    %3d %s", h.second, h.first.c_str()); out += b; }
        Log("profile (no steady pictures for %lu ms):%s", plat::TickCount() - last, out.c_str());
    }
    return 0;
}

namespace gpu { bool DumpShaders(const char* path); }
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmdLine, int) {
    if (cmdLine && strncmp(cmdLine, "--dump-shaders ", 15) == 0) return gpu::DumpShaders(cmdLine + 15) ? 0 : 1;   // build step
    // without this, Windows display scaling (125%, 150%...) would blur the image and
    // misplace the mouse
    plat::DpiAware();
    {   // Sherman.ini [Platform] Window=SDL: the game's window, messages and input on SDL3 (platform_sdl_window.cpp)
        sdlw::g_on = Lower(plat::IniGet(GameDir() + "Sherman.ini", "Platform", "Window", "")) == "sdl";
        // [Platform] Text=Sherman: the game's text drawn by Sherman (textdraw.cpp), not Windows
        textdraw::g_on = Lower(plat::IniGet(GameDir() + "Sherman.ini", "Platform", "Text", "")) == "sherman";
        // [Platform] Renderer=OpenGL: the renderer through OpenGL (gpu_gl.cpp), on the SDL window
        gpu::g_openGL = Lower(plat::IniGet(GameDir() + "Sherman.ini", "Platform", "Renderer", "")) == "opengl";
#ifndef _WIN32
        sdlw::g_on = textdraw::g_on = gpu::g_openGL = true;     // (Linux: always SDL3, Sherman's text and OpenGL)
#endif
    }
    // [Debug] OneCPU=1: the game (and Sherman) on one processor core only, as the computers of
    // 1998 had: a test for faults that come from the game's threads running at the same time
    bool oneCpu = plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "OneCPU", 0) != 0;
    if (oneCpu) plat::OneCpuOnly();
    plat::SetTimerResolution(1, true);   // 1 ms timer resolution for Sleep-based frame pacing
    std::string dir = GameDir();
    plat::CurrentDirSet(dir);
    LogInit();
    if (oneCpu) Log("[Debug] OneCPU=1: on one processor core only");
    plat::CrashWatch(CrashLogger);
    if (sdlw::g_on) Log("window: SDL3 ([Platform] Window=SDL)");
    if (gpu::g_openGL && !sdlw::g_on) { gpu::g_openGL = false; Log("renderer: OpenGL needs [Platform] Window=SDL; using Direct3D 11"); }
    if (gpu::g_openGL) Log("renderer: OpenGL ([Platform] Renderer=OpenGL)");
    if (textdraw::g_on) {
        Log("text: drawn by Sherman ([Platform] Text=Sherman)");
        textdraw::g_on = false; plat::TextCompareWithWindows(); textdraw::g_on = true;   // (each way, then Sherman's)
    }
    ConfigLoad();
    CheckInstallFolder(dir);

    RegisterDDrawOverrides();
    RegisterRegistryOverrides();
    RegisterInputOverrides();
    RegisterCDAudioOverrides();
    void RegisterVideoOverrides();
    RegisterVideoOverrides();
    void RegisterSoundOverrides();
    RegisterSoundOverrides();
    RegisterVoiceStubs();
    void RegisterAmStreamOverrides(); RegisterAmStreamOverrides();
    AddOverride("KERNEL32.dll", "OutputDebugStringA", (void*)Hook_OutputDebugStringA);
    void RegisterGameApi();
    RegisterGameApi();
    void RegisterLibraryApi(); RegisterLibraryApi();
    bool voiceTest = plat::IniGetInt(dir + "Sherman.ini", "Debug", "VoiceSelfTest", 0) != 0;
    void GameLibraryCountCalls(bool on); if (voiceTest) GameLibraryCountCalls(true);

    {   // Sherman.exe -missionpack: Eagle Watch
        std::string cl = plat::CommandLine(); for (auto& c : cl) c = (char)tolower((unsigned char)c);
        if (cl.find("-missionpack") != std::string::npos) { g_missionPack = true; g_game = &kEagleWatch; }
    }
    if (g_missionPack) {
        void MissionPackStart(const std::string& dir); MissionPackStart(dir);

        LoadGameImage(FileExists(dir + "mpack\\RainbowSixMP.exe") ? dir + "mpack\\RainbowSixMP.exe" : dir + "RainbowSixMP.exe");
    } else
    LoadGameImage(dir + "RainbowSix.exe");
    if (voiceTest) { void VoiceSelfTest(); VoiceSelfTest(); }
    void StartFilmAreas(); StartFilmAreas();     // the films' picture areas, in the background
    int hooks = plat::IniGetInt(dir + "Sherman.ini", "Debug", "GameHooks", 1);   // 0: none (for comparisons)
    if (hooks) {
    void InstallCameraHooks();
    InstallCameraHooks();
    void InstallGamepadHooks(); InstallGamepadHooks();
    void InstallConstantsHooks();
    InstallConstantsHooks();
    void InstallScreenshotHook(); InstallScreenshotHook();
    void InstallTexAnimHook(); InstallTexAnimHook();
    void InstallMultiplayerFixes(); InstallMultiplayerFixes();
    } else Log("game hooks: none ([Debug] GameHooks=0)");

    // Stage 3 test builds (make linux-recomp): the recompiled game in place of the original
    { void RecompStart(const std::string&); RecompStart(dir + "Sherman.ini"); }

    typedef void (*Entry)();
    Entry entry = (Entry)(uintptr_t)(kGameBase + g_game->entryRva);
    s_mainThread = plat::ThreadSelf();
    if (plat::IniGetInt(dir + "Sherman.ini", "Debug", "LoadProfiler", 1))
    { s_profileGap = plat::IniGetInt(dir + "Sherman.ini", "Debug", "LoadProfilerGapMs", 1500);
        uint32_t tid = 0; plat::ThreadStart(Watchdog, nullptr, tid); }
    Log("starting game");
    entry();            // the game's own start-up code; it ends the process itself
    return 0;
}

#ifndef _WIN32
// Linux: the program starts in main; the platform layer prepares the process as Windows would
// have it for the game and runs WinMain on the game's first thread (platform_linux.cpp)
#include "platform_linux.h"
static int ShermanMain(const char* cmdLine) { return WinMain(nullptr, nullptr, (LPSTR)cmdLine, 0); }
int main(int argc, char** argv) { plat::LinuxMain(argc, argv, ShermanMain); }
#endif
