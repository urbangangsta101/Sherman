// TextureTool - converts Rainbow Six .RSB pictures to .PNG (lossless) and back (.PNG or .BMP).
//
// RSB layout (every file of the game follows one of these):
//   u32 version (0), u32 width, u32 height, u32 paletted (0 or 1)
//   paletted only: 256 palette entries (B, G, R, 0), then width*height 8-bit indices
//   u32 red bits, green bits, blue bits, alpha bits (5,6,5,0 or 4,4,4,4)
//   width*height 16-bit pixels: 565 = R G B from the top bit; 4444 = A R G B from the top bit
// The game draws with the 16-bit pixels. The 8-bit copy (its old software renderer's) is rebuilt
// from the new picture when a BMP is turned back into a paletted RSB.
//
// RSB -> PNG: a PNG, with transparency where the picture has any, in a Converted_to_PNG folder;
// PNG (or BMP) -> RSB: into a Game_Ready_Textures folder (see "conversions").
//
// Transparency comes two ways in the game's pictures:
//   - 4444 pictures (fire, mist, glass...) carry their own alpha;
//   - most see-through pictures (trees, railings, grilles, flowers...) are ordinary 565 pictures
//     with one "key" colour that the game leaves out. Which pictures, and which colour, the game
//     reads from data\texture\Sherman.CXP (Eagle Watch adds mpack\texture\Sherman.CXP).
//     TextureTool reads the same list: in the PNG those pixels are see-through (their colour
//     taken from the picture around them, so that an upscaler does not smear the key colour into
//     the edges), and on the way back every pixel under half opaque becomes the key colour again,
//     exactly, so the game leaves it out; the rest are kept off the key colour.
// The game's own files are never changed. TextureTool has its own version number.
//
// Usage: run it and use its buttons, or drop files and folders on it (or give them on the
// command line: -tobmp or -torsb chooses which way for folders).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>
#include <map>
extern "C" {
#include "third_party/tinf/tinf.h"
}

#ifndef TOOL_VERSION
#define TOOL_VERSION "1.0"
#endif

// ---------------------------------------------------------------- pictures
struct Pic { int w = 0, h = 0; std::vector<uint32_t> px; bool alpha = false; };   // px: 0xAARRGGBB

struct RsbInfo { bool paletted = true; int bits[4] = { 5, 6, 5, 0 }; };

// a colour-keyed picture's key (Sherman.CXP): r, g, b; -1 none
struct Key { int r = -1, g = 0, b = 0; bool On() const { return r >= 0; } };
static uint16_t Key565(const Key& k) { return (uint16_t)(((k.r >> 3) << 11) | ((k.g >> 2) << 5) | (k.b >> 3)); }   // (as the game makes it)

static bool ReadFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0);
    bool ok = n >= 0 && fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}
static bool WriteFileAll(const std::string& path, const std::vector<uint8_t>& data) {
    DWORD at = GetFileAttributesA(path.c_str());           // the game's files may be read-only
    if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_READONLY)) SetFileAttributesA(path.c_str(), at & ~FILE_ATTRIBUTE_READONLY);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (fclose(f) == 0) && ok;
    return ok;
}
static uint32_t U32(const std::vector<uint8_t>& b, size_t o) { return b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24); }
static void Put32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
static void Put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }

static int Expand(int v, int bits) {          // n bits -> 8 bits (bit replication: exact round trip)
    if (bits <= 0) return 255;
    v &= (1 << bits) - 1;
    int r = v << (8 - bits);
    for (int s = bits; s < 8; s += bits) r |= r >> bits;
    return r & 255;
}
static int Shrink(int v, int bits) { return (v * ((1 << bits) - 1) + 127) / 255; }   // 8 bits -> n bits, rounded

static bool LoadRsb(const std::string& path, Pic& p, RsbInfo& info, std::string& err) {
    std::vector<uint8_t> b;
    if (!ReadFile(path, b)) { err = "cannot read the file"; return false; }
    if (b.size() < 32) { err = "too short for an RSB"; return false; }
    uint32_t w = U32(b, 4), h = U32(b, 8), pal = U32(b, 12);
    if (U32(b, 0) != 0 || w == 0 || h == 0 || w > 8192 || h > 8192 || pal > 1) { err = "not an RSB picture"; return false; }
    size_t o = 16 + (pal ? 1024 + (size_t)w * h : 0);
    if (b.size() < o + 16) { err = "file is cut short"; return false; }
    for (int i = 0; i < 4; i++) info.bits[i] = (int)U32(b, o + 4 * i);
    info.paletted = pal != 0;
    int bpp = info.bits[0] + info.bits[1] + info.bits[2] + info.bits[3];
    if (bpp != 16) { err = "unknown pixel format"; return false; }
    o += 16;
    if (b.size() < o + (size_t)w * h * 2) { err = "file is cut short"; return false; }
    p.w = (int)w; p.h = (int)h; p.px.resize((size_t)w * h); p.alpha = info.bits[3] > 0;
    int rb = info.bits[0], gb = info.bits[1], bb = info.bits[2], ab = info.bits[3];
    for (size_t i = 0; i < p.px.size(); i++) {
        int v = b[o + 2 * i] | (b[o + 2 * i + 1] << 8);
        int B = v & ((1 << bb) - 1), G = (v >> bb) & ((1 << gb) - 1), R = (v >> (bb + gb)) & ((1 << rb) - 1);
        int A = ab ? (v >> (bb + gb + rb)) & ((1 << ab) - 1) : 0;
        p.px[i] = ((uint32_t)(ab ? Expand(A, ab) : 255) << 24) | (Expand(R, rb) << 16) | (Expand(G, gb) << 8) | Expand(B, bb);
    }
    return true;
}

