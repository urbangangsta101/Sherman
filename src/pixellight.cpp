// Sherman - PIXEL LIGHTING ([Display] PixelLighting; the ADVANCED page, the in-game advanced menu (F9)):
//   1 LIGHT SOURCES: the light of the maps' lamps and windows worked out for every pixel of the
//     building; 2 ALL LIGHTS: also the lights the maps put in rooms for ambience; 0 off
//
// The game draws all its scenery and characters with world-space vertices that it has lit itself
// (D3DLVERTEX: the colour at each corner, the "baked" light), and a world matrix (the identity
// for the building itself). Each mission's map file (data\map\mXX\*.map) lists the lights its
// corner colours were made from (LightList: position, colour, range). For the building's own
// triangles, the lights that reach a draw are given to the shader with each triangle's own
// normal; it works out their light at the corners and at each pixel, and scales the game's colour
// by the ratio (pixel / corners): where the game's light matches its corners nothing changes,
// and a light in the middle of a big wall or floor makes a pool that the corners alone could not.
#include "common.h"
#include "platform.h"
#include "objects.h"
#include "renderer.h"
#include <math.h>
#include <string.h>
#include <algorithm>
#include <mutex>

// ------------------------------------------------------------------ the map's lights
namespace {
struct MapLight { float pos[3]; float col[3]; float range; bool lamp; };   // (lamp: at a lamp's geometry, see LampBoxes)
std::vector<MapLight> s_lights;
std::string s_lightsMap, s_mapPath;            // (the map the lights are from; the map the game opened last)
std::mutex s_mapMx;                            // (the game opens its files on its loading thread)

bool Rd(const std::vector<uint8_t>& d, size_t& o, void* out, size_t n) { if (o + n > d.size()) return false; memcpy(out, d.data() + o, n); o += n; return true; }
bool RdU(const std::vector<uint8_t>& d, size_t& o, uint32_t& v) { return Rd(d, o, &v, 4); }
bool RdStr(const std::vector<uint8_t>& d, size_t& o, std::string& out) {   // u32 length (with its 0), the text
    uint32_t n; if (!RdU(d, o, n) || n == 0 || n > 4096 || o + n > d.size()) return false;
    out.assign((const char*)d.data() + o, n - 1); o += n; return true;
}

// ------------------------------------------------------------------ the light sources
// Not every light of a map has a source: many were put in the corners of rooms only to light
// them (for ambience), with nothing there that gives light. A light is a source's (a lamp's, a
// window's) when the map's geometry of one lies within 64 units of it: a named object of a lamp
// ("staticlamp...", "staticdesklamp...") or faces with a lamp's or a window's material ("lamp
// shade", "chandelier", "bath light", "lantern", "light bulb", "curtain window", "window
// panes"..., by its name or its texture's; not the windows painted on buildings' outer walls).
// (In Steel Wind the lamps' and windows' own lights are within 50 units of them, the other lights
// 70 and more.)
bool LampWord(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    for (const char* w : { "lamp", "chandel", "sconce", "bulb", "lantern", "fixture", "lmpshd", "lightpole", "lightpost", "light_glass", "bathlight" })
        if (s.find(w) != std::string::npos) return true;
    for (size_t p = s.find("light"); p != std::string::npos; p = s.find("light", p + 1)) {   // "light" as a word ("lights", "light2"; not "lightwood")
        bool before = p == 0 || s[p - 1] == ' ' || s[p - 1] == '_';
        size_t q = p + 5; if (q < s.size() && s[q] == 's') q++;
        bool after = q == s.size() || s[q] == ' ' || s[q] == '_' || (s[q] >= '0' && s[q] <= '9');
        if (before && after) return true;
    }
    return false;
}
std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
bool WindowWord(const std::string& s0) {
    std::string s = Lower(s0);
    return s.find("window") != std::string::npos || s.find("wndw") != std::string::npos || s.find("skylight") != std::string::npos;
}
bool OuterWall(const std::string& s0) {           // (windows painted on a building's outer wall)
    std::string s = Lower(s0);
    return s.find("extwall") != std::string::npos || s.compare(0, 8, "building") == 0;
}
struct Box { float lo[3], hi[3]; };
// MaterialList: u32 count; each: u32 size (of what follows), u32, "Version", u32, its name, its texture, ...
std::vector<char> LampMaterials(const std::vector<uint8_t>& d) {
    std::vector<char> out;
    static const char kTag[] = "MaterialList";
    auto it = std::search(d.begin(), d.end(), kTag, kTag + sizeof kTag);
    if (it == d.end()) return out;
    size_t o = (size_t)(it - d.begin()) + sizeof kTag;
    uint32_t n = 0;
    if (!RdU(d, o, n) || n > 65536) return out;
    for (uint32_t k = 0; k < n; k++) {
        size_t start = o; uint32_t sz, id, ver;
        std::string vs, name, tex;
        if (!RdU(d, o, sz) || start + 4 + sz > d.size() || !RdU(d, o, id) || !RdStr(d, o, vs) || !RdU(d, o, ver) || !RdStr(d, o, name) || !RdStr(d, o, tex)) break;
        size_t dot = tex.rfind('.');
        std::string t = dot == std::string::npos ? tex : tex.substr(0, dot);
        bool lamp = LampWord(name) || LampWord(t);
        bool window = (WindowWord(name) || WindowWord(t)) && !OuterWall(name) && !OuterWall(t);
        out.push_back(lamp || window);
        o = start + 4 + sz;
    }
    return out;
}
// GeometryList: u32 count; each: u32 size, u32, "Version", u32, a name, 8 bytes, the vertices (u32
// count, x y z), their parameters (u32 count, 36 bytes each), the faces (u32 count, 44 bytes
// each: 3 vertex indices, 3 parameter indices, a plane, the material), then the named objects
// (a name, u32 0, u32 count, their face indices) to its end
std::vector<Box> LampBoxes(const std::vector<uint8_t>& d, const std::vector<char>& lampMat) {
    std::vector<Box> out;
    static const char kTag[] = "GeometryList";
    auto it = std::search(d.begin(), d.end(), kTag, kTag + sizeof kTag);
    if (it == d.end()) return out;
    size_t o = (size_t)(it - d.begin()) + sizeof kTag;
    uint32_t n = 0;
    if (!RdU(d, o, n) || n > 65536) return out;
    struct Face { uint32_t v[3], p[3]; float pl[4]; uint32_t mat; };
    static_assert(sizeof(Face) == 44, "face");
    for (uint32_t c = 0; c < n; c++) {
        size_t start = o; uint32_t sz, id, ver, nv, np, nf;
        std::string vs, name;
        if (!RdU(d, o, sz) || start + 4 + sz > d.size() || !RdU(d, o, id) || !RdStr(d, o, vs) || !RdU(d, o, ver) || !RdStr(d, o, name)) break;
        const size_t end = start + 4 + sz;
        o += 8;
        if (!RdU(d, o, nv) || o + (size_t)nv * 12 > end) break;
        std::vector<float> V((size_t)nv * 3); Rd(d, o, V.data(), V.size() * 4);
        if (!RdU(d, o, np) || o + (size_t)np * 36 > end) break;
        o += (size_t)np * 36;
        if (!RdU(d, o, nf) || o + (size_t)nf * 44 > end) break;
        std::vector<Face> F(nf); Rd(d, o, F.data(), F.size() * 44);
        bool bad = false;
        for (auto& f : F) for (int k = 0; k < 3; k++) if (f.v[k] >= nv) bad = true;
        if (bad) { o = end; continue; }
        std::vector<char> lamp(nf, 0);
        for (uint32_t i = 0; i < nf; i++) if (F[i].mat < lampMat.size() && lampMat[F[i].mat]) lamp[i] = 1;
        // the named objects (found as: a name, 0, a count of face indices that are all faces of this geometry)
        for (size_t p = o; p + 12 < end;) {
            uint32_t l; memcpy(&l, d.data() + p, 4);
            bool named = false;
            if (l >= 3 && l < 64 && p + 4 + l + 8 <= end && d[p + 4 + l - 1] == 0) {
                named = true;
                for (uint32_t i = 0; i + 1 < l && named; i++) named = d[p + 4 + i] >= 32 && d[p + 4 + i] < 127;
            }
            if (named) {
                std::string nm((const char*)d.data() + p + 4, l - 1);
                size_t q = p + 4 + l; uint32_t z, cnt;
                memcpy(&z, d.data() + q, 4); memcpy(&cnt, d.data() + q + 4, 4);
                if (z == 0 && cnt > 0 && cnt <= nf && q + 8 + (size_t)cnt * 4 <= end) {
                    const uint8_t* ix = d.data() + q + 8;
                    bool all = true;
                    for (uint32_t i = 0; i < cnt && all; i++) { uint32_t f; memcpy(&f, ix + i * 4, 4); all = f < nf; }
                    if (all) {
                        std::string low = nm; for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
                        bool lampObj = low.find("lamp") != std::string::npos || low.find("light") != std::string::npos ||
                                       low.find("chandel") != std::string::npos || low.find("sconce") != std::string::npos;
                        if (lampObj) for (uint32_t i = 0; i < cnt; i++) { uint32_t f; memcpy(&f, ix + i * 4, 4); lamp[f] = 1; }
                        p = q + 8 + (size_t)cnt * 4;
                        continue;
                    }
                }
            }
            p++;
        }
        for (uint32_t i = 0; i < nf; i++) {
            if (!lamp[i]) continue;
            Box b;
            for (int j = 0; j < 3; j++) {
                float a = V[F[i].v[0] * 3 + j], bb = V[F[i].v[1] * 3 + j], cc = V[F[i].v[2] * 3 + j];
                b.lo[j] = std::min(a, std::min(bb, cc)); b.hi[j] = std::max(a, std::max(bb, cc));
            }
            out.push_back(b);
        }
        o = end;
    }
    return out;
}
}  // namespace

