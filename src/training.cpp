// Sherman - the training missions' green hints name the keys the player has now.
// The hints are short text files (data\text\mission\english\ObstacleIntro.txt and the rest) that
// name the game's 1998 default keys ("Hold down the right mouse button to run."). When the game
// opens one of them, Sherman hands it a copy naming the inputs in use instead: the controller's
// (REMAP CONTROLS, GAMEPAD) when it was used last, else the keyboard and mouse's, one key each, of
// the preset in use (CLASSIC, MODERN or the player's own). Only the exact
// original English sentences are changed; any other text (another language, a mod) is left as is.
#include "common.h"
#include <vector>

bool KeyKnown();                           // camera.cpp: the game's key table has been seen

enum { A_FWD = 1, A_BACK = 2, A_RUN = 12, A_FIRE = 16, A_MANIP = 17, A_PRIMARY = 18, A_SECONDARY = 19,
       A_MAG = 35, A_SNIPER = 37, A_CAMERA = 43 };

// a game key code as a word in a sentence (codes 0x80 on are in remap_controls.txt's order)
static std::string KeyWord(int k) {
    static const char* kHigh[] = {
        "Esc", "Shift", "Ctrl", "Alt", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
        "Backspace", "Tab", "Enter", "Pause", "Space", "Page Up", "Page Down", "End", "Home",
        "Left Arrow", "Up Arrow", "Right Arrow", "Down Arrow", "Insert", "Delete",
        "Keypad 0", "Keypad 1", "Keypad 2", "Keypad 3", "Keypad 4", "Keypad 5", "Keypad 6", "Keypad 7", "Keypad 8", "Keypad 9",
        "Keypad *", "Keypad +", "Keypad -", "Keypad .", "Keypad /", "Num Lock", "Scroll Lock", "Caps Lock",
        "Semicolon", "Equals", "Comma", "Minus", "Period", "Slash", "Tilde", "Left Bracket", "Backslash", "Right Bracket", "Quote",
        "the left mouse button", "the right mouse button", "the middle mouse button",
    };
    if (k >= 0x80 && k < 0x80 + (int)(sizeof kHigh / sizeof *kHigh)) return kHigh[k - 0x80];
    if (k == kGkWheelUp) return "the mouse wheel up"; if (k == kGkWheelDown) return "the mouse wheel down";   // (Sherman's: common.h)
    if (k == kGkMouse4) return "mouse button 4"; if (k == kGkMouse5) return "mouse button 5";
    if ((k >= '0' && k <= '9') || (k >= 'A' && k <= 'Z')) return std::string(1, (char)k);
    char b[16]; snprintf(b, sizeof b, "key %d", k); return b;
}
// the controller's input for an action, as words ("RT", "the A button"), or "" (none bound);
// a held input (a long press) says so
void PadGetBindings(int* bind, int* lng);
int PadInputCount();
const char* PadInputName(int in);
static std::string PadWord(int in) {
    std::string n = PadInputName(in);
    if (n == "A" || n == "B" || n == "X" || n == "Y") return "the " + n + " button";
    if (n == "BACK") return "Back";
    if (n == "LS PRESS") return "L3";
    if (n == "RS PRESS") return "R3";
    if (n.rfind("D-PAD ", 0) == 0) { std::string d = n.substr(6); for (auto& c : d) c = (char)tolower((unsigned char)c); return "D-pad " + d; }
    if (n.rfind("LS ", 0) == 0) return "the left stick";
    return n;                                   // LB, RB, LT, RT
}
static std::string PadFor(int action) {
    int bind[32] = {}, lng[32] = {};
    PadGetBindings(bind, lng);
    int n = PadInputCount();
    for (int i = 0; i < n; i++) if (bind[i] == action) return PadWord(i);
    for (int i = 0; i < n; i++) if (lng[i] == action) return PadWord(i) + " (held)";
    return "";
}
bool PadLastUsed();
int PadMovement();                              // 0 ALWAYS RUN, 1 ANALOGUE
int KeyForHint(int a);                          // camera.cpp: the key of the preset in use
// the input for an action on the controller when it was used last, else the keyboard and mouse
static std::string Keys(int action, const char* name) {
    if (PadLastUsed()) {
        std::string p = PadFor(action);
        if (p.empty() && (action == A_PRIMARY || action == A_SECONDARY)) {
            std::string c = PadFor(101);        // Sherman's WEAPON CYCLE
            if (!c.empty()) return c + " (next weapon)";
        }
        if (p.empty()) return std::string("the ") + name + " button (not mapped)";
        return p;
    }
    int k = KeyForHint(action);
    if (k < 0) return std::string("the ") + name + " key (not mapped)";
    return KeyWord(k);
}
static std::string Cap(std::string s) { if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 32); return s; }

