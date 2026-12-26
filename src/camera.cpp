// Widescreen field of view for the game's 3D camera ("Hor+": the view gets wider, the vertical
// view stays as the game designed it).
//
// The renderer object (at 0x8bb690) keeps near/far plane, horizontal FOV (radians, +0x181c) and
// aspect ratio (+0x1820). Function 0x4719c0 turns these into the projection matrix *and* the
// frustum planes the game uses to decide what is visible, so widening the values it sees there
// widens both, and nothing pops in at the screen edges.
#include "objects.h"
#include "platform.h"
#include <math.h>
#include <vector>

// (addresses: gameaddrs.h; Rainbow Six's in the comments) projFn 0x4719c0 Renderer::UpdateProjection
// (thiscall, returns bool); setAspectFn 0x473fa0 Renderer::SetAspectRatio(float) (thiscall);
// mainCamAspectRet 0x7ac6cc: the return address of the main/cinema camera's call

typedef char (__attribute__((thiscall)) *ProjFn)(void* self);
static ProjFn s_projOrig = nullptr;
static bool s_mainCamera = false;
static float s_lastK = 1.0f;

// While one of the game's camera functions runs, it sees the widened field of view and aspect;
// afterwards the game's own values are put back (so they never compound).
// The projection is not the only reader: the portal system turns the screen rectangle of each
// doorway into a clipping frustum (0x472b10, "screen point to ray") and the projection matrix is
// also rebuilt separately (0x471870). Both must use the same widened view as the picture,
// otherwise rooms seen through doorways are clipped against the wrong area and vanish.
static int s_widenDepth = 0;
struct WidenScope {
    float* fov; float* aspect; float* farp; float f0, a0, z0; bool active = false, farSet = false;
    explicit WidenScope(void* self, bool log = false) {
        fov = (float*)((uint8_t*)self + 0x181c);
        aspect = (float*)((uint8_t*)self + 0x1820);
        farp = (float*)((uint8_t*)self + 0x1818);
        if (s_widenDepth++ > 0) return;              // already widened by an outer call
        if (s_mainCamera && g_cfg.drawDistance >= 0) {
            // draw distance: the mission's far clipping plane, extended (0 = unlimited; ORIGINAL
            // leaves the mission's own)
            float want = g_cfg.drawDistance > 0 ? g_cfg.drawDistance * 100.0f : 1.0e6f;
            z0 = *farp;
            if (want > z0) { *farp = want; farSet = true; }
            if (farSet && log) { static float lastFar = -1; if (z0 != lastFar) { lastFar = z0;
                Log("camera: draw distance %.0f m -> %s", z0 / 100.0f, g_cfg.drawDistance > 0 ? "set by DrawDistance" : "unlimited"); } }
        }
        float k = s_mainCamera ? g_rend.WideFactor() : 1.0f;      // wider than the game's view
        float ky = s_mainCamera ? g_rend.TallFactor() : 1.0f;     // taller than the game's view
        f0 = *fov; a0 = *aspect;
        // (no wider field of view than the game's own: past it, it would show what the game never draws)
        const float scale = 1.0f;
        if (k <= 1.0f && ky <= 1.0f && fabsf(scale - 1.0f) < 1e-4f) return;
        float t = tanf(f0 * 0.5f) * k * scale;
        if (t > 50.0f) t = 50.0f;                    // keep below 180 degrees
        *fov = 2.0f * atanf(t);
        *aspect = a0 * k / ky;                       // vertical view: wider by ky, otherwise unchanged
        active = true;
        if (log && k != s_lastK) { Log("camera: Hor+ field of view %.1f -> %.1f degrees (x%.3f wider, field of view x%.2f)",
                                       f0 * 57.2958f, *fov * 57.2958f, k, scale); s_lastK = k; }
    }
    // (the extended far plane is kept: the doorway code reads it directly as well)
    ~WidenScope() { s_widenDepth--; if (active) { *fov = f0; *aspect = a0; } }
};

static char __attribute__((thiscall)) Hook_Projection(void* self) {
    WidenScope w(self, true);
    return s_projOrig(self);
}

