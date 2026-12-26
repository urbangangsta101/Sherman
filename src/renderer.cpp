// Sherman - the renderer: the game's Direct3D 5 drawing and DirectDraw pictures (d3d.cpp,
// ddraw.cpp) drawn on today's graphics cards, and the frame put together on the screen (the
// widescreen 3D view, the HUD, Sherman's menus, films). What it draws goes to the graphics card
// through gpu.h (Direct3D 11: gpu_d3d11.cpp).
#include <algorithm>
#include "renderer.h"
#include "platform.h"
#include <math.h>

Renderer g_rend;
static void ClientRectOf(HWND h, RECT& r) {
    int32_t q[4];
    if (plat::WindowClientRect(h, q)) { r.left = q[0]; r.top = q[1]; r.right = q[2]; r.bottom = q[3]; }
}
FrameCounters g_cnt;

void GpuTex::Release() {
    gpu::TexDestroy(mipTex); mipTex = nullptr; mipVersion = 0;
    gpu::TexDestroy(tex); tex = nullptr; w = h = 0;
}
void GpuDepth::Release() { gpu::DepthDestroy(d); d = nullptr; w = h = 0; samples = 1; }

// The constants of the drawing programs (the shaders' CB and QCB).
struct CBDraw {
    float wv[16];
    float proj[16];
    float clip[4];
    float clipZ[4];
    float rt[4];
    float tl[4];
    int   mode[4];
    float alpha[4];
    float fogColor[4];
    int   fog[4];
    float ambient[4];
    float matD[4], matA[4], matS[4], matE[4];
    float matPow[4];
    GpuLight lights[8];
    float water[24];
};
static_assert(sizeof(CBDraw) % 16 == 0, "cbuffer size");

struct CBQuad {
    float dst[4];
    float src[4];
    float color[4];
    int   flags[4];
};

bool Renderer::Init(HWND hwnd) {
    if (gpu::Ready()) return true;
    m_hwnd = hwnd;
    std::string name;
    if (!gpu::Init(hwnd, name)) return false;
    Log("GPU: %s", name.c_str());
    m_swapW = m_swapH = 0;
    EnsureSwapchain();
    return true;
}

void Renderer::EnsureSwapchain() {
    RECT rc = {}; ClientRectOf(m_hwnd, rc);
    int w = rc.right > 0 ? rc.right : 1, h = rc.bottom > 0 ? rc.bottom : 1;
    if (w == m_swapW && h == m_swapH && m_screenOk) return;
    m_boundRT = nullptr; m_boundDS = nullptr;
    m_screenOk = gpu::ScreenResize(w, h);
    m_swapW = w; m_swapH = h;
    Log("swap chain %dx%d", w, h);
}

bool Renderer::CreateTex(GpuTex& t, int w, int h, bool renderTarget) {
    t.Release();
    g_cnt.creates++; g_cnt.createPixels += (long)w * h;
    t.tex = gpu::TexCreate(w, h, renderTarget);
    if (!t.tex) return false;
    t.w = w > 0 ? w : 1; t.h = h > 0 ? h : 1; t.renderTarget = renderTarget;
    return true;
}

bool Renderer::CreateDepth(GpuDepth& d, int w, int h, int samples, bool readable) {
    d.Release();
    d.d = gpu::DepthCreate(w, h, samples, readable);
    if (!d.d) return false;
    d.samples = samples > 1 ? samples : 1; d.w = w; d.h = h;
    return true;
}

void Renderer::Upload(GpuTex& t, const uint32_t* rgba, int pitchPixels) {
    if (!t.tex) return;
    m_statUploads++; g_cnt.uploadPixels += (long)t.w * t.h;
    t.version++;
    gpu::TexUpload(t.tex, rgba, pitchPixels);
}

bool Renderer::Readback(GpuTex& t, std::vector<uint32_t>& out) {
    if (!t.tex) return false;
    m_statReadbacks++;
    return gpu::TexRead(t.tex, 0, 0, t.w, t.h, out);
}

bool Renderer::ReadbackRect(GpuTex& t, const RECT& r, std::vector<uint32_t>& out) {
    if (!t.tex) return false;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return false;
    m_statReadbacks++;
    return gpu::TexRead(t.tex, r.left, r.top, w, h, out);
}

void Renderer::ClearDepth(GpuDepth* d, float z) { if (d && d->d) gpu::ClearDepth(d->d, z); }

// ------------------------------------------------------------------ the game's states
static gpu::Factor MapBlend(DWORD b) {
    switch (b) {
    case D3DBLEND_ZERO: return gpu::Factor::Zero;
    case D3DBLEND_ONE: return gpu::Factor::One;
    case D3DBLEND_SRCCOLOR: return gpu::Factor::SrcColor;
    case D3DBLEND_INVSRCCOLOR: return gpu::Factor::InvSrcColor;
    case D3DBLEND_SRCALPHA: return gpu::Factor::SrcAlpha;
    case D3DBLEND_INVSRCALPHA: return gpu::Factor::InvSrcAlpha;
    case D3DBLEND_DESTALPHA: return gpu::Factor::DestAlpha;
    case D3DBLEND_INVDESTALPHA: return gpu::Factor::InvDestAlpha;
    case D3DBLEND_DESTCOLOR: return gpu::Factor::DestColor;
    case D3DBLEND_INVDESTCOLOR: return gpu::Factor::InvDestColor;
    case D3DBLEND_SRCALPHASAT: return gpu::Factor::SrcAlphaSat;
    case D3DBLEND_BOTHSRCALPHA: return gpu::Factor::SrcAlpha;
    case D3DBLEND_BOTHINVSRCALPHA: return gpu::Factor::InvSrcAlpha;
    }
    return gpu::Factor::One;
}
static gpu::Blend GameBlend(const RState& st) {
    gpu::Blend b; b.mode = gpu::Blend::Game; b.enable = st.blendEnable;
    DWORD src = st.srcBlend, dst = st.dstBlend;
    // D3D5 "both" modes set the destination factor too
    if (src == D3DBLEND_BOTHSRCALPHA) dst = D3DBLEND_INVSRCALPHA;
    if (src == D3DBLEND_BOTHINVSRCALPHA) dst = D3DBLEND_SRCALPHA;
    b.src = MapBlend(src); b.dst = MapBlend(dst);
    return b;
}
static gpu::Cmp MapCmp(DWORD f) {
    switch (f) {
    case D3DCMP_NEVER: return gpu::Cmp::Never;
    case D3DCMP_LESS: return gpu::Cmp::Less;
    case D3DCMP_EQUAL: return gpu::Cmp::Equal;
    case D3DCMP_LESSEQUAL: return gpu::Cmp::LessEqual;
    case D3DCMP_GREATER: return gpu::Cmp::Greater;
    case D3DCMP_NOTEQUAL: return gpu::Cmp::NotEqual;
    case D3DCMP_GREATEREQUAL: return gpu::Cmp::GreaterEqual;
    case D3DCMP_ALWAYS: return gpu::Cmp::Always;
    }
    return gpu::Cmp::LessEqual;
}
static gpu::DepthTest DepthOf(bool enable, bool write, DWORD func) {
    gpu::DepthTest d; d.test = enable; d.write = write; d.func = MapCmp(func);
    return d;
}
static gpu::Raster RasterOf(DWORD cull, DWORD fill, float bias) {
    gpu::Raster r;
    // D3D5: CULL_CCW removes counter-clockwise triangles (the default): with clockwise as the
    // front, that is the back
    r.cull = cull == D3DCULL_NONE ? gpu::Cull::None : (cull == D3DCULL_CW ? gpu::Cull::Front : gpu::Cull::Back);
    r.wireframe = fill == D3DFILL_WIREFRAME;
    r.bias = (int)bias * -16;                    // D3D5 ZBIAS 0..16, bigger = closer
    return r;
}
static gpu::Address MapAddr(DWORD a) {
    switch (a) {
    case D3DTADDRESS_MIRROR: return gpu::Address::Mirror;
    case D3DTADDRESS_CLAMP: return gpu::Address::Clamp;
    case D3DTADDRESS_BORDER: return gpu::Address::Border;
    }
    return gpu::Address::Wrap;
}
static gpu::Sampler SamplerOf(bool linear, DWORD u, DWORD v, int aniso = -1) {
    gpu::Sampler s; s.linear = linear; s.u = MapAddr(u); s.v = MapAddr(v); s.aniso = aniso;
    return s;
}
static gpu::Viewport FullView(int w, int h) { return gpu::Viewport{ 0, 0, (float)w, (float)h, 0, 1 }; }
static gpu::Rect FullRect(int w, int h) { return gpu::Rect{ 0, 0, w, h }; }

