// Sherman - pictures Sherman improves: smooth sky gradients (with SKY: DOME; the cloud sky's dome
// itself is in d3d.cpp and the renderer). [Debug] DumpTextures writes the game's textures out.
#include "common.h"
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include "platform.h"
#include "objects.h"
#include "renderer.h"
#include <math.h>
#include <algorithm>

std::string GameDir();

// [Debug] DumpTextures=1: every texture is written once to texdump\<hash>_<w>x<h>.bmp
static int s_dump = -1;
static std::map<uint32_t, bool> s_dumped;
static void Dump(const Surface* s, const std::vector<uint32_t>& px) {
    if (s_dump < 0) s_dump = plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "DumpTextures", 0);
    if (!s_dump || s_dumped.count(s->contentHash)) return;
    s_dumped[s->contentHash] = true;
    std::string dir = GameDir() + "texdump";
    { uint32_t err; plat::MakeDir(dir, err); }
    char name[64]; snprintf(name, sizeof name, "\\%08x_%dx%d%s.bmp", s->contentHash, s->w, s->h, s->fmt.aMask ? "_a" : "");
    FILE* f = plat::StdioOpen(dir + name, "wb");
    if (!f) return;
    BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {};
    ih.biSize = sizeof ih; ih.biWidth = s->w; ih.biHeight = -s->h; ih.biPlanes = 1; ih.biBitCount = 32;
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + (DWORD)px.size() * 4;
    fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
    for (uint32_t v : px) { uint32_t b = (v & 0xFF00FF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF); fwrite(&b, 4, 1, f); }
    fclose(f);
}

