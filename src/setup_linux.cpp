// Sherman Setup for Linux (Sherman-vX.XX-Linux-x86.AppImage): the Windows setup's window and
// work on Linux. It asks for the Rainbow Six folder (or the GOG installer) and where Sherman goes
// (~/.local/share/Sherman suggested), then builds Sherman there: the program "Sherman" with the
// game's code and data from the user's own RainbowSix.exe (and Eagle Watch's) after it, the films'
// libraries, the game's files and two launchers. What it does is setup_core.cpp, the same as on
// Windows; this file is its window (SDL3, drawn by itself) and the Linux parts.
//
// Also usable without the window, as the Windows setup:
//   Sherman-vX.XX-Linux-x86.AppImage --source <folder> --dest <folder> [--migrate] [--plans]
//   [--eaglewatch [<Eagle Watch CD folder, or its disc image>]] [--ewmigrate] [--ewplans] [--language english|french|german]
#include "setup_core.h"
#include "lang.h"
#include <SDL3/SDL.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>
#include <cerrno>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

#ifndef SHERMAN_VERSION
#define SHERMAN_VERSION "?"
#endif

// built in: the typeface (Liberation Sans, SIL Open Font Licence), the picture, the icon
#define INCBIN(name, file) \
    asm(".section .rodata\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file "\"\n.global " #name "_end\n" #name "_end:\n.byte 0\n.previous\n"); \
    extern "C" const unsigned char name[], name##_end[];
INCBIN(g_fontRegular, "third_party/fonts/liberation/LiberationSans-Regular.ttf")
INCBIN(g_fontBold, "third_party/fonts/liberation/LiberationSans-Bold.ttf")
INCBIN(g_art, "res/sherman_guy.bgra")
INCBIN(g_icon, "build/linux/sherman_icon.png")

// ------------------------------------------------------------------ what the install writes (the Linux parts)
static std::string s_runtime;            // where the setup keeps Sherman and its libraries
static void HostStatus(const std::string& s, bool error);
static void HostProgress(int done, int total);
static std::string ExeDir() {
    char b[4096]; ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    if (n <= 0) return "./";
    b[n] = 0; std::string p = b;
    return p.substr(0, p.find_last_of('/') + 1);
}
static void FindRuntime() {
    std::string d = ExeDir();
    for (const char* sub : { "../share/sherman/", "runtime/", "" })
        if (sfs::IsFile(d + sub + "Sherman")) { s_runtime = d + sub; return; }
}
static bool WriteProgram(const std::string& dst, const std::vector<uint8_t>& tail) {
    std::vector<uint8_t> out;
    if (s_runtime.empty() || !sfs::ReadAll(s_runtime + "Sherman", out)) { HostStatus(TR("This setup program is damaged (Sherman is missing from it)."), true); return false; }
    out.insert(out.end(), tail.begin(), tail.end());                // the game, after Sherman's own program
    std::string p = dst + "Sherman";
    if (!sfs::WriteAll(p, out.data(), out.size())) { HostStatus(TRF("Could not write %s (is Sherman running?)", p.c_str()), true); return false; }
    chmod(sfs::Native(p).c_str(), 0755);
    return true;
}
static bool WriteLibraries(const std::string& dst) {
    // FFmpeg (LGPL 2.1): the film decoder for replacement films and Eagle Watch's films
    for (const char* l : { "libavutil.so.59", "libswresample.so.5", "libswscale.so.8", "libavcodec.so.61", "libavformat.so.61" }) {
        if (!sfs::IsFile(s_runtime + l)) { HostStatus(TR("This setup program is damaged (FFmpeg is missing from it)."), true); return false; }
        if (!sfs::Copy(s_runtime + l, dst + l)) { HostStatus(TRF("Could not write %s", (dst + l).c_str()), true); return false; }
        chmod(sfs::Native(dst + l).c_str(), 0755);
    }
    HostStatus(TR("  FFmpeg film decoder written (avcodec, avformat, avutil, swscale, swresample)."), false);
    return true;
}
// launchers in the folder itself (nothing is put anywhere else). Steam, adding one as a game,
// takes its Exec line as it is, so it names Sherman by its full path (and Path is its folder).
static std::string ExecQuote(const std::string& p) {    // an argument of a .desktop Exec line (quoted if it must be)
    if (p.find_first_of(" \t\n\"'\\><~|&;$*?#()`=%") == std::string::npos) return p;
    std::string q = "\"";
    for (char c : p) { if (c == '"' || c == '`' || c == '$' || c == '\\') q += "\\\\"; q += c; }
    return q + "\"";
}
static std::string MakeLaunchers(const std::string& dst, bool ew) {
    sfs::WriteAll(dst + "sherman.png", g_icon, (size_t)(g_icon_end - g_icon));
    std::string dir = sfs::Native(dst);
    if (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    std::string icon = dir + "/sherman.png", exe = dir + "/Sherman";
    auto desktop = [&](const char* file, const char* name, const char* args) {
        std::string t = std::string("[Desktop Entry]\nType=Application\nName=") + name +
            "\nComment=Played with Sherman\nExec=" + ExecQuote(exe) + args + "\nPath=" + dir + "\nIcon=" + icon +
            "\nTerminal=false\nCategories=Game;\n";
        std::string p = dst + file;
        bool ok = sfs::WriteAll(p, t.data(), t.size());
        if (ok) chmod(sfs::Native(p).c_str(), 0755);
        return ok;
    };
    bool r6 = desktop("Rainbow Six.desktop", "Tom Clancy's Rainbow Six", "");
    bool mp = ew && desktop("Eagle Watch.desktop", "Tom Clancy's Rainbow Six: Eagle Watch", " -missionpack");
    if (r6 && mp) return TR("  Made the launchers \"Rainbow Six.desktop\" and \"Eagle Watch.desktop\" (Sherman -missionpack).");
    if (r6) return TR("  Made the launcher \"Rainbow Six.desktop\".");
    return "";
}
// TinyCC (LGPL 2.1, a program of its own: run, not linked in), in the setup's tcc folder
static bool WriteCompiler(const std::string& work) {
    return !s_runtime.empty() && sfs::IsFile(s_runtime + "tcc/tcc") && sfs::Copy(s_runtime + "tcc/libtcc1.a", work + "libtcc1.a");
}
static bool RunCompiler(const std::string& work, const std::vector<std::string>& args, std::string& output) {
    std::string prog = s_runtime + "tcc/tcc", dir = sfs::Native(work);
    std::vector<char*> av; av.push_back((char*)prog.c_str());       // (made before fork: no allocating after it)
    for (auto& a : args) av.push_back((char*)a.c_str());
    av.push_back(nullptr);
    int fd[2];
    if (pipe(fd) != 0) { output = "no pipe"; return false; }
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); output = TR("it could not be started"); return false; }
    if (pid == 0) {
        dup2(fd[1], 1); dup2(fd[1], 2); close(fd[0]); close(fd[1]);
        if (chdir(dir.c_str()) != 0) _exit(126);
        if (nice(5) == -1) {}
        execv(prog.c_str(), av.data());
        _exit(127);
    }
    close(fd[1]);
    char buf[4096]; ssize_t n;
    while ((n = read(fd[0], buf, sizeof buf)) > 0) if (output.size() < 65536) output.append(buf, (size_t)n);
    close(fd[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127 && output.empty()) output = TR("it could not be started");
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
static const SetupHost kHost = { HostStatus, HostProgress, "Sherman", WriteProgram, WriteLibraries, MakeLaunchers,
    "Run Sherman there to play (or open \"Rainbow Six.desktop\").",
    "Run Sherman there to play, or Sherman -missionpack (\"Eagle Watch.desktop\") for the mission pack.", true,
    WriteCompiler, RunCompiler };

// ------------------------------------------------------------------ the window's state
static SetupOptions s_opt;
static bool s_quiet = false;
static std::mutex s_mx;
static std::vector<std::pair<std::string, bool>> s_lines;      // the box's lines (error: red)
static std::vector<std::pair<std::string, bool>> s_pending;    // from the installing thread
static std::atomic<int> s_pDone{ 0 }, s_pTotal{ 0 };
static std::atomic<int> s_finished{ -1 };                     // -1 running/idle, 0 failed, 1 done
static bool s_busy = false, s_installed = false, s_failed = false, s_doneLine = false;
static void HostStatus(const std::string& s, bool error) {
    if (s_quiet) { printf("%s\n", s.c_str()); fflush(stdout); return; }
    std::lock_guard<std::mutex> l(s_mx); s_pending.push_back({ s, error });
}
static void HostProgress(int done, int total) { s_pTotal = total; s_pDone = done; }
static int SDLCALL InstallThread(void*) {
    bool ok = SetupInstall(s_opt, kHost);
    s_finished = ok ? 1 : 0;
    SDL_Event e = {}; e.type = SDL_EVENT_USER; SDL_PushEvent(&e);
    return 0;
}

// ------------------------------------------------------------------ drawing: text
static SDL_Window* s_win; static SDL_Renderer* s_ren;
static float K = 1;                                            // pixels per layout unit
struct Font {
    stbtt_fontinfo info; float px = 0; int asc = 0, desc = 0, gap = 0;
    stbtt_packedchar chars[224]; SDL_Texture* tex = nullptr; int texW = 512, texH = 512;
    void Make(const unsigned char* ttf, float size) {
        stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0));
        px = size * K;
        float s = stbtt_ScaleForPixelHeight(&info, px);
        int a, d, g; stbtt_GetFontVMetrics(&info, &a, &d, &g);
        asc = (int)ceilf(a * s); desc = (int)floorf(d * s); gap = (int)(g * s);
        std::vector<unsigned char> bmp;
        for (;;) {
            bmp.assign((size_t)texW * texH, 0);
            stbtt_pack_context pc;
            stbtt_PackBegin(&pc, bmp.data(), texW, texH, 0, 1, nullptr);
            stbtt_PackSetOversampling(&pc, 2, 1);
            int ok = stbtt_PackFontRange(&pc, ttf, 0, px, 32, 224, chars);
            stbtt_PackEnd(&pc);
            if (ok) break;
            texW *= 2; texH *= 2;
        }
        std::vector<uint32_t> rgba((size_t)texW * texH);
        for (size_t i = 0; i < rgba.size(); i++) rgba[i] = ((uint32_t)bmp[i] << 24) | 0xFFFFFF;
        tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, texW, texH);
        SDL_UpdateTexture(tex, nullptr, rgba.data(), texW * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    }
    int LineH() const { return asc - desc + gap; }
};
static Font s_font, s_bold, s_title, s_big;
static uint32_t NextChar(const std::string& s, size_t& i) {      // UTF-8
    unsigned char c = (unsigned char)s[i++];
    if (c < 0x80) return c;
    int n = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
    uint32_t u = n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
    for (int k = 0; k < n && i < s.size(); k++) u = (u << 6) | ((unsigned char)s[i++] & 0x3F);
    return n ? u : '?';
}
static int Glyph(uint32_t u) { if (u == 0x2019) u = '\''; if (u == 0x2014 || u == 0x2013) u = '-'; return u >= 32 && u < 256 ? (int)u - 32 : '?' - 32; }
static float TextW(const Font& f, const std::string& s) {     // in pixels
    float x = 0;
    for (size_t i = 0; i < s.size();) x += f.chars[Glyph(NextChar(s, i))].xadvance;
    return x;
}
static void DrawText(const Font& f, const std::string& s, float x, float y, SDL_Color c) {   // x, y in pixels: the top of the line
    SDL_SetTextureColorMod(f.tex, c.r, c.g, c.b); SDL_SetTextureAlphaMod(f.tex, c.a);
    float bx = x, by = y + f.asc;
    for (size_t i = 0; i < s.size();) {
        stbtt_aligned_quad q;
        stbtt_GetPackedQuad(f.chars, f.texW, f.texH, Glyph(NextChar(s, i)), &bx, &by, &q, 0);
        SDL_FRect src = { q.s0 * f.texW, q.t0 * f.texH, (q.s1 - q.s0) * f.texW, (q.t1 - q.t0) * f.texH };
        SDL_FRect dst = { q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0 };
        SDL_RenderTexture(s_ren, f.tex, &src, &dst);
    }
}
// lines of text no wider than w (pixels), broken between words
static std::vector<std::string> Wrap(const Font& f, const std::string& s, float w) {
    std::vector<std::string> out;
    size_t lead = s.find_first_not_of(' ');
    if (lead == std::string::npos) { out.push_back(""); return out; }
    std::string indent = s.substr(0, lead), line = indent;          // (a line's leading spaces stay)
    size_t i = lead;
    while (i <= s.size()) {
        size_t j = s.find(' ', i); if (j == std::string::npos) j = s.size();
        std::string word = s.substr(i, j - i);
        std::string test = line == indent ? line + word : line + " " + word;
        if (line != indent && TextW(f, test) > w) { out.push_back(line); line = indent + word; }
        else line = test;
        i = j + 1;
    }
    out.push_back(line);
    return out;
}

