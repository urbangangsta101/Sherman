// Sherman - the game's texture animation, made safe.
//
// Once a frame the game moves the texture of some of its meshes (Rainbow Six 0x466c90: Angel
// Wire's sea and the drill room's glass, which uses the sea's texture). For each mesh it reads a
// mode from the mesh's material (+0x90): 0 scrolls the texture at a speed (+0x88, +0x8c per
// second), 1 moves it round a circle (those two as its size, on an angle the routine keeps going
// at 0x8bb658); and then adds that step to every corner's texture position. With any other
// mode it works out no step and adds the two values left in its own variables from before. On
// Angel Wire the mode is read past the end of the glass's material, where there is something
// else (a folder name): no step is worked out, and what is added is whatever was last on the
// stack. On Windows that happens to be nothing much; with the Linux version's system code
// underneath it is anything (a texture position of 10^15, then not a number: the sea black).
//
// So Sherman does the routine itself, the same in every way but that the step starts at nothing:
// a mode other than 0 or 1 leaves the texture where it is (and a mesh after a 0 or 1 one takes
// that one's step, as in the game).
#include "common.h"
#include "platform.h"
#include "gameaddrs.h"
#include <math.h>
#include <vector>
#include <string.h>

void WriteJump(uint32_t at, void* to);

typedef uint8_t* (__fastcall* TexAnimItemFn)(uint8_t* list, void*, int index);   // (thiscall: an item of the list)
typedef uint8_t (__fastcall* TexAnimTestFn)(void* object, void*);                // (thiscall: true if it moves)

static void __fastcall Hook_TexAnim(uint8_t* self, void*, float dt) {
    TexAnimItemFn item = (TexAnimItemFn)(uintptr_t)g_game->texAnimItemFn;
    TexAnimTestFn moves = (TexAnimTestFn)(uintptr_t)g_game->texAnimTestFn;
    float& angle = *(float*)(uintptr_t)g_game->texAnimAngle;
    angle = (float)((long double)angle + dt);
    float du = 0, dv = 0;                                   // (the game's start from what was left: see above)
    uint8_t* list = self + g_game->texAnimList;             // (Rainbow Six +0xe0, Eagle Watch +0xf0; its count 12 bytes on)
    // (logged for each new list: how many meshes, and each one the first time it is moved: how)
    static uint8_t* loggedSelf = nullptr; static int loggedCount = -1;
    static std::vector<bool> logged;
    if (self != loggedSelf || *(int*)(list + 0xc) != loggedCount) {
        loggedSelf = self; loggedCount = *(int*)(list + 0xc);
        logged.assign(loggedCount > 0 ? (size_t)loggedCount : 0, false);
        Log("texture animation: %d meshes in the list", loggedCount);
    }
    for (int i = 0; i < *(int*)(list + 0xc); i++) {
        if (!moves(*(void**)item(list, nullptr, i), nullptr)) continue;
        bool log = (size_t)i < logged.size() && !logged[i];
        if (log) logged[i] = true;
        uint8_t* mesh = *(uint8_t**)(item(list, nullptr, i) + 4);
        const uint8_t* mat = *(uint8_t**)(mesh + 0x10);
        int32_t mode; float a, b;
        memcpy(&mode, mat + 0x90, 4); memcpy(&a, mat + 0x88, 4); memcpy(&b, mat + 0x8c, 4);
        if (log) {
            uint32_t ma, mb; memcpy(&ma, &a, 4); memcpy(&mb, &b, 4);
            if (mode == 0 || mode == 1) Log("texture animation:   mesh %d (%u corners): %s, %g %g", i, *(uint32_t*)mesh, mode ? "round a circle" : "scrolling", a, b);
            else Log("texture animation:   mesh %d (%u corners): no animation (its record reads %08x %08x %08x): left still", i, *(uint32_t*)mesh, (uint32_t)mode, ma, mb);
        }
        if (mode == 0) { du = (float)((long double)a * dt); dv = (float)((long double)b * dt); }
        else if (mode == 1) { du = (float)(cosl(angle) * a); dv = (float)(sinl(angle) * b); }
        uint32_t n = *(uint32_t*)mesh;
        uint8_t* v = *(uint8_t**)(mesh + 4);
        for (uint32_t k = 0; k < n; k++) {
            float* uv = (float*)(v + k * 0x20 + 0x18);      // (D3DLVERTEX: tu, tv at +0x18)
            uv[0] = (float)((long double)uv[0] + du);
            uv[1] = (float)((long double)uv[1] + dv);
        }
    }
}

void InstallTexAnimHook() {
    uint32_t at = g_game->texAnimFn, ang = g_game->texAnimAngle;
    if (!at || !ang) return;
    // its start (the 16 bytes the setup keeps of a function Sherman hooks): fld [angle];
    // fadd [esp+4]; sub esp,8; push ebp; mov ebp,ecx
    uint8_t expect[16] = { 0xd9, 0x05, 0, 0, 0, 0, 0xd8, 0x44, 0x24, 0x04, 0x83, 0xec, 0x08, 0x55, 0x8b, 0xe9 };
    memcpy(expect + 2, &ang, 4);
    if (memcmp((void*)(uintptr_t)at, expect, sizeof expect) != 0) { Log("texture animation: the game's routine was not recognised (left as it is)"); return; }
    WriteJump(at, (void*)Hook_TexAnim);
    Log("texture animation: done by Sherman (a material with no animation of its own leaves its texture still)");
}
