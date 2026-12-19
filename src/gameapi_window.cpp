// Sherman - the game's window and message calls on Sherman's own layer (see platform.h):
//   the window        RegisterClassExA, ShowWindow, UpdateWindow, SetFocus, DestroyWindow,
//                     GetWindowLongA, SetClassLongA, GetMenu (the game's window has none)
//   painting          BeginPaint, EndPaint
//   messages          TranslateMessage, DispatchMessageA, DefWindowProcA, PostQuitMessage
//   the pointer       SetCursor
//   messages to read  MessageBoxA
//   text drawing      GetDC/ReleaseDC, DrawTextA, and the GDI calls for fonts and bitmaps (below)
// (CreateWindowExA and PeekMessageA are Sherman's already: input.cpp.)
#include "common.h"
#include "platform.h"

void AddOverride(const char* dll, const char* func, void* fn);

static ATOM WINAPI Api_RegisterClassExA(const WNDCLASSEXA* wc) { return wc ? plat::RegisterWindowClass(wc) : 0; }
static BOOL WINAPI Api_ShowWindow(HWND h, int how) { return plat::WindowShow(h, how); }
static BOOL WINAPI Api_UpdateWindow(HWND h) { return plat::WindowUpdate(h); }
static HWND WINAPI Api_SetFocus(HWND h) { return (HWND)plat::WindowFocus(h); }
static BOOL WINAPI Api_DestroyWindow(HWND h) { Log("game: DestroyWindow (from %p)", __builtin_return_address(0)); return plat::WindowDestroy(h); }
static LONG WINAPI Api_GetWindowLongA(HWND h, int i) { return plat::WindowLong(h, i); }
static DWORD WINAPI Api_SetClassLongA(HWND h, int i, LONG v) { return plat::SetWindowClassLong(h, i, v); }
static HMENU WINAPI Api_GetMenu(HWND) { return nullptr; }
static HDC WINAPI Api_BeginPaint(HWND h, LPPAINTSTRUCT ps) { return (HDC)plat::PaintBegin(h, ps); }
static BOOL WINAPI Api_EndPaint(HWND h, const PAINTSTRUCT* ps) { return plat::PaintEnd(h, ps); }
static BOOL WINAPI Api_TranslateMessage(const MSG* m) { return m ? plat::TranslateMessageKeys(m) : FALSE; }
static LRESULT WINAPI Api_DispatchMessageA(const MSG* m) { return m ? plat::DispatchWindowMessage(m) : 0; }
static LRESULT WINAPI Api_DefWindowProcA(HWND h, UINT msg, WPARAM wp, LPARAM lp) { return plat::DefaultWindowProc(h, msg, wp, lp); }
static void WINAPI Api_PostQuitMessage(int code) { Log("game: quits (code %d)", code); plat::PostQuit(code); }
static HCURSOR WINAPI Api_SetCursor(HCURSOR c) { return (HCURSOR)plat::SetPointerShape(c); }
static int WINAPI Api_MessageBoxA(HWND owner, LPCSTR text, LPCSTR caption, UINT flags) {
    Log("game: message box \"%s\": %s", caption ? caption : "", text ? text : "");
    return plat::MessageBoxText(owner, text ? text : "", caption ? caption : "", flags);
}

void RegisterWindowApi() {
    const char* u = "USER32.dll";
    AddOverride(u, "RegisterClassExA", (void*)Api_RegisterClassExA);
    AddOverride(u, "ShowWindow", (void*)Api_ShowWindow);
    AddOverride(u, "UpdateWindow", (void*)Api_UpdateWindow);
    AddOverride(u, "SetFocus", (void*)Api_SetFocus);
    AddOverride(u, "DestroyWindow", (void*)Api_DestroyWindow);
    AddOverride(u, "GetWindowLongA", (void*)Api_GetWindowLongA);
    AddOverride(u, "SetClassLongA", (void*)Api_SetClassLongA);
    AddOverride(u, "GetMenu", (void*)Api_GetMenu);
    AddOverride(u, "BeginPaint", (void*)Api_BeginPaint);
    AddOverride(u, "EndPaint", (void*)Api_EndPaint);
    AddOverride(u, "TranslateMessage", (void*)Api_TranslateMessage);
    AddOverride(u, "DispatchMessageA", (void*)Api_DispatchMessageA);
    AddOverride(u, "DefWindowProcA", (void*)Api_DefWindowProcA);
    AddOverride(u, "PostQuitMessage", (void*)Api_PostQuitMessage);
    AddOverride(u, "SetCursor", (void*)Api_SetCursor);
    AddOverride(u, "MessageBoxA", (void*)Api_MessageBoxA);
}