typedef void (__attribute__((thiscall)) *ProjMatrixFn)(void* self, void* out);
static ProjMatrixFn s_projMatrixOrig = nullptr;
static void __attribute__((thiscall)) Hook_ProjMatrix(void* self, void* out) {
    WidenScope w(self);
    s_projMatrixOrig(self, out);
}
// Viewport clip planes (0x491bd0): every doorway gets its own viewport whose clipping planes
// are worked out from the camera's field of view, read straight from the renderer. With the
// original narrow view these planes cut away the rooms seen through doorways.
typedef void (__attribute__((thiscall)) *ViewportPlanesFn)(void* self, void* a, void* b, void* c, void* d);
static ViewportPlanesFn s_vpPlanesOrig = nullptr;
static void __attribute__((thiscall)) Hook_ViewportPlanes(void* self, void* a, void* b, void* c, void* d) {
    WidenScope w((void*)(uintptr_t)g_game->renderer);
    s_vpPlanesOrig(self, a, b, c, d);
}
// Doorway visibility (0x46a070): works out the screen area of a doorway; rooms behind it are
// drawn only inside that area. RoomCulling=0 treats every doorway as filling the whole view,
// as the game itself does when the camera is right at a doorway, so no room is ever cut away.
typedef char (__attribute__((thiscall)) *PortalRectFn)(void* self, void* vp, void* a, void* b, void* c, void* d, void* m);
static PortalRectFn s_portalRectOrig = nullptr;
//
// Doorways right at the camera (original game bug, worse in a wide view): the game clips each
// doorway against the near plane and draws the room behind it only inside the doorway's screen
// area. With the camera on or very near a doorway's plane (walking through a doorway, or standing
// on one of the invisible doorways that split big rooms and open areas into parts) that area
// shrinks to a sliver or nothing, and the room behind vanishes: the view goes blank, doors and
// walls beside the camera disappear. A doorway within kNearDoorway of the camera is treated as
// filling the whole view (the room behind it is drawn wherever it shows), as the game itself
// does for a doorway reaching beyond its far plane.
static const float kNearDoorway = 150.0f;    // cm
// the distance from the camera (the origin) to a convex polygon given in camera space
static float CameraToPolygon(const float* p, int n) {
    float nx = 0, ny = 0, nz = 0;              // Newell normal
    for (int i = 0; i < n; i++) {
        const float* a = p + 3 * i; const float* b = p + 3 * ((i + 1) % n);
        nx += (a[1] - b[1]) * (a[2] + b[2]); ny += (a[2] - b[2]) * (a[0] + b[0]); nz += (a[0] - b[0]) * (a[1] + b[1]);
    }
    float len = sqrtf(nx * nx + ny * ny + nz * nz);
    if (len < 1e-6f) return 1e9f;
    nx /= len; ny /= len; nz /= len;
    float dPlane = nx * p[0] + ny * p[1] + nz * p[2];      // signed distance of the plane from the origin
    // the origin's foot on the plane, inside every edge?
    float fx = nx * dPlane, fy = ny * dPlane, fz = nz * dPlane;
    bool inside = true; float best = 1e9f;
    for (int i = 0; i < n; i++) {
        const float* a = p + 3 * i; const float* b = p + 3 * ((i + 1) % n);
        float ex = b[0] - a[0], ey = b[1] - a[1], ez = b[2] - a[2];
        float wx = fx - a[0], wy = fy - a[1], wz = fz - a[2];
        // (e x w) . n : the same sign for all edges when inside
        float cx = ey * wz - ez * wy, cy = ez * wx - ex * wz, cz = ex * wy - ey * wx;
        if (cx * nx + cy * ny + cz * nz < 0) inside = false;
        // distance from the origin to this edge
        float el = ex * ex + ey * ey + ez * ez;
        float t = el > 0 ? -(a[0] * ex + a[1] * ey + a[2] * ez) / el : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float qx = a[0] + t * ex, qy = a[1] + t * ey, qz = a[2] + t * ez;
        float dd = sqrtf(qx * qx + qy * qy + qz * qz);
        if (dd < best) best = dd;
    }
    if (inside) {   // the winding may be either way round: inside means all on one side
        return fabsf(dPlane);
    }
    {   // try the other winding
        bool inside2 = true;
        for (int i = 0; i < n; i++) {
            const float* a = p + 3 * i; const float* b = p + 3 * ((i + 1) % n);
            float ex = b[0] - a[0], ey = b[1] - a[1], ez = b[2] - a[2];
            float wx = fx - a[0], wy = fy - a[1], wz = fz - a[2];
            float cx = ey * wz - ez * wy, cy = ez * wx - ex * wz, cz = ex * wy - ey * wx;
            if (cx * nx + cy * ny + cz * nz > 0) inside2 = false;
        }
        if (inside2) return fabsf(dPlane);
    }
    return best;
}
static char __attribute__((thiscall)) Hook_PortalRect(void* self, void* vp, void* a, void* b, void* c, void* d, void* m) {
    char r = s_portalRectOrig(self, vp, a, b, c, d, m);
    static int nearDoorways = -1;   // [Debug] NearDoorways=0 turns this off (for comparisons)
    if (nearDoorways < 0) nearDoorways = plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "NearDoorways", 1);
    if (g_cfg.roomCulling && vp && nearDoorways) {
        int n = *(int*)((uint8_t*)self + 0x30);                  // the doorway's corners
        const float* cam = (const float*)((uint8_t*)self + 0x34); // ... in camera space (set by the call)
        if (n >= 3 && n <= 4) {
            float dist = CameraToPolygon(cam, n);
            if (dist < kNearDoorway) {
                int32_t* v = (int32_t*)vp;
                int32_t* rc = (int32_t*)((uint8_t*)self + 0x200);
                rc[0] = v[2]; rc[1] = v[3]; rc[2] = v[2] + v[4] - 1; rc[3] = v[3] + v[5] - 1;
                if (!r) { static int logged = 0; if (logged++ < 3) Log("rooms: a doorway %.0f cm from the camera counted as filling the view (the game had it out of sight)", dist); }
                r = 1;
            }
        }
    }
    if (!g_cfg.roomCulling && vp) {
        int32_t* v = (int32_t*)vp;
        int32_t* rc = (int32_t*)((uint8_t*)self + 0x200);
        rc[0] = v[2]; rc[1] = v[3]; rc[2] = v[2] + v[4] - 1; rc[3] = v[3] + v[5] - 1;
        r = 1;
    }
    return r;
}
typedef void* (__attribute__((thiscall)) *ScreenRayFn)(void* self, void* a, void* b, void* c);
static ScreenRayFn s_screenRayOrig = nullptr;
static void* __attribute__((thiscall)) Hook_ScreenRay(void* self, void* a, void* b, void* c) {
    WidenScope w(self);
    return s_screenRayOrig(self, a, b, c);
}

