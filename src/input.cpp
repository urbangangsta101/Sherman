// Window management and mouse coordinate translation.
//
// The game believes it owns a 640x480 (or 800x600) fullscreen display. We show it in a
// borderless window at the desktop resolution instead, so every cursor position the game
// sees or sets is translated between real window pixels and the game's own pixels.
#include "objects.h"
#include "platform.h"
#include <math.h>
#include <algorithm>
#include <atomic>

static WNDPROC s_origProc = nullptr;

// the system's own pointer and window calls (the platform layer's), for the game's window
static BOOL Real_GetCursorPos(LPPOINT p) { int32_t x, y; if (!plat::PointerPos(x, y)) return FALSE; p->x = x; p->y = y; return TRUE; }
static BOOL Real_SetCursorPos(int x, int y) { return plat::PointerMove(x, y); }
static BOOL Real_ClientToScreen(HWND h, LPPOINT p) { if (!p) return FALSE; int32_t x = p->x, y = p->y; if (!plat::ClientToScreenPoint(h, x, y)) return FALSE; p->x = x; p->y = y; return TRUE; }
static BOOL Real_ScreenToClient(HWND h, LPPOINT p) { if (!p) return FALSE; int32_t x = p->x, y = p->y; if (!plat::ScreenToClientPoint(h, x, y)) return FALSE; p->x = x; p->y = y; return TRUE; }
static BOOL Real_GetClientRect(HWND h, LPRECT r) { int32_t q[4]; if (!r || !plat::WindowClientRect(h, q)) return FALSE; r->left = q[0]; r->top = q[1]; r->right = q[2]; r->bottom = q[3]; return TRUE; }
static BOOL Real_GetWindowRect(HWND h, LPRECT r) { int32_t q[4]; if (!r || !plat::WindowScreenRect(h, q)) return FALSE; r->left = q[0]; r->top = q[1]; r->right = q[2]; r->bottom = q[3]; return TRUE; }
static BOOL Real_SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT f) { return plat::WindowPlace(h, after, x, y, cx, cy, f); }

static int GameW() { return g_ddraw ? g_ddraw->modeW : 640; }
static int GameH() { return g_ddraw ? g_ddraw->modeH : 480; }

// where the game image sits inside the window's client area
static void PresentRect(RECT& r) {
    if (g_rend.Ready()) g_rend.GetPresentRect(GameW(), GameH(), r);
    else { r.left = r.top = 0; r.right = GameW(); r.bottom = GameH(); }
    if (r.right <= r.left) r.right = r.left + 1;
    if (r.bottom <= r.top) r.bottom = r.top + 1;
}

static void ClientToGame(double cx, double cy, double& gx, double& gy) {
    if (g_rend.Ready()) g_rend.RealToVirtual(cx, cy);    // chosen render resolution
    RECT a; double s;
    if (g_rend.Ready() && g_rend.FillLayout(a, s)) {       // full-screen 3D: the game's 3D area
        gx = (cx - a.left) / s; gy = (cy - a.top) / s;
        return;
    }
    RECT r; PresentRect(r);
    gx = (cx - r.left) * GameW() / (double)(r.right - r.left);
    gy = (cy - r.top) * GameH() / (double)(r.bottom - r.top);
}
static void GameToClient(double gx, double gy, double& cx, double& cy) {
    RECT a; double s;
    if (g_rend.Ready() && g_rend.FillLayout(a, s)) { cx = a.left + gx * s; cy = a.top + gy * s; }
    else {
        RECT r; PresentRect(r);
        cx = r.left + gx * (r.right - r.left) / (double)GameW();
        cy = r.top + gy * (r.bottom - r.top) / (double)GameH();
    }
    if (g_rend.Ready()) g_rend.VirtualToReal(cx, cy);
}

// virtual cursor in game pixels
static double s_vx = 320, s_vy = 240;
static POINT s_lastReal = { 0, 0 };
static bool s_haveReal = false;
static DWORD s_lastSetTick = 0;

static bool MouseLookActive() {
    // the game re-centres the cursor every frame while mouse-look is in use
    return s_lastSetTick && (plat::TickCount() - s_lastSetTick) < 250;
}

// RAW MOUSE INPUT: the mouse's own movement (WM_INPUT, counts as the mouse reports them, with no
// pointer acceleration and no screen edge), gathered here and used for mouse-look; without it
// (or before the first raw message) mouse-look uses the pointer's movement
static LONG s_rawX = 0, s_rawY = 0;
static bool s_rawSeen = false, s_rawRegistered = false;
static void RegisterRawMouse(HWND h) {
    s_rawRegistered = plat::RawMouseRegister(h);
    Log("mouse: raw input %s", s_rawRegistered ? "registered" : "not available");
}
// test input ([Debug] PadInput "mouse DX DY"): raw movement, through the system's path where it has one
void InputTestMouse(int dx, int dy) {
    if (plat::RawMouseTestFeed(dx, dy)) return;
    s_rawX += dx; s_rawY += dy; s_rawSeen = true;
}
static void OnRawInput(LPARAM lp) {
    int32_t dx, dy;
    if (!plat::RawMouseRead(lp, dx, dy)) return;
    s_rawX += dx; s_rawY += dy;
    if (!s_rawSeen) { s_rawSeen = true; Log("mouse: raw mouse movement received"); }
}

// MOUSE SMOOTHING: mouse-look movement is let out over a short time (low: 12 ms, high: 30 ms)
// rather than all in the frame it arrived; none of it is lost
static double s_pendX = 0, s_pendY = 0;
static uint64_t s_smoothUs = 0;
static void LookBy(double dx, double dy) {
    if (!g_cfg.mouseSmoothing) { s_vx += dx; s_vy += dy; s_pendX = s_pendY = 0; return; }
    s_pendX += dx; s_pendY += dy;
    uint64_t now = plat::Micros();
    double dt = s_smoothUs ? (now - s_smoothUs) / 1e6 : 0.016;
    s_smoothUs = now;
    if (dt > 0.1) dt = 0.1;
    double k = 1.0 - exp(-dt / (g_cfg.mouseSmoothing == 1 ? 0.012 : 0.030));
    double ox = s_pendX * k, oy = s_pendY * k;
    s_pendX -= ox; s_pendY -= oy;
    s_vx += ox; s_vy += oy;
}

