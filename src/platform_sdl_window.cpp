// Sherman - the game's window, messages, pointer and keyboard on SDL3 (Stage 2: docs/STAGE2.md).
//
// The game is a Windows program: it registers a window class, creates its window, reads its
// messages (PeekMessageA, TranslateMessage, DispatchMessageA) and has them delivered to its window
// procedure. Here Sherman does all of that itself on an SDL window: SDL's events become the same
// Windows messages, with Windows' meaning of every parameter, in Sherman's own queue; dispatching
// one calls the window's procedure (the game's, or Sherman's in front of it, input.cpp).
//
// In the Windows build this backend is chosen with Sherman.ini [Platform] Window=SDL (testing:
// the Windows one stays the default); the Linux build has only this one. On Windows the game's
// window handle is the SDL window's own (Direct3D 11 draws into it).
#include "common.h"
#include "platform.h"
#include "gpu.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <string>

namespace sdlw {
bool g_on = false;

namespace {
struct Wnd {
    SDL_Window* sdl = nullptr;      // (null: a window nobody sees: the voice codec's)
    HWND h = nullptr;
    WNDPROC proc = nullptr;
    std::string cls;
    uint32_t classStyle = 0;
    LONG style = 0, exStyle = 0;
    LONG_PTR userData = 0;
    SDL_ThreadID thread = 0;
    bool visible = false, needsPaint = false, active = false;
    int lastW = -1, lastH = -1, lastX = -100000, lastY = -100000;
    HCURSOR classCursor = nullptr;
};
struct Class { WNDPROC proc; uint32_t style; HCURSOR cursor; };
std::map<std::string, Class> s_classes;
std::map<HWND, Wnd*> s_wnds;
std::recursive_mutex s_mx;                  // (posts may come from any thread)
std::deque<MSG> s_queue;
uint16_t s_nextAtom = 0xC000;
uintptr_t s_nextFake = 0x5D000000;          // handles of windows without an SDL window
HCURSOR s_cursor = nullptr;
bool s_started = false;
// raw mouse movement: while Sherman locks the pointer (mouse-look, the GOCODE MENU), SDL's
// relative mode gives the mouse's own movement (no acceleration); it is posted as WM_INPUT. The
// pointer meanwhile stays where Sherman last put it (s_virtX/Y), as the game expects.
Wnd* s_locked = nullptr;
float s_virtX = 0, s_virtY = 0;
int32_t s_rawDX = 0, s_rawDY = 0;
bool s_rawPosted = false, s_rawWanted = false;

std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

SDL_ThreadID s_eventThread = 0;              // (SDL's events are read on the thread of the first window)
bool Start() {
    if (s_started) return true;
    s_started = true;
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) { Log("sdl: could not start: %s", SDL_GetError()); return false; }
    Log("sdl: started (video driver %s)", SDL_GetCurrentVideoDriver());
#ifdef _WIN32
    plat::KeysCompareWithWindows();
#endif
    return true;
}
Wnd* Find(HWND h) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    auto it = s_wnds.find(h);
    return it == s_wnds.end() ? nullptr : it->second;
}
Wnd* FindSdl(SDL_WindowID id) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    for (auto& w : s_wnds) if (w.second->sdl && SDL_GetWindowID(w.second->sdl) == id) return w.second;
    return nullptr;
}
LRESULT Send(Wnd* w, UINT m, WPARAM wp, LPARAM lp) { return w && w->proc ? w->proc(w->h, m, wp, lp) : 0; }

void Post(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    MSG msg = {};
    msg.hwnd = h; msg.message = m; msg.wParam = wp; msg.lParam = lp; msg.time = (DWORD)SDL_GetTicks();
    float x = 0, y = 0; SDL_GetGlobalMouseState(&x, &y); msg.pt.x = (LONG)x; msg.pt.y = (LONG)y;
    std::lock_guard<std::recursive_mutex> g(s_mx);
    // (as Windows: one mouse movement waiting at a time, the latest)
    if (m == WM_MOUSEMOVE && !s_queue.empty() && s_queue.back().message == WM_MOUSEMOVE && s_queue.back().hwnd == h) { s_queue.back() = msg; return; }
    s_queue.push_back(msg);
}

// the window's place and size changed: WM_MOVE and WM_SIZE, as Windows sends them
void NotifyPlace(Wnd* w) {
    if (!w || !w->sdl) return;
    int x = 0, y = 0, cw = 0, ch = 0;
    SDL_GetWindowPosition(w->sdl, &x, &y); SDL_GetWindowSizeInPixels(w->sdl, &cw, &ch);
    if (cw != w->lastW || ch != w->lastH) { w->lastW = cw; w->lastH = ch; Send(w, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cw, ch)); }
    if (x != w->lastX || y != w->lastY) { w->lastX = x; w->lastY = y; Send(w, WM_MOVE, 0, MAKELPARAM((WORD)(short)x, (WORD)(short)y)); }
}
void Activate(Wnd* w, bool on) {
    if (!w || w->active == on) return;
    w->active = on;
    Send(w, WM_ACTIVATEAPP, on ? TRUE : FALSE, 0);
    Send(w, WM_ACTIVATE, on ? WA_ACTIVE : WA_INACTIVE, 0);
}