static char __attribute__((thiscall)) Hook_SetAspect(void* self, float a) {
    // only the in-mission camera gets the wider view; menu model viewers keep theirs
    uint32_t RecompGameCaller(void* returnAddress);
    s_mainCamera = RecompGameCaller(__builtin_return_address(0)) == g_game->mainCamAspectRet;
    *(float*)((uint8_t*)self + 0x1820) = a;
    return Hook_Projection(self) == 1;
}

void WriteJump(uint32_t at, void* to) {
    uint8_t j[5] = { 0xE9 };
    *(int32_t*)(j + 1) = (int32_t)((uintptr_t)to - (at + 5));
    plat::CodePatch((void*)(uintptr_t)at, j, 5);
}

// copy the first n bytes of a function (position-independent instructions only) to a
// trampoline that continues in the original, then jump from the original to the hook
// (the game runs recompiled: the trampoline is then a jump to the recompiled function, rc_runtime.cpp;
// hooks made before the recompiled code starts are turned so when it does)
extern std::vector<std::pair<uint32_t, uint8_t*>> g_hookTrampolines;
bool RecompRedirectTrampoline(uint32_t at, uint8_t* tramp);
void* HookFunction(uint32_t at, const uint8_t* expect, int n, void* hook) {
    if (memcmp((void*)(uintptr_t)at, expect, n) != 0) { Log("camera: function at %08x not recognised", at); return nullptr; }
    uint8_t* tramp = (uint8_t*)plat::CodeAllocate(32);
    memcpy(tramp, expect, n);
    tramp[n] = 0xE9;
    *(int32_t*)(tramp + n + 1) = (int32_t)((at + n) - ((uintptr_t)tramp + n + 5));
    WriteJump(at, hook);
    g_hookTrampolines.push_back({ at, tramp });
    RecompRedirectTrampoline(at, tramp);
    return tramp;
}

