// Sherman - settings in the game's Options screen.
//
// The Options screen gets an "ADVANCED" button, and the VIDEO section's resolution box
// (which the original game greys out) lists every resolution the display offers. ADVANCED
// opens a page with all of Sherman's settings, each a drop-down box. The page is drawn with
// the game's own artwork (options background, OCR-B font, pointer) in the same colours, over
// the game's Options screen, and takes the mouse and keyboard while it is open. Changes are
// saved to Sherman.ini straight away and apply at once (a few from the next mission).
//
// The Options screen is recognised by its background picture (data\bitmap\opt_bg.RSB) being
// put on screen.
#include "common.h"
#include "remapswap.h"
#include "platform.h"
#include "renderer.h"
#include "lang.h"
#include <functional>
#include <algorithm>
#include <math.h>

std::string GameDir();
void SetupGameWindow(HWND hwnd, int gameW, int gameH);
void GetVirtualCursor(double& x, double& y);

static const int W = 640, H = 480;

// ------------------------------------------------------------------ pictures and font
// What the menus draw is translated (lang.h: the game's language) and put in the game fonts'
// characters, where it is drawn and measured: the settings keep their English names.
static std::string Disp(const char* s) { return lang::ForGameFont(TR(s)); }
struct Img { int w = 0, h = 0; std::vector<uint32_t> px; };   // RGBA (0xAABBGGRR)

static uint32_t RGBA(int r, int g, int b, int a = 255) { return (uint32_t)r | (g << 8) | (b << 16) | ((uint32_t)a << 24); }

static bool LoadRSB(const std::string& path, Img& out, bool keyed = false) {
    FILE* f = plat::StdioOpen(path, "rb");
    if (!f) return false;
    uint32_t hdr[8];
    bool ok = fread(hdr, 4, 8, f) == 8 && hdr[1] > 0 && hdr[2] > 0 && hdr[1] <= 4096 && hdr[2] <= 8192 &&
              hdr[4] == 5 && hdr[5] == 6 && hdr[6] == 5;
    if (ok) {
        out.w = (int)hdr[1]; out.h = (int)hdr[2];
        std::vector<uint16_t> raw((size_t)out.w * out.h);
        ok = fread(raw.data(), 2, raw.size(), f) == raw.size();
        out.px.resize(raw.size());
        for (size_t i = 0; i < raw.size(); i++) {
            uint16_t p = raw[i];
            int r = (p >> 11) << 3, g = ((p >> 5) & 63) << 2, b = (p & 31) << 3;
            out.px[i] = (keyed && (p == 0xF81F || p == 0)) ? 0 : RGBA(r | r >> 5, g | g >> 6, b | b >> 5);   // magenta = see-through
        }
    }
    fclose(f);
    return ok;
}

struct Font {
    Img strip; int cell = 0;
    int left[256] = {}, right[256] = {};
    bool Load(const std::string& path) {
        if (!LoadRSB(path, strip)) return false;
        cell = strip.h / 137;
        for (int c = 0; c < 137; c++) {
            int l = strip.w, r = 0;
            for (int y = 0; y < cell; y++)
                for (int x = 0; x < strip.w; x++) {
                    uint32_t p = strip.px[(size_t)(c * cell + y) * strip.w + x];
                    if ((p & 0xFFFFFF) != 0 && (p & 0xFFFFFF) != 0xFFFFFF) { l = std::min(l, x); r = std::max(r, x + 1); }
                }
            if (r <= l) { l = 0; r = strip.w / 2; }
            left[c] = l; right[c] = r;
        }
        return cell > 0;
    }
    int Advance(unsigned char ch) const {
        if (ch == ' ') return strip.w / 2;
        int c = ch - 32; if (c < 0 || c >= 137) return 0;
        return right[c] - left[c] + 1;
    }
    int WidthRaw(const char* s) const { int w = 0; for (; *s; s++) w += Advance((unsigned char)*s); return w; }
    int Width(const char* s) const { return WidthRaw(Disp(s).c_str()); }
};

static Img s_bg, s_cursor, s_remapHi;
static Font s_font, s_titleFont, s_smallFont, s_btnFont;
static bool s_assetsTried = false, s_assetsOk = false;
// full-screen backgrounds Sherman recognises, in the game's 16-bit form
enum Screen { SCREEN_NONE = 0, SCREEN_OPTIONS = 1, SCREEN_TITLE = 2 };
static std::vector<uint16_t> s_bgRaw[3];

// a file of the game's data: Eagle Watch's own copy first (mpack), then Rainbow Six's
static std::string DataFile(const std::string& rel) {
    if (g_missionPack) {
        std::string m = GameDir() + "mpack\\" + rel;
        if (FILE* f = plat::StdioOpen(m, "rb")) { fclose(f); return m; }
    }
    return GameDir() + "data\\" + rel;
}

static bool LoadAssets() {
    if (s_assetsTried) return s_assetsOk;
    s_assetsTried = true;
    // the menus' language: the game's own; a player's own lang\<language>.txt (as Sherman's
    // lang\*.txt) corrects or adds to the built-in translation
    {
        std::string name = GameLanguageName();
        lang::Set(name);
        if (lang::Current() != "english") {
            if (FILE* f = plat::StdioOpen(GameDir() + "lang\\" + lang::Current() + ".txt", "rb")) {
                std::string text; char buf[4096]; size_t n;
                while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
                fclose(f);
                lang::AddText(text);
                Log("menus: your own lang\\%s.txt read", lang::Current().c_str());
            }
        }
        Log("menus: shown in %s (the game's language: %s)", lang::Current().c_str(), name.c_str());
    }
    // Eagle Watch has its own Options and title pictures (the launch tower), same layout
    const char* optBg = g_missionPack ? "bitmap\\EW_opt_bg.RSB" : "bitmap\\opt_bg.RSB";
    const char* titleBg = g_missionPack ? "bitmap\\mpmm_bg.RSB" : "bitmap\\mm_bg.RSB";
    bool a = LoadRSB(DataFile(optBg), s_bg);
    bool b = s_font.Load(DataFile("font\\ocrb16.RSB"));
    LoadRSB(DataFile("shell\\cursor\\arrow.RSB"), s_cursor, true);
    s_titleFont.Load(DataFile("font\\impact24.RSB"));
    s_smallFont.Load(DataFile("font\\default.RSB"));
    s_btnFont.Load(DataFile("font\\impact14.RSB"));                 // the game's button and key labels
    LoadRSB(DataFile("bitmap\\remap_highlight.RSB"), s_remapHi);
    const char* names[3] = { nullptr, optBg, titleBg };
    for (int k = 1; k < 3; k++) {
        FILE* f = plat::StdioOpen(DataFile(names[k]), "rb");
        if (!f) continue;
        s_bgRaw[k].resize(W * H); fseek(f, 32, SEEK_SET);
        if (fread(s_bgRaw[k].data(), 2, W * H, f) != (size_t)W * H) s_bgRaw[k].clear();
        fclose(f);
    }
    s_assetsOk = a && b && s_bg.w == W && s_bg.h == H;
    if (!s_assetsOk) Log("menu: could not load the Options screen artwork; Sherman's settings stay in Sherman.ini");
    return s_assetsOk;
}

// ------------------------------------------------------------------ canvas
// Sherman's menu is drawn at the size it appears on screen (the game's 640x480 picture as
// scaled to the window), so its text stays sharp: each game pixel becomes a block of screen
// pixels. Coordinates below are still in game pixels.
static std::vector<uint32_t> s_canvas;
static int CW = W, CH = H;                       // canvas size in screen pixels
static std::vector<int> s_xs, s_ys;              // game pixel -> first screen pixel (W+1 / H+1 entries)
static GpuTex s_tex;

static void SetCanvasSize(int cw, int ch) {
    if (cw < W) cw = W; if (ch < H) ch = H;
    if (cw > 4096) cw = 4096; if (ch > 3072) ch = 3072;
    if (cw == CW && ch == CH && !s_canvas.empty()) return;
    CW = cw; CH = ch;
    s_canvas.assign((size_t)CW * CH, 0);
    s_xs.resize(W + 1); s_ys.resize(H + 1);
    for (int i = 0; i <= W; i++) s_xs[i] = (int)((long long)i * CW / W);
    for (int j = 0; j <= H; j++) s_ys[j] = (int)((long long)j * CH / H);
}
static void ClearCanvas() { std::fill(s_canvas.begin(), s_canvas.end(), 0); }

static inline void Blend(uint32_t& d, uint32_t c) {
    uint32_t a = c >> 24;
    if (a == 255) { d = c; return; }
    if (a == 0) return;
    auto mix = [&](int sh) { return (((c >> sh) & 255) * a + ((d >> sh) & 255) * (255 - a)) / 255; };
    uint32_t da = d >> 24; uint32_t oa = a + da * (255 - a) / 255;
    d = mix(0) | (mix(8) << 8) | (mix(16) << 16) | (oa << 24);
}
static int s_shiftX = 0;                         // extra shift in screen pixels (faux bold)
static void Put(int x, int y, uint32_t c) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || !(c >> 24)) return;
    for (int Y = s_ys[y]; Y < s_ys[y + 1]; Y++)
        for (int X = s_xs[x] + s_shiftX; X < s_xs[x + 1] + s_shiftX && X < CW; X++) Blend(s_canvas[(size_t)Y * CW + X], c);
}
static void Fill(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0 || !(c >> 24)) return;
    for (int Y = s_ys[y]; Y < s_ys[y + h]; Y++)
        for (int X = s_xs[x]; X < s_xs[x + w]; X++) Blend(s_canvas[(size_t)Y * CW + X], c);
}
static void Frame(int x, int y, int w, int h, uint32_t c) {
    for (int i = x; i < x + w; i++) { Put(i, y, c); Put(i, y + h - 1, c); }
    for (int j = y; j < y + h; j++) { Put(x, j, c); Put(x + w - 1, j, c); }
}
static void Blit(const Img& im, int dx, int dy, int sx = 0, int sy = 0, int w = -1, int h = -1) {
    if (w < 0) w = im.w; if (h < 0) h = im.h;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        uint32_t p = im.px[(size_t)(sy + j) * im.w + sx + i];
        if (p >> 24) Put(dx + i, dy + j, p);
    }
}
static void TextRaw(const Font& f, int x, int y, const char* s, uint32_t color) {   // (in the font's characters)
    if (!f.cell) return;
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch != ' ') {
            int c = ch - 32;
            if (c >= 0 && c < 137) {
                for (int j = 0; j < f.cell; j++)
                    for (int i = f.left[c]; i < f.right[c]; i++) {
                        uint32_t p = f.strip.px[(size_t)(c * f.cell + j) * f.strip.w + i];
                        if ((p & 0xFFFFFF) != 0 && (p & 0xFFFFFF) != 0xFFFFFF) Put(x + i - f.left[c], y + j, color);
                    }
            }
        }
        x += f.Advance(ch);
    }
}
static void TextF(const Font& f, int x, int y, const char* s, uint32_t color) { TextRaw(f, x, y, Disp(s).c_str(), color); }
static void Text(int x, int y, const char* s, uint32_t color) { TextF(s_font, x, y, s, color); }

// a screen title in the style of the game's own ("OPTIONS"): wide-spaced condensed capitals,
// dark grey, lit by a cyan edge on the left and bottom (solid: no scan lines)
static void Title(int x, int y, const char* text) {
    const Font& f = s_titleFont;
    if (!f.cell) return;
    std::string d = Disp(text); const char* s = d.c_str();
    for (; *s; s++) {
        int c = (unsigned char)*s - 32;
        if (*s != ' ' && c >= 0 && c < 137) {
            auto on = [&](int i, int j) {
                if (i < f.left[c] || i >= f.right[c] || j < 0 || j >= f.cell) return false;
                uint32_t p = f.strip.px[(size_t)(c * f.cell + j) * f.strip.w + i];
                return (p & 0xFFFFFF) != 0 && (p & 0xFFFFFF) != 0xFFFFFF;
            };
            for (int j = 0; j < f.cell + 1; j++)
                for (int i = f.left[c] - 1; i < f.right[c] + 1; i++) {
                    int px = x + i - f.left[c], py = y + j;
                    if (on(i, j)) Put(px, py, RGBA(42, 34, 35));
                    else if (on(i + 1, j) || on(i, j - 1)) Put(px, py, RGBA(40, 180, 180));
                }
        }
        x += (*s == ' ') ? 14 : (f.right[c] - f.left[c]) + 9;
    }
}
static void TextCentred(int x, int y, int w, int h, const char* s, uint32_t color) {
    Text(x + (w - s_font.Width(s)) / 2, y + (h - s_font.cell) / 2 + 1, s, color);
}

// colours of the original Options screen
static const uint32_t cBtnFill = RGBA(0, 93, 90), cBtnEdge = RGBA(47, 212, 212), cBtnText = RGBA(120, 225, 222);
static const uint32_t cText = RGBA(49, 219, 219), cTextHi = RGBA(57, 255, 255), cTextDim = RGBA(0, 110, 108);
static const uint32_t cBoxFill = RGBA(3, 103, 102), cBoxText = RGBA(150, 240, 240), cArrow = RGBA(0, 138, 173);
static const uint32_t cListFill = RGBA(0, 34, 34), cListHi = RGBA(0, 120, 118);

// ------------------------------------------------------------------ settings
static std::string IniFile() { return GameDir() + "Sherman.ini"; }
static void Save(const char* sec, const char* key, const std::string& v) { plat::IniSet(IniFile(), sec, key, v.c_str()); }
static void SaveInt(const char* sec, const char* key, int v) { Save(sec, key, std::to_string(v)); }

struct Setting {
    const char* name;
    std::vector<std::string> opts;
    std::function<int()> get;
    std::function<void(int)> set;
    const char* note = nullptr;          // shown when chosen ("from the next mission")
    std::function<const char*(int)> noteFor = nullptr;   // or a note for the option chosen (warnings)
    int bar = 0;                         // a bar of this many steps (0..bar) instead of a drop-down
    std::function<std::string(int)> barText = nullptr;   // the value of a bar step, shown when set
    std::function<bool()> usable = nullptr;               // greyed (and not clickable) while this says false
};
static bool RowUsable(const std::vector<Setting>& v, size_t i) { return !v[i].usable || v[i].usable(); }

static std::vector<std::pair<int, int>> s_modes;   // display resolutions

static void ListModes() {
    if (!s_modes.empty()) return;
    std::vector<std::pair<int, int>> all;
    uint64_t t0 = plat::Micros();
    plat::DisplayModes(all);
    Log("timing: the display's %d modes listed in %.0f ms", (int)all.size(), (plat::Micros() - t0) / 1000.0);
    for (auto& m : all) {
        if (m.first < 640 || m.second < 480) continue;
        if (std::find(s_modes.begin(), s_modes.end(), m) == s_modes.end()) s_modes.push_back(m);
    }
    std::sort(s_modes.begin(), s_modes.end());
}

static std::vector<std::string> ResolutionNames() {
    ListModes();
    std::vector<std::string> v = { "DESKTOP" };
    for (auto& m : s_modes) v.push_back(std::to_string(m.first) + "X" + std::to_string(m.second));
    return v;
}
static int ResolutionIndex() {
    if (g_cfg.resW <= 0) return 0;
    for (size_t i = 0; i < s_modes.size(); i++) if (s_modes[i].first == g_cfg.resW && s_modes[i].second == g_cfg.resH) return (int)i + 1;
    return 0;
}
static void SetResolution(int i) {
    if (i <= 0 || i > (int)s_modes.size()) { g_cfg.resW = g_cfg.resH = 0; Save("Display", "Resolution", "Desktop"); }
    else {
        g_cfg.resW = s_modes[i - 1].first; g_cfg.resH = s_modes[i - 1].second;
        Save("Display", "Resolution", std::to_string(g_cfg.resW) + "x" + std::to_string(g_cfg.resH));
    }
    Log("menu: resolution %s", i <= 0 ? "desktop" : (std::to_string(g_cfg.resW) + "x" + std::to_string(g_cfg.resH)).c_str());
    if (g_cfg.windowed && g_hwnd) SetupGameWindow(g_hwnd, 640, 480);   // the window takes the new size
}

