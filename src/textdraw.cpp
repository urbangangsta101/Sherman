// Sherman - the game's text drawing without Windows (Stage 2: docs/STAGE2.md).
//
// The game makes its interface font from Windows' Arial at 11 pixels: for each character it
// measures it (DrawText DT_CALCRECT), draws it in one colour on another into a small bitmap
// (a "compatible" bitmap of a memory device context holding a 24-bit DIB section) and reads the
// pixels back (GetDIBits). This file is the part of Windows' drawing (GDI) the game and Sherman
// use, done by Sherman: device contexts, bitmaps and DIB sections, fonts, colours, DrawText and
// GetDIBits, with Sherman's own font (src/textfont_data.h, Sherman Text: Windows 11's widths of
// Arial, smoothed as Windows smooths it by default; tools/textfont.py). Its widths are exactly
// Windows' (checked by test/gdiref.c and tools/textfont.py, and at start-up by TextCompare
// below); its pictures are as close as a different font allows.
//
// Chosen in the Windows build with Sherman.ini [Platform] Text=Sherman (for testing; Windows'
// drawing stays the default there); the Linux build has only this one.
#include "common.h"
#include "platform.h"
#include "platform_text.h"
#include "textfont_data.h"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace textdraw {
bool g_on = false;

namespace {
enum Kind : uint32_t { kDc = 0x5348444Cu, kBitmap = 0x53484246u, kFont = 0x5348464Eu, kDead = 0 };
struct Obj { uint32_t kind; };
struct Bitmap : Obj {
    int w = 1, h = 1, bpp = 1;               // (h: rows, top-down in memory when topDown)
    bool topDown = false;
    uint32_t masks[3] = { 0, 0, 0 };         // (16 and 32 bits: the colour masks; 0: the usual ones)
    std::vector<uint32_t> palette;           // (8 bits and fewer: the colours, 0x00RRGGBB)
    uint8_t* bits = nullptr;
    std::vector<uint8_t> own;
    bool stock = false;
    int Stride() const { return ((w * bpp + 31) / 32) * 4; }
};
struct Font : Obj {
    int height = 12, ascent = 10;            // (cell height in pixels)
    int scale16 = 16;                        // (the 11-pixel font drawn at scale16/16)
    bool bold = false, underline = false, stock = false;
};
struct Dc : Obj {
    Bitmap* bitmap = nullptr;
    Font* font = nullptr;
    uint32_t text = 0x000000, back = 0xFFFFFF;     // COLORREF (0x00BBGGRR)
    bool memory = true;
};
std::recursive_mutex s_mx;
std::set<Obj*> s_live;
Bitmap s_stockBitmap;                         // a memory DC's first bitmap: 1x1, one bit
Font s_systemFont;                            // a DC's first font
Dc s_screen;                                  // GetDC: the screen

void Init() {
    static bool done = false;
    if (done) return;
    done = true;
    s_stockBitmap.kind = kBitmap; s_stockBitmap.stock = true; s_stockBitmap.own.assign(4, 0); s_stockBitmap.bits = s_stockBitmap.own.data();
    s_stockBitmap.palette = { 0x000000, 0xFFFFFF };
    s_systemFont.kind = kFont; s_systemFont.stock = true;
    s_screen.kind = kDc; s_screen.memory = false; s_screen.font = &s_systemFont;
    s_live.insert(&s_stockBitmap); s_live.insert(&s_systemFont); s_live.insert(&s_screen);
}
template <class T> T* As(void* h, Kind k) {
    Obj* o = (Obj*)h;
    if (!o || !s_live.count(o) || o->kind != k) return nullptr;
    return (T*)o;
}
Dc* DcOf(void* h) {
    Dc* d = As<Dc>(h, kDc);
    return d ? d : &s_screen;                 // (a DC that is not Sherman's, such as the screen's, is the screen)
}

// ---- pixels
uint32_t Rgb(uint32_t colorref) { return ((colorref & 0xFF) << 16) | (colorref & 0xFF00) | ((colorref >> 16) & 0xFF); }   // -> 0x00RRGGBB
int MaskShift(uint32_t m) { int s = 0; while (m && !(m & 1)) { m >>= 1; s++; } return s; }
int MaskBits(uint32_t m) { m >>= MaskShift(m); int n = 0; while (m & 1) { m >>= 1; n++; } return n; }
uint32_t PackChannel(uint32_t v8, uint32_t mask) {   // an 8-bit channel into a mask's bits (the top bits, as GDI does)
    int bits = MaskBits(mask), shift = MaskShift(mask);
    if (!bits) return 0;
    uint32_t v = bits >= 8 ? v8 << (bits - 8) : v8 >> (8 - bits);
    return (v << shift) & mask;
}
int NearestIndex(const std::vector<uint32_t>& pal, uint32_t rgb) {
    int best = 0; long bestD = 1L << 30;
    for (size_t i = 0; i < pal.size(); i++) {
        long dr = (long)((pal[i] >> 16) & 255) - (long)((rgb >> 16) & 255), dg = (long)((pal[i] >> 8) & 255) - (long)((rgb >> 8) & 255), db = (long)(pal[i] & 255) - (long)(rgb & 255);
        long d = dr * dr + dg * dg + db * db;
        if (d < bestD) { bestD = d; best = (int)i; }
    }
    return best;
}
uint8_t* Row(Bitmap* b, int y) { return b->bits + (size_t)(b->topDown ? y : b->h - 1 - y) * b->Stride(); }
void Put(Bitmap* b, int x, int y, uint32_t rgb) {
    if (!b || !b->bits || x < 0 || y < 0 || x >= b->w || y >= b->h) return;
    uint8_t* r = Row(b, y);
    uint32_t R = (rgb >> 16) & 255, G = (rgb >> 8) & 255, B = rgb & 255;
    switch (b->bpp) {
    case 32: {
        uint32_t v = b->masks[0] ? PackChannel(R, b->masks[0]) | PackChannel(G, b->masks[1]) | PackChannel(B, b->masks[2]) : rgb;
        memcpy(r + x * 4, &v, 4); break;
    }
    case 24: r[x * 3] = (uint8_t)B; r[x * 3 + 1] = (uint8_t)G; r[x * 3 + 2] = (uint8_t)R; break;
    case 16: {
        uint32_t m0 = b->masks[0] ? b->masks[0] : 0x7C00, m1 = b->masks[0] ? b->masks[1] : 0x03E0, m2 = b->masks[0] ? b->masks[2] : 0x001F;
        uint16_t v = (uint16_t)(PackChannel(R, m0) | PackChannel(G, m1) | PackChannel(B, m2));
        memcpy(r + x * 2, &v, 2); break;
    }
    case 8: r[x] = (uint8_t)NearestIndex(b->palette, rgb); break;
    case 4: { int i = NearestIndex(b->palette, rgb) & 15; r[x / 2] = (uint8_t)((x & 1) ? (r[x / 2] & 0xF0) | i : (r[x / 2] & 0x0F) | (i << 4)); break; }
    case 1: { int i = NearestIndex(b->palette, rgb) & 1; uint8_t m = (uint8_t)(0x80 >> (x & 7)); r[x / 8] = (uint8_t)(i ? r[x / 8] | m : r[x / 8] & ~m); break; }
    }
}
uint32_t Get(const Bitmap* b, int x, int y) {         // -> 0x00RRGGBB
    const uint8_t* r = Row((Bitmap*)b, y);
    auto unpack = [](uint32_t v, uint32_t mask) -> uint32_t {
        int bits = MaskBits(mask), shift = MaskShift(mask);
        if (!bits) return 0;
        uint32_t c = (v & mask) >> shift;
        return bits >= 8 ? c >> (bits - 8) : (c << (8 - bits)) | (c >> (2 * bits - 8 > 0 ? 2 * bits - 8 : 0));
    };
    auto pal = [&](int i) { return i < (int)b->palette.size() ? b->palette[i] : 0u; };
    switch (b->bpp) {
    case 32: { uint32_t v; memcpy(&v, r + x * 4, 4); return b->masks[0] ? (unpack(v, b->masks[0]) << 16) | (unpack(v, b->masks[1]) << 8) | unpack(v, b->masks[2]) : (v & 0xFFFFFF); }
    case 24: return ((uint32_t)r[x * 3 + 2] << 16) | ((uint32_t)r[x * 3 + 1] << 8) | r[x * 3];
    case 16: {
        uint16_t v; memcpy(&v, r + x * 2, 2);
        uint32_t m0 = b->masks[0] ? b->masks[0] : 0x7C00, m1 = b->masks[0] ? b->masks[1] : 0x03E0, m2 = b->masks[0] ? b->masks[2] : 0x001F;
        return (unpack(v, m0) << 16) | (unpack(v, m1) << 8) | unpack(v, m2);
    }
    case 8: return pal(r[x]);
    case 4: return pal((x & 1) ? r[x / 2] & 15 : r[x / 2] >> 4);
    case 1: return pal((r[x / 8] >> (7 - (x & 7))) & 1);
    }
    return 0;
}

// ---- a bitmap from a BITMAPINFO
bool Describe(Bitmap* b, const BITMAPINFO* bi) {
    const BITMAPINFOHEADER& h = bi->bmiHeader;
    if (h.biWidth <= 0 || h.biHeight == 0) return false;
    if (!(h.biBitCount == 1 || h.biBitCount == 4 || h.biBitCount == 8 || h.biBitCount == 16 || h.biBitCount == 24 || h.biBitCount == 32)) return false;
    if (h.biCompression != BI_RGB && h.biCompression != BI_BITFIELDS) return false;
    b->w = h.biWidth; b->h = h.biHeight < 0 ? -h.biHeight : h.biHeight; b->topDown = h.biHeight < 0; b->bpp = h.biBitCount;
    const uint8_t* after = (const uint8_t*)bi + h.biSize;
    if (h.biCompression == BI_BITFIELDS) { memcpy(b->masks, after, 12); }
    if (b->bpp <= 8) {
        int n = h.biClrUsed ? (int)h.biClrUsed : 1 << b->bpp;
        b->palette.resize(n);
        const RGBQUAD* q = (const RGBQUAD*)after;
        for (int i = 0; i < n; i++) b->palette[i] = ((uint32_t)q[i].rgbRed << 16) | ((uint32_t)q[i].rgbGreen << 8) | q[i].rgbBlue;
    }
    return true;
}

// ---- fonts
// Only the font the game asks for is Sherman's own (11 pixels); another size is drawn from it,
// scaled, and a bold one thickened.
void FontFromLog(Font* f, const LOGFONTA* lf) {
    int px = lf->lfHeight < 0 ? -lf->lfHeight : lf->lfHeight ? lf->lfHeight * 11 / 12 : 11;   // (positive: the cell height)
    if (px < 4) px = 4;
    f->scale16 = (px * 16 + 5) / 11;
    f->height = (kTextFontHeight * f->scale16 + 8) / 16;
    f->ascent = (kTextFontAscent * f->scale16 + 8) / 16;
    f->bold = lf->lfWeight >= 600;
    f->underline = lf->lfUnderline != 0;
    static std::set<std::string> told;
    char key[96]; snprintf(key, sizeof key, "%s %ld %ld", lf->lfFaceName, lf->lfHeight, lf->lfWeight);
    if (told.insert(key).second)
        Log("text: font \"%s\" %ld (weight %ld) drawn with Sherman Text%s", lf->lfFaceName, lf->lfHeight, lf->lfWeight,
            f->scale16 == 16 ? "" : " (scaled)");
}
int CharWidth(const Font* f, uint8_t c) {
    int w = (kTextFont[c].width * f->scale16 + 8) / 16;
    return w + (f->bold && w ? 1 : 0);
}
// how much of a pixel the character covers, 0..15 (x, y within the character's cell)
int CharCover(const Font* f, uint8_t c, int x, int y) {
    auto at = [&](int xx) {
        if (xx < 0) return 0;
        int sx = xx * 16 / f->scale16, sy = y * 16 / f->scale16;
        return sx < 16 && sy < kTextFontHeight ? (int)((kTextFont[c].rows[sy] >> (4 * sx)) & 15) : 0;
    };
    return f->bold ? std::max(at(x), at(x - 1)) : at(x);
}
// the text colour over the background colour, as much as the character covers the pixel
uint32_t Mix(uint32_t fg, uint32_t bg, int cover) {
    if (cover <= 0) return bg;
    if (cover >= 15) return fg;
    uint32_t out = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int a = (fg >> sh) & 255, b = (bg >> sh) & 255;
        out |= (uint32_t)((a * cover + b * (15 - cover) + 7) / 15) << sh;
    }
    return out;
}

