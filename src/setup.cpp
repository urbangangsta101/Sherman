// Sherman-vX.XX-Windows-x86_64.exe (Sherman setup) - installs Sherman from an existing Rainbow Six (v1.04) folder.
//
// Asks for the Rainbow Six folder (source) and where Sherman should go (destination), then:
//   - writes Sherman.exe there, with the game's code and data from the source's RainbowSix.exe
//     built into it (only its code, constants and data, and the list of system functions it
//     calls; see gameimage.h), so the new folder has one program and no RainbowSix.exe;
//   - copies the data folder; of data\save only dummy.sav, unless "Migrate saved campaigns" is
//     ticked (then also each saved campaign: data\save\<name>.cmp and its <name> folder;
//     nothing else, so no key maps or settings come over);
//   - of data\plan only the game's own plans, unless "Migrate custom plans" is ticked (then
//     also every other file there: plans made with the game's planning screen);
//   - copies the MUSIC folder; if there is no music, makes an empty MUSIC folder with a note;
//   - copies Constants.txt from the source folder into the new data folder.
// The source can also be the GOG installer (setup_tom_clancys_rainbow_six_*.exe): the game's
// files are unpacked from it (gogsetup.cpp) into a folder inside the destination, installed from
// there as above, and that folder is deleted.
// Nothing in the source folder is changed.
//
//   - Eagle Watch (the official mission pack), if "Install Eagle Watch" is ticked: from the
//     Rainbow Six folder when the mission pack is installed there (RainbowSixMP.exe), otherwise
//     from the mission pack's CD or a copy of it. Its program is built into Sherman.exe as well
//     (Sherman.exe -missionpack runs it; an "Eagle Watch" shortcut is made), and its own files
//     go to mpack (Sherman reads them over data\ while Eagle Watch runs). Only the
//     language of the Rainbow Six folder is taken from the CD (English and French share one
//     program; German has its own).
//
// Also usable without the window: Sherman-vX.XX-Windows-x86_64.exe --source <folder> --dest <folder>
//   [--migrate] [--plans] [--eaglewatch [<Eagle Watch CD folder>]] [--ewmigrate] [--ewplans]
//   [--language english|french|german]
#include <windows.h>
#include <richedit.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <cstdio>
#include "setup_core.h"
#include <set>
#include <math.h>

#ifndef SHERMAN_VERSION
#define SHERMAN_VERSION "?"
#endif

static const char* kTitle = "Sherman Setup";
enum { ID_SRC = 101, ID_SRCB, ID_SRCI, ID_DST, ID_DSTB, ID_MIGRATE, ID_OK, ID_CANCEL, ID_STATUS, ID_PROGRESS, ID_PLANS,
       ID_EW, ID_EWSRC, ID_EWB, ID_EWNOTE, ID_EWLANG, ID_EWSAVES, ID_EWPLANS };
enum { WM_STATUS = WM_APP + 1, WM_PROGRESS, WM_FINISHED };

static HWND s_wnd, s_status, s_progress, s_src, s_dst, s_migrate, s_ok, s_cancel;
static std::string s_srcDir, s_dstDir;
static HWND s_plans;
static bool s_doPlans = false;
// Eagle Watch
static HWND s_ew, s_ewSrc, s_ewBrowse, s_ewNote, s_ewLang, s_ewSaves, s_ewPlans;
static bool s_doEW = false, s_doEwSaves = false, s_doEwPlans = false;
static std::string s_ewDir;              // the mission pack's CD (or a copy); empty: installed in the Rainbow Six folder
static std::string s_language;           // english, french or german ("" = from the Rainbow Six folder)
static bool s_doMigrate = false, s_quiet = false, s_busy = false, s_installed = false;
static std::string s_defaultDst;    // the window's suggested destination: "Sherman" beside the setup
static std::string s_log;

// ------------------------------------------------------------------ small helpers
using namespace sfs;
#define kLanguages kSetupLanguages
#define EagleWatchInstalledIn SetupEagleWatchInstalledIn
#define EagleWatchMedia SetupEagleWatchMedia
#define DetectLanguage SetupDetectLanguage
#define DetectEwLanguage SetupDetectEwLanguage
#define HasCampaigns SetupHasCampaigns
#define HasOwnPlans SetupHasOwnPlans

// a line in the window's box (from the installing thread too); an error's line is red
static void StatusLine(const std::string& s, bool error) {
    s_log += s + "\r\n";
    if (s_quiet) { printf("%s\n", s.c_str()); fflush(stdout); return; }
    PostMessageA(s_wnd, WM_STATUS, error ? 1 : 0, (LPARAM)new std::string(s));
}
static void Status(const std::string& s) { StatusLine(s, false); }
static void StatusError(const std::string& s) { StatusLine(s, true); }
static void Progress(int done, int total) { if (!s_quiet) PostMessageA(s_wnd, WM_PROGRESS, done, total); }