static int IndexOf(const std::vector<int>& vals, int v) {
    for (size_t i = 0; i < vals.size(); i++) if (vals[i] == v) return (int)i;
    // nearest
    int best = 0; for (size_t i = 1; i < vals.size(); i++) if (abs(vals[i] - v) < abs(vals[best] - v)) best = (int)i;
    return best;
}

static std::vector<Setting> s_settings;          // the rows of the tab shown
static std::vector<Setting> s_tabRows[2];        // GENERAL, CONTROLS
static int s_tab = 0;
float PadLookSpeed(); void PadSetLookSpeed(float v); int PadInvertLook(); void PadSetInvertLook(int v);

static Setting Bar(const char* name, int steps, std::function<int()> get, std::function<void(int)> set, std::function<std::string(int)> text) {
    Setting st{ name, {}, get, set };
    st.bar = steps; st.barText = text;
    return st;
}
// speeds: a bar of 24 steps, 100% in the middle, each step about 12% more than the one before
// (25% to 400%)
static int SpeedStep(float v) { int s = (int)lroundf(6.0f * log2f(v > 0.01f ? v : 0.01f)) + 12; return s < 0 ? 0 : s > 24 ? 24 : s; }
static float StepSpeed(int s) { return powf(2.0f, (s - 12) / 6.0f); }
static std::string Percent(float v) { return std::to_string((int)lroundf(v * 100)) + "%"; }

int PadMovement(); int PadRumble(); void PadSetRumble(int v); void PadSetMovement(int v); int PadSmoothing(); void PadSetSmoothing(int v);
static void BuildSettings() {
    if (!s_tabRows[0].empty()) return;
    auto onoff = std::vector<std::string>{ "DISABLED", "ENABLED" };
    std::vector<Setting>& G = s_tabRows[0];
    std::vector<Setting>& C = s_tabRows[1];
    // RESOLUTION and CD MUSIC are not here: the Options screen already has both (its resolution
    // box and the game's MUSIC switch). Sherman.ini still holds them.
    // BORDERLESS covers the monitor (a window without a frame the size of the screen); WINDOW
    // has a frame and title bar
    G.push_back({ "DISPLAY", { "BORDERLESS", "WINDOW" }, [] { return g_cfg.windowed ? 1 : 0; },
        [](int i) { g_cfg.windowed = i; SaveInt("Display", "Windowed", i); if (g_hwnd) SetupGameWindow(g_hwnd, 640, 480); } });
    G.push_back({ "VSYNC", onoff, [] { return g_cfg.vsync ? 1 : 0; }, [](int i) { g_cfg.vsync = i; SaveInt("Display", "VSync", i); } });
    static const std::vector<int> fps = { 0, 30, 60, 75, 90, 120, 144, 165, 240 };
    G.push_back({ "FRAME RATE LIMIT", { "DISABLED", "30", "60", "75", "90", "120", "144", "165", "240" },
        [] { return IndexOf(fps, g_cfg.fpsLimit); }, [](int i) { g_cfg.fpsLimit = fps[i]; SaveInt("Display", "FrameRateLimit", fps[i]); } });
    G.push_back({ "SHOW FPS", onoff, [] { return g_cfg.showFPS ? 1 : 0; },
        [](int i) { g_cfg.showFPS = i; SaveInt("Display", "ShowFPS", i); } });
    G.push_back({ "WIDESCREEN", onoff, [] { return g_cfg.widescreen ? 1 : 0; }, [](int i) { g_cfg.widescreen = i; SaveInt("Display", "Widescreen", i); } });
    G.push_back({ "FULL-SCREEN 3D", onoff, [] { return g_cfg.fill3D ? 1 : 0; }, [](int i) { g_cfg.fill3D = i; SaveInt("Display", "FullScreen3D", i); } });
    G.back().usable = [] { return g_cfg.widescreen != 0; };     // (without WIDESCREEN the 3D view stays in the 4:3 picture)
    G.push_back({ "HUD POSITION", { "MIDDLE", "BOTTOM LEFT", "BOTTOM RIGHT", "HIDDEN" }, [] { return g_cfg.hudPos; },
        [](int i) { static const char* n[] = { "Middle", "BottomLeft", "BottomRight", "Hidden" }; g_cfg.hudPos = i; Save("HUD", "Position", n[i]); } });
    G.back().usable = [] { return g_cfg.widescreen != 0; };     // (the HUD is the game's own in the 4:3 picture)
    G.push_back({ "HUD SCALE", { "LARGE", "MEDIUM", "SMALL" }, [] { return g_cfg.hudScale; },
        [](int i) { static const char* n[] = { "Large", "Medium", "Small" }; g_cfg.hudScale = i; Save("HUD", "Scale", n[i]); } });
    G.back().usable = [] { return g_cfg.widescreen != 0; };
    static const std::vector<int> msaa = { 0, 2, 4, 8 };
    G.push_back({ "ANTI-ALIASING", { "DISABLED", "MSAA 2X", "MSAA 4X", "MSAA 8X" }, [] { return IndexOf(msaa, g_cfg.msaa); },
        [](int i) { g_cfg.msaa = msaa[i]; SaveInt("Display", "MSAA", msaa[i]); g_rend.ResetScene(); } });
    static const std::vector<int> af = { 0, 1, 2, 4, 8, 16 };
    G.push_back({ "TEXTURE FILTERING", { "ORIGINAL", "TRILINEAR", "2X ANISO", "4X ANISO", "8X ANISO", "16X ANISO" },
        [] { return IndexOf(af, g_cfg.aniso); }, [](int i) { g_cfg.aniso = af[i]; SaveInt("Display", "AnisotropicFiltering", af[i]); } });
    G.push_back({ "CHARACTER DETAIL", { "ORIGINAL LOD", "ALWAYS FULL" }, [] { return g_cfg.disableLOD ? 1 : 0; },
        [](int i) { g_cfg.disableLOD = i; SaveInt("Display", "DisableLOD", i); }, "FROM THE NEXT MISSION" });
    // one setting for both: the original game's room culling only works with its own far plane,
    // and drawing every room is only worth it with no far plane
    G.push_back({ "DRAW DISTANCE", { "ORIGINAL", "UNLIMITED" }, [] { return g_cfg.drawDistance < 0 ? 0 : 1; },
        [](int i) {
            g_cfg.drawDistance = i ? 0.0f : -1.0f; g_cfg.roomCulling = i ? 0 : 1;
            Save("Display", "DrawDistance", i ? "Unlimited" : "Original"); SaveInt("Display", "RoomCulling", g_cfg.roomCulling);
        }, nullptr,
        [](int i) -> const char* { return i ? "UNLIMITED MAY SHOW VISUAL GLITCHES" : "FROM THE NEXT MISSION"; } });
    // DOME: the cloud sky on a dome fixed in the world, and painted sky gradients smoothed
    G.push_back({ "SKY", { "ORIGINAL", "DOME" }, [] { return g_cfg.skyDome ? 1 : 0; },
        [](int i) { g_cfg.skyDome = i; SaveInt("Display", "SkyDome", i); } });
    // WATER: SHADER draws the missions' water as moving, reflective water (see enhance.cpp)
    G.push_back({ "WATER", { "ORIGINAL", "SHADER" }, [] { return g_cfg.waterShader ? 1 : 0; },
        [](int i) { g_cfg.waterShader = i; SaveInt("Display", "WaterShader", i); } });
    // PIXEL LIGHTING: the maps' lights worked out for every pixel (see pixellight.cpp)
    G.push_back({ "PIXEL LIGHTING", { "DISABLED", "LIGHT SOURCES", "ALL LIGHTS" }, [] { return g_cfg.pixelLighting; },
        [](int i) { g_cfg.pixelLighting = i; SaveInt("Display", "PixelLighting", i); },
        nullptr, [](int i) -> const char* { return i == 2 ? "ADDS GLOWS WHERE NOTHING GIVES LIGHT" : nullptr; } });
    // DEPTH OF FIELD: the 3D view blurred with distance, sharp where the crosshair is (renderer.cpp);
    // the 3D view's depth buffer is made again, readable
    G.push_back({ "DEPTH OF FIELD", onoff, [] { return g_cfg.depthOfField ? 1 : 0; },
        [](int i) { g_cfg.depthOfField = i; SaveInt("Display", "DepthOfField", i); g_rend.ResetScene(); } });
    G.push_back({ "MOVIES", { "ORIGINAL", "FULL", "STRETCH", "SKIP" }, [] { return g_cfg.movieMode; },
        [](int i) { static const char* n[] = { "Original", "Full", "Stretch", "Skip" }; g_cfg.movieMode = i; Save("Display", "Movies", n[i]); },
        nullptr, [](int i) -> const char* { return i == 3 ? "SKIPS THE FILMS BEFORE THE TITLE SCREEN" : nullptr; } });
    // USE ALTERNATIVE ASSETS (the label as wide as the column allows)
    G.push_back({ "ALT. ASSETS", { "DISABLED", "ENABLED" }, [] { return g_cfg.useMods ? 1 : 0; },
        [](int i) { g_cfg.useMods = i; SaveInt("Mods", "UseAlternativeAssets", i); } });
    G.push_back(Bar("MUSIC VOLUME", 20, [] { int v = (g_cfg.musicVolume + 2) / 5; return v < 0 ? 0 : v > 20 ? 20 : v; },
        [](int v) { g_cfg.musicVolume = v * 5; SaveInt("Audio", "MusicVolume", v * 5); },
        [](int v) { return std::to_string(v * 5) + "%"; }));
    G.push_back({ "SPEAKERS", { "SURROUND", "STEREO" }, [] { return g_cfg.speakers; },
        [](int i) { static const char* n[] = { "Surround", "Stereo" }; g_cfg.speakers = i; Save("Audio", "Speakers", n[i]); },
        nullptr, [](int i) -> const char* { return i == 0 ? "ON 4, 5.1 OR 7.1 SPEAKERS (ELSE STEREO)" : nullptr; } });

    auto smooth = std::vector<std::string>{ "DISABLED", "LOW", "HIGH" };
    C.push_back(Bar("MOUSE-LOOK SPEED", 24, [] { return SpeedStep(g_cfg.mouseLookScale); },
        [](int v) { g_cfg.mouseLookScale = StepSpeed(v); char b[16]; snprintf(b, sizeof b, "%.3f", g_cfg.mouseLookScale); Save("Input", "MouseLookScale", b); },
        [](int v) { return Percent(StepSpeed(v)); }));
    C.push_back({ "RAW MOUSE INPUT", onoff, [] { return g_cfg.rawMouse ? 1 : 0; }, [](int i) { g_cfg.rawMouse = i; SaveInt("Input", "RawMouse", i); } });
    C.push_back({ "MOUSE SMOOTHING", smooth, [] { return g_cfg.mouseSmoothing; }, [](int i) { g_cfg.mouseSmoothing = i; SaveInt("Input", "MouseSmoothing", i); } });
    C.push_back(Bar("GAMEPAD LOOK", 24, [] { return SpeedStep(PadLookSpeed()); }, [](int v) { PadSetLookSpeed(StepSpeed(v)); },
        [](int v) { return Percent(StepSpeed(v)); }));
    C.push_back({ "GAMEPAD Y-AXIS", { "NORMAL", "INVERTED" }, [] { return PadInvertLook(); }, [](int i) { PadSetInvertLook(i); } });
    C.push_back({ "STICK SMOOTHING", smooth, [] { return PadSmoothing(); }, [](int i) { PadSetSmoothing(i); } });
    C.push_back({ "GAMEPAD MOVEMENT", { "ALWAYS RUN", "ANALOGUE" }, [] { return PadMovement(); }, [](int i) { PadSetMovement(i); } });
    C.push_back({ "GAMEPAD RUMBLE", { "ENABLED", "DISABLED" }, [] { return PadRumble() ? 0 : 1; }, [](int i) { PadSetRumble(i == 0); } });
    s_settings = s_tabRows[s_tab];
}
// ------------------------------------------------------------------ state
static DWORD s_optionsTick = 0;          // last time the Options background was shown
static bool s_page = false;              // the ADVANCED page is open
static bool s_escTaken = false;          // an Esc that closed the page or a list: its release is Sherman's too
static int s_open = -1;                  // which drop-down is open (-2 = the VIDEO resolution box)
static void ShowTab(int t) {
    if (t == s_tab) return;
    s_tab = t; s_open = -1;
    s_settings = s_tabRows[t];
}

static int s_scroll = 0;                 // first visible entry of the open list
static double s_mx = 0, s_my = 0;        // pointer in game pixels
static const char* s_note = nullptr; static DWORD s_noteTick = 0; static bool s_noteWarn = false;
static bool s_visible = false;
static int s_texShows = 0;               // what the overlay texture holds: 1 = title line, 2 = settings

// layout (game pixels), matching the Options screen
static const RECT kAdvBtn = { 30, 360, 257, 386 };          // left column, below GAME (the GAME button's size)
static const RECT kResBox = { 448, 273, 594, 290 };         // VIDEO: the resolution box
static const RECT kBack = { 25, 430, 156, 452 };            // where EXIT is
static const int kPanelX = 281, kPanelY = 60, kPanelW = 325, kPanelH = 360;
// the tabs: the Options screen's AUDIO button (x 29-257, y 93-118) and its line to the panel
// (rows 105-106); GENERAL there, CONTROLS 40 rows lower; the chosen tab's line joins the panel
static const int kTabArtRight = 257, kTabStep = 40;
static RECT TabRect(int t) { RECT r = { 29, 93 + t * kTabStep, 258, 119 + t * kTabStep }; return r; }
static const int kRowH = 17, kRowsY = kPanelY + 8, kBoxX = kPanelX + 160, kBoxW = 157, kBoxH = 15;
static const int kListRows = 12, kListRowH = 14;