// ---- the keyboard: a key's place (SDL's scancode) as Windows' scan code, extended flag and
// virtual key. The virtual key is the one Windows gives that key on the keyboard layout in use
// (Windows build: asked of Windows; the bindings in Sherman.ini are virtual keys).
struct KeyPlace { uint16_t scan; bool ext; };
KeyPlace PlaceOf(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_A: return { 0x1E, false }; case SDL_SCANCODE_B: return { 0x30, false }; case SDL_SCANCODE_C: return { 0x2E, false };
    case SDL_SCANCODE_D: return { 0x20, false }; case SDL_SCANCODE_E: return { 0x12, false }; case SDL_SCANCODE_F: return { 0x21, false };
    case SDL_SCANCODE_G: return { 0x22, false }; case SDL_SCANCODE_H: return { 0x23, false }; case SDL_SCANCODE_I: return { 0x17, false };
    case SDL_SCANCODE_J: return { 0x24, false }; case SDL_SCANCODE_K: return { 0x25, false }; case SDL_SCANCODE_L: return { 0x26, false };
    case SDL_SCANCODE_M: return { 0x32, false }; case SDL_SCANCODE_N: return { 0x31, false }; case SDL_SCANCODE_O: return { 0x18, false };
    case SDL_SCANCODE_P: return { 0x19, false }; case SDL_SCANCODE_Q: return { 0x10, false }; case SDL_SCANCODE_R: return { 0x13, false };
    case SDL_SCANCODE_S: return { 0x1F, false }; case SDL_SCANCODE_T: return { 0x14, false }; case SDL_SCANCODE_U: return { 0x16, false };
    case SDL_SCANCODE_V: return { 0x2F, false }; case SDL_SCANCODE_W: return { 0x11, false }; case SDL_SCANCODE_X: return { 0x2D, false };
    case SDL_SCANCODE_Y: return { 0x15, false }; case SDL_SCANCODE_Z: return { 0x2C, false };
    case SDL_SCANCODE_1: return { 0x02, false }; case SDL_SCANCODE_2: return { 0x03, false }; case SDL_SCANCODE_3: return { 0x04, false };
    case SDL_SCANCODE_4: return { 0x05, false }; case SDL_SCANCODE_5: return { 0x06, false }; case SDL_SCANCODE_6: return { 0x07, false };
    case SDL_SCANCODE_7: return { 0x08, false }; case SDL_SCANCODE_8: return { 0x09, false }; case SDL_SCANCODE_9: return { 0x0A, false };
    case SDL_SCANCODE_0: return { 0x0B, false };
    case SDL_SCANCODE_RETURN: return { 0x1C, false }; case SDL_SCANCODE_ESCAPE: return { 0x01, false }; case SDL_SCANCODE_BACKSPACE: return { 0x0E, false };
    case SDL_SCANCODE_TAB: return { 0x0F, false }; case SDL_SCANCODE_SPACE: return { 0x39, false };
    case SDL_SCANCODE_MINUS: return { 0x0C, false }; case SDL_SCANCODE_EQUALS: return { 0x0D, false };
    case SDL_SCANCODE_LEFTBRACKET: return { 0x1A, false }; case SDL_SCANCODE_RIGHTBRACKET: return { 0x1B, false };
    case SDL_SCANCODE_BACKSLASH: return { 0x2B, false }; case SDL_SCANCODE_NONUSHASH: return { 0x2B, false };
    case SDL_SCANCODE_SEMICOLON: return { 0x27, false }; case SDL_SCANCODE_APOSTROPHE: return { 0x28, false };
    case SDL_SCANCODE_GRAVE: return { 0x29, false }; case SDL_SCANCODE_COMMA: return { 0x33, false };
    case SDL_SCANCODE_PERIOD: return { 0x34, false }; case SDL_SCANCODE_SLASH: return { 0x35, false };
    case SDL_SCANCODE_NONUSBACKSLASH: return { 0x56, false };
    case SDL_SCANCODE_CAPSLOCK: return { 0x3A, false };
    case SDL_SCANCODE_F1: return { 0x3B, false }; case SDL_SCANCODE_F2: return { 0x3C, false }; case SDL_SCANCODE_F3: return { 0x3D, false };
    case SDL_SCANCODE_F4: return { 0x3E, false }; case SDL_SCANCODE_F5: return { 0x3F, false }; case SDL_SCANCODE_F6: return { 0x40, false };
    case SDL_SCANCODE_F7: return { 0x41, false }; case SDL_SCANCODE_F8: return { 0x42, false }; case SDL_SCANCODE_F9: return { 0x43, false };
    case SDL_SCANCODE_F10: return { 0x44, false }; case SDL_SCANCODE_F11: return { 0x57, false }; case SDL_SCANCODE_F12: return { 0x58, false };
    case SDL_SCANCODE_PRINTSCREEN: return { 0x37, true }; case SDL_SCANCODE_SCROLLLOCK: return { 0x46, false };
    case SDL_SCANCODE_PAUSE: return { 0x45, false };
    case SDL_SCANCODE_INSERT: return { 0x52, true }; case SDL_SCANCODE_HOME: return { 0x47, true }; case SDL_SCANCODE_PAGEUP: return { 0x49, true };
    case SDL_SCANCODE_DELETE: return { 0x53, true }; case SDL_SCANCODE_END: return { 0x4F, true }; case SDL_SCANCODE_PAGEDOWN: return { 0x51, true };
    case SDL_SCANCODE_RIGHT: return { 0x4D, true }; case SDL_SCANCODE_LEFT: return { 0x4B, true };
    case SDL_SCANCODE_DOWN: return { 0x50, true }; case SDL_SCANCODE_UP: return { 0x48, true };
    case SDL_SCANCODE_NUMLOCKCLEAR: return { 0x45, true };
    case SDL_SCANCODE_KP_DIVIDE: return { 0x35, true }; case SDL_SCANCODE_KP_MULTIPLY: return { 0x37, false };
    case SDL_SCANCODE_KP_MINUS: return { 0x4A, false }; case SDL_SCANCODE_KP_PLUS: return { 0x4E, false };
    case SDL_SCANCODE_KP_ENTER: return { 0x1C, true };
    case SDL_SCANCODE_KP_1: return { 0x4F, false }; case SDL_SCANCODE_KP_2: return { 0x50, false }; case SDL_SCANCODE_KP_3: return { 0x51, false };
    case SDL_SCANCODE_KP_4: return { 0x4B, false }; case SDL_SCANCODE_KP_5: return { 0x4C, false }; case SDL_SCANCODE_KP_6: return { 0x4D, false };
    case SDL_SCANCODE_KP_7: return { 0x47, false }; case SDL_SCANCODE_KP_8: return { 0x48, false }; case SDL_SCANCODE_KP_9: return { 0x49, false };
    case SDL_SCANCODE_KP_0: return { 0x52, false }; case SDL_SCANCODE_KP_PERIOD: return { 0x53, false };
    case SDL_SCANCODE_LCTRL: return { 0x1D, false }; case SDL_SCANCODE_RCTRL: return { 0x1D, true };
    case SDL_SCANCODE_LSHIFT: return { 0x2A, false }; case SDL_SCANCODE_RSHIFT: return { 0x36, false };
    case SDL_SCANCODE_LALT: return { 0x38, false }; case SDL_SCANCODE_RALT: return { 0x38, true };
    case SDL_SCANCODE_LGUI: return { 0x5B, true }; case SDL_SCANCODE_RGUI: return { 0x5C, true };
    case SDL_SCANCODE_APPLICATION: return { 0x5D, true };
    default: return { 0, false };
    }
}
// the virtual key Windows gives a key on the keyboard layout in use: a letter or digit key its
// letter or digit; a punctuation key the VK_OEM_ code of the character it types (as on US
// layouts; a key typing a character outside these gets the US key's code at its place); the
// rest by what they are
UINT LayoutVirtualKey(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_RETURN: return VK_RETURN; case SDL_SCANCODE_ESCAPE: return VK_ESCAPE; case SDL_SCANCODE_BACKSPACE: return VK_BACK;
    case SDL_SCANCODE_TAB: return VK_TAB; case SDL_SCANCODE_SPACE: return VK_SPACE; case SDL_SCANCODE_CAPSLOCK: return VK_CAPITAL;
    case SDL_SCANCODE_SCROLLLOCK: return VK_SCROLL;
    case SDL_SCANCODE_INSERT: return VK_INSERT; case SDL_SCANCODE_HOME: return VK_HOME; case SDL_SCANCODE_PAGEUP: return VK_PRIOR;
    case SDL_SCANCODE_DELETE: return VK_DELETE; case SDL_SCANCODE_END: return VK_END; case SDL_SCANCODE_PAGEDOWN: return VK_NEXT;
    case SDL_SCANCODE_RIGHT: return VK_RIGHT; case SDL_SCANCODE_LEFT: return VK_LEFT; case SDL_SCANCODE_DOWN: return VK_DOWN; case SDL_SCANCODE_UP: return VK_UP;
    case SDL_SCANCODE_LGUI: return VK_LWIN; case SDL_SCANCODE_RGUI: return VK_RWIN; case SDL_SCANCODE_APPLICATION: return VK_APPS;
    case SDL_SCANCODE_NONUSBACKSLASH: break;
    default: break;
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return VK_F1 + (sc - SDL_SCANCODE_F1);
    auto oem = [](int c) -> UINT {
        if (c >= 'a' && c <= 'z') return (UINT)(c - 'a' + 'A');
        if (c >= '0' && c <= '9') return (UINT)c;
        switch (c) {
        case ';': return VK_OEM_1; case '=': return VK_OEM_PLUS; case ',': return VK_OEM_COMMA; case '-': return VK_OEM_MINUS;
        case '.': return VK_OEM_PERIOD; case '/': return VK_OEM_2; case '`': return VK_OEM_3; case '[': return VK_OEM_4;
        case '\\': return VK_OEM_5; case ']': return VK_OEM_6; case '\'': return VK_OEM_7;
        }
        return 0;
    };
    if (UINT v = oem((int)SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false))) return v;
    // (the character is not one of these: the US key at this place)
    switch (sc) {
    case SDL_SCANCODE_SEMICOLON: return VK_OEM_1; case SDL_SCANCODE_EQUALS: return VK_OEM_PLUS; case SDL_SCANCODE_COMMA: return VK_OEM_COMMA;
    case SDL_SCANCODE_MINUS: return VK_OEM_MINUS; case SDL_SCANCODE_PERIOD: return VK_OEM_PERIOD; case SDL_SCANCODE_SLASH: return VK_OEM_2;
    case SDL_SCANCODE_GRAVE: return VK_OEM_3; case SDL_SCANCODE_LEFTBRACKET: return VK_OEM_4; case SDL_SCANCODE_BACKSLASH: return VK_OEM_5;
    case SDL_SCANCODE_NONUSHASH: return VK_OEM_5; case SDL_SCANCODE_RIGHTBRACKET: return VK_OEM_6; case SDL_SCANCODE_APOSTROPHE: return VK_OEM_7;
    case SDL_SCANCODE_NONUSBACKSLASH: return VK_OEM_102;
    default: break;
    }
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return '0';
    return 0;
}
UINT VirtualKeyOf(SDL_Scancode sc, KeyPlace p, SDL_Keymod mod) {
    // keys whose virtual key does not depend on the layout (the number pad by its Num Lock)
    bool num = (mod & SDL_KMOD_NUM) != 0;
    switch (sc) {
    case SDL_SCANCODE_KP_0: return num ? VK_NUMPAD0 : VK_INSERT; case SDL_SCANCODE_KP_1: return num ? VK_NUMPAD1 : VK_END;
    case SDL_SCANCODE_KP_2: return num ? VK_NUMPAD2 : VK_DOWN;   case SDL_SCANCODE_KP_3: return num ? VK_NUMPAD3 : VK_NEXT;
    case SDL_SCANCODE_KP_4: return num ? VK_NUMPAD4 : VK_LEFT;   case SDL_SCANCODE_KP_5: return num ? VK_NUMPAD5 : VK_CLEAR;
    case SDL_SCANCODE_KP_6: return num ? VK_NUMPAD6 : VK_RIGHT;  case SDL_SCANCODE_KP_7: return num ? VK_NUMPAD7 : VK_HOME;
    case SDL_SCANCODE_KP_8: return num ? VK_NUMPAD8 : VK_UP;     case SDL_SCANCODE_KP_9: return num ? VK_NUMPAD9 : VK_PRIOR;
    case SDL_SCANCODE_KP_PERIOD: return num ? VK_DECIMAL : VK_DELETE;
    case SDL_SCANCODE_KP_DIVIDE: return VK_DIVIDE; case SDL_SCANCODE_KP_MULTIPLY: return VK_MULTIPLY;
    case SDL_SCANCODE_KP_MINUS: return VK_SUBTRACT; case SDL_SCANCODE_KP_PLUS: return VK_ADD; case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return VK_SHIFT;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return VK_CONTROL;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return VK_MENU;
    case SDL_SCANCODE_PAUSE: return VK_PAUSE; case SDL_SCANCODE_NUMLOCKCLEAR: return VK_NUMLOCK;
    case SDL_SCANCODE_PRINTSCREEN: return VK_SNAPSHOT;
    default: break;
    }
    if (!p.scan) return 0;
#ifdef _WIN32
    // (Windows build: the virtual key Windows' keyboard layout gives this key: the layouts
    // number their punctuation keys each their own way, a UK keyboard's # key VK_OEM_7)
    if (UINT v = MapVirtualKeyA(p.scan | (p.ext ? 0xE000u : 0u), 3 /* MAPVK_VSC_TO_VK_EX */)) {
        if (v == VK_LSHIFT || v == VK_RSHIFT) return VK_SHIFT;
        if (v == VK_LCONTROL || v == VK_RCONTROL) return VK_CONTROL;
        if (v == VK_LMENU || v == VK_RMENU) return VK_MENU;
        return v;
    }
#endif
    return LayoutVirtualKey(sc);
}
}  // namespace