// a palette for the 8-bit copy: median cut over the picture's colours (transparent texels get
// entry 0, black, as the game's own files have)
static void MakePalette(const Pic& p, std::vector<uint32_t>& pal, std::vector<uint8_t>& idx) {
    struct Box { std::vector<uint32_t> c; };
    std::vector<uint32_t> cols;
    for (uint32_t v : p.px) if (!p.alpha || (v >> 24) >= 128) cols.push_back(v & 0xFFFFFF);
    std::sort(cols.begin(), cols.end());
    cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    int first = p.alpha ? 1 : 0, room = 256 - first;
    pal.assign(256, 0);
    std::vector<uint32_t> chosen;
    if ((int)cols.size() <= room) chosen = cols;
    else {
        std::vector<Box> boxes(1); boxes[0].c = cols;
        while ((int)boxes.size() < room) {
            int bi = -1, bestRange = -1, bestCh = 0;
            for (size_t i = 0; i < boxes.size(); i++) {
                if (boxes[i].c.size() < 2) continue;
                for (int ch = 0; ch < 3; ch++) {
                    int lo = 255, hi = 0;
                    for (uint32_t v : boxes[i].c) { int x = (v >> (16 - 8 * ch)) & 255; lo = std::min(lo, x); hi = std::max(hi, x); }
                    if (hi - lo > bestRange) { bestRange = hi - lo; bi = (int)i; bestCh = ch; }
                }
            }
            if (bi < 0) break;
            auto& c = boxes[bi].c;
            int sh = 16 - 8 * bestCh;
            std::sort(c.begin(), c.end(), [sh](uint32_t a, uint32_t b) { return ((a >> sh) & 255) < ((b >> sh) & 255); });
            Box nb; nb.c.assign(c.begin() + c.size() / 2, c.end());
            c.resize(c.size() / 2);
            boxes.push_back(nb);
        }
        for (auto& bx : boxes) {
            uint64_t s[3] = { 0, 0, 0 };
            for (uint32_t v : bx.c) for (int ch = 0; ch < 3; ch++) s[ch] += (v >> (16 - 8 * ch)) & 255;
            size_t n = bx.c.size() ? bx.c.size() : 1;
            chosen.push_back((uint32_t)((s[0] / n) << 16 | (s[1] / n) << 8 | (s[2] / n)));
        }
    }
    for (size_t i = 0; i < chosen.size() && first + i < 256; i++) pal[first + i] = chosen[i];
    int used = first + (int)std::min<size_t>(chosen.size(), room);
    idx.resize(p.px.size());
    std::vector<int> cacheKey(4096, -1), cacheVal(4096, 0);
    for (size_t i = 0; i < p.px.size(); i++) {
        uint32_t v = p.px[i];
        if (p.alpha && (v >> 24) < 128) { idx[i] = 0; continue; }
        uint32_t c = v & 0xFFFFFF;
        int slot = (int)((c ^ (c >> 12)) & 4095);
        if (cacheKey[slot] == (int)c) { idx[i] = (uint8_t)cacheVal[slot]; continue; }
        int best = first; long bd = 1L << 30;
        for (int k = first; k < used; k++) {
            int dr = (int)((pal[k] >> 16) & 255) - (int)((c >> 16) & 255), dg = (int)((pal[k] >> 8) & 255) - (int)((c >> 8) & 255), db = (int)(pal[k] & 255) - (int)(c & 255);
            long d = (long)dr * dr * 3 + (long)dg * dg * 4 + (long)db * db * 2;
            if (d < bd) { bd = d; best = k; }
        }
        cacheKey[slot] = (int)c; cacheVal[slot] = best;
        idx[i] = (uint8_t)best;
    }
}

static bool SaveRsb(const std::string& path, const Pic& p, const RsbInfo& info, std::string& err) {
    std::vector<uint8_t> b;
    Put32(b, 0); Put32(b, p.w); Put32(b, p.h); Put32(b, info.paletted ? 1 : 0);
    if (info.paletted) {
        std::vector<uint32_t> pal; std::vector<uint8_t> idx;
        MakePalette(p, pal, idx);
        for (uint32_t c : pal) { b.push_back(c & 255); b.push_back((c >> 8) & 255); b.push_back((c >> 16) & 255); b.push_back(0); }
        b.insert(b.end(), idx.begin(), idx.end());
    }
    for (int i = 0; i < 4; i++) Put32(b, info.bits[i]);
    int rb = info.bits[0], gb = info.bits[1], bb = info.bits[2], ab = info.bits[3];
    for (uint32_t v : p.px) {
        int R = Shrink((v >> 16) & 255, rb), G = Shrink((v >> 8) & 255, gb), B = Shrink(v & 255, bb);
        int A = ab ? Shrink(v >> 24, ab) : 0;
        Put16(b, (uint16_t)((A << (rb + gb + bb)) | (R << (gb + bb)) | (G << bb) | B));
    }
    if (!WriteFileAll(path, b)) { err = "cannot write the file"; return false; }
    return true;
}

[[maybe_unused]] static bool SaveBmp(const std::string& path, const Pic& p, std::string& err) {
    std::vector<uint8_t> b;
    int bpp = p.alpha ? 32 : 24;
    int stride = ((p.w * bpp / 8) + 3) & ~3;
    uint32_t hdr = p.alpha ? 124 : 40;           // BITMAPV5HEADER keeps the transparency
    uint32_t off = 14 + hdr, size = off + (uint32_t)stride * p.h;
    b.push_back('B'); b.push_back('M'); Put32(b, size); Put32(b, 0); Put32(b, off);
    Put32(b, hdr); Put32(b, p.w); Put32(b, p.h); Put16(b, 1); Put16(b, (uint16_t)bpp);
    Put32(b, p.alpha ? 3 : 0); Put32(b, (uint32_t)stride * p.h); Put32(b, 2835); Put32(b, 2835); Put32(b, 0); Put32(b, 0);
    if (p.alpha) {
        Put32(b, 0x00FF0000); Put32(b, 0x0000FF00); Put32(b, 0x000000FF); Put32(b, 0xFF000000);
        Put32(b, 0x73524742);                    // LCS_sRGB
        for (int i = 0; i < 12; i++) Put32(b, 0); // endpoints, gamma
        Put32(b, 4); Put32(b, 0); Put32(b, 0); Put32(b, 0);   // intent, profile, reserved
    }
    for (int y = p.h - 1; y >= 0; y--) {         // bottom-up
        size_t start = b.size();
        for (int x = 0; x < p.w; x++) {
            uint32_t v = p.px[(size_t)y * p.w + x];
            b.push_back(v & 255); b.push_back((v >> 8) & 255); b.push_back((v >> 16) & 255);
            if (p.alpha) b.push_back(v >> 24);
        }
        while (b.size() - start < (size_t)stride) b.push_back(0);
    }
    if (!WriteFileAll(path, b)) { err = "cannot write the file"; return false; }
    return true;
}