// A mipmapped copy of a game texture, made when it is first drawn in 3D and again whenever
// the texture changes. The game's own textures have no usable mipmaps, so without these
// distant surfaces shimmer and anisotropic filtering would have nothing to work with.
gpu::Tex* Renderer::MipView(GpuTex* t) {
    if (!t || !t->tex || t->renderTarget || t->w < 4 || t->h < 4) return t ? t->tex : nullptr;
    if (t->mipTex && t->mipVersion == t->version) return t->mipTex;
    gpu::Tex* m = gpu::TexMipmapped(t->tex, t->mipTex);
    if (!m) return t->tex;
    t->mipTex = m;
    t->mipVersion = t->version;
    return m;
}

// ------------------------------------------------------------------ drawing
void Renderer::BindTarget(GpuTex* rt, GpuDepth* ds) {
    if (rt == &m_scene) m_sceneDirty = true;
    if (rt == m_boundRT && ds == m_boundDS) return;
    gpu::SetTarget(rt ? rt->tex : nullptr, ds && rt && ds->w == rt->w && ds->h == rt->h ? ds->d : nullptr);
    m_boundRT = rt; m_boundDS = ds;
}

static void ColorToFloat(uint32_t argb, float* out) {
    out[0] = ((argb >> 16) & 0xFF) / 255.0f;
    out[1] = ((argb >> 8) & 0xFF) / 255.0f;
    out[2] = (argb & 0xFF) / 255.0f;
    out[3] = ((argb >> 24) & 0xFF) / 255.0f;
}

void Renderer::Draw(const RState& st, gpu::Topology topo, const UVert* v, UINT nv,
                    const uint16_t* idx, UINT ni) {
    if (m_boundRT == &m_scene) m_sceneDirty = true;
    if (!gpu::Ready() || !m_boundRT || nv == 0) return;
    if (g_cfg.depthOfField > 0 && m_boundRT == &m_scene && st.vtype != 0 && !st.skyDome && !m_dofSeen && st.proj[11] > 0) {
        // (the game's projection is scaled: P._34 is not 1, and the scope's zoom makes it smaller)
        m_dofP[0] = st.proj[10] / st.proj[11]; m_dofP[1] = st.proj[14] / st.proj[11]; m_dofP[2] = st.proj[5] / st.proj[11];
        m_dofZ[0] = st.clipZ[0]; m_dofZ[1] = st.clipZ[1] != st.clipZ[0] ? st.clipZ[1] : st.clipZ[0] + 1;
        m_dofSeen = true;
    }
    CBDraw cb = {};
    memcpy(cb.wv, st.wv, sizeof cb.wv);
    memcpy(cb.proj, st.proj, sizeof cb.proj);
    memcpy(cb.clip, st.clip, sizeof cb.clip);
    cb.clipZ[0] = st.clipZ[0]; cb.clipZ[1] = st.clipZ[1] != st.clipZ[0] ? st.clipZ[1] : st.clipZ[0] + 1;
    cb.rt[0] = (float)m_boundRT->w; cb.rt[1] = (float)m_boundRT->h;
    cb.rt[2] = 1.0f / m_boundRT->w; cb.rt[3] = 1.0f / m_boundRT->h;
    memcpy(cb.tl, st.tl, sizeof cb.tl);
    int flags = 0;
    if (st.tex) flags |= 1;
    if (st.texHasAlpha) flags |= 2;
    if (st.texHasKey) flags |= 4;
    if (st.colorKey) flags |= 8;
    if (st.alphaTest) flags |= 16;
    if (st.specular) flags |= 32;
    if (st.skyDome) flags |= 64;
    if (st.skyGradient && st.vtype == 1) flags |= 128;
    if (st.water && st.vtype != 0 && st.tex) { flags |= 256; memcpy(cb.water, st.waterP, sizeof cb.water); }
    if (st.pixelLight && st.vtype == 1) flags |= 2048;
    cb.mode[0] = st.vtype; cb.mode[1] = (int)st.texBlend; cb.mode[2] = flags; cb.mode[3] = (int)st.alphaFunc;
    cb.alpha[0] = st.alphaRef; cb.alpha[1] = st.fogStart; cb.alpha[2] = st.fogEnd; cb.alpha[3] = st.fogDensity;
    ColorToFloat(st.fogColor, cb.fogColor);
    int tableMode = 0;
    if (st.fogEnable) {
        if (st.fogTableMode == D3DFOG_EXP) tableMode = 1;
        else if (st.fogTableMode == D3DFOG_EXP2) tableMode = 2;
        else if (st.fogTableMode == D3DFOG_LINEAR) tableMode = 3;
    }
    cb.fog[0] = tableMode; cb.fog[1] = (st.fogEnable && tableMode == 0) ? 1 : 0;
    cb.fog[2] = st.lighting ? 1 : 0; cb.fog[3] = st.numLights;
    // Direct3D 5 computes vertex fog itself for untransformed vertices when a light-state fog
    // mode is set (otherwise the fog amount comes from the vertex's specular alpha)
    int vmode = 0;
    if (cb.fog[1] && st.vtype != 0 && g_cfg.vertexFog) {
        if (st.vfogMode == D3DFOG_LINEAR) vmode = 3; else if (st.vfogMode == D3DFOG_EXP) vmode = 1;
        else if (st.vfogMode == D3DFOG_EXP2) vmode = 2;
    }
    cb.clipZ[2] = (float)vmode; cb.clipZ[3] = st.vfogDensity;
    cb.matPow[2] = st.vfogStart; cb.matPow[3] = st.vfogEnd;
    if (st.fogEnable && g_cfg.logLevel >= 1) {
        static int n = 0; static uint64_t seen[24];
        uint64_t key = ((uint64_t)st.vtype << 56) ^ ((uint64_t)tableMode << 48) ^ ((uint64_t)st.vfogMode << 40) ^
                       (uint64_t)(uint32_t)(st.fogStart * 7 + st.fogEnd * 13 + st.vfogStart * 17 + st.vfogEnd * 19);
        bool found = false; for (int k = 0; k < n; k++) if (seen[k] == key) found = true;
        if (!found && n < 24) {
            seen[n++] = key;
            Log("fog: vertex type %d, table mode %lu (%.3f..%.3f, density %.4f), vertex fog mode %lu (%.3f..%.3f), first vertex fog %lu, colour %08lx",
                st.vtype, st.fogTableMode, st.fogStart, st.fogEnd, st.fogDensity, st.vfogMode, st.vfogStart, st.vfogEnd,
                nv ? (unsigned long)(v[0].specular >> 24) : 0ul, st.fogColor);
        }
    }
    memcpy(cb.ambient, st.ambient, 16);
    memcpy(cb.matD, st.matDiffuse, 16); memcpy(cb.matA, st.matAmbient, 16);
    memcpy(cb.matS, st.matSpecular, 16); memcpy(cb.matE, st.matEmissive, 16);
    cb.matPow[0] = st.matPower;
    memcpy(cb.lights, st.lights, sizeof cb.lights);
    if (flags & 128) {    // (pre-lit vertices use no lights: light 0 carries the sky's directions)
        memcpy(cb.lights[0].diffuse, st.skyG, 16); memcpy(cb.lights[0].specular, st.skyG + 4, 16); memcpy(cb.lights[0].ambient, st.skyG + 8, 16);
    }

    gpu::DrawCall ds;
    ds.prog = st.flat ? gpu::Program::MainFlat : gpu::Program::MainSmooth;
    ds.consts = &cb; ds.constSize = sizeof cb;
    bool linear = st.magFilter != D3DFILTER_NEAREST || (st.minFilter != D3DFILTER_NEAREST && st.minFilter != D3DFILTER_MIPNEAREST);
    // 3D scenery: mipmaps and anisotropic filtering (2D drawing keeps the original look)
    bool mips = g_cfg.aniso > 0 && linear && st.vtype != 0 && st.tex && st.tex->tex;
    ds.tex = st.tex && st.tex->tex ? (mips ? MipView(st.tex) : st.tex->tex) : nullptr;
    ds.sampler = SamplerOf(linear, st.addressU, st.addressV, mips ? g_cfg.aniso : -1);
    ds.blend = GameBlend(st);
    ds.depth = DepthOf(st.zEnable, st.zWrite, st.zFunc);
    ds.vp = st.outVP; ds.vp.MinDepth = 0; ds.vp.MaxDepth = 1;
    ds.scissor = gpu::Rect{ st.scissor.left, st.scissor.top, st.scissor.right, st.scissor.bottom };
    ds.raster = RasterOf(st.cull, st.fill, st.zBias);
    g_cnt.draws3d++;
    gpu::Draw(ds, topo, v, nv, idx, ni);
}