// ---------------------------------------------------------------- smooth sky gradients
// Some missions' skies are a colour gradient picture (dark blue overhead to a sunrise glow at
// the horizon) stored with 16-bit colour: 32 shades of red and blue, so the sky shows stripes
// (on the sky's few big triangles, in rings). Such a picture is recognised by its rows being
// one colour each, changing only a little from row to row, and is rebuilt with the steps
// smoothed out (each texel takes the average of its neighbours that are within two steps of
// it, so hills and other detail in the picture keep their edges).
// a 16-bit picture's fingerprint (FNV-1a over its rows)
static uint32_t PictureHash(const Surface* s) {
    uint32_t hsh = 2166136261u;
    for (int y = 0; y < s->h; y++) {
        const uint8_t* r = s->mem.data() + (size_t)y * s->pitch;
        for (int i = 0; i < s->w * 2; i++) hsh = (hsh ^ r[i]) * 16777619u;
    }
    return hsh;
}
static bool GradientPixels(const std::vector<uint32_t>& px, int w, int h);
static bool ModDecision(const Surface* s, bool& water, bool& gradient);
static bool IsGradient(const Surface* s, const std::vector<uint32_t>& px) {
    // only the game's textures (not screens, films or menus), square-ish powers of two
    if (!s->isTexture || s->fmt.aMask) return false;
    bool water, gradient;
    if (ModDecision(s, water, gradient)) return gradient;   // (a texture pack's picture: as its original)
    return GradientPixels(px, s->w, s->h);
}
// the test itself, on a picture's colours (red in the lowest byte)
static bool GradientPixels(const std::vector<uint32_t>& px, int w, int h) {
    if (w < 32 || h < 64 || w > 256 || h > 256 || (w & (w - 1)) || (h & (h - 1))) return false;
    std::vector<char> flat(h);
    std::vector<float> mean((size_t)h * 3);
    int flatRows = 0;
    for (int y = 0; y < h; y++) {
        int mn[3] = { 255, 255, 255 }, mx[3] = { 0, 0, 0 }; float sum[3] = { 0, 0, 0 };
        for (int x = 0; x < w; x++) {
            uint32_t p = px[(size_t)y * w + x];
            for (int c = 0; c < 3; c++) { int v = (p >> (8 * c)) & 255; mn[c] = std::min(mn[c], v); mx[c] = std::max(mx[c], v); sum[c] += v; }
        }
        flat[y] = mx[0] - mn[0] <= 16 && mx[1] - mn[1] <= 16 && mx[2] - mn[2] <= 16;
        flatRows += flat[y];
        for (int c = 0; c < 3; c++) mean[(size_t)y * 3 + c] = sum[c] / w;
    }
    // a gradient: most rows one colour each, many small steps from row to row adding up to a
    // large change
    int steps = 0; float travel = 0;
    for (int y = 1; y < h; y++) {
        if (!flat[y] || !flat[y - 1]) continue;
        float d = 0;
        for (int c = 0; c < 3; c++) d = std::max(d, fabsf(mean[(size_t)y * 3 + c] - mean[(size_t)(y - 1) * 3 + c]));
        if (d > 0.5f && d <= 12) { steps++; travel += d; }
    }
    return flatRows >= h * 6 / 10 && steps >= h / 4 && travel >= 64;
}
static void Deband(std::vector<uint32_t>& px, int w, int h) {
    std::vector<float> a((size_t)w * h * 3), b((size_t)w * h * 3);
    for (size_t i = 0; i < px.size(); i++) for (int c = 0; c < 3; c++) a[i * 3 + c] = (float)((px[i] >> (8 * c)) & 255);
    const float T = 17.0f;                                            // two steps of a 5-bit channel
    for (int pass = 0; pass < 3; pass++) {
        int R = std::max(2, h / 24) >> (pass == 2 ? 1 : 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float* me = &a[((size_t)y * w + x) * 3];
                float sum[3] = { 0, 0, 0 }; int n = 0;
                for (int dy = -R; dy <= R; dy++) {
                    int yy = y + dy; if (yy < 0 || yy >= h) continue;
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = (x + dx + w) % w;
                        const float* o = &a[((size_t)yy * w + xx) * 3];
                        if (fabsf(o[0] - me[0]) > T || fabsf(o[1] - me[1]) > T || fabsf(o[2] - me[2]) > T) continue;
                        for (int c = 0; c < 3; c++) sum[c] += o[c];
                        n++;
                    }
                }
                for (int c = 0; c < 3; c++) b[((size_t)y * w + x) * 3 + c] = sum[c] / n;
            }
        a.swap(b);
    }
    for (size_t i = 0; i < px.size(); i++) {
        uint32_t o = 0xFF000000u;
        for (int c = 0; c < 3; c++) { int v = (int)(a[i * 3 + c] + 0.5f); o |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << (8 * c); }
        px[i] = o;
    }
}

// ---------------------------------------------------------------- the textures
enum { ENH_NONE = 0, ENH_SKY = 2 };

