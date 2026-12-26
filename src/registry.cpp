// Registry replacement: every registry key the game opens is stored in Sherman.ini
// next to the executable, so the install is portable and needs no registry at all.
//
// Value encoding in the ini:   Name=text            (REG_SZ)
//                              Name=dword:1234      (REG_DWORD, decimal)
//                              Name=hex:0a1b2c...   (REG_BINARY)
#include "common.h"
#include "platform.h"

static std::string IniPath() { return GameDir() + "Sherman.ini"; }

struct FakeKey { std::string section; };
static std::vector<FakeKey> s_keys;
static const uintptr_t kKeyBase = 0x5E000000;   // fake HKEY values handed to the game
static std::mutex s_regLock;

// In-memory copy of each ini section: the game reads its settings many times while
// loading, and reading the ini file from disk every time is slow on Windows.
static std::map<std::string, std::map<std::string, std::string>> s_cache;
static std::string Lower(std::string v) { for (char& c : v) c = (char)tolower((unsigned char)c); return v; }
static std::map<std::string, std::string>& Section(const std::string& sec) {
    auto it = s_cache.find(sec);
    if (it != s_cache.end()) return it->second;
    auto& m = s_cache[sec];
    std::string buf = plat::IniSection(IniPath(), sec.c_str());
    size_t n = buf.size();
    for (const char* p = buf.data(); p < buf.data() + n && *p; p += strlen(p) + 1) {
        const char* eq = strchr(p, '=');
        if (!eq) continue;
        std::string k(p, eq), v(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        size_t a = v.find_first_not_of(' ');
        v = a == std::string::npos ? "" : v.substr(a);
        // GetPrivateProfileString strips one pair of surrounding quotes
        if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
        m[Lower(k)] = v;
    }
    return m;
}
static bool CacheGet(const std::string& sec, const char* name, std::string& out) {
    std::lock_guard<std::mutex> lk(s_regLock);
    auto& m = Section(sec);
    auto it = m.find(Lower(name ? name : ""));
    if (it == m.end()) return false;
    out = it->second;
    return true;
}
static void CacheSet(const std::string& sec, const char* name, const std::string& val) {
    {
        std::lock_guard<std::mutex> lk(s_regLock);
        auto& m = Section(sec);
        std::string k = Lower(name ? name : "");
        auto it = m.find(k);
        if (it != m.end() && it->second == val) return;      // unchanged: no disk write
        m[k] = val;
    }
    plat::IniSet(IniPath(), sec.c_str(), name ? name : "", val.c_str());
}

static bool IsFakeKey(HKEY k, FakeKey** out) {
    uintptr_t v = (uintptr_t)k;
    if (v < kKeyBase || v >= kKeyBase + s_keys.size() * 4) return false;
    *out = &s_keys[(v - kKeyBase) / 4];
    return true;
}

// The game only uses one key; give it a friendly section name.
static std::string SectionFor(HKEY root, const char* sub) {
    std::string s = sub ? sub : "";
    if (s.find("Rainbow Six") != std::string::npos) return "Game";
    for (char& c : s) if (c == '\\') c = '/';
    return s.empty() ? "Root" : s;
}

static LONG WINAPI Hook_RegCreateKeyExA(HKEY root, LPCSTR sub, DWORD, LPSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES,
                                        PHKEY out, LPDWORD disp) {
    if (!out) return ERROR_INVALID_PARAMETER;
    std::lock_guard<std::mutex> lk(s_regLock);
    std::string sec = SectionFor(root, sub);
    size_t i = 0;
    for (; i < s_keys.size(); i++) if (s_keys[i].section == sec) break;
    if (i == s_keys.size()) s_keys.push_back({ sec });
    *out = (HKEY)(kKeyBase + i * 4);
    if (disp) *disp = REG_OPENED_EXISTING_KEY;
    LogOnce(("regkey" + sec).c_str(), "registry key '%s' -> Sherman.ini [%s]", sub ? sub : "", sec.c_str());
    return ERROR_SUCCESS;
}

static LONG WINAPI Hook_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD, REGSAM, PHKEY out) {
    return Hook_RegCreateKeyExA(root, sub, 0, nullptr, 0, 0, nullptr, out, nullptr);
}