// a 2D quad (Blit, Fill, Dim) over the whole of a target w x h
static gpu::DrawCall QuadState(gpu::Program prog, const CBQuad& q, int w, int h) {
    gpu::DrawCall ds;
    ds.prog = prog; ds.consts = &q; ds.constSize = sizeof q;
    ds.raster = RasterOf(D3DCULL_NONE, D3DFILL_SOLID, 0);
    ds.depth = DepthOf(false, false, D3DCMP_ALWAYS);
    ds.vp = FullView(w, h); ds.scissor = FullRect(w, h);
    return ds;
}

static void RectToNDC(const RECT& r, int w, int h, float* out) {
    out[0] = r.left * 2.0f / w - 1.0f;
    out[1] = 1.0f - r.top * 2.0f / h;
    out[2] = r.right * 2.0f / w - 1.0f;
    out[3] = 1.0f - r.bottom * 2.0f / h;
}

void Renderer::Blit(GpuTex* dst, const RECT& dr, GpuTex* src, const RECT& sr, bool key, bool linear, bool keepAlpha) {
    if (dst) dst->version++;
    if (!dst || !dst->tex || !dst->renderTarget || !src || !src->tex) return;
    BindTarget(dst, nullptr);
    CBQuad q = {};
    RectToNDC(dr, dst->w, dst->h, q.dst);
    q.src[0] = (float)sr.left / src->w; q.src[1] = (float)sr.top / src->h;
    q.src[2] = (float)sr.right / src->w; q.src[3] = (float)sr.bottom / src->h;
    q.flags[0] = key ? 1 : 0;
    q.flags[1] = keepAlpha ? 1 : 0;     // copying between render targets keeps transparency
    gpu::DrawCall ds = QuadState(gpu::Program::Blit, q, dst->w, dst->h);
    ds.tex = src->tex; ds.sampler = SamplerOf(linear, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP);
    g_cnt.blits++; gpu::DrawQuad(ds);
}

void Renderer::Fill(GpuTex* dst, const RECT& dr, uint32_t argb) {
    if (!dst || !dst->tex || !dst->renderTarget) return;
    BindTarget(dst, nullptr);
    CBQuad q = {};
    RectToNDC(dr, dst->w, dst->h, q.dst);
    ColorToFloat(argb, q.color); q.color[3] = 1.0f;
    gpu::DrawCall ds = QuadState(gpu::Program::Fill, q, dst->w, dst->h);
    g_cnt.fills++; gpu::DrawQuad(ds);
}

void Renderer::ClearRect(GpuTex* rt, GpuDepth* ds, const RECT* r, bool color, uint32_t argb, bool depth, float z) {
    if (!rt) return;
    rt->version++;
    if (rt == &m_scene) m_sceneDirty = true;
    bool full = !r || (r->left <= 0 && r->top <= 0 && r->right >= rt->w && r->bottom >= rt->h);
    if (full) {
        if (color && rt->tex && rt->renderTarget) { float c[4]; ColorToFloat(argb, c); gpu::ClearColor(rt->tex, c); }
        if (depth && ds && ds->d) gpu::ClearDepth(ds->d, z);
        return;
    }
    // partial clear: draw a quad writing colour and/or depth
    BindTarget(rt, ds);
    CBQuad q = {};
    RectToNDC(*r, rt->w, rt->h, q.dst);
    ColorToFloat(argb, q.color);
    union { float f; int i; } zz; zz.f = z;
    q.flags[2] = zz.i;       // quad depth (see VSQuad)
    gpu::DrawCall s = QuadState(gpu::Program::Fill, q, rt->w, rt->h);
    if (!color) s.blend.mode = gpu::Blend::NoWrite;
    s.depth = DepthOf(false, depth && ds, D3DCMP_ALWAYS);
    g_cnt.clears++; gpu::DrawQuad(s);
}

