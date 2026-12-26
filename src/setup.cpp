// Sherman-vX.XX-Windows-x86.exe (Sherman setup) - installs Sherman from an existing Rainbow Six (v1.04) folder.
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
//     from the mission pack's CD, a copy of it, or its disc image (a .cue with its .bin files, a
//     .bin or an .iso: discimage.cpp). Its program is built into Sherman.exe as well
//     (Sherman.exe -missionpack runs it; an "Eagle Watch" shortcut is made), and its own files
//     go to mpack (Sherman reads them over data\ while Eagle Watch runs). Only the
//     language of the Rainbow Six folder is taken from the CD (English and French share one
//     program; German has its own).
//
// Also usable without the window: Sherman-vX.XX-Windows-x86.exe --source <folder> --dest <folder>
//   [--migrate] [--plans] [--eaglewatch [<Eagle Watch CD folder, or its disc image>]] [--ewmigrate] [--ewplans]
//   [--language english|french|german]
#include <windows.h>
#include <richedit.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstring>
#include "setup_core.h"
#include "lang.h"
#include <set>
#include <math.h>

#ifndef SHERMAN_VERSION
#define SHERMAN_VERSION "?"
#endif

static const char* kTitle = "Sherman Setup";
enum { ID_SRC = 101, ID_SRCB, ID_SRCI, ID_DST, ID_DSTB, ID_MIGRATE, ID_OK, ID_CANCEL, ID_STATUS, ID_PROGRESS, ID_PLANS,
       ID_EW, ID_EWSRC, ID_EWB, ID_EWNOTE, ID_EWLANG, ID_EWSAVES, ID_EWPLANS, ID_EWI, ID_EWLANGL, ID_R6NOTE };
enum { WM_STATUS = WM_APP + 1, WM_PROGRESS, WM_FINISHED };

static HWND s_wnd, s_status, s_progress, s_src, s_dst, s_migrate, s_ok, s_cancel;
static std::string s_srcDir, s_dstDir;
static HWND s_plans, s_r6Note;   // (the Rainbow Six section's line: what was found)
static bool s_doPlans = false;
// Eagle Watch
static HWND s_ew, s_ewSrc, s_ewBrowse, s_ewImage, s_ewNote, s_ewLang, s_ewLangLabel, s_ewSaves, s_ewPlans;   // (s_ewLang: the language, in its own box below)
static bool s_doEW = false, s_doEwSaves = false, s_doEwPlans = false;
static std::string s_ewDir;              // the mission pack's CD (or a copy, or its disc image); empty: installed in the Rainbow Six folder
static std::string s_language;           // english, french or german ("" = from the Rainbow Six folder)
static bool s_doMigrate = false, s_quiet = false, s_busy = false, s_installed = false;
static std::string s_defaultDst;    // the window's suggested destination: "Sherman" beside the setup
static std::string s_log;

// ------------------------------------------------------------------ small helpers
using namespace sfs;
// Text shown in the window: translated (lang.h: the computer's language) and in the system's code
// page, which holds every French and German letter on a French or German Windows (and an English
// one): the window keeps Windows' 8-bit text functions
static std::string Ui(const std::string& utf8) {
    if (utf8.empty()) return utf8;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &w[0], n);
    int m = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string a(m, '\0'); WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, &a[0], m, nullptr, nullptr);
    if (!a.empty() && a.back() == '\0') a.pop_back();
    return a;
}
static void SetUi(HWND h, const char* english) { SetWindowTextA(h, Ui(TR(english)).c_str()); }
#define kLanguages kSetupLanguages
#define EagleWatchInstalledIn SetupEagleWatchInstalledIn
#define EagleWatchMedia SetupEagleWatchMedia
#define EagleWatchImage SetupEagleWatchImage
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
    if (!g) { StatusError(TR("This setup program is damaged (Sherman is missing from it).")); return false; }
    const uint8_t* rt = (const uint8_t*)LockResource(g);
    std::vector<uint8_t> out(rt, rt + SizeofResource(nullptr, r));
    out.insert(out.end(), tail.begin(), tail.end());                // the game, after Sherman's own program
    if (!WriteAll(dst + "Sherman.exe", out.data(), out.size())) { StatusError(TRF("Could not write %s (is Sherman running?)", (dst + "Sherman.exe").c_str())); return false; }
    return true;
}
static bool WriteLibraries(const std::string& dst) {
    // FFmpeg (LGPL 2.1): the film decoder for replacement films and Eagle Watch's films
    static const char* kFF[][2] = { { "FF_AVUTIL", "avutil-59.dll" }, { "FF_SWRESAMPLE", "swresample-5.dll" }, { "FF_SWSCALE", "swscale-8.dll" },
                                    { "FF_AVCODEC", "avcodec-61.dll" }, { "FF_AVFORMAT", "avformat-61.dll" } };
    for (auto& e : kFF) {
        HRSRC fr = FindResourceA(nullptr, e[0], MAKEINTRESOURCEA(10));
        HGLOBAL fg = fr ? LoadResource(nullptr, fr) : nullptr;
        if (!fg) { StatusError(TR("This setup program is damaged (FFmpeg is missing from it).")); return false; }
        if (!WriteAll(dst + e[1], LockResource(fg), SizeofResource(nullptr, fr))) { StatusError(TRF("Could not write %s", (dst + e[1]).c_str())); return false; }
    }
    Status(TR("  FFmpeg film decoder written (avcodec, avformat, avutil, swscale, swresample)."));
    return true;
}
static std::string MakeLaunchers(const std::string& dst, bool ew) {
    if (ew && MakeShortcut(dst + "Eagle Watch.lnk", dst + "Sherman.exe", "-missionpack", dst, "Tom Clancy's Rainbow Six: Eagle Watch (Sherman)"))
        return TR("  Made the \"Eagle Watch\" shortcut (Sherman.exe -missionpack).");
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
    if (!ok) { CloseHandle(rd); output = TR("it could not be started"); return false; }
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

// ------------------------------------------------------------------ the dark style
// The window in dark grey with white text, as the Linux setup (src/setup_linux.cpp) draws it: the
// setup paints its buttons, tick boxes, path boxes, section frames, language list and the message
// box's scroll bar itself (Windows' own controls underneath, so the keyboard, tabbing and
// ticking work as they did), the same on every version of Windows and under Wine
static const COLORREF kBg = RGB(45, 45, 48), kField = RGB(32, 32, 35), kFieldOff = RGB(48, 48, 52),
    kFrame = RGB(110, 110, 116), kFrameOff = RGB(70, 70, 75), kGroupFrame = RGB(82, 82, 88), kAccent = RGB(0, 120, 215),
    kTextOn = RGB(240, 240, 240), kTextOff = RGB(130, 130, 135), kFace = RGB(64, 64, 69), kFaceHot = RGB(78, 78, 84),
    kFaceDown = RGB(0, 84, 153), kFaceOff = RGB(52, 52, 56), kFaceFrame = RGB(100, 100, 106), kTickFrame = RGB(160, 160, 165),
    kTextError = RGB(255, 110, 110), kTextDone = RGB(100, 145, 60);   // (done: a military green)
static HBRUSH s_bgBrush, s_fieldBrush, s_fieldOffBrush;
static void FillC(HDC dc, const RECT& r, COLORREF c) { SetDCBrushColor(dc, c); FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH)); }
static void FrameC(HDC dc, const RECT& r, COLORREF c) { SetDCBrushColor(dc, c); FrameRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH)); }

