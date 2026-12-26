// Sherman - game controllers.
//
// Any controller in the Xbox layout (XInput; on a Steam Deck and wherever Steam runs the game,
// Steam Input presents every controller this way) plays the game alongside the keyboard and
// mouse: whichever is used, works, with no switching.
//
// In a mission each controller input is bound to one of the game's actions (the same actions the
// REMAP CONTROLS screen lists), the right stick looks around and START opens the game's menu.
// The bindings are set on the REMAP CONTROLS screen's GAMEPAD page (menu.cpp) and kept in
// Sherman.ini [Gamepad].
//
// The game turns every key press into an action through a 256-entry key table (one action per
// key) and a count of how many keys hold each action (0x55a560 key down, 0x55a590 key up). Sherman
// replaces those two small functions with its own, identical except that one key code the
// keyboard never produces (kPadKey) stands for "the action the controller just pressed". A
// controller action is then sent through the game's own input path, exactly as a key would be.
//
// In the menus the D-pad and left stick move the pointer from one button to the next (it is put
// on the button's right edge, showing what will be pressed), A clicks, B goes back (Esc) and the
// right stick moves the pointer freely. The pointer is only moved while the controller is used.
// The buttons are the game's own interface objects (a tree under the object that receives input)
// plus Sherman's own settings (menu.cpp).
#include <atomic>
#include "common.h"
#include "platform.h"
#include "renderer.h"

// the settings file (Sherman.ini), as Windows' profile calls: a missing key gives the default, a
// null value removes the key, a null key the whole section
static DWORD IniString(const char* sec, const char* key, const char* def, char* buf, DWORD size, const char* file) {
    std::string v = plat::IniGet(file, sec, key, def);
    if (!size) return 0;
    size_t n = v.size() < size - 1 ? v.size() : size - 1;
    memcpy(buf, v.data(), n); buf[n] = 0;
    return (DWORD)n;
}
static BOOL IniWrite(const char* sec, const char* key, const char* value, const char* file) { return plat::IniSet(file, sec, key, value); }
static UINT IniInt(const char* sec, const char* key, int def, const char* file) { return (UINT)plat::IniGetInt(file, sec, key, def); }
#include <algorithm>
#include <math.h>
#include <mutex>

std::string GameDir();
bool MenuNavTargets(std::vector<RECT>& out, bool& onlyThese);
bool MenuPadCapture(const bool* held, const bool* pressed);   // true: a GAMEPAD row is waiting for an input
bool MenuRemapShowing();
bool MenuCapturing();
void InputMovePointer(double gdx, double gdy, bool look);
void InputSetPointer(double gx, double gy);
void InputPointer(double& gx, double& gy);
void InputClick(bool down);
void InputKey(UINT vk, bool down);
#if !defined(_WIN32)
namespace sdlw { bool SteamDeckGameMode(); }
#endif

// ------------------------------------------------------------------ inputs and actions
// Controller inputs that can be bound (START is the game's menu and cannot be).
enum PadInput {
    IN_A, IN_B, IN_X, IN_Y, IN_LB, IN_RB, IN_LT, IN_RT, IN_BACK, IN_LS, IN_RS,
    IN_DUP, IN_DDOWN, IN_DLEFT, IN_DRIGHT, IN_LSUP, IN_LSDOWN, IN_LSLEFT, IN_LSRIGHT,
    IN_COUNT,
    IN_START = IN_COUNT,                        // not bindable
    IN_ALL
};
static const struct { const char* key; const char* name; } kInputs[IN_ALL] = {
    { "A", "A" }, { "B", "B" }, { "X", "X" }, { "Y", "Y" }, { "LB", "LB" }, { "RB", "RB" },
    { "LT", "LT" }, { "RT", "RT" }, { "Back", "BACK" }, { "LSPress", "LS PRESS" }, { "RSPress", "RS PRESS" },
    { "DPadUp", "D-PAD UP" }, { "DPadDown", "D-PAD DOWN" }, { "DPadLeft", "D-PAD LEFT" }, { "DPadRight", "D-PAD RIGHT" },
    { "LSUp", "LS UP" }, { "LSDown", "LS DOWN" }, { "LSLeft", "LS LEFT" }, { "LSRight", "LS RIGHT" },
    { "Start", "START" },
};

// the game's actions (ids as its key table uses them), with the names Sherman.ini uses
static const struct { int id; const char* key; } kActions[] = {
    { 1, "MoveForward" }, { 2, "MoveBackward" }, { 5, "SidestepLeft" }, { 6, "SidestepRight" },
    { 3, "TurnLeft" }, { 4, "TurnRight" }, { 7, "LookUp" }, { 8, "LookDown" }, { 10, "Crouch" },
    { 12, "Run" }, { 14, "Shuffle" },
    { 17, "Manipulate" }, { 16, "Fire" }, { 35, "ChangeMagazine" }, { 29, "RateOfFire" },
    { 18, "PrimaryWeapon" }, { 19, "SecondaryWeapon" }, { 20, "InventoryItem1" }, { 21, "InventoryItem2" },
    { 26, "PreviousTeam" }, { 27, "NextTeam" }, { 47, "TeamHold" }, { 45, "ROEMode" }, { 46, "ROESpeed" },
    { 50, "StatusReport" }, { 31, "GoCodeAlpha" }, { 32, "GoCodeBravo" }, { 33, "GoCodeCharlie" }, { 34, "GoCodeDelta" },
    { 37, "SniperMode" }, { 36, "NightVision" }, { 43, "CameraView" }, { 23, "ExpandCinema" }, { 24, "ShrinkCinema" },
    { 25, "MapFullscreen" }, { 41, "MapZoomIn" }, { 42, "MapZoomOut" }, { 28, "WatchNextMember" }, { 9, "CenterView" },
    { 39, "Chat" }, { 40, "TeamChat" }, { 22, "Radio" },
    { 30, "AutoAim" }, { 38, "ScreenShot" }, { 49, "Reticule" }, { 44, "ServerControl" },
    // Sherman's own (not the game's: kActionLimit and above)
    { 100, "GoCodeMenu" }, { 101, "WeaponCycle" }, { 103, "PreviousWeapon" }, { 104, "GraphicsMenu" }, { 105, "NextEquipment" }, { 106, "NextWeaponOnly" },
    // the PLANNING screen's (the planning map's keys; moving the map is the right stick's)
    { 204, "PlanRotateClockwise" }, { 205, "PlanRotateCounterClockwise" }, { 206, "PlanZoomIn" }, { 207, "PlanZoomOut" },
    { 208, "PlanDeleteWaypoint" }, { 209, "PlanToggle3D" }, { 210, "PlanLevelUp" }, { 211, "PlanLevelDown" },
};
enum { ACT_GOCODE_MENU = 100, ACT_WEAPON_CYCLE = 101, ACT_WEAPON_PREV = 103, ACT_GFX_MENU = 104, ACT_EQUIP_CYCLE = 105, ACT_WEAPON_ONLY = 106 };   // (WeaponCycle: the next weapon; GraphicsMenu: F9's menu)
static const int kActionLimit = 0x34;           // the game counts 52 actions

// the rows of the REMAP CONTROLS screen: action of each row, per section (as the game's own
// table at +0x1164 of the screen); PLANNING (section 6) has the planning map's own keys
extern const int kRemapRows[6][12];
const int kRemapRows[6][12] = {
    { 1, 2, 5, 6, 3, 4, 7, 8, 10, 12, 14 },
    { 17, 16, 35, 29, 18, 19, 20, 21 },
    { 26, 27, 47, 45, 46, 50, 31, 32, 33, 34 },
    { 37, 36, 43, 23, 24, 25, 41, 42, 28, 9 },
    { 39, 40, 22 },
    { 30, 38, 49, 44 },
};
extern const int kRemapCount[7];
const int kRemapCount[7] = { 11, 8, 10, 10, 3, 4, 12 };

// Defaults: A manipulate, B night vision, X change magazine, Y full-screen map, LB cycle
// weapons, RB GOCODE MENU, LT sniper view, RT fire, BACK camera view, L3 crouch (held, as the
// game's key), R3 rate of fire, D-pad up ROE mode (held: ROE speed), down hold, left/right
// previous/next team; the left stick moves.
static const int kDefaults[IN_COUNT] = {
    /* A */ 17, /* B */ 36, /* X */ 35, /* Y */ 25, /* LB */ ACT_WEAPON_CYCLE, /* RB */ ACT_GOCODE_MENU, /* LT */ 37, /* RT */ 16,
    /* BACK */ 43, /* LS */ 10, /* RS */ 29,
    /* D-pad */ 45, 47, 26, 27,
    /* left stick */ 1, 2, 5, 6,
};
static const int kLongDefaults[IN_COUNT] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* D-pad up */ 46, 0, 0, 0, 0, 0, 0, 0 };
// the earlier defaults (a set left at them takes the current ones, once)
static const int kOldDefaults[IN_COUNT] = { 17, 10, 35, 29, 27, 31, 37, 16, 25, 12, 36, 18, 19, 20, 21, 1, 2, 5, 6 };

// PLANNING: the planning map's own keys, pressed for the controller's inputs there (STANDARD:
// right stick moves the map, LB/RB rotate it, Y/X zoom in/out, BACK the 3D view, L3/R3 a level
// up/down, LT deletes the waypoint). Rows 0-3 (moving) are the right stick's and not bound.
enum { PLAN_FIRST = 200, PLAN_COUNT = 12 };
static const int kPlanVK[PLAN_COUNT] = { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_NEXT, VK_PRIOR, VK_HOME, VK_END, VK_DELETE, 'S', VK_OEM_4, VK_OEM_6 };
static const int kPlanDefaults[IN_COUNT] = {
    /* A */ 0, /* B */ 0, /* X */ 207, /* Y */ 206, /* LB */ 205, /* RB */ 204, /* LT */ 208, /* RT */ 0,
    /* BACK */ 209, /* LS */ 210, /* RS */ 211,
    /* D-pad */ 0, 0, 0, 0, /* left stick */ 0, 0, 0, 0,
};
static int s_plan[IN_COUNT];                    // input -> planning action (0 = none: the menu's own use)
static int s_bind[IN_COUNT];                    // input -> action (0 = none)
static int s_long[IN_COUNT];                    // input held a moment -> action (0 = none: the input acts at once)
// Sherman's own keyboard actions (REMAP CONTROLS, KEYBOARD & MOUSE page): a key or mouse button
// each (0: none; kWheelUp/kWheelDown: the mouse wheel): GOCODE MENU, NEXT WEAPON, PREVIOUS WEAPON,
// ADVANCED MENU (F9 in both presets)
static int s_shKey[SH_KEYS] = {};
static const char* const kShKeyIni[SH_KEYS] = { "GoCodeMenu", "NextWeapon", "PreviousWeapon", "GraphicsMenu", "NextEquipment", "NextWeaponOnly" };   // (names in Sherman.ini as in earlier versions: GraphicsMenu is the ADVANCED MENU key)
// MODERN: Space GOCODE MENU, F9 ADVANCED MENU, the wheel up NEXT WEAPON and down NEXT ITEM (NEXT /
// PREVIOUS WEAPON/ITEM: none); kShModernV1: MODERN's earlier form (the wheel: NEXT / PREVIOUS WEAPON/ITEM)
static const int kShModern[SH_KEYS] = { VK_SPACE, 0, 0, VK_F1 + 8, kWheelDown, kWheelUp };
static const int kShModernV1[SH_KEYS] = { VK_SPACE, kWheelUp, kWheelDown, VK_F1 + 8, 0, 0 };
static const int kShClassic[SH_KEYS] = { 0, 0, 0, VK_F1 + 8, 0, 0 };
#define s_goKey s_shKey[SH_GOCODE]