// a map file the game opens (missionpack.cpp): its LightList read. Each light: u32 size (of what
// follows), u32 id, a string (u32 length, "Version\0"), u32 version, a string (its name), u32,
// a 3x3 orientation, the position (3 floats), the colour (3 u32, 0-255), 5 floats (attenuation
// 0-2, a cone angle, the range) and a byte (its kind).
static void LoadLights() {
    std::string path;
    { std::lock_guard<std::mutex> g(s_mapMx); path = s_mapPath; }
    if (path.empty() || path == s_lightsMap) return;
    s_lightsMap = path;                                  // (once, read or not)
    s_lights.clear();
    std::vector<uint8_t> d;
    uint32_t err = 0;
    plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, err);
    if (!f) return;
    uint64_t size = 0; uint32_t got = 0;
    bool ok = plat::FileSize(f, size) && size > 64 && size < (64u << 20);
    if (ok) { d.resize((size_t)size); ok = plat::FileRead(f, d.data(), (uint32_t)size, got) && got == size; }
    plat::FileClose(f);
    if (!ok) return;
    static const char kTag[] = "LightList";
    auto it = std::search(d.begin(), d.end(), kTag, kTag + sizeof kTag);   // (with its 0)
    if (it == d.end()) { Log("pixel lighting: no LightList in %s", path.c_str()); return; }
    size_t o = (size_t)(it - d.begin()) + sizeof kTag;
    uint32_t n = 0;
    if (!RdU(d, o, n) || n > 4096) return;
    std::vector<MapLight> lights;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t sz, id, len, ver, x0, col[3]; float m[9], pos[3], fl[5]; uint8_t kind;
        size_t start = o;
        if (!RdU(d, o, sz) || start + 4 + sz > d.size()) break;
        if (!RdU(d, o, id) || !RdU(d, o, len)) break;
        o += len;                                                  // "Version"
        if (!RdU(d, o, ver) || !RdU(d, o, len)) break;
        o += len;                                                  // the light's name
        if (!RdU(d, o, x0) || !Rd(d, o, m, 36) || !Rd(d, o, pos, 12) || !Rd(d, o, col, 12) || !Rd(d, o, fl, 20) || !Rd(d, o, &kind, 1)) break;
        o = start + 4 + sz;
        MapLight L;
        for (int c = 0; c < 3; c++) { L.pos[c] = pos[c]; L.col[c] = std::min(col[c], 255u) / 255.0f; }
        L.range = fl[4];
        if (!(L.range > 1 && L.range < 1e6f) || !(fabsf(pos[0]) < 1e7f && fabsf(pos[1]) < 1e7f && fabsf(pos[2]) < 1e7f)) continue;
        lights.push_back(L);
    }
    // which are lamps'
    std::vector<Box> boxes = LampBoxes(d, LampMaterials(d));
    int lamps = 0;
    for (auto& L : lights) {
        L.lamp = false;
        for (const Box& b : boxes) {
            float d2 = 0;
            for (int j = 0; j < 3; j++) { float e = std::max(std::max(b.lo[j] - L.pos[j], 0.0f), L.pos[j] - b.hi[j]); d2 += e * e; }
            if (d2 <= 64.0f * 64.0f) { L.lamp = true; break; }
        }
        lamps += L.lamp;
    }
    s_lights.swap(lights);
    Log("pixel lighting: %u lights read from %s, %d of them at lamps or windows (%u faces of those)", (unsigned)s_lights.size(), path.c_str(), lamps, (unsigned)boxes.size());
}
void ExpNoteMap(const std::string& path) {
    std::lock_guard<std::mutex> g(s_mapMx);
    s_mapPath = path;                                    // (read on the drawing thread when wanted)
}