// ------------------------------------------------------------------ classes and windows
uint16_t RegisterWindowClass(const void* wcx) {
    if (!Start()) return 0;
    auto wc = (const WNDCLASSEXA*)wcx;
    std::string name = ((uintptr_t)wc->lpszClassName >> 16) ? wc->lpszClassName : ("#" + std::to_string((uintptr_t)wc->lpszClassName));
    std::lock_guard<std::recursive_mutex> g(s_mx);
    s_classes[Lower(name)] = { wc->lpfnWndProc, wc->style, wc->hCursor };
    return s_nextAtom++;
}
uint16_t RegisterWindowClassPlain(const void* wcp) {
    auto wc = (const WNDCLASSA*)wcp;
    WNDCLASSEXA x = {}; x.cbSize = sizeof x; x.style = wc->style; x.lpfnWndProc = wc->lpfnWndProc; x.lpszClassName = wc->lpszClassName; x.hCursor = wc->hCursor;
    return RegisterWindowClass(&x);
}
bool UnregisterWindowClass(const char* name, void*) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    return name && ((uintptr_t)name >> 16) && s_classes.erase(Lower(name)) > 0;
}
void* WindowCreatePlain(uint32_t ex, const char* cls, const char* title, uint32_t style, int x, int y, int w, int h,
                        void* parent, void*, void*, void*) {
    if (!Start()) return nullptr;
    std::string name = cls && ((uintptr_t)cls >> 16) ? cls : "";
    Class c = {};
    {
        std::lock_guard<std::recursive_mutex> g(s_mx);
        auto it = s_classes.find(Lower(name));
        if (it == s_classes.end()) { Log("sdl: a window of an unknown class (%s)", name.c_str()); return nullptr; }
        c = it->second;
    }
    Wnd* wd = new Wnd;
    wd->cls = name; wd->proc = c.proc; wd->classStyle = c.style; wd->classCursor = c.cursor;
    wd->style = (LONG)style; wd->exStyle = (LONG)ex; wd->thread = SDL_GetCurrentThreadID(); if (!s_eventThread) s_eventThread = wd->thread;
    bool shown = (style & WS_CHILD) == 0 && parent == nullptr && title != nullptr;   // (a top-level window with a title: the game's)
    if (shown) {
        int cw = (w > 0 && w != (int)CW_USEDEFAULT) ? w : 640, ch = (h > 0 && h != (int)CW_USEDEFAULT) ? h : 480;
        SDL_WindowFlags f = SDL_WINDOW_HIDDEN | ((style & WS_CAPTION) == WS_CAPTION ? 0 : SDL_WINDOW_BORDERLESS);
        if (gpu::g_openGL) {      // (the renderer draws with OpenGL: gpu_gl.cpp)
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
            if (plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "GLDebug", 0)) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
            f |= SDL_WINDOW_OPENGL;
        }
        wd->sdl = SDL_CreateWindow(title ? title : "", cw, ch, f);
        if (!wd->sdl) { Log("sdl: the window could not be made: %s", SDL_GetError()); delete wd; return nullptr; }
        if (x != (int)CW_USEDEFAULT && y != (int)CW_USEDEFAULT) SDL_SetWindowPosition(wd->sdl, x, y);
#ifdef _WIN32
        wd->h = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(wd->sdl), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#endif
        if (!wd->h) wd->h = (HWND)wd->sdl;
    } else {
        wd->h = (HWND)(s_nextFake += 0x10);
    }
    {
        std::lock_guard<std::recursive_mutex> g(s_mx);
        s_wnds[wd->h] = wd;
    }
    if (style & WS_VISIBLE) { /* (shown by ShowWindow below, as the game does) */ }
    Log("sdl: window %p (%s%s)", (void*)wd->h, name.c_str(), wd->sdl ? "" : ", not shown");
    return wd->h;
}
bool WindowShow(void* h, int how) {
    Wnd* w = Find((HWND)h);
    if (!w) return false;
    bool was = w->visible;
    if (!w->sdl) return was;
    if (how == SW_HIDE) { SDL_HideWindow(w->sdl); w->visible = false; return was; }
    SDL_ShowWindow(w->sdl);
    w->visible = true;
    if (!was) {
        w->needsPaint = true;
        SDL_RaiseWindow(w->sdl);
        Activate(w, true);
        NotifyPlace(w);
    }
    return was;
}
bool WindowUpdate(void* h) {
    Wnd* w = Find((HWND)h);
    if (!w) return false;
    if (w->needsPaint) Send(w, WM_PAINT, 0, 0);
    return true;
}
void* WindowFocus(void* h) {
    void* prev = nullptr;
    if (SDL_Window* k = SDL_GetKeyboardFocus()) { std::lock_guard<std::recursive_mutex> g(s_mx); for (auto& x : s_wnds) if (x.second->sdl == k) prev = x.first; }
    if (Wnd* w = Find((HWND)h)) if (w->sdl) SDL_RaiseWindow(w->sdl);
    return prev;
}
}  // namespace sdlw
namespace gpu_gl { void WindowClosing(void* sdlWindow); }   // (gpu_gl.cpp)
namespace sdlw {
bool WindowDestroy(void* h) {
    Wnd* w = Find((HWND)h);
    if (!w) return false;
    Log("sdl: window %p destroyed (called from %p)", h, __builtin_return_address(0));
    Send(w, WM_DESTROY, 0, 0);
    Send(w, WM_NCDESTROY, 0, 0);
    if (s_locked == w) { s_locked = nullptr; if (w->sdl) SDL_SetWindowRelativeMouseMode(w->sdl, false); SDL_WarpMouseGlobal(s_virtX, s_virtY); }
    {
        std::lock_guard<std::recursive_mutex> g(s_mx);
        s_wnds.erase(w->h);
        for (auto it = s_queue.begin(); it != s_queue.end();) if (it->hwnd == w->h) it = s_queue.erase(it); else ++it;
    }
    if (w->sdl) { gpu_gl::WindowClosing(w->sdl); SDL_DestroyWindow(w->sdl); }
    delete w;
    return true;
}
long WindowLong(void* h, int i) {
    Wnd* w = Find((HWND)h);
    if (!w) return 0;
    switch (i) {
    case GWL_STYLE: return w->style | (w->visible ? WS_VISIBLE : 0);
    case GWL_EXSTYLE: return w->exStyle;
    case GWL_WNDPROC: return (long)(LONG_PTR)w->proc;
    case GWL_USERDATA: return (long)w->userData;
    default: return 0;
    }
}
long WindowLongSet(void* h, int i, long v) {
    Wnd* w = Find((HWND)h);
    if (!w) return 0;
    long old = WindowLong(h, i);
    switch (i) {
    case GWL_STYLE:
        w->style = v & ~WS_VISIBLE;
        if (w->sdl) SDL_SetWindowBordered(w->sdl, (v & WS_CAPTION) == WS_CAPTION);
        break;
    case GWL_EXSTYLE: w->exStyle = v; break;
    case GWL_WNDPROC: w->proc = (WNDPROC)(LONG_PTR)v; break;
    case GWL_USERDATA: w->userData = v; break;
    }
    return old;
}
uint32_t SetWindowClassLong(void* h, int i, long v) {
    Wnd* w = Find((HWND)h);
    if (!w) return 0;
    if (i == GCL_HCURSOR) { uint32_t old = (uint32_t)(uintptr_t)w->classCursor; w->classCursor = (HCURSOR)(LONG_PTR)v; return old; }
    if (i == GCL_STYLE) { uint32_t old = w->classStyle; w->classStyle = (uint32_t)v; return old; }
    return 0;
}
void* SetPointerShape(void* c) {
    void* prev = s_cursor;
    s_cursor = (HCURSOR)c;
    if (c) SDL_ShowCursor(); else SDL_HideCursor();
    return prev;
}
void* PaintBegin(void* h, void* ps) {
    Wnd* w = Find((HWND)h);
    auto p = (PAINTSTRUCT*)ps;
    if (p) { memset(p, 0, sizeof *p); if (w && w->sdl) { int cw, ch; SDL_GetWindowSizeInPixels(w->sdl, &cw, &ch); p->rcPaint = { 0, 0, cw, ch }; } }
    if (w) w->needsPaint = false;
#ifdef _WIN32
    if (p && w && w->sdl) p->hdc = GetDC(w->h);   // (a real drawing context for the window, as BeginPaint gives)
    return p ? p->hdc : nullptr;
#else
    return nullptr;
#endif
}
bool PaintEnd(void* h, const void* ps) {
#ifdef _WIN32
    auto p = (const PAINTSTRUCT*)ps;
    if (p && p->hdc) ReleaseDC((HWND)h, p->hdc);
#endif
    return true;
}

// ------------------------------------------------------------------ messages
static void Pump();
bool MessagePeek(void* m, void* h, uint32_t first, uint32_t last, uint32_t flags) {
    Pump();
    std::lock_guard<std::recursive_mutex> g(s_mx);
    for (auto it = s_queue.begin(); it != s_queue.end(); ++it) {
        if (h && it->hwnd != (HWND)h) continue;
        if ((first || last) && (it->message < first || it->message > last)) continue;
        *(MSG*)m = *it;
        if (flags & PM_REMOVE) s_queue.erase(it);
        return true;
    }
    // nothing waiting: a window that needs painting gets WM_PAINT (as Windows makes it then)
    for (auto& x : s_wnds) {
        Wnd* w = x.second;
        if (!w->needsPaint || !w->visible || (h && w->h != (HWND)h)) continue;
        if ((first || last) && (WM_PAINT < first || WM_PAINT > last)) continue;
        MSG msg = {}; msg.hwnd = w->h; msg.message = WM_PAINT; msg.time = (DWORD)SDL_GetTicks();
        *(MSG*)m = msg;
        return true;
    }
    return false;
}
bool WindowPost(void* h, uint32_t m, uintptr_t wp, intptr_t lp) { Post((HWND)h, m, wp, lp); return true; }
void PostQuit(int code) { Post(nullptr, WM_QUIT, (WPARAM)code, 0); }
intptr_t MessageSend(void* h, uint32_t m, uintptr_t wp, intptr_t lp) {
    Wnd* w = Find((HWND)h);
    if (!w) return 0;
    if (m == WM_SETICON) return 0;               // (Sherman's icon: the SDL window keeps its own)
    return Send(w, m, wp, lp);
}
intptr_t DispatchWindowMessage(const void* mp) {
    auto m = (const MSG*)mp;
    if (!m || !m->hwnd) return 0;
    Wnd* w = Find(m->hwnd);
    return w ? Send(w, m->message, m->wParam, m->lParam) : 0;
}
intptr_t DefaultWindowProc(void* h, uint32_t m, uintptr_t wp, intptr_t lp) {
    switch (m) {
    case WM_CLOSE: Log("sdl: WM_CLOSE reached the default window procedure: the window is destroyed"); WindowDestroy(h); return 0;
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_CLOSE) { Log("sdl: SC_CLOSE"); Wnd* w = Find((HWND)h); Send(w, WM_CLOSE, 0, 0); } return 0;
    default: return 0;
    }
}
void* WindowProcReplace(void* h, void* proc) {
    Wnd* w = Find((HWND)h);
    if (!w) return nullptr;
    void* old = (void*)w->proc;
    w->proc = (WNDPROC)proc;
    return old;
}
intptr_t WindowProcCall(void* proc, void* h, uint32_t m, uintptr_t wp, intptr_t lp) { return proc ? ((WNDPROC)proc)((HWND)h, m, wp, lp) : 0; }

