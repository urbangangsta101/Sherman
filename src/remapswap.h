#pragma once
// REMAP CONTROLS (menu.cpp): after the game gives a key to one of its rows. The game puts the key
// pressed on the row's action and, when that key belonged to another action, swaps: the row's
// old key goes to that action. That is right when the other action has no key left otherwise,
// but when it still has one (the game's defaults give some actions a second key, not shown on
// the screen: Change Magazine also has Delete), the row's old key would turn up on it, unasked
// (issue #11): so the row's old key is left free instead.
// Only the row's old keys (before: the row's action; now: another) can be freed; the key
// pressed, and every other key, stays as the game left it.
// before / now: the key table (256 actions) before and after; rowAction: the row's action.
// Returns how many keys go to out (at most 4).
#include <cstdint>

inline int RemapKeysToFree(const int32_t* before, const int32_t* now, int rowAction, int* out) {
    if (rowAction <= 0) return 0;
    int changed = 0;
    for (int k = 0; k < 256; k++) if (now[k] != before[k]) changed++;
    if (changed < 2 || changed > 4) return 0;            // (one key given and one swapped; anything else is not this)
    int n = 0;
    for (int o = 0; o < 256 && n < 4; o++) {
        int x = now[o];                                   // o: one of the row's old keys, x: the action it got
        if (before[o] != rowAction || x <= 0 || x == rowAction) continue;
        bool swapped = false;                             // (the key pressed: it had x and now has the row's action)
        for (int k = 0; k < 256; k++) if (k != o && before[k] == x && now[k] == rowAction) swapped = true;
        if (!swapped) continue;
        bool other = false;                               // (x keeps a key besides o)
        for (int k = 0; k < 256; k++) if (k != o && now[k] == x) other = true;
        if (other) out[n++] = o;
    }
    return n;
}