// Default key bindings (the game's DEFAULT button and a missing .kmp file). The game keeps one
// action per key in a 256-entry table at this+4, filled by 0x55a240. Key codes: ASCII for letters
// and digits; 0x81 SHIFT, 0x82 CTRL, 0x84.. F1.., 0xbd RIGHT MOUSE (the order of the key names in
// remap_controls.txt, from 0x80). Sherman's defaults move WASD movement, Ctrl/Shift, E, R and the
// right mouse button; whatever those keys did before moves to a free key.
typedef void (__fastcall* KeyDefaultsFn)(uint8_t* self, void*);
static KeyDefaultsFn s_keyDefaultsOrig;
// Keyboard presets (REMAP CONTROLS): CLASSIC is the game's own defaults (as in 1998), MODERN
// Sherman's (above), CUSTOM the player's own (kept in Sherman.ini [Keyboard] CustomKeys when
// ACCEPTed). Which one is in use is seen from the key table itself: any change makes it CUSTOM.
// A preset is put in through the game's own DEFAULT (so its screen shows it): g_keyPresetReq
// says which for the next defaults.
int g_keyPresetReq = 1;                         // 0 CLASSIC, 1 MODERN, 2 CUSTOM, 3 the table as it is (for the next defaults only)
static int32_t s_keepTable[256];                // (3: the table to put back, so that the screen shows it)
static uint8_t* s_keyObj = nullptr;              // the game's key table object (this+4: 256 actions)
static int s_customKeys[256]; static int s_customKnown = -1;
static void LoadCustomKeys() {
    if (s_customKnown >= 0) return;
    s_customKnown = 0;
    std::string bs = plat::IniGet(GameDir() + "Sherman.ini", "Keyboard", "CustomKeys", "");
    const char* b = bs.c_str();
    if (bs.size() != 512) return;
    for (int i = 0; i < 256; i++) { unsigned v; if (sscanf(b + i * 2, "%2x", &v) != 1) return; s_customKeys[i] = (int)v; }
    s_customKnown = 1;
}
// MODERN's first form (a key table still at it is brought up to the current MODERN)
static void ModernOverV1(int32_t* map) {
    enum { FWD = 1, BACK = 2, SIDE_L = 5, SIDE_R = 6, CROUCH = 10, RUN = 12, SHUFFLE = 14, MANIPULATE = 17,
           GO_A = 31, GO_B = 32, GO_C = 33, GO_D = 34, MAGAZINE = 35, SNIPER = 37, STATUS = 50, AUTOAIM = 30 };
    const struct { int key, action; } binds[] = {
        { 'W', FWD }, { 'S', BACK }, { 'A', SIDE_L }, { 'D', SIDE_R },
        { 0x82, CROUCH }, { 0x81, RUN }, { 'E', MANIPULATE }, { 'R', MAGAZINE }, { 0xbd, SNIPER },
        // displaced: GoCodes on F5-F8 (Q stays Alpha), Status Report T, Auto Aim F4, Shuffle X
        { 0x88, GO_A }, { 0x89, GO_B }, { 0x8a, GO_C }, { 0x8b, GO_D },
        { 'T', STATUS }, { 0x87, AUTOAIM }, { 'X', SHUFFLE },
    };
    for (auto& b : binds) map[b.key] = b.action;
}
// MODERN: as above, then: Space is the GOCODE MENU (Sherman's key, gamepad.cpp), so the go
// codes and Status Report have no keys (and Space no longer transmits a radio message); F ROE
// mode, G ROE speed, N night vision, M the full-screen map, Alt shuffle. The mouse wheel is NEXT /
// PREVIOUS WEAPON (Sherman's).
static void ModernOver(int32_t* map) {
    ModernOverV1(map);
    enum { SHUFFLE = 14, MAP = 25, GO_A = 31, GO_B = 32, GO_C = 33, GO_D = 34, NIGHT = 36, ROE = 45, ROE_SPEED = 46, STATUS = 50 };
    for (int k = 0; k < 256; k++) {
        int a = map[k];
        if (a == GO_A || a == GO_B || a == GO_C || a == GO_D || a == STATUS) map[k] = 0;
        if (a == ROE || a == ROE_SPEED || a == NIGHT || a == MAP || a == SHUFFLE) map[k] = 0;   // (moved below)
    }
    map[0x94] = 0;                                // SPACEBAR
    map['F'] = ROE; map['G'] = ROE_SPEED; map['N'] = NIGHT; map['M'] = MAP; map[0x83] = SHUFFLE;   // 0x83: ALT
    // and: teams on , and . (hold H), the map's zoom on the wheel (Sherman's, while the full-screen
    // map is up: no keys), no keys for the cinema window or Center View, Watch Next Member on /,
    // rate of fire on X
    enum { CENTER = 9, CINEMA_UP = 23, CINEMA_DOWN = 24, PREV_TEAM = 26, NEXT_TEAM = 27, WATCH_NEXT = 28, RATE = 29,
           ZOOM_IN = 41, ZOOM_OUT = 42, HOLD = 47 };
    for (int k = 0; k < 256; k++) {
        int a = map[k];
        if (a == CENTER || a == CINEMA_UP || a == CINEMA_DOWN || a == ZOOM_IN || a == ZOOM_OUT ||
            a == PREV_TEAM || a == NEXT_TEAM || a == WATCH_NEXT || a == RATE || a == HOLD) map[k] = 0;
    }
    map[0xb3] = PREV_TEAM; map[0xb5] = NEXT_TEAM; map['H'] = HOLD;   // 0xb3 COMMA, 0xb5 PERIOD
    map[0xb6] = WATCH_NEXT; map['X'] = RATE;                         // 0xb6 SLASH
}
bool MenuRemapShowing();
void KeyShermanModernUpdate();
static void __fastcall Hook_KeyDefaults(uint8_t* self, void*) {
    s_keyObj = self;
    s_keyDefaultsOrig(self, nullptr);
    int req = g_keyPresetReq; g_keyPresetReq = 1;
    int32_t* map = (int32_t*)(self + 4);
    if (req == 3) { memcpy(map, s_keepTable, sizeof s_keepTable); return; }
    if (req == 0) { Log("keys: CLASSIC"); return; }
    ModernOver(map);
    if (req == 1 && !MenuRemapShowing()) KeyShermanModernUpdate();   // (MODERN at the start: Sherman's earlier MODERN keys, today's)
    if (req == 2) { LoadCustomKeys(); if (s_customKnown == 1) for (int i = 0; i < 256; i++) map[i] = s_customKeys[i]; Log("keys: CUSTOM"); }
}
static void MigrateModern();
void KeyNoteTable(uint8_t* obj) {
    if (!s_keyObj) { s_keyObj = obj; MigrateModern(); }
    static bool shChecked = false;                  // (once: Sherman's keys may be read after the table was made)
    if (!shChecked) { shChecked = true; KeyShermanModernUpdate(); }
}
// the preset the key table is now: 0 CLASSIC, 1 MODERN, 2 CUSTOM (-1 not known yet)
int PadShKey(int i); void PadSetShKey(int i, int vk); void PadShPreset(int preset, int* out);
static void FilterShown(int32_t* t) {             // (only the actions REMAP CONTROLS shows count)
    extern const int kRemapRows[6][12]; extern const int kRemapCount[7];
    static bool shown[256]; static bool shownKnown = false;
    if (!shownKnown) { for (int sct = 0; sct < 6; sct++) for (int i = 0; i < kRemapCount[sct]; i++) { int a = kRemapRows[sct][i]; if (a > 0 && a < 256) shown[a] = true; } shownKnown = true; }
    for (int i = 0; i < 256; i++) if (!(t[i] > 0 && t[i] < 256 && shown[t[i]])) t[i] = 0;
}
// the game's own defaults (CLASSIC) for the key table now in use, shown actions only
static void ClassicTable(int32_t* out) {
    static std::vector<uint8_t> scratch;
    scratch.assign(0x1000, 0);
    memcpy(scratch.data(), s_keyObj, 0x4d8);
    memset(scratch.data() + 4, 0, 1024);
    s_keyDefaultsOrig(scratch.data(), nullptr);
    memcpy(out, scratch.data() + 4, 1024);
}
// A key table still at an older form of MODERN is brought to the current one (and Sherman's keys to
// MODERN's: Space, the wheel)
// (on REMAP CONTROLS this is done through the game's own DEFAULT instead, so that its screen shows
// it: menu.cpp asks KeyNeedsModernUpdate)
bool MenuRemapShowing();
// (an older MODERN is no preset: a table exactly at it is always brought up to date)
static void ModernOverV2(int32_t* map) {           // (MODERN's second form)
    ModernOverV1(map);
    enum { SHUFFLE = 14, MAP = 25, GO_A = 31, GO_B = 32, GO_C = 33, GO_D = 34, NIGHT = 36, ROE = 45, ROE_SPEED = 46, STATUS = 50 };
    for (int k = 0; k < 256; k++) {
        int a = map[k];
        if (a == GO_A || a == GO_B || a == GO_C || a == GO_D || a == STATUS || a == ROE || a == ROE_SPEED || a == NIGHT || a == MAP || a == SHUFFLE) map[k] = 0;
    }
    map[0x94] = 0;
    map['F'] = ROE; map['G'] = ROE_SPEED; map['N'] = NIGHT; map['M'] = MAP; map[0x83] = SHUFFLE;
}
// does any key have this action in the key table now?
// the keys (game key codes) that have this action now, in key-code order (none: the table is not known yet)
std::vector<int> KeysForAction(int a) {
    std::vector<int> out;
    if (!s_keyObj) return out;
    const int32_t* t = (const int32_t*)(s_keyObj + 4);
    for (int i = 0; i < 256; i++) if (t[i] == a) out.push_back(i);
    return out;
}
bool KeyKnown() { return s_keyObj != nullptr; }
// the action on a game key code now (0: none, or the table not known yet)
int KeyActionOf(int code) { return s_keyObj && code >= 0 && code < 256 ? ((const int32_t*)(s_keyObj + 4))[code] : 0; }
// the whole key table (false: not known yet); one key's action changed; the table kept for
// g_keyPresetReq 3 (the game's DEFAULT then puts it back, and its screen shows it)
bool KeyTableCopy(int32_t* out) { if (!s_keyObj) return false; memcpy(out, s_keyObj + 4, 256 * sizeof(int32_t)); return true; }
void KeySetActionOf(int code, int action) { if (s_keyObj && code >= 0 && code < 256) ((int32_t*)(s_keyObj + 4))[code] = action; }
bool KeyKeepTable() { return KeyTableCopy(s_keepTable); }
bool KeyTableSet(const int32_t* t) { if (!s_keyObj) return false; memcpy(s_keyObj + 4, t, 256 * sizeof(int32_t)); return true; }
// the one key to name for an action (the training hints): with more than one key on it (MODERN
// puts its keys over CLASSIC's, which stay), the key of the preset in use: CLASSIC's own, else one
// that CLASSIC does not have on it. -1: none.
static void ClassicTable(int32_t* out);
int KeyPresetNow();
int KeyForHint(int a) {
    std::vector<int> k = KeysForAction(a);
    if (k.empty()) return -1;
    if (k.size() == 1 || !s_keyDefaultsOrig) return k[0];
    int32_t classic[256]; ClassicTable(classic);
    bool wantClassic = KeyPresetNow() == 0;
    for (int key : k) if ((classic[key] == a) == wantClassic) return key;
    return k[0];
}
bool KeyHasAction(int a) {
    if (!s_keyObj) return false;
    const int32_t* t = (const int32_t*)(s_keyObj + 4);
    for (int i = 0; i < 256; i++) if (t[i] == a) return true;
    return false;
}
bool KeyNeedsModernUpdate() {
    if (!s_keyObj || !s_keyDefaultsOrig) return false;
    int32_t live[256], old[256];
    memcpy(live, s_keyObj + 4, 1024); FilterShown(live);
    ClassicTable(old); ModernOverV1(old); FilterShown(old);
    if (memcmp(live, old, 1024) == 0) return true;
    ClassicTable(old); ModernOverV2(old); FilterShown(old);
    return memcmp(live, old, 1024) == 0;
}
// Sherman's keys at MODERN's earlier form (the wheel on NEXT / PREVIOUS WEAPON/ITEM) with the game's
// at MODERN: Sherman's brought to today's MODERN (the wheel on NEXT WEAPON / NEXT ITEM). A table
// that differs anywhere is CUSTOM, and kept.
bool PadShIsModernV1();
void KeyShermanModernUpdate() {
    if (!s_keyObj || !s_keyDefaultsOrig || !PadShIsModernV1()) return;
    static std::vector<uint8_t> scratch;
    scratch.assign(0x1000, 0);
    memcpy(scratch.data(), s_keyObj, 0x4d8);
    memset(scratch.data() + 4, 0, 1024);
    s_keyDefaultsOrig(scratch.data(), nullptr);
    int32_t* t = (int32_t*)(scratch.data() + 4);
    ModernOver(t); FilterShown(t);
    int32_t live[256]; memcpy(live, s_keyObj + 4, 1024); FilterShown(live);
    if (memcmp(live, t, 1024) != 0) return;
    int sh[SH_KEYS]; PadShPreset(1, sh);
    for (int i = 0; i < SH_KEYS; i++) PadSetShKey(i, sh[i]);
    Log("keys: Sherman's keys brought to the current MODERN (the wheel: NEXT WEAPON, NEXT ITEM)");
}
static void MigrateModern() {
    if (MenuRemapShowing() || !KeyNeedsModernUpdate()) return;
    ModernOver((int32_t*)(s_keyObj + 4));
    int sh[SH_KEYS]; PadShPreset(1, sh);
    for (int i = 0; i < SH_KEYS; i++) PadSetShKey(i, sh[i]);
    Log("keys: an older MODERN brought to the current MODERN");
}
int KeyPresetNow() {
    if (!s_keyObj || !s_keyDefaultsOrig) return -1;
    static std::vector<uint8_t> scratch;
    scratch.assign(0x1000, 0);
    memcpy(scratch.data(), s_keyObj, 0x4d8);     // (+0x4d4: the flag that picks which set of defaults)
    memset(scratch.data() + 4, 0, 1024);          // (as the game's DEFAULT does before its defaults)
    s_keyDefaultsOrig(scratch.data(), nullptr);
    // compared by the actions REMAP CONTROLS shows (its screen drops the rest from the table)
    extern const int kRemapRows[6][12]; extern const int kRemapCount[7];
    static bool shown[256]; static bool shownKnown = false;
    if (!shownKnown) { for (int sct = 0; sct < 6; sct++) for (int i = 0; i < kRemapCount[sct]; i++) { int a = kRemapRows[sct][i]; if (a > 0 && a < 256) shown[a] = true; } shownKnown = true; }
    int32_t liveF[256];
    const int32_t* liveRaw = (const int32_t*)(s_keyObj + 4);
    for (int i = 0; i < 256; i++) liveF[i] = (liveRaw[i] > 0 && liveRaw[i] < 256 && shown[liveRaw[i]]) ? liveRaw[i] : 0;
    const int32_t* live = liveF;
    int32_t* t = (int32_t*)(scratch.data() + 4);
    for (int i = 0; i < 256; i++) if (!(t[i] > 0 && t[i] < 256 && shown[t[i]])) t[i] = 0;
    // Sherman's keys count too (CLASSIC: none; MODERN: Space, the wheel)
    int sh[SH_KEYS];
    auto shIs = [&](int preset) { PadShPreset(preset, sh); for (int i = 0; i < SH_KEYS; i++) if (PadShKey(i) != sh[i]) return false; return true; };
    if (!memcmp(live, t, 1024) && shIs(0)) return 0;
    ModernOver(t);
    for (int i = 0; i < 256; i++) if (!(t[i] > 0 && t[i] < 256 && shown[t[i]])) t[i] = 0;
    if (!memcmp(live, t, 1024) && shIs(1)) return 1;
    return 2;
}
// ACCEPT: a CUSTOM table is kept for the CUSTOM preset
void KeySaveCustomIfAny() {
    if (KeyPresetNow() != 2) return;
    const int32_t* live = (const int32_t*)(s_keyObj + 4);
    char b[520] = {};
    for (int i = 0; i < 256; i++) snprintf(b + i * 2, 3, "%02x", (unsigned)(live[i] & 0xff));
    plat::IniSet(GameDir() + "Sherman.ini", "Keyboard", "CustomKeys", b);
    std::string k;                                // (all of Sherman's keys, in SH_ order)
    for (int i = 0; i < SH_KEYS; i++) k += (i ? "," : "") + std::to_string(PadShKey(i));
    plat::IniSet(GameDir() + "Sherman.ini", "Keyboard", "CustomShermanKeys", k.c_str());
    for (int i = 0; i < 256; i++) s_customKeys[i] = live[i] & 0xff;
    s_customKnown = 1;
    Log("keys: CUSTOM keys kept");
}
bool KeyCustomKnown() { LoadCustomKeys(); return s_customKnown == 1; }
void KeyCustomSh(int* sh) {
    // every one of Sherman's keys (SH_KEYS of them); any the line lacks: CLASSIC's (ADVANCED MENU: F9)
    PadShPreset(0, sh);
    std::string b = plat::IniGet(GameDir() + "Sherman.ini", "Keyboard", "CustomShermanKeys", "");
    const char* c = b.c_str();
    for (int i = 0; i < SH_KEYS && *c; i++) {
        char* e; long v = strtol(c, &e, 10);
        if (e == c) break;
        sh[i] = (int)v;
        c = *e == ',' ? e + 1 : e;
    }
}
// DEFAULT: no CUSTOM preset any more (until keys are changed again)
void KeyClearCustom() {
    std::string ini = GameDir() + "Sherman.ini";
    plat::IniSet(ini, "Keyboard", "CustomKeys", nullptr);
    plat::IniSet(ini, "Keyboard", "CustomGoCodeMenu", nullptr);
    plat::IniSet(ini, "Keyboard", "CustomShermanKeys", nullptr);
    s_customKnown = 0;
    Log("keys: CUSTOM preset cleared");
}

