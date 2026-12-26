// TextureTool for Linux and SteamOS: its window (SDL3, drawn by itself, as the Linux setup's) and
// its command line. The conversions are texturetool_core.cpp, the same as on Windows: the same
// files come out, and a Converted_to_PNG folder made on one system converts back on the other.
//
//   TextureTool-vX.X-Linux-x86                       the window
//   TextureTool-vX.X-Linux-x86 [-topng|-torsb] <files or folders>   no window
#include "texturetool.h"
#include "lang.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

// built in: the typeface (Liberation Sans, SIL Open Font Licence)
#define INCBIN(name, file) \
    asm(".section .rodata\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file "\"\n.global " #name "_end\n" #name "_end:\n.byte 0\n.previous\n"); \
    extern "C" const unsigned char name[], name##_end[];
INCBIN(g_fontRegular, "third_party/fonts/liberation/LiberationSans-Regular.ttf")

// ------------------------------------------------------------------ the work (on a thread of its own)
static std::mutex s_mx;
static std::vector<std::string> s_lines, s_pending;            // the log's lines; those the work added since
static std::atomic<bool> s_busy{ false };
struct Job { int kind = 0; std::vector<std::string> paths; };  // kind: one of the buttons, or ID_DROP
enum { ID_RSBFILES = 1, ID_RSBDIR, ID_IMGFILES, ID_IMGDIR, ID_DROP };
static Job s_job;
static void LogLine(const std::string& s) { std::lock_guard<std::mutex> l(s_mx); s_pending.push_back(s); }
static int SDLCALL Work(void*) {
    s_ok = s_failed = s_copied = 0;
    const Job& j = s_job;
    if (j.kind == ID_RSBFILES) { FilesToPng(j.paths); Finish("RSB to PNG"); }
    else if (j.kind == ID_RSBDIR) { FolderToPng(j.paths[0]); Finish("RSB to PNG"); }
    else if (j.kind == ID_IMGFILES) { FilesToRsb(j.paths); Finish("PNG to RSB"); }
    else if (j.kind == ID_IMGDIR) { FolderToRsb(j.paths[0]); Finish("PNG to RSB"); }
    else if (j.kind == ID_DROP) {
        for (auto& s : j.paths) {
            std::string e = Ext(s);
            if (IsDir(s)) Log(TRF("Drop a folder on the buttons' folder choices instead: %s", s.c_str()));
            else if (e == ".rsb") FilesToPng({ s });
            else if (e == ".bmp" || e == ".png") FilesToRsb({ s });
        }
        Finish("Dropped files");
    }
    s_busy = false;
    SDL_Event e = {}; e.type = SDL_EVENT_USER + 2; SDL_PushEvent(&e);    // (redrawn at once)
    return 0;
}
static void Start(int kind, const std::vector<std::string>& paths) {
    if (s_busy || paths.empty()) return;
    s_job.kind = kind; s_job.paths = paths;
    s_busy = true;
    SDL_Thread* t = SDL_CreateThread(Work, "convert", nullptr);
    if (t) SDL_DetachThread(t); else { s_busy = false; LogLine(TRF("Could not start: %s", SDL_GetError())); }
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
static Font s_font;
static uint32_t NextChar(const std::string& s, size_t& i) {      // UTF-8
    unsigned char c = (unsigned char)s[i++];
    if (c < 0x80) return c;
    int n = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
    uint32_t u = n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
    for (int k = 0; k < n && i < s.size(); k++) u = (u << 6) | ((unsigned char)s[i++] & 0x3F);
    return n ? u : '?';
}
static int Glyph(uint32_t u) { if (u == 0x2019) u = '\''; if (u == 0x2014 || u == 0x2013) u = '-'; return u >= 32 && u < 256 ? (int)u - 32 : '?' - 32; }
static float TextW(const Font& f, const std::string& s) {
    float x = 0;
    for (size_t i = 0; i < s.size();) x += f.chars[Glyph(NextChar(s, i))].xadvance;
    return x;
}
static void DrawText(const Font& f, const std::string& s, float x, float y, SDL_Color c) {   // pixels: the top of the line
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
// lines no wider than w (pixels), broken between words (a word wider than the line: between its
// characters, as the log's long paths are)
static std::vector<std::string> Wrap(const Font& f, const std::string& s, float w) {
    std::vector<std::string> out;
    std::string line;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find(' ', i); if (j == std::string::npos) j = s.size();
        std::string word = s.substr(i, j - i);
        std::string test = line.empty() ? word : line + " " + word;
        if (TextW(f, test) <= w) line = test;
        else {
            if (!line.empty()) { out.push_back(line); line.clear(); }
            while (TextW(f, word) > w && word.size() > 1) {         // (cut where it no longer fits)
                size_t k = 1; while (k < word.size() && TextW(f, word.substr(0, k + 1)) <= w) k++;
                out.push_back(word.substr(0, k)); word = word.substr(k);
            }
            line = word;
        }
        i = j + 1;
    }
    out.push_back(line);
    return out;
}

// ------------------------------------------------------------------ drawing: the controls
static const SDL_Color kText = { 0, 0, 0, 255 }, kGrey = { 140, 140, 140, 255 };
static void Fill(float x, float y, float w, float h, SDL_Color c) { SDL_SetRenderDrawColor(s_ren, c.r, c.g, c.b, c.a); SDL_FRect r = { x * K, y * K, w * K, h * K }; SDL_RenderFillRect(s_ren, &r); }
static void Frame(float x, float y, float w, float h, SDL_Color c) { SDL_SetRenderDrawColor(s_ren, c.r, c.g, c.b, c.a); SDL_FRect r = { x * K, y * K, w * K, h * K }; SDL_RenderRect(s_ren, &r); }
struct Rect { float x, y, w, h; bool In(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
static float s_mx_ = -1, s_my_ = -1;                // the pointer (layout units)
static bool s_down = false;
static int s_pressed = 0;

// the layout (units: 560 x 400, as the Windows window)
static const int W = 560, H = 400;
static const Rect kButtons[4] = { { 16, 70, 256, 28 }, { 288, 70, 256, 28 }, { 16, 106, 256, 28 }, { 288, 106, 256, 28 } };
static const char* kButtonText[4] = { "RSB files to PNG...", "RSB folder to PNG...", "PNG/BMP files to RSB...", "PNG/BMP folder to RSB..." };
static const Rect kLog = { 16, 146, 528, 238 };
static int HitTest(float x, float y) { for (int i = 0; i < 4; i++) if (kButtons[i].In(x, y)) return ID_RSBFILES + i; return 0; }

static void Button(int id, Rect r, bool enabled) {
    bool hot = enabled && r.In(s_mx_, s_my_);
    SDL_Color face = !enabled ? SDL_Color{ 238, 238, 238, 255 } : hot && s_down && s_pressed == id ? SDL_Color{ 204, 228, 247, 255 } : hot ? SDL_Color{ 229, 241, 251, 255 } : SDL_Color{ 253, 253, 253, 255 };
    Fill(r.x, r.y, r.w, r.h, face);
    Frame(r.x, r.y, r.w, r.h, !enabled ? SDL_Color{ 204, 204, 204, 255 } : hot ? SDL_Color{ 0, 120, 215, 255 } : SDL_Color{ 173, 173, 173, 255 });
    const std::string t = TR(kButtonText[id - ID_RSBFILES]);
    DrawText(s_font, t, r.x * K + (r.w * K - TextW(s_font, t)) / 2, (r.y + (r.h - s_font.LineH() / K) / 2) * K, enabled ? kText : kGrey);
}

// the log: wrapped lines, kept at the newest while it is at its end; scrolled back with the
// wheel, by dragging its text or its scroll bar, or the keys (Page Up/Down, the arrows, Home/End)
static float s_scroll = 0; static bool s_follow = true;
static float s_maxScroll = 0, s_viewH = 0, s_barY = 0, s_barH = 0;
static int s_logDrag = 0;                           // 1: its text dragged, 2: its scroll bar's handle
static float s_dragY = 0, s_dragScroll = 0;
static void ScrollLog(float to) {
    s_scroll = to < 0 ? 0 : to > s_maxScroll ? s_maxScroll : to;
    s_follow = s_scroll >= s_maxScroll - 0.5f;
}
static bool LogPress(float x, float y) {
    if (!kLog.In(x, y)) return false;
    s_dragY = y; s_dragScroll = s_scroll;
    if (s_maxScroll > 0 && x >= kLog.x + kLog.w - 12) {
        if (y >= s_barY && y < s_barY + s_barH) s_logDrag = 2;
        else ScrollLog(s_scroll + (y < s_barY ? -1 : 1) * s_viewH * 0.9f);
    } else s_logDrag = 1;
    return true;
}
static void LogDragTo(float y) {
    if (s_logDrag == 1) ScrollLog(s_dragScroll - (y - s_dragY) * K);
    else if (s_logDrag == 2 && kLog.h > s_barH) ScrollLog(s_dragScroll + (y - s_dragY) * s_maxScroll / (kLog.h - s_barH));
}
static bool LogKey(SDL_Keycode k) {
    float line = s_font.LineH();
    switch (k) {
    case SDLK_PAGEUP: ScrollLog(s_scroll - s_viewH * 0.9f); return true;
    case SDLK_PAGEDOWN: ScrollLog(s_scroll + s_viewH * 0.9f); return true;
    case SDLK_UP: ScrollLog(s_scroll - line); return true;
    case SDLK_DOWN: ScrollLog(s_scroll + line); return true;
    case SDLK_HOME: ScrollLog(0); return true;
    case SDLK_END: ScrollLog(s_maxScroll); return true;
    }
    return false;
}
// (the wrapped lines, made again only when the log grows)
static std::vector<std::string> s_rows; static size_t s_rowsFrom = 0;
static void LogBox() {
    const Rect r = kLog;
    Fill(r.x, r.y, r.w, r.h, SDL_Color{ 255, 255, 255, 255 });
    Frame(r.x, r.y, r.w, r.h, SDL_Color{ 171, 173, 179, 255 });
    float w = (r.w - 24) * K;
    for (; s_rowsFrom < s_lines.size(); s_rowsFrom++) for (auto& p : Wrap(s_font, s_lines[s_rowsFrom], w)) s_rows.push_back(p);
    float lh = s_font.LineH(), total = lh * s_rows.size();
    float view = (r.h - 8) * K, maxScroll = total > view ? total - view : 0;
    if (s_follow) s_scroll = maxScroll;
    if (s_scroll > maxScroll) s_scroll = maxScroll; if (s_scroll < 0) s_scroll = 0;
    s_maxScroll = maxScroll; s_viewH = view; s_barH = 0;
    SDL_Rect clip = { (int)((r.x + 1) * K), (int)((r.y + 1) * K), (int)((r.w - 2) * K), (int)((r.h - 2) * K) };
    SDL_SetRenderClipRect(s_ren, &clip);
    size_t first = (size_t)(s_scroll / lh);
    float y = (r.y + 4) * K - s_scroll + first * lh;
    for (size_t i = first; i < s_rows.size() && y < (r.y + r.h) * K; i++, y += lh) DrawText(s_font, s_rows[i], (r.x + 6) * K, y, kText);
    SDL_SetRenderClipRect(s_ren, nullptr);
    if (maxScroll > 0) {
        float bh = r.h * view / total; if (bh < 20) bh = 20;
        float by = r.y + (r.h - bh) * (s_scroll / maxScroll);
        s_barY = by; s_barH = bh;
        Fill(r.x + r.w - 10, r.y + 1, 9, r.h - 2, SDL_Color{ 230, 230, 230, 255 });
        Fill(r.x + r.w - 9, by + 1, 7, bh - 2, SDL_Color{ 192, 192, 192, 255 });
    }
}

static void DrawWindow() {
    SDL_SetRenderDrawColor(s_ren, 240, 240, 240, 255);
    SDL_RenderClear(s_ren);
    float y = 12;
    for (auto& l : Wrap(s_font, TR("Turns the game's .RSB textures into PNGs you can edit or upscale, and turns your PNGs back "
                                   "into .RSB files ready for the mods folder. Use the buttons, or drop files here."), 528 * K)) {
        DrawText(s_font, l, 16 * K, y * K, kText); y += s_font.LineH() / K;
    }
    for (int i = 0; i < 4; i++) Button(ID_RSBFILES + i, kButtons[i], !s_busy);
    LogBox();
    SDL_RenderPresent(s_ren);
}

// ------------------------------------------------------------------ choosing files and folders
static void SDLCALL OnChosen(void* user, const char* const* list, int) {
    if (!list) {                                     // (no chooser could be shown; cancelled: an empty list)
        LogLine(TRF("Could not show the desktop's file chooser (%s). Drop the files on this window, "
                    "or give them on the command line: TextureTool [-topng|-torsb] <files or folders>.", SDL_GetError()));
        SDL_Event e = {}; e.type = SDL_EVENT_USER + 2; SDL_PushEvent(&e);
        return;
    }
    if (!list[0]) return;
    std::vector<std::string>* v = new std::vector<std::string>;
    for (int i = 0; list[i]; i++) v->push_back(list[i]);
    SDL_Event e = {}; e.type = SDL_EVENT_USER + 1; e.user.code = (int)(intptr_t)user; e.user.data1 = v;
    SDL_PushEvent(&e);
}
static void Choose(int id) {
    static const std::string rsbName = TR("RSB pictures (*.rsb)"), imgName = TR("Pictures (*.png, *.bmp)");
    static const SDL_DialogFileFilter rsb[] = { { rsbName.c_str(), "rsb;RSB" } };
    static const SDL_DialogFileFilter img[] = { { imgName.c_str(), "png;bmp;PNG;BMP" } };
    switch (id) {
    case ID_RSBFILES: SDL_ShowOpenFileDialog(OnChosen, (void*)(intptr_t)id, s_win, rsb, 1, nullptr, true); break;
    case ID_IMGFILES: SDL_ShowOpenFileDialog(OnChosen, (void*)(intptr_t)id, s_win, img, 1, nullptr, true); break;
    case ID_RSBDIR: case ID_IMGDIR: SDL_ShowOpenFolderDialog(OnChosen, (void*)(intptr_t)id, s_win, nullptr, false); break;
    }
}

int main(int argc, char** argv) {
    lang::Set(lang::SystemLanguage());               // (TextureTool's text: the computer's language)
    if (argc > 1) {                                  // no window
        s_log = [](const std::string& s) { printf("%s\n", s.c_str()); fflush(stdout); };
        return RunCommandLine(argc, argv);
    }
    s_log = LogLine;
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "TextureTool: %s\n", SDL_GetError()); return 1; }
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    K = scale >= 1.0f && scale <= 4.0f ? scale : 1.0f;
    s_win = SDL_CreateWindow((std::string(TR("Sherman TextureTool")) + " " TOOL_VERSION).c_str(), (int)(W * K), (int)(H * K), 0);
    if (!s_win) { fprintf(stderr, "TextureTool: %s\n", SDL_GetError()); return 1; }
    s_ren = SDL_CreateRenderer(s_win, nullptr);
    if (!s_ren) { fprintf(stderr, "TextureTool: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderVSync(s_ren, 1);
    s_font.Make(g_fontRegular, 14);
    std::vector<std::string> dropped;
    for (bool run = true; run;) {
        SDL_Event e;
        bool any = SDL_WaitEventTimeout(&e, 100);
        while (any) {
            switch (e.type) {
            case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (!s_busy) run = false;
                else LogLine(TR("Still converting: close TextureTool when it has finished."));
                break;
            case SDL_EVENT_MOUSE_MOTION:
                s_mx_ = e.motion.x / K; s_my_ = e.motion.y / K;
                if (s_logDrag) LogDragTo(s_my_);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    s_mx_ = e.button.x / K; s_my_ = e.button.y / K; s_down = true;
                    s_pressed = HitTest(s_mx_, s_my_);
                    if (!s_pressed) LogPress(s_mx_, s_my_);
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    s_mx_ = e.button.x / K; s_my_ = e.button.y / K; s_down = false;
                    if (s_logDrag) { LogDragTo(s_my_); s_logDrag = 0; }
                    int id = HitTest(s_mx_, s_my_);
                    if (id && id == s_pressed && !s_busy) Choose(id);
                    s_pressed = 0;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (kLog.In(s_mx_, s_my_)) ScrollLog(s_scroll - e.wheel.y * s_font.LineH() * 3);
                break;
            case SDL_EVENT_KEY_DOWN: LogKey(e.key.key); break;
            case SDL_EVENT_DROP_BEGIN: dropped.clear(); break;
            case SDL_EVENT_DROP_FILE: if (e.drop.data) dropped.push_back(e.drop.data); break;
            case SDL_EVENT_DROP_COMPLETE:
                if (s_busy && !dropped.empty()) LogLine(TR("Still converting: drop them again when it has finished."));
                else Start(ID_DROP, dropped);
                dropped.clear();
                break;
            default:
                if (e.type == SDL_EVENT_USER + 1) {           // files or a folder chosen
                    auto* v = (std::vector<std::string>*)e.user.data1;
                    if (v) {
                        if (e.user.code == ID_RSBDIR || e.user.code == ID_IMGDIR) v->resize(1);
                        Start(e.user.code, *v);
                        delete v;
                    }
                }
                break;
            }
            any = SDL_PollEvent(&e);
        }
        {
            std::lock_guard<std::mutex> l(s_mx);
            for (auto& p : s_pending) s_lines.push_back(p);
            s_pending.clear();
        }
        DrawWindow();
    }
    SDL_Quit();
    return 0;
}