// (the see-through pixels take the colour of the pointer beside them: scaled up smoothly, the
// pointer's edge then fades out in its own colour, not in the see-through colour's purple)
void Renderer::DrawGamePointer(double ax, double ay, double sx, double sy) {
    m_gpShown = (m_gpOn || m_forceOn) && m_gpTex.tex;
    if (!m_gpShown) return;
    RECT at = m_gpOn ? m_gpAt : RECT{ m_forceX, m_forceY, m_forceX + m_gpTex.w, m_forceY + m_gpTex.h };
    RECT pd = { (LONG)floor(ax + at.left * sx + 0.5), (LONG)floor(ay + at.top * sy + 0.5), 0, 0 };
    pd.right = pd.left + (LONG)((at.right - at.left) * sx + 0.5);
    pd.bottom = pd.top + (LONG)((at.bottom - at.top) * sy + 0.5);
    float uv[4] = { 0, 0, 1, 1 };
    DrawQuadEx(&m_gpTex, pd, uv, true);
}
void Renderer::SetGamePointerImage(const uint32_t* rgba, int w, int h) {
    if (w <= 0 || h <= 0) return;
    std::vector<uint32_t> px(rgba, rgba + (size_t)w * h);
    std::vector<uint8_t> coloured(px.size());
    for (size_t i = 0; i < px.size(); i++) coloured[i] = (px[i] >> 24) != 0;
    for (int pass = 0; pass < 2; pass++) {      // (two pixels out from the pointer's edge)
        std::vector<uint8_t> was = coloured;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (was[i]) continue;
                int r = 0, g = 0, b = 0, n = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h || !was[(size_t)yy * w + xx]) continue;
                        uint32_t q = px[(size_t)yy * w + xx];
                        r += q & 255; g += (q >> 8) & 255; b += (q >> 16) & 255; n++;
                    }
                if (n) { px[i] = (uint32_t)(r / n) | (uint32_t)(g / n) << 8 | (uint32_t)(b / n) << 16; coloured[i] = 1; }
                else px[i] = 0;
            }
    }
    if (!m_gpTex.tex || m_gpTex.w != w || m_gpTex.h != h) CreateTex(m_gpTex, w, h, false);
    Upload(m_gpTex, px.data(), w);
}
void Renderer::Copy(GpuTex* dst, GpuTex* src) {
    if (!dst || !src || !dst->tex || !src->tex) return;
    if (src == &m_scene) ResolveScene();
    dst->version++;
    if (dst->w == src->w && dst->h == src->h) gpu::TexCopyAll(dst->tex, src->tex);
    else {
        RECT dr = { 0, 0, dst->w, dst->h }, sr = { 0, 0, src->w, src->h };
        Blit(dst, dr, src, sr, false, true);
    }
}

// Frame-rate limit: waits until the next frame is due. Sleeps for most of the wait and
// spins only for the last moment, so timing is exact without burning a CPU core.
void Renderer::LimitFrameRate() {
    if (g_cfg.fpsLimit <= 0) return;
    static int64_t next = 0;
    int64_t period = 1000000 / g_cfg.fpsLimit;                     // (microseconds)
    int64_t now = (int64_t)plat::Micros();
    if (!next || now - next > period * 4) next = now;              // (re)start
    while (now < next) {
        int64_t left = (next - now) / 1000;
        if (left > 2) plat::SleepMs((DWORD)(left - 2)); else plat::SleepMs(0);
        now = (int64_t)plat::Micros();
    }
    next += period;
}

bool Renderer::Virtual() const { return g_cfg.resW > 0 && g_cfg.resH > 0 && !g_cfg.windowed; }

void Renderer::ClientSize(int& w, int& h) {
    if (Virtual()) { w = g_cfg.resW; h = g_cfg.resH; return; }
    RECT rc = {}; ClientRectOf(m_hwnd ? m_hwnd : g_hwnd, rc);
    w = rc.right; h = rc.bottom;
}

void Renderer::FitRect(RECT& r) {
    RECT rc = {}; ClientRectOf(m_hwnd ? m_hwnd : g_hwnd, rc);
    if (!Virtual() || rc.right <= 0 || rc.bottom <= 0) { r = rc; return; }
    double s = rc.right / (double)g_cfg.resW < rc.bottom / (double)g_cfg.resH ? rc.right / (double)g_cfg.resW : rc.bottom / (double)g_cfg.resH;
    int w = (int)(g_cfg.resW * s + 0.5), h = (int)(g_cfg.resH * s + 0.5);
    r.left = (rc.right - w) / 2; r.top = (rc.bottom - h) / 2; r.right = r.left + w; r.bottom = r.top + h;
}
void Renderer::RealToVirtual(double& x, double& y) {
    if (!Virtual()) return;
    RECT f; FitRect(f);
    if (f.right <= f.left || f.bottom <= f.top) return;
    x = (x - f.left) * g_cfg.resW / (double)(f.right - f.left);
    y = (y - f.top) * g_cfg.resH / (double)(f.bottom - f.top);
}
void Renderer::VirtualToReal(double& x, double& y) {
    if (!Virtual()) return;
    RECT f; FitRect(f);
    x = f.left + x * (f.right - f.left) / (double)g_cfg.resW;
    y = f.top + y * (f.bottom - f.top) / (double)g_cfg.resH;
}

// the size Sherman's menu overlay appears at (the game's 640x480 picture on screen)
void MenuTargetSize(int& w, int& h) { RECT pr; g_rend.GetPresentRect(640, 480, pr); w = pr.right - pr.left; h = pr.bottom - pr.top; }

void Renderer::GetPresentRect(int gameW, int gameH, RECT& out) {
    int cw, ch; ClientSize(cw, ch);
    if (cw <= 0 || ch <= 0 || gameW <= 0 || gameH <= 0) { out = { 0, 0, gameW, gameH }; return; }
    if (g_cfg.aspectMode == 1) { out = { 0, 0, cw, ch }; return; }
    // keep the game's 4:3 shape, centred
    double sx = (double)cw / gameW, sy = (double)ch / gameH;
    double s = sx < sy ? sx : sy;
    int w = (int)(gameW * s + 0.5), h = (int)(gameH * s + 0.5);
    out.left = (cw - w) / 2; out.top = (ch - h) / 2;
    out.right = out.left + w; out.bottom = out.top + h;
}

// kx/ky: how much wider/taller the 3D picture on screen is than the game's own 3D view.
// Full-screen 3D: the game's 640x360 view becomes the largest 16:9 area that fits the screen,
// and the 3D picture extends past it to the screen edges (wider on wide screens, taller on 4:3
// and 16:10). Otherwise: the 4:3 picture is kept and the 3D view only extends sideways.
// Height of the black band kept for the HUD below the 3D view (FullScreen3D=0): the HUD's own
// height at its chosen size. With full-screen 3D (or the HUD hidden) there is no band.
int Renderer::HudBand(int cw, int ch) {
    if (g_cfg.fill3D || g_cfg.hudPos == 3 || cw <= 0 || ch <= 0) return 0;
    double hs = (cw / 640.0 < ch / 480.0 ? cw / 640.0 : ch / 480.0) * HudFactor();
    return (int)((480 - m_mainVH) * hs + 0.5);
}

void Renderer::Factors(float& kx, float& ky) {
    kx = ky = 1.0f;
    if (!WideView()) return;
    int cw, ch; ClientSize(cw, ch);
    ch -= HudBand(cw, ch);
    if (cw <= 0 || ch <= 0) return;
    double s = cw / 640.0 < ch / (double)m_mainVH ? cw / 640.0 : ch / (double)m_mainVH;
    kx = (float)(cw / (640.0 * s)); ky = (float)(ch / (m_mainVH * s));
    if (kx < 1.0005f) kx = 1.0f;
    if (ky < 1.0005f) ky = 1.0f;
}
RECT TakeMessageRect(bool paused);      // ddraw.cpp: where the in-game messages were drawn this frame
float Renderer::HudFactor() { return g_cfg.hudScale == 1 ? 0.65f : g_cfg.hudScale == 2 ? 0.35f : 1.0f; }
float Renderer::WideFactor() { float kx, ky; Factors(kx, ky); return kx; }
float Renderer::TallFactor() { float kx, ky; Factors(kx, ky); return ky; }
// The game's 3D view is drawn by Sherman at the screen's resolution (into its own target), with
// or without WIDESCREEN: without it the view keeps the game's own shape and place in the 4:3
// picture, and only its resolution is the screen's.
bool Renderer::ExtendedView() {
    return gpu::Ready();
}
bool Renderer::WideView() {
    return g_cfg.widescreen && g_cfg.aspectMode != 1 && gpu::Ready();
}

