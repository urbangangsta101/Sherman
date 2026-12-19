// Sherman - the game's screenshot key (F2).
//
// The game saved its own DirectDraw picture: at 640x480, without anything Sherman draws (its
// menus' extra buttons, the widescreen sides, the overlays) and, in a mission, black where the
// 3D view is (Sherman draws that with Direct3D 11, not into the game's picture). Its routine
// (0x404d50 in every edition) is replaced: the same file name is chosen as the game chose it,
// ShermanScreenShot<n>.BMP (the first number not taken, in the game's current folder), and
// the renderer saves the next frame it shows, as it is on screen (renderer.cpp).
#include "common.h"
#include "platform.h"
#include "gameaddrs.h"
#include "renderer.h"

extern Renderer g_rend;
void WriteJump(uint32_t at, void* to);

static void Hook_Screenshot() {
    char name[64];
    for (int i = 0; i < 100000; i++) {
        snprintf(name, sizeof name, "ShermanScreenShot%d.BMP", i);
        if (!plat::Exists(name)) { g_rend.RequestScreenshot(name); return; }
    }
}

void InstallScreenshotHook() {
    static const uint8_t expect[] = { 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00, 0x6a, 0xff, 0x68 };   // (its start)
    uint32_t at = g_game->screenshotFn;
    if (!at || memcmp((void*)(uintptr_t)at, expect, sizeof expect) != 0) { Log("screenshot: the game's routine was not recognised"); return; }
    WriteJump(at, (void*)Hook_Screenshot);
}