// typed text: WM_CHAR after a key that types a character (TranslateMessage)
bool TranslateMessageKeys(const void* mp) {
    auto m = (const MSG*)mp;
    if (!m || (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN)) return false;
    UINT vk = (UINT)m->wParam;
    int ch = 0;
    SDL_Keymod mod = SDL_GetModState();
    if (vk == VK_BACK) ch = 8; else if (vk == VK_TAB) ch = 9; else if (vk == VK_RETURN) ch = 13; else if (vk == VK_ESCAPE) ch = 27;
    else {
        uint16_t scan = (uint16_t)((m->lParam >> 16) & 0xff); bool ext = (m->lParam >> 24) & 1;
        for (int s = SDL_SCANCODE_A; s < SDL_SCANCODE_COUNT && !ch; s++) {
            KeyPlace p = PlaceOf((SDL_Scancode)s);
            if (p.scan != scan || p.ext != ext) continue;
            SDL_Keycode k = SDL_GetKeyFromScancode((SDL_Scancode)s, mod, false);
            if (k >= 32 && k < 256 && !(mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT))) ch = (int)k;
            break;
        }
    }
    if (!ch) return false;
    Post(m->hwnd, m->message == WM_SYSKEYDOWN ? WM_SYSCHAR : WM_CHAR, (WPARAM)ch, m->lParam);
    return true;
}