// the path boxes (and the message box): a borderless edit box inside a frame the window paints
struct Field { HWND ctl; RECT box; };
static std::vector<Field> s_fields;
static std::vector<RECT> s_groups;               // the sections' frames
static const Field* FieldOf(HWND h) { for (auto& f : s_fields) if (f.ctl == h) return &f; return nullptr; }
static void RepaintField(HWND h) { if (const Field* f = FieldOf(h)) InvalidateRect(s_wnd, &f->box, TRUE); }
// enabling and disabling: a path box's frame follows; the language's label is greyed by colour
// (a disabled label's text is the system's own grey, embossed in the classic style)
static void Enable(HWND h, BOOL on) {
    if (h && h == s_ewLangLabel) {
        if ((GetPropA(h, "ShermanDim") != nullptr) == !on) return;
        if (on) RemovePropA(h, "ShermanDim"); else SetPropA(h, "ShermanDim", (HANDLE)1);
        InvalidateRect(h, nullptr, TRUE);
        return;
    }
    EnableWindow(h, on);
    RepaintField(h);
}
static bool Enabled(HWND h) { return h == s_ewLangLabel ? GetPropA(h, "ShermanDim") == nullptr : IsWindowEnabled(h) != FALSE; }

// The buttons and tick boxes: owner-drawn buttons. A tick box keeps its tick itself (BM_GETCHECK
// and BM_SETCHECK as Windows' own), and is ticked or unticked when clicked (WndProc, before the
// click is acted on); the pointer over one lights it up.
static std::set<HWND> s_tickBoxes;
static WNDPROC s_buttonProc = nullptr;
static int s_defId = ID_OK;                      // the default button's frame: Build, then Close
enum { kChecked = 1, kHot = 2 };
static LRESULT CALLBACK ButtonProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    LONG_PTR st = GetWindowLongPtrA(h, GWLP_USERDATA);
    switch (msg) {
    case BM_GETCHECK: if (s_tickBoxes.count(h)) return (st & kChecked) ? BST_CHECKED : BST_UNCHECKED; break;
    case BM_SETCHECK:
        if (s_tickBoxes.count(h)) {
            LONG_PTR n = wp == BST_CHECKED ? (st | kChecked) : (st & ~(LONG_PTR)kChecked);
            if (n != st) { SetWindowLongPtrA(h, GWLP_USERDATA, n); InvalidateRect(h, nullptr, FALSE); }
            return 0;
        }
        break;
    case WM_LBUTTONDBLCLK: msg = WM_LBUTTONDOWN; break;   // (a quick second click: a click, as Windows' own buttons take it)
    case WM_MOUSEMOVE:
        if (!(st & kHot)) {
            SetWindowLongPtrA(h, GWLP_USERDATA, st | kHot); InvalidateRect(h, nullptr, FALSE);
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t);
        }
        break;
    case WM_MOUSELEAVE: SetWindowLongPtrA(h, GWLP_USERDATA, st & ~(LONG_PTR)kHot); InvalidateRect(h, nullptr, FALSE); break;
    }
    return CallWindowProcA(s_buttonProc, h, msg, wp, lp);
}
static void DrawButton(const DRAWITEMSTRUCT* d) {
    HDC dc = d->hDC; RECT r = d->rcItem; HWND h = d->hwndItem;
    bool enabled = !(d->itemState & ODS_DISABLED), down = (d->itemState & ODS_SELECTED) != 0;
    bool hot = enabled && (GetWindowLongPtrA(h, GWLP_USERDATA) & kHot) != 0;
    bool focus = enabled && (d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT);
    char text[128] = {}; GetWindowTextA(h, text, sizeof text);
    HGDIOBJ oldFont = SelectObject(dc, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    if (s_tickBoxes.count(h)) {
        FillC(dc, r, kBg);
        bool on = (GetWindowLongPtrA(h, GWLP_USERDATA) & kChecked) != 0;
        bool right = (GetWindowLongA(h, GWL_STYLE) & BS_LEFTTEXT) != 0;      // (the box after the text)
        int by = r.top + (r.bottom - r.top - 15) / 2, bx = right ? r.right - 15 : r.left;
        RECT b = { bx, by, bx + 15, by + 15 };
        FillC(dc, b, enabled ? kField : kFieldOff);
        FrameC(dc, b, !enabled ? kFrameOff : hot || focus ? kAccent : kTickFrame);
        if (on) {
            HPEN pen = CreatePen(PS_SOLID, 2, enabled ? kTextOn : kTextOff);
            HGDIOBJ op = SelectObject(dc, pen);
            POINT pt[3] = { { bx + 3, by + 7 }, { bx + 6, by + 10 }, { bx + 12, by + 4 } };
            Polyline(dc, pt, 3);
            SelectObject(dc, op); DeleteObject(pen);
        }
        SetTextColor(dc, enabled ? kTextOn : kTextOff);
        RECT t = r;
        if (right) t.right = bx - 6; else t.left = bx + 21;
        DrawTextA(dc, text, -1, &t, DT_SINGLELINE | DT_VCENTER | (right ? DT_RIGHT : DT_LEFT));
    } else {
        FillC(dc, r, !enabled ? kFaceOff : down && hot ? kFaceDown : hot ? kFaceHot : kFace);
        bool def = GetDlgCtrlID(h) == s_defId;
        FrameC(dc, r, !enabled ? kFrameOff : hot || def || focus ? kAccent : kFaceFrame);
        SetTextColor(dc, enabled ? kTextOn : kTextOff);
        DrawTextA(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    SelectObject(dc, oldFont);
}

// the language list: Windows' own drop-down list (its list in the dark colours, WM_CTLCOLORLISTBOX),
// its box painted here as a button with the language and an arrow
static WNDPROC s_comboProc = nullptr;
static LRESULT CALLBACK ComboProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT r; GetClientRect(h, &r);
        bool enabled = IsWindowEnabled(h) != FALSE, focus = GetFocus() == h;
        FillC(dc, r, enabled ? kFace : kFaceOff);
        FrameC(dc, r, !enabled ? kFrameOff : focus ? kAccent : kFaceFrame);
        char text[64] = {};
        int sel = (int)CallWindowProcA(s_comboProc, h, CB_GETCURSEL, 0, 0);
        if (sel >= 0 && CallWindowProcA(s_comboProc, h, CB_GETLBTEXTLEN, sel, 0) < (LRESULT)sizeof text) CallWindowProcA(s_comboProc, h, CB_GETLBTEXT, sel, (LPARAM)text);
        HGDIOBJ oldFont = SelectObject(dc, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, enabled ? kTextOn : kTextOff);
        RECT t = r; t.right -= 18;
        DrawTextA(dc, text, -1, &t, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, oldFont);
        // the arrow: a small triangle pointing down
        int ax = r.right - 16, ay = (r.top + r.bottom) / 2 - 2;
        SetDCBrushColor(dc, enabled ? kTextOn : kTextOff); SetDCPenColor(dc, enabled ? kTextOn : kTextOff);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(DC_BRUSH)), opn = SelectObject(dc, GetStockObject(DC_PEN));
        POINT tri[3] = { { ax, ay }, { ax + 8, ay }, { ax + 4, ay + 4 } };
        Polygon(dc, tri, 3);
        SelectObject(dc, ob); SelectObject(dc, opn);
        EndPaint(h, &ps);
        return 0;
    }
    // (Windows' drop-down list paints its text straight away at these, in its own colours:
    // painted again here at once)
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case CB_SETCURSEL: case CB_RESETCONTENT: case CB_SHOWDROPDOWN:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR: case WM_COMMAND:
    case WM_CAPTURECHANGED: case WM_MOUSEWHEEL: {
        LRESULT res = CallWindowProcA(s_comboProc, h, msg, wp, lp);
        if (IsWindow(h)) { InvalidateRect(h, nullptr, FALSE); UpdateWindow(h); }
        return res;
    }
    }
    return CallWindowProcA(s_comboProc, h, msg, wp, lp);
}