static LONG WINAPI Hook_RegCloseKey(HKEY) { return ERROR_SUCCESS; }

static int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Defaults a real install would have written. Folder paths are stored relative to the
// game folder ("." = the folder Sherman runs from) so the install can be moved freely.
static const char* kDefaults[][2] = {
    { "InstallationPath", "." }, { "CDPath", "." }, { "InstallType", "Full" },
    { "ActorPath", ".\\data\\actor" }, { "BitmapPath", ".\\data\\bitmap" }, { "CursorPath", ".\\data\\shell\\cursor" },
    { "EquipmentPath", ".\\data\\kit" }, { "FacesPath", ".\\data\\shell\\faces" }, { "GamePath", ".\\data\\save" },
    { "IconPath", ".\\data\\icon" }, { "JournalPath", ".\\data\\journals" }, { "MapPath", ".\\data\\map" },
    { "MissionPath", ".\\data\\mission" }, { "MissionSplashPath", ".\\data\\text\\splash" },
    { "MissionSplashBMPPath", ".\\data\\splash" }, { "ModelPath", ".\\data\\model" }, { "MotionPath", ".\\data\\motion" },
    { "PlanPath", ".\\data\\plan" }, { "PlotPath", ".\\data\\plot" }, { "SoundPath", ".\\data\\sound" },
    { "TempPath", ".\\data\\temp" }, { "TexturePath", ".\\data\\texture" }, { "VideoPath", ".\\data\\video" },
    { "IntelBitmapPath", ".\\data\\shell\\intel" }, { "BriefingBitmapPath", ".\\data\\shell\\briefing" },
    { "RosterBitmapPath", ".\\data\\shell\\roster" }, { "CharacterPath", ".\\data\\character" },
    { "ShellTextPath", ".\\data\\text\\interface" }, { "BiographyTextPath", ".\\data\\text\\bios" },
    { "BriefingTextPath", ".\\data\\text\\briefing" }, { "IntelTextPath", ".\\data\\text\\intel" },
    { "ProfileTextPath", ".\\data\\text\\profile" }, { "MissionTextPath", ".\\data\\text\\mission" },
    { "EquipTextPath", ".\\data\\text\\kit" }, { "FontPath", ".\\data\\font" }, { "TextPath", ".\\data\\text" },
    { "DialoguePath", ".\\data\\dialogue" }, { "BriefingSoundPath", ".\\data\\sound" },
    { "ActionMusicPath", ".\\data\\sound\\music" },
    // every sound channel the game can mix (a 1998 limit modern hardware doesn't need)
    { "UseMaxSounds", "TRUE" },
};

static std::string GameDirNoSlash() {
    std::string d = GameDir();
    if (!d.empty() && d.back() == '\\') d.pop_back();
    return d;
}

// ".\\data\\x" -> "C:\\Games\\Rainbow Six\\data\\x"
static std::string ExpandPath(const std::string& v) {
    if (v == ".") return GameDirNoSlash();
    if (v.size() >= 2 && v[0] == '.' && v[1] == '\\') return GameDirNoSlash() + v.substr(1);
    return v;
}
// absolute paths inside the game folder are stored relative to it
static std::string RelativePath(const std::string& v) {
    std::string base = GameDirNoSlash();
    if (v.size() >= base.size() && _strnicmp(v.c_str(), base.c_str(), base.size()) == 0) {
        std::string rest = v.substr(base.size());
        if (rest.empty()) return ".";
        if (rest[0] == '\\') return "." + rest;
    }
    return v;
}
static bool IsPathValue(const char* name) {
    size_t n = name ? strlen(name) : 0;
    return n > 4 && strcmp(name + n - 4, "Path") == 0;
}