const char* PadInputName(int in) { return in >= 0 && in < IN_ALL ? kInputs[in].name : ""; }
int PadInputCount() { return IN_COUNT; }
void PadDefaultBindings(int* bind, int* lng) { for (int i = 0; i < IN_COUNT; i++) { bind[i] = kDefaults[i]; lng[i] = kLongDefaults[i]; } }
void PadGetBindings(int* bind, int* lng) { for (int i = 0; i < IN_COUNT; i++) { bind[i] = s_bind[i]; lng[i] = s_long[i]; } }
int PadGoCodeKey() { return s_goKey; }
int PadShKey(int i) { return i >= 0 && i < SH_KEYS ? s_shKey[i] : 0; }
bool PadShIsModernV1() { for (int i = 0; i < SH_KEYS; i++) if (s_shKey[i] != kShModernV1[i]) return false; return true; }
void PadShPreset(int preset, int* out) { for (int i = 0; i < SH_KEYS; i++) out[i] = preset == 1 ? kShModern[i] : kShClassic[i]; }

static const char* ActionKey(int id) {
    for (auto& a : kActions) if (a.id == id) return a.key;
    return "None";
}
static int ActionFromKey(const char* k) {
    for (auto& a : kActions) if (_stricmp(a.key, k) == 0) return a.id;
    int n = atoi(k);                            // a number is accepted too
    return n > 0 && n < kActionLimit ? n : 0;
}

static std::string Ini() { return GameDir() + "Sherman.ini"; }

static std::string LongKey(int i) { return std::string(kInputs[i].key) + "Long"; }
static std::string PlanKey(int i) { return std::string("Plan") + kInputs[i].key; }
void PadDefaultPlan(int* plan) { for (int i = 0; i < IN_COUNT; i++) plan[i] = kPlanDefaults[i]; }
void PadGetPlan(int* plan) { for (int i = 0; i < IN_COUNT; i++) plan[i] = s_plan[i]; }
bool PadPlanIsDefault(const int* plan) { for (int i = 0; i < IN_COUNT; i++) if (plan[i] != kPlanDefaults[i]) return false; return true; }
static void PadSaveCustom();
void PadSetPlan(const int* plan, bool save) {
    for (int i = 0; i < IN_COUNT; i++) s_plan[i] = plan[i];
    if (!save) return;
    for (int i = 0; i < IN_COUNT; i++) IniWrite("Gamepad", PlanKey(i).c_str(), s_plan[i] ? ActionKey(s_plan[i]) : "None", Ini().c_str());
    PadSaveCustom();
}
static void PadSaveCustom();
void PadSetBindings(const int* bind, const int* lng, bool save) {
    for (int i = 0; i < IN_COUNT; i++) { s_bind[i] = bind[i]; s_long[i] = lng[i]; }
    if (!save) return;
    for (int i = 0; i < IN_COUNT; i++) {
        IniWrite("Gamepad", kInputs[i].key, ActionKey(s_bind[i]), Ini().c_str());
        IniWrite("Gamepad", LongKey(i).c_str(), s_long[i] ? ActionKey(s_long[i]) : nullptr, Ini().c_str());
    }
    // read back: a Sherman.ini that cannot be written (read-only, or in a protected folder) is reported
    bool ok = true;
    for (int i = 0; i < IN_COUNT && ok; i++) {
        char b[64]; IniString("Gamepad", kInputs[i].key, "", b, sizeof b, Ini().c_str());
        if (ActionFromKey(b) != s_bind[i]) ok = false;
    }
    if (ok) { Log("controllers: bindings saved in %s", Ini().c_str()); PadSaveCustom(); }
    else Log("controllers: the bindings could not be saved in %s (error %lu): is it read-only?", Ini().c_str(), (unsigned long)plat::LastError());
}
// Gamepad presets (REMAP CONTROLS > GAMEPAD): DEFAULT, or CUSTOM (the player's own set, kept in
// Sherman.ini [GamepadCustom] whenever a set other than the defaults is saved)
bool PadIsDefault(const int* bind, const int* lng) {
    for (int i = 0; i < IN_COUNT; i++) if (bind[i] != kDefaults[i] || lng[i] != kLongDefaults[i]) return false;
    return PadPlanIsDefault(s_plan);
}
// whether a CUSTOM preset is kept ([GamepadCustom]; -1: not read yet). DEFAULT deletes it; it
// is known in memory too, so a Sherman.ini that cannot be changed still shows it gone.
static int s_padCustom = -1;
bool PadHasCustom() {
    if (s_padCustom < 0) { char b[64]; IniString("GamepadCustom", kInputs[0].key, "", b, sizeof b, Ini().c_str()); s_padCustom = b[0] != 0; }
    return s_padCustom == 1;
}
void PadClearCustom() {
    std::string ini = Ini();
    for (int i = 0; i < IN_COUNT; i++) {
        IniWrite("GamepadCustom", kInputs[i].key, nullptr, ini.c_str());
        IniWrite("GamepadCustom", LongKey(i).c_str(), nullptr, ini.c_str());
        IniWrite("GamepadCustom", PlanKey(i).c_str(), nullptr, ini.c_str());
    }
    IniWrite("GamepadCustom", nullptr, nullptr, ini.c_str());
    s_padCustom = 0;
    char b[64]; IniString("GamepadCustom", kInputs[0].key, "", b, sizeof b, ini.c_str());
    Log("controllers: CUSTOM preset cleared%s", b[0] ? " (but Sherman.ini could not be changed)" : "");
}
bool PadGetCustom(int* bind, int* lng) {
    if (!PadHasCustom()) return false;
    char b[64];
    IniString("GamepadCustom", kInputs[0].key, "", b, sizeof b, Ini().c_str());
    if (!b[0]) return false;
    for (int i = 0; i < IN_COUNT; i++) {
        IniString("GamepadCustom", kInputs[i].key, "None", b, sizeof b, Ini().c_str()); bind[i] = ActionFromKey(b);
        IniString("GamepadCustom", LongKey(i).c_str(), "", b, sizeof b, Ini().c_str()); lng[i] = b[0] ? ActionFromKey(b) : 0;
    }
    return true;
}
bool PadGetCustomPlan(int* plan) {
    if (!PadHasCustom()) return false;
    char b[64];
    IniString("GamepadCustom", kInputs[0].key, "", b, sizeof b, Ini().c_str());
    if (!b[0]) return false;
    for (int i = 0; i < IN_COUNT; i++) {
        IniString("GamepadCustom", PlanKey(i).c_str(), "\x01", b, sizeof b, Ini().c_str());
        plan[i] = strcmp(b, "\x01") == 0 ? kPlanDefaults[i] : ActionFromKey(b);
    }
    return true;
}
static void PadSaveCustom() {
    if (PadIsDefault(s_bind, s_long)) return;
    s_padCustom = 1;
    for (int i = 0; i < IN_COUNT; i++) IniWrite("GamepadCustom", PlanKey(i).c_str(), s_plan[i] ? ActionKey(s_plan[i]) : "None", Ini().c_str());
    for (int i = 0; i < IN_COUNT; i++) {
        IniWrite("GamepadCustom", kInputs[i].key, ActionKey(s_bind[i]), Ini().c_str());
        IniWrite("GamepadCustom", LongKey(i).c_str(), s_long[i] ? ActionKey(s_long[i]) : nullptr, Ini().c_str());
    }
}
void PadSetShKey(int i, int vk) {
    if (i < 0 || i >= SH_KEYS) return;
    s_shKey[i] = vk;
    IniWrite("Keyboard", kShKeyIni[i], std::to_string(vk).c_str(), Ini().c_str());
    Log("controllers: %s key %d", kShKeyIni[i], vk);
}
void PadSetGoCodeKey(int vk) { PadSetShKey(SH_GOCODE, vk); }

static float s_lookSpeed = 0.315f;                // multiplier
static int s_movement = 0;                      // GAMEPAD MOVEMENT: 0 ALWAYS RUN, 2 ANALOGUE (1, WALK, is gone)
static int s_smoothing = 0;                     // GAMEPAD SMOOTHING: 0 off, 1 low, 2 high
static int s_invertLook = 0;
static int s_enabled = 1;
static int s_rumbleOn = 1;                     // GAMEPAD RUMBLE
static std::string s_testInput;                 // [Debug] PadInput: a file of test commands

static void LoadSettings() {
    std::string ini = Ini();
    char b[64];
    int missing = 0;
    for (int i = 0; i < IN_COUNT; i++) {
        IniString("Gamepad", kInputs[i].key, "\x01", b, sizeof b, ini.c_str());
        if (strcmp(b, "\x01") == 0) { s_bind[i] = kDefaults[i]; missing++; }
        else s_bind[i] = ActionFromKey(b);
        IniString("Gamepad", LongKey(i).c_str(), "", b, sizeof b, ini.c_str());
        s_long[i] = b[0] ? ActionFromKey(b) : 0;
    }
    // [Gamepad] Layout=2: the current controls. A new set, or one still at the old defaults, takes
    // the new ones (once); one the player changed is kept as it is.
    if (IniInt("Gamepad", "Layout", 0, ini.c_str()) < 2) {
        bool old = missing == 0;
        for (int i = 0; i < IN_COUNT && old; i++) if (s_bind[i] != kOldDefaults[i] || s_long[i]) old = false;
        if (old || missing == IN_COUNT) {
            if (old) Log("controllers: the controls were the old defaults: now the current defaults");
            for (int i = 0; i < IN_COUNT; i++) { s_bind[i] = kDefaults[i]; s_long[i] = kLongDefaults[i]; }
        }
        for (int i = 0; i < IN_COUNT; i++) {
            IniWrite("Gamepad", kInputs[i].key, ActionKey(s_bind[i]), ini.c_str());
            IniWrite("Gamepad", LongKey(i).c_str(), s_long[i] ? ActionKey(s_long[i]) : nullptr, ini.c_str());
        }
        IniWrite("Gamepad", "Layout", "2", ini.c_str());
    } else if (missing)
        for (int i = 0; i < IN_COUNT; i++) IniWrite("Gamepad", kInputs[i].key, ActionKey(s_bind[i]), ini.c_str());
    for (int i = 0; i < IN_COUNT; i++) {           // PLANNING (missing: STANDARD)
        IniString("Gamepad", PlanKey(i).c_str(), "\x01", b, sizeof b, ini.c_str());
        s_plan[i] = strcmp(b, "\x01") == 0 ? kPlanDefaults[i] : ActionFromKey(b);
        if (s_plan[i] && (s_plan[i] < 204 || s_plan[i] >= PLAN_FIRST + PLAN_COUNT)) s_plan[i] = 0;
    }
    for (int i = 0; i < SH_KEYS; i++) s_shKey[i] = IniInt("Keyboard", kShKeyIni[i], kShModern[i], ini.c_str());   // (missing: MODERN's)
    auto get = [&](const char* key, const char* def) {
        IniString("Gamepad", key, "\x01", b, sizeof b, ini.c_str());
        if (strcmp(b, "\x01") == 0) { IniWrite("Gamepad", key, def, ini.c_str()); return std::string(def); }
        return std::string(b);
    };
    s_enabled = atoi(get("Enabled", "1").c_str()) != 0;
    s_lookSpeed = (float)atof(get("LookSpeed", "0.315").c_str());
    if (!(s_lookSpeed > 0.05f && s_lookSpeed < 20.0f)) s_lookSpeed = 0.315f;
    s_invertLook = atoi(get("InvertLook", "0").c_str()) != 0;
    {
        std::string m = get("Movement", "Analogue");
        s_movement = _stricmp(m.c_str(), "Analogue") == 0 ? 2 : 0;      // (AlwaysRun; Digital, Run and Walk as well)
    }
    s_smoothing = std::max(0, std::min(2, atoi(get("Smoothing", "1").c_str())));
    s_rumbleOn = atoi(get("Rumble", "1").c_str()) != 0;
    IniString("Debug", "PadInput", "", b, sizeof b, ini.c_str());
    s_testInput = b;
    if (!s_testInput.empty() && s_testInput.find(':') == std::string::npos && s_testInput[0] != '\\') s_testInput = GameDir() + s_testInput;
}
float PadLookSpeed() { return s_lookSpeed; }
void PadSetLookSpeed(float v) {
    s_lookSpeed = v;
    char b[32]; snprintf(b, sizeof b, "%.3f", v);
    IniWrite("Gamepad", "LookSpeed", b, Ini().c_str());
}
int PadMovement() { return s_movement == 2 ? 1 : 0; }      // (as GAMEPAD MOVEMENT lists them: DIGITAL, ANALOGUE)
void PadSetMovement(int v) {
    static const char* n[3] = { "AlwaysRun", "AlwaysRun", "Analogue" };
    s_movement = v == 1 ? 2 : 0;
    IniWrite("Gamepad", "Movement", n[s_movement], Ini().c_str());
}
int PadSmoothing() { return s_smoothing; }
void PadSetSmoothing(int v) {
    s_smoothing = v < 0 || v > 2 ? 0 : v;
    IniWrite("Gamepad", "Smoothing", std::to_string(s_smoothing).c_str(), Ini().c_str());
}
int PadInvertLook() { return s_invertLook; }
void PadSetInvertLook(int v) {
    s_invertLook = v ? 1 : 0;
    IniWrite("Gamepad", "InvertLook", s_invertLook ? "1" : "0", Ini().c_str());
}