// ---- PNG: 8-bit RGB or RGBA out (zlib "stored" blocks: plain, read by everything); in: 8 or 16-bit
// grey, grey+alpha, RGB, RGBA and paletted (with tRNS), not interlaced
static void PngChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    uint32_t n = (uint32_t)data.size();
    for (int i = 3; i >= 0; i--) out.push_back((uint8_t)(n >> (8 * i)));
    std::vector<uint8_t> c(type, type + 4); c.insert(c.end(), data.begin(), data.end());
    out.insert(out.end(), c.begin(), c.end());
    uint32_t crc = tinf_crc32(c.data(), (unsigned)c.size());
    for (int i = 3; i >= 0; i--) out.push_back((uint8_t)(crc >> (8 * i)));
}
static bool SavePng(const std::string& path, const Pic& p, std::string& err) {
    int ch = p.alpha ? 4 : 3;
    std::vector<uint8_t> raw;
    raw.reserve((size_t)p.h * (1 + (size_t)p.w * ch));
    for (int y = 0; y < p.h; y++) {
        raw.push_back(0);                        // filter: none
        for (int x = 0; x < p.w; x++) {
            uint32_t v = p.px[(size_t)y * p.w + x];
            raw.push_back((v >> 16) & 255); raw.push_back((v >> 8) & 255); raw.push_back(v & 255);
            if (p.alpha) raw.push_back(v >> 24);
        }
    }
    std::vector<uint8_t> z = { 0x78, 0x01 };     // zlib, stored blocks
    for (size_t o = 0; o < raw.size() || o == 0; ) {
        size_t n = std::min<size_t>(65535, raw.size() - o);
        bool last = o + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(n & 255); z.push_back(n >> 8); z.push_back(~n & 255); z.push_back((~n >> 8) & 255);
        z.insert(z.end(), raw.begin() + o, raw.begin() + o + n);
        o += n;
        if (last) break;
    }
    uint32_t ad = tinf_adler32(raw.data(), (unsigned)raw.size());
    for (int i = 3; i >= 0; i--) z.push_back((uint8_t)(ad >> (8 * i)));
    std::vector<uint8_t> out = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    std::vector<uint8_t> ih;
    for (uint32_t v : { (uint32_t)p.w, (uint32_t)p.h }) for (int i = 3; i >= 0; i--) ih.push_back((uint8_t)(v >> (8 * i)));
    ih.push_back(8); ih.push_back(p.alpha ? 6 : 2); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    PngChunk(out, "IHDR", ih);
    PngChunk(out, "IDAT", z);
    PngChunk(out, "IEND", {});
    if (!WriteFileAll(path, out)) { err = "cannot write the file"; return false; }
    return true;
}
static uint32_t BE32(const uint8_t* b) { return ((uint32_t)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3]; }
static bool LoadPng(const std::string& path, Pic& p, std::string& err) {
    std::vector<uint8_t> b;
    if (!ReadFile(path, b)) { err = "cannot read the file"; return false; }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    if (b.size() < 33 || memcmp(b.data(), sig, 8) != 0) { err = "not a PNG file"; return false; }
    uint32_t w = 0, h = 0; int depth = 0, type = 0, inter = 0;
    std::vector<uint8_t> idat, plte, trns;
    for (size_t o = 8; o + 12 <= b.size(); ) {
        uint32_t n = BE32(&b[o]);
        if (o + 12 + (size_t)n > b.size()) { err = "file is cut short"; return false; }
        const uint8_t* d = &b[o + 8];
        std::string t((const char*)&b[o + 4], 4);
        if (t == "IHDR" && n >= 13) { w = BE32(d); h = BE32(d + 4); depth = d[8]; type = d[9]; inter = d[12]; }
        else if (t == "IDAT") idat.insert(idat.end(), d, d + n);
        else if (t == "PLTE") plte.assign(d, d + n);
        else if (t == "tRNS") trns.assign(d, d + n);
        else if (t == "IEND") break;
        o += 12 + n;
    }
    if (w == 0 || h == 0 || w > 16384 || h > 16384) { err = "bad picture size"; return false; }
    if (inter) { err = "interlaced PNGs are not supported (save it without interlacing)"; return false; }
    int chans = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (!chans || (depth != 8 && depth != 16 && !(type == 3 && depth <= 8) && !(type == 0 && depth < 8))) { err = "unsupported PNG format"; return false; }
    size_t bitsPx = (size_t)chans * depth, stride = (w * bitsPx + 7) / 8, bpp = std::max<size_t>(1, bitsPx / 8);
    std::vector<uint8_t> raw(h * (stride + 1));
    unsigned rawLen = (unsigned)raw.size();
    if (tinf_zlib_uncompress(raw.data(), &rawLen, idat.data(), (unsigned)idat.size()) != TINF_OK || rawLen != raw.size()) { err = "the picture data is damaged"; return false; }
    std::vector<uint8_t> img(h * stride), prev(stride, 0);
    for (uint32_t y = 0; y < h; y++) {
        uint8_t f = raw[y * (stride + 1)];
        const uint8_t* src = &raw[y * (stride + 1) + 1];
        uint8_t* row = &img[y * stride];
        for (size_t i = 0; i < stride; i++) {
            int a = i >= bpp ? row[i - bpp] : 0, up = prev[i], c = i >= bpp ? prev[i - bpp] : 0, v = src[i];
            switch (f) {
            case 0: break;
            case 1: v += a; break;
            case 2: v += up; break;
            case 3: v += (a + up) / 2; break;
            case 4: { int pp = a + up - c, pa = abs(pp - a), pb = abs(pp - up), pc = abs(pp - c); v += (pa <= pb && pa <= pc) ? a : pb <= pc ? up : c; break; }
            default: err = "the picture data is damaged"; return false;
            }
            row[i] = (uint8_t)v;
        }
        memcpy(prev.data(), row, stride);
    }
    p.w = (int)w; p.h = (int)h; p.px.resize((size_t)w * h);
    bool anyAlpha = false;
    auto sample = [&](const uint8_t* row, size_t x, int c) -> int {   // 8-bit value of channel c of pixel x
        if (depth == 16) return row[(x * chans + c) * 2];
        if (depth == 8) return row[x * chans + c];
        int per = 8 / depth, v = (row[x / per] >> ((per - 1 - x % per) * depth)) & ((1 << depth) - 1);
        return type == 3 ? v : v * 255 / ((1 << depth) - 1);
    };
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* row = &img[y * stride];
        for (uint32_t x = 0; x < w; x++) {
            int r, g, bl, a = 255;
            if (type == 3) {
                int i = sample(row, x, 0);
                if ((size_t)i * 3 + 2 >= plte.size()) { r = g = bl = 0; } else { r = plte[i * 3]; g = plte[i * 3 + 1]; bl = plte[i * 3 + 2]; }
                if ((size_t)i < trns.size()) a = trns[i];
            } else if (type == 0 || type == 4) {
                r = g = bl = sample(row, x, 0);
                if (type == 4) a = sample(row, x, 1);
            } else {
                r = sample(row, x, 0); g = sample(row, x, 1); bl = sample(row, x, 2);
                if (type == 6) a = sample(row, x, 3);
            }
            if (a != 255) anyAlpha = true;
            p.px[(size_t)y * w + x] = ((uint32_t)a << 24) | (r << 16) | (g << 8) | bl;
        }
    }
    p.alpha = anyAlpha;
    return true;
}