static bool MakeShortcut(const std::string& lnk, const std::string& target, const std::string& args, const std::string& dir, const std::string& desc) {
    IShellLinkA* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkA, (void**)&sl))) return false;
    sl->SetPath(target.c_str()); sl->SetArguments(args.c_str()); sl->SetWorkingDirectory(dir.c_str());
    sl->SetDescription(desc.c_str()); sl->SetIconLocation(target.c_str(), 0);
    IPersistFile* pf = nullptr; bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        wchar_t w[MAX_PATH * 2]; MultiByteToWideChar(CP_ACP, 0, lnk.c_str(), -1, w, MAX_PATH * 2);
        ok = SUCCEEDED(pf->Save(w, TRUE)); pf->Release();
    }
    sl->Release();
    return ok;
}

// ------------------------------------------------------------------ the installation (setup_core.cpp)
// what the Windows setup does its own way: Sherman.exe from its RUNTIME resource, FFmpeg's DLLs
// from its own resources, the "Eagle Watch" shortcut
static bool WriteProgram(const std::string& dst, const std::vector<uint8_t>& tail) {
    HRSRC r = FindResourceA(nullptr, "RUNTIME", MAKEINTRESOURCEA(10));
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    if (!g) { StatusError("This setup program is damaged (Sherman is missing from it)."); return false; }
    const uint8_t* rt = (const uint8_t*)LockResource(g);
    std::vector<uint8_t> out(rt, rt + SizeofResource(nullptr, r));
    out.insert(out.end(), tail.begin(), tail.end());                // the game, after Sherman's own program
    if (!WriteAll(dst + "Sherman.exe", out.data(), out.size())) { StatusError("Could not write " + dst + "Sherman.exe (is Sherman running?)"); return false; }
    return true;
}
static bool WriteLibraries(const std::string& dst) {
    // FFmpeg (LGPL 2.1): the film decoder for replacement films and Eagle Watch's films
    static const char* kFF[][2] = { { "FF_AVUTIL", "avutil-59.dll" }, { "FF_SWRESAMPLE", "swresample-5.dll" }, { "FF_SWSCALE", "swscale-8.dll" },
                                    { "FF_AVCODEC", "avcodec-61.dll" }, { "FF_AVFORMAT", "avformat-61.dll" } };
    for (auto& e : kFF) {
        HRSRC fr = FindResourceA(nullptr, e[0], MAKEINTRESOURCEA(10));
        HGLOBAL fg = fr ? LoadResource(nullptr, fr) : nullptr;
        if (!fg) { StatusError("This setup program is damaged (FFmpeg is missing from it)."); return false; }
        if (!WriteAll(dst + e[1], LockResource(fg), SizeofResource(nullptr, fr))) { StatusError(std::string("Could not write ") + dst + e[1]); return false; }
    }
    Status("  FFmpeg film decoder written (avcodec, avformat, avutil, swscale, swresample).");
    return true;
}
static std::string MakeLaunchers(const std::string& dst, bool ew) {
    if (ew && MakeShortcut(dst + "Eagle Watch.lnk", dst + "Sherman.exe", "-missionpack", dst, "Tom Clancy's Rainbow Six: Eagle Watch (Sherman)"))
        return "  Made the \"Eagle Watch\" shortcut (Sherman.exe -missionpack).";
    return "";
}
// TinyCC (LGPL 2.1, a program of its own: run, not linked in) from the setup's resources
static bool WriteCompiler(const std::string& work) {
    static const char* kTcc[][2] = { { "TCC_EXE", "tcc.exe" }, { "TCC_LIB", "libtcc1.a" } };
    for (auto& e : kTcc) {
        HRSRC r = FindResourceA(nullptr, e[0], MAKEINTRESOURCEA(10));
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        if (!g || !WriteAll(work + e[1], LockResource(g), SizeofResource(nullptr, r))) return false;
    }
    return true;
}
static bool RunCompiler(const std::string& work, const std::vector<std::string>& args, std::string& output) {
    std::string cmd = "\"" + work + "tcc.exe\"";
    for (auto& a : args) cmd += " \"" + a + "\"";
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { output = "no pipe"; return false; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = {}; si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi = {};
    std::vector<char> line(cmd.begin(), cmd.end()); line.push_back(0);
    BOOL ok = CreateProcessA((work + "tcc.exe").c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                             nullptr, work.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); output = "it could not be started"; return false; }
    char buf[4096]; DWORD n;
    while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) if (output.size() < 65536) output.append(buf, n);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code == 0;
}
static void HostStatus(const std::string& s, bool error) { StatusLine(s, error); }
static const SetupHost kHost = { HostStatus, Progress, "Sherman.exe", WriteProgram, WriteLibraries, MakeLaunchers,
    "Run Sherman.exe there to play.",
    "Run Sherman.exe there to play, or the Eagle Watch shortcut (Sherman.exe -missionpack) for the mission pack.", true,
    WriteCompiler, RunCompiler };