// The game's Language (a number: its place in data\text\languages.dir, "English", "French",
// "German", "Spanish") picks the folders of text it reads (data\text\interface\French ...). The
// setup copies one language's text only, so the number must be that one: missing, the game
// would write 0 (English), and a French or German install would show the wrong text and stop at
// the first mission. So the language whose text is there decides it, when the value is missing
// or names a language whose text is not there; -1: none found (the game's own choice stands).
static std::vector<std::string> LanguageNames() {
    std::vector<std::string> names;
    if (FILE* f = plat::StdioOpen(GameDir() + "data\\text\\languages.dir", "rb")) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            const char* q = strchr(line, '"');
            const char* c = strstr(line, "//");
            if (!q || (c && c < q)) continue;                  // (a comment line)
            const char* e = strchr(q + 1, '"');
            if (e && e > q + 1 && names.size() < 16) names.push_back(std::string(q + 1, e));
        }
        fclose(f);
    }
    if (names.empty()) names = { "English", "French", "German", "Spanish" };
    return names;
}
static bool LanguageInstalled(const std::vector<std::string>& names, int i) {
    if (i < 0 || (size_t)i >= names.size()) return false;
    for (const char* sub : { "interface", "mission" })
        if (plat::Exists(GameDir() + "data\\text\\" + sub + "\\" + names[i])) return true;
    return false;
}
static int InstalledLanguage(const std::vector<std::string>& names) {
    for (size_t i = 0; i < names.size(); i++) if (LanguageInstalled(names, (int)i)) return (int)i;
    return -1;
}

// the game's language, as its text folders show it ("English", "French", "German", "Spanish"):
// Sherman's menus are shown in it (lang.h)
std::string GameLanguageName() {
    auto names = LanguageNames();
    // the game's Language setting (Sherman.ini), when its text is there; else the text installed
    std::string v; int i = -1;
    if (CacheGet("Game", "Language", v) && v.compare(0, 6, "dword:") == 0) i = (int)strtoul(v.c_str() + 6, nullptr, 10);
    if (!LanguageInstalled(names, i)) i = InstalledLanguage(names);
    return i >= 0 ? names[i] : "English";
}

volatile LONG g_regQueries = 0, g_regWrites = 0;
static LONG WINAPI Hook_RegQueryValueExA(HKEY k, LPCSTR name, LPDWORD, LPDWORD type, LPBYTE data, LPDWORD size) {
    InterlockedIncrement(&g_regQueries);
    FakeKey* fk;
    {
        std::lock_guard<std::mutex> lk(s_regLock);
        if (!IsFakeKey(k, &fk)) return ERROR_INVALID_HANDLE;
    }
    char buf[4096];
    std::string cached;
    bool have = CacheGet(fk->section, name, cached);
    if (name && _stricmp(name, "Language") == 0) {
        int now = have && cached.compare(0, 6, "dword:") == 0 ? (int)strtoul(cached.c_str() + 6, nullptr, 10) : -1;
        auto names = LanguageNames();
        if (!LanguageInstalled(names, now)) {
            int lang = InstalledLanguage(names);
            if (lang >= 0) {
                cached = "dword:" + std::to_string(lang); have = true;
                CacheSet(fk->section, name, cached);
                Log("settings: Language=%d (the language of the text installed)%s", lang, now >= 0 ? ", in place of one not installed" : "");
            }
        }
    }
    if (have) snprintf(buf, sizeof buf, "%s", cached.c_str());
    else {
        const char* def = nullptr;
        for (auto& d : kDefaults) if (name && _stricmp(d[0], name) == 0) def = d[1];
        if (!def) return ERROR_FILE_NOT_FOUND;               // the game writes its own default
        CacheSet(fk->section, name, def);
        snprintf(buf, sizeof buf, "%s", def);
    }
    if (IsPathValue(name) && strncmp(buf, "dword:", 6) != 0 && strncmp(buf, "hex:", 4) != 0)
        snprintf(buf, sizeof buf, "%s", ExpandPath(buf).c_str());

    std::vector<BYTE> bytes; DWORD t;
    if (strncmp(buf, "dword:", 6) == 0) {
        t = REG_DWORD;
        DWORD v = (DWORD)strtoul(buf + 6, nullptr, 10);
        bytes.resize(4); memcpy(bytes.data(), &v, 4);
    } else if (strncmp(buf, "hex:", 4) == 0) {
        t = REG_BINARY;
        for (const char* p = buf + 4; p[0] && p[1]; p += 2) {
            int hi = HexVal(p[0]), lo = HexVal(p[1]);
            if (hi < 0 || lo < 0) break;
            bytes.push_back((BYTE)(hi * 16 + lo));
        }
    } else {
        t = REG_SZ;
        bytes.assign((BYTE*)buf, (BYTE*)buf + strlen(buf) + 1);
    }
    if (type) *type = t;
    DWORD need = (DWORD)bytes.size();
    if (!size) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    if (!data) { *size = need; return ERROR_SUCCESS; }
    if (*size < need) { *size = need; return ERROR_MORE_DATA; }
    memcpy(data, bytes.data(), need);
    *size = need;
    return ERROR_SUCCESS;
}