static int MaskShift(uint32_t m) { int s = 0; if (!m) return 0; while (!(m & 1)) { m >>= 1; s++; } return s; }
static int MaskBits(uint32_t m) { int n = 0; while (m) { n += m & 1; m >>= 1; } return n; }

static bool LoadBmp(const std::string& path, Pic& p, std::string& err) {
    std::vector<uint8_t> b;
    if (!ReadFile(path, b)) { err = "cannot read the file"; return false; }
    if (b.size() < 54 || b[0] != 'B' || b[1] != 'M') { err = "not a BMP file"; return false; }
    uint32_t off = U32(b, 10), hsz = U32(b, 14);
    if (hsz < 40) { err = "unsupported BMP (old header)"; return false; }
    int32_t w = (int32_t)U32(b, 18), h = (int32_t)U32(b, 22);
    int bpp = b[28] | (b[29] << 8);
    uint32_t comp = U32(b, 30);
    bool topDown = h < 0; if (h < 0) h = -h;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) { err = "bad picture size"; return false; }
    uint32_t mr = 0xFF0000, mg = 0xFF00, mb = 0xFF, ma = 0;
    if (comp == 3 || comp == 6) {                // bitfields
        size_t mo = 14 + 40;
        if (hsz >= 52) mo = 14 + 40;             // masks inside a V2+ header
        if (b.size() < mo + 12) { err = "bad BMP"; return false; }
        mr = U32(b, mo); mg = U32(b, mo + 4); mb = U32(b, mo + 8);
        if (hsz >= 56 || comp == 6) ma = U32(b, mo + 12);
    } else if (comp != 0) { err = "compressed BMPs are not supported (save it uncompressed)"; return false; }
    if (bpp != 8 && bpp != 24 && bpp != 32) { err = "only 8, 24 and 32-bit BMPs are supported"; return false; }
    if (bpp == 32 && comp == 0) ma = 0xFF000000;
    std::vector<uint32_t> pal;
    if (bpp == 8) {
        uint32_t n = U32(b, 46); if (n == 0 || n > 256) n = 256;
        size_t po = 14 + hsz;
        for (uint32_t i = 0; i < n && po + 4 * i + 3 < b.size(); i++) pal.push_back(0xFF000000u | (b[po + 4 * i + 2] << 16) | (b[po + 4 * i + 1] << 8) | b[po + 4 * i]);
        pal.resize(256, 0xFF000000u);
    }
    int stride = ((w * bpp / 8) + 3) & ~3;
    if (b.size() < off + (size_t)stride * h) { err = "file is cut short"; return false; }
    p.w = w; p.h = h; p.px.resize((size_t)w * h);
    bool anyAlpha = false, allZero = true;
    for (int y = 0; y < h; y++) {
        const uint8_t* row = &b[off + (size_t)stride * (topDown ? y : h - 1 - y)];
        for (int x = 0; x < w; x++) {
            uint32_t v;
            if (bpp == 8) v = pal[row[x]];
            else if (bpp == 24) v = 0xFF000000u | (row[3 * x + 2] << 16) | (row[3 * x + 1] << 8) | row[3 * x];
            else {
                uint32_t d = row[4 * x] | (row[4 * x + 1] << 8) | (row[4 * x + 2] << 16) | ((uint32_t)row[4 * x + 3] << 24);
                auto ch = [&](uint32_t m) { if (!m) return 255; int s = MaskShift(m), n = MaskBits(m); return Expand((int)((d & m) >> s), n); };
                int A = ma ? ch(ma) : 255;
                if (ma) { if (A != 255) anyAlpha = true; if (A != 0) allZero = false; }
                v = ((uint32_t)A << 24) | (ch(mr) << 16) | (ch(mg) << 8) | ch(mb);
            }
            p.px[(size_t)y * w + x] = v;
        }
    }
    // a 32-bit BMP whose alpha is all zero was saved without transparency
    if (ma && allZero) { for (auto& v : p.px) v |= 0xFF000000u; anyAlpha = false; }
    p.alpha = anyAlpha;
    return true;
}

// ---------------------------------------------------------------- the game's colour-keyed pictures
// Sherman.CXP: "Material <picture name> [colorkey r g b] [textureformat ...] [animated ...] End",
// over one or more lines, // comments. Looked for in the folders the pictures are in and above them
// (data\texture\, and Eagle Watch's mpack\texture\), and beside TextureTool.
static void BleedTransparent(Pic& p);
static void Log(const std::string& s);
static std::map<std::string, Key> s_keys;        // lower-case picture name, no extension -> key
static std::vector<std::string> s_cxpRead;
static std::string Lower(std::string s);
static std::string NoExt(const std::string& p);
static void ReadCxp(const std::string& path) {
    for (auto& r : s_cxpRead) if (!_stricmp(r.c_str(), path.c_str())) return;
    std::vector<uint8_t> b;
    if (!ReadFile(path, b)) return;
    s_cxpRead.push_back(path);
    std::string t(b.begin(), b.end());
    std::vector<std::string> tok;
    for (size_t i = 0; i < t.size(); ) {
        if (t.compare(i, 2, "//") == 0) { while (i < t.size() && t[i] != '\n') i++; continue; }
        if (isspace((unsigned char)t[i])) { i++; continue; }
        size_t j = i; while (j < t.size() && !isspace((unsigned char)t[j]) && t.compare(j, 2, "//") != 0) j++;
        tok.push_back(t.substr(i, j - i)); i = j;
    }
    int n = 0;
    for (size_t i = 0; i < tok.size(); i++) {
        if (_stricmp(tok[i].c_str(), "Material") || i + 1 >= tok.size()) continue;
        std::string name = Lower(NoExt(tok[i + 1]));
        for (size_t j = i + 2; j < tok.size() && _stricmp(tok[j].c_str(), "End") && _stricmp(tok[j].c_str(), "Material"); j++) {
            if (!_stricmp(tok[j].c_str(), "colorkey") && j + 3 < tok.size()) {
                Key k; k.r = atoi(tok[j + 1].c_str()) & 255; k.g = atoi(tok[j + 2].c_str()) & 255; k.b = atoi(tok[j + 3].c_str()) & 255;
                s_keys[name] = k; n++;
                break;
            }
        }
    }
    Log("Read " + path + ": " + std::to_string(n) + " see-through pictures");
}
static bool IsDir(const std::string& p);
static std::string DirOf(const std::string& p);
static void FindCxp(std::string dir) {
    for (int up = 0; up < 8 && !dir.empty(); up++) {
        for (const char* rel : { "\\Sherman.CXP", "\\texture\\Sherman.CXP", "\\data\\texture\\Sherman.CXP", "\\mpack\\texture\\Sherman.CXP" }) {
            std::string f = dir + rel;
            if (GetFileAttributesA(f.c_str()) != INVALID_FILE_ATTRIBUTES) ReadCxp(f);
        }
        std::string d = DirOf(dir);
        if (d == dir || d == ".") break;
        dir = d;
    }
    char exe[MAX_PATH]; GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string e = DirOf(exe);
    for (const char* rel : { "\\Sherman.CXP", "\\data\\texture\\Sherman.CXP", "\\mpack\\texture\\Sherman.CXP" }) {
        std::string f = e + rel;
        if (GetFileAttributesA(f.c_str()) != INVALID_FILE_ATTRIBUTES) ReadCxp(f);
    }
}
static Key KeyFor(const std::string& pictureName) {
    auto it = s_keys.find(Lower(NoExt(pictureName)));
    return it == s_keys.end() ? Key() : it->second;
}