// ------------------------------------------------------------------ the game's input objects
// [0x8aebdc] is the game's application object; its +0xc is the input object (the event being
// delivered: key code at +0xc) whose +4 is the interface object that receives input.
// (gameaddrs.h; Rainbow Six's:) app 0x8aebdc; deliverFn 0x40f670: input object, deliver (type, a, b)
// to the receiver; gameViewVtbl 0x845d08: the mission's view (receives input during play);
// remapVtbl 0x845c98: the REMAP CONTROLS screen; titleVtbl 0x8456a8: the title screen (Esc quits)
static const uint8_t kPadKey = 0xF0;            // a key code the keyboard and mouse never produce

static uint8_t* InputObject() {
    uint8_t* app = *(uint8_t**)(uintptr_t)g_game->app;
    return app ? *(uint8_t**)(app + 0xc) : nullptr;
}
static uint8_t* Receiver() {
    uint8_t* in = InputObject();
    return in ? *(uint8_t**)(in + 4) : nullptr;
}
static uint32_t Vtbl(const uint8_t* o) { return o ? *(const uint32_t*)o : 0; }

// interface objects: +4 parent, +8 width, +0xc height, +0x10/+0x14 position in the parent,
// +0x1c shown, +0x20 number of child slots, +0x24 the child slots
struct UiNode { uint8_t* obj; RECT r; };
static bool Readable(const void* p, size_t n) {
    return p && plat::MemAccessible(p, n, plat::MemRead);
}
static void Walk(uint8_t* o, int ox, int oy, int depth, bool isRoot, std::vector<UiNode>& out) {
    if (depth > 12 || !Readable(o, 0x28)) return;
    int x = ox, y = oy;
    if (!isRoot) { x += *(int*)(o + 0x10); y += *(int*)(o + 0x14); }
    UiNode n; n.obj = o; n.r = { x, y, x + *(int*)(o + 8), y + *(int*)(o + 0xc) };
    out.push_back(n);
    int cnt = *(int*)(o + 0x20);
    uint8_t** kids = *(uint8_t***)(o + 0x24);
    if (cnt <= 0 || cnt > 256 || !Readable(kids, cnt * 4)) return;
    for (int i = 0; i < cnt; i++) {
        uint8_t* k = kids[i];
        if (!k || !Readable(k, 0x28) || !*(k + 0x1c)) continue;      // empty slot or hidden
        Walk(k, x, y, depth + 1, false, out);
    }
}
static std::vector<UiNode> UiTree() {
    std::vector<UiNode> v;
    uint8_t* root = Receiver();
    if (root) Walk(root, 0, 0, 0, true, v);
    return v;
}
// the REMAP CONTROLS screen while it shows (nullptr otherwise)
uint8_t* GameRemapScreen() {
    for (auto& n : UiTree()) if (Vtbl(n.obj) == g_game->remapVtbl) return n.obj;
    return nullptr;
}
bool GameInMission() { return Vtbl(Receiver()) == g_game->gameViewVtbl; }
// A dialog of one button over a mission's view that the game gives no pointer and no mouse (a
// multiplayer game's "The connection to the game server was lost", OK): Sherman draws the pointer
// for it, and a click on its button (or A) presses it as Enter does (input.cpp). Its button, in
// game pixels, while it shows.
static RECT s_soloBtn; static bool s_solo = false;
static bool Pressable(uint32_t vt);
void InputPointer(double& gx, double& gy);
static void WatchSoloDialog() {
    bool solo = false; RECT btn = {};
    if (g_rend.MissionViewShown() && !GameInMission() && Receiver() && !g_rend.GamePointerByGame()) {
        int buttons = 0;
        for (auto& n : UiTree()) if (Pressable(Vtbl(n.obj))) { buttons++; btn = n.r; }
        solo = buttons == 1;
    }
    if (solo != s_solo) {
        s_solo = solo; s_soloBtn = btn;
        if (solo) Log("dialog: one button over the mission's view, at %ld,%ld size %ldx%ld: the pointer drawn by Sherman, a click on the button is Enter", btn.left, btn.top, btn.right - btn.left, btn.bottom - btn.top);
    }
    if (solo) { s_soloBtn = btn; void InputReleasePointer(); InputReleasePointer(); }   // (the pointer is the player's while it shows)
    double px, py; InputPointer(px, py);
    g_rend.ForcePointer(solo, (int)floor(px + 0.5), (int)floor(py + 0.5));
}
bool PadSoloDialog() { return s_solo; }
bool PadSoloDialogButton(double gx, double gy) {
    return s_solo && gx >= s_soloBtn.left && gx < s_soloBtn.right && gy >= s_soloBtn.top && gy < s_soloBtn.bottom;
}
bool GameInPlanning() { return Vtbl(Receiver()) == g_game->planningVtbl; }


// The classes of the game's interface objects that are pressed with the pointer
// (vtables; learned from the menus, see LogUiTree)
static bool Pressable(uint32_t vt) {
    return vt == g_game->buttonVtbl;     // a button
}

// Text boxes on the Steam Deck (only a campaign's name and SAVE PLAN's: see KeyboardBox): Steam's
// on-screen keyboard opens when the box appears, and again when the box is pressed after the keyboard was
// put away. While it is open A and B are the keyboard's (see PadFrame); B or the keyboard's Enter
// put it away (Steam closes it on them). It is closed when the box has been gone for half a
// second (not for the moments the game's focus moves). The game types into a box only once it
// has been clicked: a box that opened the keyboard by appearing is clicked at its end first, as a
// player would, so that what is typed goes into it.
bool InputScreenKeyboard(bool show, double gx, double gy, double gw, double gh);
static std::atomic<bool> s_boxClick{ false };
static bool s_kbOpen = false;
// LOAD PLAN (on the planning screen, at 527,425 size 93x14 in both games) shows the same box as
// SAVE PLAN, but there a plan is picked from the list: the keyboard is not opened for it
static std::atomic<DWORD> s_loadPlanAt{ 0 };
void PadNoteClick() {                            // (input.cpp: a click, from the mouse, the touch screen or A)
    s_boxClick = true;
    if (g_game && GameInPlanning()) {
        double px, py; InputPointer(px, py);
        if (px >= 527 && px < 620 && py >= 425 && py < 439) s_loadPlanAt = plat::TickCount() | 1;
    }
}
void PadNoteEnter() { if (s_kbOpen) { s_kbOpen = false; Log("text box: Enter (the keyboard is put away)"); } }
static bool AbsRect(uint8_t* o, RECT& r) {
    if (!Readable(o, 0x28)) return false;
    int x = 0, y = 0;
    for (uint8_t* p = o; p && Readable(p, 0x28); p = *(uint8_t**)(p + 4)) {
        if (!*(uint8_t**)(p + 4)) break;                 // (the screen itself: at 0,0)
        x += *(int*)(p + 0x10); y += *(int*)(p + 0x14);
    }
    r = { x, y, x + *(int*)(o + 8), y + *(int*)(o + 0xc) };
    return true;
}
// the dialog on screen loads (LOAD PLAN's: the same dialog as SAVE PLAN's, with a LOAD button in
// place of SAVE): its buttons' labels (a button's label is at +0x64), in the game's languages
static bool LoadDialog() {
    static const char* const kLoad[] = { "LOAD", "CHARGER", "LADEN", "CARICA", "CARGAR", nullptr };
    std::string seen;
    bool load = false;
    for (auto& n : UiTree()) {
        if (Vtbl(n.obj) != g_game->buttonVtbl || !Readable(n.obj, 0x68)) continue;
        const char* l = (const char*)(uintptr_t)*(const uint32_t*)(n.obj + 0x64);
        if (!l || !Readable(l, 1)) continue;
        char b[24]; size_t k = 0;
        while (k + 1 < sizeof b && Readable(l + k, 1) && l[k] >= 32 && l[k] < 127) { b[k] = l[k]; k++; }
        b[k] = 0;
        if (!k) continue;
        if (!seen.empty()) seen += ", ";
        seen += b;
        for (int q = 0; kLoad[q]; q++) if (!_stricmp(b, kLoad[q])) load = true;
    }
    static int logged = 0;
    if (logged++ < 20) Log("text box: in a dialog with the buttons %s", seen.empty() ? "(none)" : seen.c_str());
    return load;
}