// ------------------------------------------------------------------ helpers
namespace {
void MatMul(const float* a, const float* b, float* out) {       // row-major 4x4: out = a * b
    float r[16];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
        r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(out, r, sizeof r);
}
void Xform(const float* m, const float* p, float* out) {        // a point (row vector) times m
    float r[3];
    for (int j = 0; j < 3; j++) r[j] = p[0] * m[j] + p[1] * m[4 + j] + p[2] * m[8 + j] + m[12 + j];
    memcpy(out, r, sizeof r);
}
bool IsIdentity(const float* m) {
    for (int i = 0; i < 16; i++) if (fabsf(m[i] - ((i % 5) == 0 ? 1.0f : 0.0f)) > 1e-5f) return false;
    return true;
}
// a triangle's (unnormalised) normal
void Normal(const float* a, const float* b, const float* c, float* n) {
    float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    n[0] = e1[1] * e2[2] - e1[2] * e2[1]; n[1] = e1[2] * e2[0] - e1[0] * e2[2]; n[2] = e1[0] * e2[1] - e1[1] * e2[0];
}
// the vertex indices of a draw's triangles (a list, or a strip), as a list
void Triangles(gpu::Topology topo, UINT nv, const uint16_t* idx, UINT ni, std::vector<uint32_t>& out) {
    out.clear();
    UINT n = idx ? ni : nv;
    auto at = [&](UINT i) { return idx ? (uint32_t)idx[i] : (uint32_t)i; };
    if (topo == gpu::Topology::Triangles) { for (UINT i = 0; i + 2 < n; i += 3) { out.push_back(at(i)); out.push_back(at(i + 1)); out.push_back(at(i + 2)); } }
    else if (topo == gpu::Topology::TriangleStrip) {
        for (UINT i = 0; i + 2 < n; i++) {
            if (i & 1) { out.push_back(at(i + 1)); out.push_back(at(i)); out.push_back(at(i + 2)); }
            else { out.push_back(at(i)); out.push_back(at(i + 1)); out.push_back(at(i + 2)); }
        }
    }
    for (uint32_t v : out) if (v >= nv) { out.clear(); return; }
}
}  // namespace