// ---------------------------------------------------------------- water (WATER: SHADER)
// The missions' open water (lakes, rivers, the sea, pools) is a few textures, recognised by their
// own pixels (as the game's .RSB files hold them; the same in every language of Rainbow Six and
// Eagle Watch). A replacement picture (ALT. ASSETS) is not recognised and stays as it is.
struct WaterPicture { uint16_t w, h; uint32_t hash; };
static const WaterPicture kWaterPictures[] = {
    { 64, 64, 0x58cb9154 },   // m00 water.RSB              (training: the obstacle course)
    { 64, 64, 0x5a6a13db },   // m00 water2.RSB             (the obstacle course's muddy pool)
    { 64, 64, 0x7b9347f9 },   // m01 01_water_pool_1.RSB
    { 64, 64, 0xbb014b4b },   // m03 10_Turgid_Ocean_1.RSB
    { 64, 64, 0xb9c55e88 },   // m05 05_water1.RSB
    { 128, 128, 0xeba4142b }, // m06 06_water.RSB           (Blue Sky: the reservoir)
    { 32, 32, 0xa9a53def },   // m09 09_water_pool_1.RSB    (Red Wolf: the fountain's basin)
    { 32, 32, 0x5081adaa },   // m09 sp_marble_water_1.RSB  (Red Wolf: the fountain's water, its 4 frames)
    { 32, 32, 0xf9c9ded5 },   // m09 sp_marble_water_2.RSB
    { 32, 32, 0x654d577d },   // m09 sp_marble_water_3.RSB
    { 32, 32, 0xf7b554c5 },   // m09 sp_marble_water_4.RSB
    { 64, 64, 0x9ef0aa2f },   // m10 10_Turgid_Ocean_1.RSB
    { 64, 64, 0x632084d5 },   // m11 11_water_creek.RSB
    { 64, 64, 0x424f74d8 },   // m14 13_water_amazonBMP.RSB
    { 64, 64, 0x120bc5b2 },   // m16 16_water.RSB
    { 32, 32, 0x80b36794 },   // mp04 water_creek.RSB       (Eagle Watch)
    { 8, 8, 0x7ee84c45 },     // mp05 water_color_01.RSB    (Eagle Watch)
};
static bool IsWater(const Surface* s) {
    if (!s->isTexture || s->fmt.bpp != 16 || s->fmt.aMask) return false;
    bool water, gradient;
    if (ModDecision(s, water, gradient)) return water;      // (a texture pack's picture: as its original)
    bool sized = false;                          // (only pictures of a water picture's size are looked at)
    for (auto& k : kWaterPictures) if (k.w == s->w && k.h == s->h) { sized = true; break; }
    if (!sized) return false;
    uint32_t hsh = PictureHash(s);
    for (auto& k : kWaterPictures) if (k.w == s->w && k.h == s->h && k.hash == hsh) return true;
    return false;
}

void TextureUploaded(Surface* s, const std::vector<uint32_t>& px) {
    Dump(s, px);
    bool water = s->mem.size() >= (size_t)s->pitch * s->h && IsWater(s);
    if (water && !s->isWater) Log("water: water picture (%dx%d, %08x) found", s->w, s->h, PictureHash(s));
    s->isWater = water;
    s->enhKind = ENH_NONE;
    if (IsGradient(s, px)) {
        std::vector<uint32_t> d = px; Deband(d, s->w, s->h);
        if ((!s->enh.tex || s->enh.w != s->w || s->enh.h != s->h) && !g_rend.CreateTex(s->enh, s->w, s->h, false)) return;
        g_rend.Upload(s->enh, d.data(), s->w);
        s->enhKind = ENH_SKY;
        Log("sky: gradient picture %08x (%dx%d) smoothed", s->contentHash, s->w, s->h);
    }
}

GpuTex* EnhancedTexture(Surface* s) {
    if (!g_cfg.skyDome || s->enhKind == ENH_NONE || !s->enh.tex) return nullptr;
    return &s->enh;
}