// ------------------------------------------------------------------ drawing: the controls
static const SDL_Color kText = { 240, 240, 240, 255 }, kGrey = { 130, 130, 135, 255 }, kRed = { 255, 110, 110, 255 }, kGreen = { 100, 145, 60, 255 };   // (kGreen: a military green)
static void Fill(float x, float y, float w, float h, SDL_Color c) { SDL_SetRenderDrawColor(s_ren, c.r, c.g, c.b, c.a); SDL_FRect r = { x * K, y * K, w * K, h * K }; SDL_RenderFillRect(s_ren, &r); }
static void Frame(float x, float y, float w, float h, SDL_Color c) { SDL_SetRenderDrawColor(s_ren, c.r, c.g, c.b, c.a); SDL_FRect r = { x * K, y * K, w * K, h * K }; SDL_RenderRect(s_ren, &r); }
static void Label(const Font& f, const std::string& s, float x, float y, SDL_Color c = kText) { DrawText(f, s, x * K, y * K, c); }
static void LabelCentred(const Font& f, const std::string& s, float x, float y, float w, SDL_Color c = kText) { DrawText(f, s, x * K + (w * K - TextW(f, s)) / 2, y * K, c); }

struct Rect { float x, y, w, h; bool In(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
static float s_mx_ = -1, s_my_ = -1;                // the pointer (layout units)
static bool s_down = false;                         // the button is held
static int s_pressed = 0;                           // the control the button went down on
static int s_clicked = 0;                           // the control clicked this frame
static int s_focus = 0;                             // the text field typed into
enum { ID_DST = 1, ID_DSTB, ID_SRC, ID_SRCB, ID_SRCI, ID_MIGRATE, ID_PLANS, ID_EW, ID_EWSRC, ID_EWB, ID_EWLANG, ID_EWSAVES, ID_EWPLANS, ID_BUILD, ID_CANCEL, ID_EWI, ID_LANG0 };

static bool Button(int id, const std::string& text, Rect r, bool enabled, bool def = false) {
    bool hot = enabled && r.In(s_mx_, s_my_);
    SDL_Color face = !enabled ? SDL_Color{ 52, 52, 56, 255 } : hot && s_down && s_pressed == id ? SDL_Color{ 0, 84, 153, 255 } : hot ? SDL_Color{ 78, 78, 84, 255 } : SDL_Color{ 64, 64, 69, 255 };
    Fill(r.x, r.y, r.w, r.h, face);
    Frame(r.x, r.y, r.w, r.h, !enabled ? SDL_Color{ 70, 70, 75, 255 } : hot || def ? SDL_Color{ 0, 120, 215, 255 } : SDL_Color{ 100, 100, 106, 255 });
    if (def && enabled) Frame(r.x + 1, r.y + 1, r.w - 2, r.h - 2, SDL_Color{ 0, 120, 215, 255 });
    LabelCentred(s_font, text, r.x, r.y + (r.h - s_font.LineH() / K) / 2, r.w, enabled ? kText : kGrey);
    return enabled && s_clicked == id;
}
static bool Check(int id, const std::string& text, Rect r, bool& on, bool enabled, bool textLeft = false) {
    float bx = textLeft ? r.x + r.w - 15 : r.x, ty = r.y + (r.h - s_font.LineH() / K) / 2;
    float by = r.y + (r.h - 15) / 2;
    bool hot = enabled && r.In(s_mx_, s_my_);
    Fill(bx, by, 15, 15, enabled ? SDL_Color{ 32, 32, 35, 255 } : SDL_Color{ 48, 48, 52, 255 });
    Frame(bx, by, 15, 15, !enabled ? SDL_Color{ 70, 70, 75, 255 } : hot ? SDL_Color{ 0, 120, 215, 255 } : SDL_Color{ 160, 160, 165, 255 });
    if (on) {                                       // the tick
        SDL_SetRenderDrawColor(s_ren, 240, 240, 240, 255);
        for (float d = -0.8f; d <= 0.8f; d += 0.4f) {
            SDL_RenderLine(s_ren, (bx + 3) * K, (by + 7.5f + d) * K, (bx + 6.5f) * K, (by + 11 + d) * K);
            SDL_RenderLine(s_ren, (bx + 6.5f) * K, (by + 11 + d) * K, (bx + 12) * K, (by + 4 + d) * K);
        }
    }
    if (textLeft) Label(s_font, text, bx - 6 - TextW(s_font, text) / K, ty, enabled ? kText : kGrey);
    else Label(s_font, text, bx + 21, ty, enabled ? kText : kGrey);
    if (enabled && s_clicked == id) { on = !on; return true; }
    return false;
}
// a one-line text field
struct Field { std::string text; size_t caret = 0; float scroll = 0; };
static Field s_fields[3];                           // destination, Rainbow Six, Eagle Watch CD
static Field* FieldOf(int id) { return id == ID_DST ? &s_fields[0] : id == ID_SRC ? &s_fields[1] : id == ID_EWSRC ? &s_fields[2] : nullptr; }
static void TextField(int id, Rect r, bool enabled) {
    Field& f = *FieldOf(id);
    if (!enabled && s_focus == id) s_focus = 0;
    Fill(r.x, r.y, r.w, r.h, enabled ? SDL_Color{ 32, 32, 35, 255 } : SDL_Color{ 48, 48, 52, 255 });
    Frame(r.x, r.y, r.w, r.h, s_focus == id ? SDL_Color{ 0, 120, 215, 255 } : enabled ? SDL_Color{ 110, 110, 116, 255 } : SDL_Color{ 70, 70, 75, 255 });
    float inner = (r.w - 8) * K;
    if (f.caret > f.text.size()) f.caret = f.text.size();
    float cx = TextW(s_font, f.text.substr(0, f.caret)), tw = TextW(s_font, f.text);
    if (s_focus == id) { if (cx - f.scroll > inner) f.scroll = cx - inner; if (cx < f.scroll) f.scroll = cx; }
    else f.scroll = tw > inner ? tw - inner : 0;   // (the end of a long path shows)
    SDL_Rect clip = { (int)((r.x + 3) * K), (int)(r.y * K), (int)((r.w - 6) * K), (int)(r.h * K) };
    SDL_SetRenderClipRect(s_ren, &clip);
    float ty = (r.y + (r.h - s_font.LineH() / K) / 2) * K;
    DrawText(s_font, f.text, (r.x + 4) * K - f.scroll, ty, enabled ? kText : kGrey);
    if (s_focus == id && (SDL_GetTicks() / 530) % 2 == 0) {
        float x = (r.x + 4) * K - f.scroll + cx;
        SDL_SetRenderDrawColor(s_ren, 240, 240, 240, 255);
        SDL_RenderLine(s_ren, x, ty, x, ty + s_font.LineH());
    }
    SDL_SetRenderClipRect(s_ren, nullptr);
    if (enabled && s_clicked == id) {               // focus, and the caret where it was clicked
        s_focus = id;
        float want = (s_mx_ - r.x - 4) * K + f.scroll;
        size_t i = 0, best = 0;
        while (i <= f.text.size()) {
            if (TextW(s_font, f.text.substr(0, i)) <= want + 2) best = i;
            if (i == f.text.size()) break;
            size_t k = i; NextChar(f.text, k); i = k;
        }
        f.caret = best;
    }
}
static void Group(float x, float y, float w, float h) { Frame(x, y, w, h, SDL_Color{ 82, 82, 88, 255 }); }

// ------------------------------------------------------------------ the window's logic (as setup.cpp's)
static bool s_migrate = false, s_plans = false, s_ew = false, s_ewSaves = false, s_ewPlans = false;
// the language (see setup.cpp): its own box under Eagle Watch's, listing the languages there are
static int s_lang = 0; static bool s_langOpen = false;           // (s_lang: kSetupLanguages' index)
static std::vector<int> s_langList;                              // the list's entries (kSetupLanguages' indexes)
static const int kR6Y = 82, kEwY = 220, kLangY = 358;           // the tops of the Rainbow Six, Eagle Watch and language boxes
static std::string s_r6Note = "Rainbow Six folder (with RainbowSix.exe), or the GOG installer of Rainbow Six:";
static bool s_ewFolder = false;                  // (the Eagle Watch field: a CD folder, not a disc image)
static bool s_ewFound = false, s_ewMedia = false, s_ewWasFound = false, s_ewWasMedia = false, s_langEnabled = true;
static bool s_canMigrate = false, s_canPlans = false, s_canEwSaves = false, s_canEwPlans = false;
static std::string s_ewNote, s_lastSrc = "\x01", s_lastEw = "\x01";
static std::string s_defaultDst;
static void UpdateEagleWatch(bool srcChanged) {
    std::string src = s_fields[1].text;
    bool found = !src.empty() && SetupEagleWatchInstalledIn(src);
    // (see setup.cpp: what the Rainbow Six box holds, and the one language, a choice only among
    // those this copy of Rainbow Six has text in, and Eagle Watch too when installed with it)
    if (srcChanged) {
        int kind = src.empty() ? 0 : SetupRainbowSixKind(src);
        s_r6Note = kind == 1 ? "Rainbow Six v1.04 found." : kind == 2 ? "Rainbow Six v1.04 GOG installer found." :
                   kind == 3 ? "This RainbowSix.exe cannot be used (it must be the unprotected v1.04)." :
                   "Rainbow Six folder (with RainbowSix.exe), or the GOG installer of Rainbow Six:";
        bool have[3]; SetupRainbowSixLanguages(src, have);
        int ewLanguages = 3;
        std::string l = src.empty() ? std::string() : found ? SetupDetectEwLanguage(src, &ewLanguages) : SetupDetectLanguage(src);
        if (kind == 2) l = "english";
        if (found && ewLanguages <= 1) for (int i = 0; i < 3; i++) have[i] = l == kSetupLanguages[i];
        s_langList.clear();
        for (int i = 0; i < 3; i++) if (have[i]) s_langList.push_back(i);
        s_lang = s_langList.empty() ? 0 : s_langList[0];
        for (int i : s_langList) if (l == kSetupLanguages[i]) s_lang = i;
    }
    s_langEnabled = !s_langList.empty();       // (greyed only with no game found)
    if (found) {
        s_ewNote = "Eagle Watch found in the Rainbow Six folder.";
        s_ewMedia = false;
        if (!s_ewWasFound) s_ew = true;
    } else {
        bool folder = SetupEagleWatchMedia(s_fields[2].text), image = !folder && SetupEagleWatchImage(s_fields[2].text), media = folder || image;
        s_ewNote = folder ? "Eagle Watch CD found." : image ? "Eagle Watch disc image found." : "Eagle Watch CD, a copy of it, or a disc image:";
        s_ewFolder = folder;
        if (media && !s_ewWasMedia) s_ew = true;
        if (!media) s_ew = false;
        s_ewWasMedia = media; s_ewMedia = media;
    }
    s_ewFound = found; s_ewWasFound = found;
    std::string srcData = src.empty() || sfs::IsFile(sfs::FullPath(src)) ? std::string() : sfs::Slash(sfs::FullPath(src)) + "data\\";
    s_canMigrate = !srcData.empty() && SetupHasCampaigns(srcData, ".cmp");
    s_canPlans = !srcData.empty() && SetupHasOwnPlans(srcData, false);
    bool on = (found || s_ewMedia) && s_ew;
    std::string ewData = found ? srcData : (s_ewMedia && s_ewFolder ? sfs::Slash(sfs::FullPath(s_fields[2].text)) + "data\\" : std::string());
    s_canEwSaves = on && !ewData.empty() && SetupHasCampaigns(ewData, ".mpc");
    s_canEwPlans = on && !ewData.empty() && SetupHasOwnPlans(ewData, true);
}

// the system's folder and file choosers (they answer from their own thread)
struct Chosen { int field; std::string path; };
static void SDLCALL OnChosen(void* user, const char* const* list, int) {
    if (!list || !list[0]) return;
    SDL_Event e = {}; e.type = SDL_EVENT_USER + 1; e.user.code = (int)(intptr_t)user;
    e.user.data1 = SDL_strdup(list[0]);
    SDL_PushEvent(&e);
}
static void ChooseFolder(int field, const std::string& start) {
    SDL_ShowOpenFolderDialog(OnChosen, (void*)(intptr_t)field, s_win, start.empty() ? nullptr : start.c_str(), false);
}
static void ChooseInstaller() {
    const SDL_DialogFileFilter filters[] = { { TR("GOG installer (setup_*.exe)"), "exe" }, { TR("All files"), "*" } };
    SDL_ShowOpenFileDialog(OnChosen, (void*)(intptr_t)ID_SRC, s_win, filters, 2, nullptr, false);
}

// the status box: wrapped lines, scrolled to the newest while new lines come (and the box was
// at its end); scrolled back with the wheel, by dragging its text (the touch screen too) or its
// scroll bar, a click beside the bar's handle, or the keys (Page Up/Down, the arrows, Home/End)
static bool s_hoverStatus = false;
static float s_scroll = 0; static bool s_follow = true;
static Rect s_statusR = {};                         // (as last drawn)
static float s_maxScroll = 0, s_viewH = 0, s_barY = 0, s_barH = 0;
static int s_statusDrag = 0;                        // 1: its text dragged, 2: its scroll bar's handle
static float s_dragY = 0, s_dragScroll = 0;
static void ScrollStatus(float to) {
    s_scroll = to < 0 ? 0 : to > s_maxScroll ? s_maxScroll : to;
    s_follow = s_scroll >= s_maxScroll - 0.5f;      // (back at the end: new lines followed again)
}
static bool StatusPress(float x, float y) {
    if (!s_statusR.In(x, y)) return false;
    s_dragY = y; s_dragScroll = s_scroll;
    if (s_maxScroll > 0 && x >= s_statusR.x + s_statusR.w - 12) {     // the scroll bar
        if (y >= s_barY && y < s_barY + s_barH) s_statusDrag = 2;
        else ScrollStatus(s_scroll + (y < s_barY ? -1 : 1) * s_viewH * 0.9f);   // (a page)
    } else s_statusDrag = 1;
    return true;
}
static void StatusDragTo(float y) {
    if (s_statusDrag == 1) ScrollStatus(s_dragScroll - (y - s_dragY) * K);
    else if (s_statusDrag == 2 && s_statusR.h > s_barH) ScrollStatus(s_dragScroll + (y - s_dragY) * s_maxScroll / (s_statusR.h - s_barH));
}
static bool StatusKey(SDL_Keycode k) {
    float line = s_font.LineH();
    switch (k) {
    case SDLK_PAGEUP: ScrollStatus(s_scroll - s_viewH * 0.9f); return true;
    case SDLK_PAGEDOWN: ScrollStatus(s_scroll + s_viewH * 0.9f); return true;
    case SDLK_UP: ScrollStatus(s_scroll - line); return true;
    case SDLK_DOWN: ScrollStatus(s_scroll + line); return true;
    case SDLK_HOME: ScrollStatus(0); return true;
    case SDLK_END: ScrollStatus(s_maxScroll); return true;
    }
    return false;
}
static void StatusBox(Rect r) {
    Fill(r.x, r.y, r.w, r.h, SDL_Color{ 32, 32, 35, 255 });
    Frame(r.x, r.y, r.w, r.h, SDL_Color{ 110, 110, 116, 255 });
    std::vector<std::pair<std::string, int>> rows;   // (kind 0 text, 1 error, 2 done)
    float w = (r.w - 24) * K;
    for (auto& l : s_lines) for (auto& p : Wrap(s_font, l.first, w)) rows.push_back({ p, l.second ? 1 : 0 });
    if (s_doneLine) { rows.push_back({ "", 0 }); rows.push_back({ TR("Installation complete!"), 2 }); }
    float lh = s_font.LineH(), total = 0;
    for (auto& row : rows) total += row.second == 2 ? s_big.LineH() : lh;
    float view = (r.h - 8) * K, maxScroll = total > view ? total - view : 0;
    if (s_follow) s_scroll = maxScroll;
    if (s_scroll > maxScroll) s_scroll = maxScroll; if (s_scroll < 0) s_scroll = 0;
    s_statusR = r; s_maxScroll = maxScroll; s_viewH = view; s_barH = 0;
    SDL_Rect clip = { (int)((r.x + 1) * K), (int)((r.y + 1) * K), (int)((r.w - 2) * K), (int)((r.h - 2) * K) };
    SDL_SetRenderClipRect(s_ren, &clip);
    float y = (r.y + 4) * K - s_scroll;
    for (auto& row : rows) {
        const Font& f = row.second == 2 ? s_big : s_font;
        if (y + f.LineH() > 0 && y < (r.y + r.h) * K) DrawText(f, row.first, (r.x + 6) * K, y, row.second == 1 ? kRed : row.second == 2 ? kGreen : kText);
        y += f.LineH();
    }
    SDL_SetRenderClipRect(s_ren, nullptr);
    if (maxScroll > 0) {                            // the scroll bar
        float bh = r.h * view / total; if (bh < 20) bh = 20;
        float by = r.y + (r.h - bh) * (s_scroll / maxScroll);
        s_barY = by; s_barH = bh;
        Fill(r.x + r.w - 10, r.y + 1, 9, r.h - 2, SDL_Color{ 48, 48, 52, 255 });
        Fill(r.x + r.w - 9, by + 1, 7, bh - 2, SDL_Color{ 110, 110, 116, 255 });
    }
    if (r.In(s_mx_, s_my_)) s_hoverStatus = true;
}

// ------------------------------------------------------------------ the window
static void ChooseDiscImage() {
    const SDL_DialogFileFilter filters[] = { { TR("Disc images (.cue, .bin, .iso)"), "cue;bin;img;iso" }, { TR("All files"), "*" } };
    SDL_ShowOpenFileDialog(OnChosen, (void*)(intptr_t)ID_EWSRC, s_win, filters, 2, nullptr, false);
}

static SDL_Texture* s_artTex = nullptr; static int s_artW = 0, s_artH = 0;
static const int kArtBottom = 398, kArtLeft = 16;   // (the picture ends where the language box does; its top level with the first box's)

static void StartInstall() {
    s_opt.src = s_fields[1].text; s_opt.dst = s_fields[0].text; s_opt.defaultDst = s_defaultDst;
    s_opt.migrate = s_migrate && s_canMigrate; s_opt.plans = s_plans && s_canPlans;
    bool ewEnabled = s_ewFound || s_ewMedia;
    s_opt.ew = ewEnabled && s_ew; s_opt.ewSaves = s_opt.ew && s_ewSaves && s_canEwSaves; s_opt.ewPlans = s_opt.ew && s_ewPlans && s_canEwPlans;
    s_opt.ewDir = s_ewFound ? "" : s_fields[2].text;
    s_opt.language = s_langList.empty() ? "" : kSetupLanguages[s_lang];
    s_busy = true; s_failed = false; s_doneLine = false; s_follow = true;
    { std::lock_guard<std::mutex> l(s_mx); s_lines.clear(); s_pending.clear(); }
    s_pDone = 0; s_pTotal = 0; s_finished = -1;
    s_focus = 0;
    SDL_DetachThread(SDL_CreateThread(InstallThread, "install", nullptr));
}

static void DrawWindow() {
    const int W = 16 + s_artW + 16 + 498 + 16, L = 16 + s_artW + 16, R = W - 16, IL = L + 10, IR = R - 10;
    const int kStatusTop = kArtBottom + 8, kStatusH = 156, kButtonsTop = kStatusTop + kStatusH + 14;
    bool idle = !s_busy && !s_installed;
    SDL_SetRenderDrawColor(s_ren, 45, 45, 48, 255);
    SDL_RenderClear(s_ren);
    if (s_artTex) { SDL_FRect d = { (float)kArtLeft * K, (float)(kArtBottom - s_artH) * K, s_artW * K, s_artH * K }; SDL_RenderTexture(s_ren, s_artTex, nullptr, &d); }
    // where to install
    int y = 10;
    Group(L, y, R - L, 64);
    Label(s_font, TR("Install Sherman in:"), IL, y + 12);
    TextField(ID_DST, { (float)IL, y + 32.f, (float)(IR - 100 - IL), 24 }, idle);
    if (Button(ID_DSTB, TR("Browse..."), { IR - 90.f, y + 31.f, 90, 26 }, idle)) ChooseFolder(0, s_fields[0].text);
    // Rainbow Six
    // (laid out as the Eagle Watch section: what was found, the folder or the installer, the
    // migrate boxes)
    const char* langs[3] = { TR("English"), TR("French"), TR("German") };
    bool langOn = idle && s_langEnabled;
    y = kR6Y;
    Group(L, y, R - L, 130);
    LabelCentred(s_title, TR("Tom Clancy's Rainbow Six v1.04"), IL, y + 10, IR - IL);
    Label(s_font, TR(s_r6Note.c_str()), IL, y + 45, idle ? kText : kGrey);
    TextField(ID_SRC, { (float)IL, y + 68.f, (float)(IR - 200 - IL), 24 }, idle);
    if (Button(ID_SRCB, TR("Browse..."), { IR - 190.f, y + 67.f, 90, 26 }, idle)) ChooseFolder(1, s_fields[1].text);
    if (Button(ID_SRCI, TR("Installer..."), { IR - 90.f, y + 67.f, 90, 26 }, idle)) ChooseInstaller();
    if (!s_canMigrate) s_migrate = false;
    if (!s_canPlans) s_plans = false;
    if (!s_canEwSaves) s_ewSaves = false;
    if (!s_canEwPlans) s_ewPlans = false;
    Check(ID_MIGRATE, TR("Migrate saved campaigns"), { (float)IL, y + 98.f, (IR - IL) / 2.f - 8, 22 }, s_migrate, idle && s_canMigrate);
    Check(ID_PLANS, TR("Migrate custom plans"), { IL + (IR - IL) / 2.f, y + 98.f, (IR - IL) / 2.f, 22 }, s_plans, idle && s_canPlans);
    // Eagle Watch
    y = kEwY;
    Group(L, y, R - L, 130);
    LabelCentred(s_title, TR("Mission Pack: Eagle Watch (Optional)"), IL, y + 10, IR - IL);
    {   // (cut short where the tick box begins, as Windows' own label is)
        SDL_Rect clip = { (int)(IL * K), (int)((y + 40) * K), (int)((IR - 180 - IL) * K), (int)(30 * K) };
        SDL_SetRenderClipRect(s_ren, &clip);
        Label(s_font, TR(s_ewNote.c_str()), IL, y + 45, idle ? kText : kGrey);
        SDL_SetRenderClipRect(s_ren, nullptr);
    }
    bool ewEnabled = idle && (s_ewFound || s_ewMedia);
    if (Check(ID_EW, TR("Install Eagle Watch"), { IR - 170.f, y + 42.f, 170, 22 }, s_ew, ewEnabled, true)) UpdateEagleWatch(false);
    // (the folder, or a disc image: as the Rainbow Six row's folder and installer)
    TextField(ID_EWSRC, { (float)IL, y + 68.f, (float)(IR - 200 - IL), 24 }, idle && !s_ewFound);
    if (Button(ID_EWB, TR("Browse..."), { IR - 190.f, y + 67.f, 90, 26 }, idle && !s_ewFound)) ChooseFolder(2, s_fields[2].text);
    if (Button(ID_EWI, TR("Disc Image..."), { IR - 90.f, y + 67.f, 90, 26 }, idle && !s_ewFound)) ChooseDiscImage();
    Check(ID_EWSAVES, TR("Migrate saved campaigns"), { (float)IL, y + 98.f, (IR - IL) / 2.f - 8, 22 }, s_ewSaves, idle && s_canEwSaves);
    Check(ID_EWPLANS, TR("Migrate custom plans"), { IL + (IR - IL) / 2.f, y + 98.f, (IR - IL) / 2.f, 22 }, s_ewPlans, idle && s_canEwPlans);
    // the language, for both games: its own thin box (down to where the picture ends)
    y = kLangY;
    Group(L, y, R - L, kStatusTop - 8 - y);
    {
        Rect lr = { IR - 120.f, y + 8.f, 120, 24 };
        const char* t = TR("Available Languages:");
        Label(s_font, t, lr.x - 8 - TextW(s_font, t) / K, lr.y + (lr.h - s_font.LineH() / K) / 2, langOn ? kText : kGrey);
        if (Button(ID_EWLANG, langs[s_lang], lr, langOn)) s_langOpen = !s_langOpen;
        float ax = lr.x + lr.w - 14, ay = lr.y + lr.h / 2 - 2;      // (the list's arrow)
        SDL_SetRenderDrawColor(s_ren, langOn ? 240 : 110, langOn ? 240 : 110, langOn ? 240 : 110, 255);
        for (int i = 0; i < 4; i++) SDL_RenderLine(s_ren, (ax - 4 + i) * K, (ay + i) * K, (ax + 4 - i) * K, (ay + i) * K);
    }
    // the message box, the progress bar, the buttons
    s_hoverStatus = false;
    StatusBox({ 16, (float)kStatusTop, (float)(W - 32), (float)kStatusH });
    {
        Rect pr = { 16, kButtonsTop + 6.f, (float)((R - 190) - 24 - 16), 16 };
        Frame(pr.x, pr.y, pr.w, pr.h, SDL_Color{ 100, 100, 106, 255 });
        Fill(pr.x + 1, pr.y + 1, pr.w - 2, pr.h - 2, SDL_Color{ 32, 32, 35, 255 });
        float frac = s_failed ? 1.0f : s_busy && s_pTotal > 0 ? (float)s_pDone / s_pTotal : 0.0f;
        if (frac > 1) frac = 1;
        if (frac > 0) Fill(pr.x + 1, pr.y + 1, (pr.w - 2) * frac, pr.h - 2, s_failed ? SDL_Color{ 204, 0, 0, 255 } : SDL_Color{ 0, 120, 215, 255 });
    }
    if (Button(ID_BUILD, TR("Build"), { R - 190.f, (float)kButtonsTop, 90, 28 }, idle, true)) StartInstall();
    if (Button(ID_CANCEL, s_installed ? TR("Close") : TR("Cancel"), { R - 90.f, (float)kButtonsTop, 90, 28 }, !s_busy, s_installed)) {
        SDL_Event q = {}; q.type = SDL_EVENT_QUIT; SDL_PushEvent(&q);
    }
    // the language list, over everything (the languages there are)
    if (s_langOpen && langOn) {
        Rect lr = { IR - 120.f, kLangY + 8.f, 120, 24 };
        int n = (int)s_langList.size();
        for (int i = 0; i < n; i++) {
            Rect r = { lr.x, lr.y + lr.h + i * 24.f, lr.w, 24 };
            bool hot = r.In(s_mx_, s_my_);
            Fill(r.x, r.y, r.w, r.h, hot ? SDL_Color{ 0, 120, 215, 255 } : SDL_Color{ 40, 40, 44, 255 });
            Label(s_font, langs[s_langList[i]], r.x + 6, r.y + (r.h - s_font.LineH() / K) / 2, hot ? SDL_Color{ 255, 255, 255, 255 } : kText);
            if (s_clicked == ID_LANG0 + i) { s_lang = s_langList[i]; s_langOpen = false; }
        }
        Frame(lr.x, lr.y + lr.h, lr.w, 24.f * n, SDL_Color{ 110, 110, 116, 255 });
    } else s_langOpen = false;
    SDL_RenderPresent(s_ren);
}

// which control is under the pointer (the language list first, when it is open)
static int HitTest(float x, float y) {
    const int W = 16 + s_artW + 16 + 498 + 16, L = 16 + s_artW + 16, R = W - 16, IL = L + 10, IR = R - 10;
    const int kButtonsTop = kArtBottom + 8 + 156 + 14;
    if (s_langOpen) {
        float top = kLangY + 8.f + 24;
        for (int i = 0; i < (int)s_langList.size(); i++) if (Rect{ IR - 120.f, top + i * 24.f, 120, 24 }.In(x, y)) return ID_LANG0 + i;
    }
    const float r6 = kR6Y, ew = kEwY;               // (as DrawWindow lays them out)
    struct { int id; Rect r; } all[] = {
        { ID_DST, { (float)IL, 82, (float)(IR - 100 - IL), 24 } }, { ID_DSTB, { IR - 90.f, 81, 90, 26 } },
        { ID_SRC, { (float)IL, r6 + 68, (float)(IR - 200 - IL), 24 } }, { ID_SRCB, { IR - 190.f, r6 + 67, 90, 26 } }, { ID_SRCI, { IR - 90.f, r6 + 67, 90, 26 } },
        { ID_MIGRATE, { (float)IL, r6 + 98, (IR - IL) / 2.f - 8, 22 } }, { ID_PLANS, { IL + (IR - IL) / 2.f, r6 + 98, (IR - IL) / 2.f, 22 } },
        { ID_EW, { IR - 170.f, ew + 42, 170, 22 } }, { ID_EWSRC, { (float)IL, ew + 68, (float)(IR - 200 - IL), 24 } }, { ID_EWB, { IR - 190.f, ew + 67, 90, 26 } },
        { ID_EWI, { IR - 90.f, ew + 67, 90, 26 } }, { ID_EWLANG, { IR - 120.f, kLangY + 8.f, 120, 24 } },
        { ID_EWSAVES, { (float)IL, ew + 98, (IR - IL) / 2.f - 8, 22 } }, { ID_EWPLANS, { IL + (IR - IL) / 2.f, ew + 98, (IR - IL) / 2.f, 22 } },
        { ID_BUILD, { R - 190.f, (float)kButtonsTop, 90, 28 } }, { ID_CANCEL, { R - 90.f, (float)kButtonsTop, 90, 28 } },
    };
    for (auto& a : all) if (a.r.In(x, y)) return a.id;
    return 0;
}

static void TypeKey(SDL_Keycode k, SDL_Keymod mod) {
    Field* f = FieldOf(s_focus);
    if (!f) return;
    std::string& t = f->text;
    auto prev = [&](size_t i) { if (!i) return i; i--; while (i && ((unsigned char)t[i] & 0xC0) == 0x80) i--; return i; };
    auto next = [&](size_t i) { if (i >= t.size()) return t.size(); i++; while (i < t.size() && ((unsigned char)t[i] & 0xC0) == 0x80) i++; return i; };
    bool changed = false;
    if (k == SDLK_BACKSPACE && f->caret) { size_t p = prev(f->caret); t.erase(p, f->caret - p); f->caret = p; changed = true; }
    else if (k == SDLK_DELETE && f->caret < t.size()) { t.erase(f->caret, next(f->caret) - f->caret); changed = true; }
    else if (k == SDLK_LEFT) f->caret = prev(f->caret);
    else if (k == SDLK_RIGHT) f->caret = next(f->caret);
    else if (k == SDLK_HOME) f->caret = 0;
    else if (k == SDLK_END) f->caret = t.size();
    else if (k == SDLK_V && (mod & SDL_KMOD_CTRL)) {
        if (char* c = SDL_GetClipboardText()) { std::string s = c; SDL_free(c); for (char& ch : s) if (ch == '\n' || ch == '\r') ch = ' '; t.insert(f->caret, s); f->caret += s.size(); changed = true; }
    } else if (k == SDLK_A && (mod & SDL_KMOD_CTRL)) f->caret = t.size();
    else if (k == SDLK_TAB) { s_focus = s_focus == ID_DST ? ID_SRC : s_focus == ID_SRC ? ID_EWSRC : ID_DST; }
    if (changed) UpdateEagleWatch(s_focus == ID_SRC);
}

static std::vector<std::string> Args(int argc, char** argv) { std::vector<std::string> a; for (int i = 1; i < argc; i++) a.push_back(argv[i]); return a; }

int main(int argc, char** argv) {
    FindRuntime();
    auto args = Args(argc, argv);
    SetupOptions o;
    std::string uiLanguage = lang::SystemLanguage();     // (the setup's own text: the computer's language)
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--source" && i + 1 < args.size()) o.src = args[++i];
        else if (args[i] == "--dest" && i + 1 < args.size()) o.dst = args[++i];
        else if (args[i] == "--migrate") o.migrate = true;
        else if (args[i] == "--plans") o.plans = true;
        else if (args[i] == "--ewmigrate") o.ewSaves = true;
        else if (args[i] == "--ewplans") o.ewPlans = true;
        else if (args[i] == "--eaglewatch") { o.ew = true; if (i + 1 < args.size() && args[i + 1].compare(0, 2, "--") != 0) o.ewDir = args[++i]; }
        else if (args[i] == "--language" && i + 1 < args.size()) o.language = sfs::Lower(args[++i]);
        else if (args[i] == "--ui-language" && i + 1 < args.size()) uiLanguage = args[++i];
    }
    lang::Set(uiLanguage);
    if (!o.src.empty() && !o.dst.empty()) {             // no window
        s_quiet = true; o.quiet = true;
        return SetupInstall(o, kHost) ? 0 : 1;
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "Sherman Setup: %s\n", SDL_GetError()); return 1; }
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    K = scale >= 1.0f && scale <= 4.0f ? scale : 1.0f;
    {
        const uint8_t* d = g_art; uint32_t w, h; memcpy(&w, d, 4); memcpy(&h, d + 4, 4);
        s_artW = (int)w; s_artH = (int)h;
    }
    const int W = 16 + s_artW + 16 + 498 + 16, H = kArtBottom + 8 + 156 + 14 + 28 + 14;
    std::string title = std::string(TR("Sherman Setup")) + " " + SHERMAN_VERSION;
    s_win = SDL_CreateWindow(title.c_str(), (int)(W * K), (int)(H * K), 0);
    if (!s_win) { fprintf(stderr, "Sherman Setup: %s\n", SDL_GetError()); return 1; }
    s_ren = SDL_CreateRenderer(s_win, nullptr);
    if (!s_ren) { fprintf(stderr, "Sherman Setup: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderVSync(s_ren, 1);
    s_font.Make(g_fontRegular, 14); s_bold.Make(g_fontBold, 14); s_title.Make(g_fontBold, 19); s_big.Make(g_fontBold, 21);
    {   // the picture: premultiplied BGRA
        const uint8_t* d = g_art + 8;
        s_artTex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, s_artW, s_artH);
        if (s_artTex) {
            SDL_UpdateTexture(s_artTex, nullptr, d, s_artW * 4);
            SDL_SetTextureBlendMode(s_artTex, SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
                                                                          SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD));
            SDL_SetTextureScaleMode(s_artTex, SDL_SCALEMODE_LINEAR);
        }
    }
    // the suggested destination: ~/.local/share/Sherman (made when Build is pressed)
    const char* home = getenv("HOME");
    const char* dataHome = getenv("XDG_DATA_HOME");
    s_defaultDst = dataHome && *dataHome ? std::string(dataHome) + "/Sherman" : std::string(home ? home : "") + "/.local/share/Sherman";
    s_fields[0].text = s_defaultDst;
    // a Rainbow Six folder beside the setup (the AppImage) is offered as the source
    {
        const char* ai = getenv("APPIMAGE");
        std::string here = ai && *ai ? std::string(ai).substr(0, std::string(ai).find_last_of('/') + 1) : ExeDir();
        if (sfs::IsFile(here + "RainbowSix.exe")) s_fields[1].text = here;
    }
    if (!o.src.empty()) s_fields[1].text = o.src;
    if (!o.dst.empty()) s_fields[0].text = o.dst;
    if (!o.ewDir.empty()) s_fields[2].text = o.ewDir;
    s_migrate = o.migrate; s_plans = o.plans; s_ewSaves = o.ewSaves; s_ewPlans = o.ewPlans;
    s_lines = { { TR("Builds Sherman from your own copy of Tom Clancy's Rainbow Six (v1.04), and if you have it, its mission pack Eagle Watch. Your game folders are not changed."), false },
                { "", false },
                { TR("Sherman needs an unprotected v1.04 RainbowSix.exe, such as the one in the GOG version of the game. "
                     "It can also install straight from the GOG installer (setup_tom_clancys_rainbow_six_....exe): choose it with Installer...."), false },
                { "", false },
                { TR("It will not work with the SafeDisc-protected RainbowSix.exe installed by the official v1.04 patch, "
                     "or with the v1.00 RainbowSix.exe from the retail CD."), false },
                { "", false },
                { TR("Choose your Rainbow Six folder (or the GOG installer) and where to install Sherman, then click Build."), false } };
    s_follow = false;
    UpdateEagleWatch(true);
    if (s_runtime.empty()) s_lines.push_back({ TR("This setup program is damaged (Sherman is missing from it)."), true });
    int typing = -1;
    for (bool run = true; run;) {
        if ((FieldOf(s_focus) != nullptr) != (typing == 1)) {     // (typing only into a field: no on-screen keyboard otherwise)
            typing = FieldOf(s_focus) ? 1 : 0;
            if (typing) SDL_StartTextInput(s_win); else SDL_StopTextInput(s_win);
        }
        s_clicked = 0;
        SDL_Event e;
        bool any = SDL_WaitEventTimeout(&e, 100);
        while (any) {
            switch (e.type) {
            case SDL_EVENT_QUIT: if (!s_busy) run = false; break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: if (!s_busy) run = false; break;
            case SDL_EVENT_MOUSE_MOTION:
                s_mx_ = e.motion.x / K; s_my_ = e.motion.y / K;
                if (s_statusDrag) StatusDragTo(s_my_);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    s_mx_ = e.button.x / K; s_my_ = e.button.y / K; s_down = true;
                    s_pressed = HitTest(s_mx_, s_my_);
                    if (!FieldOf(s_pressed)) s_focus = 0;
                    if (!s_pressed && !s_langOpen) StatusPress(s_mx_, s_my_);
                    if (s_langOpen && s_pressed < ID_LANG0 && s_pressed != ID_EWLANG) s_langOpen = false;
                    if (FieldOf(s_pressed)) s_clicked = s_pressed;                  // (a field: on the press)
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    s_mx_ = e.button.x / K; s_my_ = e.button.y / K; s_down = false;
                    if (s_statusDrag) { StatusDragTo(s_my_); s_statusDrag = 0; }
                    int id = HitTest(s_mx_, s_my_);
                    if (id && id == s_pressed && !FieldOf(id)) s_clicked = id;
                    s_pressed = 0;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (s_hoverStatus) ScrollStatus(s_scroll - e.wheel.y * s_font.LineH() * 3);
                break;
            case SDL_EVENT_TEXT_INPUT:
                if (Field* f = FieldOf(s_focus)) { std::string s = e.text.text; f->text.insert(f->caret, s); f->caret += s.size(); UpdateEagleWatch(s_focus == ID_SRC); }
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_RETURN && !FieldOf(s_focus) && !s_busy && !s_installed) StartInstall();
                else if (!FieldOf(s_focus) && StatusKey(e.key.key)) {}
                else TypeKey(e.key.key, e.key.mod);
                break;
            default:
                if (e.type == SDL_EVENT_USER + 1) {       // a folder or file chosen
                    char* p = (char*)e.user.data1;
                    int field = e.user.code;
                    if (p) {
                        if (field == ID_SRC) { s_fields[1].text = p; UpdateEagleWatch(true); }
                        else if (field == ID_EWSRC) { s_fields[2].text = p; s_fields[2].caret = s_fields[2].text.size(); UpdateEagleWatch(false); }
                        else if (field >= 0 && field < 3) { s_fields[field].text = p; s_fields[field].caret = s_fields[field].text.size(); UpdateEagleWatch(field == 1); }
                        SDL_free(p);
                    }
                }
                break;
            }
            // (the button held: pressing it again draws it pressed)
            if (s_clicked) DrawWindow();
            s_clicked = 0;
            any = SDL_PollEvent(&e);
        }
        // the installing thread's lines and its end
        {
            std::lock_guard<std::mutex> l(s_mx);
            for (auto& p : s_pending) s_lines.push_back(p);
            s_pending.clear();
        }
        int fin = s_finished.exchange(-1);
        if (fin >= 0 && s_busy) {
            s_busy = false;
            if (fin == 1) { s_installed = true; s_doneLine = true; s_follow = true; }
            else { s_failed = true; s_ewWasFound = false; s_ewWasMedia = false; UpdateEagleWatch(false); }
        }
        DrawWindow();
    }
    SDL_Quit();
    return 0;
}
