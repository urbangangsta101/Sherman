#include "common.h"
#include "platform.h"
#include <algorithm>
#include <math.h>
#include <stdarg.h>
#include <set>

Config g_cfg;
static FILE* s_log = nullptr;
static std::mutex s_logMutex;
static std::set<std::string> s_once;

std::string GameDir() {
    std::string path = plat::ProgramPath();
    size_t slash = path.rfind('\\');
    return slash == std::string::npos ? path : path.substr(0, slash + 1);
}

void LogInit() {
    std::string p = GameDir() + "ShermanCore.log";
    s_log = plat::StdioOpen(p, "w");
    Log("Sherman core - build " __DATE__ " " __TIME__);
}

static void LogV(const char* fmt, va_list ap) {
    if (!s_log) return;
    std::lock_guard<std::mutex> lk(s_logMutex);
    DWORD t = plat::TickCount();
    fprintf(s_log, "[%7lu.%03lu] ", t / 1000 % 10000000, t % 1000);
    vfprintf(s_log, fmt, ap);
    fputc('\n', s_log);
    fflush(s_log);
}

void Log(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); LogV(fmt, ap); va_end(ap);
}

void LogOnce(const char* key, const char* fmt, ...) {
    {
        std::lock_guard<std::mutex> lk(s_logMutex);
        if (!s_once.insert(key).second) return;
    }
    va_list ap; va_start(ap, fmt); LogV(fmt, ap); va_end(ap);
}

// [Platform] in Sherman.ini: its settings written in, switched off (";" in front), so that they
// can be found and switched on by taking the ";" away. Settings already there (on or off) stay.
static void EnsurePlatformLines(const std::string& ini) {
    static const char* lines[] = { "Window=SDL", "Text=Sherman", "Renderer=OpenGL" };
    uint32_t err = 0;
    std::string text;
    if (plat::File* f = plat::FileOpen(ini, 1, 3, plat::OpenExisting, 0, err)) {
        char buf[4096]; uint32_t got = 0;
        while (plat::FileRead(f, buf, sizeof buf, got) && got) text.append(buf, got);
        plat::FileClose(f);
    } else return;
    auto lower = [](std::string x) { for (auto& c : x) c = (char)tolower((unsigned char)c); return x; };
    std::string low = lower(text);
    size_t sec = low.find("[platform]");
    std::string add;
    for (const char* l : lines) {
        std::string key = lower(std::string(l, strchr(l, '=') - l)) + "=";
        bool have = false;
        if (sec != std::string::npos) {
            size_t end = low.find("\n[", sec + 1);
            std::string part = low.substr(sec, end == std::string::npos ? std::string::npos : end - sec);
            for (size_t p = 0; (p = part.find(key, p)) != std::string::npos; p++)
                if (p > 0 && (part[p - 1] == '\n' || part[p - 1] == ';' || part[p - 1] == ' ')) { have = true; break; }
        }
        if (!have) add += std::string(";") + l + "\r\n";
    }
    if (add.empty()) return;
    const char* note = "; For testing the coming Linux version on Windows: take the ; away from a line to use it.\r\n";
    if (sec == std::string::npos) {
        if (!text.empty() && text.back() != '\n') text += "\r\n";
        text += "[Platform]\r\n" + std::string(note) + add;
    } else {
        size_t eol = text.find('\n', sec);
        size_t at = eol == std::string::npos ? text.size() : eol + 1;
        if (eol == std::string::npos) text += "\r\n", at = text.size();
        if (low.find("; for testing the coming linux", sec) == std::string::npos) add = note + add;
        text.insert(at, add);
    }
    if (plat::File* f = plat::FileOpen(ini, 2, 0, plat::CreateAlways, 0, err)) {
        uint32_t put = 0;
        plat::FileWrite(f, text.data(), (uint32_t)text.size(), put);
        plat::FileClose(f);
    }
}