// ------------------------------------------------------------------ texture packs (ALT. ASSETS)
// A texture pack's picture is treated exactly as the game's own picture it replaces: water if
// that is water, smoothed if that is a gradient, whatever its size or look. Sherman sees the
// pictures the game uploads, not the files they came from, so when the game opens a texture
// file that is read from the mods folder (missionpack.cpp), the replacement's fingerprint is
// noted with the decisions made on the original file (in the game's data folder); the
// uploaded picture is then known by its fingerprint. Anyone's texture pack works this way, at
// any scale, with nothing for its maker to do.
namespace {
struct ModPicture { bool water, gradient; };
std::mutex s_modMx;
std::unordered_map<uint64_t, ModPicture> s_modPictures;        // (w, h, fingerprint) of the replacement
std::unordered_set<std::string> s_modNoted;                     // (the replacement files seen)
uint64_t ModKey(int w, int h, uint32_t hash) { return ((uint64_t)(uint16_t)w << 48) | ((uint64_t)(uint16_t)h << 32) | hash; }

// a texture file (.RSB): its size, its format's bits per channel and its 16-bit pixels
bool ReadRsb(const std::string& path, int& w, int& h, uint32_t bits[4], std::vector<uint16_t>& pix) {
    uint32_t err = 0;
    plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, err);
    if (!f) return false;
    uint64_t size = 0; uint32_t got = 0;
    std::vector<uint8_t> d;
    bool ok = plat::FileSize(f, size) && size >= 32 && size < (256u << 20);
    if (ok) { d.resize((size_t)size); ok = plat::FileRead(f, d.data(), (uint32_t)size, got) && got == size; }
    plat::FileClose(f);
    if (!ok) return false;
    uint32_t hd[4]; memcpy(hd, d.data(), 16);
    w = (int)hd[1]; h = (int)hd[2];
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    size_t o = 16 + (hd[3] ? 1024 + (size_t)w * h : 0);
    if (o + 16 + (size_t)w * h * 2 > d.size()) return false;
    memcpy(bits, d.data() + o, 16); o += 16;
    pix.resize((size_t)w * h);
    memcpy(pix.data(), d.data() + o, pix.size() * 2);
    return true;
}
uint32_t PixelsHash(const std::vector<uint16_t>& pix) {
    uint32_t hsh = 2166136261u;
    const uint8_t* b = (const uint8_t*)pix.data();
    for (size_t i = 0; i < pix.size() * 2; i++) hsh = (hsh ^ b[i]) * 16777619u;
    return hsh;
}
inline uint32_t Expand8(uint32_t v, int bits) {          // (as the upload's colours: bits repeated)
    uint32_t r = v << (8 - bits); for (int f = bits; f < 8; f += bits) r |= r >> bits; return r & 255;
}
}  // namespace

void NoteModTexture(const std::string& modPath, const std::string& origPath) {
    {
        std::lock_guard<std::mutex> g(s_modMx);
        if (!s_modNoted.insert(modPath).second) return;
    }
    int mw, mh, ow, oh; uint32_t mb[4], ob[4];
    std::vector<uint16_t> mp, op;
    if (!ReadRsb(modPath, mw, mh, mb, mp)) return;
    ModPicture d = { false, false };
    if (ReadRsb(origPath, ow, oh, ob, op)) {
        uint32_t oh32 = PixelsHash(op);
        for (auto& k : kWaterPictures) if (k.w == ow && k.h == oh && k.hash == oh32) d.water = true;
        if (ob[0] == 5 && ob[1] == 6 && ob[2] == 5 && ob[3] == 0) {
            std::vector<uint32_t> px(op.size());
            for (size_t i = 0; i < op.size(); i++) {
                uint16_t v = op[i];
                px[i] = Expand8(v >> 11, 5) | (Expand8((v >> 5) & 63, 6) << 8) | (Expand8(v & 31, 5) << 16) | 0xff000000u;
            }
            d.gradient = GradientPixels(px, ow, oh);
        }
    }
    std::lock_guard<std::mutex> g(s_modMx);
    s_modPictures[ModKey(mw, mh, PixelsHash(mp))] = d;
    if (d.water || d.gradient) Log("mods: %s is %s, as its original", modPath.c_str(), d.water ? "water" : "a gradient");
}

// the decisions for a texture pack's picture (false: not one)
static bool ModDecision(const Surface* s, bool& water, bool& gradient) {
    if (s->fmt.bpp != 16 || s->mem.size() < (size_t)s->pitch * s->h) return false;
    {
        std::lock_guard<std::mutex> g(s_modMx);
        if (s_modPictures.empty()) return false;
    }
    uint32_t hsh = PictureHash(s);
    std::lock_guard<std::mutex> g(s_modMx);
    auto it = s_modPictures.find(ModKey(s->w, s->h, hsh));
    if (it == s_modPictures.end()) return false;
    water = it->second.water; gradient = it->second.gradient;
    return true;
}