// ---- DrawText
struct Line { std::string text; std::vector<int> underline; };   // (underline: positions of prefixed characters)
int TabStop(const Font* f) { return std::max(1, 8 * CharWidth(f, 'x')); }      // (DT_EXPANDTABS: every eight average characters)
int TextWidth(const Font* f, const std::string& s, bool tabs) {
    int w = 0;
    for (unsigned char c : s) w += (tabs && c == '\t') ? TabStop(f) - w % TabStop(f) : CharWidth(f, c);
    return w;
}
// the text as lines: & prefixes taken out (unless DT_NOPREFIX), split at line ends (unless
// DT_SINGLELINE), broken between words to fit (DT_WORDBREAK)
std::vector<Line> Lay(const Font* f, const char* text, int n, uint32_t fmt, int width) {
    std::string s(text, (size_t)n);
    Line cur;
    std::vector<Line> lines;
    bool prefix = !(fmt & DT_NOPREFIX), single = (fmt & DT_SINGLELINE) != 0, tabs = (fmt & DT_EXPANDTABS) != 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (prefix && c == '&' && i + 1 == s.size()) break;   // (a last &: nothing, as Windows 11 draws it; Wine keeps it)
        if (prefix && c == '&' && i + 1 < s.size()) {      // (&x: x underlined; &&: &)
            i++;
            c = s[i];
            if (c != '&' && !(fmt & DT_HIDEPREFIX)) cur.underline.push_back((int)cur.text.size());
            if (c == '&') { cur.text += '&'; continue; }
        }
        if (!single && (c == '\r' || c == '\n')) {
            if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') i++;
            lines.push_back(cur); cur = Line();
            continue;
        }
        cur.text += c;
    }
    lines.push_back(cur);
    if (!(fmt & DT_WORDBREAK) || single || width <= 0) return lines;
    std::vector<Line> out;
    for (auto& l : lines) {
        Line part; size_t lastSpace = std::string::npos;
        for (size_t i = 0; i < l.text.size(); i++) {
            part.text += l.text[i];
            if (l.text[i] == ' ') lastSpace = part.text.size();
            if (TextWidth(f, part.text, tabs) > width && part.text.size() > 1) {
                std::string rest;
                if (lastSpace != std::string::npos && lastSpace < part.text.size()) { rest = part.text.substr(lastSpace); part.text.resize(lastSpace); }
                else { rest = part.text.substr(part.text.size() - 1); part.text.pop_back(); }
                while (!part.text.empty() && part.text.back() == ' ') part.text.pop_back();
                out.push_back(part); part = Line(); part.text = rest; lastSpace = std::string::npos;
            }
        }
        out.push_back(part);
    }
    return out;
}
}  // namespace