static bool InstallFromSource() {
    SetupOptions o;
    o.src = s_srcDir; o.dst = s_dstDir; o.defaultDst = s_defaultDst; o.ewDir = s_ewDir; o.language = s_language;
    o.migrate = s_doMigrate; o.plans = s_doPlans; o.ew = s_doEW; o.ewSaves = s_doEwSaves; o.ewPlans = s_doEwPlans; o.quiet = s_quiet;
    return SetupInstall(o, kHost);
}
static DWORD WINAPI InstallThread(LPVOID) {
    bool ok = InstallFromSource();
    if (!s_quiet) PostMessageA(s_wnd, WM_FINISHED, ok, 0);
    return ok ? 0 : 1;
}

// ------------------------------------------------------------------ window
static std::string GetText(HWND h) { char b[MAX_PATH * 2] = {}; GetWindowTextA(h, b, sizeof b); return b; }

static void Browse(HWND edit, const char* title) {
    BROWSEINFOA bi = {};
    bi.hwndOwner = s_wnd; bi.lpszTitle = title; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return;
    char path[MAX_PATH] = {};
    if (SHGetPathFromIDListA(pidl, path)) SetWindowTextA(edit, path);
    CoTaskMemFree(pidl);
}

// the Eagle Watch row follows the Rainbow Six folder: found there, or a CD folder to choose
static bool s_ewWasFound = false, s_ewWasMedia = false;
// What there is to migrate (the boxes are greyed when there is nothing): saved campaigns
// (save\<name>.cmp, Eagle Watch's .mpc) and the player's own plans (Rainbow Six's or Eagle Watch's)
static void SetBox(HWND b, bool on) { EnableWindow(b, on); if (!on) SendMessageA(b, BM_SETCHECK, BST_UNCHECKED, 0); }
static void UpdateEagleWatch(bool srcChanged) {
    std::string src = GetText(s_src);
    bool found = !src.empty() && EagleWatchInstalledIn(src);
    int ewLanguages = 0;
    if (srcChanged && !src.empty()) {
        std::string l = found ? DetectEwLanguage(src, &ewLanguages) : DetectLanguage(src);
        for (int i = 0; i < 3; i++) if (l == kLanguages[i]) SendMessageA(s_ewLang, CB_SETCURSEL, i, 0);
    }
    if (found) {
        SetWindowTextA(s_ewNote, "Eagle Watch found in the Rainbow Six folder.");
        // the language it is installed in; a choice only when it is there in more than one
        EnableWindow(s_ewSrc, FALSE); EnableWindow(s_ewBrowse, FALSE);
        if (srcChanged) EnableWindow(s_ewLang, ewLanguages > 1);
        EnableWindow(s_ew, TRUE);
        if (!s_ewWasFound) SendMessageA(s_ew, BM_SETCHECK, BST_CHECKED, 0);
    } else {
        bool media = EagleWatchMedia(GetText(s_ewSrc));
        SetWindowTextA(s_ewNote, media ? "Eagle Watch CD found." : "Eagle Watch CD, or a copy of it (optional):");
        EnableWindow(s_ewSrc, TRUE); EnableWindow(s_ewBrowse, TRUE); EnableWindow(s_ewLang, TRUE);
        EnableWindow(s_ew, media);
        if (media && !s_ewWasMedia) SendMessageA(s_ew, BM_SETCHECK, BST_CHECKED, 0);
        if (!media) SendMessageA(s_ew, BM_SETCHECK, BST_UNCHECKED, 0);
        s_ewWasMedia = media;
    }
    s_ewWasFound = found;
    // the migrate boxes: only when there is something to migrate
    std::string srcData = src.empty() || IsFile(FullPath(src)) ? std::string() : Slash(FullPath(src)) + "data\\";
    SetBox(s_migrate, !srcData.empty() && HasCampaigns(srcData, ".cmp"));
    SetBox(s_plans, !srcData.empty() && HasOwnPlans(srcData, false));
    bool on = IsWindowEnabled(s_ew) && SendMessageA(s_ew, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::string ewData = found ? srcData : (EagleWatchMedia(GetText(s_ewSrc)) ? Slash(FullPath(GetText(s_ewSrc))) + "data\\" : std::string());
    SetBox(s_ewSaves, on && !ewData.empty() && HasCampaigns(ewData, ".mpc"));
    SetBox(s_ewPlans, on && !ewData.empty() && HasOwnPlans(ewData, true));
}

// the picture on the left (res/Sherman_Guy.png, prepared by tools/setupart.py): premultiplied
// BGRA, drawn over the window's own background in its top-left part
static HBITMAP s_art = nullptr;
static int s_artW = 0, s_artH = 0;
static const int kArtBottom = 380;               // (the picture ends where the Eagle Watch section does)
static const int kArtLeft = 16;                  // (its left edge in line with the message box's)
static void LoadArt() {
    HRSRC r = FindResourceA(nullptr, "ARTWORK", MAKEINTRESOURCEA(10));   // RT_RCDATA
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const uint8_t* d = g ? (const uint8_t*)LockResource(g) : nullptr;
    DWORD n = r ? SizeofResource(nullptr, r) : 0;
    if (!d || n < 8) return;
    uint32_t w, hgt; memcpy(&w, d, 4); memcpy(&hgt, d + 4, 4);
    if (!w || !hgt || 8 + (uint64_t)w * hgt * 4 > n) return;
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = (LONG)w;
    bi.bmiHeader.biHeight = -(LONG)hgt; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    s_art = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!s_art || !bits) return;
    memcpy(bits, d + 8, (size_t)w * hgt * 4);
    s_artW = (int)w; s_artH = (int)hgt;
}
static void PaintArt(HDC dc) {
    if (!s_art) return;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, s_art);
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(dc, kArtLeft, kArtBottom - s_artH, s_artW, s_artH, mem, 0, 0, s_artW, s_artH, bf);
    SelectObject(mem, old); DeleteDC(mem);
}