void InstallCameraHooks() {
    uint8_t* p = (uint8_t*)(uintptr_t)g_game->projFn;
    // expected prologue: push ebp; mov ebp,esp; push -1
    static const uint8_t expect[5] = { 0x55, 0x8B, 0xEC, 0x6A, 0xFF };
    if (memcmp(p, expect, 5) != 0) { Log("camera: projection function not recognised, widescreen FOV disabled"); return; }
    uint8_t* tramp = (uint8_t*)plat::CodeAllocate(16);
    memcpy(tramp, expect, 5);
    tramp[5] = 0xE9;
    *(int32_t*)(tramp + 6) = (int32_t)((g_game->projFn + 5) - ((uintptr_t)tramp + 10));
    s_projOrig = (ProjFn)tramp;
    WriteJump(g_game->projFn, (void*)Hook_Projection);
    // (the trampoline goes on to the recompiled function: the game's own code is not run)
    g_hookTrampolines.push_back({ g_game->projFn, tramp });
    RecompRedirectTrampoline(g_game->projFn, tramp);
    WriteJump(g_game->setAspectFn, (void*)Hook_SetAspect);
    // sub esp,0x10 ; fld dword [ecx+0x181c]
    static const uint8_t pm[9] = { 0x83, 0xEC, 0x10, 0xD9, 0x81, 0x1C, 0x18, 0x00, 0x00 };
    s_projMatrixOrig = (ProjMatrixFn)HookFunction(g_game->projMatrixFn, pm, 9, (void*)Hook_ProjMatrix);
    // sub esp,0xb8
    static const uint8_t sr[6] = { 0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00 };
    s_screenRayOrig = (ScreenRayFn)HookFunction(g_game->screenRayFn, sr, 6, (void*)Hook_ScreenRay);
    // sub esp,0x84
    static const uint8_t vp[6] = { 0x81, 0xEC, 0x84, 0x00, 0x00, 0x00 };
    s_vpPlanesOrig = (ViewportPlanesFn)HookFunction(g_game->vpPlanesFn, vp, 6, (void*)Hook_ViewportPlanes);
    // mov edx,ecx ; push edi ; mov ecx,0x100
    static const uint8_t kd[8] = { 0x8B, 0xD1, 0x57, 0xB9, 0x00, 0x01, 0x00, 0x00 };
    s_keyDefaultsOrig = (KeyDefaultsFn)HookFunction(g_game->keyDefaultsFn, kd, 8, (void*)Hook_KeyDefaults);
    // push -1 ; push 0x825a08
    uint8_t pr[7] = { 0x6A, 0xFF, 0x68 }; memcpy(pr + 3, &g_game->portalRectSeh, 4);
    s_portalRectOrig = (PortalRectFn)HookFunction(g_game->portalRectFn, pr, 7, (void*)Hook_PortalRect);
    if (!s_projMatrixOrig || !s_screenRayOrig || !s_vpPlanesOrig || !s_portalRectOrig) Log("camera: portal clipping hooks missing - widescreen may hide rooms");
    Log("camera: widescreen field of view hooks installed");
}

