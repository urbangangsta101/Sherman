// TextureTool for Windows: its window (the conversions: texturetool_core.cpp).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "texturetool.h"
#include "lang.h"

// text shown: translated (the computer's language) and in the system's code page
static std::string Ui(const std::string& utf8) {
    if (utf8.empty()) return utf8;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &w[0], n);
    int m = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string a(m, '\0'); WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, &a[0], m, nullptr, nullptr);
    if (!a.empty() && a.back() == '\0') a.pop_back();
    return a;
}

static HWND s_wnd, s_logBox;
static HFONT s_font;
static void LogToBox(const std::string& s) {
    std::string t = Ui(s) + "\r\n";
    int n = GetWindowTextLengthA(s_logBox);
    SendMessageA(s_logBox, EM_SETSEL, n, n);
    SendMessageA(s_logBox, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
}
static bool PickFolder(std::string& out, const char* title) {
    BROWSEINFOA bi = {}; char name[MAX_PATH] = {};
    std::string at = Ui(TR(title));
    bi.hwndOwner = s_wnd; bi.pszDisplayName = name; bi.lpszTitle = at.c_str(); bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return false;
    char path[MAX_PATH]; bool ok = SHGetPathFromIDListA(pidl, path) != 0;
    CoTaskMemFree(pidl);
    if (ok) out = path;
    return ok;
}
// (filter: the description, translated, then the pattern)
static bool PickFiles(std::vector<std::string>& out, const char* what, const char* pattern, const char* title) {
    std::vector<char> buf(65536, 0);
    std::string filter = Ui(TR(what)) + '\0' + pattern + '\0', t = Ui(TR(title));
    OPENFILENAMEA o = {}; o.lStructSize = sizeof o; o.hwndOwner = s_wnd; o.lpstrFilter = filter.c_str(); o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size(); o.lpstrTitle = t.c_str(); o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameA(&o)) return false;
    std::string dir = buf.data();
    const char* p = buf.data() + dir.size() + 1;
    if (!*p) { out.push_back(dir); return true; }
    for (; *p; p += strlen(p) + 1) out.push_back(dir + "\\" + p);
    return true;
}
enum { ID_RSBFILES = 1, ID_RSBDIR, ID_BMPFILES, ID_BMPDIR };
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        s_ok = s_failed = s_copied = 0;
        if (id == ID_RSBFILES) {
            std::vector<std::string> f;
            if (PickFiles(f, "RSB pictures (*.rsb)", "*.rsb", "RSB files to convert to PNG")) { FilesToPng(f); Finish("RSB to PNG"); }
        } else if (id == ID_RSBDIR) {
            std::string d;
            if (PickFolder(d, "Folder of RSB files (subfolders too): the PNGs go to its Converted_to_PNG folder")) { FolderToPng(d); Finish("RSB to PNG"); }
        } else if (id == ID_BMPFILES) {
            std::vector<std::string> f;
            if (PickFiles(f, "Pictures (*.png, *.bmp)", "*.png;*.bmp", "PNG or BMP files to convert to RSB")) { FilesToRsb(f); Finish("PNG to RSB"); }
        } else if (id == ID_BMPDIR) {
            std::string d;
            if (PickFolder(d, "A Converted_to_PNG folder (or any folder of PNGs or BMPs): the RSBs go to Game_Ready_Textures")) { FolderToRsb(d); Finish("PNG to RSB"); }
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        UINT n = DragQueryFileA(d, 0xFFFFFFFF, nullptr, 0);
        s_ok = s_failed = s_copied = 0;
        for (UINT i = 0; i < n; i++) {
            char p[MAX_PATH * 2]; DragQueryFileA(d, i, p, sizeof p);
            std::string s = p, e = Ext(s);
            if (IsDir(s)) Log(TRF("Drop a folder on the buttons' folder choices instead: %s", s.c_str()));
            else if (e == ".rsb") FilesToPng({ s });
            else if (e == ".bmp" || e == ".png") FilesToRsb({ s });
        }
        DragFinish(d);
        Finish("Dropped files");
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

int main(int argc, char** argv) {
    lang::Set(lang::SystemLanguage());           // (TextureTool's text: the computer's language)
    s_log = [](const std::string& s) { printf("%s\n", s.c_str()); };
    if (argc > 1) {
        // dropped on the program, or run from a command prompt
        AttachConsole(ATTACH_PARENT_PROCESS);
        freopen("CONOUT$", "w", stdout);
        int r = RunCommandLine(argc, argv);
        if (s_failed || GetConsoleWindow() == nullptr) {
            MessageBoxA(nullptr, Ui(TRF("%d file(s) converted, %d failed.", s_ok, s_failed)).c_str(), "TextureTool", s_failed ? MB_ICONWARNING : MB_ICONINFORMATION);
        }
        return r;
    }
    CoInitialize(nullptr);
    s_log = LogToBox;
    s_pump = [] { MSG m; while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); } };
    HINSTANCE hi = GetModuleHandleA(nullptr);
    WNDCLASSA wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = "ShermanTextureTool";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    RECT r = { 0, 0, 560, 400 }; DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    s_wnd = CreateWindowExA(WS_EX_ACCEPTFILES, wc.lpszClassName, (Ui(TR("Sherman TextureTool")) + " " TOOL_VERSION).c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, nullptr, nullptr, hi, nullptr);
    NONCLIENTMETRICSA ncm = {}; ncm.cbSize = sizeof ncm; SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    s_font = CreateFontIndirectA(&ncm.lfMessageFont);
    auto make = [&](const char* cls, const char* text, DWORD st, int x, int y, int w, int hh, int id) {
        HWND c = CreateWindowExA(0, cls, Ui(TR(text)).c_str(), WS_CHILD | WS_VISIBLE | st, x, y, w, hh, s_wnd, (HMENU)(intptr_t)id, hi, nullptr);
        SendMessageA(c, WM_SETFONT, (WPARAM)s_font, TRUE);
        return c;
    };
    make("STATIC", "Turns the game's .RSB textures into PNGs you can edit or upscale, and turns your PNGs back "
                   "into .RSB files ready for the mods folder. Use the buttons, or drop files here.", 0, 16, 12, 528, 48, 0);
    make("BUTTON", "RSB files to PNG...", BS_PUSHBUTTON, 16, 70, 256, 28, ID_RSBFILES);
    make("BUTTON", "RSB folder to PNG...", BS_PUSHBUTTON, 288, 70, 256, 28, ID_RSBDIR);
    make("BUTTON", "PNG/BMP files to RSB...", BS_PUSHBUTTON, 16, 106, 256, 28, ID_BMPFILES);
    make("BUTTON", "PNG/BMP folder to RSB...", BS_PUSHBUTTON, 288, 106, 256, 28, ID_BMPDIR);
    s_logBox = make("EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16, 146, 528, 238, 0);
    ShowWindow(s_wnd, SW_SHOW);
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }
    return 0;
}