bool GoCodeMenuOpen();
bool PadMapFullscreen();                         // gamepad.cpp: the full-screen map is up
int PadGoCodeKey();
void GoCodeMenuMouseMove(double fx, double fy);
bool GoCodeMenuInput(int vk, bool down, bool repeat);
bool MenuWheel(int code);                        // menu.cpp: REMAP CONTROLS waiting for a key takes the wheel
static void HoldPointer(bool looking);
// The game is not the active window (ALT+TAB in a mission, not paused): the mouse is the desktop's.
// The game keeps running and keeps putting the pointer back in the middle for mouse-look; the real
// pointer is left alone then, and the mouse's movement doesn't turn the view.
static bool GameInactive() { return g_hwnd && plat::WindowForeground() != g_hwnd; }
static void UpdateVirtual(POINT realScreen) {
    static bool wasLooking = false;
    if (GameInactive() && (GoCodeMenuOpen() || (MouseLookActive() && g_cfg.mouseLookRaw))) {
        s_rawX = s_rawY = 0; s_lastReal = realScreen; s_haveReal = true;   // (no movement while away)
    }
    if (GoCodeMenuOpen()) {
        // the GOCODE MENU's pointer (the game's view stays where it is)
        double dx, dy;
        if (g_cfg.rawMouse && s_rawSeen) { dx = s_rawX; dy = s_rawY; }
        else { dx = realScreen.x - s_lastReal.x; dy = realScreen.y - s_lastReal.y; }
        s_rawX = s_rawY = 0; s_pendX = s_pendY = 0;
        RECT cr = {}; Real_GetClientRect(g_hwnd, &cr);
        if ((dx || dy) && s_haveReal) GoCodeMenuMouseMove(dx / std::max(1L, cr.right), dy / std::max(1L, cr.bottom));
        s_lastReal = realScreen; s_haveReal = true;
        HoldPointer(true);
        return;
    }
    bool looking = MouseLookActive() && g_cfg.mouseLookRaw && s_haveReal;
    HoldPointer(looking);
    // mouse-look starting (a mission, or back from its menu): movement made before it (moving to
    // a button and clicking it) is not looking
    if (looking && !wasLooking) { s_rawX = s_rawY = 0; s_pendX = s_pendY = 0; s_smoothUs = 0; }
    wasLooking = looking;
    if (looking) {
        // unscaled deltas: mouse-look feels exactly like the original at 640x480
        double dx, dy;
        if (g_cfg.rawMouse && s_rawSeen) { dx = s_rawX; dy = s_rawY; }
        else { dx = realScreen.x - s_lastReal.x; dy = realScreen.y - s_lastReal.y; }
        s_rawX = s_rawY = 0;
        if (PadMapFullscreen()) dy = 0;           // the full-screen map: the mouse only turns it (forward / back did nothing useful)
        LookBy(dx * (double)g_cfg.mouseLookScale, dy * (double)g_cfg.mouseLookScale);
    } else {
        s_rawX = s_rawY = 0; s_pendX = s_pendY = 0; s_smoothUs = 0;
        POINT c = realScreen;
        Real_ScreenToClient(g_hwnd, &c);
        ClientToGame(c.x, c.y, s_vx, s_vy);
    }
    s_lastReal = realScreen; s_haveReal = true;
}
// (on SDL: the pointer held while looking, so that the mouse's own movement arrives)
static bool s_held = false;      // the system really holds the pointer (SDL's relative mode)
static void HoldPointer(bool looking) {
    static bool held = false;
    bool want = looking && g_cfg.rawMouse && s_rawRegistered;
    if (want == held) return;
    held = want;
    bool ok = plat::PointerLock(g_hwnd, want);
    s_held = want && ok;
    static int n = 0;
    if (ok && n < 40) { n++; Log("mouse: pointer %s", want ? "held (mouse-look)" : "released"); }
}

// the pointer let go (gamepad.cpp: a dialog over the mission the game gives no pointer)
void InputReleasePointer() { if (s_held) HoldPointer(false); }

// the GOCODE MENU's pointer while the game waits (gamepad.cpp): the mouse's movement since the
// last look, and the real pointer kept in the middle of the window
void InputGoCodePoll() {
    if (!g_hwnd) return;
    POINT real;
    if (!Real_GetCursorPos(&real)) return;
    UpdateVirtual(real);
    RECT cr = {}; Real_GetClientRect(g_hwnd, &cr);
    POINT c = { cr.right / 2, cr.bottom / 2 };
    Real_ClientToScreen(g_hwnd, &c);
    if ((real.x != c.x || real.y != c.y) && plat::WindowForeground() == g_hwnd) { Real_SetCursorPos(c.x, c.y); s_lastReal = c; }
}
static void GivePointer(double x, double y, int& gx, int& gy);
bool PadSoloDialog();
static int s_centreX = -1, s_centreY = -1;     // where the game last put the pointer back to (mouse-look)
static BOOL WINAPI Hook_GetCursorPos(LPPOINT p) {
    if (!p) return FALSE;
    POINT real;
    if (!Real_GetCursorPos(&real)) return FALSE;
    if (!g_hwnd) { *p = real; return TRUE; }
    if (PadSoloDialog() && s_centreX >= 0) { p->x = s_centreX; p->y = s_centreY; return TRUE; }   // (the view stays still behind it: gamepad.cpp)
    static bool away = false;
    if (GameInactive() && MouseLookActive() && !GoCodeMenuOpen() && s_centreX >= 0) {
        // (away from the game in a mission: the view stays still; see GameInactive)
        UpdateVirtual(real);
        away = true;
        p->x = s_centreX; p->y = s_centreY; return TRUE;
    }
    if (away) {
        // (back: wherever the pointer is now is not a movement; the game puts it back in the middle)
        away = false;
        if (MouseLookActive() && !GoCodeMenuOpen() && s_centreX >= 0) {
            s_rawX = s_rawY = 0; s_lastReal = real; s_haveReal = true;
            s_vx = s_centreX; s_vy = s_centreY;
            p->x = s_centreX; p->y = s_centreY; return TRUE;
        }
    }
    UpdateVirtual(real);
    p->x = (LONG)floor(s_vx + 0.5);
    p->y = (LONG)floor(s_vy + 0.5);
    if (!(MouseLookActive() && g_cfg.mouseLookRaw) && !GoCodeMenuOpen()) { int gx, gy; GivePointer(s_vx, s_vy, gx, gy); p->x = gx; p->y = gy; }
    if (g_cfg.logLevel >= 2) { static int n = 0; static POINT last = {}; if ((p->x != last.x || p->y != last.y) && n++ < 300) Log("mouse: game GetCursorPos %ld,%ld (real %ld,%ld)", p->x, p->y, real.x, real.y); last = *p; }
    return TRUE;
}

