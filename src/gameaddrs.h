// Sherman - where things are in the game's code, for each game Sherman runs.
//
// Rainbow Six v1.04 (RainbowSix.exe) and the Eagle Watch mission pack (RainbowSixMP.exe, built
// from the same code a month later) have the same functions at different addresses. Every
// address Sherman uses in the game is here; the Eagle Watch ones were found by matching the
// code (tools/portmap.py: the same instructions with addresses masked out) and checked.
// The German Eagle Watch is a build of its own (a week later); its addresses were found the same
// way from the English one.
#pragma once
#include <cstdint>

struct GameAddrs {
    const char* name;
    uint32_t stamp, imageSize, entryRva;
    // camera (camera.cpp)
    uint32_t renderer;          // the renderer object (near/far/field of view at +0x1814/+0x1818/+0x181c)
    uint32_t projFn, setAspectFn, mainCamAspectRet, projMatrixFn, screenRayFn, vpPlanesFn, portalRectFn;
    uint32_t portalRectSeh;     // the SEH handler its prologue pushes (part of its expected bytes)
    uint32_t keyDefaultsFn;
    uint32_t constantsObj, loadConstantsFn, loadConstantsCallStart, loadConstantsCallCheat;
    uint32_t nameDotCall1, nameDotCall2;
    uint32_t skyDrawFn, skyDrawSeh, skyLayerVtbl;
    // input and menus (gamepad.cpp, menu.cpp)
    uint32_t app, deliverFn, keyDownFn, keyUpFn;
    uint32_t gameViewVtbl, remapVtbl, titleVtbl, buttonVtbl, multiplayerVtbl;
    uint32_t remapEventFn;
    uint32_t planningVtbl;                   // the PLANNING screen (its interface object's class)
    uint32_t messageDrawCall;                // the in-game message list's call that draws one line (green text, top left)
    uint32_t screenshotFn;                   // F2: saves ShermanScreenShot<n>.BMP (screenshot.cpp)
    uint32_t editVtbl;                       // a text box of the menus (campaign name, plan name, address, chat)
    // the textures' animation (texanim.cpp): its routine, the angle it keeps, its list's item and test
    // functions, and where the list is in the object it is called on (its count 12 bytes on)
    uint32_t texAnimFn, texAnimAngle, texAnimItemFn, texAnimTestFn, texAnimList;
    // multiplayer: a character's health as the host sends it, taken in (mpfix.cpp)
    uint32_t healthMsgFn;
};

static const GameAddrs kRainbowSix = {
    "Rainbow Six v1.04", 0x364c7661, 0x553000, 0x233f40,
    0x8bb690,
    0x4719c0, 0x473fa0, 0x7ac6cc, 0x471870, 0x472b10, 0x491bd0, 0x46a070,
    0x825a08,
    0x55a240,
    0x8b8850, 0x451a10, 0x413d3b, 0x58b6ed,
    0x42496e, 0x424a43,
    0x7ace90, 0x83f16e, 0x84adf0,
    0x8aebdc, 0x40f670, 0x55a560, 0x55a590,
    0x845d08, 0x845c98, 0x8456a8, 0x847c48, 0x844660,
    0x551050,
    0x843030,
    0x55de32,    0x404d50, 0x847c90,
    0x466c90, 0x8bb658, 0x466ed0, 0x468740, 0xe0,
    0x749dd0,
};

static const GameAddrs kEagleWatch = {
    "Eagle Watch (RainbowSixMP.exe)", 0x366eba6c, 0x556000, 0x2353a0,
    0x8be820,
    0x4721a0, 0x474780, 0x7af02c, 0x472050, 0x4732f0, 0x4924a0, 0x46a7e0,
    0x828308,
    0x55af80,
    0x8bb9e0, 0x451fc0, 0x413cfb, 0x58c61d,
    0x424cfe, 0x424dd3,
    0x7af7f0, 0x841c3e, 0x84df48,
    0x8b1dac, 0x40f630, 0x55b2a0, 0x55b2d0,
    0x848cc8, 0x848c58, 0x848668, 0x84ac10, 0x847608,
    0x551ce0,
    0x845fd8,
    0x55eb72,    0x404d50, 0x84ac58,
    0x4673d0, 0x8be7e8, 0x467750, 0x469120, 0xf0,
    0x74c740,
};

static const GameAddrs kEagleWatchGerman = {
    "Eagle Watch, German (RainbowSixMP.exe)", 0x3676d5b7, 0x556000, 0x2354b0,
    0x8be820,
    0x472240, 0x474820, 0x7aefcc, 0x4720f0, 0x473390, 0x4924c0, 0x46a760,
    0x828308,
    0x55af20,
    0x8bb9e0, 0x451fa0, 0x413cdb, 0x58c5ed,
    0x424c7e, 0x424d53,
    0x7af760, 0x841c3e, 0x84df48,
    0x8b1dac, 0x40f610, 0x55b240, 0x55b270,
    0x848cc8, 0x848c58, 0x848668, 0x84ac10, 0x847608,
    0x551c80,
    0x845fd8,
    0x55eb22,    0x404d50, 0x84ac58,
    0x467340, 0x8be7e8, 0x4676e0, 0x469090, 0xf0,
    0x74c5d0,
};

extern const GameAddrs* g_game;     // the game running (set by the loader)
extern bool g_missionPack;          // Eagle Watch (Sherman.exe -missionpack)