// SDL's events as the window's messages
static WPARAM MouseFlags(SDL_MouseButtonFlags b, SDL_Keymod mod) {
    WPARAM f = 0;
    if (b & SDL_BUTTON_LMASK) f |= MK_LBUTTON; if (b & SDL_BUTTON_RMASK) f |= MK_RBUTTON; if (b & SDL_BUTTON_MMASK) f |= MK_MBUTTON;
    if (b & SDL_BUTTON_X1MASK) f |= MK_XBUTTON1; if (b & SDL_BUTTON_X2MASK) f |= MK_XBUTTON2;
    if (mod & SDL_KMOD_SHIFT) f |= MK_SHIFT; if (mod & SDL_KMOD_CTRL) f |= MK_CONTROL;
    return f;
}
static void Pump() {
    // only on the window's thread (the game's loading thread asks for messages too: it gets
    // what is already in the queue)
    if (s_eventThread && SDL_GetCurrentThreadID() != s_eventThread) return;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
            Wnd* w = FindSdl(e.key.windowID);
            if (!w) break;
            KeyPlace p = PlaceOf(e.key.scancode);
            UINT vk = VirtualKeyOf(e.key.scancode, p, e.key.mod);
            if (!vk) break;
            bool down = e.type == SDL_EVENT_KEY_DOWN;
            bool alt = (e.key.mod & SDL_KMOD_ALT) != 0, ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
            bool sys = (alt && !ctrl) || vk == VK_F10 || (vk == VK_MENU && !ctrl);
            LPARAM lp = 1 | ((LPARAM)p.scan << 16) | (p.ext ? 1 << 24 : 0) | (alt ? 1 << 29 : 0);
            if (down) { if (e.key.repeat) lp |= 1 << 30; }
            else lp |= (LPARAM)0xC0000000;
            Post(w->h, sys ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP), vk, lp);
            break;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            Wnd* w = FindSdl(e.motion.windowID);
            if (!w) break;
            float x = e.motion.x, y = e.motion.y;
            // the movement, as Windows' raw input gives it whether or not the pointer is held
            // (input.cpp uses it only for mouse-look and the GOCODE MENU, which hold the pointer)
            if (s_rawWanted && (e.motion.xrel != 0 || e.motion.yrel != 0)) {
                s_rawDX += (int32_t)lrintf(e.motion.xrel); s_rawDY += (int32_t)lrintf(e.motion.yrel);
                if (!s_rawPosted) { s_rawPosted = true; Post(w->h, WM_INPUT, 0, 0); }
            }
            if (s_locked == w) {
                int wx = 0, wy = 0; SDL_GetWindowPosition(w->sdl, &wx, &wy);
                x = s_virtX - wx; y = s_virtY - wy;
            }
            Post(w->h, WM_MOUSEMOVE, MouseFlags(e.motion.state, SDL_GetModState()), MAKELPARAM((WORD)(short)x, (WORD)(short)y));
            break;
        }
        case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_REMOVED: {
            void PadsChanged(); PadsChanged();
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
            Wnd* w = FindSdl(e.button.windowID);
            if (!w) break;
            bool down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            bool dbl = down && e.button.clicks == 2 && (w->classStyle & CS_DBLCLKS);
            UINT m = 0; WPARAM extra = 0;
            switch (e.button.button) {
            case SDL_BUTTON_LEFT: m = dbl ? WM_LBUTTONDBLCLK : down ? WM_LBUTTONDOWN : WM_LBUTTONUP; break;
            case SDL_BUTTON_RIGHT: m = dbl ? WM_RBUTTONDBLCLK : down ? WM_RBUTTONDOWN : WM_RBUTTONUP; break;
            case SDL_BUTTON_MIDDLE: m = dbl ? WM_MBUTTONDBLCLK : down ? WM_MBUTTONDOWN : WM_MBUTTONUP; break;
            case SDL_BUTTON_X1: m = down ? WM_XBUTTONDOWN : WM_XBUTTONUP; extra = (WPARAM)XBUTTON1 << 16; break;
            case SDL_BUTTON_X2: m = down ? WM_XBUTTONDOWN : WM_XBUTTONUP; extra = (WPARAM)XBUTTON2 << 16; break;
            }
            if (!m) break;
            float x = 0, y = 0; SDL_MouseButtonFlags b = SDL_GetMouseState(&x, &y);
            Post(w->h, m, MouseFlags(b, SDL_GetModState()) | extra, MAKELPARAM((WORD)(short)e.button.x, (WORD)(short)e.button.y));
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            Wnd* w = FindSdl(e.wheel.windowID);
            if (!w) break;
            int notches = (int)(e.wheel.y * (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1) * WHEEL_DELTA);
            if (!notches) break;
            float gx = 0, gy = 0; SDL_GetGlobalMouseState(&gx, &gy);
            Post(w->h, WM_MOUSEWHEEL, MAKEWPARAM((WORD)MouseFlags(SDL_GetMouseState(nullptr, nullptr), SDL_GetModState()), (WORD)(short)notches),
                 MAKELPARAM((WORD)(short)gx, (WORD)(short)gy));
            break;
        }
        case SDL_EVENT_WINDOW_FOCUS_GAINED: Activate(FindSdl(e.window.windowID), true); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: Activate(FindSdl(e.window.windowID), false); break;
        case SDL_EVENT_WINDOW_EXPOSED: if (Wnd* w = FindSdl(e.window.windowID)) w->needsPaint = true; break;
        case SDL_EVENT_WINDOW_MOVED: case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: NotifyPlace(FindSdl(e.window.windowID)); break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: Log("sdl: the window was asked to close (Alt+F4, or by the system)"); if (Wnd* w = FindSdl(e.window.windowID)) Send(w, WM_CLOSE, 0, 0); break;
        case SDL_EVENT_QUIT: Log("sdl: quit requested by the system (not passed to the game)"); break;
        default: break;
        }
    }
}