bool MenuRemapOwnCapture();
static BOOL WINAPI Hook_SetCursorPos(int x, int y) {
    if (!g_hwnd) return Real_SetCursorPos(x, y);
    if (MenuRemapOwnCapture()) return TRUE;      // (a row of Sherman's waits for a key: the pointer stays where it is)
    if (PadSoloDialog()) return TRUE;            // (a dialog over the mission the game keeps looking behind: the pointer is the player's, gamepad.cpp)
    s_lastSetTick = plat::TickCount();
    if (g_cfg.logLevel >= 2) { static int n = 0; if (n++ < 200) Log("mouse: game SetCursorPos %d,%d (from %p)", x, y, __builtin_return_address(0)); }
    if (x != s_centreX || y != s_centreY) { s_centreX = x; s_centreY = y; LogOnce("lookcentre", "mouse-look: the game centres the pointer at %d,%d", x, y); }
    // keep any sub-pixel remainder so slow mouse movement isn't lost
    double fx = s_vx - floor(s_vx + 0.5), fy = s_vy - floor(s_vy + 0.5);
    s_vx = x + fx; s_vy = y + fy;
    if (GameInactive()) {
        // (away from the game: the pointer stays where the player has it; see GameInactive)
        POINT real; if (Real_GetCursorPos(&real)) { s_lastReal = real; s_haveReal = true; }
        return TRUE;
    }
    double cx, cy; GameToClient(x, y, cx, cy);
    POINT c = { (LONG)cx, (LONG)cy };
    Real_ClientToScreen(g_hwnd, &c);
    BOOL ok = Real_SetCursorPos(c.x, c.y);
    s_lastReal = c; s_haveReal = true;
    return ok;
}

// The game's "screen" is its own 640x480 space with the window at the origin.
static BOOL WINAPI Hook_ClientToScreen(HWND h, LPPOINT p) {
    if (h && h == g_hwnd) return p != nullptr;
    return Real_ClientToScreen(h, p);
}
static BOOL WINAPI Hook_ScreenToClient(HWND h, LPPOINT p) {
    if (h && h == g_hwnd) return p != nullptr;
    return Real_ScreenToClient(h, p);
}
static BOOL WINAPI Hook_GetClientRect(HWND h, LPRECT r) {
    if (h && h == g_hwnd && r) { r->left = r->top = 0; r->right = GameW(); r->bottom = GameH(); return TRUE; }
    return Real_GetClientRect(h, r);
}
static BOOL WINAPI Hook_GetWindowRect(HWND h, LPRECT r) {
    if (h && h == g_hwnd && r) { r->left = r->top = 0; r->right = GameW(); r->bottom = GameH(); return TRUE; }
    return Real_GetWindowRect(h, r);
}
static BOOL WINAPI Hook_SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags) {
    if (h && h == g_hwnd) flags |= SWP_NOMOVE | SWP_NOSIZE;      // we decide the window's size
    return Real_SetWindowPos(h, after, x, y, cx, cy, flags);
}

// The game only draws its pointer while it is inside its own 640x480, but the screen around
// that picture is wider (the menus' black sides; over the widescreen 3D view the game's dialogs
// are drawn smaller, in the middle). The game is given the nearest place inside its picture -
// as Windows kept the pointer inside the 640x480 screen the game was made for - and Sherman
// draws the pointer where the real pointer is (ddraw.cpp), so it moves over the whole screen.
static double s_givenX = -1, s_givenY = -1, s_trueX = 0, s_trueY = 0;
static void GivePointer(double x, double y, int& gx, int& gy) {
    s_trueX = x; s_trueY = y;
    x = std::max(0.0, std::min(x, GameW() - 1.0));
    y = std::max(0.0, std::min(y, GameH() - 1.0));
    gx = (int)floor(x + 0.5); gy = (int)floor(y + 0.5);
    s_givenX = gx; s_givenY = gy;
}
// the game's pointer was drawn at (x, y) (game pixels): where to show it instead
bool InputPointerShift(LONG x, LONG y, double& dx, double& dy) {
    if (s_givenX < 0 || fabs(x - s_givenX) > 4 || fabs(y - s_givenY) > 4) return false;
    dx = s_trueX - s_givenX; dy = s_trueY - s_givenY;
    return true;
}

// Mouse messages only report positions: they must never move the virtual cursor, because
// Windows delivers them late (a message generated before the game re-centred the pointer would
// otherwise count as movement again and cancel the real movement out).
static LPARAM TranslateMouseLParam(LPARAM lp) {
    int gx, gy;
    if (MouseLookActive() && g_cfg.mouseLookRaw) {
        gx = (int)floor(s_vx + 0.5); gy = (int)floor(s_vy + 0.5);
    } else {
        double x, y;
        ClientToGame((short)LOWORD(lp), (short)HIWORD(lp), x, y);
        GivePointer(x, y, gx, gy);
    }
    return MAKELPARAM((WORD)(short)gx, (WORD)(short)gy);
}