static bool In(const RECT& r, double x, double y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
static RECT RowBox(int i) { RECT r = { kBoxX, kRowsY + i * kRowH, kBoxX + kBoxW, kRowsY + i * kRowH + kBoxH }; return r; }

static const std::vector<std::string>& OpenOpts() {
    static std::vector<std::string> res;
    if (s_open == -2) { res = ResolutionNames(); return res; }
    return s_settings[s_open].opts;
}
static int OpenValue() { return s_open == -2 ? ResolutionIndex() : s_settings[s_open].get(); }
static RECT OpenAnchor() { return s_open == -2 ? kResBox : RowBox(s_open); }
static RECT ListRect() {
    RECT a = OpenAnchor();
    int n = (int)OpenOpts().size(); int rows = n < kListRows ? n : kListRows;
    int h = rows * kListRowH + 2;
    RECT r = { a.left, a.bottom, a.right, a.bottom + h };
    if (r.bottom > H - 4) { r.bottom = a.top; r.top = a.top - h; }      // open upwards near the bottom
    return r;
}

// ------------------------------------------------------------------ drawing
static void DrawButton(const RECT& r, const char* label, bool hot, bool selected) {
    Fill(r.left, r.top, r.right - r.left, r.bottom - r.top, selected ? RGBA(0, 150, 146) : cBtnFill);
    Frame(r.left, r.top, r.right - r.left, r.bottom - r.top, cBtnEdge);
    TextCentred(r.left, r.top, r.right - r.left, r.bottom - r.top, label, hot ? cTextHi : (selected ? RGBA(220, 255, 255) : cBtnText));
}
// a section button exactly as the Options screen's own (its GAME button's pixels), with the
// game's label colour
static const RECT kGameBtnArt = { 30, 307, 257, 333 };
static void DrawSectionButton(int x, int y, const char* label, bool hot) {
    int w = kGameBtnArt.right - kGameBtnArt.left, h = kGameBtnArt.bottom - kGameBtnArt.top;
    // GAME's right end is open where its line to the panel leaves (rows 11-14); a button with
    // no line is closed there like the rest of its right end (row 10)
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int sj = (j >= 11 && j <= 14 && i >= w - 4) ? 10 : j;
            uint32_t p = s_bg.px[(kGameBtnArt.top + sj) * W + kGameBtnArt.left + i];
            Put(x + i, y + j, p | 0xff000000u);
        }
    TextCentred(x, y, w, h, label, hot ? cTextHi : RGBA(0, 223, 222));
}
static void DrawBox(const RECT& r, const char* value, bool hot, bool grey = false) {
    // greyed: the game's own greyed look (as its resolution box in a window), dark and unlit
    Fill(r.left, r.top, r.right - r.left, r.bottom - r.top, grey ? RGBA(0, 52, 51) : cBoxFill);
    Frame(r.left, r.top, r.right - r.left, r.bottom - r.top, grey ? cTextDim : hot ? cTextHi : cBtnEdge);
    // arrow block, as on the game's own box
    int ax = r.right - 14;
    Fill(ax, r.top + 1, 13, r.bottom - r.top - 2, grey ? RGBA(0, 69, 86) : cArrow);
    for (int j = 0; j < 5; j++) Fill(ax + 2 + j, r.top + 5 + j, 9 - 2 * j, 1, RGBA(0, 30, 40));
    Text(r.left + 4, r.top + (r.bottom - r.top - s_font.cell) / 2 + 1, value, grey ? cTextDim : hot ? cTextHi : cBoxText);
}
static void DrawList() {
    if (s_open == -1) return;
    const auto& opts = OpenOpts();
    RECT lr = ListRect();
    Fill(lr.left, lr.top, lr.right - lr.left, lr.bottom - lr.top, cListFill);
    Frame(lr.left, lr.top, lr.right - lr.left, lr.bottom - lr.top, cBtnEdge);
    int n = (int)opts.size(), rows = n < kListRows ? n : kListRows, cur = OpenValue();
    for (int k = 0; k < rows; k++) {
        int i = s_scroll + k; if (i >= n) break;
        int y = lr.top + 1 + k * kListRowH;
        bool hot = s_mx >= lr.left && s_mx < lr.right - (n > rows ? 8 : 0) && s_my >= y && s_my < y + kListRowH;
        if (hot) Fill(lr.left + 1, y, lr.right - lr.left - 2, kListRowH, cListHi);
        Text(lr.left + 4, y + (kListRowH - s_font.cell) / 2 + 1, opts[i].c_str(), i == cur ? cTextHi : cText);
    }
    if (n > rows) {                               // scroll bar
        int bx = lr.right - 7, bh = lr.bottom - lr.top - 2;
        Fill(bx, lr.top + 1, 6, bh, RGBA(0, 60, 60));
        int th = std::max(8, bh * rows / n), ty = lr.top + 1 + (bh - th) * s_scroll / std::max(1, n - rows);
        Fill(bx, ty, 6, th, cArrow);
    }
}
// Does the game's pointer (its picture, from the mouse position down and right) overlap r? Sherman's
// drawing there covers the pointer the game drew, so the pointer is drawn again on top.
static bool CursorTouches(const RECT& r) {
    int w = s_cursor.w ? s_cursor.w : 2, h = s_cursor.w ? s_cursor.h : 8;
    return s_mx + w > r.left && s_mx < r.right && s_my + h > r.top && s_my < r.bottom;
}
static void DrawCursor() {
    if (g_rend.GamePointerShown()) return;   // (Sherman draws the game's pointer on top of everything)
    if (!s_cursor.w) { Fill((int)s_mx, (int)s_my, 2, 8, cTextHi); return; }
    Blit(s_cursor, (int)s_mx, (int)s_my);
}

static void DrawOptionsAdditions() {
    ClearCanvas();
    bool hotAdv = In(kAdvBtn, s_mx, s_my) && s_open == -1;
    // connector line like the other section buttons
    DrawSectionButton(kAdvBtn.left, kAdvBtn.top, "ADVANCED", hotAdv);
    ListModes();
    std::string cur = ResolutionNames()[ResolutionIndex()];
    DrawBox(kResBox, cur.c_str(), In(kResBox, s_mx, s_my) && s_open == -1);
    DrawList();
    // the game's own pointer is under these, so draw one on top while it is over them
    if (s_open != -1 || CursorTouches(kAdvBtn) || CursorTouches(kResBox)) DrawCursor();
}

// The ADVANCED page's background: the Options picture with its own buttons and boxes taken off.
// Behind Sherman's settings box the soldiers are rebuilt from the title screen's picture
// (mm_bg, the same image without the Options screen's boxes), in the style of the original
// boxes: tinted teal, every other line dark. Where the title screen's "SIX" covers the back
// soldier's head, the Options picture (which has no logo) supplies it instead; the few pixels
// where both have something on top are filled in from around them.
static std::vector<uint32_t> s_pageBg, s_pageBgBig;
static int s_bigW = 0, s_bigH = 0;
static void BuildPageBackground() {
    if (!s_pageBg.empty()) return;
    s_pageBg = s_bg.px;
    const std::vector<uint16_t>& mm = s_bgRaw[SCREEN_TITLE];
    bool haveTitle = mm.size() == (size_t)W * H;
    auto c565 = [](uint16_t p, int& r, int& g, int& b) { r = (p >> 11) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3; };
    auto rgb = [](uint32_t p, int& r, int& g, int& b) { r = p & 255; g = (p >> 8) & 255; b = (p >> 16) & 255; };
    auto isUIpx = [](int r, int g, int b) { return g > 60 && b > 60 && r < g / 2 && abs(g - b) < 50; };
    std::vector<uint8_t> ui((size_t)W * H, 0), uid((size_t)W * H, 0), logo((size_t)W * H, 0);
    for (int i = 0; i < W * H; i++) { int r, g, b; rgb(s_bg.px[i], r, g, b); ui[i] = isUIpx(r, g, b); }
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {           // the Options screen's buttons and lines, grown by a pixel
        bool v = false;
        for (int dy = -1; dy <= 1 && !v; dy++) for (int dx = -1; dx <= 1 && !v; dx++) {
            if (dx && dy) continue;
            int xx = x + dx, yy = y + dy;
            if (xx >= 0 && yy >= 0 && xx < W && yy < H && ui[yy * W + xx]) v = true;
        }
        uid[y * W + x] = v;
    }
    // the title logo where it reaches into the settings box (and its outline: grown by 3 pixels)
    if (haveTitle) {
        const int logoBottom = g_missionPack ? 215 : 200;        // Eagle Watch: "MISSION PACK: EAGLE WATCH" under it
        for (int y = 30; y < logoBottom; y++) for (int x = 250; x < 360; x++) {
            int r, g, b, r2, g2, b2; c565(mm[y * W + x], r, g, b); c565(mm[(y + 1) * W + x], r2, g2, b2);
            auto lg = [](int r, int g, int b) { return (r > g + 50 && r > 90) || (r > 150 && g > 150 && b > 150); };
            if (lg(r, g, b) || lg(r2, g2, b2)) logo[y * W + x] = 1;
        }
        for (int it = 0; it < 3; it++) {
            std::vector<uint8_t> l2 = logo;
            for (int y = 30; y < logoBottom; y++) for (int x = 250; x < 360; x++)
                if (logo[(y - 1) * W + x] || logo[(y + 1) * W + x] || logo[y * W + x - 1] || logo[y * W + x + 1]) l2[y * W + x] = 1;
            logo.swap(l2);
        }
    }
    // brightness of the picture behind the box, on the bright lines
    static const RECT tinted[3] = { { 282, 95, 605, 188 }, { 282, 201, 605, 296 }, { 282, 308, 605, 382 } };
    auto fromOptions = [&](int x, int y) {
        int r, g, b; rgb(s_bg.px[y * W + x], r, g, b);
        for (auto& t : tinted) if (x >= t.left && x < t.right && y >= t.top && y < t.bottom) return std::max(0.0, (g - 4) / 0.68);
        return (r + g + b) / 3.0;
    };
    const int x0 = kPanelX, x1 = std::min(W, kPanelX + kPanelW + 3), y0 = kPanelY, y1 = kPanelY + kPanelH;
    std::vector<double> L((size_t)W * H, 0.0);
    std::vector<uint8_t> hole((size_t)W * H, 0);
    for (int y = y0; y < y1; y += 2) for (int x = x0; x < x1; x++) {
        int i = y * W + x;
        if (haveTitle && !logo[i]) {
            int r1, g1, b1, r2, g2, b2; c565(mm[i], r1, g1, b1); c565(mm[(y + 1 < H ? y + 1 : y) * W + x], r2, g2, b2);
            L[i] = ((2 * r1 + r2) + (2 * g1 + g2) + (2 * b1 + b2)) / 6.0;   // a dim line and the bright one below it
        } else if (!uid[i]) L[i] = fromOptions(x, y);
        else hole[i] = 1;
    }
    for (int it = 0; it < 60; it++) {                                    // fill the rest from around it
        bool any = false;
        for (int y = y0; y < y1; y += 2) for (int x = x0; x < x1; x++) {
            int i = y * W + x;
            if (!hole[i]) continue;
            double acc = 0; int n = 0;
            const int nb[4][2] = { { 0, -2 }, { 0, 2 }, { -1, 0 }, { 1, 0 } };
            for (auto& d : nb) {
                int xx = x + d[0], yy = y + d[1];
                if (xx < x0 || xx >= x1 || yy < y0 || yy >= y1) continue;
                if (!hole[yy * W + xx]) { acc += L[yy * W + xx]; n++; }
            }
            if (n) { L[i] = acc / n; hole[i] = 0; any = true; }
        }
        if (!any) break;
    }
    auto cl = [](double v) { return v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5); };
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        double l = L[(y & ~1) * W + x];
        s_pageBg[y * W + x] = (y & 1) ? RGBA(0, 0, 0) : RGBA(cl(0.16 * l), cl(0.68 * l + 4), cl(0.67 * l + 3));
    }
    // left of the box: the Options picture without its section buttons and their lines; what
    // they covered (part of the gun) comes from the title picture, lined like the rest
    for (int y = 55; y < 460; y++) for (int x = 0; x < kPanelX; x++) {
        int i = y * W + x;
        if (!uid[i]) continue;
        uint32_t v = RGBA(0, 0, 0);
        if (haveTitle && g_missionPack) {
            // Eagle Watch's picture is lit there (the tower), not lined: the title picture as it is
            // (its logo's colours, should any reach this far, from the nearest pixel left of them)
            auto lgPx = [&](int xx) { int r, g, b; c565(mm[y * W + xx], r, g, b);
                                      return (r > g + 50 && r > 90) || (r > 150 && g > 150 && b > 150); };
            if (logo[i] || lgPx(x)) {
                // the logo or its dark outline (it reaches the box beside the tabs): the Options
                // picture instead, from the nearest pixel left of its buttons and lines
                int xx = x;
                while (xx > 0 && uid[y * W + xx]) xx--;
                v = s_bg.px[y * W + xx] | 0xff000000u;
            } else {
                int r, g, b; c565(mm[i], r, g, b);
                v = RGBA(r, g, b);
            }
        } else if (haveTitle && !(y & 1)) {
            int r1, g1, b1, r2, g2, b2; c565(mm[i], r1, g1, b1); c565(mm[(y + 1) * W + x], r2, g2, b2);
            bool lg = (r1 > g1 + 50 && r1 > 90) || (r1 > 150 && g1 > 150 && b1 > 150) || (r2 > g2 + 50 && r2 > 90) || (r2 > 150 && g2 > 150 && b2 > 150);
            if (!lg) v = RGBA(std::min(255, (2 * r1 + r2) / 2), std::min(255, (2 * g1 + g2) / 2), std::min(255, (2 * b1 + b2) / 2));
        }
        s_pageBg[i] = v;
    }
    // the tabs: the Options screen's AUDIO button with its right edge closed (the edge it has
    // rows 103 and 108 continued over the opening its link leaves at rows 104-107); the area
    // around it is the Options picture's own black, so nothing of the title picture shows there
    for (int t = 0; t < 2; t++)
        for (int y = 86; y < 125; y++) for (int x = 20; x <= kPanelX; x++) {
            int sy = (y >= 104 && y <= 107 && x >= 254) ? 103 : y;
            if (x <= kTabArtRight) s_pageBg[(y + t * kTabStep) * W + x] = s_bg.px[sy * W + x];
            else if (!g_missionPack) s_pageBg[(y + t * kTabStep) * W + x] = RGBA(0, 0, 0);
            // (Eagle Watch's picture has the tower there, not black: it stays. Where the AUDIO
            // button's link ran, rows 101-110 between the button and the box, it is blended from
            // the Options picture's rows just above and below the link; the title picture has its
            // logo there)
            else if (t == 0 && y >= 101 && y <= 110) {
                uint32_t a = s_bg.px[100 * W + x], b = s_bg.px[111 * W + x], o = 0xff000000u;
                double w = (y - 100) / 11.0;
                for (int sh = 0; sh < 24; sh += 8)
                    o |= (uint32_t)(((a >> sh) & 255) * (1 - w) + ((b >> sh) & 255) * w + 0.5) << sh;
                s_pageBg[y * W + x] = o;
            } else if (t == 0 && uid[y * W + x]) {
                // the Options box's own edge beside the button: the Options picture just left of it
                int xx = x;
                while (xx > kTabArtRight + 1 && uid[y * W + xx]) xx--;
                if (!uid[y * W + xx]) s_pageBg[y * W + x] = s_bg.px[y * W + xx];
            }
        }
}
// ...scaled smoothly to the canvas size, like the game's own pictures
static void PageBackgroundToCanvas() {
    BuildPageBackground();
    if (s_bigW != CW || s_bigH != CH || s_pageBgBig.size() != (size_t)CW * CH) {
        s_bigW = CW; s_bigH = CH;
        s_pageBgBig.resize((size_t)CW * CH);
        for (int Y = 0; Y < CH; Y++) {
            double fy = (Y + 0.5) * H / CH - 0.5; if (fy < 0) fy = 0;
            int y0 = (int)fy, y1 = y0 + 1 < H ? y0 + 1 : y0; double wy = fy - y0;
            for (int X = 0; X < CW; X++) {
                double fx = (X + 0.5) * W / CW - 0.5; if (fx < 0) fx = 0;
                int x0 = (int)fx, x1 = x0 + 1 < W ? x0 + 1 : x0; double wx = fx - x0;
                uint32_t p00 = s_pageBg[y0 * W + x0], p01 = s_pageBg[y0 * W + x1], p10 = s_pageBg[y1 * W + x0], p11 = s_pageBg[y1 * W + x1];
                uint32_t o = 0xff000000u;
                for (int sh = 0; sh < 24; sh += 8) {
                    double v = ((p00 >> sh) & 255) * (1 - wx) * (1 - wy) + ((p01 >> sh) & 255) * wx * (1 - wy) +
                               ((p10 >> sh) & 255) * (1 - wx) * wy + ((p11 >> sh) & 255) * wx * wy;
                    o |= (uint32_t)(v + 0.5) << sh;
                }
                s_pageBgBig[(size_t)Y * CW + X] = o;
            }
        }
    }
    memcpy(s_canvas.data(), s_pageBgBig.data(), s_pageBgBig.size() * 4);
}