// a colour-keyed picture going out: the key colour's pixels see-through, their colour taken from
// the picture around them
static void KeyToAlpha(Pic& p, const Key& k) {
    uint16_t key = Key565(k);
    int n = 0;
    for (auto& v : p.px) {
        uint16_t c = (uint16_t)(((((v >> 16) & 255) >> 3) << 11) | ((((v >> 8) & 255) >> 2) << 5) | ((v & 255) >> 3));
        if (c == key) { v &= 0x00FFFFFFu; n++; }
    }
    if (n) { p.alpha = true; BleedTransparent(p); }
}

// a colour-keyed picture coming back: under half opaque -> the key colour (exactly, as the game's
// 565 has it); lone specks an upscaler left in the see-through parts are dropped; an opaque pixel
// that would come out as the key colour is moved one step off it (or the game would leave it out).
// A picture without transparency (a BMP, or a PNG saved without it) is read by its colours: the key
// colour and colours very close to it are see-through.
static int KeyApply(Pic& p, const Key& k, bool upscaled) {
    uint16_t key = Key565(k);
    int w = p.w, h = p.h;
    std::vector<uint8_t> clear((size_t)w * h);
    for (size_t i = 0; i < p.px.size(); i++) {
        uint32_t v = p.px[i];
        if (p.alpha) clear[i] = (v >> 24) < 128;
        else {
            int dr = abs((int)((v >> 16) & 255) - k.r), dg = abs((int)((v >> 8) & 255) - k.g), db = abs((int)(v & 255) - k.b);
            clear[i] = std::max(dr, std::max(dg, db)) <= 4;   // (an upscaler's small noise; more would take the picture's own
                                                              //  colours near the key too: use a PNG with transparency)
            if (!upscaled) {                     // the original size: the key colour exactly, as the game does
                uint16_t c = (uint16_t)(((((v >> 16) & 255) * 31 + 127) / 255 << 11) | ((((v >> 8) & 255) * 63 + 127) / 255 << 5) | (((v & 255) * 31 + 127) / 255));
                clear[i] = c == key;
            }
        }
    }
    if (upscaled) {                              // specks: opaque pixels with at most one opaque neighbour
        std::vector<uint8_t> keep = clear;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            if (clear[i]) continue;
            int n = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx, yy = y + dy;
                if ((dx || dy) && xx >= 0 && yy >= 0 && xx < w && yy < h && !clear[(size_t)yy * w + xx]) n++;
            }
            if (n <= 1) keep[i] = 1;
        }
        clear.swap(keep);
    }
    int r5 = key >> 11, g6 = (key >> 5) & 63, b5 = key & 31, nClear = 0;
    uint32_t keyPx = 0xFF000000u | ((uint32_t)((r5 << 3) | (r5 >> 2)) << 16) | ((uint32_t)((g6 << 2) | (g6 >> 4)) << 8) | (uint32_t)((b5 << 3) | (b5 >> 2));
    for (size_t i = 0; i < p.px.size(); i++) {
        if (clear[i]) { p.px[i] = keyPx; nClear++; continue; }
        uint32_t v = p.px[i] | 0xFF000000u;
        int R = (((v >> 16) & 255) * 31 + 127) / 255, G = (((v >> 8) & 255) * 63 + 127) / 255, B = ((v & 255) * 31 + 127) / 255;
        if ((uint16_t)((R << 11) | (G << 5) | B) == key) {
            B = B < 31 ? B + 1 : B - 1;
            v = (v & 0xFFFFFF00u) | (uint32_t)((B << 3) | (B >> 2));
        }
        p.px[i] = v;
    }
    p.alpha = false;
    return nClear;
}

// ---------------------------------------------------------------- conversions
// RSB -> BMP: the BMPs go to a folder "Converted_to_BMP" in the folder converted (its subfolders
// kept), never beside the game's own files. The game's few textures that are BMPs already are
// copied there as they are, so a batch edit of that folder covers every texture. The list
// Converted_to_BMP\Sherman_TextureTool.txt records which pictures were RSBs (and their layout:
// paletted or not, 565 or 4444) and which were BMPs.
// BMP -> RSB: from a Converted_to_BMP folder (or any folder of BMPs), to "Game_Ready_Textures"
// beside it (in the folder it was converted from), subfolders kept: RSBs in the layout the list
// records (or the original RSB's, if it can be found; else 4444 for pictures with transparency
// and 565 for the rest, both paletted), and the pictures that were BMPs copied as they are.
static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
static std::string Ext(const std::string& p) { size_t d = p.find_last_of('.'), s = p.find_last_of("\\/"); return (d == std::string::npos || (s != std::string::npos && d < s)) ? "" : Lower(p.substr(d)); }
static std::string NoExt(const std::string& p) { size_t d = p.find_last_of('.'), s = p.find_last_of("\\/"); return (d == std::string::npos || (s != std::string::npos && d < s)) ? p : p.substr(0, d); }
static std::string DirOf(const std::string& p) { size_t s = p.find_last_of("\\/"); return s == std::string::npos ? "." : p.substr(0, s); }
static std::string NameOf(const std::string& p) { size_t s = p.find_last_of("\\/"); return s == std::string::npos ? p : p.substr(s + 1); }
static bool IsDir(const std::string& p) { DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static void MakeDirs(const std::string& d) {
    if (d.empty() || IsDir(d)) return;
    MakeDirs(DirOf(d));
    CreateDirectoryA(d.c_str(), nullptr);
}
static const char* kPngDir = "Converted_to_PNG";
static const char* kBmpDir = "Converted_to_BMP";   // (earlier TextureTools': still read back)
static const char* kRsbDir = "Game_Ready_Textures";
static const char* kListName = "Sherman_TextureTool.txt";

static void (*s_log)(const std::string&) = nullptr;
static int s_ok = 0, s_failed = 0, s_copied = 0;
static void Log(const std::string& s) { if (s_log) s_log(s); }

// the list in a Converted_to_BMP folder: relative BMP path (lower case) -> "RSB p r g b a name" or "BMP"
struct List {
    std::string dir; std::vector<std::pair<std::string, std::string>> rows;
    void Load(const std::string& d) {
        dir = d; rows.clear();
        FILE* f = fopen((d + "\\" + kListName).c_str(), "rb");
        if (!f) return;
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (l.empty() || l[0] == ';') continue;
            size_t t = l.find('\t');
            if (t == std::string::npos) continue;
            rows.push_back({ Lower(l.substr(0, t)), l.substr(t + 1) });
        }
        fclose(f);
    }
    const std::string* Find(const std::string& rel) const { std::string r = Lower(rel); for (auto& x : rows) if (x.first == r) return &x.second; return nullptr; }
    void Set(const std::string& rel, const std::string& v) {
        std::string r = Lower(rel);
        for (auto& x : rows) if (x.first == r) { x.second = v; return; }
        rows.push_back({ r, v });
    }
    void Save() const {
        FILE* f = fopen((dir + "\\" + kListName).c_str(), "wb");
        if (!f) return;
        fprintf(f, "; Sherman TextureTool %s: what each picture here was in the game's files\r\n", TOOL_VERSION);
        fprintf(f, "; picture<TAB>RSB2 paletted red green blue alpha key-red key-green key-blue (-1: no key colour) width height original-name,\r\n");
        fprintf(f, ";   RSB paletted red green blue alpha original-name (an earlier TextureTool), or BMP (a BMP in the game's files: copied back as it is)\r\n");
        for (auto& x : rows) fprintf(f, "%s\t%s\r\n", x.first.c_str(), x.second.c_str());
        fclose(f);
    }
};