// Steam's keyboard opens for two boxes only: a campaign's name (NEW CAMPAIGN, BRANCH CAMPAIGN)
// and SAVE PLAN's. Every other box (the multiplayer screens' address, port, name and chat, LOAD
// PLAN's) is typed into with a keyboard, or Steam's opened by hand.
static bool KeyboardBox(const RECT& r, bool loadPlan) {
    if (GameInPlanning()) return !loadPlan;
    // the campaign's name: the Single Player screen's box at 179,108, 178x19 (the multiplayer
    // boxes are elsewhere: an address at 238,258, a name at 431,107, chat at 27,441)
    return std::abs(r.left - 179) <= 4 && std::abs(r.top - 108) <= 4 && std::abs((r.right - r.left) - 178) <= 8;
}
static void TextBoxKeyboard(bool pressed) {
    static DWORD at = 0, goneSince = 0, clickAt = 0;
    static int clickStage = 0;                   // 1: to be clicked (once the box is up), 2: the pointer there, 3: the button down
    static RECT clickR;
    static uint8_t* shownFor = nullptr;
    DWORD now = plat::TickCount();
    // (the click comes a moment after the box appears, for the game to take it, and its button is
    // let go a little later: the game looks at the button once a frame)
    if (clickStage && !shownFor) { if (clickStage == 3) InputClick(false); clickStage = 0; }
    if (clickStage == 1 && now - clickAt >= 250) {          // the pointer to the box's end
        InputSetPointer(clickR.right - 4, clickR.top + std::min<LONG>(8, (clickR.bottom - clickR.top) / 2));
        clickStage = 2; clickAt = now; return;
    }
    if (clickStage == 2 && now - clickAt >= 150) {          // (the game has seen the pointer there) pressed
        InputClick(true); clickStage = 3; clickAt = now; return;
    }
    if (clickStage == 3 && now - clickAt >= 100) {          // and let go
        InputClick(false); clickStage = 0;
        Log("text box: clicked at its end, for the game to type into it");
        return;
    }
    if (clickStage) return;
    if (!pressed && now - at < 100) return;
    at = now;
    if (!g_game || !g_game->editVtbl) return;
    uint8_t* rec = Receiver();
    uint8_t* found = nullptr;
    if (Vtbl(rec) == g_game->editVtbl) found = rec;
    else if (rec && Vtbl(rec) != g_game->gameViewVtbl)
        for (auto& n : UiTree()) if (Vtbl(n.obj) == g_game->editVtbl) { found = n.obj; break; }
    // a mission's chat (Enter): no keyboard of Steam's over the game while it is open (it is closed
    // if it was up), and no click into it (a click in a mission is the game's)
    bool missionChat = found && g_rend.MissionViewShown();
    if (missionChat) {
        static uint8_t* logged = nullptr;
        if (logged != found) { logged = found; Log("text box: a mission's chat (no on-screen keyboard)"); }
        found = nullptr;
    }
    if (!found) {
        if (!shownFor) return;
        if (!goneSince) goneSince = now ? now : 1;
        if (now - goneSince < 500) return;
        shownFor = nullptr; goneSince = 0;
        if (s_kbOpen) { s_kbOpen = false; InputScreenKeyboard(false, 0, 0, 0, 0); }
        static int n = 0; if (n++ < 30) Log("text box: gone (on-screen keyboard put away)");
        return;
    }
    goneSince = 0;
    RECT r; if (!AbsRect(found, r)) return;
    bool show = false;
    static bool allowed = false;                 // (this box is one of the two the keyboard is for)
    if (found != shownFor) {                                                 // a new box
        shownFor = found;
        DWORD lp = s_loadPlanAt.exchange(0);
        bool loadPlan = (lp && now - lp < 2000) || LoadDialog();
        allowed = KeyboardBox(r, loadPlan);
        show = !s_kbOpen && allowed;
        static int n = 0;
        if (!allowed && n++ < 30) Log("text box at %ld,%ld size %ldx%ld: %s (no on-screen keyboard)", r.left, r.top, r.right - r.left, r.bottom - r.top,
                                      loadPlan ? "LOAD PLAN's" : "not a campaign's name or SAVE PLAN's");
    }
    else if (pressed && !s_kbOpen && allowed) {                              // the box pressed, the keyboard put away
        double px, py; InputPointer(px, py);
        show = px >= r.left && px < r.right && py >= r.top && py < r.bottom;
    }
    if (show && InputScreenKeyboard(true, r.left, r.top, r.right - r.left, r.bottom - r.top)) {
        s_kbOpen = true;
        double px, py; InputPointer(px, py);
        bool clickedIn = pressed && px >= r.left && px < r.right && py >= r.top && py < r.bottom;
        if (!clickedIn) {
            // the game types into a box only once it has been clicked: clicked at its end, as a
            // player would (the box's first line: the size the game gives may take in a list below it)
            clickR = r; clickStage = 1; clickAt = now;
        }
        static int n = 0; if (n++ < 30) Log("text box at %ld,%ld size %ldx%ld%s (on-screen keyboard)", r.left, r.top, r.right - r.left, r.bottom - r.top, pressed ? ", pressed" : "");
    }
}

// [Debug] LogUi=1: the receiver's tree is logged whenever it changes (to learn the classes)
static int s_logUi = 0;
static void LogUiTree() {
    static std::string last;
    auto t = UiTree();
    std::string s;
    char b[96];
    for (auto& n : t) { snprintf(b, sizeof b, "%08x %ld,%ld %ldx%ld; ", Vtbl(n.obj), n.r.left, n.r.top, n.r.right - n.r.left, n.r.bottom - n.r.top); s += b; }
    if (s == last) return;
    last = s;
    Log("ui: %d objects", (int)t.size());
    for (auto& n : t) Log("ui:   %08x at %ld,%ld size %ldx%ld", Vtbl(n.obj), n.r.left, n.r.top, n.r.right - n.r.left, n.r.bottom - n.r.top);
}

// ------------------------------------------------------------------ the key table
static int s_injAction = 0;
static const int* s_keyTable = nullptr;          // the game's key table (key code -> action), once seen
void PadNoteKeyAction(int a, bool down);
static int __fastcall MapKeyDown(uint8_t* self, void*, uint32_t key) {
    key &= 0xff;
    s_keyTable = (const int*)(self + 4);
    void KeyNoteTable(uint8_t* obj); KeyNoteTable(self);
    int a = key == kPadKey ? s_injAction : ((int*)(self + 4))[key];
    if (a < 0 || a >= 0x100) a = 0;
    int* cnt = (int*)(self + 0x404);
    int c = cnt[a]; cnt[a] = c + 1;
    if (key != kPadKey && a > 0 && c == 0) PadNoteKeyAction(a, true);   // (a key's own press, not its repeats)
    return c > 0 ? 0 : a;
}
static int __fastcall MapKeyUp(uint8_t* self, void*, uint32_t key) {
    key &= 0xff;
    int a = key == kPadKey ? s_injAction : ((int*)(self + 4))[key];
    if (a < 0 || a >= 0x100) a = 0;
    int* cnt = (int*)(self + 0x404);
    if (--cnt[a] < 0) cnt[a] = 0;
    return cnt[a] > 0 ? 0 : a;
}

// an action pressed (down) or let go, delivered as the game delivers a key (game thread)
void GameInjectAction(int action, bool down) {
    uint8_t* in = InputObject();
    if (!in || !*(uint8_t**)(in + 4) || action <= 0 || action >= kActionLimit) return;
    uint8_t saved = in[0xc];
    in[0xc] = kPadKey; s_injAction = action;
    ((void (__attribute__((thiscall))*)(void*, int, int, int))(uintptr_t)g_game->deliverFn)(in, down ? 2 : 3, 0, 0);
    s_injAction = 0; in[0xc] = saved;
}

static bool s_hooked = false;
void InstallGamepadHooks() {
    static const uint8_t kd[8] = { 0x8B, 0x44, 0x24, 0x04, 0x56, 0x25, 0xFF, 0x00 };   // mov eax,[esp+4]; push esi; and eax,0xff
    static const uint8_t ku[8] = { 0x8B, 0x44, 0x24, 0x04, 0x25, 0xFF, 0x00, 0x00 };   // mov eax,[esp+4]; and eax,0xff
    if (memcmp((void*)(uintptr_t)g_game->keyDownFn, kd, 8) != 0 || memcmp((void*)(uintptr_t)g_game->keyUpFn, ku, 8) != 0) {
        Log("controllers: the game's key table functions are not as expected; controllers are not available in missions");
    } else {
        WriteJump(g_game->keyDownFn, (void*)MapKeyDown);
        WriteJump(g_game->keyUpFn, (void*)MapKeyUp);
        s_hooked = true;
    }
    void InstallRemapHook(); InstallRemapHook();
    LoadSettings();
    s_logUi = IniInt("Debug", "LogUi", 0, Ini().c_str());
}

// ------------------------------------------------------------------ reading the controllers
struct Pad { bool connected = false; bool held[IN_ALL] = {}; float lx = 0, ly = 0, rx = 0, ry = 0; };

// test input: lines "down X", "up X", "tap X", "axis LX 0.5" (LX LY RX RY LT RT) in a file that
// Sherman reads and deletes
static plat::PadState s_test;
static std::vector<std::pair<DWORD, std::string>> s_testLater;
static uint16_t TestButton(const std::string& n) {
    static const struct { const char* n; uint16_t b; } t[] = {
        { "A", plat::PadA }, { "B", plat::PadB }, { "X", plat::PadX }, { "Y", plat::PadY }, { "LB", plat::PadLB }, { "RB", plat::PadRB },
        { "BACK", plat::PadBack }, { "START", plat::PadStart }, { "LS", plat::PadLS }, { "RS", plat::PadRS },
        { "UP", plat::PadUp }, { "DOWN", plat::PadDown }, { "LEFT", plat::PadLeft }, { "RIGHT", plat::PadRight } };
    for (auto& e : t) if (_stricmp(e.n, n.c_str()) == 0) return e.b;
    return 0;
}
static void TestCommand(const std::string& line) {
    char cmd[16] = {}, arg[16] = {}; float v = 0;
    int n = sscanf(line.c_str(), "%15s %15s %f", cmd, arg, &v);
    if (n < 2) return;
    std::string c = cmd, a = arg;
    if (c == "axis" && n == 3) {
        if (a == "LX") s_test.lx = v; else if (a == "LY") s_test.ly = v; else if (a == "RX") s_test.rx = v;
        else if (a == "RY") s_test.ry = v; else if (a == "LT") s_test.lt = v; else if (a == "RT") s_test.rt = v;
    } else if (c == "down") s_test.buttons |= TestButton(a);
    else if (c == "up") s_test.buttons &= ~TestButton(a);
    else if (c == "tap") { s_test.buttons |= TestButton(a); s_testLater.push_back({ plat::TickCount() + 80, "up " + a }); }
    else if (c == "mouse" && n == 3) {            // "mouse DX DY": the mouse's own movement (raw), as if from the mouse
        void InputTestMouse(int dx, int dy); int dx = atoi(arg), dy = (int)v; InputTestMouse(dx, dy);
    }
    Log("controllers: test input %s", line.c_str());
}
static void ReadTestInput() {
    DWORD now = plat::TickCount();
    for (size_t i = 0; i < s_testLater.size();) {
        if ((int)(now - s_testLater[i].first) >= 0) { std::string l = s_testLater[i].second; s_testLater.erase(s_testLater.begin() + i); TestCommand(l); }
        else i++;
    }
    FILE* f = plat::StdioOpen(s_testInput, "rb");
    if (!f) return;
    char line[128];
    std::vector<std::string> lines;
    while (fgets(line, sizeof line, f)) {
        std::string l = line;
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty()) lines.push_back(l);
    }
    fclose(f);
    { uint32_t e; plat::Remove(s_testInput, e); }   // (the platform's own: the path is the game's, Z:\... on Linux)
    for (auto& l : lines) TestCommand(l);
}