// ------------------------------------------------------------------ bars (speeds, volume)
// Drawn like the Options screen's volume bars: an arrow at each end, lit segments between.
static const int kBarArrow = 12;
static void BarLayout(const RECT& b, int steps, int& x0, int& seg) {
    int room = (b.right - b.left) - 2 * kBarArrow - 4;
    seg = (room + 1) / steps;                    // a segment and its gap
    x0 = b.left + kBarArrow + 2 + (room - (seg * steps - 1)) / 2;
}
static void DrawArrow(int x, int y, int h, bool left, bool hot) {
    Fill(x, y, kBarArrow, h, hot ? RGBA(0, 170, 168) : cArrow);
    Frame(x, y, kBarArrow, h, hot ? cTextHi : cBtnEdge);
    int cy = y + h / 2;
    for (int j = 0; j < 4; j++) {               // a dark triangle pointing out
        int len = 1 + j * 2;
        int xx = left ? x + 3 + j : x + kBarArrow - 4 - j;
        Fill(xx, cy - j, 1, len, RGBA(0, 30, 40));
    }
}
static void DrawBar(const RECT& b, int v, int steps, bool hot) {
    int h = b.bottom - b.top;
    Fill(b.left, b.top, b.right - b.left, h, RGBA(0, 20, 22));
    DrawArrow(b.left, b.top, h, true, hot && s_mx < b.left + kBarArrow);
    DrawArrow(b.right - kBarArrow, b.top, h, false, hot && s_mx >= b.right - kBarArrow);
    int x0, seg; BarLayout(b, steps, x0, seg);
    for (int k = 0; k < steps; k++)
        Fill(x0 + k * seg, b.top + 2, seg - 1, h - 4, k < v ? (hot ? cTextHi : RGBA(56, 252, 248)) : RGBA(0, 70, 70));
}
static std::string s_noteBuf;
static void SetBar(int row, int v) {
    Setting& st = s_settings[row];
    v = std::max(0, std::min(v, st.bar));
    if (v != st.get()) st.set(v);
    s_noteBuf = std::string(TR(st.name)) + " " + (st.barText ? st.barText(st.get()) : std::to_string(st.get()));
    s_note = s_noteBuf.c_str(); s_noteTick = plat::TickCount(); s_noteWarn = false;
}
// a click on a bar: the arrows step it, a segment sets it
static void BarClick(int row, double gx) {
    Setting& st = s_settings[row];
    RECT b = RowBox(row);
    if (gx < b.left + kBarArrow) { SetBar(row, st.get() - 1); return; }
    if (gx >= b.right - kBarArrow) { SetBar(row, st.get() + 1); return; }
    int x0, seg; BarLayout(b, st.bar, x0, seg);
    int k = (int)floor((gx - x0) / seg);
    SetBar(row, k < 0 ? 0 : k + 1);
}
static int BarRowAt(double gx, double gy) {
    if (!s_page || s_open != -1) return -1;
    for (size_t i = 0; i < s_settings.size(); i++) if (s_settings[i].bar && RowUsable(s_settings, i) && In(RowBox((int)i), gx, gy)) return (int)i;
    return -1;
}

static void DrawPage() {
    PageBackgroundToCanvas();
    Title(27, 20, "ADVANCED");
    // section button and panel, as on the Options screen
    // the tab and its line to the panel are the Options screen's own AUDIO button (put back into
    // the background); its line enters the panel through an opening in the panel's edge
    static const char* tabs[2] = { "GENERAL", "CONTROLS" };
    for (int t = 0; t < 2; t++) {
        RECT r = TabRect(t);
        bool hot = s_open == -1 && In(r, s_mx, s_my);
        TextCentred(kGameBtnArt.left, r.top, kGameBtnArt.right - kGameBtnArt.left, kGameBtnArt.bottom - kGameBtnArt.top, tabs[t],
                    t == s_tab ? RGBA(0, 223, 222) : hot ? cTextHi : RGBA(0, 120, 118));
    }
    Frame(kPanelX, kPanelY, kPanelW, kPanelH, cBtnEdge);
    {   // the chosen tab's link to the panel, exactly the Options screen's AUDIO link: its edge
        // opens into a lined channel (rows 104-107) that enters the panel through its edge
        int dy = s_tab * kTabStep;
        for (int y = 104; y <= 107; y++) for (int x = 254; x <= kPanelX; x++) Put(x, y + dy, s_bg.px[y * W + x] | 0xff000000u);
    }
    for (size_t i = 0; i < s_settings.size(); i++) {
        RECT b = RowBox((int)i);
        bool usable = RowUsable(s_settings, i);
        bool rowHot = usable && s_open == -1 && s_my >= b.top && s_my < b.bottom && s_mx >= kPanelX && s_mx < kPanelX + kPanelW;
        Text(kPanelX + 12, b.top + (kBoxH - s_font.cell) / 2 + 1, s_settings[i].name, !usable ? cTextDim : rowHot ? cTextHi : cText);
        int v = s_settings[i].get();
        if (s_settings[i].bar) DrawBar(b, v, s_settings[i].bar, rowHot && In(b, s_mx, s_my));
        else DrawBox(b, s_settings[i].opts[v].c_str(), rowHot && In(b, s_mx, s_my), !usable);
    }
    if (s_note && plat::TickCount() - s_noteTick < (s_noteWarn ? 8000u : 4000u)) {
        Text(kPanelX + 12, kPanelY + kPanelH + 6, s_note, s_noteWarn ? RGBA(255, 200, 40) : cTextDim);
    }
    DrawButton(kBack, "BACK", In(kBack, s_mx, s_my) && s_open == -1, false);
    DrawList();
    DrawCursor();
}

// ------------------------------------------------------------------ REMAP CONTROLS: the GAMEPAD page
// The game's REMAP CONTROLS screen gets two buttons under its panel, KEYBOARD & MOUSE and GAMEPAD,
// in the game's own button style; the page not shown is greyed. The GAMEPAD page is the same
// screen with the controller's inputs in the key column: clicking a row (or pressing A on it)
// waits for a controller input to bind to that action. ACCEPT keeps the changes, CANCEL drops
// them and DEFAULT (on the GAMEPAD page) restores the controller's defaults; all as the game's
// keyboard page does. The game's own screen object tells which section shows (+0x4c).
uint8_t* GameRemapScreen();
const char* PadInputName(int in);
int PadInputCount();
void PadDefaultBindings(int* bind, int* lng);
void PadGetBindings(int* bind, int* lng);
void PadSetBindings(const int* bind, const int* lng, bool save);
int PadShKey(int i); void PadSetShKey(int i, int vk); void PadShPreset(int preset, int* out);   // Sherman's keyboard actions' keys
void PadDefaultPlan(int* plan); void PadGetPlan(int* plan); void PadSetPlan(const int* plan, bool save);
bool PadPlanIsDefault(const int* plan); bool PadGetCustomPlan(int* plan);
bool PadLastUsed();
bool PadIsDefault(const int* bind, const int* lng);
bool PadGetCustom(int* bind, int* lng);
int KeyPresetNow(); void KeySaveCustomIfAny(); bool KeyCustomKnown();
static int PresetCount();
bool KeyHasAction(int a);
extern int g_keyPresetReq;
extern const int kRemapRows[6][12];
extern const int kRemapCount[7];

static uint8_t* s_remap = nullptr;               // the screen while it shows
static bool s_remapClosing = false;              // ACCEPT or CANCEL pressed: the screen is going
static int32_t s_openKeys[256];                  // the key table when the screen opened (CANCEL puts it back
static bool s_openKeysKnown = false;              //  always: see CANCEL in the remap event hook)
bool KeyTableCopy(int32_t* out); bool KeyTableSet(const int32_t* t);
static bool s_padPage = false;                   // the GAMEPAD page shows
static int s_capRow = -1;                        // the row waiting for a controller input (or, on the keyboard page, for a key in one of Sherman's rows)
static int s_capIn = -1;                         // ... the controller input being held for it
static DWORD s_capT0 = 0; static bool s_capLong = false;
static const DWORD kLongCapture = 3000;          // held this long when bound: a long press
static int s_pend[32], s_pendL[32];              // the bindings being edited (short and long presses)
static int s_pendSh[SH_KEYS] = {};               // the keys of Sherman's keyboard actions being edited (GOCODE MENU, NEXT / PREVIOUS WEAPON, ...)
static int s_planPend[32], s_openPlan[32];        // the controller's PLANNING bindings being edited / as they were
static bool s_pendDirty = false, s_keyDirty = false;
static int s_openBind[32], s_openLong[32], s_openSh[SH_KEYS] = {};   // as they were when the screen opened (for CANCEL)
static const RECT kKMBtn = { 241, 429, 374, 453 }, kPadBtn = { 386, 429, 519, 453 };   // below the panel, like ACCEPT/CANCEL/DEFAULT
static const RECT kPanel = { 164, 78, 519, 368 };
// PRESET: a drop-down below the panel (KEYBOARD & MOUSE: CLASSIC, MODERN, CUSTOM; GAMEPAD:
// DEFAULT, CUSTOM). It shows which preset the controls are now; changing any control makes it CUSTOM.
static const RECT kPresetBox = { 330, 396, 519, 412 };
static bool s_presetOpen = false;
static int s_keyPresetShown = -1;                // (worked out when the screen draws: 0 CLASSIC, 1 MODERN, 2 CUSTOM)
static const int kKeyX = 173, kKeyW = 89, kRowY0 = 87, kRowPitch = 23, kRowHgt = 19, kRowW = 337;
static RECT KeyBox(int row) { RECT r = { kKeyX, kRowY0 + row * kRowPitch, kKeyX + kKeyW, kRowY0 + row * kRowPitch + kRowHgt }; return r; }
static RECT RowRect(int row) { RECT r = { kKeyX, kRowY0 + row * kRowPitch, kKeyX + kRowW, kRowY0 + row * kRowPitch + kRowHgt }; return r; }
static int RemapSection() { int c = s_remap ? *(int*)(s_remap + 0x4c) : -1; return c >= 0 && c < 7 ? c : -1; }

// Sherman's own actions, in empty rows under the game's: GOCODE MENU (TEAM, both pages: hold
// it for a menu of go codes), NEXT / PREVIOUS WEAPON/ITEM (ACTION: slots 1, 2, 3, 4 in turn),
// NEXT WEAPON (ACTION: the weapon slots 1 and 2), NEXT ITEM (ACTION: the item slots 3 and 4;
// those two each go back to the one chosen last) and ADVANCED MENU (OPTION)
struct ExtraRow { int sec, row, action; bool padOnly; const char* label; int sh; };
static const ExtraRow kExtraRows[] = { { 1, 8, 101, false, "Next Weapon/Item", SH_NEXT_WEAPON }, { 1, 9, 103, false, "Previous Weapon/Item", SH_PREV_WEAPON },
                                       { 2, 10, 100, false, "GoCode Menu", SH_GOCODE }, { 5, 4, 104, false, "Advanced Menu", SH_GFXMENU },
                                       { 1, 10, 106, false, "Next Weapon", SH_NEXT_WPN_ONLY }, { 1, 11, 105, false, "Next Item", SH_NEXT_EQUIP } };
// PLANNING on the GAMEPAD page: its 12 rows are the planning map's keys; the first 4 (moving the
// map) are the right stick's
static const char* const kPlanStick[4] = { "RS UP", "RS DOWN", "RS LEFT", "RS RIGHT" };
static std::string PlanRowText(int row) {
    if (row < 4) return kPlanStick[row];
    for (int k = 0; k < PadInputCount(); k++) if (s_planPend[k] == 200 + row) return PadInputName(k);
    return "--------";
}
static void ClearMouseGameKey(int vk);           // (below: a game action that had this key, wheel or button loses it)
static std::string KeyLabel(int vk);
static int VkGameCode(int vk);
// one of Sherman's rows given a key (or wheel, or mouse button): the key moves there, and any other
// row that had it, Sherman's or the game's, is left without it (nothing else changes)
static void SetShKey(int i, int vk) {
    if (vk) for (int j = 0; j < SH_KEYS; j++) if (j != i && s_pendSh[j] == vk) {
        s_pendSh[j] = 0; PadSetShKey(j, 0);
        Log("menu: REMAP CONTROLS: %s taken from another of Sherman's rows", KeyLabel(vk).c_str());
    }
    s_pendSh[i] = vk; s_keyDirty = true; s_capRow = -1; PadSetShKey(i, vk); ClearMouseGameKey(vk);
}
static const ExtraRow* ExtraAt(int sec, int row, bool pad) {
    for (auto& e : kExtraRows) if (e.sec == sec && e.row == row && (pad || !e.padOnly)) return &e;
    return nullptr;
}
static int RowCount(int sec, bool pad) {
    if (sec < 0 || sec > 6) return 0;
    int n = kRemapCount[sec];
    for (auto& e : kExtraRows) if (e.sec == sec && (pad || !e.padOnly) && e.row + 1 > n) n = e.row + 1;
    return n;
}
static int RowAction(int sec, int row) {
    if (sec < 0 || sec > 5) return 0;
    if (const ExtraRow* e = ExtraAt(sec, row, true)) return e->action;
    return row < kRemapCount[sec] ? kRemapRows[sec][row] : 0;
}
// a key's name as the game's key boxes show them (capitals)
static std::string KeyLabel(int vk) {
    switch (vk) {
    case 0: return "--------";
    case VK_MBUTTON: return "MIDDLE MOUSE"; case VK_XBUTTON1: return "MOUSE 4"; case VK_XBUTTON2: return "MOUSE 5";
    case kWheelUp: return "WHEEL UP"; case kWheelDown: return "WHEEL DOWN";
    }
    char b[64] = {};
    UINT sc = plat::KeyScanCode(vk);
    bool ext = vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT ||
               vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_DIVIDE;
    if (!sc || !plat::KeyNameText(sc, ext, b, sizeof b)) snprintf(b, sizeof b, "KEY %d", vk);
    std::string s = b;
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    if (s.size() > 11) s = s.substr(0, 11);
    return s;
}
// a label in the game's own row style (dark letters on its teal row)
static void RowLabel(int row, const char* text) {
    const Font& f = s_btnFont.cell ? s_btnFont : s_font;
    RECT r = RowRect(row);
    TextF(f, kKeyX + kKeyW + 9, r.top + 3, text, RGBA(0, 16, 8));
}

// a label in the game's button font, its capitals starting at row capY (impact14's capitals are
// rows 2-12 of its cell). The font's own "&" is a small lower-case-height sign; a capital-height
// one in the same 2-pixel strokes is drawn instead.
static const char* kAmp[11] = { "..###...", ".##.##..", ".##.##..", ".##.##..", "..###...", ".####.##",
                                "##.####.", "##..##..", "##..###.", "#######.", ".###.##." };
static int BtnWidthRaw(const Font& f, const char* t) { int w = 0; for (; *t; t++) w += *t == '&' ? 9 : f.Advance((unsigned char)*t); return w; }
static int BtnWidth(const Font& f, const char* t) { return BtnWidthRaw(f, Disp(t).c_str()); }
static void BtnText(int x, int w, int capY, const char* label, uint32_t c) {
    const Font& f = s_btnFont.cell ? s_btnFont : s_font;
    std::string d = Disp(label); const char* t = d.c_str();
    int cx = x + (w - BtnWidthRaw(f, t)) / 2;
    for (; *t; t++) {
        if (*t == '&') {
            for (int j = 0; j < 11; j++) for (int i = 0; i < 8; i++) if (kAmp[j][i] == '#') Put(cx + i, capY + j, c);
            cx += 9;
            continue;
        }
        char one[2] = { *t, 0 };
        TextRaw(f, cx, capY - 2, one, c);
        cx += f.Advance((unsigned char)*t);
    }
}
// a button exactly as the game draws its own (ACCEPT, CANCEL, DEFAULT); greyed when not chosen
static void DrawGameButton(const RECT& r, const char* label, bool chosen, bool hot) {
    int x = r.left, y = r.top, w = r.right - r.left, h = r.bottom - r.top;
    uint32_t edge = chosen ? RGBA(56, 252, 248) : RGBA(0, 110, 108), low = chosen ? RGBA(0, 180, 176) : RGBA(0, 80, 78);
    uint32_t fill = chosen ? RGBA(0, 92, 88) : RGBA(0, 40, 38), dark = chosen ? RGBA(8, 24, 24) : RGBA(4, 14, 14);
    Fill(x, y, w, h, fill);
    Frame(x, y, w, h, edge);
    Fill(x + 1, y + h - 1, w - 2, 1, low);
    Frame(x + 2, y + 2, w - 4, h - 4, dark);
    BtnText(x, w, y + 6, label, chosen ? RGBA(56, 252, 248) : (hot ? cTextHi : RGBA(0, 130, 128)));
}
static void DrawKeyBox(int row, const char* text, bool waiting, bool dim) {
    RECT b = KeyBox(row);
    if (waiting && s_remapHi.w) Blit(s_remapHi, b.left, b.top);
    else {
        Fill(b.left, b.top, kKeyW, kRowHgt, RGBA(0, 24, 24));
        Frame(b.left, b.top, kKeyW, kRowHgt, RGBA(16, 108, 104));
    }
    if (text) BtnText(b.left, kKeyW, b.top + 5, text, dim ? RGBA(0, 110, 108) : RGBA(56, 252, 248));
}