bool MenuHandleMessage(UINT msg, WPARAM wp, double gx, double gy);
void GetVirtualCursor(double& x, double& y) { x = s_vx; y = s_vy; }

// ---------------------------------------------------------------- the controller's pointer, clicks and keys
// (gamepad.cpp). They go through the window's own messages, so the game and Sherman's settings
// see them as they see the mouse and keyboard. Messages Sherman posts are counted, so that the
// keyboard and mouse (and not the controller) count as used only for real ones.
void PadNoteKeyboardMouse();
static std::atomic<long> s_postedKeys(0), s_postedButtons(0);   // (from the controller's thread too)
static POINT s_postedMove = { -100000, -100000 };

static void ClientOfPointer(POINT& c) {
    Real_GetCursorPos(&c);
    Real_ScreenToClient(g_hwnd, &c);
}
// the pointer in game pixels
void InputPointer(double& gx, double& gy) {
    if (!g_hwnd) { gx = s_vx; gy = s_vy; return; }
    POINT c = {}; ClientOfPointer(c);
    ClientToGame(c.x, c.y, gx, gy);
}
// put the pointer at a place in game pixels (kept in the window)
void InputSetPointer(double gx, double gy) {
    if (!g_hwnd) return;
    double x0 = 0, y0 = 0, x1 = GameW() - 1.0, y1 = GameH() - 1.0;
    RECT cr = {};
    if (Real_GetClientRect(g_hwnd, &cr) && cr.right > 1 && cr.bottom > 1) {
        // as far as the mouse goes: to the window's edges (beyond the game's 4:3 picture on a wide
        // screen; the game is given the nearest point on its picture, as for the mouse)
        double ax, ay, bx, by;
        ClientToGame(0, 0, ax, ay);
        ClientToGame(cr.right - 1, cr.bottom - 1, bx, by);
        x0 = std::min(x0, ax); y0 = std::min(y0, ay); x1 = std::max(x1, bx); y1 = std::max(y1, by);
    }
    gx = std::max(x0, std::min(gx, x1));
    gy = std::max(y0, std::min(gy, y1));
    double cx, cy; GameToClient(gx, gy, cx, cy);
    POINT c = { (LONG)floor(cx + 0.5), (LONG)floor(cy + 0.5) };
    POINT sc = c;
    Real_ClientToScreen(g_hwnd, &sc);
    Real_SetCursorPos(sc.x, sc.y);
    s_vx = gx; s_vy = gy;
    s_lastReal = sc; s_haveReal = true;
    s_postedMove = c;
    plat::WindowPost(g_hwnd, WM_MOUSEMOVE, s_postedButtons > 0 ? MK_LBUTTON : 0, MAKELPARAM((WORD)(short)c.x, (WORD)(short)c.y));
}
// move the pointer; while the game looks around with the mouse (it puts the pointer back in the
// middle every frame) the movement is handed to it as mouse movement
void InputMovePointer(double gdx, double gdy, bool look) {
    if (!g_hwnd) return;
    // (a frame can take a while: the game put the pointer back within the last second)
    bool looking = s_lastSetTick && (plat::TickCount() - s_lastSetTick) < 1000;
    if (look && looking && g_cfg.mouseLookRaw) { s_vx += gdx; s_vy += gdy; return; }
    double gx, gy; InputPointer(gx, gy);
    InputSetPointer(gx + gdx, gy + gdy);
}
// The mission's view takes the input again (back from its menu, or a mission starting): the
// pointer goes to where the game keeps it during mouse-look, so that where it was left in the
// menu (on "Return to Game", say) does not count as a sudden look to that side.
void InputMissionResumed() {
    if (!g_hwnd || s_centreX < 0) return;
    InputSetPointer(s_centreX, s_centreY);
}
// Steam's on-screen keyboard beside a text box (a place in game pixels)
bool InputScreenKeyboard(bool show, double gx, double gy, double gw, double gh) {
    if (!g_hwnd) return false;
    double ax = 0, ay = 0, bx = 0, by = 0;
    if (show) { GameToClient(gx, gy, ax, ay); GameToClient(gx + gw, gy + gh, bx, by); }
    return plat::ScreenKeyboard(g_hwnd, show, (int)ax, (int)ay, (int)(bx - ax), (int)(by - ay));
}
void InputClick(bool down) {
    if (!g_hwnd) return;
    POINT c = {}; ClientOfPointer(c);
    s_postedButtons++;
    plat::WindowPost(g_hwnd, down ? WM_LBUTTONDOWN : WM_LBUTTONUP, down ? MK_LBUTTON : 0, MAKELPARAM((WORD)(short)c.x, (WORD)(short)c.y));
}
static const LPARAM kShermanKey = 1 << 25;       // (a reserved bit of a key message: one Sherman posted itself)
void InputKey(UINT vk, bool down) {
    if (!g_hwnd) return;
    UINT scan = plat::KeyScanCode(vk);
    LPARAM lp = 1 | (scan << 16) | (down ? 0 : 0xC0000000) | kShermanKey;
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_PRIOR || vk == VK_NEXT ||
        vk == VK_HOME || vk == VK_END || vk == VK_INSERT || vk == VK_DELETE) lp |= 1 << 24;   // (the keys beside the number pad)
    s_postedKeys++;
    plat::WindowPost(g_hwnd, down ? WM_KEYDOWN : WM_KEYUP, vk, lp);
}
uint64_t g_lastClickMicros = 0;          // (timing in the log: how long after a click a screen showed)
static void NoteInputMessage(UINT msg, LPARAM lp) {
    if (msg == WM_LBUTTONUP) g_lastClickMicros = plat::Micros();
    switch (msg) {
    case WM_KEYDOWN: case WM_KEYUP:
        if (s_postedKeys > 0) s_postedKeys--; else PadNoteKeyboardMouse();
        break;
    case WM_SYSKEYDOWN: case WM_MOUSEWHEEL: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        PadNoteKeyboardMouse();
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        if (s_postedButtons > 0) s_postedButtons--; else PadNoteKeyboardMouse();
        break;
    case WM_MOUSEMOVE:
        if ((short)LOWORD(lp) == s_postedMove.x && (short)HIWORD(lp) == s_postedMove.y) break;
        // a real movement (not the game putting the pointer back in the middle)
        if (!MouseLookActive()) PadNoteKeyboardMouse();
        break;
    }
}

