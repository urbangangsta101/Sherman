// Sherman - a multiplayer fault of the original game: hostages (and other characters) that cry out
// as if hit whenever anyone fires.
//
// In a multiplayer game the host sends each character's health to the other players as a copy
// of its health record (Rainbow Six 0x749af0: the state at +0x1c, from the record's +0x4c, and
// the record's +0x54, +0x60 and +0x64), and sends it again when nothing has changed. The players
// who joined take it in at 0x749dd0 (Eagle Watch 0x74c740, German 0x74c5d0), which counts it as a
// new hit unless its state is LOWER than the one they have (with +0x54 the same): a copy with the
// same state counts too. Then the character's "hit" flag is set (its record's +0xd4), and the
// character flinches and cries out (C_WMHS, a hostage; C_WMTM, a team member; C_WMTR, a
// terrorist), only on the joining players' computers, never on the host's.
//
// Sherman takes a copy that brings nothing new (the same state and the same +0x54 as the record
// already has) as the game takes an older one: the record's three fields stored, nothing else
// (the routine's own path when it finds no change). Every other copy goes to the game's routine
// as it is.
#include "common.h"
#include "platform.h"
#include <string.h>

void* HookFunction(uint32_t at, const uint8_t* expect, int n, void* hook);

typedef void (__fastcall* HealthMsgFn)(uint8_t* msg, void*, void* arg);
static HealthMsgFn s_healthMsgOrig;

static void __fastcall Hook_HealthMsg(uint8_t* msg, void* edx, void* arg) {
    // the character, found as the routine finds it: the message's list (+0x10: 0, 1 or 2, the
    // game's three lists of characters; a multiplayer game's hostages are in list 1) and its
    // number in it (+0x14)
    uint8_t* a = (uint8_t*)arg;
    uint8_t* app = *(uint8_t**)(uintptr_t)g_game->app;
    uint8_t* inner = a ? *(uint8_t**)(a + 8) : nullptr;
    uint8_t* lists = app && inner && inner[4] ? *(uint8_t**)(app + 0x20) : nullptr;
    if (lists) {
        int kind = *(int*)(msg + 0x10), idx = *(int*)(msg + 0x14);
        uint32_t off = kind == 0 ? 0x7c : kind == 1 ? 0x2b0 : kind == 2 ? 0x144 : 0;
        uint8_t* ch = off && idx >= 0 && idx < 64 ? *(uint8_t**)(lists + idx * 4 + off) : nullptr;
        uint8_t* rec = ch ? *(uint8_t**)(ch + 0x58) : nullptr;
        if (rec) {
            int state = *(int*)(msg + 0x1c);
            uint32_t b = msg[0x20];
            if (state == *(int*)(rec + 0x4c) && b == *(uint32_t*)(rec + 0x54)) {
                *(uint32_t*)(rec + 0x7c) = *(uint32_t*)(msg + 0x18);
                *(int*)(rec + 0x4c) = state;
                *(uint32_t*)(rec + 0x54) = b;
                static int n = 0;
                if (n++ < 5) Log("multiplayer: a character's health sent again unchanged (list %d, number %d): not taken as a hit", kind, idx);
                return;
            }
        }
    }
    s_healthMsgOrig(msg, edx, arg);
}

void InstallMultiplayerFixes() {
    uint32_t at = g_game->healthMsgFn;
    if (!at) return;
    // its start (the same in both games): mov eax,[esp+4]; sub esp,18h; test eax,eax; push ebx;
    // push ebp; push esi; push edi; mov esi,ecx
    static const uint8_t expect[15] = { 0x8b, 0x44, 0x24, 0x04, 0x83, 0xec, 0x18, 0x85, 0xc0, 0x53, 0x55, 0x56, 0x57, 0x8b, 0xf1 };
    if (memcmp((void*)(uintptr_t)at, expect, sizeof expect) != 0) { Log("multiplayer: the health routine was not recognised (left as it is)"); return; }
    s_healthMsgOrig = (HealthMsgFn)HookFunction(at, expect, sizeof expect, (void*)Hook_HealthMsg);
    if (s_healthMsgOrig) Log("multiplayer: a character's health sent again unchanged is not taken as a new hit (Sherman's fix)");
}