// an RSB (or a BMP of the game's) into outDir (a Converted_to_PNG folder), as rel
static void ToPng(const std::string& in, const std::string& outDir, const std::string& relDir, List& list) {
    if (Ext(in) == ".bmp") {                     // a BMP in the game's files: copied as it is
        std::string rel = (relDir.empty() ? "" : relDir + "\\") + NameOf(in);
        std::string out = outDir + "\\" + rel;
        MakeDirs(DirOf(out));
        if (!CopyFileA(in.c_str(), out.c_str(), FALSE)) { Log("FAILED " + in + ": cannot copy it"); s_failed++; return; }
        list.Set(rel, "BMP");
        s_copied++;
        return;
    }
    std::string rel = (relDir.empty() ? "" : relDir + "\\") + NoExt(NameOf(in)) + ".png";
    std::string out = outDir + "\\" + rel;
    MakeDirs(DirOf(out));
    Pic p; RsbInfo info; std::string err;
    if (!LoadRsb(in, p, info, err)) { Log("FAILED " + in + ": " + err); s_failed++; return; }
    Key k = info.bits[3] ? Key() : KeyFor(NameOf(in));   // (4444 pictures have their own alpha)
    if (k.On()) KeyToAlpha(p, k);
    if (!SavePng(out, p, err)) { Log("FAILED " + in + ": " + err); s_failed++; return; }
    char v[200]; snprintf(v, sizeof v, "RSB2 %d %d %d %d %d %d %d %d %d %d %s", info.paletted ? 1 : 0, info.bits[0], info.bits[1], info.bits[2], info.bits[3],
                          k.r, k.g, k.b, p.w, p.h, NameOf(in).c_str());
    list.Set(rel, v);
    s_ok++;
}

// Transparency: colours left in see-through pixels (black, white or anything an editor or an
// upscaler put there) show as dark or light fringes once the game filters the texture. Each
// pixel all but see-through (under an eighth opaque) takes the colour of the nearest more opaque pixels instead (grown
// out from the picture's edges), and its alpha is rounded to the RSB's 4 bits as before.
static void BleedTransparent(Pic& p) {
    int w = p.w, h = p.h;
    std::vector<uint8_t> known((size_t)w * h);
    for (size_t i = 0; i < p.px.size(); i++) known[i] = (p.px[i] >> 24) >= 32;
    for (int pass = 0; pass < 64; pass++) {
        bool any = false;
        std::vector<uint8_t> next = known;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            if (known[i]) continue;
            int r = 0, g = 0, b = 0, n = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx, yy = y + dy;
                if ((!dx && !dy) || xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                size_t j = (size_t)yy * w + xx;
                if (!known[j]) continue;
                uint32_t c = p.px[j]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++;
            }
            if (!n) continue;
            p.px[i] = (p.px[i] & 0xFF000000u) | ((uint32_t)(r / n) << 16) | ((uint32_t)(g / n) << 8) | (uint32_t)(b / n);
            next[i] = 1; any = true;
        }
        known.swap(next);
        if (!any) break;
    }
}

