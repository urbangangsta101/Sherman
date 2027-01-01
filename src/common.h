// R6Fix - modern renderer for Tom Clancy's Rainbow Six (1998)
// Replacement ddraw.dll: implements the DirectDraw 2 / Direct3D 2 (DirectX 5)
// interfaces used by the game on top of Direct3D 11.
#pragma once
// Sherman's own keyboard actions (gamepad.cpp keeps their keys): GOCODE MENU, NEXT WEAPON,
// PREVIOUS WEAPON; a key's code is its virtual-key code, or one of these for the mouse wheel
// (SH_NEXT_WEAPON / SH_PREV_WEAPON: NEXT / PREVIOUS WEAPON/ITEM; SH_NEXT_EQUIP: NEXT ITEM; SH_NEXT_WPN_ONLY: NEXT WEAPON)
enum { SH_GOCODE, SH_NEXT_WEAPON, SH_PREV_WEAPON, SH_GFXMENU, SH_NEXT_EQUIP, SH_NEXT_WPN_ONLY, SH_KEYS };
static const int kWheelUp = 0x1001, kWheelDown = 0x1002;
// The wheel and mouse buttons 4 and 5 as keys of the game's own actions (REMAP CONTROLS): codes
// past the game's own key codes (its names end at 0xe2) in its key table; Sherman names them and
// delivers them (menu.cpp, gamepad.cpp)
static const int kGkWheelUp = 0xf0, kGkWheelDown = 0xf1, kGkMouse4 = 0xf2, kGkMouse5 = 0xf3;
static inline int MouseGameCode(int vk) {        // (a Sherman key code: kWheelUp.., VK_XBUTTON1/2; 0: none)
    return vk == kWheelUp ? kGkWheelUp : vk == kWheelDown ? kGkWheelDown : vk == 0x05 ? kGkMouse4 : vk == 0x06 ? kGkMouse5 : 0;
}
static inline int MouseVkOfGameCode(int gc) {
    return gc == kGkWheelUp ? kWheelUp : gc == kGkWheelDown ? kWheelDown : gc == kGkMouse4 ? 0x05 : gc == kGkMouse5 ? 0x06 : 0;
}
#define SHERMAN_VERSION "1.3"
#include "winabi.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "gameaddrs.h"
#include <vector>
#include <unordered_map>
#include <string>
#include <mutex>
#include <map>

// ---------------------------------------------------------------- logging
void LogInit();
void Log(const char* fmt, ...);
void LogOnce(const char* key, const char* fmt, ...);   // logs only first time key is seen
// signal one of the game's events (a Sherman event, or a Windows handle): gameapi_runtime.cpp
bool GameSetEvent(void* h);
// patching the game's code (camera.cpp): a jump at `at`; a hook on a function whose first n
// bytes are `expect` (returns the way to call the original, nullptr if the bytes differ)
void WriteJump(uint32_t at, void* to);
void* HookFunction(uint32_t at, const uint8_t* expect, int n, void* hook);
#define UNIMPL(name) do { LogOnce(name, "UNIMPLEMENTED: %s", name); } while (0)