static void RemapOpened() {
    // (the pages are tabs: the screen opens on the one shown last, whatever was used since)
    s_capRow = -1; s_capIn = -1; s_presetOpen = false;
    PadGetBindings(s_pend, s_pendL);
    void KeyShermanModernUpdate(); KeyShermanModernUpdate();   // (camera.cpp: MODERN's earlier Sherman keys: today's)
    for (int i = 0; i < SH_KEYS; i++) s_pendSh[i] = s_openSh[i] = PadShKey(i);
    PadGetPlan(s_planPend); memcpy(s_openPlan, s_planPend, sizeof s_planPend);
    memcpy(s_openBind, s_pend, sizeof s_pend); memcpy(s_openLong, s_pendL, sizeof s_pendL);
    s_pendDirty = s_keyDirty = false;
    s_openKeysKnown = KeyTableCopy(s_openKeys);
    Log("menu: REMAP CONTROLS (%s page)", s_padPage ? "GAMEPAD" : "KEYBOARD & MOUSE");
}
// what a row's controller box shows: the input with that action, "(L)" for a long press
static std::string PadRowText(int a) {
    for (int k = 0; k < PadInputCount(); k++) if (s_pend[k] == a) return PadInputName(k);
    for (int k = 0; k < PadInputCount(); k++) if (s_pendL[k] == a) return std::string(TR(PadInputName(k))) + " (L)";
    return "--------";
}

static int MouseOnlyKeyOf(int action);           // (below)
static void DrawRemapAdditions() {
    ClearCanvas();
    bool over = false;
    bool hk = In(kKMBtn, s_mx, s_my), hp = In(kPadBtn, s_mx, s_my);
    DrawGameButton(kKMBtn, "KEYBOARD & MOUSE", !s_padPage, hk);
    DrawGameButton(kPadBtn, "GAMEPAD", s_padPage, hp);
    over = CursorTouches(kKMBtn) || CursorTouches(kPadBtn);
    int sec = RemapSection();
    if (s_padPage && sec >= 0) {
        int n = RowCount(sec, true);
        for (int i = 0; i < n; i++) {
            if (sec == 6) {                                    // the planning map's keys
                if (i == s_capRow && i >= 4) {
                    std::string t = s_capIn >= 0 ? PadInputName(s_capIn) : "";
                    DrawKeyBox(i, t.empty() ? nullptr : t.c_str(), true, false);
                } else DrawKeyBox(i, PlanRowText(i).c_str(), false, i < 4);
                continue;
            }
            if (const ExtraRow* e = ExtraAt(sec, i, true)) RowLabel(i, e->label);
            if (i == s_capRow) {
                std::string t = s_capIn >= 0 ? std::string(TR(PadInputName(s_capIn))) + (s_capLong ? " (L)" : "") : "";
                DrawKeyBox(i, t.empty() ? nullptr : t.c_str(), true, false);
            } else DrawKeyBox(i, PadRowText(RowAction(sec, i)).c_str(), false, false);
        }
        over = over || CursorTouches(kPanel);
    } else if (sec == 6 && s_keyPresetShown != 0) {
        // the keyboard page, PLANNING: with MODERN (or a CUSTOM set) Sherman's planning keys
        // (input.cpp), pressing the planning screen's own for them
        // (the letters by their place on the keyboard, named as the layout in use names them)
        extern const uint8_t kPlanScan[8];
        static const char* const kPlanKeys[12] = { "W", "S", "A", "D", "E", "Q", "WHEEL UP", "WHEEL DOWN", "RIGHT MOUSE", "TAB", "F", "G" };
        static const int kPlanLetter[12] = { 0, 1, 2, 3, 4, 5, -1, -1, -1, -1, 6, 7 };
        for (int i = 0; i < 12; i++) {
            std::string t = kPlanKeys[i];
            char b[64] = {};
            if (kPlanLetter[i] >= 0 && plat::KeyNameText(kPlanScan[kPlanLetter[i]], false, b, sizeof b) && b[0]) {
                t = b;
                for (auto& c : t) c = (char)toupper((unsigned char)c);
            }
            DrawKeyBox(i, t.c_str(), false, false);
        }
        over = over || CursorTouches(kPanel);
    } else if (sec == 3 && !KeyHasAction(41) && !KeyHasAction(42)) {
        // VIEW: Map Zoom In / Out with no keys: the wheel zooms the full-screen map (gamepad.cpp)
        DrawKeyBox(6, "WHEEL UP", false, true); DrawKeyBox(7, "WHEEL DOWN", false, true);
        if (CursorTouches(KeyBox(6)) || CursorTouches(KeyBox(7))) over = true;
    } else if (sec >= 0 && sec <= 5) {
        // the keyboard page: Sherman's rows the keyboard has (GOCODE MENU)
        for (auto& e : kExtraRows) {
            if (e.padOnly || e.sec != sec) continue;
            RowLabel(e.row, e.label);
            if (e.row == s_capRow) { DrawKeyBox(e.row, nullptr, true, false); over = true; }
            else DrawKeyBox(e.row, KeyLabel(s_pendSh[e.sh]).c_str(), false, false);
            if (CursorTouches(KeyBox(e.row)) || CursorTouches(RowRect(e.row))) over = true;
        }
    }
    // the game's own rows with the wheel or mouse button 4 or 5 (and no key of the game's): the game
    // has no names for those, Sherman draws them
    if (!s_padPage && sec >= 0 && sec <= 5) {
        int waitRow = s_remap ? *(int*)(s_remap + 0x50) : -1;
        for (int i = 0; i < kRemapCount[sec]; i++) {
            int gc = MouseOnlyKeyOf(kRemapRows[sec][i]);
            if (gc && i != waitRow) DrawKeyBox(i, KeyLabel(MouseVkOfGameCode(gc)).c_str(), false, false);
        }
    }
    // PRESET
    {
        static const char* kKeyNames[3] = { "CLASSIC", "MODERN", "CUSTOM" };
        static const char* kPadNames[2] = { "STANDARD", "CUSTOM" };
        int cur = s_padPage ? (PadIsDefault(s_pend, s_pendL) && PadPlanIsDefault(s_planPend) ? 0 : 1) : s_keyPresetShown;
        const char* const* names = s_padPage ? kPadNames : kKeyNames;
        int n = PresetCount();
        const Font& f = s_btnFont.cell ? s_btnFont : s_font;
        TextF(f, 241, kPresetBox.top + 3, "PRESET", RGBA(0, 223, 222));
        bool hot = In(kPresetBox, s_mx, s_my);
        DrawBox(kPresetBox, cur >= 0 ? names[cur] : "", hot || s_presetOpen);
        if (CursorTouches(kPresetBox)) over = true;
        if (s_presetOpen) {
            int h = n * kListRowH + 2;
            RECT lr = { kPresetBox.left, kPresetBox.top - h, kPresetBox.right, kPresetBox.top };
            Fill(lr.left, lr.top, lr.right - lr.left, h, cListFill);
            Frame(lr.left, lr.top, lr.right - lr.left, h, cBtnEdge);
            if (CursorTouches(lr)) over = true;
            for (int k = 0; k < n; k++) {
                int y = lr.top + 1 + k * kListRowH;
                bool kh = s_mx >= lr.left && s_mx < lr.right && s_my >= y && s_my < y + kListRowH;
                if (kh) Fill(lr.left + 1, y, lr.right - lr.left - 2, kListRowH, cListHi);
                Text(lr.left + 4, y + (kListRowH - s_font.cell) / 2 + 1, names[k], k == cur ? cTextHi : cText);
            }
        }
    }
    if (over) DrawCursor();
}
// a preset chosen
typedef int (__fastcall* RemapEventFn)(uint8_t* self, void*, int type, int a, int b);
static RemapEventFn s_remapEventOrig;
bool KeyCustomKnown(); void KeyCustomSh(int* sh); void KeyClearCustom();
bool PadHasCustom(); void PadClearCustom();
// the presets in the list: CUSTOM only once there is one (kept, or the controls as they are now)
static int PresetCount() {
    if (s_padPage) return PadHasCustom() || !PadIsDefault(s_pend, s_pendL) || !PadPlanIsDefault(s_planPend) ? 2 : 1;
    return KeyCustomKnown() || s_keyPresetShown == 2 ? 3 : 2;
}
static void ChoosePreset(int k) {
    if (s_padPage) {
        if (k == 0) { PadDefaultBindings(s_pend, s_pendL); PadDefaultPlan(s_planPend); Log("menu: GAMEPAD preset STANDARD"); }
        else if (!PadGetCustom(s_pend, s_pendL) || !PadGetCustomPlan(s_planPend)) { Log("menu: GAMEPAD preset CUSTOM: none kept yet"); return; }
        else Log("menu: GAMEPAD preset CUSTOM");
        s_pendDirty = true;
        PadSetPlan(s_planPend, false);
        PadSetBindings(s_pend, s_pendL, true);
        PadSetPlan(s_planPend, true);
        return;
    }
    KeySaveCustomIfAny();                        // (keys changed and not yet accepted stay the CUSTOM preset)
    if (k == 2 && !KeyCustomKnown()) { Log("menu: keyboard preset CUSTOM: none kept yet"); return; }
    // through the game's own DEFAULT, so that its screen shows the keys (camera.cpp fills them)
    g_keyPresetReq = k;
    if (s_remapEventOrig && s_remap) s_remapEventOrig(s_remap, nullptr, 7, 9, 0);
    g_keyPresetReq = 1;
    int sh[SH_KEYS];                              // Sherman's keys: none in CLASSIC; Space, the wheel in MODERN
    if (k == 2) KeyCustomSh(sh); else PadShPreset(k, sh);
    for (int i = 0; i < SH_KEYS; i++) SetShKey(i, sh[i]);
    s_keyPresetShown = KeyPresetNow();
    Log("menu: keyboard preset %s", k == 0 ? "CLASSIC" : k == 1 ? "MODERN" : "CUSTOM");
}

bool KeyNeedsModernUpdate(); bool KeyHasAction(int a);
// A key given on REMAP CONTROLS that another action already has: the game swaps them (that action
// gets the row's old key). With MODERN the game's own CLASSIC keys stay under it, unseen (Delete is
// still CHANGE MAGAZINE, beside R): giving such a key moved its action onto the row's old key, an
// action that keeps a key of its own. Then the old key is left free instead, and only an action
// left with no key takes it, as in the game. (The key table is watched while the game waits for a
// key; when it stops waiting, the change it made is looked at.)
void KeySetActionOf(int code, int action); bool KeyKeepTable(); int KeyActionOf(int code);
static void RemapSwapCheck() {
    static int32_t before[256]; static bool have = false; static int rowAction = 0;
    bool waiting = !s_padPage && s_remap && *(int*)(s_remap + 0x50) != -1;
    if (waiting) {
        int row = *(int*)(s_remap + 0x50), sec = RemapSection();
        rowAction = sec >= 0 && sec <= 5 && row >= 0 && row < kRemapCount[sec] ? kRemapRows[sec][row] : 0;
        have = KeyTableCopy(before);
        return;
    }
    if (!have) return;
    have = false;
    int32_t now[256];
    if (!KeyTableCopy(now)) return;
    int freeKeys[4], nf = RemapKeysToFree(before, now, rowAction, freeKeys);   // (remapswap.h)
    // the key pressed (the row's action now, not before): one of Sherman's rows that had it loses it
    for (int n = 0; n < 256 && rowAction > 0; n++) {
        if (now[n] != rowAction || before[n] == rowAction) continue;
        for (int i = 0; i < SH_KEYS; i++) if (s_pendSh[i] && VkGameCode(s_pendSh[i]) == n) {
            Log("menu: REMAP CONTROLS: %s taken from one of Sherman's rows for the game's action", KeyLabel(s_pendSh[i]).c_str());
            s_pendSh[i] = 0; s_keyDirty = true; PadSetShKey(i, 0);
        }
    }
    bool fixed = nf > 0;
    for (int i = 0; i < nf; i++) {
        Log("menu: REMAP CONTROLS: key %02x left free (action %d keeps another key)", freeKeys[i], now[freeKeys[i]]);
        KeySetActionOf(freeKeys[i], 0);
    }
    // the screen shows its rows' keys from when the game swapped them: its own DEFAULT, with the
    // table put back as it is now, shows them again (as a preset chosen is shown)
    if (fixed && s_remapEventOrig && s_remap && KeyKeepTable()) {
        g_keyPresetReq = 3;
        s_remapEventOrig(s_remap, nullptr, 7, 9, 0);
        g_keyPresetReq = 1;
        s_keyPresetShown = KeyPresetNow();
    }
}
// the screen's rows shown again from the key table as it is now (as RemapSwapCheck does)
static void RefreshRemapKeys() {
    if (!s_remapEventOrig || !s_remap || !KeyKeepTable()) return;
    g_keyPresetReq = 3;
    s_remapEventOrig(s_remap, nullptr, 7, 9, 0);
    g_keyPresetReq = 1;
    s_keyPresetShown = KeyPresetNow();
}
// the wheel or mouse button 4 or 5 on an action of the game's: its game key code (kGkWheelUp..) when
// the action has that and no key of the game's own (0: none)
static int MouseOnlyKeyOf(int action) {
    int32_t t[256];
    if (action <= 0 || !KeyTableCopy(t)) return 0;
    int gc = 0;
    for (int k = 0; k < 256; k++) if (t[k] == action) { if (k >= kGkWheelUp && k <= kGkMouse5) { if (!gc) gc = k; } else return 0; }
    return gc;
}
// REMAP CONTROLS waiting for a key on one of the game's rows, and the wheel or mouse button 4 or 5
// comes: that is the row's key. As the game gives a key: the row's action has it alone, and an
// action that had it gets the row's old key (or none)
static bool AssignMouseGameKey(int vk) {
    int gc = MouseGameCode(vk);
    if (!gc || !s_remap || s_padPage || s_capRow >= 0) return false;
    int row = *(int*)(s_remap + 0x50), sec = RemapSection();
    if (row < 0 || sec < 0 || sec > 5 || row >= kRemapCount[sec]) return false;
    int a = kRemapRows[sec][row];
    int32_t t[256];
    if (a <= 0 || !KeyTableCopy(t)) return false;
    int had = t[gc], old = -1;
    for (int k = 0; k < 256; k++) if (t[k] == a && k != gc) { if (old < 0) old = k; KeySetActionOf(k, 0); }
    KeySetActionOf(gc, a);
    if (had > 0 && had != a && old >= 0) KeySetActionOf(old, had);
    for (int i = 0; i < SH_KEYS; i++) if (s_pendSh[i] == vk) { s_pendSh[i] = 0; s_keyDirty = true; PadSetShKey(i, 0); }   // (one of Sherman's rows had it)
    *(int*)(s_remap + 0x50) = -1;                        // (the game stops waiting)
    Log("menu: REMAP CONTROLS: action %d on %s (game key %02x)%s", a, KeyLabel(vk).c_str(), gc, had > 0 && had != a ? " (swapped)" : "");
    RefreshRemapKeys();
    return true;
}
// the game's code for a key (Windows virtual-key code), wheel or mouse button; 0: none. Letters and
// digits as themselves; the others from 0x80 in the game's order (Esc, Shift, Ctrl, Alt, F1-F12,
// Backspace, Tab, Enter, Pause, Space, Page Up/Down, End, Home, the arrows, Insert, Delete, the
// keypad, the locks, the punctuation; training.cpp names them)
static int VkGameCode(int vk) {
    if (int gc = MouseGameCode(vk)) return gc;
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return vk;
    static const int kHigh[] = { VK_ESCAPE, VK_SHIFT, VK_CONTROL, VK_MENU, VK_F1, VK_F1 + 1, VK_F1 + 2, VK_F1 + 3, VK_F1 + 4, VK_F1 + 5, VK_F1 + 6,
        VK_F1 + 7, VK_F1 + 8, VK_F1 + 9, VK_F1 + 10, VK_F1 + 11, VK_BACK, VK_TAB, VK_RETURN, VK_PAUSE, VK_SPACE, VK_PRIOR, VK_NEXT, VK_END, VK_HOME,
        VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN, VK_INSERT, VK_DELETE, VK_NUMPAD0, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4,
        VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_MULTIPLY, VK_ADD, VK_SUBTRACT, VK_DECIMAL, VK_DIVIDE,
        VK_NUMLOCK, VK_SCROLL, VK_CAPITAL, VK_OEM_1, VK_OEM_PLUS, VK_OEM_COMMA, VK_OEM_MINUS, VK_OEM_PERIOD, VK_OEM_2, VK_OEM_3,
        VK_OEM_4, VK_OEM_5, VK_OEM_6, VK_OEM_7, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON };
    if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT;
    if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
    if (vk == VK_LMENU || vk == VK_RMENU) vk = VK_MENU;
    for (int i = 0; i < (int)(sizeof kHigh / sizeof *kHigh); i++) if (kHigh[i] == vk) return 0x80 + i;
    return 0;
}
static void ClearMouseGameKey(int vk) {
    int gc = vk ? VkGameCode(vk) : 0;
    if (!gc || KeyActionOf(gc) <= 0) return;
    KeySetActionOf(gc, 0);
    Log("menu: REMAP CONTROLS: %s taken from the game's action for one of Sherman's rows", KeyLabel(vk).c_str());
    RefreshRemapKeys();
}
static std::string RemapSignature() {
    char b[200];
    if (!s_padPage && KeyNeedsModernUpdate() && s_remapEventOrig && s_remap) {   // an older MODERN: today's, as the screen shows it
        g_keyPresetReq = 1;
        s_remapEventOrig(s_remap, nullptr, 7, 9, 0);
        g_keyPresetReq = 1;
        int sh[SH_KEYS]; PadShPreset(1, sh);
        for (int i = 0; i < SH_KEYS; i++) SetShKey(i, sh[i]);
        s_openKeysKnown = KeyTableCopy(s_openKeys);      // (CANCEL keeps it)
        for (int i = 0; i < SH_KEYS; i++) s_openSh[i] = s_pendSh[i];
        Log("menu: an older MODERN brought to the current MODERN");
    }
    s_keyPresetShown = KeyPresetNow();
    snprintf(b, sizeof b, "remap|%d|%d|%d|%d|%d|%d|%.1f|%.1f|%dx%d|%d|%d|", s_padPage ? 1 : 0, RemapSection(), s_capRow, s_capIn, s_capLong ? 1 : 0,
             s_pendSh[0] * 31 + s_pendSh[1] * 7 + s_pendSh[2] + s_pendSh[3] * 131 + s_planPend[0] * 3 + s_planPend[1], s_mx, s_my, CW, CH, s_presetOpen ? 1 : 0, s_keyPresetShown);
    std::string sig = b;
    for (int i = 0; i < PadInputCount(); i++) sig += std::to_string(s_pend[i]) + "/" + std::to_string(s_pendL[i]) + ",";
    for (int k = kGkWheelUp; k <= kGkMouse5; k++) sig += "|" + std::to_string(KeyActionOf(k));   // (the wheel and buttons 4, 5 on the game's rows)
    sig += "|" + std::to_string(s_remap ? *(int*)(s_remap + 0x50) : -1);
    return sig;
}