// ------------------------------------------------------------------ per-pixel lighting
namespace {
std::vector<UVert> s_expanded;
std::vector<uint32_t> s_tris;
// the lights reaching a draw's box (up to 8, the nearest first), into st (view space)
int PickLights(RState& st, const float* view, const float* lo, const float* hi) {
    struct Near { float d; int i; } cand[64]; int nn = 0;
    float c[3] = { (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f };
    for (int i = 0; i < (int)s_lights.size(); i++) {
        const MapLight& L = s_lights[i];
        if (g_cfg.pixelLighting == 1 && !L.lamp) continue;              // LIGHT SOURCES: only the lamps' and windows' lights
        float d2 = 0;
        for (int k = 0; k < 3; k++) { float e = L.pos[k] < lo[k] ? lo[k] - L.pos[k] : L.pos[k] > hi[k] ? L.pos[k] - hi[k] : 0; d2 += e * e; }
        if (d2 >= L.range * L.range) continue;
        float dc = 0; for (int k = 0; k < 3; k++) dc += (L.pos[k] - c[k]) * (L.pos[k] - c[k]);
        if (nn < 64) cand[nn++] = { dc, i };
    }
    std::sort(cand, cand + nn, [](const Near& a, const Near& b) { return a.d < b.d; });
    int n = std::min(nn, 8);
    for (int k = 0; k < n; k++) {
        const MapLight& L = s_lights[cand[k].i];
        GpuLight& g = st.lights[k];
        memset(&g, 0, sizeof g);
        Xform(view, L.pos, g.pos); g.pos[3] = 1;
        g.diffuse[0] = L.col[0]; g.diffuse[1] = L.col[1]; g.diffuse[2] = L.col[2]; g.diffuse[3] = 1;
        g.dir[3] = L.range;
    }
    st.numLights = n;
    return n;
}
bool PixelLit(RState& st, gpu::Topology topo, const UVert* v, UINT nv, const uint16_t* idx, UINT ni, const float* world, const float* view) {
    { bool changed; { std::lock_guard<std::mutex> g(s_mapMx); changed = s_lightsMap != s_mapPath; } if (changed) LoadLights(); }
    if (s_lights.empty() || !IsIdentity(world) || st.vtype != 1) return false;
    Triangles(topo, nv, idx, ni, s_tris);
    if (s_tris.empty()) return false;
    float lo[3] = { v[0].x, v[0].y, v[0].z }, hi[3] = { v[0].x, v[0].y, v[0].z };
    for (UINT i = 1; i < nv; i++) {
        const float p[3] = { v[i].x, v[i].y, v[i].z };
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
    }
    if (!PickLights(st, view, lo, hi)) return false;
    // each triangle its own corners, with its normal
    s_expanded.resize(s_tris.size());
    for (size_t t = 0; t + 2 < s_tris.size(); t += 3) {
        const UVert &a = v[s_tris[t]], &b = v[s_tris[t + 1]], &c = v[s_tris[t + 2]];
        const float pa[3] = { a.x, a.y, a.z }, pb[3] = { b.x, b.y, b.z }, pc[3] = { c.x, c.y, c.z };
        float n[3]; Normal(pa, pb, pc, n);
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 0) { n[0] /= l; n[1] /= l; n[2] /= l; } else { n[0] = 0; n[1] = 1; n[2] = 0; }
        for (int k = 0; k < 3; k++) {
            UVert& o = s_expanded[t + k];
            o = v[s_tris[t + k]];
            o.nx = n[0]; o.ny = n[1]; o.nz = n[2];
        }
    }
    st.pixelLight = true;
    g_rend.Draw(st, gpu::Topology::Triangles, s_expanded.data(), (UINT)s_expanded.size(), nullptr, 0);
    st.pixelLight = false;
    return true;
}
}  // namespace

// A draw of the mission's 3D view (pre-lit vertices, into the scene's target, bound already):
// drawn here (true) or left to the caller (false).
bool ExpSceneDraw(RState& st, gpu::Topology topo, const UVert* v, UINT nv, const uint16_t* idx, UINT ni,
                  const float* world, const float* view) {
    return g_cfg.pixelLighting && PixelLit(st, topo, v, nv, idx, ni, world, view);
}