// a BMP from a Converted_to_BMP folder (srcDir, as rel) into outDir (a Game_Ready_Textures folder)
static void ToRsb(const std::string& in, const std::string& srcDir, const std::string& rel, const std::string& outDir, const List& list) {
    const std::string* row = list.Find(rel);
    std::string relDir = DirOf(rel) == "." ? "" : DirOf(rel);
    if (row && *row == "BMP" && Ext(in) == ".bmp") {   // a BMP in the game's files: as it is
        std::string out = outDir + "\\" + rel;
        MakeDirs(DirOf(out));
        if (!CopyFileA(in.c_str(), out.c_str(), FALSE)) { Log("FAILED " + in + ": cannot copy it"); s_failed++; return; }
        s_copied++;
        return;
    }
    Pic p; std::string err;
    if (!(Ext(in) == ".png" ? LoadPng(in, p, err) : LoadBmp(in, p, err))) { Log("FAILED " + in + ": " + err); s_failed++; return; }
    RsbInfo info; std::string name = NoExt(NameOf(rel)) + ".RSB";
    bool known = false, keyKnown = false; Key key; int ow = 0, oh = 0;
    if (row) {
        int pal = 1, b0 = 5, b1 = 6, b2 = 5, b3 = 0, kr = -1, kg = 0, kb = 0; char nm[512] = {};
        if (sscanf(row->c_str(), "RSB2 %d %d %d %d %d %d %d %d %d %d %511[^\r\n]", &pal, &b0, &b1, &b2, &b3, &kr, &kg, &kb, &ow, &oh, nm) >= 10) {
            info.paletted = pal != 0; info.bits[0] = b0; info.bits[1] = b1; info.bits[2] = b2; info.bits[3] = b3;
            if (nm[0]) name = nm;
            key.r = kr; key.g = kg; key.b = kb;
            known = keyKnown = true;
        } else if (sscanf(row->c_str(), "RSB %d %d %d %d %d %511[^\r\n]", &pal, &b0, &b1, &b2, &b3, nm) >= 5) {
            info.paletted = pal != 0; info.bits[0] = b0; info.bits[1] = b1; info.bits[2] = b2; info.bits[3] = b3;
            if (nm[0]) name = nm;
            known = true;
        }
    }
    if (!known) {                               // the original RSB, if it is where the BMPs came from
        std::string orig = DirOf(srcDir) + "\\" + (relDir.empty() ? "" : relDir + "\\") + NoExt(NameOf(rel)) + ".rsb";
        Pic o; RsbInfo oi; std::string e2;
        WIN32_FIND_DATAA fd; HANDLE fh = FindFirstFileA(orig.c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) { FindClose(fh); name = fd.cFileName; if (LoadRsb(DirOf(orig) + "\\" + name, o, oi, e2)) { info = oi; known = true; ow = o.w; oh = o.h; } }
    }
    // a colour-keyed picture (Sherman.CXP): its see-through parts back to the key colour
    if (!keyKnown && info.bits[3] == 0) { FindCxp(DirOf(in)); key = KeyFor(name); }
    if (key.On() && info.bits[3] == 0) {
        Key k = key;
        if (!known) { RsbInfo d; info = d; }      // (565, paletted, as the game's keyed pictures are)
        bool upscaled = !(ow == p.w && oh == p.h) && (ow || oh || p.w > 256 || p.h > 256);
        bool hadAlpha = p.alpha;
        int n = KeyApply(p, k, upscaled);
        if (!hadAlpha && upscaled) Log("note: " + rel + " is see-through but has no transparency of its own: its parts are found by colour, "
                                      "which an upscaler blurs. Converting the RSB to PNG and upscaling that is cleaner.");
        char b[200]; snprintf(b, sizeof b, "%s: see-through (key colour %d %d %d): %d of %d pixels", rel.c_str(), k.r, k.g, k.b, n, p.w * p.h);
        Log(b);
    }
    if (p.alpha && info.bits[3] == 0) {         // transparency in a picture that had none: 4444
        info.bits[0] = info.bits[1] = info.bits[2] = info.bits[3] = 4;
        Log("note: " + rel + " has transparency; written as 4444" + (known ? " (the original was 565)" : ""));
    }
    if (info.bits[3]) BleedTransparent(p);
    std::string out = outDir + "\\" + (relDir.empty() ? "" : relDir + "\\") + name;
    MakeDirs(DirOf(out));
    if (!SaveRsb(out, p, info, err)) { Log("FAILED " + out + ": " + err); s_failed++; return; }
    s_ok++;
}