// The controller while a GAMEPAD row waits (gamepad.cpp, every frame; held/pressed for all the
// controller's inputs, START last): the input pressed is bound when it is let go, as a long
// press if it was held for 3 seconds (its box shows "(L)" from then). START gives up.
// True while the row waits (the controller does nothing else then).
bool MenuPadCapture(const bool* held, const bool* pressed) {
    if (!s_remap || !s_padPage || s_capRow < 0) return false;
    int sec = RemapSection(), nIn = PadInputCount();
    if (sec < 0 || sec > 6 || (sec == 6 && s_capRow < 4)) { s_capRow = -1; s_capIn = -1; return true; }
    if (s_capIn < 0) {
        for (int k = 0; k <= nIn; k++) {
            if (!pressed[k]) continue;
            if (k == nIn) { s_capRow = -1; return true; }        // START
            s_capIn = k; s_capT0 = plat::TickCount(); s_capLong = false;
            break;
        }
        return true;
    }
    if (held[s_capIn]) { if (sec != 6 && !s_capLong && plat::TickCount() - s_capT0 >= kLongCapture) s_capLong = true; return true; }
    if (sec == 6) {                              // PLANNING: the input takes the planning key (swapping, as below)
        int a = 200 + s_capRow, in = s_capIn, old = s_planPend[in];
        for (int k = 0; k < nIn; k++) if (s_planPend[k] == a && k != in) s_planPend[k] = old;
        s_planPend[in] = a;
        Log("menu: controller %s -> planning %d", PadInputName(in), a);
        PadSetPlan(s_planPend, true);
        s_capRow = -1; s_capIn = -1; s_capLong = false;
        return true;
    }
    // let go: bound. As the game does with keys, the input takes this action, and whatever had this
    // action takes the one this input had (they swap)
    int a = RowAction(sec, s_capRow), in = s_capIn;
    int* slot = s_capLong ? s_pendL : s_pend;
    int old = slot[in];
    int* hadSlot = nullptr; int had = -1;
    for (int k = 0; k < nIn && had < 0; k++) {
        if (s_pend[k] == a) { had = k; hadSlot = s_pend; }
        else if (s_pendL[k] == a) { had = k; hadSlot = s_pendL; }
    }
    slot[in] = a;
    if (had >= 0 && !(had == in && hadSlot == slot)) hadSlot[had] = old;
    s_pendDirty = true;
    Log("menu: controller %s%s -> action %d", PadInputName(in), s_capLong ? " (long)" : "", a);
    // kept at once (however the screen is left; CANCEL puts back what there was)
    PadSetBindings(s_pend, s_pendL, true);
    s_capRow = -1; s_capIn = -1; s_capLong = false;
    return true;
}
// B on the REMAP CONTROLS screen: keep the changes and go back (as ACCEPT)
bool MenuRemapShowing() { return s_remap != nullptr; }
uint8_t* MenuRemapScreenPtr() { return s_remap; }

static bool RemapMessage(UINT msg, WPARAM wp, double gx, double gy) {
    s_mx = gx; s_my = gy;
    int sec = RemapSection();
    switch (msg) {
    case WM_LBUTTONDOWN: {
        if (s_presetOpen) {                       // a preset from the list (or the list closed)
            int n = PresetCount(), h = n * kListRowH + 2;
            RECT lr = { kPresetBox.left, kPresetBox.top - h, kPresetBox.right, kPresetBox.top };
            s_presetOpen = false;
            if (In(lr, gx, gy)) ChoosePreset(std::min(n - 1, std::max(0, (int)((gy - lr.top - 1) / kListRowH))));
            return true;
        }
        if (In(kPresetBox, gx, gy)) { s_presetOpen = true; s_capRow = -1; s_capIn = -1; return true; }
        if (In(kKMBtn, gx, gy) || In(kPadBtn, gx, gy)) {
            bool pad = In(kPadBtn, gx, gy);
            if (pad != s_padPage) {
                s_padPage = pad; s_capRow = -1; s_capIn = -1;
                *(int*)(s_remap + 0x50) = -1;            // the game stops waiting for a key
                Log("menu: REMAP CONTROLS %s page", pad ? "GAMEPAD" : "KEYBOARD & MOUSE");
            }
            return true;
        }
        if (!s_padPage) {
            // the keyboard page: Sherman's own rows
            if (s_capRow >= 0 && !(sec >= 0 && sec <= 5 && ExtraAt(sec, s_capRow, false) && In(RowRect(s_capRow), gx, gy))) s_capRow = -1;
            if (sec >= 0 && sec <= 5)
                for (auto& e : kExtraRows)
                    if (!e.padOnly && e.sec == sec && In(RowRect(e.row), gx, gy)) {
                        s_capRow = s_capRow == e.row ? -1 : e.row;
                        *(int*)(s_remap + 0x50) = -1;    // (the game is not waiting for a key of its own)
                        return true;
                    }
            return false;
        }
        if (s_capIn >= 0) return true;            // a controller input is being held for a row
        if (sec >= 0 && sec <= 6)
            for (int i = 0; i < RowCount(sec, true); i++)
                if (In(RowRect(i), gx, gy)) { if (!(sec == 6 && i < 4)) s_capRow = (s_capRow == i) ? -1 : i; return true; }
        s_capRow = -1;
        return In(kPanel, gx, gy);
    }
    case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        if (msg == WM_XBUTTONDOWN && AssignMouseGameKey(HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2)) return true;
        if (!s_padPage && s_capRow >= 0) {        // a mouse button for one of Sherman's rows
            if (const ExtraRow* e = ExtraAt(sec, s_capRow, false))
                SetShKey(e->sh, msg == WM_MBUTTONDOWN ? VK_MBUTTON : (HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2));
            s_capRow = -1;
            return true;
        }
        return false;
    case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONUP: case WM_XBUTTONUP:
        if (In(kPresetBox, gx, gy)) return true;
        if (!s_padPage && sec >= 0 && sec <= 5) for (auto& e : kExtraRows) if (!e.padOnly && e.sec == sec && In(RowRect(e.row), gx, gy)) return true;
        return In(kKMBtn, gx, gy) || In(kPadBtn, gx, gy) || (s_padPage && In(kPanel, gx, gy));
    case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (s_capRow >= 0) {
            if (!s_padPage && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)) {
                // a key for one of Sherman's rows (Esc gives up, Backspace or Delete clears it)
                if (wp == VK_ESCAPE) s_capRow = -1;
                else if (const ExtraRow* e = ExtraAt(sec, s_capRow, false)) SetShKey(e->sh, (wp == VK_BACK || wp == VK_DELETE) ? 0 : (int)wp);
                else s_capRow = -1;
            } else if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { s_capRow = -1; s_capIn = -1; }   // the controller's row: Esc gives up
            return true;
        }
        return false;
    }
    return false;
}

// the screen's button events (type 7, button index: 0-6 sections, 7 ACCEPT, 8 CANCEL, 9 DEFAULT),
// from the mouse or the keyboard
static int __fastcall Hook_RemapEvent(uint8_t* self, void*, int type, int a, int b) {
    if (type == 7) Log("menu: REMAP CONTROLS button %d (%d)%s", a, b, self == s_remap ? "" : " (another screen)");
    if (type == 7 && self == s_remap) {
        s_capIn = -1;
        if (a >= 0 && a <= 6) s_capRow = -1;
        if (a == 7 || a == 8) s_remapClosing = true;
        if (a == 7) {                            // ACCEPT
            KeySaveCustomIfAny();
            if (s_pendDirty) PadSetBindings(s_pend, s_pendL, true);
            PadSetPlan(s_planPend, true);
            if (s_keyDirty) for (int i = 0; i < SH_KEYS; i++) PadSetShKey(i, s_pendSh[i]);
            s_pendDirty = s_keyDirty = false; s_capRow = -1;
        }
        else if (a == 8) {                       // CANCEL (and the game's Esc): back to how it was when the screen opened
            PadSetPlan(s_openPlan, false);
            if (s_pendDirty) PadSetBindings(s_openBind, s_openLong, true);
            PadSetPlan(s_openPlan, true);
            if (s_keyDirty) for (int i = 0; i < SH_KEYS; i++) PadSetShKey(i, s_openSh[i]);
            PadGetBindings(s_pend, s_pendL); PadGetPlan(s_planPend);
            for (int i = 0; i < SH_KEYS; i++) s_pendSh[i] = PadShKey(i);
            s_pendDirty = s_keyDirty = false; s_capRow = -1;
        }
        else if (a == 9) {
            // DEFAULT (either page): everything back to the defaults, keyboard (MODERN, through the
            // game's own DEFAULT below) and controller, and no CUSTOM preset until controls are
            // changed again
            PadDefaultBindings(s_pend, s_pendL); PadDefaultPlan(s_planPend); s_pendDirty = true; s_capRow = -1;
            PadSetPlan(s_planPend, false);
            PadSetBindings(s_pend, s_pendL, true);
            PadSetPlan(s_planPend, true);
            int sh[SH_KEYS]; PadShPreset(1, sh);         // Sherman's keys: MODERN's
            for (int i = 0; i < SH_KEYS; i++) SetShKey(i, sh[i]);
            KeyClearCustom(); PadClearCustom();
            g_keyPresetReq = 1;                          // (the game's DEFAULT below: MODERN)
            s_presetOpen = false;
            Log("menu: DEFAULT: keyboard, mouse and controller defaults");
        }
    }
    int r = s_remapEventOrig(self, nullptr, type, a, b);
    if (type == 7 && self == s_remap && (a == 7 || a == 8)) {
        // CANCEL: the keys as they were when the screen opened, always. (The game's own CANCEL goes
        // back to its last DEFAULT, which Sherman's refresh of the screen also is, in this visit or
        // an earlier one: it could take a key away from an action, unasked.)
        if (a == 8 && s_openKeysKnown && KeyTableSet(s_openKeys)) Log("menu: CANCEL: the keys as they were when the screen opened");
    }
    if (type == 7 && self == s_remap && a == 9) {      // (whatever the game's DEFAULT did: no CUSTOM presets kept)
        KeyClearCustom(); PadClearCustom();
        s_keyPresetShown = KeyPresetNow();
        Log("menu: DEFAULT done: keyboard preset %d, controller %s", s_keyPresetShown,
            PadIsDefault(s_pend, s_pendL) && PadPlanIsDefault(s_planPend) ? "STANDARD" : "not STANDARD");
    }
    return r;
}
// the mouse wheel while one of Sherman's keyboard rows waits for a key: the wheel is that key
bool MenuWheel(int code) {
    if (s_remap && !s_padPage && s_capRow < 0 && *(int*)(s_remap + 0x50) != -1) return AssignMouseGameKey(code);   // (one of the game's rows waits)
    if (!s_remap || s_padPage || s_capRow < 0) return false;
    if (const ExtraRow* e = ExtraAt(RemapSection(), s_capRow, false)) { SetShKey(e->sh, code); return true; }
    return false;
}
void InstallRemapHook() {
    static const uint8_t ev[5] = { 0x83, 0xEC, 0x08, 0x53, 0x55 };     // sub esp,8; push ebx; push ebp
    s_remapEventOrig = (RemapEventFn)HookFunction(g_game->remapEventFn, ev, 5, (void*)Hook_RemapEvent);
    if (!s_remapEventOrig) Log("menu: REMAP CONTROLS screen not recognised; no GAMEPAD page");
}

// ------------------------------------------------------------------ interface to the rest of Sherman
static int s_screen = SCREEN_NONE;              // which recognised screen is showing
bool MenuOptionsVisible() { return s_screen == SCREEN_OPTIONS; }
void MenuLeaveOptions() { s_screen = SCREEN_NONE; }

// called when the game puts a full-screen picture on screen
void MenuNoteBackground(const uint16_t* px, int pitchBytes, int w, int h, uint8_t& cache, bool fullScreen) {
    if (w != W || h != H) return;
    if (cache == 0) {
        cache = 1;
        if (LoadAssets()) {
            for (int k = 1; k < 3; k++) {
                if (s_bgRaw[k].size() != (size_t)W * H) continue;
                bool same = true;
                for (int n = 0; n < 64 && same; n++) {
                    int x = (n * 97 + 13) % W, y = (n * 61 + 7) % H;
                    const uint16_t* row = (const uint16_t*)((const uint8_t*)px + (size_t)y * pitchBytes);
                    if (row[x] != s_bgRaw[k][(size_t)y * W + x]) same = false;
                }
                if (same) {
                    cache = (uint8_t)(10 + k); Log("menu: %s screen recognised", k == SCREEN_OPTIONS ? "Options" : "title");
                    extern uint64_t g_lastClickMicros;
                    if (k == SCREEN_OPTIONS && g_lastClickMicros) Log("timing: Options screen shown %.0f ms after the click", (plat::Micros() - g_lastClickMicros) / 1000.0);
                    break;
                }
            }
        }
    }
    // shown while its background is on screen; another full-screen picture means another screen
    if (cache >= 10) { s_screen = cache - 10; s_optionsTick = plat::TickCount(); }
    else if (fullScreen) s_screen = SCREEN_NONE;
}