// ------------------------------------------------------------------ the GDI functions
void* DrawContextFor(void*) { std::lock_guard<std::recursive_mutex> g(s_mx); Init(); return &s_screen; }
int DrawContextRelease(void*, void*) { return 1; }
void* DrawContextLike(void*) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    Dc* d = new Dc; d->kind = kDc; d->bitmap = &s_stockBitmap; d->font = &s_systemFont;
    s_live.insert(d);
    return d;
}
bool DrawContextDelete(void* h) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    Dc* d = As<Dc>(h, kDc);
    if (!d || d == &s_screen) return false;
    s_live.erase(d); d->kind = kDead; delete d;
    return true;
}
void* BitmapLike(void* dc, int w, int h) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    if (w <= 0 || h <= 0) return nullptr;
    Dc* d = DcOf(dc);
    Bitmap* b = new Bitmap; b->kind = kBitmap; b->w = w; b->h = h;
    // as Windows: like the bitmap the memory DC holds (a DIB section's format; the first, one
    // bit), or for the screen 32 bits
    const Bitmap* like = d->memory ? d->bitmap : nullptr;
    if (like) { b->bpp = like->bpp; memcpy(b->masks, like->masks, sizeof b->masks); b->palette = like->palette; b->topDown = like->topDown; }
    else b->bpp = 32;
    b->own.assign((size_t)b->Stride() * h, 0);
    b->bits = b->own.data();
    s_live.insert(b);
    return b;
}
void* BitmapWithBits(void*, const void* info, uint32_t usage, void** bitsOut, void* section, uint32_t) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    if (bitsOut) *bitsOut = nullptr;
    if (!info || section || usage != DIB_RGB_COLORS) { Log("text: a DIB section Sherman does not draw (section %p, usage %u)", section, usage); return nullptr; }
    Bitmap* b = new Bitmap; b->kind = kBitmap;
    if (!Describe(b, (const BITMAPINFO*)info)) { delete b; return nullptr; }
    b->own.assign((size_t)b->Stride() * b->h, 0);
    b->bits = b->own.data();
    if (bitsOut) *bitsOut = b->bits;
    s_live.insert(b);
    return b;
}
int BitmapBits(void*, void* bmp, uint32_t start, uint32_t lines, void* bits, void* infoV, uint32_t usage) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    Bitmap* b = As<Bitmap>(bmp, kBitmap);
    BITMAPINFO* info = (BITMAPINFO*)infoV;
    if (!b || !info || usage != DIB_RGB_COLORS) return 0;
    BITMAPINFOHEADER& h = info->bmiHeader;
    if (!bits) {                              // (the bitmap's description)
        h.biWidth = b->w; h.biHeight = b->topDown ? -b->h : b->h; h.biPlanes = 1;
        if (!h.biBitCount) h.biBitCount = (WORD)b->bpp;
        h.biCompression = BI_RGB; h.biSizeImage = (DWORD)(((b->w * h.biBitCount + 31) / 32) * 4 * b->h);
        return b->h;
    }
    Bitmap dst; dst.kind = kBitmap;
    if (!Describe(&dst, info)) return 0;
    dst.bits = (uint8_t*)bits;
    // scan lines start..start+lines-1, converted to the caller's format: in a bottom-up picture
    // (as Windows numbers them) counted from the bottom, in a top-down one from the top; the
    // caller's buffer holds just those lines
    Bitmap rows = dst; rows.h = (int)lines; rows.topDown = true;
    int w = std::min(b->w, dst.w), n = 0;
    for (uint32_t i = 0; i < lines; i++) {
        int line = (int)(start + i);
        if (line >= b->h) break;
        int ySrc = dst.topDown ? line : b->h - 1 - line;
        int yDst = dst.topDown ? (int)i : (int)(lines - 1 - i);
        for (int x = 0; x < w; x++) Put(&rows, x, yDst, Get(b, x, ySrc));
        n++;
    }
    return n;
}
void* FontFrom(const void* lf) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    if (!lf) return nullptr;
    Font* f = new Font; f->kind = kFont;
    FontFromLog(f, (const LOGFONTA*)lf);
    s_live.insert(f);
    return f;
}
void* DrawSelect(void* dc, void* obj) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    Dc* d = As<Dc>(dc, kDc);
    if (!d) return nullptr;
    if (Bitmap* b = As<Bitmap>(obj, kBitmap)) {
        if (!d->memory) return nullptr;
        Bitmap* old = d->bitmap; d->bitmap = b; return old;
    }
    if (Font* f = As<Font>(obj, kFont)) { Font* old = d->font; d->font = f; return old; }
    return nullptr;
}
bool DrawDelete(void* obj) {
    std::lock_guard<std::recursive_mutex> g(s_mx);
    if (Bitmap* b = As<Bitmap>(obj, kBitmap)) { if (b->stock) return true; s_live.erase(b); b->kind = kDead; delete b; return true; }
    if (Font* f = As<Font>(obj, kFont)) { if (f->stock) return true; s_live.erase(f); f->kind = kDead; delete f; return true; }
    return false;
}
uint32_t DrawBackColour(void* dc, uint32_t c) { std::lock_guard<std::recursive_mutex> g(s_mx); Init(); Dc* d = DcOf(dc); uint32_t o = d->back; d->back = c & 0xFFFFFF; return o; }
uint32_t DrawTextColour(void* dc, uint32_t c) { std::lock_guard<std::recursive_mutex> g(s_mx); Init(); Dc* d = DcOf(dc); uint32_t o = d->text; d->text = c & 0xFFFFFF; return o; }
int DrawTextIn(void* dc, const char* text, int count, void* rectV, uint32_t fmt) {
    std::lock_guard<std::recursive_mutex> g(s_mx); Init();
    RECT* r = (RECT*)rectV;
    if (!text || !r) return 0;
    Dc* d = DcOf(dc);
    const Font* f = d->font ? d->font : &s_systemFont;
    int n = count < 0 ? (int)strlen(text) : count;
    bool tabs = (fmt & DT_EXPANDTABS) != 0;
    std::vector<Line> lines = Lay(f, text, n, fmt, (int)(r->right - r->left));
    int widest = 0;
    for (auto& l : lines) widest = std::max(widest, TextWidth(f, l.text, tabs));
    int total = (int)lines.size() * f->height;
    if (fmt & DT_CALCRECT) {
        r->right = r->left + widest;
        r->bottom = r->top + total;
        return total;
    }
    Bitmap* b = d->memory ? d->bitmap : nullptr;    // (the screen itself: nothing to draw into)
    int top = (int)r->top;
    if (fmt & DT_SINGLELINE) {
        if (fmt & DT_VCENTER) top = (int)(r->top + (r->bottom - r->top - total) / 2);
        else if (fmt & DT_BOTTOM) top = (int)(r->bottom - total);
    }
    uint32_t fg = Rgb(d->text), bg = Rgb(d->back);
    bool clip = !(fmt & DT_NOCLIP);
    for (size_t li = 0; li < lines.size(); li++) {
        const Line& l = lines[li];
        int w = TextWidth(f, l.text, tabs);
        int left = (int)r->left;
        if (fmt & DT_CENTER) left = (int)(r->left + (r->right - r->left - w) / 2);
        else if (fmt & DT_RIGHT) left = (int)(r->right - w);
        int y0 = top + (int)li * f->height;
        int x = left;
        for (size_t ci = 0; ci < l.text.size(); ci++) {
            unsigned char c = (unsigned char)l.text[ci];
            int cw = (tabs && c == '\t') ? TextWidth(f, l.text.substr(0, ci + 1), true) - (x - left) : CharWidth(f, c);
            bool under = f->underline;
            for (int u : l.underline) if (u == (int)ci) under = true;
            for (int yy = 0; yy < f->height; yy++)
                for (int xx = 0; xx < cw; xx++) {
                    int px = x + xx, py = y0 + yy;
                    if (clip && (px < r->left || px >= r->right || py < r->top || py >= r->bottom)) continue;
                    int cover = (tabs && c == '\t') ? 0 : (under && yy == f->ascent + 1) ? 15 : CharCover(f, c, xx, yy);
                    Put(b, px, py, Mix(fg, bg, cover));   // (opaque: the cell in the background colour)
                }
            x += cw;
        }
    }
    if ((fmt & DT_SINGLELINE) && (fmt & (DT_VCENTER | DT_BOTTOM))) return top - (int)r->top + total;
    return total;
}
int DrawCaps(void*, int index) {
    switch (index) {
    case LOGPIXELSX: case LOGPIXELSY: return 96;
    case BITSPIXEL: return 32;
    case PLANES: return 1;
    case HORZRES: return 1920; case VERTRES: return 1080;
    case NUMCOLORS: return -1;
    case RASTERCAPS: return RC_BITBLT | RC_DI_BITMAP | RC_DIBTODEV | RC_STRETCHBLT | RC_STRETCHDIB;
    case SIZEPALETTE: return 0;
    }
    return 0;
}
uint32_t SystemPalette(void*, uint32_t start, uint32_t count, void* entries) {
    // (a screen without a palette: Windows gives the twenty fixed colours where it has them)
    static const uint8_t k20[20][3] = { {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
        {192,220,192},{166,202,240},{255,251,240},{160,160,164},{128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255} };
    if (!entries) return 256;
    PALETTEENTRY* e = (PALETTEENTRY*)entries;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t k = start + i;
        int j = k < 10 ? (int)k : k >= 246 ? (int)(k - 236) : -1;
        e[i].peRed = j >= 0 ? k20[j][0] : 0; e[i].peGreen = j >= 0 ? k20[j][1] : 0; e[i].peBlue = j >= 0 ? k20[j][2] : 0; e[i].peFlags = 0;
    }
    return count;
}