void ConfigLoad() {
    std::string ini = GameDir() + "Sherman.ini";
    // every setting is written back so Sherman.ini always lists them all
    auto geti = [&](const char* sec, const char* key, int def) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s", plat::IniGet(ini, sec, key, "\x01").c_str());
        if (strcmp(buf, "\x01") == 0) {
            snprintf(buf, sizeof buf, "%d", def);
            plat::IniSet(ini, sec, key, buf);
            return def;
        }
        return atoi(buf);
    };
    auto getf = [&](const char* sec, const char* key, float def) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s", plat::IniGet(ini, sec, key, "\x01").c_str());
        if (strcmp(buf, "\x01") == 0) {
            snprintf(buf, sizeof buf, "%g", def);
            plat::IniSet(ini, sec, key, buf);
            return def;
        }
        return (float)atof(buf);
    };
    g_cfg.windowed       = geti("Display", "Windowed", g_cfg.windowed);
    if (g_cfg.windowed != 1) g_cfg.windowed = 0;   // 0 = BORDERLESS (covers the monitor), 1 = WINDOW
    g_cfg.windowScale    = geti("Display", "WindowScale", g_cfg.windowScale);
    g_cfg.vsync          = geti("Display", "VSync", g_cfg.vsync);
    g_cfg.linearPresent  = geti("Display", "SmoothUpscale", g_cfg.linearPresent);
    g_cfg.aspectMode     = geti("Display", "Stretch", g_cfg.aspectMode);
    g_cfg.widescreen     = geti("Display", "Widescreen", g_cfg.widescreen);
    g_cfg.fpsLimit       = geti("Display", "FrameRateLimit", g_cfg.fpsLimit);
    if (g_cfg.fpsLimit < 0) g_cfg.fpsLimit = 0;
    g_cfg.depthOfField   = geti("Display", "DepthOfField", g_cfg.depthOfField) != 0 ? 1 : 0;   // (any value but 0: on)
    g_cfg.disableLOD     = geti("Display", "DisableLOD", g_cfg.disableLOD);
    g_cfg.fill3D         = geti("Display", "FullScreen3D", g_cfg.fill3D);
    g_cfg.msaa           = geti("Display", "MSAA", g_cfg.msaa);
    g_cfg.aniso          = geti("Display", "AnisotropicFiltering", g_cfg.aniso);
    if (g_cfg.aniso < 0) g_cfg.aniso = 0; if (g_cfg.aniso > 16) g_cfg.aniso = 16;
    g_cfg.showFPS        = geti("Display", "ShowFPS", g_cfg.showFPS);
    // settings whose default changed: applied once to an existing Sherman.ini
    {
        int ver = plat::IniGetInt(ini, "Sherman", "SettingsVersion", 0);
        if (ver < 10) plat::IniSet(ini, "Display", "RoomCulling", "0");   // settings version 10: off by default
        // settings version 12: CD music is switched by the game's own MUSIC option; the menu row that could turn
        // Sherman's player off is gone, so a player turned off there is turned back on
        if (ver < 12) plat::IniSet(ini, "Audio", "CDMusic", "1");
        // settings version 13: DRAW DISTANCE is one setting (draw distance and room culling together), ORIGINAL
        // by default
        if (ver < 13) {
            plat::IniSet(ini, "Display", "DrawDistance", "Original");
            plat::IniSet(ini, "Display", "RoomCulling", "1");
        }
        // settings version 15: ambient occlusion removed; its setting goes too
        if (ver < 15) {
            plat::IniSet(ini, "Display", "AmbientOcclusion", nullptr);
            plat::IniSet(ini, "Debug", "AOView", nullptr);
        }
        // settings version 17: USE MAX SOUNDS on by default; the value the game wrote on its first run is
        // switched on once, and can be switched off again in the game's options
        if (ver < 17) plat::IniSet(ini, "Game", "UseMaxSounds", "TRUE");
        // settings version 17: FIELD OF VIEW in degrees (across a 4:3 view, the game's own being 87) instead of
        // a percentage; a wider view than the original becomes the nearest of 100/110/120
        if (ver < 17) {
            char b[32];
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Display", "FieldOfViewScale", "1").c_str());
            float sc = (float)atof(b);
            const char* deg = "Original";
            if (sc > 1.01f) {
                float d = 2.0f * atanf(sc * tanf(86.7f * 0.5f * 3.14159265f / 180.0f)) * 180.0f / 3.14159265f;
                deg = d < 105 ? "100" : d < 115 ? "110" : "120";
            }
            plat::IniSet(ini, "Display", "FieldOfView", deg);
            plat::IniSet(ini, "Display", "FieldOfViewScale", nullptr);
        }
        // settings version 18: the earlier ENHANCEMENTS is SKY again (DOME/ORIGINAL), and its field of view steps
        // 97/107/117 are 100/110/120
        if (ver == 17) {
            char b[32];
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Display", "Enhancements", "").c_str());
            if (b[0]) plat::IniSet(ini, "Display", "SkyDome", atoi(b) ? "1" : "0");
            plat::IniSet(ini, "Display", "Enhancements", nullptr);
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Display", "FieldOfView", "").c_str());
            int d = atoi(b);
            if (d > 0) plat::IniSet(ini, "Display", "FieldOfView", d < 105 ? "100" : d < 115 ? "110" : "120");
        }
        // settings version 19: DISPLAY is BORDERLESS (covering the monitor, the earlier full screen) or WINDOW; an earlier
        // borderless window at the window size becomes BORDERLESS. The gamepad's defaults are
        // ANALOGUE movement, 31% look speed and LOW stick smoothing: values still at the old
        // defaults (written on an earlier first run) take the new ones, chosen values stay.
        if (ver < 19) {
            char b[32];
            if (plat::IniGetInt(ini, "Display", "Windowed", 0) == 2) plat::IniSet(ini, "Display", "Windowed", "0");
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Gamepad", "Movement", "").c_str());
            if (!_stricmp(b, "Run")) plat::IniSet(ini, "Gamepad", "Movement", "Analogue");
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Gamepad", "LookSpeed", "").c_str());
            if (b[0] && fabs(atof(b) - 1.0) < 0.001) plat::IniSet(ini, "Gamepad", "LookSpeed", "0.315");
            snprintf(b, sizeof b, "%s", plat::IniGet(ini, "Gamepad", "Smoothing", "").c_str());
            if (!strcmp(b, "0")) plat::IniSet(ini, "Gamepad", "Smoothing", "1");
            plat::IniSet(ini, "Sherman", "SettingsVersion", "19");
        }
    }
    EnsurePlatformLines(ini);
    g_cfg.roomCulling    = geti("Display", "RoomCulling", g_cfg.roomCulling);
    g_cfg.cdMusic        = geti("Audio", "CDMusic", g_cfg.cdMusic);
    g_cfg.musicVolume    = geti("Audio", "MusicVolume", g_cfg.musicVolume);
    if (g_cfg.musicVolume < 0) g_cfg.musicVolume = 0; if (g_cfg.musicVolume > 100) g_cfg.musicVolume = 100;
    g_cfg.speakers       = _stricmp(plat::IniGet(ini, "Audio", "Speakers", "Surround").c_str(), "Stereo") == 0 ? 1 : 0;   // (Surround, or Stereo)
    g_cfg.skyDome        = geti("Display", "SkyDome", g_cfg.skyDome) ? 1 : 0;
    g_cfg.waterShader    = geti("Display", "WaterShader", g_cfg.waterShader) ? 1 : 0;
    g_cfg.waterTest      = plat::IniGetInt(ini, "Debug", "WaterTest", 0);
    if (g_cfg.waterTest) Log("water: [Debug] WaterTest=%d", g_cfg.waterTest);
    g_cfg.pixelLighting  = std::min(std::max(geti("Display", "PixelLighting", g_cfg.pixelLighting), 0), 2);
    if (g_cfg.pixelLighting) Log("pixel lighting: %s", g_cfg.pixelLighting == 1 ? "(light sources)" : "(all lights)");
    g_cfg.rawMouse       = geti("Input", "RawMouse", g_cfg.rawMouse) ? 1 : 0;
    g_cfg.mouseSmoothing = std::max(0, std::min(2, geti("Input", "MouseSmoothing", g_cfg.mouseSmoothing)));
    {   // DrawDistance=Original | Unlimited | metres (0 = unlimited)
        char dd[32] = {};
        snprintf(dd, sizeof dd, "%s", plat::IniGet(ini, "Display", "DrawDistance", "Original").c_str());
        if (_stricmp(dd, "Original") == 0) g_cfg.drawDistance = -1;
        else if (_stricmp(dd, "Unlimited") == 0) g_cfg.drawDistance = 0;
        else { int m = atoi(dd); g_cfg.drawDistance = m > 0 ? (float)m : 0; }
    }
    if (g_cfg.msaa != 2 && g_cfg.msaa != 4 && g_cfg.msaa != 8) g_cfg.msaa = 0;
    // HUD options: read leniently ("Bottom Left", "bottomleft", "left", "1"... all work)
    auto getword = [&](const char* sec, const char* key, const char* def) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s", plat::IniGet(ini, sec, key, "\x01").c_str());
        if (strcmp(buf, "\x01") == 0) { plat::IniSet(ini, sec, key, def); snprintf(buf, sizeof buf, "%s", def); }
        std::string w;
        for (const char* p = buf; *p && *p != ';' && *p != '/'; p++) if (isalnum((unsigned char)*p)) w += (char)tolower((unsigned char)*p);
        return w;
    };
    {
        std::string w = getword("HUD", "Position", "Middle");
        if (w.find("left") != std::string::npos || w == "1") g_cfg.hudPos = 1;
        else if (w.find("right") != std::string::npos || w == "2") g_cfg.hudPos = 2;
        else if (w.find("hid") != std::string::npos || w == "off" || w == "none" || w == "3") g_cfg.hudPos = 3;
        else g_cfg.hudPos = 0;
        w = getword("HUD", "Scale", "Medium");
        if (w.find("med") != std::string::npos || w == "1" || w == "65") g_cfg.hudScale = 1;
        else if (w.find("small") != std::string::npos || w == "2" || w == "35") g_cfg.hudScale = 2;
        else g_cfg.hudScale = 0;
    }
    {
        std::string w = getword("Display", "Resolution", "Desktop");     // "1920x1080" or "Desktop"
        int rw = 0, rh = 0;
        if (sscanf(w.c_str(), "%dx%d", &rw, &rh) == 2 && rw >= 320 && rh >= 240 && rw <= 16384 && rh <= 16384) { g_cfg.resW = rw; g_cfg.resH = rh; }
        else g_cfg.resW = g_cfg.resH = 0;
    }
    {
        std::string w = getword("Display", "Movies", "Full");            // Original, Full (the default) or Stretch
        g_cfg.movieMode = (w.find("full") != std::string::npos || w == "1") ? 1 : (w.find("stretch") != std::string::npos || w == "2") ? 2 :
                          (w.find("skip") != std::string::npos || w == "3") ? 3 : 0;
    }
    g_cfg.useMods        = geti("Mods", "UseAlternativeAssets", g_cfg.useMods) != 0;
    g_cfg.vertexFog      = geti("Compatibility", "VertexFog", g_cfg.vertexFog);
    g_cfg.mouseLookRaw   = geti("Input", "MouseLookRaw", g_cfg.mouseLookRaw);
    g_cfg.mouseLookScale = getf("Input", "MouseLookScale", g_cfg.mouseLookScale);
    g_cfg.fpuSingle      = geti("Compatibility", "FPUSinglePrecision", g_cfg.fpuSingle);
    g_cfg.logLevel       = geti("Debug", "LogLevel", g_cfg.logLevel);
    if (g_cfg.windowScale < 1) g_cfg.windowScale = 1;
    Log("config: windowed=%d scale=%d vsync=%d smooth=%d stretch=%d widescreen=%d fpslimit=%d nolod=%d fill3d=%d hud=%d/%d msaa=%d af=%d drawdist=%d mouseLookRaw=%d mouseLookScale=%.2f fpu24=%d",
        g_cfg.windowed, g_cfg.windowScale, g_cfg.vsync, g_cfg.linearPresent, g_cfg.aspectMode, g_cfg.widescreen,
        g_cfg.fpsLimit, g_cfg.disableLOD, g_cfg.fill3D, g_cfg.hudPos, g_cfg.hudScale, g_cfg.msaa, g_cfg.aniso, (int)g_cfg.drawDistance, g_cfg.mouseLookRaw, g_cfg.mouseLookScale, g_cfg.fpuSingle);
}