// The progress bar, drawn by the setup itself (the same on every version of Windows, and under
// Wine): grey when empty, filling in the system's highlight blue, red when the install failed.
// It takes the progress bar's own messages (range, position, error state).
static int s_pbRange = 100, s_pbPos = 0; static bool s_pbError = false;
static LRESULT CALLBACK ProgressProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case PBM_SETRANGE32: s_pbRange = (int)lp > (int)wp ? (int)lp - (int)wp : 1; InvalidateRect(h, nullptr, FALSE); return 0;
    case PBM_SETPOS: s_pbPos = (int)wp; InvalidateRect(h, nullptr, FALSE); return 0;
    case PBM_SETSTATE: s_pbError = wp == PBST_ERROR; InvalidateRect(h, nullptr, FALSE); return PBST_NORMAL;
    case PBM_SETBARCOLOR: return CLR_DEFAULT;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT r; GetClientRect(h, &r);
        HBRUSH border = CreateSolidBrush(RGB(188, 188, 188)), empty = CreateSolidBrush(RGB(230, 230, 230));
        HBRUSH fill = CreateSolidBrush(s_pbError ? RGB(204, 0, 0) : GetSysColor(COLOR_HIGHLIGHT));
        FrameRect(dc, &r, border);
        RECT in = { r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 };
        int pos = s_pbPos < 0 ? 0 : s_pbPos > s_pbRange ? s_pbRange : s_pbPos;
        int fw = (int)((long long)(in.right - in.left) * pos / (s_pbRange > 0 ? s_pbRange : 1));
        RECT f = { in.left, in.top, in.left + fw, in.bottom }, e = { in.left + fw, in.top, in.right, in.bottom };
        if (fw > 0) FillRect(dc, &f, fill);
        if (e.right > e.left) FillRect(dc, &e, empty);
        DeleteObject(border); DeleteObject(empty); DeleteObject(fill);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcA(h, msg, wp, lp);
}