// ------------------------------------------------------------------ compared with Windows
// (Windows build, [Platform] Text=Sherman: the game's way of making its font, done both by
// Windows and by Sherman for every character; differences in ShermanCore.log, "text:")
static void MakeChars(const Ops& o, std::vector<std::vector<uint8_t>>& out, std::vector<int>& widths) {
    LOGFONTA lf = {}; lf.lfHeight = -11; lf.lfWeight = 500; strcpy(lf.lfFaceName, "Arial");
    void* screen = o.dcFor(nullptr);
    void* dc = o.dcLike(screen);
    o.dcRelease(nullptr, screen);
    void* font = o.font(&lf);
    void* oldFont = o.select(dc, font);
    o.back(dc, 0xFF00FF);
    o.fore(dc, 0x00FFFF);
    for (int c = 0; c < 256; c++) {
        char s[2] = { (char)c, 0 };
        RECT r = { 0, 0, 0, 0 };
        o.draw(dc, s, -1, &r, DT_CALCRECT | DT_SINGLELINE);
        int w = (int)r.right, bw = w > 0 ? (w + 3) & ~3 : 4;
        struct { BITMAPINFOHEADER h; RGBQUAD q[4]; } bi = {};
        bi.h.biSize = sizeof bi.h; bi.h.biWidth = bw; bi.h.biHeight = 12; bi.h.biPlanes = 1; bi.h.biBitCount = 24;
        void* bits = nullptr;
        void* dib = o.bmpBits(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        void* oldBmp = o.select(dc, dib);
        void* bmp = o.bmpLike(dc, bw, 12);
        o.select(dc, bmp);
        RECT d = { 0, 0, w, 12 };
        o.draw(dc, s, -1, &d, DT_SINGLELINE);
        o.flush();
        o.select(dc, oldBmp);
        std::vector<uint8_t> px((size_t)bw * 3 * 12);
        bi.h.biHeight = -12;
        o.getBits(dc, bmp, 0, 12, px.data(), &bi, DIB_RGB_COLORS);
        o.del(bmp); o.del(dib);
        out.push_back(px); widths.push_back(w);
    }
    o.select(dc, oldFont); o.del(font); o.dcDelete(dc);
}
void Compare(const Ops& windows) {
    Ops mine = { DrawContextFor, DrawContextRelease, DrawContextLike, DrawContextDelete, BitmapLike, BitmapWithBits, BitmapBits,
                 FontFrom, DrawSelect, DrawDelete, DrawBackColour, DrawTextColour, DrawTextIn, [] {} };
    std::vector<std::vector<uint8_t>> a, b; std::vector<int> wa, wb;
    MakeChars(mine, a, wa);
    MakeChars(windows, b, wb);
    // (pictures: which pixels have any of the character in them; how much differs with the
    // smoothing, which depends on Windows' settings)
    int wdiff = 0, pdiff = 0, inkDiff = 0, inkAll = 0;
    for (int c = 0; c < 256; c++) {
        if (wa[c] != wb[c]) { wdiff++; if (wdiff <= 10) Log("text: character %d is %d wide, %d by Windows", c, wa[c], wb[c]); continue; }
        int bw = wa[c] > 0 ? (wa[c] + 3) & ~3 : 4, n = 0;
        for (int y = 0; y < 12; y++)
            for (int x = 0; x < wa[c]; x++) {
                const uint8_t* p = &a[c][(size_t)(y * bw + x) * 3]; const uint8_t* q = &b[c][(size_t)(y * bw + x) * 3];
                bool inkA = !(p[0] == 0xFF && p[1] == 0x00 && p[2] == 0xFF), inkB = !(q[0] == 0xFF && q[1] == 0x00 && q[2] == 0xFF);
                n += inkA != inkB; inkAll += inkB;
            }
        if (n) { pdiff++; inkDiff += n; if (pdiff <= 10) Log("text: character %d: %d pixels inked differently from Windows", c, n); }
    }
    Log("text: the game's 256 characters drawn by Sherman compared with Windows: %d widths differ; %d pixels inked differently "
        "(Windows inks %d), in %d characters", wdiff, inkDiff, inkAll, pdiff);
}

}  // namespace textdraw