// ---------------------------------------------------------------- constants overrides
// The game loads Constants.txt into a settings object at 0x8b8850 (fcn 0x451a10, thiscall,
// one argument). Sherman applies its own overrides right after every load (start-up and the
// "loadconstants" cheat), leaving Constants.txt itself untouched.
// (constantsObj 0x8b8850, loadConstantsFn 0x451a10 in Rainbow Six)
typedef char (__attribute__((thiscall)) *LoadConstFn)(void* self, void* path);

static char __attribute__((thiscall)) Hook_LoadConstants(void* self, void* path) {
    char r = ((LoadConstFn)(uintptr_t)g_game->loadConstantsFn)(self, path);
    if (self == (void*)(uintptr_t)g_game->constantsObj && g_cfg.disableLOD) {
        float* lod1 = (float*)(g_game->constantsObj + 0x8c);   // CHARACTER_LOD_SWITCH1
        float* lod2 = (float*)(g_game->constantsObj + 0x90);   // CHARACTER_LOD_SWITCH2
        Log("LOD disabled: character detail switch distances %.0f/%.0f cm -> unlimited", *lod1, *lod2);
        *lod1 = 1.0e9f; *lod2 = 1.0e9f;
    }
    return r;
}

static void RedirectCall(uint32_t at, void* to) {
    uint8_t* p = (uint8_t*)(uintptr_t)at;
    if (p[0] != 0xE8) { Log("call redirect at %08x: not a call instruction, skipped", at); return; }
    int32_t rel = (int32_t)((uintptr_t)to - (at + 5));
    plat::CodePatch(p + 1, &rel, 4);
}