// the box below: a line added at the end (red for an error), scrolled into view
static bool s_richStatus = false;
static void AppendStatus(const std::string& line, bool error) {
    int end = GetWindowTextLengthA(s_status);
    SendMessageA(s_status, EM_SETSEL, end, end);
    if (s_richStatus) {
        CHARFORMAT2A cf = {}; cf.cbSize = sizeof cf; cf.dwMask = CFM_COLOR;
        if (error) cf.crTextColor = RGB(200, 0, 0); else cf.dwEffects = CFE_AUTOCOLOR;
        SendMessageA(s_status, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    }
    std::string t = line + "\r\n";
    SendMessageA(s_status, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
    // (the box keeps its newest line in view: EM_SCROLLCARET alone does nothing in a rich edit
    // box that doesn't have the focus)
    SendMessageA(s_status, EM_SCROLLCARET, 0, 0);
    SendMessageA(s_status, WM_VSCROLL, SB_BOTTOM, 0);
}
// the last line when Sherman has been built: larger, bold and green
static void AppendDone(const char* text) {
    if (!s_richStatus) { AppendStatus(text, false); return; }
    int end = GetWindowTextLengthA(s_status);
    SendMessageA(s_status, EM_SETSEL, end, end);
    CHARFORMAT2A cf = {}; cf.cbSize = sizeof cf;
    cf.dwMask = CFM_COLOR | CFM_BOLD | CFM_SIZE;
    cf.dwEffects = CFE_BOLD; cf.crTextColor = RGB(0, 130, 0); cf.yHeight = 16 * 20;   // (16 points)
    SendMessageA(s_status, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    std::string t = std::string("\r\n") + text;
    SendMessageA(s_status, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
    SendMessageA(s_status, EM_SCROLLCARET, 0, 0);
    SendMessageA(s_status, WM_VSCROLL, SB_BOTTOM, 0);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        PaintArt(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && (LOWORD(wp) == ID_SRC || LOWORD(wp) == ID_EWSRC)) { if (s_ew) UpdateEagleWatch(LOWORD(wp) == ID_SRC); return 0; }
        switch (LOWORD(wp)) {
        case ID_EW: UpdateEagleWatch(false); return 0;
        case ID_EWB: Browse(s_ewSrc, "Choose the Eagle Watch CD, or a copy of it (the folder with ENGLISH and data)"); return 0;
        case ID_SRCB: Browse(s_src, "Choose your Tom Clancy's Rainbow Six folder (the one with RainbowSix.exe)"); return 0;
        case ID_SRCI: {
            char path[MAX_PATH] = {};
            OPENFILENAMEA of = { sizeof of };
            of.hwndOwner = h; of.lpstrFile = path; of.nMaxFile = MAX_PATH;
            of.lpstrFilter = "GOG installer (setup_*.exe)\0setup_*.exe\0Programs (*.exe)\0*.exe\0";
            of.lpstrTitle = "Choose the GOG installer of Rainbow Six (setup_tom_clancys_rainbow_six_....exe)";
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetOpenFileNameA(&of)) SetWindowTextA(s_src, path);
            return 0;
        }
        case ID_DSTB: Browse(s_dst, "Choose the folder to install Sherman in"); return 0;
        case ID_OK:
            if (s_busy || s_installed) return 0;
            s_srcDir = GetText(s_src); s_dstDir = GetText(s_dst);
            s_doMigrate = SendMessageA(s_migrate, BM_GETCHECK, 0, 0) == BST_CHECKED;
            s_doPlans = SendMessageA(s_plans, BM_GETCHECK, 0, 0) == BST_CHECKED;
            s_doEW = IsWindowEnabled(s_ew) && SendMessageA(s_ew, BM_GETCHECK, 0, 0) == BST_CHECKED;
            s_doEwSaves = s_doEW && SendMessageA(s_ewSaves, BM_GETCHECK, 0, 0) == BST_CHECKED;
            s_doEwPlans = s_doEW && SendMessageA(s_ewPlans, BM_GETCHECK, 0, 0) == BST_CHECKED;
            s_ewDir = IsWindowEnabled(s_ewSrc) ? GetText(s_ewSrc) : "";
            { int li = (int)SendMessageA(s_ewLang, CB_GETCURSEL, 0, 0); s_language = IsWindowEnabled(s_ewLang) && li >= 0 && li < 3 ? kLanguages[li] : ""; }
            s_busy = true; s_log.clear();
            SetWindowTextA(s_status, "");
            EnableWindow(s_ok, FALSE); EnableWindow(s_src, FALSE); EnableWindow(s_dst, FALSE); EnableWindow(s_migrate, FALSE); EnableWindow(s_plans, FALSE);
            EnableWindow(s_ew, FALSE); EnableWindow(s_ewSrc, FALSE); EnableWindow(s_ewBrowse, FALSE); EnableWindow(s_ewLang, FALSE);
            EnableWindow(s_ewSaves, FALSE); EnableWindow(s_ewPlans, FALSE);
            SendMessageA(s_progress, PBM_SETSTATE, PBST_NORMAL, 0);
            SendMessageA(s_progress, PBM_SETBARCOLOR, 0, CLR_DEFAULT);
            SendMessageA(s_progress, PBM_SETPOS, 0, 0);
            CloseHandle(CreateThread(nullptr, 0, InstallThread, nullptr, 0, nullptr));
            return 0;
        case ID_CANCEL: if (!s_busy) DestroyWindow(h); return 0;
        }
        break;
    case WM_STATUS: {
        std::string* s = (std::string*)lp;
        AppendStatus(*s, wp != 0);
        delete s;
        return 0;
    }
    case WM_PROGRESS:
        SendMessageA(s_progress, PBM_SETRANGE32, 0, lp); SendMessageA(s_progress, PBM_SETPOS, wp, 0);
        return 0;
    case WM_FINISHED:
        s_busy = false;
        // the progress bar: empty again when Sherman is installed, red (full) when it was not
        // (the bar's colour for the classic bar, its error state for a themed one)
        if (wp) { SendMessageA(s_progress, PBM_SETSTATE, PBST_NORMAL, 0); SendMessageA(s_progress, PBM_SETBARCOLOR, 0, CLR_DEFAULT); SendMessageA(s_progress, PBM_SETPOS, 0, 0); }
        else {
            SendMessageA(s_progress, PBM_SETRANGE32, 0, 100); SendMessageA(s_progress, PBM_SETPOS, 100, 0);
            SendMessageA(s_progress, PBM_SETBARCOLOR, 0, RGB(200, 0, 0)); SendMessageA(s_progress, PBM_SETSTATE, PBST_ERROR, 0);
        }
        s_installed = wp != 0;
        if (wp) {
            // installed: nothing more to do here but close (Build stays greyed out, the fields too)
            SetWindowTextA(s_cancel, "Close"); SetFocus(s_cancel);
            EnableWindow(GetDlgItem(h, ID_SRCB), FALSE); EnableWindow(GetDlgItem(h, ID_SRCI), FALSE); EnableWindow(GetDlgItem(h, ID_DSTB), FALSE);
            EnableWindow(s_ew, FALSE); EnableWindow(s_ewSrc, FALSE); EnableWindow(s_ewBrowse, FALSE); EnableWindow(s_ewLang, FALSE);
            EnableWindow(s_ewSaves, FALSE); EnableWindow(s_ewPlans, FALSE);
            SendMessageA(s_cancel, BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE);
        } else {
            // failed: change something and try again; the button stays Cancel
            EnableWindow(s_ok, TRUE); EnableWindow(s_src, TRUE); EnableWindow(s_dst, TRUE); EnableWindow(s_migrate, TRUE); EnableWindow(s_plans, TRUE);
            s_ewWasFound = false; s_ewWasMedia = false; UpdateEagleWatch(false);
            SetWindowTextA(s_cancel, "Cancel");
        }
        // (a failure: the box above shows why, in red)
        if (wp) AppendDone("Installation complete!");
        return 0;
    case WM_MOUSEWHEEL: {
        // the wheel over the box below scrolls it, whichever control has the focus (with Windows'
        // "scroll inactive windows" off, the wheel goes to the focused button, which passes it here)
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        RECT r; GetWindowRect(s_status, &r);
        static bool in = false;                  // (the box passing it back up: not again)
        if (!in && PtInRect(&r, p)) { in = true; SendMessageA(s_status, WM_MOUSEWHEEL, wp, lp); in = false; return 0; }
        break;
    }
    case WM_CLOSE: if (!s_busy) DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static HWND Ctl(const char* cls, const char* text, DWORD style, int x, int y, int w, int hgt, int id, HFONT font, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, hgt, s_wnd, (HMENU)(intptr_t)id, GetModuleHandleA(nullptr), nullptr);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static std::vector<std::string> SplitArgs() {
    std::vector<std::string> a;
    int n = 0; LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; w && i < n; i++) { char b[MAX_PATH * 2]; WideCharToMultiByte(CP_ACP, 0, w[i], -1, b, sizeof b, nullptr, nullptr); a.push_back(b); }
    if (w) LocalFree(w);
    return a;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    auto args = SplitArgs();
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--source" && i + 1 < args.size()) s_srcDir = args[++i];
        else if (args[i] == "--dest" && i + 1 < args.size()) s_dstDir = args[++i];
        else if (args[i] == "--migrate") s_doMigrate = true;
        else if (args[i] == "--plans") s_doPlans = true;
        else if (args[i] == "--ewmigrate") s_doEwSaves = true;
        else if (args[i] == "--ewplans") s_doEwPlans = true;
        else if (args[i] == "--eaglewatch") { s_doEW = true; if (i + 1 < args.size() && args[i + 1].compare(0, 2, "--") != 0) s_ewDir = args[++i]; }
        else if (args[i] == "--language" && i + 1 < args.size()) s_language = Lower(args[++i]);
    }
    if (!s_srcDir.empty() && !s_dstDir.empty()) {          // no window
        s_quiet = true;
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        AttachConsole(ATTACH_PARENT_PROCESS);
        freopen("CONOUT$", "w", stdout);
        return InstallFromSource() ? 0 : 1;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    WNDCLASSA wc = {};
    wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = "ShermanSetup";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    LoadArt();
    // the controls in a column to the right of the picture, in three framed sections (where to
    // install; Rainbow Six; Eagle Watch); the message box across the whole window below them, and
    // under it the progress bar beside the buttons
    const int kWidth = 16 + s_artW + 16 + 498 + 16, L = 16 + s_artW + 16, R = kWidth - 16;   // (the column 16 px right of the picture)
    const int IL = L + 10, IR = R - 10;                                  // (inside a section's frame)
    const int kStatusTop = kArtBottom + 8, kStatusH = 156, kButtonsTop = kStatusTop + kStatusH + 14, kHeight = kButtonsTop + 28 + 14;
    RECT rc = { 0, 0, kWidth, kHeight };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    std::string title = std::string(kTitle) + " " + SHERMAN_VERSION;
    s_wnd = CreateWindowA("ShermanSetup", title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    NONCLIENTMETRICSA ncm = { sizeof ncm };
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    HFONT font = CreateFontIndirectA(&ncm.lfMessageFont);
    // the sections' titles: the system's own typeface (Segoe UI on Windows 10 and 11), larger
    // and semibold
    LOGFONTA tl = ncm.lfMessageFont;
    tl.lfHeight = -19; tl.lfWeight = FW_SEMIBOLD; tl.lfQuality = CLEARTYPE_QUALITY;
    HFONT titleFont = CreateFontIndirectA(&tl);
    Ctl("STATIC", "Builds Sherman from your own copy of Tom Clancy's Rainbow Six (v1.04), and if you have it, "
                  "its mission pack Eagle Watch. Your game folders are not changed.", 0, L, 10, R - L, 34, 0, font);
    // where to install
    int y = 50;
    Ctl("BUTTON", "", BS_GROUPBOX, L, y, R - L, 64, 0, font);
    Ctl("STATIC", "Install Sherman in:", 0, IL, y + 12, IR - IL, 18, 0, font);
    s_dst = Ctl("EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, IL, y + 32, IR - 100 - IL, 24, ID_DST, font, WS_EX_CLIENTEDGE);
    Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 90, y + 31, 90, 26, ID_DSTB, font);
    // Rainbow Six
    y = 122;
    Ctl("BUTTON", "", BS_GROUPBOX, L, y, R - L, 120, 0, font);
    Ctl("STATIC", "Tom Clancy's Rainbow Six v1.04", SS_CENTER, IL, y + 10, IR - IL, 28, 0, titleFont);
    Ctl("STATIC", "Rainbow Six folder (with RainbowSix.exe), or the GOG installer of Rainbow Six:", 0, IL, y + 42, IR - IL, 18, 0, font);
    s_src = Ctl("EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, IL, y + 62, IR - 200 - IL, 24, ID_SRC, font, WS_EX_CLIENTEDGE);
    Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 190, y + 61, 90, 26, ID_SRCB, font);
    Ctl("BUTTON", "Installer...", BS_PUSHBUTTON | WS_TABSTOP, IR - 90, y + 61, 90, 26, ID_SRCI, font);
    s_migrate = Ctl("BUTTON", "Migrate saved campaigns", BS_AUTOCHECKBOX | WS_TABSTOP, IL, y + 92, (IR - IL) / 2 - 8, 22, ID_MIGRATE, font);
    s_plans = Ctl("BUTTON", "Migrate custom plans", BS_AUTOCHECKBOX | WS_TABSTOP, IL + (IR - IL) / 2, y + 92, (IR - IL) / 2, 22, ID_PLANS, font);
    // Eagle Watch: found in the Rainbow Six folder, or from its CD (the tick box on the right,
    // after what was found)
    y = 250;
    Ctl("BUTTON", "", BS_GROUPBOX, L, y - 0, R - L, kStatusTop - 8 - y, 0, font);
    Ctl("STATIC", "Mission Pack: Eagle Watch (Optional)", SS_CENTER, IL, y + 10, IR - IL, 28, 0, titleFont);
    s_ewNote = Ctl("STATIC", "", 0, IL, y + 45, IR - 180 - IL, 18, ID_EWNOTE, font);
    s_ew = Ctl("BUTTON", "Install Eagle Watch", BS_AUTOCHECKBOX | BS_LEFTTEXT | BS_RIGHT | WS_TABSTOP, IR - 170, y + 42, 170, 22, ID_EW, font);
    s_ewSrc = Ctl("EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, IL, y + 68, IR - 230 - IL, 24, ID_EWSRC, font, WS_EX_CLIENTEDGE);
    s_ewBrowse = Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 220, y + 67, 90, 26, ID_EWB, font);
    s_ewLang = Ctl("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IR - 120, y + 68, 120, 120, ID_EWLANG, font);
    for (const char* l : { "English", "French", "German" }) SendMessageA(s_ewLang, CB_ADDSTRING, 0, (LPARAM)l);
    SendMessageA(s_ewLang, CB_SETCURSEL, 0, 0);
    s_ewSaves = Ctl("BUTTON", "Migrate Eagle Watch campaigns", BS_AUTOCHECKBOX | WS_TABSTOP, IL, y + 98, (IR - IL) / 2 - 8, 22, ID_EWSAVES, font);
    s_ewPlans = Ctl("BUTTON", "Migrate Eagle Watch custom plans", BS_AUTOCHECKBOX | WS_TABSTOP, IL + (IR - IL) / 2, y + 98, (IR - IL) / 2, 22, ID_EWPLANS, font);
    // the message box, then the progress bar (in line with the box's left edge) beside the buttons
    // (a rich edit box, so that an error's line can be red; a plain one if that is missing)
    bool rich = LoadLibraryA("Msftedit.dll") != nullptr;
    s_status = Ctl(rich ? "RICHEDIT50W" : "EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16, kStatusTop, kWidth - 32, kStatusH, ID_STATUS, font, WS_EX_CLIENTEDGE);
    if (!s_status && rich) { rich = false; s_status = Ctl("EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16, kStatusTop, kWidth - 32, kStatusH, ID_STATUS, font, WS_EX_CLIENTEDGE); }
    s_richStatus = rich;
    if (rich) SendMessageA(s_status, EM_SETBKGNDCOLOR, 0, GetSysColor(COLOR_3DFACE));   // (as a read-only box looks)
    {
        WNDCLASSA pc = {}; pc.lpfnWndProc = ProgressProc; pc.hInstance = inst; pc.lpszClassName = "ShermanProgress";
        pc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassA(&pc);
    }
    s_progress = Ctl("ShermanProgress", "", 0, 16, kButtonsTop + 6, (R - 190) - 24 - 16, 16, ID_PROGRESS, font);
    s_ok = Ctl("BUTTON", "Build", BS_DEFPUSHBUTTON | WS_TABSTOP, R - 190, kButtonsTop, 90, 28, ID_OK, font);
    s_cancel = Ctl("BUTTON", "Cancel", BS_PUSHBUTTON | WS_TABSTOP, R - 90, kButtonsTop, 90, 28, ID_CANCEL, font);
    // a Rainbow Six folder next to the setup program is offered as the source
    char me[MAX_PATH]; GetModuleFileNameA(nullptr, me, MAX_PATH);
    std::string here = me; here = here.substr(0, here.find_last_of('\\') + 1);
    if (IsFile(here + "RainbowSix.exe")) SetWindowTextA(s_src, here.c_str());
    // the suggested destination: a Sherman folder beside the setup (made when Build is pressed)
    s_defaultDst = here + "Sherman";
    SetWindowTextA(s_dst, s_defaultDst.c_str());
    // until Build is pressed, the box below says what the setup needs
    s_log = "Sherman needs an unprotected v1.04 RainbowSix.exe, such as the one in the GOG version of the game. "
            "It can also install straight from the GOG installer (setup_tom_clancys_rainbow_six_....exe): choose it with Installer....\r\n\r\n"
            "It will not work with the SafeDisc-protected RainbowSix.exe installed by the official v1.04 patch, "
            "or with the v1.00 RainbowSix.exe from the retail CD.\r\n\r\n"
            "Choose your Rainbow Six folder (or the GOG installer) and where to install Sherman, then click Build.";
    SetWindowTextA(s_status, s_log.c_str());
    if (!s_srcDir.empty()) SetWindowTextA(s_src, s_srcDir.c_str());
    if (!s_dstDir.empty()) SetWindowTextA(s_dst, s_dstDir.c_str());
    if (s_doMigrate) SendMessageA(s_migrate, BM_SETCHECK, BST_CHECKED, 0);
    if (s_doPlans) SendMessageA(s_plans, BM_SETCHECK, BST_CHECKED, 0);
    if (s_doEwSaves) SendMessageA(s_ewSaves, BM_SETCHECK, BST_CHECKED, 0);
    if (s_doEwPlans) SendMessageA(s_ewPlans, BM_SETCHECK, BST_CHECKED, 0);
    if (!s_ewDir.empty()) SetWindowTextA(s_ewSrc, s_ewDir.c_str());
    UpdateEagleWatch(true);
    ShowWindow(s_wnd, show); UpdateWindow(s_wnd);
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0) > 0) {
        if (IsDialogMessageA(s_wnd, &m)) continue;
        TranslateMessage(&m); DispatchMessageA(&m);
    }
    return 0;
}