bool Renderer::EnsureScene(int w, int h) {
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (m_scene.tex && m_scene.w == w && m_scene.h == h) return true;
    if (m_boundRT == &m_scene) { gpu::SetTarget(nullptr, nullptr); m_boundRT = nullptr; m_boundDS = nullptr; }
    m_scene.Release();
    // anti-aliasing: drawn into a multisampled copy, resolved whenever the picture is used
    int want = g_cfg.msaa;
    int samples = want > 1 ? gpu::MsaaSupported(want) : 1;
    g_cnt.creates++; g_cnt.createPixels += (long)w * h;
    m_scene.tex = gpu::TexCreate(w, h, true, samples);
    if (!m_scene.tex) return false;
    m_scene.w = w; m_scene.h = h; m_scene.renderTarget = true;
    samples = gpu::TexSamples(m_scene.tex);
    m_sceneSamples = samples;
    if (!CreateDepth(m_sceneDepth, w, h, samples, g_cfg.depthOfField > 0)) return false;
    m_sceneDirty = samples > 1;
    if (want > 1 && samples != want) Log("MSAA %dx not supported by the graphics card, using %dx", want, samples);
    Log("3D view target %dx%d%s", w, h, samples > 1 ? (samples == 2 ? ", MSAA 2x" : samples == 4 ? ", MSAA 4x" : ", MSAA 8x") : "");
    return true;
}

void Renderer::ResolveScene() {
    if (m_sceneSamples < 2 || !m_sceneDirty || !m_scene.tex) return;
    gpu::TexResolve(m_scene.tex);
    m_sceneDirty = false;
}

// a picture drawn over a rectangle of the frame being put together (the screen, or the picture
// at the chosen render resolution)
void Renderer::DrawQuadEx(GpuTex* t, const RECT& dst, const float uv[4], bool blendOver) {
    CBQuad q = {};
    RectToNDC(dst, m_swapW, m_swapH, q.dst);
    q.src[0] = uv[0]; q.src[1] = uv[1]; q.src[2] = uv[2]; q.src[3] = uv[3];
    q.flags[1] = blendOver ? 1 : 0;
    gpu::DrawCall ds = QuadState(gpu::Program::Blit, q, m_swapW, m_swapH);
    if (blendOver) ds.blend.mode = gpu::Blend::Over;
    ds.tex = t->tex; ds.sampler = SamplerOf(g_cfg.linearPresent != 0, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP);
    gpu::DrawQuad(ds);
}

// The GOCODE MENU over a mission: the whole screen dimmed with the game's own pause pattern (a
// checker of game pixels at the HUD's scale), the menu in the bottom corner away from the HUD
// (left unless the HUD is on the left), at the HUD's scale, and the game's pointer if the mouse
// is in use.
float Renderer::GoCodeScale() {
    if (m_goScale > 0) return m_goScale;
    return (float)(std::min(m_swapW / 640.0, m_swapH / 480.0) * (WideView() ? HudFactor() : 1.0));
}
void Renderer::DrawGoCode() {
    // (without WIDESCREEN the HUD is part of the 4:3 picture, at its full size: the menu matches it)
    double hs = std::min(m_swapW / 640.0, m_swapH / 480.0) * (WideView() ? HudFactor() : 1.0);
    m_goScale = (float)hs;
    if (gpu::HasProgram(gpu::Program::Dim)) {
        CBQuad q = {};
        RECT dr = { 0, 0, m_swapW, m_swapH };
        RectToNDC(dr, m_swapW, m_swapH, q.dst);
        q.color[3] = 1.0f;
        q.src[0] = 0; q.src[1] = 0; q.src[2] = (float)hs; q.src[3] = (float)hs;
        q.flags[0] = 0; q.flags[1] = 0;
        gpu::SetTarget(m_target, nullptr);
        gpu::DrawCall ds = QuadState(gpu::Program::Dim, q, m_swapW, m_swapH);
        ds.blend.mode = gpu::Blend::Over;
        gpu::DrawQuad(ds);
    }
    if (!m_goTex->tex) return;
    LONG w = (LONG)(m_goW * hs + 0.5), h = (LONG)(m_goH * hs + 0.5), mg = (LONG)(8 * hs + 0.5);
    LONG x = g_cfg.hudPos == 2 ? mg : m_swapW - mg - w;        // bottom right, or bottom left when the HUD is there
    RECT d = { x, m_swapH - mg - h, x + w, m_swapH - mg };
    // the 4:3 picture, or a LARGE HUD (wherever it is): in the middle, above the HUD
    if (!WideView() || g_cfg.hudScale == 0) { d.left = (m_swapW - w) / 2; d.top = (m_swapH - h) / 2; d.right = d.left + w; d.bottom = d.top + h; }   // the 4:3 picture: in the middle
    float full[4] = { 0, 0, 1, 1 };
    DrawQuadEx(m_goTex, d, full, true);
    m_goRect[0] = d.left / (float)m_swapW; m_goRect[1] = d.top / (float)m_swapH;
    m_goRect[2] = d.right / (float)m_swapW; m_goRect[3] = d.bottom / (float)m_swapH;
    if (m_goPtr && m_goCursor && m_goCursor->tex) {
        LONG cx = (LONG)(m_goPx * m_swapW), cy = (LONG)(m_goPy * m_swapH);
        RECT c = { cx, cy, cx + (LONG)(m_goCursor->w * hs + 0.5), cy + (LONG)(m_goCursor->h * hs + 0.5) };
        DrawQuadEx(m_goCursor, c, full, true);
    }
}
bool RendGoCodeRect(float r[4]) { return g_rend.GoCodeRect(r); }

// DEPTH OF FIELD ([Display] DepthOfField=1; the ADVANCED page, the in-game advanced menu). The 3D view blurred
// with distance, which also softens things appearing in the distance; what the crosshair is on
// stays sharp, and in the scope's zoom the blur starts close behind it. Returns
// the picture to show: the 3D view itself when the effect is off or can't be done.
GpuTex* Renderer::DepthOfField(GpuTex* scene) {
    bool seen = m_dofSeen;
    m_dofSeen = false;
    if (!g_cfg.depthOfField || !seen || !m_sceneDepth.d || !gpu::HasProgram(gpu::Program::Dof)) return scene;
    float p33 = m_dofP[0], p43 = m_dofP[1], p22 = m_dofP[2];
    if (!(p33 > 1.0f) || !(p43 < 0.0f)) return scene;          // (not a perspective view)
    if (!m_dofTex.tex || m_dofTex.w != scene->w || m_dofTex.h != scene->h) {
        if (!CreateTex(m_dofTex, scene->w, scene->h, true)) return scene;
    }
    // distances in the game's units. The scope zooms in smoothly (up to about 5x): as it does,
    // the blur moves from the distance to just behind what is aimed at, so the target stands out.
    const float kRadius = 1.4f;                                 // the largest blur, in pixels of a 360-row view
    const float kStart = 2600;                                  // never blurred nearer than this (not zoomed)
    const float kRamp = 4000;                                   // from no blur to full
    if (p22 > 0 && (m_dofFov1 <= 0 || p22 < m_dofFov1)) m_dofFov1 = p22;
    float zoom = m_dofFov1 > 0 ? (p22 / m_dofFov1 - 1.2f) / 1.3f : 0;   // 0 not zoomed .. 1 zoomed 2.5x or more
    zoom = zoom < 0 ? 0 : zoom > 1 ? 1 : zoom;
    float radius = kRadius * scene->h / 360.0f;
    if (radius > 14) radius = 14;
    float start = kStart * (1 - zoom), ramp = kRamp * (1 - 0.5f * zoom);
    float focusMul = 1.3f - 0.18f * zoom;
    CBQuad q = {};
    q.dst[0] = -1; q.dst[1] = 1; q.dst[2] = 1; q.dst[3] = -1;
    q.src[0] = 0; q.src[1] = 0; q.src[2] = 1; q.src[3] = 1;
    q.color[0] = p43;                                           // view distance = P._43 / (d * (maxZ - minZ) + minZ - P._33) (P / P._34)
    q.color[1] = m_dofZ[0] - p33;
    q.color[2] = m_dofZ[1] - m_dofZ[0];
    q.color[3] = start;
    memcpy(&q.flags[0], &radius, 4); memcpy(&q.flags[1], &ramp, 4); memcpy(&q.flags[3], &focusMul, 4);
    gpu::SetTarget(m_dofTex.tex, nullptr);
    gpu::DrawCall ds = QuadState(gpu::Program::Dof, q, m_dofTex.w, m_dofTex.h);
    ds.tex = scene->tex; ds.depthTex = m_sceneDepth.d;
    ds.sampler = SamplerOf(true, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP);
    gpu::DrawQuad(ds);
    gpu::SetTarget(m_target, nullptr);
    m_dofTex.version++;
    LogOnce("dof", "depth of field: near %.1f, far %.1f, view %.2f", -p43 / p33, p43 / (1.0f - p33), p22);
    return &m_dofTex;
}