// ---------------------------------------------------------------- pixel formats
PixFmt PixFmt565() { return PixFmt(); }

void PixFmtFromDD(const DDPIXELFORMAT& pf, PixFmt& f) {
    f = PixFmt();
    if (pf.dwFlags & DDPF_ZBUFFER) {
        f.zbuf = true;
        f.bpp = pf.dwZBufferBitDepth ? pf.dwZBufferBitDepth : 16;
        f.rMask = f.gMask = f.bMask = f.aMask = 0;
        return;
    }
    if (pf.dwFlags & DDPF_PALETTEINDEXED8) {
        f.pal8 = true; f.bpp = 8;
        f.rMask = f.gMask = f.bMask = f.aMask = 0;
        return;
    }
    if (pf.dwFlags & DDPF_RGB) {
        f.bpp = pf.dwRGBBitCount;
        f.rMask = pf.dwRBitMask; f.gMask = pf.dwGBitMask; f.bMask = pf.dwBBitMask;
        f.aMask = (pf.dwFlags & DDPF_ALPHAPIXELS) ? pf.dwRGBAlphaBitMask : 0;
    }
}

void PixFmtToDD(const PixFmt& f, DDPIXELFORMAT& pf) {
    memset(&pf, 0, sizeof pf);
    pf.dwSize = sizeof(DDPIXELFORMAT);
    if (f.zbuf) {
        pf.dwFlags = DDPF_ZBUFFER;
        pf.dwZBufferBitDepth = f.bpp;
        return;
    }
    if (f.pal8) {
        pf.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        pf.dwRGBBitCount = 8;
        return;
    }
    pf.dwFlags = DDPF_RGB | (f.aMask ? DDPF_ALPHAPIXELS : 0);
    pf.dwRGBBitCount = f.bpp;
    pf.dwRBitMask = f.rMask; pf.dwGBitMask = f.gMask; pf.dwBBitMask = f.bMask;
    pf.dwRGBAlphaBitMask = f.aMask;
}