// Path fix (original game bug). The game's file-name helpers (0x424920 "extension of", 0x424a10
// "name without extension") find the extension with strrchr(path, '.') over the whole path. For a
// name with no extension, that finds a dot in a folder name instead ("Sherman v0.11 test"), so the
// game built model paths such as "...\model\blue_wp.11 test\data\model\blue_wp.sob" and crashed when
// a mission loaded. Sherman gives both helpers a search that only looks at the file name itself.
static char* __cdecl NameDot(const char* path, int ch) {
    const char* dot = strrchr(path, ch);
    if (!dot) return nullptr;
    for (const char* s = dot + 1; *s; s++) if (*s == '\\' || *s == '/' || *s == ':') return nullptr;
    return (char*)dot;
}

// ---- the mission's cloud sky ----
// The cloud layer (vtable 0x84adf0) draws itself with method 1 (0x7ace90, two arguments): a flat
// layer above the camera, projected so that it swings round the horizon when the camera turns.
// While it draws, g_skyLayer points at it; the renderer then puts its clouds on a dome instead
// (SKY: DOME), with the layer's own drift (+0x110 / +0x118) and texture scale (+0x108).
void* g_skyLayer = nullptr;
typedef void (__fastcall* SkyDrawFn)(void* self, void* edx, void* a, void* b);
static SkyDrawFn s_skyDrawOrig = nullptr;
static void __fastcall Hook_SkyDraw(void* self, void* edx, void* a, void* b) {
    g_skyLayer = self;
    s_skyDrawOrig(self, edx, a, b);
    g_skyLayer = nullptr;
}