HRESULT Renderer::Present(GpuTex* src, bool vsync, GpuTex* scene, float sceneTop, float sceneHeight, bool dimSides) {
    if (!gpu::Ready() || !src || !src->tex) return E_FAIL;
    EnsureSwapchain();
    if (!m_screenOk) return E_FAIL;
    // chosen render resolution: compose the picture at that size, fit it into the window below
    int realW = m_swapW, realH = m_swapH;
    m_target = nullptr;
    bool virt = Virtual();
    if (virt) {
        if (!m_outTex.tex || m_outTex.w != g_cfg.resW || m_outTex.h != g_cfg.resH) CreateTex(m_outTex, g_cfg.resW, g_cfg.resH, true);
        if (m_outTex.tex) { m_target = m_outTex.tex; m_swapW = g_cfg.resW; m_swapH = g_cfg.resH; }
        else virt = false;
    }
    gpu::SetTarget(m_target, nullptr);
    m_boundRT = nullptr; m_boundDS = nullptr;
    float black[4] = { 0, 0, 0, 1 };
    gpu::ClearColor(m_target, black);

    RECT pr; GetPresentRect(src->w, src->h, pr);
    auto drawQuad = [&](GpuTex* t, const RECT& dst, bool blendOver) {
        float uv[4] = { 0, 0, 1, 1 };
        DrawQuadEx(t, dst, uv, blendOver);
    };
    if (scene && scene->tex) {
        if (scene == &m_scene) ResolveScene();
        extern int g_dimParity; extern uint32_t g_dimColor;
        int vh = (int)(sceneHeight * src->h + 0.5f);          // height of the game's 3D view (360)
        bool fill = WideView() && sceneTop <= 0.0f && vh > 0 && vh < src->h;
        int h3 = m_swapH - HudBand(m_swapW, m_swapH);            // height of the 3D view on screen
        double s;                                             // game pixel -> screen pixels
        RECT sceneDst;
        if (fill) {
            s = m_swapW / (double)src->w < h3 / (double)vh ? m_swapW / (double)src->w : h3 / (double)vh;
            sceneDst = { 0, 0, m_swapW, h3 };
        } else {
            s = (pr.right - pr.left) / (double)src->w;
            float top = pr.top + sceneTop * (pr.bottom - pr.top);
            float hgt = sceneHeight * (pr.bottom - pr.top);
            sceneDst = { 0, (LONG)(top + 0.5f), m_swapW, (LONG)(top + hgt + 0.5f) };
            if (!WideView()) { sceneDst.left = pr.left; sceneDst.right = pr.right; }   // the game's own 4:3 place
        }
        float full[4] = { 0, 0, 1, 1 };
        DrawQuadEx(scene == &m_scene ? DepthOfField(scene) : scene, sceneDst, full, false);

        // The game image (in full-screen 3D: only its 3D area) widened to the screen's shape at
        // game resolution, then scaled up in one go. Dimmed screens get the game's own dim
        // pattern continued across the extra area, so there is no seam where it meets.
        // rows of the game image that go with the HUD: from its top, or from the top of 2D drawn
        // across that edge (the chat box), so such things stay in one piece next to the HUD
        int hudRow = (fill && m_hudTop > 0 && m_hudTop < vh) ? m_hudTop : vh;
        int rows = fill ? hudRow : src->h;
        // 2D layer placement. Full-screen 3D: the game's dialogs, prompts and pointer use the HUD
        // scale and the game's screen centre (where it centres its dialogs) is the screen centre.
        double s2 = s, ax, ay;                                // game pixel -> screen; screen pos of game (0,0)
        if (fill) {
            s2 = (m_swapW / (double)src->w < m_swapH / (double)src->h ? m_swapW / (double)src->w : m_swapH / (double)src->h) * HudFactor();
            ax = m_swapW * 0.5 - src->w * 0.5 * s2; ay = h3 * 0.5 - src->h * 0.5 * s2;
        } else { ax = pr.left; ay = pr.top; }
        int ox = ax > 0 ? (int)ceil(ax / s2) : 0, oy = ay > 0 ? (int)ceil(ay / s2) : 0;
        double rx = m_swapW - (ax + src->w * s2), ry = m_swapH - (ay + rows * s2);
        int Wg = ox + src->w + (rx > 0 ? (int)ceil(rx / s2) : 0);
        int Hg = fill ? oy + rows + (ry > 0 ? (int)ceil(ry / s2) : 0) : src->h;
        if (!fill) oy = 0;
        if (!m_overlay.tex || m_overlay.w != Wg || m_overlay.h != Hg) CreateTex(m_overlay, Wg, Hg, true);
        float clear0[4] = { 0, 0, 0, 0 };
        gpu::ClearColor(m_overlay.tex, clear0);
        if (dimSides) {
            bool stipple = g_dimParity >= 0 && gpu::HasProgram(gpu::Program::Dim);
            CBQuad q = {};
            RECT dr = { 0, 0, Wg, fill ? Hg : vh };   // (4:3 layout: only the rows of the 3D view)
            RectToNDC(dr, Wg, Hg, q.dst);
            q.color[0] = (g_dimColor & 0xFF) / 255.0f; q.color[1] = ((g_dimColor >> 8) & 0xFF) / 255.0f;
            q.color[2] = ((g_dimColor >> 16) & 0xFF) / 255.0f; q.color[3] = stipple ? 1.0f : 0.5f;
            q.src[0] = (float)ox; q.src[1] = (float)oy; q.src[2] = 1; q.src[3] = 1;   // game pixel grid
            q.flags[0] = g_dimParity; q.flags[1] = 0;
            gpu::SetTarget(m_overlay.tex, nullptr);
            gpu::DrawCall ds = QuadState(stipple ? gpu::Program::Dim : gpu::Program::Fill, q, Wg, Hg);
            gpu::DrawQuad(ds);
            gpu::SetTarget(m_target, nullptr);
        }
        // the in-game messages (green text, drawn at the top left of the game's picture): with the
        // picture centred on a wider screen they go to the top left of the screen itself, at the
        // same scale and the same distance from the corner (left out of the centred picture)
        RECT msg = TakeMessageRect(dimSides);
        if (msg.left < 0) msg.left = 0;
        if (msg.top < 0) msg.top = 0;
        if (msg.right > src->w) msg.right = src->w;
        if (msg.bottom > rows) msg.bottom = rows;
        bool moveMsg = fill && msg.right > msg.left && msg.bottom > msg.top && ax > 0.5;
        if (!moveMsg) {
            gpu::TexCopy(m_overlay.tex, ox, oy, src->tex, 0, 0, src->w, rows);
        } else {
            // the picture around the messages' area: above, left, right, below
            const RECT parts[4] = {
                { 0, 0, src->w, msg.top },
                { 0, msg.top, msg.left, msg.bottom },
                { msg.right, msg.top, src->w, msg.bottom },
                { 0, msg.bottom, src->w, rows },
            };
            for (const RECT& b : parts)
                if (b.right > b.left && b.bottom > b.top)
                    gpu::TexCopy(m_overlay.tex, ox + b.left, oy + b.top, src->tex, b.left, b.top, b.right - b.left, b.bottom - b.top);
        }
        RECT od;
        od.left = (LONG)floor(ax - ox * s2 + 0.5); od.top = (LONG)floor(ay - oy * s2 + 0.5);
        od.right = od.left + (LONG)(Wg * s2 + 0.5); od.bottom = od.top + (LONG)(Hg * s2 + 0.5);
        if (fill) {
            m_fillA = { (LONG)floor(ax + 0.5), (LONG)floor(ay + 0.5), 0, 0 };
            m_fillA.right = m_fillA.left + (LONG)(src->w * s2); m_fillA.bottom = m_fillA.top + (LONG)(vh * s2);
            m_fillS = s2;
            m_tlScale = (float)(s2 / s);
            // the HUD (the game image below its 3D view) floats over the 3D picture
            if (g_cfg.hudPos != 3) {
                double hs = m_swapW / (double)src->w < m_swapH / (double)src->h ? m_swapW / (double)src->w : m_swapH / (double)src->h;
                hs *= HudFactor();
                LONG hw = (LONG)(src->w * hs + 0.5), hh = (LONG)((src->h - vh) * hs + 0.5);
                LONG hx = g_cfg.hudPos == 1 ? 0 : g_cfg.hudPos == 2 ? m_swapW - hw : (m_swapW - hw) / 2;
                LONG extra = (LONG)((vh - hudRow) * hs + 0.5);          // the chat box's part above the HUD
                RECT hd = { hx, m_swapH - hh - extra, hx + hw, m_swapH };
                float uv[4] = { 0, hudRow / (float)src->h, 1, 1 };
                DrawQuadEx(src, hd, uv, extra > 0);   // (see-through above the HUD itself)
            } else if (hudRow < vh && m_hudBottom > hudRow) {
                // HUD hidden: the chat box alone, at the bottom
                double hs = (m_swapW / (double)src->w < m_swapH / (double)src->h ? m_swapW / (double)src->w : m_swapH / (double)src->h) * HudFactor();
                LONG hw = (LONG)(src->w * hs + 0.5), hh = (LONG)((m_hudBottom - hudRow) * hs + 0.5);
                LONG hx = (m_swapW - hw) / 2;
                RECT hd = { hx, m_swapH - hh, hx + hw, m_swapH };
                float uv[4] = { 0, hudRow / (float)src->h, 1, m_hudBottom / (float)src->h };
                DrawQuadEx(src, hd, uv, true);
            }
        }
        DrawQuadEx(&m_overlay, od, full, true);   // 2D over the 3D view (dialogs, messages) on top of the HUD
        if (moveMsg) {
            RECT md = { (LONG)floor(msg.left * s2 + 0.5), (LONG)floor(msg.top * s2 + 0.5), 0, 0 };
            md.right = md.left + (LONG)((msg.right - msg.left) * s2 + 0.5); md.bottom = md.top + (LONG)((msg.bottom - msg.top) * s2 + 0.5);
            float muv[4] = { msg.left / (float)src->w, msg.top / (float)src->h, msg.right / (float)src->w, msg.bottom / (float)src->h };
            DrawQuadEx(src, md, muv, true);
        }
        // the game's mouse pointer, at the place the game drew it, on top of everything (the
        // dialogs, the HUD): it shows wherever the real pointer is on the screen, also outside
        // the game's 640x480 and in one piece across the HUD's edge
        if (g_cfg.logLevel >= 2) { static int n = 0; if (m_gpOn && n++ < 20) Log("pointer: drawn %d tex %p at %ld,%ld fill %d", (int)m_gpOn, (void*)m_gpTex.tex, m_gpAt.left, m_gpAt.top, (int)fill); }
        DrawGamePointer(ax, ay, s2, s2);
        m_fillActive = fill;
        m_wideScene = WideView();
        m_missionView = true;
        if (m_goTex) DrawGoCode();
    } else {
        m_fillActive = false;
        m_wideScene = false;
        m_missionView = false;
        if (m_videoOverlay && m_videoOverlay->tex) {
            // a film drawn by Sherman: the whole window when the game shows it full-screen,
            // otherwise its place in the game's picture. MOVIES: ORIGINAL = the whole frame in
            // its own shape; FULL = the picture without its black bars, as large as fits in its
            // own shape; STRETCH = the picture without its bars, filling the area
            RECT area = { 0, 0, m_swapW, m_swapH };
            const RECT& g = m_videoDst;
            bool fullGame = g.left <= 0 && g.top <= 0 && g.right >= src->w && g.bottom >= src->h;
            if (!fullGame) {
                double sx = (pr.right - pr.left) / (double)src->w, sy = (pr.bottom - pr.top) / (double)src->h;
                area = { (LONG)(pr.left + g.left * sx), (LONG)(pr.top + g.top * sy), (LONG)(pr.left + g.right * sx), (LONG)(pr.top + g.bottom * sy) };
            } else if (m_videoMode == 0) {
                // ORIGINAL: an .smk is shown where the game puts it (the 4:3 picture); an .mp4 fills the window in its shape
                area = { 0, 0, m_swapW, m_swapH };
            }
            double aw = area.right - area.left, ah = area.bottom - area.top;
            double cw = m_videoOverlay->w * (m_videoUV[2] - m_videoUV[0]), ch = m_videoOverlay->h * (m_videoUV[3] - m_videoUV[1]);
            RECT d = area;
            if (m_videoMode != 2 && cw > 0 && ch > 0) {
                double k = aw / cw < ah / ch ? aw / cw : ah / ch;
                LONG w = (LONG)(cw * k + 0.5), h = (LONG)(ch * k + 0.5);
                d = { area.left + (LONG)((aw - w) / 2), area.top + (LONG)((ah - h) / 2), 0, 0 };
                d.right = d.left + w; d.bottom = d.top + h;
            }
            DrawQuadEx(m_videoOverlay, d, m_videoUV, false);
        } else
        drawQuad(src, pr, false);
        if (m_menuOverlay && m_menuOverlay->tex) drawQuad(m_menuOverlay, pr, true);
        // the game's pointer on the menus: on top, wherever the real pointer is (also over the
        // black sides of the screen)
        if (!m_videoOverlay) DrawGamePointer(pr.left, pr.top, (pr.right - pr.left) / (double)src->w, (pr.bottom - pr.top) / (double)src->h);
    }
    extern volatile DWORD g_lastPresentTick;
    LimitFrameRate();
    uint64_t q0 = plat::Micros();
    // 2D-only updates (the game drawing straight to the screen) never wait for the GPU:
    // if the previous frame is still queued this one is simply dropped
    // frame-rate counter: in the window title and in the top right corner
    {
        DWORD tnow = plat::TickCount();
        static DWORD ft0 = tnow; static int fframes = 0; static int fps = 0;
        fframes++;
        if (tnow - ft0 >= 500) { fps = (int)(fframes * 1000.0 / (tnow - ft0) + 0.5); fframes = 0; ft0 = tnow; }
        static int titleShown = -1;
        if (m_hwnd && plat::WindowOfThisThread(m_hwnd)) {   // not from the loading thread
            int want = g_cfg.showFPS ? fps : -2;
            if (want != titleShown) {
                char title[64];
                if (g_cfg.showFPS) snprintf(title, sizeof title, "Sherman | FPS: %d", fps); else snprintf(title, sizeof title, "Sherman");
                plat::WindowTitleSet(m_hwnd, title);
                titleShown = want;
            }
        }
        {   // the in-game advanced menu (F9), at the top left
            GpuTex* MenuGfxTexture(int k, int fps, int w, int h);
            int k = (int)(m_swapH / 480.0f + 0.5f); if (k < 1) k = 1;
            GpuTex* t = MenuGfxTexture(k, fps, m_swapW, m_swapH);
            if (t && t->tex) {
                LONG m = 4 * k;
                RECT d = { m, m, m + t->w, m + t->h };
                float uv[4] = { 0, 0, 1, 1 };
                DrawQuadEx(t, d, uv, true);
            }
        }
        if (g_cfg.showFPS) {
            GpuTex* MenuFpsTexture(int fps, int k);
            int k = (int)(m_swapH / 480.0f + 0.5f); if (k < 1) k = 1;
            GpuTex* t = MenuFpsTexture(fps, k);
            if (t && t->tex) {
                LONG w = t->w, h = t->h, m = 4 * k;
                RECT d = { m_swapW - w - m, m, m_swapW - m, m + h };
                float uv[4] = { 0, 0, 1, 1 };
                DrawQuadEx(t, d, uv, true);
            }
        }
    }
    if (virt) {
        m_target = nullptr; m_swapW = realW; m_swapH = realH;
        gpu::SetTarget(nullptr, nullptr);
        float blk[4] = { 0, 0, 0, 1 };
        gpu::ClearColor(nullptr, blk);
        RECT f; FitRect(f);
        float fullUV[4] = { 0, 0, 1, 1 };
        DrawQuadEx(&m_outTex, f, fullUV, false);
    }
    if (!m_shotPath.empty()) SaveScreenshot();
    int shown = gpu::Present(vsync, m_dropAllowed);
    {   // timing: a pause in the pictures (a screen that took long to come up, a stall)
        static uint64_t lastShown = 0; static int reports = 0;
        uint64_t nowUs = plat::Micros();
        if (shown != 1) {
            double gap = lastShown ? (nowUs - lastShown) / 1000.0 : 0;
            if (lastShown && reports < 60 && gap > 250) { reports++; Log("timing: no new picture for %.0f ms", gap); }
            extern volatile DWORD g_lastSteadyTick;
            if (lastShown && gap <= 250) g_lastSteadyTick = plat::TickCount();   // (the load profiler: loader.cpp)
            lastShown = nowUs;
        }
    }
    HRESULT hr = shown == 1 ? kPresentDropped : shown < 0 ? (HRESULT)gpu::LastResult() : S_OK;
    m_dropAllowed = false;
    double ms = (plat::Micros() - q0) / 1000.0;
    static int slowLogs = 0;
    if (ms > 100 && slowLogs < 20) {
        slowLogs++;
        Log("slow present: %.0f ms (result 0x%08lx); since last present: %ld 3D draws, %ld blits, %ld fills, %ld clears, "
            "%ld uploads (%ld kpixels), %ld new textures (%ld kpixels)", ms, hr, g_cnt.draws3d, g_cnt.blits, g_cnt.fills,
            g_cnt.clears, m_statUploads, g_cnt.uploadPixels / 1000, g_cnt.creates, g_cnt.createPixels / 1000);
    }
    g_cnt = {};
    g_lastPresentTick = plat::TickCount();
    if (shown < 0) LogOnce("presentfail", "Present failed 0x%08lx", hr);
    // once every 10 seconds: frame rate and CPU/GPU traffic, to diagnose performance reports
    static DWORD t0 = plat::TickCount(); static int frames = 0;
    frames++;
    DWORD now = plat::TickCount();
    if (now - t0 >= 10000) {
        extern volatile LONG g_regQueries, g_regWrites;
        Log("stats: %.1f fps, %d readbacks, %d uploads, %ld/%ld settings reads/writes in the last %.0f s",
            frames * 1000.0 / (now - t0), m_statReadbacks, m_statUploads, g_regQueries, g_regWrites, (now - t0) / 1000.0);
        { void ReportPlatformUse(bool); ReportPlatformUse(false); }
        g_regQueries = 0; g_regWrites = 0;
        frames = 0; m_statReadbacks = m_statUploads = 0; t0 = now;
    }
    ApplyD3D5FPUState();     // drivers may touch the control word; the game needs it as D3D5 left it
    return hr;
}