// folders: every RSB (and BMP of the game's) in dir and its subfolders, into dir\Converted_to_BMP
static void WalkToPng(const std::string& root, const std::string& dir, const std::string& relDir, List& list) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> files, dirs;
    do {
        std::string n = fd.cFileName;
        if (n == "." || n == "..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (_stricmp(n.c_str(), kBmpDir) && _stricmp(n.c_str(), kPngDir) && _stricmp(n.c_str(), kRsbDir)) dirs.push_back(n);   // (not Sherman's own output)
        } else files.push_back(n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    for (auto& f : files) {
        std::string e = Ext(f);
        if (e == ".rsb" || e == ".bmp") ToPng(dir + "\\" + f, root + "\\" + kPngDir, relDir, list);
        MSG m; while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
    }
    for (auto& d : dirs) WalkToPng(root, dir + "\\" + d, relDir.empty() ? d : relDir + "\\" + d, list);
}
static void WalkToRsb(const std::string& srcDir, const std::string& dir, const std::string& relDir, const std::string& outDir, const List& list) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> files, dirs;
    do {
        std::string n = fd.cFileName;
        if (n == "." || n == "..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (_stricmp(n.c_str(), kRsbDir) && _stricmp(n.c_str(), kBmpDir) && _stricmp(n.c_str(), kPngDir)) dirs.push_back(n); }
        else files.push_back(n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    for (auto& f : files) {
        if (Ext(f) == ".bmp" || Ext(f) == ".png") ToRsb(dir + "\\" + f, srcDir, relDir.empty() ? f : relDir + "\\" + f, outDir, list);
        MSG m; while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
    }
    for (auto& d : dirs) WalkToRsb(srcDir, dir + "\\" + d, relDir.empty() ? d : relDir + "\\" + d, outDir, list);
}
// where a folder of PNGs (or BMPs) goes back to: a Converted_to_PNG (or _BMP) folder ->
// Game_Ready_Textures beside it; any other folder -> its own Game_Ready_Textures
static std::string RsbOutFor(const std::string& imgDir) {
    std::string n = NameOf(imgDir);
    return (_stricmp(n.c_str(), kPngDir) == 0 || _stricmp(n.c_str(), kBmpDir) == 0) ? DirOf(imgDir) + "\\" + kRsbDir : imgDir + "\\" + kRsbDir;
}
static void FolderToPng(const std::string& d) {
    FindCxp(d);
    Log("Converting " + d + " to " + d + "\\" + kPngDir + " ...");
    List list; MakeDirs(d + "\\" + kPngDir); list.Load(d + "\\" + kPngDir);
    WalkToPng(d, d, "", list);
    list.Save();
}
static void FolderToRsb(const std::string& d) {
    std::string out = RsbOutFor(d);
    Log("Converting " + d + " to " + out + " ...");
    List list; list.Load(d);
    WalkToRsb(d, d, "", out, list);
}
static void FilesToPng(const std::vector<std::string>& fs) {
    for (auto& f : fs) {
        std::string root = DirOf(f);
        FindCxp(root);
        List list; MakeDirs(root + "\\" + kPngDir); list.Load(root + "\\" + kPngDir);
        ToPng(f, root + "\\" + kPngDir, "", list);
        list.Save();
    }
}
static void FilesToRsb(const std::vector<std::string>& fs) {
    for (auto& f : fs) {
        std::string d = DirOf(f);
        List list; list.Load(d);
        ToRsb(f, d, NameOf(f), RsbOutFor(d), list);
    }
}
static void Finish(const char* what) {
    char b[200]; snprintf(b, sizeof b, "%s: %d converted, %d copied as they are, %d failed.", what, s_ok, s_copied, s_failed);
    Log(b);
}

// ---------------------------------------------------------------- window
static HWND s_wnd, s_logBox;
static HFONT s_font;
static void LogToBox(const std::string& s) {
    std::string t = s + "\r\n";
    int n = GetWindowTextLengthA(s_logBox);
    SendMessageA(s_logBox, EM_SETSEL, n, n);
    SendMessageA(s_logBox, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
}
static bool PickFolder(std::string& out, const char* title) {
    BROWSEINFOA bi = {}; char name[MAX_PATH] = {};
    bi.hwndOwner = s_wnd; bi.pszDisplayName = name; bi.lpszTitle = title; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return false;
    char path[MAX_PATH]; bool ok = SHGetPathFromIDListA(pidl, path) != 0;
    CoTaskMemFree(pidl);
    if (ok) out = path;
    return ok;
}
static bool PickFiles(std::vector<std::string>& out, const char* filter, const char* title) {
    std::vector<char> buf(65536, 0);
    OPENFILENAMEA o = {}; o.lStructSize = sizeof o; o.hwndOwner = s_wnd; o.lpstrFilter = filter; o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size(); o.lpstrTitle = title; o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameA(&o)) return false;
    std::string dir = buf.data();
    const char* p = buf.data() + dir.size() + 1;
    if (!*p) { out.push_back(dir); return true; }
    for (; *p; p += strlen(p) + 1) out.push_back(dir + "\\" + p);
    return true;
}
enum { ID_RSBFILES = 1, ID_RSBDIR, ID_BMPFILES, ID_BMPDIR };
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        s_ok = s_failed = s_copied = 0;
        if (id == ID_RSBFILES) {
            std::vector<std::string> f;
            if (PickFiles(f, "RSB pictures (*.rsb)\0*.rsb\0", "RSB files to convert to PNG")) { FilesToPng(f); Finish("RSB to PNG"); }
        } else if (id == ID_RSBDIR) {
            std::string d;
            if (PickFolder(d, "Folder of RSB files (subfolders too): the PNGs go to its Converted_to_PNG folder")) { FolderToPng(d); Finish("RSB to PNG"); }
        } else if (id == ID_BMPFILES) {
            std::vector<std::string> f;
            if (PickFiles(f, "Pictures (*.png, *.bmp)\0*.png;*.bmp\0", "PNG or BMP files to convert to RSB")) { FilesToRsb(f); Finish("PNG to RSB"); }
        } else if (id == ID_BMPDIR) {
            std::string d;
            if (PickFolder(d, "A Converted_to_PNG folder (or any folder of PNGs or BMPs): the RSBs go to Game_Ready_Textures")) { FolderToRsb(d); Finish("PNG to RSB"); }
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        UINT n = DragQueryFileA(d, 0xFFFFFFFF, nullptr, 0);
        s_ok = s_failed = s_copied = 0;
        for (UINT i = 0; i < n; i++) {
            char p[MAX_PATH * 2]; DragQueryFileA(d, i, p, sizeof p);
            std::string s = p, e = Ext(s);
            if (IsDir(s)) Log("Drop a folder on the buttons' folder choices instead: " + s);
            else if (e == ".rsb") FilesToPng({ s });
            else if (e == ".bmp" || e == ".png") FilesToRsb({ s });
        }
        DragFinish(d);
        Finish("Dropped files");
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static int RunCommandLine(int argc, char** argv) {
    bool toBmp = true, dirWay = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-tobmp" || a == "-topng") { toBmp = true; dirWay = true; continue; }
        if (a == "-torsb") { toBmp = false; dirWay = true; continue; }
        if (a == "-nobackup") continue;            // (an earlier option: originals are never changed)
        while (a.size() > 3 && (a.back() == '\\' || a.back() == '/')) a.pop_back();
        if (IsDir(a)) { if (dirWay ? toBmp : true) FolderToPng(a); else FolderToRsb(a); continue; }
        std::string e = Ext(a);
        if (e == ".rsb") FilesToPng({ a }); else if (e == ".bmp" || e == ".png") FilesToRsb({ a });
        else { printf("skipped %s (not .rsb, .png or .bmp)\n", a.c_str()); }
    }
    printf("%d converted, %d copied as they are, %d failed\n", s_ok, s_copied, s_failed);
    return s_failed ? 1 : 0;
}

int main(int argc, char** argv) {
    s_log = [](const std::string& s) { printf("%s\n", s.c_str()); };
    if (argc > 1) {
        // dropped on the program, or run from a command prompt
        AttachConsole(ATTACH_PARENT_PROCESS);
        freopen("CONOUT$", "w", stdout);
        int r = RunCommandLine(argc, argv);
        if (s_failed || GetConsoleWindow() == nullptr) {
            char b[200]; snprintf(b, sizeof b, "%d file(s) converted, %d failed.", s_ok, s_failed);
            MessageBoxA(nullptr, b, "TextureTool", s_failed ? MB_ICONWARNING : MB_ICONINFORMATION);
        }
        return r;
    }
    CoInitialize(nullptr);
    s_log = LogToBox;
    HINSTANCE hi = GetModuleHandleA(nullptr);
    WNDCLASSA wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = "ShermanTextureTool";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    RECT r = { 0, 0, 560, 400 }; DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    s_wnd = CreateWindowExA(WS_EX_ACCEPTFILES, wc.lpszClassName, "Sherman TextureTool " TOOL_VERSION, style, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, nullptr, nullptr, hi, nullptr);
    NONCLIENTMETRICSA ncm = {}; ncm.cbSize = sizeof ncm; SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    s_font = CreateFontIndirectA(&ncm.lfMessageFont);
    auto make = [&](const char* cls, const char* text, DWORD st, int x, int y, int w, int hh, int id) {
        HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | st, x, y, w, hh, s_wnd, (HMENU)(intptr_t)id, hi, nullptr);
        SendMessageA(c, WM_SETFONT, (WPARAM)s_font, TRUE);
        return c;
    };
    make("STATIC", "Turns the game's .RSB textures into PNGs you can edit or upscale, and turns your PNGs back "
                   "into .RSB files ready for the mods folder. Use the buttons, or drop files here.", 0, 16, 12, 528, 48, 0);
    make("BUTTON", "RSB files to PNG...", BS_PUSHBUTTON, 16, 70, 256, 28, ID_RSBFILES);
    make("BUTTON", "RSB folder to PNG...", BS_PUSHBUTTON, 288, 70, 256, 28, ID_RSBDIR);
    make("BUTTON", "PNG/BMP files to RSB...", BS_PUSHBUTTON, 16, 106, 256, 28, ID_BMPFILES);
    make("BUTTON", "PNG/BMP folder to RSB...", BS_PUSHBUTTON, 288, 106, 256, 28, ID_BMPDIR);
    s_logBox = make("EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16, 146, 528, 238, 0);
    ShowWindow(s_wnd, SW_SHOW);
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }
    return 0;
}