// once per presented frame: the overlay to show over the game's picture (nullptr = none)
void MenuTargetSize(int& w, int& h);

// what the settings overlay shows; redrawn and uploaded only when this changes
static std::string MenuSignature() {
    char b[160];
    snprintf(b, sizeof b, "%d|%d|%.1f|%.1f|%d|%d|%d|%dx%d|", s_page ? 1 : 0, s_open, s_mx, s_my, s_scroll,
             (s_note && plat::TickCount() - s_noteTick < (s_noteWarn ? 8000u : 4000u)) ? 1 : 0, ResolutionIndex(), CW, CH);
    std::string sig = b;
    for (auto& st : s_settings) sig += std::to_string(st.get()) + ",";
    sig += "tab" + std::to_string(s_tab);
    if (s_note) sig += s_note;
    return sig;
}

// ------------------------------------------------------------------ GOCODE MENU (gamepad.cpp)
// Drawn here in the game's button style; the renderer puts it in a corner over the dimmed mission.
// Layout in game pixels: a panel kGoW x kGoH, six buttons kGoItemH high, kGoGap apart.
static const int kGoW = 150, kGoPad = 8, kGoItemH = 22, kGoGap = 4, kGoN = 6;
static const int kGoH = kGoPad * 2 + kGoN * kGoItemH + (kGoN - 1) * kGoGap;
static const char* kGoLabels[kGoN] = { "STATUS REPORT", "GO CODE ALPHA", "GO CODE BRAVO", "GO CODE CHARLIE", "GO CODE DELTA", "CANCEL" };
static RECT GoItem(int k) { RECT r = { kGoPad, kGoPad + k * (kGoItemH + kGoGap), kGoW - kGoPad, kGoPad + k * (kGoItemH + kGoGap) + kGoItemH }; return r; }
int MenuGoCodeHit(double fx, double fy) {
    double x = fx * kGoW, y = fy * kGoH;
    for (int k = 0; k < kGoN; k++) { RECT r = GoItem(k); if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return k; }
    return -1;
}
// a button pushed in: darker, lit from below, its label a pixel down and right
static void DrawPushedButton(const RECT& r, const char* label) {
    int x = r.left, y = r.top, w = r.right - r.left, h = r.bottom - r.top;
    Fill(x, y, w, h, RGBA(0, 56, 54));
    Frame(x, y, w, h, RGBA(56, 252, 248));
    Fill(x + 1, y + 1, w - 2, 1, RGBA(0, 20, 20)); Fill(x + 1, y + 1, 1, h - 2, RGBA(0, 20, 20));   // shadow at the top and left
    Fill(x + 1, y + h - 2, w - 2, 1, RGBA(0, 180, 176));
    BtnText(x + 1, w, y + 7, label, RGBA(255, 255, 255));
}
static GpuTex s_goTex, s_cursorTex;
static std::string s_goSig;
static GpuTex* MenuGoCodeTexture(int hi, float scale) {
    if (!LoadAssets() || scale <= 0) return nullptr;
    char sig[64]; snprintf(sig, sizeof sig, "%d|%.3f", hi, scale);
    if (s_goSig == sig && s_goTex.tex) return &s_goTex;
    // drawn on a canvas of its own at the menu's screen size (the settings' canvas is kept)
    std::vector<uint32_t> keepCanvas; std::vector<int> keepXs, keepYs; int keepW = CW, keepH = CH;
    keepCanvas.swap(s_canvas); keepXs.swap(s_xs); keepYs.swap(s_ys);
    SetCanvasSize((int)(W * scale + 0.5f), (int)(H * scale + 0.5f));
    ClearCanvas();
    Fill(0, 0, kGoW, kGoH, RGBA(0, 18, 18, 200));
    Frame(0, 0, kGoW, kGoH, RGBA(0, 110, 108));
    for (int k = 0; k < kGoN; k++) {
        if (k == hi) DrawPushedButton(GoItem(k), kGoLabels[k]);
        else DrawGameButton(GoItem(k), kGoLabels[k], true, false);
    }
    int pw = s_xs[kGoW], ph = s_ys[kGoH];
    std::vector<uint32_t> px((size_t)pw * ph);
    for (int y = 0; y < ph; y++) memcpy(&px[(size_t)y * pw], &s_canvas[(size_t)y * CW], pw * 4);
    s_canvas.swap(keepCanvas); s_xs.swap(keepXs); s_ys.swap(keepYs); CW = keepW; CH = keepH;
    if (!s_goTex.tex || s_goTex.w != pw || s_goTex.h != ph) g_rend.CreateTex(s_goTex, pw, ph, false);
    g_rend.Upload(s_goTex, px.data(), pw);
    s_goSig = sig;
    return &s_goTex;
}
bool GoCodeMenuState(int& hi, bool& pointer, float& px, float& py);
static void GoCodeOverlay() {
    int hi; bool ptr; float px, py;
    if (!GoCodeMenuState(hi, ptr, px, py)) { g_rend.SetGoCode(nullptr, 0, 0, false, 0, 0, nullptr); return; }
    GpuTex* t = MenuGoCodeTexture(hi, g_rend.GoCodeScale());
    if (ptr && !s_cursorTex.tex && s_cursor.w > 0) {
        g_rend.CreateTex(s_cursorTex, s_cursor.w, s_cursor.h, false);
        g_rend.Upload(s_cursorTex, s_cursor.px.data(), s_cursor.w);
    }
    g_rend.SetGoCode(t, kGoW, kGoH, ptr, px, py, s_cursorTex.tex ? &s_cursorTex : nullptr);
}

GpuTex* MenuFrame() {
    GoCodeOverlay();
    bool options = MenuOptionsVisible();
    if (!options) { s_page = false; s_open = -1; }
    s_visible = options && LoadAssets();
    if (g_cfg.logLevel >= 2) { static int last = -1, n = 0; if ((int)s_visible != last && n++ < 200) Log("menu: overlay %s (screen %d)", s_visible ? "shown" : "hidden", s_screen); last = s_visible; }
    int tw = W, th = H; MenuTargetSize(tw, th);
    SetCanvasSize(tw, th);
    auto upload = [] {
        if (!s_tex.tex || s_tex.w != CW || s_tex.h != CH) g_rend.CreateTex(s_tex, CW, CH, false);
        g_rend.Upload(s_tex, s_canvas.data(), CW);
    };
    static std::string lastSig;
    // the REMAP CONTROLS screen
    {
        uint8_t* r = (!s_visible && s_remapEventOrig && LoadAssets()) ? GameRemapScreen() : nullptr;
        // (the game's screen goes missing from its interface for a moment while it changes
        // section: the same screen back within a short time is still the screen, and Sherman's
        // additions stay drawn meanwhile rather than flashing off)
        static DWORD goneAt = 0;
        if (!r && s_remap && !s_remapClosing) {
            if (!goneAt) { goneAt = plat::TickCount(); if (g_cfg.logLevel >= 2) Log("menu: REMAP CONTROLS screen out of sight for a moment"); }
            if (plat::TickCount() - goneAt < 400) r = s_remap;
        } else goneAt = 0;
        if (!r) s_remapClosing = false;
        if (r != s_remap) { s_remap = r; if (r) RemapOpened(); else s_capRow = -1; }
        if (s_remap && !s_padPage && s_capRow >= 0 && *(int*)(s_remap + 0x50) != -1)
            *(int*)(s_remap + 0x50) = -1;             // one of Sherman's rows waits: the game is not waiting for a key of its own
        if (s_remap) {
            RemapSwapCheck();
            std::string sig = RemapSignature();
            if (s_texShows != 3 || sig != lastSig) { DrawRemapAdditions(); upload(); s_texShows = 3; lastSig = sig; }
            return &s_tex;
        }
    }
    if (!s_visible) {
        if (s_screen == SCREEN_TITLE && LoadAssets()) {
            // the title screen: Sherman's version next to the game's own, bold like it
            std::string sig = "title" + std::to_string(CW) + "x" + std::to_string(CH);
            if (s_texShows != 1 || lastSig != sig) {
                ClearCanvas();
                const char* v = "Sherman v" SHERMAN_VERSION;
                // drawn twice, one screen pixel apart (about as heavy as the game's own text looks)
                int bold = CH >= 900 ? 1 : 0;
                TextF(s_smallFont, 129, 469, v, RGBA(222, 222, 222));
                if (bold) { s_shiftX = bold; TextF(s_smallFont, 129, 469, v, RGBA(222, 222, 222)); s_shiftX = 0; }
                upload();
                s_texShows = 1; lastSig = sig;
            }
            return &s_tex;
        }
        return nullptr;
    }
    BuildSettings();
    static bool haveMouse = false;            // pointer position comes from the mouse messages
    if (!haveMouse) { GetVirtualCursor(s_mx, s_my); haveMouse = true; }
    std::string sig = MenuSignature();
    if (s_texShows != 2 || sig != lastSig) {
        if (s_page) DrawPage(); else DrawOptionsAdditions();
        upload();
        s_texShows = 2; lastSig = sig;
    }
    return &s_tex;
}

static void Choose(int value) {
    if (s_open == -2) SetResolution(value);
    else if (s_open >= 0) {
        s_settings[s_open].set(value);
        if (s_settings[s_open].noteFor) { s_note = s_settings[s_open].noteFor(value); s_noteTick = plat::TickCount(); s_noteWarn = true; }
        else if (s_settings[s_open].note) { s_note = s_settings[s_open].note; s_noteTick = plat::TickCount(); s_noteWarn = false; }
    }
    s_open = -1;
}

static void OpenList(int which) {
    s_open = which;
    int n = (int)OpenOpts().size(), cur = OpenValue();
    s_scroll = std::max(0, std::min(cur - kListRows / 2, n - kListRows));
}

// window messages while the Options screen shows; true = handled (the game does not see it)
bool MenuHandleMessage(UINT msg, WPARAM wp, double gx, double gy) {
    if (s_remap) return RemapMessage(msg, wp, gx, gy);
    if (!s_visible) return false;
    s_mx = gx; s_my = gy;
    bool modal = s_page || s_open != -1;
    switch (msg) {
    case WM_MOUSEWHEEL:
        if (int r = BarRowAt(gx, gy); r >= 0) { SetBar(r, s_settings[r].get() + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1)); return true; }
        if (s_open != -1) {
            int n = (int)OpenOpts().size();
            s_scroll -= GET_WHEEL_DELTA_WPARAM(wp) / 40;
            s_scroll = std::max(0, std::min(s_scroll, std::max(0, n - kListRows)));
            return true;
        }
        return modal;
    case WM_LBUTTONDOWN: {
        if (s_open != -1) {
            RECT lr = ListRect();
            if (In(lr, gx, gy)) {
                int n = (int)OpenOpts().size(), rows = n < kListRows ? n : kListRows;
                if (n > rows && gx >= lr.right - 8) {          // scroll bar: page up/down
                    s_scroll += gy < (lr.top + lr.bottom) / 2 ? -rows : rows;
                    s_scroll = std::max(0, std::min(s_scroll, n - rows));
                    return true;
                }
                int i = s_scroll + (int)((gy - lr.top - 1) / kListRowH);
                if (i >= 0 && i < n) Choose(i);
            } else s_open = -1;
            return true;
        }
        if (!s_page) {
            if (In(kAdvBtn, gx, gy)) { s_page = true; return true; }
            if (In(kResBox, gx, gy)) { OpenList(-2); return true; }
            return false;
        }
        if (In(kBack, gx, gy)) { s_page = false; return true; }
        for (int t = 0; t < 2; t++) if (In(TabRect(t), gx, gy)) { ShowTab(t); return true; }
        for (size_t i = 0; i < s_settings.size(); i++)
            if (In(RowBox((int)i), gx, gy)) { if (!RowUsable(s_settings, i)) return true; if (s_settings[i].bar) BarClick((int)i, gx); else OpenList((int)i); return true; }
        return true;
    }
    case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        return modal || (!s_page && (In(kAdvBtn, gx, gy) || In(kResBox, gx, gy)));
    case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR: case WM_SYSKEYDOWN:
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE && modal) {
            if (s_open != -1) s_open = -1; else s_page = false;
            s_escTaken = true;
            return true;
        }
        // the rest of that Esc (its character and its release) is Sherman's too: the game goes
        // back from the Options screen on them, so one Esc (or B) would leave both pages
        if (s_escTaken && (wp == VK_ESCAPE || (msg == WM_CHAR && wp == 27))) {
            if (msg == WM_KEYUP) s_escTaken = false;
            return true;
        }
        return modal;
    }
    return false;
}

bool MenuRemapOwnCapture() { return s_remap && !s_padPage && s_capRow >= 0; }
// REMAP CONTROLS waiting for a key (one of Sherman's rows, or the game's own: +0x50 the row it waits on)
bool MenuKeyCaptureActive() { return s_remap && !s_padPage && (s_capRow >= 0 || *(int*)(s_remap + 0x50) != -1); }
bool MenuCapturing() { return (s_visible && (s_page || s_open != -1)) || (s_remap && s_capRow >= 0); }

// ------------------------------------------------------------------ the controller in Sherman's settings
// Places the controller's D-pad can move the pointer to. onlyThese: Sherman's page or list
// covers the game's screen, so the game's own buttons are not candidates.
bool MenuNavTargets(std::vector<RECT>& out, bool& onlyThese) {
    onlyThese = false;
    if (s_remap) {
        out.push_back(kKMBtn); out.push_back(kPadBtn);
        int sec = RemapSection();
        if (sec >= 0 && s_padPage) for (int i = 0; i < RowCount(sec, true); i++) out.push_back(KeyBox(i));
        else if (sec >= 0 && sec <= 5) for (auto& e : kExtraRows) if (!e.padOnly && e.sec == sec) out.push_back(KeyBox(e.row));
        return true;
    }
    if (!s_visible) return false;
    if (s_open != -1) {
        onlyThese = true;
        RECT lr = ListRect();
        int n = (int)OpenOpts().size(), rows = n < kListRows ? n : kListRows;
        for (int k = 0; k < rows && s_scroll + k < n; k++) {
            RECT e = { lr.left + 1, lr.top + 1 + k * kListRowH, lr.right - (n > rows ? 9 : 1), lr.top + 1 + (k + 1) * kListRowH };
            out.push_back(e);
        }
        return true;
    }
    if (s_page) {
        onlyThese = true;
        for (size_t i = 0; i < s_settings.size(); i++) if (RowUsable(s_settings, i)) out.push_back(RowBox((int)i));
        out.push_back(kBack);
        out.push_back(TabRect(0)); out.push_back(TabRect(1));
        return true;
    }
    out.push_back(kAdvBtn); out.push_back(kResBox);
    return true;
}
// a long open list scrolls when the controller moves past its ends: true when it did
bool MenuNavScroll(int dir, double px, double py) {
    if (s_visible && (dir == 2 || dir == 3)) {     // left/right on a bar: change it
        int r = BarRowAt(px, py);
        if (r >= 0) { SetBar(r, s_settings[r].get() + (dir == 3 ? 1 : -1)); return true; }
    }
    if (!s_visible || s_open == -1 || (dir != 0 && dir != 1)) return false;
    RECT lr = ListRect();
    int n = (int)OpenOpts().size(), rows = n < kListRows ? n : kListRows;
    if (n <= rows) return false;
    int k = (int)((py - lr.top - 1) / kListRowH);
    if (dir == 0 && k <= 0 && s_scroll > 0) { s_scroll--; return true; }
    if (dir == 1 && k >= rows - 1 && s_scroll < n - rows) { s_scroll++; return true; }
    return false;
}