// ------------------------------------------------------------------ the game's text drawing
// The game draws its interface text with Windows fonts into bitmaps (DIB sections) it then
// copies into its own pictures: GetDC/ReleaseDC, DrawTextA (USER32) and the GDI calls below.
static HDC WINAPI Api_GetDC(HWND h) { return (HDC)plat::DrawContextFor(h); }
static int WINAPI Api_ReleaseDC(HWND h, HDC dc) { return plat::DrawContextRelease(h, dc); }
static int WINAPI Api_DrawTextA(HDC dc, LPCSTR text, int n, LPRECT r, UINT fmt) { return plat::DrawTextIn(dc, text, n, r, fmt); }
static HDC WINAPI Api_CreateCompatibleDC(HDC dc) { return (HDC)plat::DrawContextLike(dc); }
static BOOL WINAPI Api_DeleteDC(HDC dc) { return plat::DrawContextDelete(dc); }
static HBITMAP WINAPI Api_CreateCompatibleBitmap(HDC dc, int w, int h) { return (HBITMAP)plat::BitmapLike(dc, w, h); }
static HBITMAP WINAPI Api_CreateDIBSection(HDC dc, const BITMAPINFO* bi, UINT usage, void** bits, HANDLE sec, DWORD off) {
    return (HBITMAP)plat::BitmapWithBits(dc, bi, usage, bits, sec, off);
}
static int WINAPI Api_GetDIBits(HDC dc, HBITMAP b, UINT start, UINT lines, LPVOID bits, LPBITMAPINFO bi, UINT usage) {
    return plat::BitmapBits(dc, b, start, lines, bits, bi, usage);
}
static HFONT WINAPI Api_CreateFontIndirectA(const LOGFONTA* lf) { return (HFONT)plat::FontFrom(lf); }
static HGDIOBJ WINAPI Api_SelectObject(HDC dc, HGDIOBJ o) { return (HGDIOBJ)plat::DrawSelect(dc, o); }
static BOOL WINAPI Api_DeleteObject(HGDIOBJ o) { return plat::DrawDelete(o); }
static COLORREF WINAPI Api_SetBkColor(HDC dc, COLORREF c) { return plat::DrawBackColour(dc, c); }
static COLORREF WINAPI Api_SetTextColor(HDC dc, COLORREF c) { return plat::DrawTextColour(dc, c); }
static int WINAPI Api_GetDeviceCaps(HDC dc, int i) { return plat::DrawCaps(dc, i); }
static UINT WINAPI Api_GetSystemPaletteEntries(HDC dc, UINT start, UINT n, LPPALETTEENTRY e) { return plat::SystemPalette(dc, start, n, e); }

void RegisterTextDrawingApi() {
    const char* u = "USER32.dll"; const char* g = "GDI32.dll";
    AddOverride(u, "GetDC", (void*)Api_GetDC);
    AddOverride(u, "ReleaseDC", (void*)Api_ReleaseDC);
    AddOverride(u, "DrawTextA", (void*)Api_DrawTextA);
    AddOverride(g, "CreateCompatibleDC", (void*)Api_CreateCompatibleDC);
    AddOverride(g, "DeleteDC", (void*)Api_DeleteDC);
    AddOverride(g, "CreateCompatibleBitmap", (void*)Api_CreateCompatibleBitmap);
    AddOverride(g, "CreateDIBSection", (void*)Api_CreateDIBSection);
    AddOverride(g, "GetDIBits", (void*)Api_GetDIBits);
    AddOverride(g, "CreateFontIndirectA", (void*)Api_CreateFontIndirectA);
    AddOverride(g, "SelectObject", (void*)Api_SelectObject);
    AddOverride(g, "DeleteObject", (void*)Api_DeleteObject);
    AddOverride(g, "SetBkColor", (void*)Api_SetBkColor);
    AddOverride(g, "SetTextColor", (void*)Api_SetTextColor);
    AddOverride(g, "GetDeviceCaps", (void*)Api_GetDeviceCaps);
    AddOverride(g, "GetSystemPaletteEntries", (void*)Api_GetSystemPaletteEntries);
}