static bool s_slotUsed[plat::kPadSlots];        // controllers read this frame
static void ReadPads(Pad& p) {
    plat::PadState all;
    bool any = false;
    auto merge = [&](const plat::PadState& s) {
        any = true;
        all.buttons |= s.buttons;
        auto big = [](float a, float b) { return fabsf(b) > fabsf(a) ? b : a; };
        all.lx = big(all.lx, s.lx); all.ly = big(all.ly, s.ly); all.rx = big(all.rx, s.rx); all.ry = big(all.ry, s.ry);
        all.lt = std::max(all.lt, s.lt); all.rt = std::max(all.rt, s.rt);
    };
    if (!s_testInput.empty()) { ReadTestInput(); if (!plat::PadTestFeed(s_test)) merge(s_test); }
    for (int i = 0; i < plat::kPadSlots; i++) {
        plat::PadState s;
        s_slotUsed[i] = plat::PadRead(i, s);
        if (s_slotUsed[i]) merge(s);
    }
    p = Pad();
    p.connected = any;
    if (!any) return;
    const uint16_t b = all.buttons;
    {   // ([Debug] SoundLog=1: both sticks clicked together put a marker in the sound log)
        static bool both = false;
        bool now = (b & plat::PadLS) && (b & plat::PadRS);
        if (now && !both) { void SoundLogMark(); SoundLogMark(); }
        both = now;
    }
    static const struct { int in; uint16_t bit; } bits[] = {
        { IN_A, plat::PadA }, { IN_B, plat::PadB }, { IN_X, plat::PadX }, { IN_Y, plat::PadY },
        { IN_LB, plat::PadLB }, { IN_RB, plat::PadRB }, { IN_BACK, plat::PadBack }, { IN_START, plat::PadStart },
        { IN_LS, plat::PadLS }, { IN_RS, plat::PadRS }, { IN_DUP, plat::PadUp }, { IN_DDOWN, plat::PadDown },
        { IN_DLEFT, plat::PadLeft }, { IN_DRIGHT, plat::PadRight } };
    for (auto& e : bits) p.held[e.in] = (b & e.bit) != 0;
    p.lx = all.lx; p.ly = all.ly; p.rx = all.rx; p.ry = all.ry;
    // triggers and stick directions as buttons, with a margin so they don't flicker
    static bool lt = false, rt = false, su = false, sd = false, sl = false, sr = false;
    auto hyst = [](bool& st, float v) { if (st) { if (v < 0.35f) st = false; } else if (v > 0.55f) st = true; return st; };
    p.held[IN_LT] = hyst(lt, all.lt); p.held[IN_RT] = hyst(rt, all.rt);
    // the left stick's directions: with ANALOGUE movement a light push already moves
    float on = s_movement == 2 ? 0.30f : 0.55f, off = s_movement == 2 ? 0.20f : 0.35f;
    auto hystS = [on, off](bool& st, float v) { if (st) { if (v < off) st = false; } else if (v > on) st = true; return st; };
    p.held[IN_LSUP] = hystS(su, all.ly); p.held[IN_LSDOWN] = hystS(sd, -all.ly);
    p.held[IN_LSLEFT] = hystS(sl, -all.lx); p.held[IN_LSRIGHT] = hystS(sr, all.lx);
}

// ------------------------------------------------------------------ what the controller does
static Pad s_pad, s_prev;
static DWORD s_lastPoll = 0;
static uint64_t s_lastMicros = 0;
static bool s_padUsed = false;                  // the controller was used more recently than the keyboard/mouse
static int s_heldAction[IN_ALL];                // in a mission: the action each held input pressed
static bool s_clickHeld = false;
static int s_navDir = -1; static DWORD s_navNext = 0;
static double s_lookFX = 0, s_lookFY = 0;

bool PadLastUsed() { return s_padUsed; }
void PadNoteKeyboardMouse() { s_padUsed = false; }

static int s_paceAction = 0;                    // Run or Shuffle held for the left stick (GAMEPAD MOVEMENT)
static void ActionUp(int in);
static bool s_longWait[IN_ALL];                 // pressed, with a long-press binding: not yet known which
static DWORD s_pressT[IN_ALL];
static const DWORD kLongPress = 450;            // ms held: a long press
static std::vector<std::pair<DWORD, int>> s_tapUps;   // actions tapped: let go at these times
static bool s_startEsc = false;          // START pressed in a mission: Esc down until START is let go
static void ReleaseMission() {
    if (s_paceAction) { GameInjectAction(s_paceAction, false); s_paceAction = 0; }
    for (int i = 0; i < IN_ALL; i++) { s_longWait[i] = false; if (s_heldAction[i]) ActionUp(i); }
    for (auto& t : s_tapUps) GameInjectAction(t.second, false);
    s_tapUps.clear();
}
static void ReleaseMenu() {
    if (s_clickHeld) { s_clickHeld = false; InputClick(false); }
    s_navDir = -1;
}

static float DeadZone(float v, float dz) {
    float a = fabsf(v);
    if (a <= dz) return 0;
    float k = (a - dz) / (1 - dz);
    if (k > 1) k = 1;
    return v < 0 ? -k : k;
}

// the pointer from button to button: the nearest button whose centre lies that way
static void Navigate(int dir) {
    std::vector<RECT> targets;
    bool only = false;
    MenuNavTargets(targets, only);
    size_t own = targets.size();
    if (!only)
        for (auto& n : UiTree()) {
            if (!Pressable(Vtbl(n.obj)) || n.r.right - n.r.left <= 2 || n.r.bottom - n.r.top <= 2) continue;
            bool covered = false;           // under one of Sherman's own (its resolution box)
            for (size_t i = 0; i < own && !covered; i++)
                covered = n.r.left >= targets[i].left && n.r.right <= targets[i].right && n.r.top >= targets[i].top && n.r.bottom <= targets[i].bottom;
            if (!covered) targets.push_back(n.r);
        }
    double px, py; InputPointer(px, py);
    if (targets.empty()) return;
    // where the pointer is now: the button it is on, if any (else just that point)
    RECT c = { (LONG)px, (LONG)py, (LONG)px + 1, (LONG)py + 1 };
    int cur = -1;
    for (size_t i = 0; i < targets.size(); i++) {
        const RECT& r = targets[i];
        if (px >= r.left && px < r.right && py >= r.top && py < r.bottom) { cur = (int)i; c = r; break; }
    }
    double cx = (c.left + c.right) / 2.0, cy = (c.top + c.bottom) / 2.0;
    // the nearest button that way, measured between their edges; one level with this one (or in
    // the same column) is nearer than one off to the side
    int best = -1; double bestCost = 1e18;
    for (size_t i = 0; i < targets.size(); i++) {
        if ((int)i == cur) continue;
        const RECT& r = targets[i];
        double tx = (r.left + r.right) / 2.0, ty = (r.top + r.bottom) / 2.0;
        double along, across;
        switch (dir) {
        case 0:  if (ty >= cy - 1) continue; along = c.top - r.bottom; break;
        case 1:  if (ty <= cy + 1) continue; along = r.top - c.bottom; break;
        case 2:  if (tx >= cx - 1) continue; along = c.left - r.right; break;
        default: if (tx <= cx + 1) continue; along = r.left - c.right; break;
        }
        if (dir <= 1) across = std::max(r.left, c.left) - std::min(r.right, c.right);
        else across = std::max(r.top, c.top) - std::min(r.bottom, c.bottom);
        along = std::max(0.0, along); across = std::max(0.0, across);
        double cost = along + across * 3.0 + hypot(tx - cx, ty - cy) * 0.01;
        if (cost < bestCost) { bestCost = cost; best = (int)i; }
    }
    if (best < 0 && cur < 0)                    // nothing that way and not on a button: the nearest one
        for (size_t i = 0; i < targets.size(); i++) {
            const RECT& r = targets[i];
            double d = hypot((r.left + r.right) / 2.0 - px, (r.top + r.bottom) / 2.0 - py);
            if (d < bestCost) { bestCost = d; best = (int)i; }
        }
    if (best < 0) return;
    const RECT& r = targets[best];
    // on the button's right edge, half-way down: the arrow points at the button, beside its label
    double x = r.right - 1, y = (r.top + r.bottom) / 2.0;
    if (r.right - r.left < 8) x = (r.left + r.right) / 2.0;
    InputSetPointer(x, y);
}

bool MenuNavScroll(int dir, double px, double py);
static void NavigateOrScroll(int dir) {
    double px, py; InputPointer(px, py);
    if (!MenuNavScroll(dir, px, py)) Navigate(dir);
}

// The Multiplayer screen's M PLAYER button started the Mplayer.com client (mplaynow.exe), a
// service long gone; pressing it only closed the game. It is hidden (not drawn, not pressable):
// the fifth button of the screen's left column (24,211 133x24), and the screen redrawn.
// The screen draws its first picture before this runs from PadFrame, so the flip that would
// show that picture asks first (PadHideBeforeFlip): the button is hidden there and the picture
// held back until the screen has been redrawn without it.
static bool s_mpRedrawDue = false;
static uint8_t* MplayerButton(uint8_t* root) {
    if (Vtbl(root) != g_game->multiplayerVtbl || !Readable(root, 0x28)) return nullptr;
    int cnt = *(int*)(root + 0x20);
    uint8_t** kids = *(uint8_t***)(root + 0x24);
    if (cnt <= 0 || cnt > 256 || !Readable(kids, cnt * 4)) return nullptr;
    for (int i = 0; i < cnt; i++) {
        uint8_t* k = kids[i];
        if (!k || !Readable(k, 0x28) || Vtbl(k) != g_game->buttonVtbl || !k[0x1c]) continue;
        if (*(int*)(k + 0x10) == 24 && *(int*)(k + 0x14) == 211 && *(int*)(k + 8) == 133 && *(int*)(k + 0xc) == 24) return k;
    }
    return nullptr;
}
// (ddraw.cpp, a flip, before the picture is shown) true: don't show this picture
bool PadHideBeforeFlip() {
    static int held = 0;
    uint8_t* root = Receiver();
    if (uint8_t* k = MplayerButton(root)) { k[0x1c] = 0; s_mpRedrawDue = true; held = 0; }
    if (!s_mpRedrawDue || Vtbl(root) != g_game->multiplayerVtbl) { s_mpRedrawDue = false; return false; }
    return ++held <= 4;                         // (at most a few pictures: never stuck)
}
static void HideDefunctButtons() {
    uint8_t* root = Receiver();
    if (Vtbl(root) != g_game->multiplayerVtbl || !Readable(root, 0x28)) return;
    if (s_mpRedrawDue) {                        // (hidden at the flip: the redraw is due)
        s_mpRedrawDue = false;
        typedef void (__fastcall* RedrawFn)(uint8_t* self, void*);
        ((RedrawFn)(*(uint32_t**)root)[0x28 / 4])(root, nullptr);
        static bool logged = false;
        if (!logged) { logged = true; Log("menu: the Multiplayer screen's M PLAYER button (Mplayer.com, defunct) is hidden"); }
        return;
    }
    int cnt = *(int*)(root + 0x20);
    uint8_t** kids = *(uint8_t***)(root + 0x24);
    if (cnt <= 0 || cnt > 256 || !Readable(kids, cnt * 4)) return;
    for (int i = 0; i < cnt; i++) {
        uint8_t* k = kids[i];
        if (!k || !Readable(k, 0x28) || Vtbl(k) != g_game->buttonVtbl || !k[0x1c]) continue;
        if (*(int*)(k + 0x10) == 24 && *(int*)(k + 0x14) == 211 && *(int*)(k + 8) == 133 && *(int*)(k + 0xc) == 24) {
            k[0x1c] = 0;
            // the screen keeps its last picture until asked to redraw (it redrew only after
            // another click): ask, as the game does itself (the screen's redraw method, 0x62eee0)
            typedef void (__fastcall* RedrawFn)(uint8_t* self, void*);
            ((RedrawFn)(*(uint32_t**)root)[0x28 / 4])(root, nullptr);
            static bool logged = false;
            if (!logged) { logged = true; Log("menu: the Multiplayer screen's M PLAYER button (Mplayer.com, defunct) is hidden"); }
        }
    }
}