// The game's screenshot (F2) is Sherman's: the frame about to be shown, as it is on screen (its
// full size, the 3D view, the widescreen sides and everything Sherman draws), saved as a 24-bit
// BMP under the game's own name for it (screenshot.cpp picks the name).
void Renderer::SaveScreenshot() {
    std::string path; path.swap(m_shotPath);
    std::vector<uint32_t> px; int iw = 0, ih = 0;
    if (!gpu::ScreenRead(px, iw, ih) || iw <= 0 || ih <= 0) { Log("screenshot: could not read the picture"); return; }
    uint32_t w = (uint32_t)iw, h = (uint32_t)ih, row = (w * 3 + 3) & ~3u;
    std::vector<uint8_t> f(54 + (size_t)row * h, 0);
    auto u32 = [&](size_t at, uint32_t v) { memcpy(&f[at], &v, 4); };
    f[0] = 'B'; f[1] = 'M'; u32(2, (uint32_t)f.size()); u32(10, 54);
    u32(14, 40); u32(18, w); u32(22, h); f[26] = 1; f[28] = 24; u32(34, row * h); u32(38, 2835); u32(42, 2835);
    for (uint32_t y = 0; y < h; y++) {
        const uint32_t* src = &px[(size_t)y * w];
        uint8_t* dst = &f[54 + (size_t)(h - 1 - y) * row];        // (bottom row first)
        for (uint32_t x = 0; x < w; x++, dst += 3) {
            uint32_t c = src[x];                                   // (R, G, B, A in memory order)
            dst[0] = (uint8_t)(c >> 16); dst[1] = (uint8_t)(c >> 8); dst[2] = (uint8_t)c;
        }
    }
    uint32_t err = 0, put = 0;
    plat::File* o = plat::FileOpen(path, 2, 0, plat::CreateAlways, 0, err);
    bool ok = o && plat::FileWrite(o, f.data(), (uint32_t)f.size(), put) && put == f.size();
    if (o) plat::FileClose(o);
    Log("screenshot: %s (%ux%u)%s", path.c_str(), w, h, ok ? "" : " could not be written");
}
