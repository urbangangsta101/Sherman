// Sherman - Stage 3: which game an image is, and what of it stays original (the functions Sherman
// hooks) or is followed at run time (the call sites it redirects). The setup and the test tool
// use this; tools/recomp/gameaddrs.py has the same lists.
#pragma once
#include "../gameaddrs.h"
#include "rc_lift.h"

inline const GameAddrs* RcGameByStamp(uint32_t stamp) {
    for (const GameAddrs* g : { &kRainbowSix, &kEagleWatch, &kEagleWatchGerman })
        if (g->stamp == stamp) return g;
    return nullptr;
}

inline rc::GenOptions RcOptionsFor(const GameAddrs& g) {
    rc::GenOptions o;
    for (uint32_t a : { g.projFn, g.setAspectFn, g.projMatrixFn, g.screenRayFn, g.vpPlanesFn, g.portalRectFn,
                        g.keyDefaultsFn, g.skyDrawFn, g.keyDownFn, g.keyUpFn, g.remapEventFn, g.screenshotFn, g.texAnimFn, g.healthMsgFn })
        o.hooked.insert(a);
    for (uint32_t a : { g.loadConstantsCallStart, g.loadConstantsCallCheat, g.nameDotCall1, g.nameDotCall2, g.messageDrawCall })
        o.redirect.insert(a);
    return o;
}

// the library's name (the same on Windows and Linux: an i386 ELF library either way, rc_elf.cpp)
inline const char* RcLibraryName(bool eagleWatch) {
    return eagleWatch ? "Sherman-recomp-EagleWatch.so" : "Sherman-recomp-RainbowSix.so";
}