// ------------------------------------------------------------------ the pointer, place and size
bool PointerPos(int32_t& x, int32_t& y) {
    if (s_locked) { x = (int32_t)s_virtX; y = (int32_t)s_virtY; return true; }
    float fx = 0, fy = 0; SDL_GetGlobalMouseState(&fx, &fy); x = (int32_t)fx; y = (int32_t)fy; return true;
}
bool PointerMove(int32_t x, int32_t y) {
    if (s_locked) { s_virtX = (float)x; s_virtY = (float)y; return true; }
    return SDL_WarpMouseGlobal((float)x, (float)y);
}
// Steam's on-screen keyboard (SDL opens it through Steam on a Steam Deck, where Steam sets
// SteamDeck=1; its keys arrive as the keyboard's). Nowhere else: no other on-screen keyboard.
bool ScreenKeyboard(void* h, bool show, int x, int y, int cx, int cy) {
    static int deck = -1;
    if (deck < 0) {
        const char* e = getenv("SteamDeck"); deck = (e && atoi(e) == 1) ? 1 : 0;
        if (deck) {
            Log("sdl: Steam Deck: text boxes open Steam's keyboard");
            // Sherman asks Steam for its keyboard itself (below): SDL's own asking (with each start
            // and stop of text input) raced with it, a close arriving after an open
            SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
        }
    }
    Wnd* w = Find((HWND)h);
    if (!deck || !w || !w->sdl) return false;
    if (show) {
        SDL_Rect r = { x, y, cx > 0 ? cx : 1, cy > 0 ? cy : 1 };
        SDL_SetTextInputArea(w->sdl, &r, 0);
        if (!SDL_TextInputActive(w->sdl)) SDL_StartTextInput(w->sdl);
        char url[192];
        snprintf(url, sizeof url, "steam://open/keyboard?XPosition=%d&YPosition=%d&Width=%d&Height=%d&Mode=0", r.x, r.y, r.w, r.h);
        SDL_OpenURL(url);            // (Steam shows it, or moves it if it is up already)
    } else {
        if (SDL_TextInputActive(w->sdl)) SDL_StopTextInput(w->sdl);
        SDL_OpenURL("steam://close/keyboard");
    }
    return true;
}
// SteamOS's game mode shows one program at a time: the game is in front even while Steam's
// keyboard (or another overlay of Steam's) has the focus
bool SteamDeckGameMode() {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SteamDeck"); on = (e && atoi(e) == 1) ? 1 : 0; }
    return on == 1;
}
bool PointerLock(void* h, bool on) {
    Wnd* w = on ? Find((HWND)h) : nullptr;
    if (on && (!w || !w->sdl || !s_rawWanted)) return false;
    if (w == s_locked) return true;
    if (s_locked) {
        Wnd* was = s_locked;
        s_locked = nullptr;
        SDL_SetWindowRelativeMouseMode(was->sdl, false);
        SDL_WarpMouseGlobal(s_virtX, s_virtY);   // (the pointer where the game last put it)
    }
    if (w) {
        float fx = 0, fy = 0; SDL_GetGlobalMouseState(&fx, &fy);
        s_virtX = fx; s_virtY = fy;
        if (!SDL_SetWindowRelativeMouseMode(w->sdl, true)) { Log("sdl: relative mouse mode not available: %s", SDL_GetError()); s_rawWanted = false; return false; }
        s_locked = w;
        s_rawDX = s_rawDY = 0;
    }
    return true;
}
bool RawMouseTestFeed(int dx, int dy) {
    Wnd* w = s_locked;
    if (!w) { std::lock_guard<std::recursive_mutex> g(s_mx); for (auto& x : s_wnds) if (x.second->sdl) { w = x.second; break; } }
    if (!w) return true;
    SDL_Event e = {};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.timestamp = SDL_GetTicksNS();
    e.motion.windowID = SDL_GetWindowID(w->sdl);
    e.motion.which = 1;
    e.motion.xrel = (float)dx; e.motion.yrel = (float)dy;
    SDL_GetMouseState(&e.motion.x, &e.motion.y);
    return SDL_PushEvent(&e);
}
// (SteamOS's game mode: not used. gamescope at times stops giving a held pointer's movement, which
// left the mouse doing nothing in a mission (the start dialog too) until the menus; the pointer's
// own movement is used there instead, the game putting it back in the middle, as on Windows)
bool RawMouseRegister(void* h) {
    if (SteamDeckGameMode()) { s_rawWanted = false; Log("sdl: Steam Deck game mode: mouse-look uses the pointer's movement"); return false; }
    s_rawWanted = Find((HWND)h) != nullptr; return s_rawWanted;
}
bool RawMouseRead(intptr_t, int32_t& dx, int32_t& dy) {
    s_rawPosted = false;
    dx = s_rawDX; dy = s_rawDY; s_rawDX = s_rawDY = 0;
    return dx || dy;
}
bool ClientToScreenPoint(void* h, int32_t& x, int32_t& y) {
    Wnd* w = Find((HWND)h);
    if (!w || !w->sdl) return false;
    int wx = 0, wy = 0; SDL_GetWindowPosition(w->sdl, &wx, &wy);
    x += wx; y += wy; return true;
}
bool ScreenToClientPoint(void* h, int32_t& x, int32_t& y) {
    Wnd* w = Find((HWND)h);
    if (!w || !w->sdl) return false;
    int wx = 0, wy = 0; SDL_GetWindowPosition(w->sdl, &wx, &wy);
    x -= wx; y -= wy; return true;
}
bool WindowClientRect(void* h, int32_t r[4]) {
    Wnd* w = Find((HWND)h);
    if (!w || !w->sdl) return false;
    int cw = 0, ch = 0; SDL_GetWindowSizeInPixels(w->sdl, &cw, &ch);
    r[0] = 0; r[1] = 0; r[2] = cw; r[3] = ch; return true;
}
bool WindowScreenRect(void* h, int32_t r[4]) {
    Wnd* w = Find((HWND)h);
    if (!w || !w->sdl) return false;
    int x = 0, y = 0, cw = 0, ch = 0, t = 0, l = 0, b = 0, rt = 0;
    SDL_GetWindowPosition(w->sdl, &x, &y); SDL_GetWindowSizeInPixels(w->sdl, &cw, &ch);
    SDL_GetWindowBordersSize(w->sdl, &t, &l, &b, &rt);
    r[0] = x - l; r[1] = y - t; r[2] = x + cw + rt; r[3] = y + ch + b; return true;
}
bool WindowPlace(void* h, void* after, int x, int y, int cx, int cy, uint32_t flags) {
    Wnd* w = Find((HWND)h);
    if (!w || !w->sdl) return false;
    // (the outer rectangle is asked for: the inside is that less the frame)
    int t = 0, l = 0, b = 0, rt = 0;
    if ((w->style & WS_CAPTION) == WS_CAPTION) {
        int32_t fr[4] = { 0, 0, 0, 0 };
        if (plat::WindowRectForClient(fr, (uint32_t)w->style, (uint32_t)w->exStyle, false)) { l = -fr[0]; t = -fr[1]; rt = fr[2]; b = fr[3]; }
    }
    if (!(flags & SWP_NOSIZE)) SDL_SetWindowSize(w->sdl, cx - l - rt, cy - t - b);
    if (!(flags & SWP_NOMOVE)) SDL_SetWindowPosition(w->sdl, x + l, y + t);
    if (!(flags & SWP_NOZORDER)) {
        if (after == HWND_TOPMOST) SDL_SetWindowAlwaysOnTop(w->sdl, true);
        else if (after == HWND_NOTOPMOST) SDL_SetWindowAlwaysOnTop(w->sdl, false);
    }
    if (flags & SWP_SHOWWINDOW) WindowShow(h, SW_SHOW);
    if (flags & SWP_HIDEWINDOW) WindowShow(h, SW_HIDE);
    SDL_SyncWindow(w->sdl);
    NotifyPlace(w);
    return true;
}
void* WindowForeground() {
    SDL_Window* k = SDL_GetKeyboardFocus();
    if (!k) return nullptr;
    std::lock_guard<std::recursive_mutex> g(s_mx);
    for (auto& x : s_wnds) if (x.second->sdl == k) return x.first;
    return nullptr;
}
bool WindowExists(void* h) { return Find((HWND)h) != nullptr; }
bool WindowIsOurs(void* h) { return Find((HWND)h) != nullptr; }
bool WindowOfThisThread(void* h) { Wnd* w = Find((HWND)h); return w && w->thread == SDL_GetCurrentThreadID(); }
bool WindowTitleSet(void* h, const char* t) { Wnd* w = Find((HWND)h); return w && w->sdl && SDL_SetWindowTitle(w->sdl, t ? t : ""); }
bool WindowMonitor(void* h, int32_t mon[4], int32_t work[4]) {
    Wnd* w = Find((HWND)h);
    SDL_DisplayID d = w && w->sdl ? SDL_GetDisplayForWindow(w->sdl) : SDL_GetPrimaryDisplay();
    if (!d) d = SDL_GetPrimaryDisplay();
    SDL_Rect a, u;
    if (!SDL_GetDisplayBounds(d, &a)) return false;
    if (!SDL_GetDisplayUsableBounds(d, &u)) u = a;
    mon[0] = a.x; mon[1] = a.y; mon[2] = a.x + a.w; mon[3] = a.y + a.h;
    work[0] = u.x; work[1] = u.y; work[2] = u.x + u.w; work[3] = u.y + u.h;
    return true;
}
void DisplayModes(std::vector<std::pair<int, int>>& sizes) {
    if (!Start()) return;
    int n = 0;
    SDL_DisplayMode** m = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &n);
    for (int i = 0; m && i < n; i++) sizes.push_back({ m[i]->w, m[i]->h });
    SDL_free(m);
    // a display that lists no other modes (SteamOS's game mode lists none): the usual sizes up to
    // its own; Sherman draws at the size chosen and scales the picture to the screen
    if (sizes.size() < 2) {
        const SDL_DisplayMode* d = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        if (d && d->w > 0 && d->h > 0) {
            static const int kSizes[][2] = { { 640, 480 }, { 800, 600 }, { 960, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 },
                                             { 1280, 960 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 },
                                             { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
            for (auto& k : kSizes) if (k[0] <= d->w && k[1] <= d->h) sizes.push_back({ k[0], k[1] });
            sizes.push_back({ d->w, d->h });
        }
    }
}
int MessageBoxText(void* owner, const char* text, const char* caption, uint32_t flags) {
    Start();
    SDL_MessageBoxButtonData yesno[2] = { { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, IDYES, "Yes" }, { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, IDNO, "No" } };
    SDL_MessageBoxButtonData okcancel[2] = { { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, IDOK, "OK" }, { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, IDCANCEL, "Cancel" } };
    SDL_MessageBoxButtonData ok[1] = { { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, IDOK, "OK" } };
    SDL_MessageBoxData d = {};
    UINT type = flags & MB_TYPEMASK, icon = flags & MB_ICONMASK;
    d.flags = icon == MB_ICONERROR ? SDL_MESSAGEBOX_ERROR : icon == MB_ICONWARNING ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION;
    Wnd* w = Find((HWND)owner);
    d.window = w ? w->sdl : nullptr;
    d.title = caption ? caption : ""; d.message = text ? text : "";
    if (type == MB_YESNO) { d.numbuttons = 2; d.buttons = yesno; }
    else if (type == MB_OKCANCEL) { d.numbuttons = 2; d.buttons = okcancel; }
    else { d.numbuttons = 1; d.buttons = ok; }
    int pressed = 0;
    if (!SDL_ShowMessageBox(&d, &pressed)) return d.numbuttons == 1 ? IDOK : 0;
    return pressed;
}

// ------------------------------------------------------------------ keys by name
// a virtual key's scan code (as MapVirtualKey: the main key of that code, no extended flag)
uint32_t KeyScanCode(uint32_t vk) {
    switch (vk) {
    case VK_LSHIFT: return 0x2A; case VK_RSHIFT: return 0x36; case VK_LCONTROL: case VK_RCONTROL: return 0x1D;
    case VK_LMENU: case VK_RMENU: return 0x38;
    }
    for (SDL_Keymod m : { (SDL_Keymod)SDL_KMOD_NUM, (SDL_Keymod)SDL_KMOD_NONE })     // (the number pad's keys both ways)
        for (int s = 0; s < SDL_SCANCODE_COUNT; s++) {
            KeyPlace p = PlaceOf((SDL_Scancode)s);
            if (p.scan && VirtualKeyOf((SDL_Scancode)s, p, m) == vk) return p.scan;
        }
    return 0;
}
uint32_t KeyVirtualFromScan(uint32_t scan, bool ext) {
    for (int s = 0; s < SDL_SCANCODE_COUNT; s++) {
        KeyPlace p = PlaceOf((SDL_Scancode)s);
        if (p.scan == scan && p.ext == ext) {
            if (s == SDL_SCANCODE_LSHIFT) return VK_LSHIFT; if (s == SDL_SCANCODE_RSHIFT) return VK_RSHIFT;
            if (s == SDL_SCANCODE_LCTRL) return VK_LCONTROL; if (s == SDL_SCANCODE_RCTRL) return VK_RCONTROL;
            if (s == SDL_SCANCODE_LALT) return VK_LMENU; if (s == SDL_SCANCODE_RALT) return VK_RMENU;
            return VirtualKeyOf((SDL_Scancode)s, p, SDL_KMOD_NONE);   // (as MapVirtualKey: Num Lock not counted)
        }
    }
    return 0;
}
// the keyboard's name for a key, as Windows gives it (its English names; a key that types a
// character is named by that character, on the layout in use)
bool KeyNameText(uint32_t scan, bool ext, char* buf, int size) {
    if (!buf || size < 2) return false;
    static const struct { uint16_t scan; bool ext; const char* name; } kNames[] = {
        { 0x01, false, "Esc" }, { 0x0E, false, "Backspace" }, { 0x0F, false, "Tab" }, { 0x1C, false, "Enter" }, { 0x1D, false, "Ctrl" },
        { 0x2A, false, "Shift" }, { 0x36, false, "Right Shift" }, { 0x37, false, "Num *" }, { 0x38, false, "Alt" }, { 0x39, false, "Space" },
        { 0x3A, false, "Caps Lock" }, { 0x3B, false, "F1" }, { 0x3C, false, "F2" }, { 0x3D, false, "F3" }, { 0x3E, false, "F4" },
        { 0x3F, false, "F5" }, { 0x40, false, "F6" }, { 0x41, false, "F7" }, { 0x42, false, "F8" }, { 0x43, false, "F9" },
        { 0x44, false, "F10" }, { 0x45, false, "Pause" }, { 0x46, false, "Scroll Lock" }, { 0x47, false, "Num 7" }, { 0x48, false, "Num 8" },
        { 0x49, false, "Num 9" }, { 0x4A, false, "Num -" }, { 0x4B, false, "Num 4" }, { 0x4C, false, "Num 5" }, { 0x4D, false, "Num 6" },
        { 0x4E, false, "Num +" }, { 0x4F, false, "Num 1" }, { 0x50, false, "Num 2" }, { 0x51, false, "Num 3" }, { 0x52, false, "Num 0" },
        { 0x53, false, "Num Del" }, { 0x54, false, "Sys Req" }, { 0x57, false, "F11" }, { 0x58, false, "F12" },
        { 0x1C, true, "Num Enter" }, { 0x1D, true, "Right Ctrl" }, { 0x35, true, "Num /" }, { 0x37, true, "Prnt Scrn" },
        { 0x38, true, "Right Alt" }, { 0x45, true, "Num Lock" }, { 0x46, true, "Break" }, { 0x47, true, "Home" }, { 0x48, true, "Up" },
        { 0x49, true, "Page Up" }, { 0x4B, true, "Left" }, { 0x4D, true, "Right" }, { 0x4F, true, "End" }, { 0x50, true, "Down" },
        { 0x51, true, "Page Down" }, { 0x52, true, "Insert" }, { 0x53, true, "Delete" }, { 0x5B, true, "Left Windows" },
        { 0x5C, true, "Right Windows" }, { 0x5D, true, "Application" } };
    for (auto& k : kNames) if (k.scan == scan && k.ext == ext) { snprintf(buf, size, "%s", k.name); return true; }
    if (ext) return false;
    for (int s = 0; s < SDL_SCANCODE_COUNT; s++) {
        KeyPlace p = PlaceOf((SDL_Scancode)s);
        if (p.scan != scan || p.ext) continue;
        SDL_Keycode k = SDL_GetKeyFromScancode((SDL_Scancode)s, SDL_KMOD_NONE, false);
        if (k >= 'a' && k <= 'z') k -= 32;
        else if (k > 0xFF || k < 0x21) {               // (not a character the game's letters have: the US key's)
            static const char kUs[] = "\0\0" "1234567890-=\0\0" "QWERTYUIOP[]\0\0" "ASDFGHJKL;'`\0\\" "ZXCVBNM,./";
            k = scan < sizeof kUs - 1 ? (unsigned char)kUs[scan - 0] : 0;
            if (scan == 0x56) k = '\\';
        }
        if (!k) return false;
        if (k >= 0xE0 && k <= 0xFE && k != 0xF7) k -= 32;   // (Latin-1 letters in capitals, as Windows names them)
        buf[0] = (char)k; buf[1] = 0;
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ game controllers (SDL_Gamepad)
namespace {
SDL_Gamepad* s_pads[plat::kPadSlots] = {};
bool s_padsStarted = false, s_padsChanged = true;
bool s_virtualPad = false;
SDL_JoystickID s_virtualId = 0;
void PadsStart() {
    if (s_padsStarted) return;
    s_padsStarted = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!Start() || !SDL_InitSubSystem(SDL_INIT_GAMEPAD)) { Log("controllers: SDL gamepads not available: %s", SDL_GetError()); return; }
    Log("controllers: SDL gamepads");
}
void PadsRefresh() {
    if (!s_padsChanged) return;
    s_padsChanged = false;
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    SDL_Gamepad* next[plat::kPadSlots] = {};
    // (controllers keep their slots; new ones take the first free slot)
    for (int i = 0; i < plat::kPadSlots; i++) {
        if (!s_pads[i]) continue;
        bool still = false;
        for (int j = 0; j < n; j++) if (SDL_GetGamepadID(s_pads[i]) == ids[j]) still = true;
        if (still) next[i] = s_pads[i];
        else { Log("controllers: %s disconnected", SDL_GetGamepadName(s_pads[i]) ? SDL_GetGamepadName(s_pads[i]) : "a controller"); SDL_CloseGamepad(s_pads[i]); }
    }
    for (int j = 0; j < n; j++) {
        bool have = false;
        for (int i = 0; i < plat::kPadSlots; i++) if (next[i] && SDL_GetGamepadID(next[i]) == ids[j]) have = true;
        if (have) continue;
        for (int i = 0; i < plat::kPadSlots; i++) {
            if (next[i]) continue;
            next[i] = SDL_OpenGamepad(ids[j]);
            if (next[i]) Log("controllers: %s connected (slot %d)", SDL_GetGamepadName(next[i]) ? SDL_GetGamepadName(next[i]) : "a controller", i);
            break;
        }
    }
    SDL_free(ids);
    for (int i = 0; i < plat::kPadSlots; i++) s_pads[i] = next[i];
}
float StickAxis(int16_t v) { return v < 0 ? v / 32768.0f : v / 32767.0f; }
}  // namespace
void PadsChanged() { s_padsChanged = true; }
bool PadRead(int slot, plat::PadState& s) {
    s = plat::PadState();
    if (slot < 0 || slot >= plat::kPadSlots) return false;
    PadsStart();
    if (slot == 0) { Pump(); PadsRefresh(); SDL_UpdateGamepads(); }
    SDL_Gamepad* g = s_pads[slot];
    if (!g || !SDL_GamepadConnected(g)) return false;
    static const struct { SDL_GamepadButton b; uint16_t bit; } kButtons[] = {
        { SDL_GAMEPAD_BUTTON_DPAD_UP, plat::PadUp }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, plat::PadDown },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, plat::PadLeft }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, plat::PadRight },
        { SDL_GAMEPAD_BUTTON_START, plat::PadStart }, { SDL_GAMEPAD_BUTTON_BACK, plat::PadBack },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK, plat::PadLS }, { SDL_GAMEPAD_BUTTON_RIGHT_STICK, plat::PadRS },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, plat::PadLB }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, plat::PadRB },
        { SDL_GAMEPAD_BUTTON_SOUTH, plat::PadA }, { SDL_GAMEPAD_BUTTON_EAST, plat::PadB },
        { SDL_GAMEPAD_BUTTON_WEST, plat::PadX }, { SDL_GAMEPAD_BUTTON_NORTH, plat::PadY } };
    s.connected = true;
    for (auto& k : kButtons) if (SDL_GetGamepadButton(g, k.b)) s.buttons |= k.bit;
    s.lx = StickAxis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX));
    s.ly = -StickAxis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));     // (SDL: down is positive)
    s.rx = StickAxis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX));
    s.ry = -StickAxis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
    s.lt = std::max(0, (int)SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) / 32767.0f;
    s.rt = std::max(0, (int)SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) / 32767.0f;
    // (a stick's -1 shows as just over -1: SDL's axes run -32768..32767 as XInput's do)
    if (s.ly < -1) s.ly = -1; if (s.ry < -1) s.ry = -1;
    return true;
}
void PadVibrate(int slot, float low, float high) {
    if (slot < 0 || slot >= plat::kPadSlots || !s_pads[slot]) return;
    auto w = [](float v) { return (Uint16)(v <= 0 ? 0 : v >= 1 ? 65535 : v * 65535.0f); };
    SDL_RumbleGamepad(s_pads[slot], w(low), w(high), (low > 0 || high > 0) ? 2000 : 0);
}
// test input ([Debug] PadInput) through SDL: a virtual controller, read back as a real one is
bool PadTestFeed(const plat::PadState& t) {
    PadsStart();
    if (!s_virtualPad) {
        s_virtualPad = true;
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.name = "Sherman test controller";
        s_virtualId = SDL_AttachVirtualJoystick(&d);
        Log("controllers: test input through SDL (virtual controller %s)", s_virtualId ? "attached" : SDL_GetError());
        s_padsChanged = true;
    }
    if (!s_virtualId) return false;
    SDL_Joystick* j = SDL_GetJoystickFromID(s_virtualId);
    if (!j) j = SDL_OpenJoystick(s_virtualId);
    if (!j) return false;
    static const struct { int b; uint16_t bit; } kButtons[] = {
        { SDL_GAMEPAD_BUTTON_DPAD_UP, plat::PadUp }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, plat::PadDown },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, plat::PadLeft }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, plat::PadRight },
        { SDL_GAMEPAD_BUTTON_START, plat::PadStart }, { SDL_GAMEPAD_BUTTON_BACK, plat::PadBack },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK, plat::PadLS }, { SDL_GAMEPAD_BUTTON_RIGHT_STICK, plat::PadRS },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, plat::PadLB }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, plat::PadRB },
        { SDL_GAMEPAD_BUTTON_SOUTH, plat::PadA }, { SDL_GAMEPAD_BUTTON_EAST, plat::PadB },
        { SDL_GAMEPAD_BUTTON_WEST, plat::PadX }, { SDL_GAMEPAD_BUTTON_NORTH, plat::PadY } };
    for (auto& k : kButtons) SDL_SetJoystickVirtualButton(j, k.b, (t.buttons & k.bit) != 0);
    auto ax = [](float v) { v = std::max(-1.0f, std::min(1.0f, v)); return (Sint16)(v < 0 ? v * 32768.0f : v * 32767.0f); };
    auto tr = [](float v) { v = std::max(0.0f, std::min(1.0f, v)); return (Sint16)(v * 32767.0f); };
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, ax(t.lx)); SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTY, ax(-t.ly));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTX, ax(t.rx)); SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTY, ax(-t.ry));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, tr(t.lt)); SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, tr(t.rt));
    return true;
}