// Keys and buttons let go of while the GOCODE MENU is open (one held when it opened: walking
// forward) are given to the game when it closes; without them the game kept walking.
struct HeldRelease { HWND h; UINT msg; WPARAM wp; LPARAM lp; };
static std::vector<HeldRelease> s_goReleases;
static bool s_goOpenSeen = false;
void InputReleasesAfterGoCode() {
    s_goOpenSeen = false;
    for (auto& r : s_goReleases) plat::WindowPost(r.h, r.msg, r.wp, r.lp);
    if (!s_goReleases.empty()) Log("controllers: %d key/button release(s) from while the GOCODE MENU was open given to the game", (int)s_goReleases.size());
    s_goReleases.clear();
}
// A key held for a while (pressed now, let go of later: InputPollHeldKeys, every frame)
struct HeldKey { UINT vk; DWORD until; };
static std::vector<HeldKey> s_heldKeys;
void InputKeyHoldFor(UINT vk, DWORD ms) {
    for (auto& h : s_heldKeys) if (h.vk == vk) { h.until += ms; return; }   // (another notch: longer)
    InputKey(vk, true);
    s_heldKeys.push_back({ vk, plat::TickCount() + ms });
}
void InputPollHeldKeys() {
    DWORD now = plat::TickCount();
    for (size_t i = 0; i < s_heldKeys.size();)
        if ((int)(now - s_heldKeys[i].until) >= 0) { InputKey(s_heldKeys[i].vk, false); s_heldKeys.erase(s_heldKeys.begin() + i); }
        else i++;
}
// PLANNING with the MODERN keyboard (any preset but CLASSIC): W/A/S/D move the map, Q and E rotate
// it, the wheel zooms, the right button deletes the waypoint, F and G a level up and down, Tab the
// 3D view. The planning screen's own keys (the arrows, PgUp/PgDn, Home/End, Delete, [ ], S) are
// pressed for them; those keys themselves still work. The letters are keys by their place on the
// keyboard (a QWERTY keyboard's W A S D Q E F G: Z Q S D A E F G on an AZERTY one), so that they
// sit the same way on every layout; menu.cpp names them as the layout in use does.
extern const uint8_t kPlanScan[8] = { 0x11, 0x1F, 0x1E, 0x20, 0x12, 0x10, 0x21, 0x22 };   // (W S A D E Q F G)
static const UINT kPlanTo[8] = { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_NEXT, VK_PRIOR, VK_OEM_4, VK_OEM_6 };
bool GameInPlanning();
int KeyPresetNow();
static bool PlanningModern() {
    if (!GameInPlanning()) return false;
    static DWORD at = 0; static bool cached = false;
    if (plat::TickCount() - at > 500) { at = plat::TickCount(); cached = KeyPresetNow() != 0; }
    return cached;
}
static bool PlanningKeys(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_KEYDOWN && msg != WM_KEYUP && msg != WM_RBUTTONDOWN && msg != WM_RBUTTONUP && msg != WM_MOUSEWHEEL) return false;
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && (lp & kShermanKey)) return false;
    if (!PlanningModern()) return false;
    bool down = msg == WM_KEYDOWN || msg == WM_RBUTTONDOWN;
    if (msg == WM_MOUSEWHEEL) {                  // (the planning map zooms while its key is held: held a moment per notch)
        UINT vk = (short)HIWORD(wp) > 0 ? VK_HOME : VK_END;
        InputKeyHoldFor(vk, 250);
        return true;
    }
    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) { InputKey(VK_DELETE, down); return true; }
    UINT to = 0;
    if (wp == VK_TAB) to = 'S';
    else if (!(lp & (1 << 24))) {                 // (by place: the scan code, not an extended key)
        UINT scan = (UINT)(lp >> 16) & 0xff;
        for (int i = 0; i < 8; i++) if (scan == kPlanScan[i]) to = kPlanTo[i];
    }
    if (!to) return false;
    InputKey(to, down);
    return true;
}
void PadNoteClick();
bool GfxMenuKey(int vk, bool down, bool repeat, bool mouse); bool GfxMenuOpen();   // menu.cpp: the in-game advanced menu (F9)
static bool s_gfxAteKey = false;               // a key the in-game advanced menu took: its WM_CHAR is the menu's too
static bool s_gfxDown[256] = {};               // keys the in-game advanced menu took going down: their release is its too
#ifdef _WIN32
// Keys and mouse buttons the game has been given down and not yet up. A key let go of while
// another window is active (ALT+TAB with a key held, ALT+TAB itself: the Alt key) never reaches the
// game, which then kept the action held (crouch stuck); when the game stops being the active window,
// each is let go of, by the same route as the player letting go.
namespace sdlw { extern bool g_on; }   // (platform_sdl_window.cpp: Sherman's SDL window is in use)
static LPARAM s_keyDownLp[256];                  // (0: not down)
static uint8_t s_buttonsDown = 0;                // (1 left, 2 right, 4 middle, 8 button 4, 16 button 5)
static void NoteHeldInput(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: s_keyDownLp[wp & 0xff] = lp | 1; break;
    case WM_KEYUP: case WM_SYSKEYUP: s_keyDownLp[wp & 0xff] = 0; break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: s_buttonsDown |= 1; break;
    case WM_LBUTTONUP: s_buttonsDown &= ~1; break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: s_buttonsDown |= 2; break;
    case WM_RBUTTONUP: s_buttonsDown &= ~2; break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: s_buttonsDown |= 4; break;
    case WM_MBUTTONUP: s_buttonsDown &= ~4; break;
    case WM_XBUTTONDOWN: case 0x020D /* WM_XBUTTONDBLCLK */: s_buttonsDown |= HIWORD(wp) == XBUTTON2 ? 16 : 8; break;
    case WM_XBUTTONUP: s_buttonsDown &= ~(HIWORD(wp) == XBUTTON2 ? 16 : 8); break;
    }
}
static void ReleaseHeldInput(HWND h) {
    int n = 0;
    for (int vk = 0; vk < 256; vk++) {
        LPARAM d = s_keyDownLp[vk];
        if (!d) continue;
        s_keyDownLp[vk] = 0;
        LPARAM up = (d & 0x01FF0000) | 1 | (LPARAM)0xC0000000;   // (the key's scan code and extended bit)
        plat::WindowPost(h, (vk == VK_MENU || vk == VK_F10) ? WM_SYSKEYUP : WM_KEYUP, (WPARAM)vk, up);
        n++;
    }
    if (s_buttonsDown) {
        POINT c = {}; ClientOfPointer(c);
        LPARAM at = MAKELPARAM((WORD)(short)c.x, (WORD)(short)c.y);
        if (s_buttonsDown & 1) plat::WindowPost(h, WM_LBUTTONUP, 0, at);
        if (s_buttonsDown & 2) plat::WindowPost(h, WM_RBUTTONUP, 0, at);
        if (s_buttonsDown & 4) plat::WindowPost(h, WM_MBUTTONUP, 0, at);
        if (s_buttonsDown & 8) plat::WindowPost(h, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), at);
        if (s_buttonsDown & 16) plat::WindowPost(h, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), at);
        for (uint8_t b = s_buttonsDown; b; b &= b - 1) n++;
        s_buttonsDown = 0;
    }
    if (n) Log("input: the game stopped being the active window: %d held key(s)/button(s) let go of", n);
}
#endif