// ---------------------------------------------------------------- config
struct Config {
    int  windowed      = 0;    // 0 = borderless (covers the game's monitor), 1 = window
    int  windowScale   = 2;    // window size = game resolution * scale (windowed mode)
    int  vsync         = 1;
    int  linearPresent = 1;    // 1 = smooth upscale, 0 = sharp (nearest) upscale
    int  aspectMode    = 0;    // 0 = keep 4:3 (pillarbox), 1 = stretch to fill
    int  widescreen    = 1;    // 1 = 3D view fills the screen width with a wider field of view
    int  fpsLimit      = 0;    // 0 = no limit, otherwise frames per second
    int  depthOfField  = 1;    // DEPTH OF FIELD: the 3D view blurred with distance, 1 on (renderer.cpp); on by default
    int  disableLOD    = 1;    // 1 = characters always use their most detailed model
    int  fill3D        = 1;    // 1 = in missions the 3D view fills the whole screen and the HUD floats over it
    int  hudPos        = 0;    // 0 = bottom middle, 1 = bottom left, 2 = bottom right, 3 = hidden
    int  hudScale      = 1;    // 0 = large (original size), 1 = medium (65%), 2 = small (35%)
    int  vertexFog     = 1;    // 1 = Direct3D works out vertex fog from the fog settings (as Direct3D 5 / Wine do)
    int  msaa          = 2;    // 0/1 = off, 2, 4, 8 = multisample anti-aliasing of the 3D view
    int  aniso         = 16;   // anisotropic filtering 1-16 (textures get mipmaps); 0 = original look
    int  showFPS       = 0;    // frame rate in the window title
    int  resW = 0, resH = 0;   // render resolution (0 = the window's own size)
    int  cdMusic       = 1;    // play the CD soundtrack from the MUSIC folder (built in)
    int  musicVolume   = 100;  // 0-100
    int  speakers      = 0;    // 0 SURROUND: surround when the sound output has 4, 6 or 8 speakers; 1 STEREO
    int  useMods       = 1;    // USE ALTERNATIVE ASSETS: files in mods\data (Eagle Watch: mods\mpack) before the game's own
    int  movieMode     = 1;    // films (default 1, full): 0 original, 1 full (picture fills the height), 2 stretch, 3 skip the opening films
    // DRAW DISTANCE in the menu sets both of these: ORIGINAL (default) = culling on, the mission's
    // own far plane; UNLIMITED = culling off, no far plane
    int  roomCulling   = 1;    // 1 = the game's own room culling; 0 = rooms are never culled (the whole map can draw)
    float drawDistance = -1;   // -1 = the mission's own (original); 0 = unlimited; >0 = metres (Sherman.ini only)
    int  waterShader   = 1;    // WATER: 1 = SHADER (water textures drawn as moving, reflective water); 0 = ORIGINAL
    int  skyDome       = 1;    // SKY: 1 = DOME (the cloud sky on a dome fixed in the world, smooth sky gradients); 0 = ORIGINAL
    int  rawMouse      = 1;    // RAW MOUSE INPUT: mouse-look from the mouse itself (WM_INPUT), not the pointer
    int  mouseSmoothing = 0;   // MOUSE SMOOTHING: 0 off, 1 low, 2 high
    int  mouseLookRaw  = 1;    // 1 = mouse-look uses unscaled mouse movement (same feel as original)
    float mouseLookScale = 1.0f;
    int  fpuSingle     = 1;    // 1 = x87 24-bit precision during play, as Direct3D 5 set it
    int  logLevel      = 1;    // 0 = errors only, 1 = normal, 2 = verbose
    int  waterTest     = 0;    // [Debug] WaterTest (only read): a part of WATER: SHADER left out, to find a driver's fault (d3d.cpp)
    int  pixelLighting = 1;    // [Display] PixelLighting=1: the light sources' lights (lamps, windows) worked out for every pixel of the building; 2: all the map's lights (pixellight.cpp)
};
extern Config g_cfg;
// The game draws from two threads while loading (the animated loading screen and the loader).
// Direct3D 11's drawing context is single-threaded, so every DirectDraw/Direct3D call the game
// makes into Sherman is serialised by this lock (recursive: calls may nest on one thread).
namespace plat { struct Mutex; Mutex* MutexCreate(uint32_t spin); void MutexLock(Mutex* m); void MutexUnlock(Mutex* m); }
struct ApiLockCS { plat::Mutex* m; ApiLockCS() : m(plat::MutexCreate(1000)) {} };
extern ApiLockCS g_apiLock;
struct ApiLock { ApiLock() { plat::MutexLock(g_apiLock.m); } ~ApiLock() { plat::MutexUnlock(g_apiLock.m); } };
// Direct3D 5 switched the x87 FPU of the calling thread to 24-bit (single) precision when a
// device was created, and the game was only ever run, tested and tuned that way.
inline void ApplyD3D5FPUState() {
    if (!g_cfg.fpuSingle) return;
    unsigned short cw, n;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    n = (unsigned short)(cw & ~0x0300);
    if (n != cw) __asm__ volatile("fldcw %0" : : "m"(n));
}
void ConfigLoad();
std::string GameDir();
std::string GameLanguageName();             // the game's language ("English", "French" ...: registry.cpp)

// ---------------------------------------------------------------- pixel formats
struct PixFmt {
    DWORD bpp = 16;
    DWORD rMask = 0xF800, gMask = 0x07E0, bMask = 0x001F, aMask = 0;
    bool  pal8 = false;
    bool  zbuf = false;
};
void PixFmtFromDD(const DDPIXELFORMAT& pf, PixFmt& out);
void PixFmtToDD(const PixFmt& f, DDPIXELFORMAT& pf);
PixFmt PixFmt565();

// ---------------------------------------------------------------- object registry
// Every interface pointer handed to the game is registered so that any pointer the
// game passes back (even one of a different interface version) maps to our object.
enum ObjType { OT_NONE, OT_DDRAW, OT_SURFACE, OT_PALETTE, OT_CLIPPER, OT_D3D, OT_DEVICE,
               OT_VIEWPORT, OT_MATERIAL, OT_LIGHT };
void  RegPtr(void* iface, void* obj, ObjType t);
void  UnregObj(void* obj);
void* LookupPtr(const void* iface, ObjType t);

// ---------------------------------------------------------------- forward decls
struct DDraw;
struct Surface;
struct Palette;
struct Clipper;
struct D3D;
struct Device;
struct Viewport;
struct Material;
struct Light;

extern DDraw* g_ddraw;
extern HWND   g_hwnd;