// The message box's scroll bar: a thin bar the setup draws at the box's right edge (as the Linux
// setup's), shown when there is more than fits; click above or below the handle for a page, or drag
// it. (The box's own scroll bar would be Windows' light grey one.)
static HWND s_scroll = nullptr;
static int s_scrollGrab = -1;                    // dragging: where on the handle it was taken
struct ScrollState { int first, total, visible; };
static ScrollState StatusScroll() {
    ScrollState s;
    s.first = (int)SendMessageA(s_status, EM_GETFIRSTVISIBLELINE, 0, 0);
    s.total = (int)SendMessageA(s_status, EM_GETLINECOUNT, 0, 0);
    RECT c; GetClientRect(s_status, &c);
    POINTL pt = { 1, c.bottom - 2 };
    int ch = (int)SendMessageA(s_status, EM_CHARFROMPOS, 0, (LPARAM)&pt);
    int last = (int)SendMessageA(s_status, EM_EXLINEFROMCHAR, 0, ch);
    s.visible = last - s.first + 1; if (s.visible < 1) s.visible = 1;
    // (the last line partly in view counts as out of view, unless it is the end)
    return s;
}
static bool ScrollHandle(const ScrollState& s, const RECT& c, int* top, int* h) {
    if (s.total <= s.visible && s.first == 0) return false;
    int span = s.total > s.visible ? s.total : s.visible + 1, trackH = c.bottom - c.top - 2;
    int bh = trackH * s.visible / span; if (bh < 20) bh = 20; if (bh > trackH) bh = trackH;
    int range = s.total - s.visible; if (range < 1) range = 1;
    int f = s.first > range ? range : s.first;
    *top = c.top + 1 + (trackH - bh) * f / range; *h = bh;
    return true;
}
static LRESULT CALLBACK ScrollProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    static ScrollState last = { -1, -1, -1 };
    switch (msg) {
    case WM_CREATE: SetTimer(h, 1, 100, nullptr); return 0;
    case WM_TIMER: {                             // (the box scrolled by the wheel, the keys or a new line)
        ScrollState s = StatusScroll();
        if (s.first != last.first || s.total != last.total || s.visible != last.visible) { last = s; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT c; GetClientRect(h, &c);
        FillC(dc, c, kField);
        ScrollState s = StatusScroll(); last = s;
        int top, bh;
        if (ScrollHandle(s, c, &top, &bh)) {
            RECT track = { c.right - 9, c.top, c.right, c.bottom }; FillC(dc, track, kFieldOff);
            RECT thumb = { c.right - 8, top + 1, c.right - 1, top + bh - 1 }; FillC(dc, thumb, kFrame);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        RECT c; GetClientRect(h, &c);
        ScrollState s = StatusScroll(); int top, bh, y = (short)HIWORD(lp);
        if (!ScrollHandle(s, c, &top, &bh)) return 0;
        if (y < top) SendMessageA(s_status, WM_VSCROLL, SB_PAGEUP, 0);
        else if (y >= top + bh) SendMessageA(s_status, WM_VSCROLL, SB_PAGEDOWN, 0);
        else { s_scrollGrab = y - top; SetCapture(h); }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (s_scrollGrab >= 0) {
            RECT c; GetClientRect(h, &c);
            ScrollState s = StatusScroll(); int top, bh;
            if (ScrollHandle(s, c, &top, &bh)) {
                int trackH = c.bottom - c.top - 2, range = s.total - s.visible;
                if (range > 0 && trackH > bh) {
                    int want = ((short)HIWORD(lp) - s_scrollGrab - c.top - 1) * range / (trackH - bh);
                    if (want < 0) want = 0;
                    if (want > range) want = range;
                    if (want != s.first) SendMessageA(s_status, EM_LINESCROLL, 0, want - s.first);
                }
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: case WM_CAPTURECHANGED:
        if (s_scrollGrab >= 0) { s_scrollGrab = -1; if (msg == WM_LBUTTONUP) ReleaseCapture(); }
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

// the title bar dark as well (Windows 10 from 2004, and 11; nothing elsewhere)
static void DarkTitleBar(HWND h) {
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *SetAttr)(HWND, DWORD, LPCVOID, DWORD);
    SetAttr f = (SetAttr)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
    BOOL on = TRUE;
    if (f && FAILED(f(h, 20, &on, sizeof on))) f(h, 19, &on, sizeof on);   // (DWMWA_USE_IMMERSIVE_DARK_MODE: 19 before Windows 10 20H1)
}

// a folder chosen: Windows' own file browser (Vista and later: the Explorer-style window, with
// the address bar, search and Quick Access, choosing folders), starting at the field's folder;
// the old folder tree only if that window cannot be had
static void Browse(HWND edit, const char* title) {
    IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d))) {
        DWORD opt = 0; d->GetOptions(&opt);
        d->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        wchar_t wt[512]; MultiByteToWideChar(CP_UTF8, 0, TR(title), -1, wt, 512);
        d->SetTitle(wt);
        std::string cur = GetText(edit);
        if (!cur.empty() && IsDir(cur)) {
            wchar_t wc[MAX_PATH * 2]; MultiByteToWideChar(CP_ACP, 0, FullPath(cur).c_str(), -1, wc, MAX_PATH * 2);
            IShellItem* start = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wc, nullptr, IID_IShellItem, (void**)&start))) { d->SetFolder(start); start->Release(); }
        }
        HRESULT hr = d->Show(s_wnd);
        if (SUCCEEDED(hr)) {
            IShellItem* it = nullptr;
            if (SUCCEEDED(d->GetResult(&it))) {
                PWSTR w = nullptr;
                if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &w)) && w) {
                    char path[MAX_PATH * 2];
                    if (WideCharToMultiByte(CP_ACP, 0, w, -1, path, sizeof path, nullptr, nullptr) > 0) SetWindowTextA(edit, path);
                    CoTaskMemFree(w);
                }
                it->Release();
            }
        }
        d->Release();
        return;                                  // (shown: chosen, or cancelled)
    }
    BROWSEINFOA bi = {};
    std::string at = Ui(TR(title));
    bi.hwndOwner = s_wnd; bi.lpszTitle = at.c_str(); bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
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
static void SetBox(HWND b, bool on) { Enable(b, on); if (!on) SendMessageA(b, BM_SETCHECK, BST_UNCHECKED, 0); }
// The language (one for both games: the game has one), in its own box under Eagle Watch: the
// list holds the languages this copy of Rainbow Six has text in (the GOG installer: English
// only), with Eagle Watch installed in its folder only the one Eagle Watch is in when that is one;
// greyed out only while no game has been found
static int s_langOf[3], s_langCount = 0;          // the list's entries: their kLanguages index
static void UpdateEagleWatch(bool srcChanged) {
    std::string src = GetText(s_src);
    bool found = !src.empty() && EagleWatchInstalledIn(src);
    if (srcChanged) {
        // the Rainbow Six section's line: what the box holds
        int kind = src.empty() ? 0 : SetupRainbowSixKind(src);
        SetUi(s_r6Note, kind == 1 ? "Rainbow Six v1.04 found." : kind == 2 ? "Rainbow Six v1.04 GOG installer found." :
                        kind == 3 ? "This RainbowSix.exe cannot be used (it must be the unprotected v1.04)." :
                        "Rainbow Six folder (with RainbowSix.exe), or the GOG installer of Rainbow Six:");
        bool have[3]; SetupRainbowSixLanguages(src, have);
        int ewLanguages = 3;
        std::string l = src.empty() ? std::string() : found ? DetectEwLanguage(src, &ewLanguages) : DetectLanguage(src);
        if (kind == 2) l = "english";
        if (found && ewLanguages <= 1) for (int i = 0; i < 3; i++) have[i] = l == kLanguages[i];
        SendMessageA(s_ewLang, CB_RESETCONTENT, 0, 0);
        static const char* const kNames[3] = { "English", "French", "German" };
        s_langCount = 0;
        int sel = 0;
        for (int i = 0; i < 3; i++) if (have[i]) {
            if (l == kLanguages[i]) sel = s_langCount;
            s_langOf[s_langCount++] = i;
            std::string name = Ui(TR(kNames[i]));
            SendMessageA(s_ewLang, CB_ADDSTRING, 0, (LPARAM)name.c_str());
        }
        if (s_langCount) SendMessageA(s_ewLang, CB_SETCURSEL, sel, 0);
    }
    Enable(s_ewLang, s_langCount > 0); Enable(s_ewLangLabel, s_langCount > 0);   // (greyed only with no game found)
    if (found) {
        SetUi(s_ewNote, "Eagle Watch found in the Rainbow Six folder.");
        Enable(s_ewSrc, FALSE); Enable(s_ewBrowse, FALSE); Enable(s_ewImage, FALSE);
        Enable(s_ew, TRUE);
        if (!s_ewWasFound) SendMessageA(s_ew, BM_SETCHECK, BST_CHECKED, 0);
    } else {
        bool folder = EagleWatchMedia(GetText(s_ewSrc)), image = !folder && EagleWatchImage(GetText(s_ewSrc)), media = folder || image;
        SetUi(s_ewNote, folder ? "Eagle Watch CD found." : image ? "Eagle Watch disc image found." : "Eagle Watch CD, a copy of it, or a disc image:");
        Enable(s_ewSrc, TRUE); Enable(s_ewBrowse, TRUE); Enable(s_ewImage, TRUE);
        Enable(s_ew, media);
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
    std::string ewData = found ? srcData : (EagleWatchMedia(GetText(s_ewSrc)) ? Slash(FullPath(GetText(s_ewSrc))) + "data\\" : std::string());   // (a disc image: nothing of the player's own)
    SetBox(s_ewSaves, on && !ewData.empty() && HasCampaigns(ewData, ".mpc"));
    SetBox(s_ewPlans, on && !ewData.empty() && HasOwnPlans(ewData, true));
}

// the picture on the left (res/Sherman_Guy.png, prepared by tools/setupart.py): premultiplied
// BGRA, drawn over the window's own background in its top-left part
static HBITMAP s_art = nullptr;
static int s_artW = 0, s_artH = 0;
static const int kArtBottom = 398;               // (the picture ends where the language box does; its top level with the first box's)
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
// Wine): dark when empty, filling in blue, red when the install failed.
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
        HBRUSH border = CreateSolidBrush(kFaceFrame), empty = CreateSolidBrush(kField);
        HBRUSH fill = CreateSolidBrush(s_pbError ? RGB(204, 0, 0) : kAccent);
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
        cf.crTextColor = error ? kTextError : kTextOn;
        SendMessageA(s_status, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    }
    std::string t = Ui(line) + "\r\n";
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
    cf.dwEffects = CFE_BOLD; cf.crTextColor = kTextDone; cf.yHeight = 16 * 20;   // (16 points)
    SendMessageA(s_status, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    std::string t = std::string("\r\n") + Ui(TR(text));
    SendMessageA(s_status, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
    SendMessageA(s_status, EM_SCROLLCARET, 0, 0);
    SendMessageA(s_status, WM_VSCROLL, SB_BOTTOM, 0);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        PaintArt(dc);
        for (auto& g : s_groups) FrameC(dc, g, kGroupFrame);
        for (auto& f : s_fields) {               // (the boxes around the path boxes and the message box)
            bool on = IsWindowEnabled(f.ctl) != FALSE;
            FillC(dc, f.box, on ? kField : kFieldOff);
            FrameC(dc, f.box, GetFocus() == f.ctl && f.ctl != s_status ? kAccent : on ? kFrame : kFrameOff);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM: DrawButton((const DRAWITEMSTRUCT*)lp); return TRUE;
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp; HWND c = (HWND)lp;
        if (c == s_status) { SetTextColor(dc, kTextOn); SetBkColor(dc, kField); return (LRESULT)s_fieldBrush; }   // (the plain box, read-only)
        if (FieldOf(c)) {                        // (a path box greyed out: Windows sends this for it)
            SetTextColor(dc, kTextOff); SetBkColor(dc, kFieldOff); return (LRESULT)s_fieldOffBrush;
        }
        SetTextColor(dc, Enabled(c) ? kTextOn : kTextOff); SetBkColor(dc, kBg);
        return (LRESULT)s_bgBrush;
    }
    case WM_CTLCOLOREDIT: SetTextColor((HDC)wp, kTextOn); SetBkColor((HDC)wp, kField); return (LRESULT)s_fieldBrush;
    case WM_CTLCOLORLISTBOX: SetTextColor((HDC)wp, kTextOn); SetBkColor((HDC)wp, kField); return (LRESULT)s_fieldBrush;
    case WM_COMMAND:
        if ((HIWORD(wp) == BN_CLICKED || HIWORD(wp) == BN_DOUBLECLICKED) && s_tickBoxes.count((HWND)lp)) {
            // a tick box clicked: ticked or unticked first, then acted on as before
            HWND b = (HWND)lp;
            SendMessageA(b, BM_SETCHECK, SendMessageA(b, BM_GETCHECK, 0, 0) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED, 0);
        }
        if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) RepaintField((HWND)lp);
        if (HIWORD(wp) == EN_CHANGE && (LOWORD(wp) == ID_SRC || LOWORD(wp) == ID_EWSRC)) { if (s_ew) UpdateEagleWatch(LOWORD(wp) == ID_SRC); return 0; }
        switch (LOWORD(wp)) {
        case ID_EW: UpdateEagleWatch(false); return 0;
        case ID_EWB: Browse(s_ewSrc, "Choose the Eagle Watch CD, or a copy of it (the folder with ENGLISH and data)"); return 0;
        case ID_EWI: {
            char path[MAX_PATH] = {};
            OPENFILENAMEA of = { sizeof of };
            of.hwndOwner = h; of.lpstrFile = path; of.nMaxFile = MAX_PATH;
            std::string filter = Ui(TR("Disc images (*.cue, *.bin, *.iso)")) + '\0' + "*.cue;*.bin;*.img;*.iso" + '\0' + Ui(TR("All files (*.*)")) + '\0' + "*.*" + '\0';
            std::string title = Ui(TR("Choose the disc image of the Eagle Watch CD (its .cue, or a .bin or .iso)"));
            of.lpstrFilter = filter.c_str(); of.lpstrTitle = title.c_str();
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetOpenFileNameA(&of)) SetWindowTextA(s_ewSrc, path);
            return 0;
        }
        case ID_SRCB: Browse(s_src, "Choose your Tom Clancy's Rainbow Six folder (the one with RainbowSix.exe)"); return 0;
        case ID_SRCI: {
            char path[MAX_PATH] = {};
            OPENFILENAMEA of = { sizeof of };
            of.hwndOwner = h; of.lpstrFile = path; of.nMaxFile = MAX_PATH;
            std::string filter = Ui(TR("GOG installer (setup_*.exe)")) + '\0' + "setup_*.exe" + '\0' + Ui(TR("Programs (*.exe)")) + '\0' + "*.exe" + '\0';
            std::string title = Ui(TR("Choose the GOG installer of Rainbow Six (setup_tom_clancys_rainbow_six_....exe)"));
            of.lpstrFilter = filter.c_str(); of.lpstrTitle = title.c_str();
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
            { int li = (int)SendMessageA(s_ewLang, CB_GETCURSEL, 0, 0); s_language = li >= 0 && li < s_langCount ? kLanguages[s_langOf[li]] : ""; }
            s_busy = true; s_log.clear();
            SetWindowTextA(s_status, "");
            Enable(s_ok, FALSE); Enable(s_src, FALSE); Enable(s_dst, FALSE); Enable(s_migrate, FALSE); Enable(s_plans, FALSE);
            Enable(s_ew, FALSE); Enable(s_ewSrc, FALSE); Enable(s_ewBrowse, FALSE); Enable(s_ewImage, FALSE);
            Enable(s_ewLang, FALSE); Enable(s_ewLangLabel, FALSE);
            Enable(s_ewSaves, FALSE); Enable(s_ewPlans, FALSE);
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
            SetUi(s_cancel, "Close"); SetFocus(s_cancel);
            Enable(GetDlgItem(h, ID_SRCB), FALSE); Enable(GetDlgItem(h, ID_SRCI), FALSE); Enable(GetDlgItem(h, ID_DSTB), FALSE);
            Enable(s_ew, FALSE); Enable(s_ewSrc, FALSE); Enable(s_ewBrowse, FALSE); Enable(s_ewImage, FALSE);
            Enable(s_ewLang, FALSE); Enable(s_ewLangLabel, FALSE);
            Enable(s_ewSaves, FALSE); Enable(s_ewPlans, FALSE);
            s_defId = ID_CANCEL; InvalidateRect(s_ok, nullptr, FALSE); InvalidateRect(s_cancel, nullptr, FALSE);
        } else {
            // failed: change something and try again; the button stays Cancel
            Enable(s_ok, TRUE); Enable(s_src, TRUE); Enable(s_dst, TRUE); Enable(s_migrate, TRUE); Enable(s_plans, TRUE);
            s_ewWasFound = false; s_ewWasMedia = false; UpdateEagleWatch(false);
            SetUi(s_cancel, "Cancel");
        }
        // (a failure: the box above shows why, in red)
        if (wp) AppendDone("Installation complete!");
        return 0;
    case WM_MOUSEWHEEL: {
        // the wheel over the box below scrolls it, whichever control has the focus (with Windows'
        // "scroll inactive windows" off, the wheel goes to the focused button, which passes it here)
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        RECT r = FieldOf(s_status)->box; MapWindowPoints(h, nullptr, (POINT*)&r, 2);   // (the box and its scroll bar)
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
    // (a button or tick box: drawn by the setup, in the dark style)
    bool button = strcmp(cls, "BUTTON") == 0, tick = button && (style & 0xF) == BS_AUTOCHECKBOX;
    if (button) style = (style & ~(DWORD)0xF) | BS_OWNERDRAW;
    std::string caption = Ui(TR(text));           // (a caption: translated)
    HWND c = CreateWindowExA(ex, cls, caption.c_str(), WS_CHILD | WS_VISIBLE | style, x, y, w, hgt, s_wnd, (HMENU)(intptr_t)id, GetModuleHandleA(nullptr), nullptr);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
    if (button && c) {
        WNDPROC old = (WNDPROC)SetWindowLongPtrA(c, GWLP_WNDPROC, (LONG_PTR)ButtonProc);
        if (!s_buttonProc) s_buttonProc = old;
        if (tick) s_tickBoxes.insert(c);
    }
    return c;
}
// a section's frame (painted by the window)
static void Group(int x, int y, int w, int hgt) { s_groups.push_back(RECT{ x, y, x + w, y + hgt }); }
// a path box: its frame and dark ground painted by the window, the borderless edit box inside,
// in the middle of it
static HWND FieldCtl(int x, int y, int w, int hgt, int id, HFONT font) {
    HDC dc = GetDC(s_wnd); HGDIOBJ of = SelectObject(dc, font);
    TEXTMETRICA tm = {}; GetTextMetricsA(dc, &tm);
    SelectObject(dc, of); ReleaseDC(s_wnd, dc);
    int th = tm.tmHeight > 0 && tm.tmHeight < hgt - 2 ? tm.tmHeight : hgt - 4;
    HWND c = Ctl("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, x + 5, y + (hgt - th) / 2, w - 10, th, id, font);
    s_fields.push_back(Field{ c, RECT{ x, y, x + w, y + hgt } });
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
    std::string uiLanguage = lang::SystemLanguage();     // (the setup's own text: the computer's language)
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--source" && i + 1 < args.size()) s_srcDir = args[++i];
        else if (args[i] == "--dest" && i + 1 < args.size()) s_dstDir = args[++i];
        else if (args[i] == "--migrate") s_doMigrate = true;
        else if (args[i] == "--plans") s_doPlans = true;
        else if (args[i] == "--ewmigrate") s_doEwSaves = true;
        else if (args[i] == "--ewplans") s_doEwPlans = true;
        else if (args[i] == "--eaglewatch") { s_doEW = true; if (i + 1 < args.size() && args[i + 1].compare(0, 2, "--") != 0) s_ewDir = args[++i]; }
        else if (args[i] == "--language" && i + 1 < args.size()) s_language = Lower(args[++i]);
        else if (args[i] == "--ui-language" && i + 1 < args.size()) uiLanguage = args[++i];
    }
    lang::Set(uiLanguage);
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
    s_bgBrush = CreateSolidBrush(kBg); s_fieldBrush = CreateSolidBrush(kField); s_fieldOffBrush = CreateSolidBrush(kFieldOff);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = s_bgBrush;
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
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&rc, style, FALSE);
    std::string title = Ui(TR(kTitle)) + " " + SHERMAN_VERSION;
    s_wnd = CreateWindowA("ShermanSetup", title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    DarkTitleBar(s_wnd);
    NONCLIENTMETRICSA ncm = { sizeof ncm };
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    HFONT font = CreateFontIndirectA(&ncm.lfMessageFont);
    // the sections' titles: the system's own typeface (Segoe UI on Windows 10 and 11), larger
    // and semibold
    LOGFONTA tl = ncm.lfMessageFont;
    tl.lfHeight = -19; tl.lfWeight = FW_SEMIBOLD; tl.lfQuality = CLEARTYPE_QUALITY;
    HFONT titleFont = CreateFontIndirectA(&tl);
    // where to install
    int y = 10;
    Group(L, y, R - L, 64);
    Ctl("STATIC", "Install Sherman in:", 0, IL, y + 12, IR - IL, 18, 0, font);
    s_dst = FieldCtl(IL, y + 32, IR - 100 - IL, 24, ID_DST, font);
    Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 90, y + 31, 90, 26, ID_DSTB, font);
    // Rainbow Six
    // (laid out as the Eagle Watch section: what was found, the folder or the installer, the
    // migrate boxes)
    y = 82;
    Group(L, y, R - L, 130);
    Ctl("STATIC", "Tom Clancy's Rainbow Six v1.04", SS_CENTER, IL, y + 10, IR - IL, 28, 0, titleFont);
    s_r6Note = Ctl("STATIC", "Rainbow Six folder (with RainbowSix.exe), or the GOG installer of Rainbow Six:", 0, IL, y + 45, IR - IL, 18, ID_R6NOTE, font);
    s_src = FieldCtl(IL, y + 68, IR - 200 - IL, 24, ID_SRC, font);
    Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 190, y + 67, 90, 26, ID_SRCB, font);
    Ctl("BUTTON", "Installer...", BS_PUSHBUTTON | WS_TABSTOP, IR - 90, y + 67, 90, 26, ID_SRCI, font);
    s_migrate = Ctl("BUTTON", "Migrate saved campaigns", BS_AUTOCHECKBOX | WS_TABSTOP, IL, y + 98, (IR - IL) / 2 - 8, 22, ID_MIGRATE, font);
    s_plans = Ctl("BUTTON", "Migrate custom plans", BS_AUTOCHECKBOX | WS_TABSTOP, IL + (IR - IL) / 2, y + 98, (IR - IL) / 2, 22, ID_PLANS, font);
    // Eagle Watch: found in the Rainbow Six folder, or from its CD (the tick box on the right,
    // after what was found)
    y = 220;
    Group(L, y, R - L, 130);
    Ctl("STATIC", "Mission Pack: Eagle Watch (Optional)", SS_CENTER, IL, y + 10, IR - IL, 28, 0, titleFont);
    s_ewNote = Ctl("STATIC", "", 0, IL, y + 45, IR - 180 - IL, 18, ID_EWNOTE, font);
    s_ew = Ctl("BUTTON", "Install Eagle Watch", BS_AUTOCHECKBOX | BS_LEFTTEXT | BS_RIGHT | WS_TABSTOP, IR - 170, y + 42, 170, 22, ID_EW, font);
    // (the folder, or a disc image: as the Rainbow Six row's folder and installer)
    s_ewSrc = FieldCtl(IL, y + 68, IR - 200 - IL, 24, ID_EWSRC, font);
    s_ewBrowse = Ctl("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, IR - 190, y + 67, 90, 26, ID_EWB, font);
    s_ewImage = Ctl("BUTTON", "Disc Image...", BS_PUSHBUTTON | WS_TABSTOP, IR - 90, y + 67, 90, 26, ID_EWI, font);
    s_ewSaves = Ctl("BUTTON", "Migrate saved campaigns", BS_AUTOCHECKBOX | WS_TABSTOP, IL, y + 98, (IR - IL) / 2 - 8, 22, ID_EWSAVES, font);
    s_ewPlans = Ctl("BUTTON", "Migrate custom plans", BS_AUTOCHECKBOX | WS_TABSTOP, IL + (IR - IL) / 2, y + 98, (IR - IL) / 2, 22, ID_EWPLANS, font);
    // the language, for both games: its own thin box, under Eagle Watch's (down to where the picture ends)
    y = 358;
    Group(L, y, R - L, kStatusTop - 8 - y);
    s_ewLangLabel = Ctl("STATIC", "Available Languages:", SS_RIGHT, IR - 290, y + 14, 162, 18, ID_EWLANGL, font);
    s_ewLang = Ctl("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IR - 120, y + 11, 120, 120, ID_EWLANG, font);
    s_comboProc = (WNDPROC)SetWindowLongPtrA(s_ewLang, GWLP_WNDPROC, (LONG_PTR)ComboProc);
    SendMessageA(s_ewLang, CB_ADDSTRING, 0, (LPARAM)"English");
    SendMessageA(s_ewLang, CB_SETCURSEL, 0, 0);
    // the message box, then the progress bar (in line with the box's left edge) beside the buttons
    // (a rich edit box, so that an error's line can be red; a plain one if that is missing)
    bool rich = LoadLibraryA("Msftedit.dll") != nullptr;
    // (its frame painted by the window; inside it the box, with the setup's own scroll bar at its
    // right edge: Windows' own for a plain box)
    const RECT sb = { 16, kStatusTop, kWidth - 16, kStatusTop + kStatusH };
    s_status = Ctl(rich ? "RICHEDIT50W" : "EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, sb.left + 6, sb.top + 4, sb.right - sb.left - 6 - 12, sb.bottom - sb.top - 8, ID_STATUS, font);
    if (!s_status && rich) { rich = false; s_status = Ctl("EDIT", "", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, sb.left + 6, sb.top + 4, sb.right - sb.left - 7, sb.bottom - sb.top - 8, ID_STATUS, font); }
    s_fields.push_back(Field{ s_status, sb });
    s_richStatus = rich;
    if (rich) {
        SendMessageA(s_status, EM_SETBKGNDCOLOR, 0, kField);
        CHARFORMAT2A cf = {}; cf.cbSize = sizeof cf; cf.dwMask = CFM_COLOR; cf.crTextColor = kTextOn;
        SendMessageA(s_status, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
        SendMessageA(s_status, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
        WNDCLASSA sc = {}; sc.lpfnWndProc = ScrollProc; sc.hInstance = inst; sc.lpszClassName = "ShermanScroll";
        sc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassA(&sc);
        s_scroll = CreateWindowExA(0, "ShermanScroll", "", WS_CHILD | WS_VISIBLE, sb.right - 11, sb.top + 1, 10, sb.bottom - sb.top - 2, s_wnd, nullptr, inst, nullptr);
    }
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
    // until Build is pressed, the box below says what the setup does and what it needs
    s_log = std::string(TR("Builds Sherman from your own copy of Tom Clancy's Rainbow Six (v1.04), and if you have it, "
                           "its mission pack Eagle Watch. Your game folders are not changed.")) + "\r\n\r\n" +
            TR("Sherman needs an unprotected v1.04 RainbowSix.exe, such as the one in the GOG version of the game. "
               "It can also install straight from the GOG installer (setup_tom_clancys_rainbow_six_....exe): choose it with Installer....") + "\r\n\r\n" +
            TR("It will not work with the SafeDisc-protected RainbowSix.exe installed by the official v1.04 patch, "
               "or with the v1.00 RainbowSix.exe from the retail CD.") + "\r\n\r\n" +
            TR("Choose your Rainbow Six folder (or the GOG installer) and where to install Sherman, then click Build.");
    SetWindowTextA(s_status, Ui(s_log).c_str());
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