static LRESULT CALLBACK GameWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    NoteInputMessage(msg, lp);
#ifdef _WIN32
    NoteHeldInput(msg, wp, lp);
    // (Windows' own window: SDL's lets go of its held keys itself when it loses focus)
    if (!sdlw::g_on && ((msg == WM_ACTIVATEAPP && !wp) || (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || msg == WM_KILLFOCUS))
        ReleaseHeldInput(h);
#endif
#ifdef _WIN32
    // Windows' pointer over the picture: the game never shows it (Sherman and the game draw their
    // own). The game takes its window's pointer away once, at the start, and leaves the window
    // without one; Windows then keeps whatever pointer was shown last as the mouse comes back over
    // it, so after ALT+TAB (or from the window's frame) the desktop's arrow would stay on screen.
    // Over the picture it is hidden whenever the window is the active one; over an inactive
    // window, the arrow, to click it back.
    if (msg == WM_SETCURSOR && (HWND)wp == h && LOWORD(lp) == HTCLIENT) {
        plat::SetPointerShape(plat::WindowForeground() == h ? nullptr : plat::CursorLoad(nullptr, IDC_ARROW));
        return TRUE;
    }
    if ((msg == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) || (msg == WM_ACTIVATEAPP && wp)) {
        // (back to the game: hidden at once, without waiting for the mouse to move)
        POINT p = {}; RECT cr = {};
        if (Real_GetCursorPos(&p) && Real_ScreenToClient(h, &p) && Real_GetClientRect(h, &cr) &&
            p.x >= cr.left && p.x < cr.right && p.y >= cr.top && p.y < cr.bottom)
            plat::SetPointerShape(nullptr);
    }
#endif
    // the in-game advanced menu (F9, or its key set on REMAP CONTROLS): its key, and every key pressed
    // while it is open (a key let go goes to the game as ever, so that nothing held when it
    // opened stays held)
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        bool open = GfxMenuOpen();
        int PadShKey(int i);
        int vk = (int)wp & 0xff;
        bool took = GfxMenuKey(vk, down, down && (lp & 0x40000000), false);
        if (down && took) {
            s_gfxAteKey = true;                    // (and the character it makes, which comes after: Esc closing the menu is not the game's Esc)
            s_gfxDown[vk] = true;                  // (and its release: the game opens its pause menu as Esc is let go)
            return 0;
        }
        if (!down && (s_gfxDown[vk] || (took && (vk == PadShKey(SH_GFXMENU) || !open)))) { s_gfxDown[vk] = false; return 0; }
        if (down) { s_gfxAteKey = false; s_gfxDown[vk] = false; }
    }
    if ((msg == WM_CHAR || msg == WM_SYSCHAR) && s_gfxAteKey) { s_gfxAteKey = false; return 0; }
    {   // (its key a mouse button)
        int vk = 0; bool down = false;
        switch (msg) {
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: vk = VK_MBUTTON; down = msg == WM_MBUTTONDOWN; break;
        case WM_XBUTTONDOWN: case WM_XBUTTONUP: vk = HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2; down = msg == WM_XBUTTONDOWN; break;
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: vk = VK_RBUTTON; down = msg == WM_RBUTTONDOWN; break;
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: vk = VK_LBUTTON; down = msg == WM_LBUTTONDOWN; break;
        }
        if (vk && GfxMenuKey(vk, down, false, true)) return 0;
    }
    if ((msg == WM_CHAR || msg == WM_SYSCHAR) && GfxMenuOpen()) return 0;
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) {
        // a click on the one button of a dialog the game gives no mouse (gamepad.cpp): Enter
        bool PadSoloDialogButton(double gx, double gy);
        static bool soloDown = false;
        double gx, gy; InputPointer(gx, gy);
        if (msg == WM_LBUTTONDOWN && PadSoloDialogButton(gx, gy)) { soloDown = true; InputKey(VK_RETURN, true); return 0; }
        if (msg == WM_LBUTTONUP && soloDown) { soloDown = false; InputKey(VK_RETURN, false); return 0; }
    }
    if (msg == WM_LBUTTONDOWN) PadNoteClick();     // (a text box pressed: the Steam Deck's keyboard again)
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { void PadNoteEnter(); PadNoteEnter(); }
    // The pointer held for mouse-look is let go as soon as the game stops looking, even when it
    // no longer asks where the pointer is: its own dialogs (the pause menu, the mission's start
    // prompt) and menus follow the mouse's messages instead, and a pointer still held would
    // stay where it was.
    if (s_held && (msg == WM_MOUSEMOVE || msg == WM_INPUT || msg == WM_TIMER || (msg >= WM_LBUTTONDOWN && msg <= WM_MBUTTONDBLCLK)) &&
        !GoCodeMenuOpen() && (!(MouseLookActive() && g_cfg.mouseLookRaw) || PadSoloDialog()))
        HoldPointer(false);
    if (PlanningKeys(msg, wp, lp)) return 0;
    if (GoCodeMenuOpen()) {
        // (only for what was held before it opened: a key or click pressed in the menu is the menu's)
        static std::vector<int> pressedInMenu;
        if (!s_goOpenSeen) { pressedInMenu.clear(); s_goOpenSeen = true; }
        int id = -1; bool up = false;
        switch (msg) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: id = (int)wp & 0xff; break;
        case WM_KEYUP: case WM_SYSKEYUP: id = (int)wp & 0xff; up = true; break;
        case WM_LBUTTONDOWN: id = 0x101; break;  case WM_LBUTTONUP: id = 0x101; up = true; break;
        case WM_RBUTTONDOWN: id = 0x102; break;  case WM_RBUTTONUP: id = 0x102; up = true; break;
        case WM_MBUTTONDOWN: id = 0x104; break;  case WM_MBUTTONUP: id = 0x104; up = true; break;
        case WM_XBUTTONDOWN: id = 0x105 + (HIWORD(wp) == XBUTTON2); break;
        case WM_XBUTTONUP: id = 0x105 + (HIWORD(wp) == XBUTTON2); up = true; break;
        }
        bool repeat = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && (lp & 0x40000000);   // (a key held from before repeats)
        if (id >= 0 && !up && !repeat) pressedInMenu.push_back(id);
        if (id >= 0 && up && std::find(pressedInMenu.begin(), pressedInMenu.end(), id) == pressedInMenu.end() &&
            !(id < 0x100 && id == PadGoCodeKey()))
            s_goReleases.push_back({ h, msg, wp, lp });
    }
    if (msg == WM_KEYDOWN && wp == VK_F11 && !(lp & 0x40000000)) { void SoundLogMark(); SoundLogMark(); }   // ([Debug] SoundLog=1)
    if (msg == WM_INPUT) OnRawInput(lp);
    // the GOCODE MENU: its key (or mouse button) in a mission, and everything while it is open
    switch (msg) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (GoCodeMenuInput((int)wp, msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN, msg == WM_KEYDOWN && (lp & 0x40000000))) return 0;
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        if (GoCodeMenuInput(VK_LBUTTON, msg == WM_LBUTTONDOWN, false)) return 0;
        break;
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        if (GoCodeMenuInput(VK_RBUTTON, msg == WM_RBUTTONDOWN, false)) return 0;
        break;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        if (GoCodeMenuInput(VK_MBUTTON, msg == WM_MBUTTONDOWN, false)) return 0;
        break;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
        if (GoCodeMenuInput(HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, msg == WM_XBUTTONDOWN, false)) return 0;
        break;
    case WM_MOUSEWHEEL: {                          // (the wheel can be NEXT / PREVIOUS WEAPON, or set as a key on REMAP CONTROLS)
        int code = (short)HIWORD(wp) > 0 ? kWheelUp : kWheelDown;
        if (MenuWheel(code)) return 0;
        if (GoCodeMenuInput(code, true, false)) { GoCodeMenuInput(code, false, false); return 0; }
        if (GoCodeMenuOpen()) return 0;
        break;
    }
    case WM_CHAR: case WM_MOUSEMOVE: case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK:
        if (GoCodeMenuOpen()) return 0;
        break;
    }
    // Sherman's settings on the Options screen get the mouse and keyboard first
    switch (msg) {
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_XBUTTONDOWN: case WM_XBUTTONUP: {
        double gx, gy; ClientToGame((short)LOWORD(lp), (short)HIWORD(lp), gx, gy);
        if (MenuHandleMessage(msg, wp, gx, gy)) return 0;
        break;
    }
    case WM_MOUSEWHEEL: case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (MenuHandleMessage(msg, wp, s_vx, s_vy)) return 0;
        break;
    }
    switch (msg) {
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
        lp = TranslateMouseLParam(lp);
        break;
    case WM_SIZE:
        // the game only ever sees its own display size
        if (wp != SIZE_MINIMIZED) lp = MAKELPARAM(GameW(), GameH());
        break;
    case WM_MOVE:
        lp = 0;
        break;
    }
    return plat::WindowProcCall((void*)s_origProc, h, msg, wp, lp);
}