// ---------------------------------------------------------------- registry
struct RegEntry { void* obj; ObjType type; };
static std::unordered_map<const void*, RegEntry> s_reg;
// (each object's interfaces: an object goes without looking through every one registered, of
// which a mission has thousands of surfaces and textures)
static std::unordered_map<const void*, std::vector<const void*>> s_regByObj;
static std::mutex s_regMutex;

void RegPtr(void* iface, void* obj, ObjType t) {
    std::lock_guard<std::mutex> lk(s_regMutex);
    s_reg[iface] = { obj, t };
    auto& v = s_regByObj[obj];
    if (std::find(v.begin(), v.end(), (const void*)iface) == v.end()) v.push_back(iface);
}

void UnregObj(void* obj) {
    std::lock_guard<std::mutex> lk(s_regMutex);
    auto o = s_regByObj.find(obj);
    if (o == s_regByObj.end()) return;
    for (const void* iface : o->second) {
        auto it = s_reg.find(iface);
        if (it != s_reg.end() && it->second.obj == obj) s_reg.erase(it);     // (not if it has gone to another object since)
    }
    s_regByObj.erase(o);
}

void* LookupPtr(const void* iface, ObjType t) {
    if (!iface) return nullptr;
    std::lock_guard<std::mutex> lk(s_regMutex);
    auto it = s_reg.find(iface);
    if (it == s_reg.end() || it->second.type != t) return nullptr;
    return it->second.obj;
}
ApiLockCS g_apiLock;