// the frame-rate counter shown in the top right corner: text drawn into a small picture at
// whole-pixel scale k, shown pixel for pixel (sharp)
GpuTex* MenuFpsTexture(int fps, int k) {
    static GpuTex tex; static int shown = -1, shownK = 0;
    if (!LoadAssets() && !s_font.cell) return nullptr;
    if (k < 1) k = 1; if (k > 8) k = 8;
    const int tw = 96, th = 20;
    if (!tex.tex || shownK != k) { g_rend.CreateTex(tex, tw * k, th * k, false); shown = -1; shownK = k; }
    if (fps != shown) {
        std::vector<uint32_t> out((size_t)tw * k * th * k, 0);
        char b[32]; snprintf(b, sizeof b, "FPS %d", fps);
        int tx = tw - 4 - s_font.Width(b), ty = (th - s_font.cell) / 2 + 1;
        auto put = [&](int x, int y, uint32_t c) {
            if (x < 0 || y < 0 || x >= tw || y >= th) return;
            for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) out[(size_t)(y * k + j) * tw * k + x * k + i] = c;
        };
        for (int pass = 0; pass < 2; pass++) {             // drop shadow, then the text
            int x = tx + (pass ? 0 : 1), y = ty + (pass ? 0 : 1);
            uint32_t col = pass ? cTextHi : RGBA(0, 0, 0);
            for (const char* p = b; *p; p++) {
                unsigned char ch = (unsigned char)*p; int c = ch - 32;
                if (ch != ' ' && c >= 0 && c < 137)
                    for (int j = 0; j < s_font.cell; j++)
                        for (int i = s_font.left[c]; i < s_font.right[c]; i++) {
                            uint32_t px = s_font.strip.px[(size_t)(c * s_font.cell + j) * s_font.strip.w + i];
                            if ((px & 0xFFFFFF) != 0 && (px & 0xFFFFFF) != 0xFFFFFF) put(x + i - s_font.left[c], y + j, col);
                        }
                x += s_font.Advance(ch);
            }
        }
        g_rend.Upload(tex, out.data(), tw * k);
        shown = fps;
    }
    return &tex;
}

// ------------------------------------------------------------------ the in-game advanced menu (F9)
// Sherman's settings that can be switched while playing, to compare them (and for comparison
// screenshots), in pages: the same settings as the ADVANCED page's, saved the same way. Up/Down
// choose, Left/Right (or Enter) change; on the title row Left/Right turn the page (as do Tab,
// Page Up/Down, and a gamepad's shoulder buttons); F9 or Esc close. While it is open the
// keyboard is its own (the game sees none of it).
static bool s_gfxOpen = false;
static int s_gfxSel = 0;                 // the row chosen (-1: the title row, which turns the page)
static int s_gfxPage = 0;
struct GfxPage { const char* title; std::vector<Setting> rows; };
static std::vector<GfxPage> s_gfx;
static void BuildGfx() {
    if (!s_gfx.empty()) return;
    BuildSettings();
    auto page = [](const char* title, int tab, std::initializer_list<const char*> names) {
        GfxPage p{ title, {} };
        for (const char* n : names) for (auto& r : s_tabRows[tab]) if (!strcmp(r.name, n)) p.rows.push_back(r);
        for (Setting& r : p.rows)
            if (!strcmp(r.name, "HUD POSITION") && r.opts.size() == 4) {
                // (in the order it moves across the screen in front of you: the ADVANCED page's
                // MIDDLE, BOTTOM LEFT, BOTTOM RIGHT, HIDDEN with its first two swapped)
                auto get = r.get; auto set = r.set;
                std::swap(r.opts[0], r.opts[1]);
                r.get = [get] { int v = get(); return v == 0 ? 1 : v == 1 ? 0 : v; };
                r.set = [set](int v) { set(v == 0 ? 1 : v == 1 ? 0 : v); };
            }
        s_gfx.push_back(p);
    };
    // (only settings that take effect at once: none that waits for the next mission, changes the
    // window, or the 3D view's shape)
    page("GRAPHICS", 0, { "ANTI-ALIASING", "TEXTURE FILTERING", "SKY", "WATER", "PIXEL LIGHTING", "DEPTH OF FIELD" });
    page("DISPLAY", 0, { "VSYNC", "FRAME RATE LIMIT", "SHOW FPS", "HUD POSITION", "HUD SCALE" });
    page("CONTROLS", 1, { "MOUSE-LOOK SPEED", "RAW MOUSE INPUT", "MOUSE SMOOTHING", "GAMEPAD LOOK", "GAMEPAD Y-AXIS",
                          "STICK SMOOTHING", "GAMEPAD MOVEMENT", "GAMEPAD RUMBLE" });
    page("SOUND", 0, { "MUSIC VOLUME", "SPEAKERS" });
}
// a row's value as shown
static std::string GfxValue(const Setting& r, int v) {
    if (r.bar > 0) return r.barText ? r.barText(v) : std::to_string(v);
    return v >= 0 && v < (int)r.opts.size() ? r.opts[v] : "";
}
// Only over a mission's 3D view: the game's own menus read the arrow keys too (and have ADVANCED);
// leaving the mission closes it
bool GfxMenuOpen() {
    if (s_gfxOpen && !g_rend.MissionViewShown()) { s_gfxOpen = false; Log("in-game advanced menu: closed (not in a mission)"); }
    return s_gfxOpen;
}
bool GfxMenuAllowed() { return s_gfxOpen || g_rend.MissionViewShown(); }
void GfxMenuToggle() {
    if (!s_gfxOpen && !g_rend.MissionViewShown()) return;
    s_gfxOpen = !s_gfxOpen;
    Log("in-game advanced menu: %s", s_gfxOpen ? "open" : "closed");
}
// a move in the open menu: 0 up, 1 down, 2 left (a value back; on the title row the page before),
// 3 right (on; the next page), 4 the next value (Enter, A), 5 close (Esc, B), 6 the page before,
// 7 the next page (Tab, Page Up/Down, the shoulder buttons)
static const char* s_gfxNote = nullptr; static bool s_gfxNoteWarn = false; static DWORD s_gfxNoteTick = 0;
void GfxMenuNav(int what) {
    if (!s_gfxOpen) return;
    BuildGfx();
    int pages = (int)s_gfx.size();
    if (pages == 0 || what == 5) { s_gfxOpen = false; Log("in-game advanced menu: closed"); return; }
    auto turn = [&](int d) {
        s_gfxPage = (s_gfxPage + pages + d) % pages;
        if (s_gfxSel >= (int)s_gfx[s_gfxPage].rows.size()) s_gfxSel = (int)s_gfx[s_gfxPage].rows.size() - 1;
    };
    if (what == 6 || what == 7) { turn(what == 6 ? -1 : 1); return; }
    int n = (int)s_gfx[s_gfxPage].rows.size();
    if (what == 0) { s_gfxSel = s_gfxSel < 0 ? n - 1 : s_gfxSel - 1; return; }     // (-1: the title row)
    if (what == 1) { s_gfxSel = s_gfxSel >= n - 1 ? -1 : s_gfxSel + 1; return; }
    if (s_gfxSel < 0) { turn(what == 2 ? -1 : 1); return; }
    Setting& r = s_gfx[s_gfxPage].rows[s_gfxSel];
    int v = r.get();
    if (r.usable && !r.usable()) return;
    if (r.bar > 0) v = what == 2 ? std::max(v - 1, 0) : what == 3 ? std::min(v + 1, r.bar) : (v + 1) % (r.bar + 1);
    else if (!r.opts.empty()) { int k = (int)r.opts.size(); v = what == 2 ? (v + k - 1) % k : (v + 1) % k; }
    else return;
    r.set(v);
    Log("in-game advanced menu: %s %s", r.name, GfxValue(r, v).c_str());
    // its note, as on the ADVANCED page (a warning in yellow), under the rows for a while
    s_gfxNote = r.noteFor ? r.noteFor(v) : r.note; s_gfxNoteWarn = r.noteFor != nullptr; s_gfxNoteTick = plat::TickCount();
}
bool MenuKeyCaptureActive();
// a key or mouse button (virtual-key code) going down or up: true if the menu takes it. Its own
// key (ADVANCED MENU on REMAP CONTROLS, F9 unless changed) opens and closes it; while it is open
// every key is its own (mouse buttons stay the game's).
bool GfxMenuKey(int vk, bool down, bool repeat, bool mouse) {
    int PadShKey(int i);
    int own = PadShKey(SH_GFXMENU);
    // (outside a mission the key is the game's as ever: REMAP CONTROLS waiting for a key, a name typed)
    if (own && vk == own && (s_gfxOpen || (g_rend.MissionViewShown() && !MenuKeyCaptureActive()))) {
        if (down && !repeat) GfxMenuToggle();
        return true;
    }
    if (!s_gfxOpen || mouse) return false;
    if (!down) return true;
    if (vk == VK_ESCAPE) { if (!repeat) GfxMenuNav(5); }
    else if (vk == VK_UP) GfxMenuNav(0);
    else if (vk == VK_DOWN) GfxMenuNav(1);
    else if (vk == VK_LEFT) GfxMenuNav(2);
    else if (vk == VK_RIGHT) GfxMenuNav(3);
    else if ((vk == VK_RETURN || vk == VK_SPACE) && !repeat) GfxMenuNav(4);
    else if (vk == VK_TAB && !repeat) GfxMenuNav(7);
    else if (vk == VK_PRIOR) GfxMenuNav(6);
    else if (vk == VK_NEXT) GfxMenuNav(7);
    return true;
}
// its picture (k screen pixels per game pixel), or null while it is closed
bool g_gameSoftwareDevice = false;          // (d3d.cpp: the game created its software device)
GpuTex* MenuGfxTexture(int k, int fps, int w, int h) {
    if (!s_gfxOpen) return nullptr;
    static GpuTex tex;
    if (!LoadAssets() && !s_font.cell) return nullptr;
    BuildGfx();
    if (s_gfx.empty()) return nullptr;
    if (k < 1) k = 1; if (k > 8) k = 8;
    const GfxPage& pg = s_gfx[s_gfxPage];
    const int n = (int)pg.rows.size(), pad = 6, rowH = s_font.cell + 4;
    // the line at the bottom: what the picture is (information only)
    char info[96];
    // ((SW): the game asked for its software device, which Sherman draws on the GPU just the same)
    snprintf(info, sizeof info, "%dX%d - %s%s - %d FPS", w, h, gpu::g_openGL ? "OPENGL" : "DIRECT3D 11", g_gameSoftwareDevice ? " (SW)" : "", fps);
    // (the same size on every page: the most rows, the widest name and value together with a gap,
    // and the longest that line can be)
    char longest[96];                                  // (that line at its longest frame rate: the box doesn't change size with it)
    snprintf(longest, sizeof longest, "%dX%d - %s%s - 999 FPS", w, h, gpu::g_openGL ? "OPENGL" : "DIRECT3D 11", g_gameSoftwareDevice ? " (SW)" : "");
    int widest = s_font.Width(longest), most = 0;
    for (const GfxPage& p : s_gfx) {
        most = std::max(most, (int)p.rows.size());
        widest = std::max(widest, s_font.Width(p.title) + s_font.Width("<  >") + s_font.Width("0/0") + 24);
        for (const Setting& r : p.rows) {
            int wv = 0;
            for (auto& o : r.opts) wv = std::max(wv, s_font.Width(o.c_str()));
            for (int v = 0; v <= r.bar; v++) if (r.bar > 0) wv = std::max(wv, s_font.Width(GfxValue(r, v).c_str()));
            widest = std::max(widest, s_font.Width(r.name) + 16 + wv);
        }
    }
    const int tw = widest + pad * 2 + 8, th = pad * 2 + rowH * (most + 2) + 6;
    if (!tex.tex || tex.w != tw * k || tex.h != th * k) g_rend.CreateTex(tex, tw * k, th * k, false);
    if (!tex.tex) return nullptr;
    std::vector<uint32_t> out((size_t)tw * k * th * k, RGBA(0, 22, 22, 225));
    auto put = [&](int x, int y, uint32_t c) {
        if (x < 0 || y < 0 || x >= tw || y >= th) return;
        for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) out[(size_t)(y * k + j) * tw * k + x * k + i] = c;
    };
    auto fill = [&](int x0, int y0, int x1, int y1, uint32_t c) { for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) put(x, y, c); };
    auto width = [&](const std::string& s) { return s_font.WidthRaw(s.c_str()); };   // (s: as drawn)
    auto text = [&](int tx, int ty, const std::string& s, uint32_t col) {
        for (int pass = 0; pass < 2; pass++) {             // drop shadow, then the text
            int x = tx + (pass ? 0 : 1), y = ty + (pass ? 0 : 1);
            uint32_t c0 = pass ? col : RGBA(0, 0, 0);
            for (const char* p = s.c_str(); *p; p++) {
                unsigned char ch = (unsigned char)*p; int c = ch - 32;
                if (ch != ' ' && c >= 0 && c < 137)
                    for (int j = 0; j < s_font.cell; j++)
                        for (int i = s_font.left[c]; i < s_font.right[c]; i++) {
                            uint32_t px = s_font.strip.px[(size_t)(c * s_font.cell + j) * s_font.strip.w + i];
                            if ((px & 0xFFFFFF) != 0 && (px & 0xFFFFFF) != 0xFFFFFF) put(x + i - s_font.left[c], y + j, c0);
                        }
                x += s_font.Advance(ch);
            }
        }
    };
    // the frame, the title, the rows, the keys
    fill(0, 0, tw, 1, cBtnEdge); fill(0, th - 1, tw, th, cBtnEdge); fill(0, 0, 1, th, cBtnEdge); fill(tw - 1, 0, tw, th, cBtnEdge);
    int y = pad;
    {   // the title row: the page's name between arrows (chosen: Left/Right turn the page), and which page
        if (s_gfxSel < 0) fill(pad, y, tw - pad, y + rowH, cListHi);
        std::string t = "< " + Disp(pg.title) + " >";
        text(pad + 2, y + 2, t, cTextHi);
        std::string pn = std::to_string(s_gfxPage + 1) + "/" + std::to_string(s_gfx.size());
        text(tw - pad - 4 - width(pn), y + 2, pn, cTextDim);
    }
    y += rowH + 2;
    for (int i = 0; i < n; i++) {
        const Setting& r = pg.rows[i];
        bool usable = !r.usable || r.usable();
        if (i == s_gfxSel) fill(pad, y, tw - pad, y + rowH, cListHi);
        int v = r.get();
        std::string val = Disp(GfxValue(r, v).c_str());     // (both translated: the game's language)
        uint32_t col = !usable ? cTextDim : i == s_gfxSel ? cTextHi : cText;
        text(pad + 4, y + 2, Disp(r.name), col);
        text(tw - pad - 4 - width(val), y + 2, val, col);
        y += rowH;
    }
    // a note for the value just chosen: in the rows left free on this page (and, when it needs
    // more lines than that, in the information line's place while it shows), word-wrapped
    std::vector<std::string> note;
    if (s_gfxNote && plat::TickCount() - s_gfxNoteTick < (s_gfxNoteWarn ? 8000u : 4000u)) {
        std::string all = Disp(s_gfxNote), line;
        size_t at = 0;
        while (at < all.size()) {
            size_t sp = all.find(' ', at); if (sp == std::string::npos) sp = all.size();
            std::string word = all.substr(at, sp - at), tryLine = line.empty() ? word : line + " " + word;
            if (!line.empty() && width(tryLine) > tw - pad * 2 - 6) { note.push_back(line); line = word; } else line = tryLine;
            at = sp + 1;
        }
        if (!line.empty()) note.push_back(line);
        if ((int)note.size() > most - n + 1) note.resize(most - n + 1);
    }
    for (size_t i = 0; i < note.size(); i++)
        text(pad + 2, y + 2 + (int)i * rowH, note[i], s_gfxNoteWarn ? RGBA(255, 200, 40) : cTextDim);
    y += rowH * (most - n) + 4;                          // (in the same place on every page)
    if ((int)note.size() <= most - n) text(pad + 2, y + 2, info, cTextDim);
    g_rend.Upload(tex, out.data(), tw * k);
    return &tex;
}