// ---------------------------------------------------------------- window title and resources
HMODULE GameResourceModule();
DWORD GameImageBase();
static bool IsGameInstance(HINSTANCE h) { return h == nullptr ? false : (DWORD)(uintptr_t)h == GameImageBase(); }

static HWND WINAPI Hook_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h,
                                         HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    if (title && !parent) title = "Sherman";
    return (HWND)plat::WindowCreatePlain(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
}
static HICON WINAPI Hook_LoadIconA(HINSTANCE h, LPCSTR name) {
    // the game's own window icon is replaced by Sherman's
    if (IsGameInstance(h)) return (HICON)plat::IconLoad(plat::ProgramModule(), MAKEINTRESOURCEA(1));
    return (HICON)plat::IconLoad(h, name);
}
static HCURSOR WINAPI Hook_LoadCursorA(HINSTANCE h, LPCSTR name) {
    if (IsGameInstance(h) && GameResourceModule()) return (HCURSOR)plat::CursorLoad(GameResourceModule(), name);
    return (HCURSOR)plat::CursorLoad(h, name);
}
static HANDLE WINAPI Hook_LoadImageA(HINSTANCE h, LPCSTR name, UINT type, int cx, int cy, UINT flags) {
    if (IsGameInstance(h) && GameResourceModule() && !(flags & LR_LOADFROMFILE)) return (HANDLE)plat::ImageLoad(GameResourceModule(), name, type, cx, cy, flags);
    return (HANDLE)plat::ImageLoad(h, name, type, cx, cy, flags);
}