// in the Windows build: the key functions above, compared with Windows' own for every key
// (ShermanCore.log, at the start in SDL mode)
void KeysCompare(uint32_t (*winVk)(uint32_t, bool), uint32_t (*winScan)(uint32_t), bool (*winName)(uint32_t, bool, char*, int)) {
    int checked = 0, differ = 0;
    for (int ext = 0; ext < 2; ext++)
        for (uint32_t sc = 1; sc < 0x80; sc++) {
            char a[64] = {}, b[64] = {};
            bool ha = KeyNameText(sc, ext != 0, a, sizeof a), hb = winName(sc, ext != 0, b, sizeof b);
            uint32_t va = KeyVirtualFromScan(sc, ext != 0), vb = winVk(sc, ext != 0);
            bool placeKnown = false;
            for (int s = 0; s < SDL_SCANCODE_COUNT && !placeKnown; s++) { KeyPlace p = PlaceOf((SDL_Scancode)s); placeKnown = p.scan == sc && p.ext == (ext != 0); }
            if (!placeKnown) continue;
            checked++;
            bool nameSame = (ha == hb) && (!ha || _stricmp(a, b) == 0);
            if (!nameSame || va != vb) { differ++; Log("keys: %02x%s name \"%s\" (Windows \"%s\") vk %02x (Windows %02x)", sc, ext ? " ext" : "", ha ? a : "-", hb ? b : "-", va, vb); }
        }
    int scanDiffer = 0;
    for (uint32_t vk = 1; vk < 0xFF; vk++) {
        uint32_t a = KeyScanCode(vk), b = winScan(vk);
        if (a != b) { scanDiffer++; if (a || vk < 0xA0) Log("keys: vk %02x scan %02x (Windows %02x)", vk, a, b); }
    }
    Log("keys: %d keys compared with Windows: %d differ; scan codes of virtual keys: %d differ", checked, differ, scanDiffer);
}

}  // namespace sdlw

// the SDL window of a window handle (gpu_gl.cpp: the OpenGL context goes on it)
void* SdlWindowOf(void* hwnd) { sdlw::Wnd* w = sdlw::Find((HWND)hwnd); return w ? (void*)w->sdl : nullptr; }