// the new text for one of the hints, or "" (not one of them, or not the original sentence)
std::string TrainingHintText(const std::string& path, const std::string& original) {
    if (!KeyKnown()) return "";
    std::string low = path;
    for (auto& c : low) c = (char)tolower((unsigned char)c);
    for (auto& c : low) if (c == '/') c = '\\';
    const std::string dir = "\\text\\mission\\english\\";
    size_t at = low.rfind(dir);
    if (at == std::string::npos) return "";
    std::string file = low.substr(at + dir.size());
    // the sentence as the game's file has it (up to its line end) and what it becomes
    std::string text = original;
    size_t end = text.find_first_of("\r\n");
    std::string line = text.substr(0, end), rest = end == std::string::npos ? "" : text.substr(end);
    std::string now;
    auto is = [&](const char* f, const char* l) { return file == f && line == l; };
    if (is("obstacleintro.txt", "Hold down the right mouse button to run.")) {
        if (PadLastUsed() && PadFor(A_RUN).empty())   // (the controller runs by the stick)
            now = PadMovement() == 1 ? "Push the left stick all the way to run." : "Push the left stick to run.";
        else now = "Hold down " + Keys(A_RUN, "Run") + " to run.";
    }
    else if (is("rangebasics.txt", "Left mouse button fires.  Delete reloads."))
        now = Cap(Keys(A_FIRE, "Fire")) + " fires.  " + Cap(Keys(A_MAG, "Change Magazine")) + " reloads.";
    else if (is("rangelong.txt", "At long range use CTRL to switch to sniper mode."))
        now = "At long range use " + Keys(A_SNIPER, "Sniper Mode") + " to switch to sniper mode.";
    else if (is("rangemedium.txt", "Hit 1 to select your primary weapon."))
        now = "Hit " + Keys(A_PRIMARY, "Primary Weapon") + " to select your primary weapon.";
    else if (is("rangeshort.txt", "Hit 2 to select your secondary weapon."))
        now = "Hit " + Keys(A_SECONDARY, "Secondary Weapon") + " to select your secondary weapon.";
    else if (is("obstaclewater.txt", "F1 switches to 3rd person for easy navigation."))
        now = Cap(Keys(A_CAMERA, "Camera View")) + " switches to 3rd person for easy navigation.";
    else if (is("obstacleclambering.txt", "Hit keypad 0 to clamber up on obstacles."))
        now = "Hit " + Keys(A_MANIP, "Manipulate") + " to clamber up on obstacles.";
    else if (is("obstacleclimbingdown.txt", "Start climbing with keypad 0.  Use down arrow to move."))
        now = "Start climbing with " + Keys(A_MANIP, "Manipulate") + ".  Use " + Keys(A_BACK, "Move Backward") + " to move.";
    else if (is("obstacleclimbingup.txt", "Start climbing with keypad 0.  Use up arrow to move."))
        now = "Start climbing with " + Keys(A_MANIP, "Manipulate") + ".  Use " + Keys(A_FWD, "Move Forward") + " to move.";
    else if (is("demopick.txt", "Hold down keypad 0 to pick the lock."))
        now = "Hold down " + Keys(A_MANIP, "Manipulate") + " to pick the lock.";
    else if (is("demoflash.txt", "Flashbangs. Hold the mouse button longer for farther throws."))
        now = "Flashbangs. Hold " + Keys(A_FIRE, "Fire") + " longer for farther throws.";
    else if (is("demobreach.txt", "Hold mouse to place breaching charge, then click to detonate."))
        now = "Hold " + Keys(A_FIRE, "Fire") + " to place breaching charge, then press it again to detonate.";
    else return "";
    if (now == line) return "";
    Log("training: %s: \"%s\"", file.c_str(), now.c_str());
    return now + rest;
}