// the game checks its message queue every frame and while loading: a good moment to
// show a picture it drew straight to the screen that has not been shown yet
static BOOL WINAPI Hook_PeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT r) {
    void FlushPendingPresent();
    FlushPendingPresent();
    void PadFrame();
    PadFrame();
    return plat::MessagePeek(m, h, a, b, r);
}

void AddOverride(const char* dll, const char* func, void* fn);
void RegisterInputOverrides() {
    AddOverride("USER32.dll", "GetCursorPos", (void*)Hook_GetCursorPos);
    AddOverride("USER32.dll", "PeekMessageA", (void*)Hook_PeekMessageA);
    AddOverride("USER32.dll", "SetCursorPos", (void*)Hook_SetCursorPos);
    AddOverride("USER32.dll", "ClientToScreen", (void*)Hook_ClientToScreen);
    AddOverride("USER32.dll", "ScreenToClient", (void*)Hook_ScreenToClient);
    AddOverride("USER32.dll", "GetClientRect", (void*)Hook_GetClientRect);
    AddOverride("USER32.dll", "GetWindowRect", (void*)Hook_GetWindowRect);
    AddOverride("USER32.dll", "SetWindowPos", (void*)Hook_SetWindowPos);
    AddOverride("USER32.dll", "CreateWindowExA", (void*)Hook_CreateWindowExA);
    AddOverride("USER32.dll", "LoadIconA", (void*)Hook_LoadIconA);
    AddOverride("USER32.dll", "LoadCursorA", (void*)Hook_LoadCursorA);
    AddOverride("USER32.dll", "LoadImageA", (void*)Hook_LoadImageA);
}

void InstallInputHooks(HWND hwnd) {
    if (hwnd && !s_origProc) {
        s_origProc = (WNDPROC)plat::WindowProcReplace(hwnd, (void*)GameWndProc);
        Log("window procedure hooked");
        RegisterRawMouse(hwnd);
    }
}

// a window's outside for its inside (with its frame and title bar)
static void AdjustFrame(RECT& r, DWORD style) {
    int32_t q[4] = { r.left, r.top, r.right, r.bottom };
    if (plat::WindowRectForClient(q, style, 0, false)) { r.left = q[0]; r.top = q[1]; r.right = q[2]; r.bottom = q[3]; }
}

void SetupGameWindow(HWND hwnd, int gameW, int gameH) {
    static HWND iconSet = nullptr;
    if (iconSet != hwnd) {
        iconSet = hwnd;
        void* me = plat::ProgramModule();
        void* big = plat::ImageLoad(me, MAKEINTRESOURCEA(1), IMAGE_ICON, plat::SystemMetric(SM_CXICON), plat::SystemMetric(SM_CYICON), 0);
        void* small = plat::ImageLoad(me, MAKEINTRESOURCEA(1), IMAGE_ICON, plat::SystemMetric(SM_CXSMICON), plat::SystemMetric(SM_CYSMICON), 0);
        if (big) plat::MessageSend(hwnd, WM_SETICON, ICON_BIG, (intptr_t)big);
        if (small) plat::MessageSend(hwnd, WM_SETICON, ICON_SMALL, (intptr_t)small);
    }
    int32_t monR[4] = { 0, 0, 640, 480 }, workR[4] = { 0, 0, 640, 480 };
    plat::WindowMonitor(hwnd, monR, workR);
    RECT m = { monR[0], monR[1], monR[2], monR[3] };
    if (g_cfg.windowed) {
        // WINDOW: a frame and title bar
        DWORD style = (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE);
        RECT wa = { workR[0], workR[1], workR[2], workR[3] };
        RECT r;
        if (g_cfg.resW > 0 && g_cfg.resH > 0) {
            // the chosen resolution is the window's inside, in its own shape; if it does not fit
            // on the screen (with the title bar), the largest window of that shape that does
            RECT frame = { 0, 0, 0, 0 }; AdjustFrame(frame, style);
            int maxW = (wa.right - wa.left) - (frame.right - frame.left), maxH = (wa.bottom - wa.top) - (frame.bottom - frame.top);
            double k = 1.0;
            if (g_cfg.resW > maxW) k = maxW / (double)g_cfg.resW;
            if (g_cfg.resH * k > maxH) k = maxH / (double)g_cfg.resH;
            r = { 0, 0, (LONG)(g_cfg.resW * k), (LONG)(g_cfg.resH * k) };
        } else {
            r = { 0, 0, gameW * g_cfg.windowScale, gameH * g_cfg.windowScale };
            // never larger than the work area
            while ((r.right > wa.right - wa.left || r.bottom > wa.bottom - wa.top) && r.right > gameW) {
                r.right -= gameW / 2; r.bottom -= gameH / 2;
            }
        }
        AdjustFrame(r, style);
        int w = r.right - r.left, h = r.bottom - r.top;
        plat::WindowLongSet(hwnd, GWL_STYLE, style);
        plat::WindowLongSet(hwnd, GWL_EXSTYLE, 0);
        Real_SetWindowPos(hwnd, HWND_NOTOPMOST, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2,
                          w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        plat::WindowLongSet(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        plat::WindowLongSet(hwnd, GWL_EXSTYLE, 0);
        Real_SetWindowPos(hwnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    RECT c = {}; Real_GetClientRect(hwnd, &c);
    Log("game window: game %dx%d, client %ldx%ld (%s)", gameW, gameH, c.right, c.bottom, g_cfg.windowed ? "windowed" : "borderless fullscreen");
}