// ---- the in-game messages (green text): the game draws its message list at the top left of its
// picture (x 8, a line every 21 pixels from y 8), one call per line. While a line draws, the
// renderer notes where it lands (ddraw.cpp), so that with WIDESCREEN the messages can be put at
// the top left of the screen instead of the top left of the centred game picture.
volatile bool g_msgDrawing = false;
typedef int (__fastcall* MsgLineFn)(void* self, void* edx, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8);
static MsgLineFn s_msgLineOrig = nullptr;
static int __fastcall Hook_MessageLine(void* self, void* edx, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8) {
    g_msgDrawing = true;
    int r = s_msgLineOrig(self, edx, a1, a2, a3, a4, a5, a6, a7, a8);
    g_msgDrawing = false;
    return r;
}

void InstallConstantsHooks() {
    {   // the message list's line drawing (see Hook_MessageLine)
        uint8_t* p = (uint8_t*)(uintptr_t)g_game->messageDrawCall;
        if (p[0] == 0xE8) { s_msgLineOrig = (MsgLineFn)(uintptr_t)(g_game->messageDrawCall + 5 + *(int32_t*)(p + 1)); RedirectCall(g_game->messageDrawCall, (void*)Hook_MessageLine); }
        else Log("messages: the message list's draw call is not where expected; left as it is");
    }
    {   // the cloud sky's draw method (see Hook_SkyDraw); it is called directly, so the function
        // itself is hooked (its first 7 bytes: push -1; push 0x83f16e)
        uint8_t kSkyDrawStart[7] = { 0x6a, 0xff, 0x68 }; memcpy(kSkyDrawStart + 3, &g_game->skyDrawSeh, 4);
        s_skyDrawOrig = (SkyDrawFn)HookFunction(g_game->skyDrawFn, kSkyDrawStart, sizeof kSkyDrawStart, (void*)Hook_SkyDraw);
    }
    RedirectCall(g_game->nameDotCall1, (void*)NameDot);
    RedirectCall(g_game->nameDotCall2, (void*)NameDot);
    RedirectCall(g_game->loadConstantsCallStart, (void*)Hook_LoadConstants);   // start-up
    RedirectCall(g_game->loadConstantsCallCheat, (void*)Hook_LoadConstants);   // "loadconstants" cheat
}