static bool Pressed(int in) { return s_pad.held[in] && !s_prev.held[in]; }
static bool Released(int in) { return !s_pad.held[in] && s_prev.held[in]; }

// ------------------------------------------------------------------ rumble
// The controller rumbles with the player's own gunshots (sounds of a weapon firing within 1.5 m),
// explosions (stronger the nearer, up to 40 m away), being hit (a wounded sound within 1.5 m) and,
// softly, footsteps in water (dsound.cpp tells which sound plays where). [Gamepad] Rumble=0 (or
// ADVANCED > CONTROLS > GAMEPAD RUMBLE) turns it off.
static std::mutex s_rumbleMx;
struct RumbleEv { DWORD t0, len; float low, high; };
static std::vector<RumbleEv> s_rumble;
void PadRumbleSound(int kind, float metres) {
    if (!s_rumbleOn || !s_padUsed) return;
    RumbleEv e = { plat::TickCount(), 0, 0, 0 };
    switch (kind) {
    case 1: if (metres > 1.5f) return; e.len = 110; e.low = 0.30f; e.high = 0.75f; break;                    // own gunshot
    case 2: { if (metres > 40.0f) return;                                                                      // explosion
              float k = metres <= 5 ? 1.0f : 1.0f - (metres - 5) / 35.0f;
              e.len = (DWORD)(250 + 350 * k); e.low = 1.0f * k; e.high = 0.55f * k; break; }
    case 3: if (metres > 1.5f) return; e.len = 280; e.low = 0.85f; e.high = 0.35f; break;                     // hit
    case 4: if (metres > 1.5f) return; e.len = 160; e.low = 0.16f; e.high = 0.0f; break;                      // water underfoot
    default: return;
    }
    if (g_cfg.logLevel >= 2) Log("controllers: rumble %d at %.1f m", kind, metres);
    std::lock_guard<std::mutex> l(s_rumbleMx);
    if (s_rumble.size() < 32) s_rumble.push_back(e);
}
int PadRumble() { return s_rumbleOn; }
void PadSetRumble(int v) { s_rumbleOn = v ? 1 : 0; IniWrite("Gamepad", "Rumble", s_rumbleOn ? "1" : "0", Ini().c_str()); }
// the motors, every frame: the strongest of the rumbles going, each fading out over its time;
// nothing outside a mission, while the game is paused or not in front
static void UpdateRumble(DWORD now, bool allowed) {
    float low = 0, high = 0;
    {
        std::lock_guard<std::mutex> l(s_rumbleMx);
        for (size_t i = 0; i < s_rumble.size();) {
            const RumbleEv& e = s_rumble[i];
            DWORD age = now - e.t0;
            if (age >= e.len) { s_rumble.erase(s_rumble.begin() + i); continue; }
            float f = 1.0f - (float)age / e.len;
            low = std::max(low, e.low * f); high = std::max(high, e.high * f);
            i++;
        }
        if (!allowed) { s_rumble.clear(); low = high = 0; }
    }
    static float lastLow = -1, lastHigh = -1;
    if (fabsf(low - lastLow) < 0.02f && fabsf(high - lastHigh) < 0.02f && !(low == 0 && lastLow != 0) && !(high == 0 && lastHigh != 0)) return;
    lastLow = low; lastHigh = high;
    for (int i = 0; i < plat::kPadSlots; i++) if (s_slotUsed[i]) plat::PadVibrate(i, low, high);
}

// ------------------------------------------------------------------ actions with something of Sherman's in them
void GameClockPause(bool pause);
int MenuGoCodeHit(double lx, double ly);        // menu.cpp: the GOCODE MENU item at a point of the menu (game pixels), or -1
bool RendGoCodeRect(float r[4]);                // the GOCODE MENU on screen, as fractions of it (false: not shown)

static bool s_mapFull = false;                  // the full-screen map is up (its toggle was pressed)
bool PadMapFullscreen() { return s_mapFull && GameInMission(); }
static int s_weapon = 0;                        // the weapon or item chosen last (0-3: slots 1-4)
static int s_lastWeapon = 0, s_lastItem = 2;     // the weapon (0-1) and the item (2-3) chosen last (NEXT WEAPON, NEXT ITEM)
static void NoteSlot(int slot) { s_weapon = slot; if (slot < 2) s_lastWeapon = slot; else s_lastItem = slot;  }
static void NoteGameAction(int a) {             // an action the player gave (controller or keyboard)
    if (a == 25) s_mapFull = !s_mapFull;
    if (a >= 18 && a <= 21) NoteSlot(a - 18);
}
void PadNoteKeyAction(int a, bool down) { if (down) NoteGameAction(a); }   // (the game's key table)
void PadMissionStarted() { s_mapFull = false; s_weapon = 0; s_lastWeapon = 0; s_lastItem = 2; }

static void GoCodeTrigger(bool down, int in);
bool GfxMenuOpen(); bool GfxMenuAllowed(); void GfxMenuToggle(); void GfxMenuNav(int what);   // menu.cpp: the in-game advanced menu
static void SelectSlot(int slot) {               // (as the game's own key for it, tapped)
    NoteSlot(slot);
    GameInjectAction(18 + slot, true);
    s_tapUps.push_back({ plat::TickCount() + 60, 18 + slot });
}
// NEXT / PREVIOUS WEAPON/ITEM: every slot in turn: 1, 2, 3, 4, 1 ... (previous: 4, 3, 2, 1 ...)
void PadWeaponStep(int dir) { SelectSlot((s_weapon + (dir > 0 ? 1 : 3)) % 4); }
// NEXT ITEM (issue #12): the item slots only, 3, 4, 3 ...; from a weapon, the item chosen last
void PadEquipStep() { SelectSlot(s_weapon < 2 ? s_lastItem : s_weapon == 2 ? 3 : 2); }
// NEXT WEAPON: the weapon slots only, 1, 2, 1 ...; from an item, the weapon chosen last
void PadWeaponOnlyStep() { SelectSlot(s_weapon >= 2 ? s_lastWeapon : s_weapon == 0 ? 1 : 0); }
static void ActionDown(int in, int a) {
    if (a == ACT_GFX_MENU) return;             // (the in-game advanced menu: PadFrame, everywhere)
    s_heldAction[in] = a;
    if (a == ACT_GOCODE_MENU) { GoCodeTrigger(true, in); return; }
    if (a == ACT_WEAPON_CYCLE || a == ACT_WEAPON_PREV) {   // the next weapon: 1, 2, 3, 4, 1 ... (previous: 4, 3, 2, 1, 4 ...)
        PadWeaponStep(a == ACT_WEAPON_CYCLE ? 1 : -1);
        s_heldAction[in] = 0;
        return;
    }
    if (a == ACT_EQUIP_CYCLE) { PadEquipStep(); s_heldAction[in] = 0; return; }        // (items: 3, 4, 3 ...)
    if (a == ACT_WEAPON_ONLY) { PadWeaponOnlyStep(); s_heldAction[in] = 0; return; }   // (weapons: 1, 2, 1 ...)
    NoteGameAction(a);
    GameInjectAction(a, true);                  // (crouch too: held, as the game's key is)
}
static void ActionUp(int in) {
    int a = s_heldAction[in];
    s_heldAction[in] = 0;
    if (a == ACT_GOCODE_MENU) { GoCodeTrigger(false, in); return; }
    if (a > 0 && a < kActionLimit) GameInjectAction(a, false);
}
// a short press of an input that also has a long press: the action pressed and let go
static void ActionTap(int a, int in) {
    if (a == ACT_GOCODE_MENU || a == ACT_GFX_MENU) return;   // (a menu held for no time; the in-game advanced menu: PadFrame)
    ActionDown(in, a);
    if (s_heldAction[in]) { s_heldAction[in] = 0; s_tapUps.push_back({ plat::TickCount() + 60, a }); }
}

// ------------------------------------------------------------------ GOCODE MENU
// Held (RB by default; a key or mouse button can be set on the KEYBOARD & MOUSE page), it pauses
// the game (its clocks stand still), dims the screen as the game's own menu does and shows a menu
// of go codes in the corner away from the HUD. Nothing is chosen until the D-pad, left stick or
// arrow keys (W/S, or the keys set for moving) are used: the first move chooses STATUS REPORT.
// Letting the trigger go gives the chosen order. The mouse can click an order instead (the
// pointer shows once the mouse moves); the menu then waits for the trigger to be let go before it
// can open again. START or Esc closes it with no order.
static const int kGoActions[6] = { 50, 31, 32, 33, 34, 0 };
static struct { bool open = false; int hi = -1; bool latch = false; int trig = -1; bool mouse = false;
                float px = 0.5f, py = 0.5f; int navDir = -1; DWORD navNext = 0; DWORD shown = 0; } s_go;