static LONG WINAPI Hook_RegSetValueExA(HKEY k, LPCSTR name, DWORD, DWORD type, const BYTE* data, DWORD size) {
    InterlockedIncrement(&g_regWrites);
    FakeKey* fk;
    {
        std::lock_guard<std::mutex> lk(s_regLock);
        if (!IsFakeKey(k, &fk)) return ERROR_INVALID_HANDLE;
    }
    std::string val;
    // The game saves its decimal settings (mouse sensitivity, volume) as text but labels them
    // REG_DWORD; the real registry keeps such bytes as they are, so they are kept as text here.
    if (type == REG_DWORD && data && size != 4) type = REG_SZ;
    if (type == REG_DWORD && data && size >= 4) {
        DWORD v; memcpy(&v, data, 4);
        val = "dword:" + std::to_string(v);
    } else if ((type == REG_SZ || type == REG_EXPAND_SZ) && data) {
        val.assign((const char*)data, strnlen((const char*)data, size));
        if (IsPathValue(name)) val = RelativePath(val);
    } else {
        static const char* hx = "0123456789abcdef";
        val = "hex:";
        for (DWORD i = 0; data && i < size; i++) { val += hx[data[i] >> 4]; val += hx[data[i] & 15]; }
    }
    CacheSet(fk->section, name, val);
    return ERROR_SUCCESS;
}

// Earlier Sherman builds stored those mislabelled settings as a number made of their first
// four characters ("0.00"), which read back as a mouse-look speed of 0 (no mouse-look).
// Such damaged values are removed, so the game writes its default again.
static void RepairSettings() {
    const char* keys[] = { "MouseRadiansPerPixel", "Volume" };
    for (const char* k : keys) {
        std::string v;
        if (!CacheGet("Game", k, v)) continue;
        double d = atof(v.c_str());
        bool mouse = strcmp(k, "MouseRadiansPerPixel") == 0;
        bool bad = v.compare(0, 6, "dword:") == 0 || v.compare(0, 4, "hex:") == 0 || d < 0.0 || d > 1.0 ||
                   (mouse && !(d > 0.0));
        if (!bad) continue;
        {
            std::lock_guard<std::mutex> lk(s_regLock);
            Section("Game").erase(Lower(k));
        }
        plat::IniSet(IniPath(), "Game", k, nullptr);
        Log("settings: removed damaged value %s=%s (the game writes its default again)", k, v.c_str());
    }
}

void AddOverride(const char* dll, const char* func, void* fn);
void RegisterRegistryOverrides() {
    RepairSettings();
    AddOverride("ADVAPI32.dll", "RegCreateKeyExA", (void*)Hook_RegCreateKeyExA);
    AddOverride("ADVAPI32.dll", "RegOpenKeyExA", (void*)Hook_RegOpenKeyExA);
    AddOverride("ADVAPI32.dll", "RegQueryValueExA", (void*)Hook_RegQueryValueExA);
    AddOverride("ADVAPI32.dll", "RegSetValueExA", (void*)Hook_RegSetValueExA);
    AddOverride("ADVAPI32.dll", "RegCloseKey", (void*)Hook_RegCloseKey);
    Log("registry redirected to %s", IniPath().c_str());
}