static void GoCodeClose(int action) {
    if (!s_go.open) return;
    s_go.open = false;
    GameClockPause(false);
    if (action) {
        GameInjectAction(action, true);
        s_tapUps.push_back({ plat::TickCount() + 60, action });
    }
    void InputReleasesAfterGoCode(); InputReleasesAfterGoCode();
    Log("controllers: GOCODE MENU closed (%s)", action ? "order given" : "nothing chosen");
}
static void GoCodeTrigger(bool down, int in) {
    if (down) {
        if (s_go.open || s_go.latch || !GameInMission()) return;
        // everything else let go: the player stops, nothing stays held through the pause
        if (s_paceAction) { GameInjectAction(s_paceAction, false); s_paceAction = 0; }
        for (int i = 0; i < IN_ALL; i++) {
            s_longWait[i] = false;
            if (i != in && s_heldAction[i] && s_heldAction[i] != ACT_GOCODE_MENU) ActionUp(i);
        }
        UpdateRumble(plat::TickCount(), false);   // (the motors stop)
        s_go.open = true; s_go.hi = -1; s_go.trig = in; s_go.mouse = false; s_go.navDir = -1; s_go.shown = plat::TickCount();
        GameClockPause(true);
        Log("controllers: GOCODE MENU open");
    } else {
        if (s_go.open && s_go.trig == in) GoCodeClose(s_go.hi >= 0 ? kGoActions[s_go.hi] : 0);
        s_go.latch = false;
    }
}
static void GoCodeMove(int dir) {               // 0 up, 1 down
    if (s_go.hi < 0) { s_go.hi = 0; return; }
    s_go.hi = (s_go.hi + (dir ? 1 : 5)) % 6;
}
// the controller while the menu is open (every frame)
static void GoCodeMenuPad(DWORD now) {
    if (!s_go.open) return;
    if (!GameInMission()) { GoCodeClose(0); return; }
    if (s_go.trig >= 0 && !s_pad.held[s_go.trig]) { int t = s_go.trig; s_heldAction[t] = 0; GoCodeTrigger(false, t); return; }
    if (Pressed(IN_START)) { GoCodeClose(0); s_go.latch = true; return; }
    int dir = -1;
    if (s_pad.held[IN_DUP] || s_pad.held[IN_LSUP]) dir = 0;
    else if (s_pad.held[IN_DDOWN] || s_pad.held[IN_LSDOWN]) dir = 1;
    if (dir < 0) s_go.navDir = -1;
    else if (dir != s_go.navDir) { s_go.navDir = dir; s_go.navNext = now + 400; GoCodeMove(dir); s_go.mouse = false; }
    else if ((int)(now - s_go.navNext) >= 0) { s_go.navNext = now + 140; GoCodeMove(dir); }
}
// While the menu is open the game itself does not run at all: Sherman keeps the game's thread
// here, handling the window's messages, the controller and the mouse, and showing the last
// picture again with the menu over it (the game's clocks also stand still, so it carries on
// afterwards as if no time had passed).
void RepresentFront();
void InputGoCodePoll();
static void GoCodeModal() {
    static bool inLoop = false;
    if (inLoop || !s_go.open) return;
    inLoop = true;
    while (s_go.open) {
        MSG m;
        bool quit = false;
        while (plat::MessagePeek(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { plat::PostQuit((int)m.wParam); quit = true; break; }
            plat::TranslateMessageKeys(&m); plat::DispatchWindowMessage(&m);
        }
        if (quit) { GoCodeClose(0); break; }
        if (!s_go.open) break;
        s_prev = s_pad;
        ReadPads(s_pad);
        GoCodeMenuPad(plat::TickCount());
        if (!s_go.open) break;
        InputGoCodePoll();
        RepresentFront();
        if (!g_cfg.vsync) plat::SleepMs(8);
    }
    inLoop = false;
}

// for the renderer and menu.cpp: the menu's state (false: not open)
bool GoCodeMenuState(int& hi, bool& pointer, float& px, float& py) {
    if (!s_go.open) return false;
    hi = s_go.hi; pointer = s_go.mouse; px = s_go.px; py = s_go.py;
    return true;
}
bool GoCodeMenuOpen() { return s_go.open; }
static int GoCodeUnderPointer() {
    float r[4];
    if (!RendGoCodeRect(r) || r[2] <= r[0] || r[3] <= r[1]) return -1;
    if (s_go.px < r[0] || s_go.px >= r[2] || s_go.py < r[1] || s_go.py >= r[3]) return -1;
    return MenuGoCodeHit((s_go.px - r[0]) / (r[2] - r[0]), (s_go.py - r[1]) / (r[3] - r[1]));
}
// the mouse while the menu is open (input.cpp): movement as fractions of the screen
void GoCodeMenuMouseMove(double fx, double fy) {
    if (!s_go.open) return;
    if (!s_go.mouse) {                          // the pointer appears in the middle of the menu
        float r[4];
        if (RendGoCodeRect(r)) { s_go.px = (r[0] + r[2]) / 2; s_go.py = (r[1] + r[3]) / 2; }
        s_go.mouse = true;
    }
    s_go.px = (float)std::max(0.0, std::min(0.999, s_go.px + fx));
    s_go.py = (float)std::max(0.0, std::min(0.999, s_go.py + fy));
    s_go.hi = GoCodeUnderPointer();             // (the order under the pointer; none off the buttons)
}
// a key, or a mouse button (VK_LBUTTON, VK_MBUTTON, VK_XBUTTON1/2), in a mission (input.cpp, the
// game's thread): true if Sherman took it (the game does not see it)
bool GoCodeMenuInput(int vk, bool down, bool repeat) {
    // the mouse wheel while the full-screen map is up: the map's zoom (in a mission)
    if (!s_go.open && (vk == kWheelUp || vk == kWheelDown) && s_mapFull && GameInMission()) {
        if (down) { int z = vk == kWheelUp ? 41 : 42; GameInjectAction(z, true); s_tapUps.push_back({ plat::TickCount() + 60, z }); }
        return true;
    }
    // NEXT / PREVIOUS WEAPON/ITEM, NEXT ITEM and NEXT WEAPON keys (in a mission, the menu not open)
    if (!s_go.open && vk && (vk == s_shKey[SH_NEXT_WEAPON] || vk == s_shKey[SH_PREV_WEAPON]) && GameInMission()) {
        if (down && !repeat) PadWeaponStep(vk == s_shKey[SH_NEXT_WEAPON] ? 1 : -1);
        return true;
    }
    if (!s_go.open && vk && (vk == s_shKey[SH_NEXT_EQUIP] || vk == s_shKey[SH_NEXT_WPN_ONLY]) && GameInMission()) {
        if (down && !repeat) { if (vk == s_shKey[SH_NEXT_EQUIP]) PadEquipStep(); else PadWeaponOnlyStep(); }
        return true;
    }
    if (s_goKey && vk == s_goKey && (GameInMission() || s_go.open)) {
        if (!repeat) { if (down) GoCodeTrigger(true, -2); else if (s_go.trig == -2) GoCodeTrigger(false, -2); else s_go.latch = false; }
        return true;
    }
    // the wheel or mouse button 4 or 5 as the key of one of the game's actions (REMAP CONTROLS): that
    // action, as a key would give it (the wheel: a short press)
    if (!s_go.open && GameInMission()) {
        int KeyActionOf(int code);                   // (camera.cpp: the key table, known from the game's start)
        int gc = MouseGameCode(vk), a = gc ? KeyActionOf(gc) : 0;
        if (a > 0 && a < kActionLimit) {
            if (down && !repeat) NoteGameAction(a);  // (a weapon or item chosen: remembered)
            if (vk == kWheelUp || vk == kWheelDown) { if (down) { GameInjectAction(a, true); s_tapUps.push_back({ plat::TickCount() + 60, a }); } }
            else if (!repeat) GameInjectAction(a, down);
            return true;
        }
    }
    if (!s_go.open) return false;
    if (!down) return true;                     // (releases: kept for the game until the menu closes, input.cpp)
    if (vk == VK_LBUTTON) {
        if (!s_go.mouse) return true;
        int k = GoCodeUnderPointer();
        if (k >= 0) { GoCodeClose(kGoActions[k]); s_go.latch = true; }
        return true;
    }
    if (vk == VK_ESCAPE) { GoCodeClose(0); s_go.latch = true; return true; }
    // up / down: the arrows, W and S, and the keys the player moves forward and back with
    int dir = -1;
    if (vk == VK_UP || vk == 'W') dir = 0; else if (vk == VK_DOWN || vk == 'S') dir = 1;
    else if (s_keyTable && vk >= '0' && vk <= 'Z') { int a = s_keyTable[vk]; if (a == 1) dir = 0; else if (a == 2) dir = 1; }
    if (dir >= 0) { GoCodeMove(dir); s_go.mouse = false; }
    return true;                                // (nothing reaches the game while it is open)
}

// once per game frame (from the game's message check), on the game's thread
void PadFrame() {
    if (!g_hwnd) return;
    DWORD now = plat::TickCount();
    if (now - s_lastPoll < 4) return;
    s_lastPoll = now;
    uint64_t us = plat::Micros();
    double dt = s_lastMicros ? (us - s_lastMicros) / 1e6 : 0.0;
    if (dt > 0.1) dt = 0.1;
    s_lastMicros = us;
    if (s_logUi) LogUiTree();
    HideDefunctButtons();
    WatchSoloDialog();
    TextBoxKeyboard(s_boxClick.exchange(false));

    // back in the mission's view (with any input): the pointer back in the middle
    {
        static bool wasInMission = false;
        bool inMission = GameInMission();
        if (inMission && !wasInMission) { void InputMissionResumed(); InputMissionResumed(); }
        wasInMission = inMission;
    }
    void InputPollHeldKeys(); InputPollHeldKeys();   // (keys Sherman holds for a moment: the planning map's zoom)
    if (!s_enabled) return;
    s_prev = s_pad;
    ReadPads(s_pad);
    // while Steam's keyboard is up, A and B are its own (Steam passes them on too: A would press
    // what is under the pointer, B would leave the screen): the game gets neither, and B puts the
    // keyboard away. The rest of the controller stays the game's, so that nothing is ever stuck
    // (were the keyboard gone without Sherman seeing it: the next B only does nothing once).
    static bool swallowA = false, swallowB = false;
    if (s_kbOpen) {
        if (Pressed(IN_B)) { s_kbOpen = false; Log("text box: B (the keyboard is put away)"); }
        swallowA = swallowB = true;
    }
    if (swallowA) { if (!s_pad.held[IN_A]) swallowA = false; s_pad.held[IN_A] = s_prev.held[IN_A] = 0; }
    if (swallowB) { if (!s_pad.held[IN_B]) swallowB = false; s_pad.held[IN_B] = s_prev.held[IN_B] = 0; }
    static bool wasConnected = false;
    if (s_pad.connected != wasConnected) { wasConnected = s_pad.connected; Log("controllers: %s", s_pad.connected ? "a controller is connected" : "no controller"); }
    // only while the game is the window in front (or one of its own, such as a message box)
    bool foreground = !s_testInput.empty();
#if !defined(_WIN32)
    if (sdlw::SteamDeckGameMode()) foreground = true;
#endif
    if (HWND fg = (HWND)plat::WindowForeground()) {
        if (fg == g_hwnd || plat::WindowIsOurs(fg)) foreground = true;
    }
    if (!s_pad.connected || !foreground) {
        if (!foreground) { memset(s_pad.held, 0, sizeof s_pad.held); s_pad.rx = s_pad.ry = s_pad.lx = s_pad.ly = 0; }
        if (!s_pad.connected) memset(s_pad.held, 0, sizeof s_pad.held);
    }
    UpdateRumble(now, s_pad.connected && foreground && GameInMission() && !s_go.open);
    float rx = DeadZone(s_pad.rx, 0.2f), ry = DeadZone(s_pad.ry, 0.2f);
    // GAMEPAD SMOOTHING: the right stick eased in and out (low: 60 ms, high: 150 ms)
    {
        static float sx = 0, sy = 0;
        if (s_smoothing && dt > 0) {
            float a = 1.0f - expf(-(float)dt / (s_smoothing == 1 ? 0.06f : 0.15f));
            sx += (rx - sx) * a; sy += (ry - sy) * a;
            if (fabsf(sx) < 1e-3f && rx == 0) sx = 0;
            if (fabsf(sy) < 1e-3f && ry == 0) sy = 0;
            rx = sx; ry = sy;
        } else { sx = rx; sy = ry; }
    }
    bool active = rx != 0 || ry != 0;
    for (int i = 0; i < IN_ALL; i++) if (Pressed(i)) active = true;
    if (active) s_padUsed = true;

    // the GAMEPAD page waiting for an input to bind
    {
        bool pressed[IN_ALL];
        for (int i = 0; i < IN_ALL; i++) pressed[i] = Pressed(i);
        if (MenuPadCapture(s_pad.held, pressed)) { ReleaseMenu(); return; }
    }

    // the in-game advanced menu (F9's): its input (ADVANCED MENU, none by default) opens and closes it in a
    // mission (not on the game's menus); while it is open the controller is its own: up/down choose, left/right change, A
    // changes too, B or START close it (what was held when it opened is let go first)
    {
        bool toggle = false;
        for (int i = 0; i < IN_COUNT; i++) if (Pressed(i) && (s_bind[i] == ACT_GFX_MENU || s_long[i] == ACT_GFX_MENU)) toggle = true;
        if (toggle && GfxMenuAllowed()) {
            if (!GfxMenuOpen()) {
                if (GameInMission()) ReleaseMission(); else ReleaseMenu();
                for (int i = 0; i < IN_ALL; i++) s_longWait[i] = false;
            }
            GfxMenuToggle();
            return;
        }
        if (GfxMenuOpen()) {
            static int navDir = -1; static DWORD navNext = 0;
            int dir = -1;                                 // 0 up, 1 down, 2 left, 3 right
            if (s_pad.held[IN_DUP] || s_pad.held[IN_LSUP]) dir = 0;
            else if (s_pad.held[IN_DDOWN] || s_pad.held[IN_LSDOWN]) dir = 1;
            else if (s_pad.held[IN_DLEFT] || s_pad.held[IN_LSLEFT]) dir = 2;
            else if (s_pad.held[IN_DRIGHT] || s_pad.held[IN_LSRIGHT]) dir = 3;
            if (dir < 0) navDir = -1;
            else if (dir != navDir) { navDir = dir; navNext = now + 400; GfxMenuNav(dir); }
            else if ((int)(now - navNext) >= 0) { navNext = now + 140; GfxMenuNav(dir); }
            if (Pressed(IN_A)) GfxMenuNav(4);
            if (Pressed(IN_B) || Pressed(IN_START)) GfxMenuNav(5);
            if (Pressed(IN_LB)) GfxMenuNav(6);                   // (the shoulder buttons: its pages)
            if (Pressed(IN_RB)) GfxMenuNav(7);
            return;
        }
    }

    // START's Esc (it pauses a mission) let go with START, also once the pause menu is up
    if (s_startEsc && !s_pad.held[IN_START]) { s_startEsc = false; InputKey(VK_ESCAPE, false); }
    bool mission = GameInMission() && !MenuCapturing();
    static bool wasMission = false;
    if (mission != wasMission) { if (wasMission) ReleaseMission(); else ReleaseMenu(); wasMission = mission; }

    if (mission) {
        if (!s_hooked) return;
        for (size_t k = 0; k < s_tapUps.size();)          // taps let go
            if ((int)(now - s_tapUps[k].first) >= 0) { GameInjectAction(s_tapUps[k].second, false); s_tapUps.erase(s_tapUps.begin() + k); }
            else k++;
        GoCodeMenuPad(now);
        if (s_go.open) { GoCodeModal(); return; }         // (the game waits while the menu is open)
        for (int i = 0; i < IN_COUNT; i++) {
            // the full-screen map: the D-pad zooms it
            if (s_mapFull && (i == IN_DUP || i == IN_DDOWN)) {
                int z = i == IN_DUP ? 41 : 42;
                if (Pressed(i) && !s_heldAction[i]) { s_heldAction[i] = z; GameInjectAction(z, true); }
                if (Released(i) && s_heldAction[i]) ActionUp(i);
                continue;
            }
            if (Pressed(i)) {
                if (s_long[i]) { s_longWait[i] = true; s_pressT[i] = now; }   // a tap or a long press: wait and see
                else if (s_bind[i] && !s_heldAction[i]) ActionDown(i, s_bind[i]);
            }
            if (s_longWait[i] && s_pad.held[i] && now - s_pressT[i] >= kLongPress) { s_longWait[i] = false; ActionDown(i, s_long[i]); }
            if (Released(i)) {
                if (s_longWait[i]) { s_longWait[i] = false; if (s_bind[i]) ActionTap(s_bind[i], i); }
                else if (s_heldAction[i]) ActionUp(i);
            }
        }
        // the pace while the left stick moves the player: RUN runs (L3 switches to shuffling
        // and back), WALK walks (L3 switches to running and back), ANALOGUE goes by how far
        // the stick is pushed
        {

            static int band = 1;                         // ANALOGUE: 0 shuffle, 1 walk, 2 run
            bool moving = s_pad.held[IN_LSUP] || s_pad.held[IN_LSDOWN] || s_pad.held[IN_LSLEFT] || s_pad.held[IN_LSRIGHT];
            int want = 0;
            if (moving && s_movement == 0) want = 12;           // ALWAYS RUN
            else if (moving && s_movement == 2) {
                float m = std::min(1.0f, sqrtf(s_pad.lx * s_pad.lx + s_pad.ly * s_pad.ly));
                // with a margin between the bands, so the pace doesn't flicker at a boundary
                if (band == 0 && m > 0.55f) band = 1;
                if (band == 1 && m < 0.48f) band = 0;
                if (band == 1 && m > 0.90f) band = 2;
                if (band == 2 && m < 0.82f) band = 1;
                want = band == 0 ? 14 : band == 2 ? 12 : 0;
            }
            if (!moving) band = 1;
            if (want != s_paceAction) {
                if (s_paceAction) GameInjectAction(s_paceAction, false);
                s_paceAction = want;
                if (want) GameInjectAction(want, true);
                if (g_cfg.logLevel >= 2) Log("controllers: pace %s", want == 12 ? "run" : want == 14 ? "shuffle" : "walk");
            }
        }
        if (Pressed(IN_START) && !s_startEsc) { s_startEsc = true; InputKey(VK_ESCAPE, true); }
        // the full-screen map: the right stick (up/down) zooms it, and does not look around
        {
            static int zoom = 0;
            int want = s_mapFull ? (ry > 0.5f ? 41 : ry < -0.5f ? 42 : 0) : 0;
            if (want != zoom) { if (zoom) GameInjectAction(zoom, false); zoom = want; if (zoom) GameInjectAction(zoom, true); }
            if (s_mapFull) ry = 0;                     // (left and right still turn, which turns the map)
        }
        // looking: speed grows with the square of the stick's deflection
        if (rx || ry) {
            double k = 1200.0 * s_lookSpeed * dt;     // game pixels per second at full deflection (about 140 degrees)
            s_lookFX += rx * fabs(rx) * k;
            s_lookFY += -ry * fabs(ry) * k * (s_invertLook ? -1 : 1);
            double ix = trunc(s_lookFX), iy = trunc(s_lookFY);
            s_lookFX -= ix; s_lookFY -= iy;
            if (ix || iy) InputMovePointer(ix, iy, true);
        }
        return;
    }

    // menus
    // PLANNING: the planning map's keys for the inputs bound to them (and the right stick moves
    // the map); those inputs do nothing else there
    bool planning = Vtbl(Receiver()) == g_game->planningVtbl;
    static bool planHeld[IN_COUNT] = {}; static int planKey[IN_COUNT] = {};
    static int stickKey[4] = {};
    bool planned[IN_ALL] = {};
    {
        for (int i = 0; i < IN_COUNT; i++) {
            int a = planning ? s_plan[i] : 0;
            if (a >= PLAN_FIRST + 4 && a < PLAN_FIRST + PLAN_COUNT) planned[i] = true;
            bool want = planned[i] && s_pad.held[i];
            if (want && !planHeld[i]) { planKey[i] = kPlanVK[a - PLAN_FIRST]; InputKey(planKey[i], true); planHeld[i] = true; }
            else if (!want && planHeld[i]) { InputKey(planKey[i], false); planHeld[i] = false; }
        }
        float sx = planning ? DeadZone(s_pad.rx, 0.2f) : 0, sy = planning ? DeadZone(s_pad.ry, 0.2f) : 0;
        bool dirs[4] = { sy > 0.5f, sy < -0.5f, sx < -0.5f, sx > 0.5f };     // up, down, left, right
        for (int d = 0; d < 4; d++) {
            if (dirs[d] && !stickKey[d]) { stickKey[d] = kPlanVK[d]; InputKey(stickKey[d], true); }
            else if (!dirs[d] && stickKey[d]) { InputKey(stickKey[d], false); stickKey[d] = 0; }
        }
    }
    // A or R2 accepts (clicks where the pointer is; R2 for a trackpad-held pointer, as on the
    // Steam Deck)
    if (((Pressed(IN_A) && !planned[IN_A]) || (Pressed(IN_RT) && !planned[IN_RT])) && !s_clickHeld) { s_clickHeld = true; InputClick(true); }
    if (s_clickHeld && !s_pad.held[IN_A] && !s_pad.held[IN_RT]) { s_clickHeld = false; InputClick(false); }
    // B on REMAP CONTROLS: ACCEPT (keeps the changes and goes back; Esc, the game's own way back
    // there, drops them like CANCEL)
    bool remapB = MenuRemapShowing() && Pressed(IN_B) && !s_clickHeld;
    if (remapB) { InputSetPointer(89, 376); s_clickHeld = true; InputClick(true); Log("controllers: B on REMAP CONTROLS: ACCEPT"); }
    // B goes back (Esc), except on the title screen, where Esc quits the game. Start does nothing
    // in the menus (planning and the pause menu included): pressed by accident it would leave a
    // screen worked on; it only pauses a mission.
    static bool escHeld = false;
    if (Pressed(IN_B) && !remapB && !planned[IN_B] && !escHeld && Vtbl(Receiver()) != g_game->titleVtbl) { escHeld = true; InputKey(VK_ESCAPE, true); }
    if (escHeld && !s_pad.held[IN_B]) { escHeld = false; InputKey(VK_ESCAPE, false); }
    // D-pad: to the next button that way, repeating while held
    int dir = -1;
    if (s_pad.held[IN_DUP] && !planned[IN_DUP]) dir = 0;
    else if (s_pad.held[IN_DDOWN] && !planned[IN_DDOWN]) dir = 1;
    else if (s_pad.held[IN_DLEFT] && !planned[IN_DLEFT]) dir = 2;
    else if (s_pad.held[IN_DRIGHT] && !planned[IN_DRIGHT]) dir = 3;
    if (dir < 0) s_navDir = -1;
    else if (dir != s_navDir) { s_navDir = dir; s_navNext = now + 400; NavigateOrScroll(dir); }
    else if ((int)(now - s_navNext) >= 0) { s_navNext = now + 140; NavigateOrScroll(dir); }
    // left stick: the pointer itself (as the mouse; the right stick does nothing in menus)
    float mx = DeadZone(s_pad.lx, 0.2f), my = DeadZone(s_pad.ly, 0.2f);
    (void)rx; (void)ry;
    if (mx || my) {
        float rx = mx, ry = my;
        double k = 420.0 * dt;
        s_lookFX += rx * fabs(rx) * k * 1.0 + rx * 60.0 * dt;
        s_lookFY += -(ry * fabs(ry) * k + ry * 60.0 * dt);
        double ix = trunc(s_lookFX), iy = trunc(s_lookFY);
        s_lookFX -= ix; s_lookFY -= iy;
        if (ix || iy) InputMovePointer(ix, iy, false);
    }
}
