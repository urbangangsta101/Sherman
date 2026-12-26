// Direct3D 2 objects: D3D, Device2, Viewport2, Material2, Light, plus the drawing path.
#include "objects.h"
#include <chrono>
#include "platform.h"
#include <math.h>

static D3D* s_d3d = nullptr;
int g_framesSinceDevice = 0;
static std::vector<Material*> s_matHandles;

Material* MaterialFromHandle(D3DMATERIALHANDLE h) {
    if (h == 0 || h > s_matHandles.size()) return nullptr;
    return s_matHandles[h - 1];
}

D3D* GetOrCreateD3D(DDraw* dd) {
    if (!s_d3d) { s_d3d = new D3D(dd); Log("Direct3D object created"); }
    else s_d3d->AddRef();
    return s_d3d;
}

static float F(DWORD d) { float f; memcpy(&f, &d, 4); return f; }

static void Identity(D3DMATRIX& m) {
    memset(&m, 0, sizeof m);
    m._11 = m._22 = m._33 = m._44 = 1.0f;
}
static void MatMul(const D3DMATRIX& a, const D3DMATRIX& b, D3DMATRIX& out) {
    const float* A = &a._11; const float* B = &b._11; float R[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            R[r * 4 + c] = A[r * 4 + 0] * B[0 * 4 + c] + A[r * 4 + 1] * B[1 * 4 + c] + A[r * 4 + 2] * B[2 * 4 + c] + A[r * 4 + 3] * B[3 * 4 + c];
    memcpy(&out._11, R, sizeof R);
}

// ====================================================================== D3D
D3D::D3D(DDraw* owner) : dd(owner) {
    RegPtr(static_cast<IDirect3D*>(this), this, OT_D3D);
    RegPtr(static_cast<IDirect3D2*>(this), this, OT_D3D);
    dd->AddRef();
}
D3D::~D3D() { UnregObj(this); if (s_d3d == this) s_d3d = nullptr; dd->Release(); }

STDMETHODIMP D3D::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IDirect3D) { *ppv = static_cast<IDirect3D*>(this); AddRef(); return S_OK; }
    if (riid == IID_IDirect3D2) { *ppv = static_cast<IDirect3D2*>(this); AddRef(); return S_OK; }
    if (riid == IID_IDirectDraw || riid == IID_IDirectDraw2) return dd->QueryInterface(riid, ppv);
    Log("D3D::QueryInterface unknown IID {%08lx}", riid.Data1);
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) D3D::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) D3D::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP D3D::Initialize(REFIID) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }

static void FillDeviceDesc(D3DDEVICEDESC& d, bool full) {
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    if (!full) return;
    d.dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS | D3DDD_BCLIPPING |
                D3DDD_LINECAPS | D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH |
                D3DDD_MAXBUFFERSIZE | D3DDD_MAXVERTEXCOUNT;
    d.dcmColorModel = D3DCOLOR_RGB;
    d.dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                  D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                  D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP |
                  D3DDEVCAPS_TEXTURENONLOCALVIDMEM;
    d.dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
    d.dtcTransformCaps.dwCaps = D3DTRANSFORMCAPS_CLIP;
    d.bClipping = TRUE;
    d.dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
    d.dlcLightingCaps.dwCaps = D3DLIGHTCAPS_POINT | D3DLIGHTCAPS_SPOT | D3DLIGHTCAPS_DIRECTIONAL;
    d.dlcLightingCaps.dwLightingModel = D3DLIGHTINGMODEL_RGB;
    d.dlcLightingCaps.dwNumLights = 8;
    D3DPRIMCAPS p = {};
    p.dwSize = sizeof p;
    p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    p.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX |
                     D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_MIPMAPLODBIAS;
    p.dwZCmpCaps = 0xFF;
    p.dwSrcBlendCaps = 0x1FFF;
    p.dwDestBlendCaps = 0x1FFF;
    p.dwAlphaCmpCaps = 0xFF;
    p.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARFLATRGB |
                    D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                    D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
    p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY;
    p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST |
                            D3DPTFILTERCAPS_MIPLINEAR | D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR;
    p.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA |
                           D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_DECALMASK | D3DPTBLENDCAPS_MODULATEMASK |
                           D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
    p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER;
    d.dpcLineCaps = p;
    d.dpcTriCaps = p;
    d.dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    d.dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
    d.dwMaxBufferSize = 0;
    d.dwMaxVertexCount = 65535;
    d.dwMinTextureWidth = d.dwMinTextureHeight = 1;
    d.dwMaxTextureWidth = d.dwMaxTextureHeight = 2048;
    d.dwMinStippleWidth = d.dwMinStippleHeight = 0;
    d.dwMaxStippleWidth = d.dwMaxStippleHeight = 0;
}

STDMETHODIMP D3D::EnumDevices(LPD3DENUMDEVICESCALLBACK cb, void* ctx) { ApiLock apiLock_;
    if (!cb) return DDERR_INVALIDPARAMS;
    D3DDEVICEDESC hal, hel;
    // hardware device: HAL caps filled, HEL caps empty (how games tell hardware apart)
    FillDeviceDesc(hal, true); FillDeviceDesc(hel, false);
    GUID g = IID_IDirect3DHALDevice;
    Log("EnumDevices: reporting HAL device");
    if (cb(&g, (LPSTR)"Direct3D 11 (R6Fix)", (LPSTR)"Direct3D HAL", &hal, &hel, ctx) == D3DENUMRET_CANCEL) return D3D_OK;
    // software RGB device for games that insist on one; it renders the same way
    FillDeviceDesc(hal, false); FillDeviceDesc(hel, true);
    g = IID_IDirect3DRGBDevice;
    cb(&g, (LPSTR)"RGB Emulation", (LPSTR)"RGB Emulation", &hal, &hel, ctx);
    return D3D_OK;
}
STDMETHODIMP D3D::CreateLight(IDirect3DLight** out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS; *out = new Light(); return D3D_OK;
}
STDMETHODIMP D3D::CreateMaterial(IDirect3DMaterial** out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS; *out = static_cast<IDirect3DMaterial*>(new Material()); return D3D_OK;
}
STDMETHODIMP D3D::CreateMaterial(IDirect3DMaterial2** out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS; *out = static_cast<IDirect3DMaterial2*>(new Material()); return D3D_OK;
}
STDMETHODIMP D3D::CreateViewport(IDirect3DViewport** out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS; *out = static_cast<IDirect3DViewport*>(new Viewport()); return D3D_OK;
}
STDMETHODIMP D3D::CreateViewport(IDirect3DViewport2** out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS; *out = new Viewport(); return D3D_OK;
}
STDMETHODIMP D3D::FindDevice(D3DFINDDEVICESEARCH* s, D3DFINDDEVICERESULT* r) { ApiLock apiLock_;
    if (!s || !r) return DDERR_INVALIDPARAMS;
    r->guid = IID_IDirect3DHALDevice;
    FillDeviceDesc(r->ddHwDesc, true);
    FillDeviceDesc(r->ddSwDesc, false);
    return D3D_OK;
}
STDMETHODIMP D3D::CreateDevice(REFCLSID clsid, IDirectDrawSurface* surf, IDirect3DDevice2** out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    Surface* s = Surface::From(surf);
    if (!s) { Log("CreateDevice: unknown surface"); return DDERR_INVALIDPARAMS; }
    { unsigned short cw; __asm__ volatile("fnstcw %0" : "=m"(cw)); Log("FPU control word at device creation: 0x%04x", cw); ApplyD3D5FPUState(); }
    extern bool g_gameSoftwareDevice; g_gameSoftwareDevice = clsid != IID_IDirect3DHALDevice;   // (the game's "software" device: drawn the same way, shown as SW on the in-game advanced menu)
    Log("CreateDevice on %dx%d surface (%s, %s)", s->w, s->h, clsid == IID_IDirect3DHALDevice ? "HAL" : "other",
        s->isPrimary ? "front buffer" : s->isBack ? "back buffer" : "offscreen");
    s->isRT = true;
    extern int g_framesSinceDevice; g_framesSinceDevice = 0;
    extern int g_censusFrame;
    if (g_cfg.logLevel >= 2) { g_censusFrame = 1; Log("census: ---- frame 0 (before the first flip)"); }
    *out = new Device(this, s);
    return D3D_OK;
}

// ====================================================================== Light
Light::Light() { RegPtr(static_cast<IDirect3DLight*>(this), this, OT_LIGHT); data.dwSize = sizeof(D3DLIGHT2); }
Light::~Light() { UnregObj(this); }
STDMETHODIMP Light::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirect3DLight) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Light::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Light::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Light::Initialize(IDirect3D*) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Light::SetLight(D3DLIGHT* l) { ApiLock apiLock_;
    if (!l) return DDERR_INVALIDPARAMS;
    DWORD size = l->dwSize;
    memset(&data, 0, sizeof data);
    memcpy(&data, l, size >= sizeof(D3DLIGHT2) ? sizeof(D3DLIGHT2) : sizeof(D3DLIGHT));
    if (size < sizeof(D3DLIGHT2)) data.dwFlags = D3DLIGHT_ACTIVE;       // D3DLIGHT (v1) has no flags: always on
    data.dwSize = sizeof(D3DLIGHT2);
    return D3D_OK;
}
STDMETHODIMP Light::GetLight(D3DLIGHT* l) { ApiLock apiLock_;
    if (!l) return DDERR_INVALIDPARAMS;
    DWORD size = l->dwSize >= sizeof(D3DLIGHT2) ? sizeof(D3DLIGHT2) : sizeof(D3DLIGHT);
    memcpy(l, &data, size); l->dwSize = size;
    return D3D_OK;
}

// ====================================================================== Material
Material::Material() {
    RegPtr(static_cast<IDirect3DMaterial*>(this), this, OT_MATERIAL);
    RegPtr(static_cast<IDirect3DMaterial2*>(this), this, OT_MATERIAL);
    data.dwSize = sizeof data;
}
Material::~Material() {
    if (handle && handle <= s_matHandles.size()) s_matHandles[handle - 1] = nullptr;
    UnregObj(this);
}
STDMETHODIMP Material::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirect3DMaterial) { *ppv = static_cast<IDirect3DMaterial*>(this); AddRef(); return S_OK; }
    if (riid == IID_IDirect3DMaterial2) { *ppv = static_cast<IDirect3DMaterial2*>(this); AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Material::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Material::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Material::Initialize(IDirect3D*) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Material::SetMaterial(D3DMATERIAL* m) { ApiLock apiLock_; if (!m) return DDERR_INVALIDPARAMS; data = *m; data.dwSize = sizeof data; return D3D_OK; }
STDMETHODIMP Material::GetMaterial(D3DMATERIAL* m) { ApiLock apiLock_; if (!m) return DDERR_INVALIDPARAMS; *m = data; return D3D_OK; }
static D3DMATERIALHANDLE MatHandle(Material* m) {
    if (!m->handle) { s_matHandles.push_back(m); m->handle = (D3DMATERIALHANDLE)s_matHandles.size(); }
    return m->handle;
}
STDMETHODIMP Material::GetHandle(IDirect3DDevice*, D3DMATERIALHANDLE* h) { ApiLock apiLock_; if (!h) return DDERR_INVALIDPARAMS; *h = MatHandle(this); return D3D_OK; }
STDMETHODIMP Material::GetHandle(IDirect3DDevice2*, D3DMATERIALHANDLE* h) { ApiLock apiLock_; if (!h) return DDERR_INVALIDPARAMS; *h = MatHandle(this); return D3D_OK; }
STDMETHODIMP Material::Reserve() { ApiLock apiLock_; return D3D_OK; }
STDMETHODIMP Material::Unreserve() { ApiLock apiLock_; return D3D_OK; }

// ====================================================================== Viewport
Viewport::Viewport() { RegPtr(static_cast<IDirect3DViewport2*>(this), this, OT_VIEWPORT); }
Viewport::~Viewport() {
    for (Light* l : lights) l->Release();
    UnregObj(this);
}
STDMETHODIMP Viewport::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirect3DViewport || riid == IID_IDirect3DViewport2) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Viewport::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Viewport::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Viewport::Initialize(IDirect3D*) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Viewport::GetViewport(D3DVIEWPORT* v) { ApiLock apiLock_;
    if (!v) return DDERR_INVALIDPARAMS;
    memset(v, 0, sizeof *v); v->dwSize = sizeof *v;
    v->dwX = vp2.dwX; v->dwY = vp2.dwY; v->dwWidth = vp2.dwWidth; v->dwHeight = vp2.dwHeight;
    v->dvMaxX = vp2.dvClipWidth / 2; v->dvMaxY = vp2.dvClipHeight / 2;
    v->dvScaleX = vp2.dvClipWidth > 0 ? vp2.dwWidth / vp2.dvClipWidth : 1;
    v->dvScaleY = vp2.dvClipHeight > 0 ? vp2.dwHeight / vp2.dvClipHeight : 1;
    v->dvMinZ = vp2.dvMinZ; v->dvMaxZ = vp2.dvMaxZ;
    return D3D_OK;
}
STDMETHODIMP Viewport::SetViewport(D3DVIEWPORT* v) { ApiLock apiLock_;
    if (!v) return DDERR_INVALIDPARAMS;
    memset(&vp2, 0, sizeof vp2); vp2.dwSize = sizeof vp2;
    vp2.dwX = v->dwX; vp2.dwY = v->dwY; vp2.dwWidth = v->dwWidth; vp2.dwHeight = v->dwHeight;
    // D3DVIEWPORT maps x -> centre + x * scale; express that as a clip volume
    float cw = v->dvScaleX != 0 ? v->dwWidth / v->dvScaleX : 2 * v->dvMaxX;
    float ch = v->dvScaleY != 0 ? v->dwHeight / v->dvScaleY : 2 * v->dvMaxY;
    vp2.dvClipWidth = cw; vp2.dvClipHeight = ch;
    vp2.dvClipX = -cw / 2; vp2.dvClipY = ch / 2;
    vp2.dvMinZ = v->dvMinZ; vp2.dvMaxZ = v->dvMaxZ;
    haveVP = true;
    return D3D_OK;
}
STDMETHODIMP Viewport::GetViewport2(D3DVIEWPORT2* v) { ApiLock apiLock_; if (!v) return DDERR_INVALIDPARAMS; *v = vp2; return D3D_OK; }
STDMETHODIMP Viewport::SetViewport2(D3DVIEWPORT2* v) { ApiLock apiLock_;
    if (!v) return DDERR_INVALIDPARAMS;
    vp2 = *v; vp2.dwSize = sizeof vp2; haveVP = true;
    return D3D_OK;
}
STDMETHODIMP Viewport::TransformVertices(DWORD, D3DTRANSFORMDATA*, DWORD, DWORD* off) { ApiLock apiLock_;
    UNIMPL("Viewport::TransformVertices"); if (off) *off = 0; return D3D_OK;
}
STDMETHODIMP Viewport::LightElements(DWORD, D3DLIGHTDATA*) { ApiLock apiLock_; UNIMPL("Viewport::LightElements"); return DDERR_UNSUPPORTED; }
STDMETHODIMP Viewport::SetBackground(D3DMATERIALHANDLE h) { ApiLock apiLock_; background = h; return D3D_OK; }
STDMETHODIMP Viewport::GetBackground(D3DMATERIALHANDLE* h, WINBOOL* valid) { ApiLock apiLock_;
    if (h) *h = background; if (valid) *valid = background != 0; return D3D_OK;
}
STDMETHODIMP Viewport::SetBackgroundDepth(IDirectDrawSurface*) { ApiLock apiLock_; UNIMPL("Viewport::SetBackgroundDepth"); return D3D_OK; }
STDMETHODIMP Viewport::GetBackgroundDepth(IDirectDrawSurface** s, WINBOOL* valid) { ApiLock apiLock_; if (s) *s = nullptr; if (valid) *valid = FALSE; return D3D_OK; }

STDMETHODIMP Viewport::Clear(DWORD count, D3DRECT* rects, DWORD flags) { ApiLock apiLock_;
    if (!dev || !dev->target) return D3D_OK;
    Surface* t = dev->target;
    t->SyncToGPU();
    if (!t->gpu.tex) return D3D_OK;
    Surface* z = t->GetZBuffer();
    GpuDepth* ds = nullptr;
    if (z) {
        if (!z->depth.d || z->depth.w != t->w || z->depth.h != t->h) g_rend.CreateDepth(z->depth, t->w, t->h);
        ds = &z->depth;
    }
    uint32_t color = 0;
    if (Material* m = MaterialFromHandle(background)) {
        const D3DCOLORVALUE& c = m->data.diffuse;
        auto b = [](float v) { return (uint32_t)(v < 0 ? 0 : v > 1 ? 255 : v * 255 + 0.5f); };
        color = 0xFF000000 | (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
    }
    bool clrColor = (flags & D3DCLEAR_TARGET) != 0, clrZ = (flags & D3DCLEAR_ZBUFFER) != 0;
    extern int g_censusFrame;
    if (g_censusFrame > 0) Log("census: viewport clear flags=%lx count=%lu vp=%lu,%lu %lux%lu", flags, count, vp2.dwX, vp2.dwY, vp2.dwWidth, vp2.dwHeight);
    if (dev->InSubView(vp2)) {
        // a doorway's viewport inside the widescreen 3D view: clear the matching area there
        GpuTex* sc = g_rend.Scene();
        double sx = sc->w / (double)t->w, sy = sc->h / (double)g_rend.MainViewHeight();
        auto clr = [&](LONG x1, LONG y1, LONG x2, LONG y2) {
            RECT r = { (LONG)floor(x1 * sx), (LONG)floor(y1 * sy), (LONG)ceil(x2 * sx), (LONG)ceil(y2 * sy) };
            g_rend.ClearRect(sc, g_rend.SceneDepth(), &r, clrColor, color, clrZ, 1.0f);
        };
        if (!count || !rects) clr(vp2.dwX, vp2.dwY, vp2.dwX + vp2.dwWidth, vp2.dwY + vp2.dwHeight);
        else for (DWORD i = 0; i < count; i++) clr(rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2);
        return D3D_OK;
    }
    if (dev->IsMainView(vp2)) {
        // widescreen: the clear applies to the full-width 3D view
        dev->BeginWideFrame();
        g_rend.ClearRect(g_rend.Scene(), g_rend.SceneDepth(), nullptr, clrColor, color, clrZ, 1.0f);
        t->gpuNewer = true;
        return D3D_OK;
    }
    if (!count || !rects) {
        RECT r = { (LONG)vp2.dwX, (LONG)vp2.dwY, (LONG)(vp2.dwX + vp2.dwWidth), (LONG)(vp2.dwY + vp2.dwHeight) };
        g_rend.ClearRect(&t->gpu, ds, &r, clrColor, color, clrZ, 1.0f);
    } else {
        for (DWORD i = 0; i < count; i++) {
            RECT r = { rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
            g_rend.ClearRect(&t->gpu, ds, &r, clrColor, color, clrZ, 1.0f);
        }
    }
    if (clrColor) t->gpuNewer = true;
    return D3D_OK;
}
STDMETHODIMP Viewport::AddLight(IDirect3DLight* l) { ApiLock apiLock_;
    Light* lt = (Light*)LookupPtr(l, OT_LIGHT);
    if (!lt) return DDERR_INVALIDPARAMS;
    lt->AddRef(); lights.push_back(lt); lt->vp = this;
    return D3D_OK;
}
STDMETHODIMP Viewport::DeleteLight(IDirect3DLight* l) { ApiLock apiLock_;
    Light* lt = (Light*)LookupPtr(l, OT_LIGHT);
    for (size_t i = 0; i < lights.size(); i++) if (lights[i] == lt) { lights.erase(lights.begin() + i); lt->vp = nullptr; lt->Release(); return D3D_OK; }
    return DDERR_INVALIDPARAMS;
}
STDMETHODIMP Viewport::NextLight(IDirect3DLight* ref, IDirect3DLight** out, DWORD flags) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    if (lights.empty()) return D3DERR_NOVIEWPORTS;
    size_t idx = 0;
    if (flags & D3DNEXT_HEAD) idx = 0;
    else if (flags & D3DNEXT_TAIL) idx = lights.size() - 1;
    else {
        Light* r = (Light*)LookupPtr(ref, OT_LIGHT);
        size_t i = 0; for (; i < lights.size(); i++) if (lights[i] == r) break;
        if (i + 1 >= lights.size()) return D3DERR_NOVIEWPORTS;
        idx = i + 1;
    }
    lights[idx]->AddRef(); *out = lights[idx];
    return D3D_OK;
}

// ====================================================================== Device
Device::Device(D3D* owner, Surface* rt) : d3d(owner), target(rt) {
    RegPtr(static_cast<IDirect3DDevice2*>(this), this, OT_DEVICE);
    d3d->AddRef();
    target->AddRef();
    Identity(world); Identity(view); Identity(proj);
    // D3D5 defaults
    rs[D3DRENDERSTATE_TEXTUREADDRESS] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_TEXTUREADDRESSU] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_TEXTUREADDRESSV] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = TRUE;
    rs[D3DRENDERSTATE_ZENABLE] = rt->GetZBuffer() ? TRUE : FALSE;
    rs[D3DRENDERSTATE_FILLMODE] = D3DFILL_SOLID;
    rs[D3DRENDERSTATE_SHADEMODE] = D3DSHADE_GOURAUD;
    rs[D3DRENDERSTATE_ZWRITEENABLE] = TRUE;
    rs[D3DRENDERSTATE_TEXTUREMAG] = D3DFILTER_NEAREST;
    rs[D3DRENDERSTATE_TEXTUREMIN] = D3DFILTER_NEAREST;
    rs[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
    rs[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
    rs[D3DRENDERSTATE_TEXTUREMAPBLEND] = D3DTBLEND_MODULATE;
    rs[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
    rs[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
    rs[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs[D3DRENDERSTATE_FOGTABLEMODE] = D3DFOG_NONE;
    float one = 1.0f; memcpy(&rs[D3DRENDERSTATE_FOGTABLEEND], &one, 4); memcpy(&rs[D3DRENDERSTATE_FOGTABLEDENSITY], &one, 4);
    ls[D3DLIGHTSTATE_COLORMODEL] = D3DCOLOR_RGB;
}
Device::~Device() {
    for (Viewport* v : viewports) { v->dev = nullptr; v->Release(); }
    target->Release();
    d3d->Release();
    UnregObj(this);
}
STDMETHODIMP Device::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirect3DDevice2) { *ppv = this; AddRef(); return S_OK; }
    Log("Device::QueryInterface unknown IID {%08lx}", riid.Data1);
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Device::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Device::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Device::GetCaps(D3DDEVICEDESC* hal, D3DDEVICEDESC* hel) { ApiLock apiLock_;
    D3DDEVICEDESC a, b; FillDeviceDesc(a, true); FillDeviceDesc(b, false);
    if (hal) { DWORD s = hal->dwSize && hal->dwSize < sizeof a ? hal->dwSize : sizeof a; memcpy(hal, &a, s); hal->dwSize = s; }
    if (hel) { DWORD s = hel->dwSize && hel->dwSize < sizeof b ? hel->dwSize : sizeof b; memcpy(hel, &b, s); hel->dwSize = s; }
    return D3D_OK;
}
STDMETHODIMP Device::SwapTextureHandles(IDirect3DTexture2*, IDirect3DTexture2*) { ApiLock apiLock_; UNIMPL("Device::SwapTextureHandles"); return D3D_OK; }
STDMETHODIMP Device::GetStats(D3DSTATS* s) { ApiLock apiLock_; if (s) { DWORD sz = s->dwSize; memset(s, 0, sz ? sz : sizeof *s); s->dwSize = sz; } return D3D_OK; }
STDMETHODIMP Device::AddViewport(IDirect3DViewport2* v) { ApiLock apiLock_;
    Viewport* vp = (Viewport*)LookupPtr(v, OT_VIEWPORT);
    if (!vp) return DDERR_INVALIDPARAMS;
    vp->AddRef(); vp->dev = this; viewports.push_back(vp);
    return D3D_OK;
}
STDMETHODIMP Device::DeleteViewport(IDirect3DViewport2* v) { ApiLock apiLock_;
    Viewport* vp = (Viewport*)LookupPtr(v, OT_VIEWPORT);
    for (size_t i = 0; i < viewports.size(); i++) if (viewports[i] == vp) {
        viewports.erase(viewports.begin() + i);
        if (curVP == vp) curVP = nullptr;
        vp->dev = nullptr; vp->Release();
        return D3D_OK;
    }
    return DDERR_INVALIDPARAMS;
}
STDMETHODIMP Device::NextViewport(IDirect3DViewport2* ref, IDirect3DViewport2** out, DWORD flags) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    if (viewports.empty()) return D3DERR_NOVIEWPORTS;
    size_t idx = 0;
    if (flags & D3DNEXT_TAIL) idx = viewports.size() - 1;
    else if (!(flags & D3DNEXT_HEAD)) {
        Viewport* r = (Viewport*)LookupPtr(ref, OT_VIEWPORT);
        size_t i = 0; for (; i < viewports.size(); i++) if (viewports[i] == r) break;
        if (i + 1 >= viewports.size()) return D3DERR_NOVIEWPORTS;
        idx = i + 1;
    }
    viewports[idx]->AddRef(); *out = viewports[idx];
    return D3D_OK;
}

STDMETHODIMP Device::EnumTextureFormats(LPD3DENUMTEXTUREFORMATSCALLBACK cb, void* ctx) { ApiLock apiLock_;
    if (!cb) return DDERR_INVALIDPARAMS;
    struct F { DWORD bpp, r, g, b, a; } fmts[] = {
        { 16, 0xF800, 0x07E0, 0x001F, 0 },        // 565
        { 16, 0x7C00, 0x03E0, 0x001F, 0x8000 },   // 1555
        { 16, 0x0F00, 0x00F0, 0x000F, 0xF000 },   // 4444
        { 16, 0x7C00, 0x03E0, 0x001F, 0 },        // 555
    };
    for (auto& f : fmts) {
        DDSURFACEDESC d = {};
        d.dwSize = sizeof d;
        d.dwFlags = DDSD_PIXELFORMAT | DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        PixFmt p; p.bpp = f.bpp; p.rMask = f.r; p.gMask = f.g; p.bMask = f.b; p.aMask = f.a;
        PixFmtToDD(p, d.ddpfPixelFormat);
        if (cb(&d, ctx) == DDENUMRET_CANCEL) return D3D_OK;
    }
    return D3D_OK;
}
STDMETHODIMP Device::BeginScene() { ApiLock apiLock_; inScene = true; return D3D_OK; }
STDMETHODIMP Device::EndScene() { ApiLock apiLock_; inScene = false; return D3D_OK; }
STDMETHODIMP Device::GetDirect3D(IDirect3D2** out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    d3d->AddRef(); *out = static_cast<IDirect3D2*>(d3d); return D3D_OK;
}
STDMETHODIMP Device::SetCurrentViewport(IDirect3DViewport2* v) { ApiLock apiLock_;
    Viewport* vp = (Viewport*)LookupPtr(v, OT_VIEWPORT);
    if (!vp) return DDERR_INVALIDPARAMS;
    if (vp->dev != this) { AddViewport(v); }
    curVP = vp;
    return D3D_OK;
}
STDMETHODIMP Device::GetCurrentViewport(IDirect3DViewport2** out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    if (!curVP) { *out = nullptr; return D3DERR_NOCURRENTVIEWPORT; }
    curVP->AddRef(); *out = curVP; return D3D_OK;
}
STDMETHODIMP Device::SetRenderTarget(IDirectDrawSurface* s, DWORD) { ApiLock apiLock_;
    Surface* t = Surface::From(s);
    if (!t) return DDERR_INVALIDPARAMS;
    t->AddRef(); target->Release(); target = t; t->isRT = true;
    return D3D_OK;
}
STDMETHODIMP Device::GetRenderTarget(IDirectDrawSurface** out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    target->AddRef(); *out = target->As1(); return D3D_OK;
}

// ---------------------------------------------------------------- render state
STDMETHODIMP Device::GetRenderState(D3DRENDERSTATETYPE t, LPDWORD v) { ApiLock apiLock_;
    if (!v || (DWORD)t >= 256) return DDERR_INVALIDPARAMS;
    *v = rs[t]; return D3D_OK;
}
STDMETHODIMP Device::SetRenderState(D3DRENDERSTATETYPE t, DWORD v) { ApiLock apiLock_;
    if ((DWORD)t >= 256) return DDERR_INVALIDPARAMS;
    rs[t] = v;
    if (t == D3DRENDERSTATE_TEXTUREADDRESS) { rs[D3DRENDERSTATE_TEXTUREADDRESSU] = v; rs[D3DRENDERSTATE_TEXTUREADDRESSV] = v; }
    if (g_cfg.logLevel >= 2) LogOnce(("rs" + std::to_string((int)t)).c_str(), "render state %d first set to 0x%lx", (int)t, v);
    return D3D_OK;
}
STDMETHODIMP Device::GetLightState(D3DLIGHTSTATETYPE t, LPDWORD v) { ApiLock apiLock_;
    if (!v || (DWORD)t >= 16) return DDERR_INVALIDPARAMS;
    *v = ls[t]; return D3D_OK;
}
STDMETHODIMP Device::SetLightState(D3DLIGHTSTATETYPE t, DWORD v) { ApiLock apiLock_;
    if ((DWORD)t >= 16) return DDERR_INVALIDPARAMS;
    ls[t] = v; return D3D_OK;
}
static D3DMATRIX* Pick(Device* d, D3DTRANSFORMSTATETYPE t) {
    if (t == D3DTRANSFORMSTATE_WORLD) return &d->world;
    if (t == D3DTRANSFORMSTATE_VIEW) return &d->view;
    if (t == D3DTRANSFORMSTATE_PROJECTION) return &d->proj;
    return nullptr;
}
STDMETHODIMP Device::SetTransform(D3DTRANSFORMSTATETYPE t, D3DMATRIX* m) { ApiLock apiLock_;
    D3DMATRIX* d = Pick(this, t); if (!d || !m) return DDERR_INVALIDPARAMS; *d = *m; return D3D_OK;
}
STDMETHODIMP Device::GetTransform(D3DTRANSFORMSTATETYPE t, D3DMATRIX* m) { ApiLock apiLock_;
    D3DMATRIX* d = Pick(this, t); if (!d || !m) return DDERR_INVALIDPARAMS; *m = *d; return D3D_OK;
}
STDMETHODIMP Device::MultiplyTransform(D3DTRANSFORMSTATETYPE t, D3DMATRIX* m) { ApiLock apiLock_;
    D3DMATRIX* d = Pick(this, t); if (!d || !m) return DDERR_INVALIDPARAMS;
    D3DMATRIX r; MatMul(*m, *d, r); *d = r; return D3D_OK;
}
STDMETHODIMP Device::SetClipStatus(D3DCLIPSTATUS*) { ApiLock apiLock_; return D3D_OK; }
STDMETHODIMP Device::GetClipStatus(D3DCLIPSTATUS* s) { ApiLock apiLock_; if (s) memset(s, 0, sizeof *s); return D3D_OK; }

// ---------------------------------------------------------------- drawing
static void ColorValue(const D3DCOLORVALUE& c, float* o) { o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = c.a; }

static uint32_t g_censusTexHash = 0;
bool ExpSceneDraw(RState& st, gpu::Topology topo, const UVert* v, UINT nv, const uint16_t* idx, UINT ni,
                  const float* world, const float* view);   // pixellight.cpp
static bool g_texSkyGradient = false;     // the bound texture is a painted sky gradient (SKY DOME)
static bool g_texWater = false;           // the bound texture is one of the missions' water (WATER: SHADER)
extern void* g_skyLayer;
void Device::BuildState(RState& st, int vtype) {
    st.vtype = vtype;
    st.zEnable = rs[D3DRENDERSTATE_ZENABLE] != 0;
    st.zWrite = rs[D3DRENDERSTATE_ZWRITEENABLE] != 0;
    st.zFunc = rs[D3DRENDERSTATE_ZFUNC] ? rs[D3DRENDERSTATE_ZFUNC] : D3DCMP_LESSEQUAL;
    st.blendEnable = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
    st.srcBlend = rs[D3DRENDERSTATE_SRCBLEND] ? rs[D3DRENDERSTATE_SRCBLEND] : D3DBLEND_ONE;
    st.dstBlend = rs[D3DRENDERSTATE_DESTBLEND] ? rs[D3DRENDERSTATE_DESTBLEND] : D3DBLEND_ZERO;
    st.cull = rs[D3DRENDERSTATE_CULLMODE] ? rs[D3DRENDERSTATE_CULLMODE] : D3DCULL_CCW;
    st.fill = rs[D3DRENDERSTATE_FILLMODE] ? rs[D3DRENDERSTATE_FILLMODE] : D3DFILL_SOLID;
    st.flat = rs[D3DRENDERSTATE_SHADEMODE] == D3DSHADE_FLAT;
    st.zBias = (float)rs[D3DRENDERSTATE_ZBIAS];
    if (rs[D3DRENDERSTATE_ZBIAS]) { char k[32]; snprintf(k, sizeof k, "zbias-%lu", rs[D3DRENDERSTATE_ZBIAS]); LogOnce(k, "the game uses depth bias %lu", rs[D3DRENDERSTATE_ZBIAS]); }
    st.magFilter = rs[D3DRENDERSTATE_TEXTUREMAG];
    st.minFilter = rs[D3DRENDERSTATE_TEXTUREMIN];
    st.addressU = rs[D3DRENDERSTATE_TEXTUREADDRESSU] ? rs[D3DRENDERSTATE_TEXTUREADDRESSU] : D3DTADDRESS_WRAP;
    st.addressV = rs[D3DRENDERSTATE_TEXTUREADDRESSV] ? rs[D3DRENDERSTATE_TEXTUREADDRESSV] : D3DTADDRESS_WRAP;
    st.texBlend = rs[D3DRENDERSTATE_TEXTUREMAPBLEND] ? rs[D3DRENDERSTATE_TEXTUREMAPBLEND] : D3DTBLEND_MODULATE;
    st.colorKey = rs[D3DRENDERSTATE_COLORKEYENABLE] != 0;
    st.alphaTest = rs[D3DRENDERSTATE_ALPHATESTENABLE] != 0;
    st.alphaFunc = rs[D3DRENDERSTATE_ALPHAFUNC] ? rs[D3DRENDERSTATE_ALPHAFUNC] : D3DCMP_ALWAYS;
    DWORD aref = rs[D3DRENDERSTATE_ALPHAREF];
    st.alphaRef = aref <= 255 ? aref / 255.0f : aref / 65536.0f;     // DX5 used 16.16 fixed point, later 0..255
    st.specular = rs[D3DRENDERSTATE_SPECULARENABLE] != 0;
    st.fogEnable = rs[D3DRENDERSTATE_FOGENABLE] != 0;
    st.fogTableMode = rs[D3DRENDERSTATE_FOGTABLEMODE];
    st.fogStart = F(rs[D3DRENDERSTATE_FOGTABLESTART]);
    st.fogEnd = F(rs[D3DRENDERSTATE_FOGTABLEEND]);
    st.fogDensity = F(rs[D3DRENDERSTATE_FOGTABLEDENSITY]);
    st.fogColor = rs[D3DRENDERSTATE_FOGCOLOR];
    st.vfogMode = ls[D3DLIGHTSTATE_FOGMODE];
    st.vfogStart = F(ls[D3DLIGHTSTATE_FOGSTART]);
    st.vfogEnd = F(ls[D3DLIGHTSTATE_FOGEND]);
    st.vfogDensity = F(ls[D3DLIGHTSTATE_FOGDENSITY]);

    st.tex = nullptr;
    if (Surface* t = TextureFromHandle(rs[D3DRENDERSTATE_TEXTUREHANDLE])) {
        st.tex = t->GetTexture(false, 0);
        st.texHasAlpha = t->fmt.aMask != 0;
        st.texHasKey = t->hasCkSrc;
        g_censusTexHash = t->contentHash;
        g_texSkyGradient = t->enhKind == 2 && g_cfg.skyDome;
        g_texWater = t->isWater && g_cfg.waterShader;
    } else { g_censusTexHash = 0; g_texSkyGradient = false; g_texWater = false; }

    // viewport
    D3DVIEWPORT2 v = {};
    if (curVP && curVP->haveVP) v = curVP->vp2;
    else { v.dwX = 0; v.dwY = 0; v.dwWidth = target->w; v.dwHeight = target->h; v.dvClipX = -1; v.dvClipY = 1; v.dvClipWidth = 2; v.dvClipHeight = 2; v.dvMinZ = 0; v.dvMaxZ = 1; }
    st.vp.TopLeftX = (float)v.dwX; st.vp.TopLeftY = (float)v.dwY;
    st.vp.Width = (float)v.dwWidth; st.vp.Height = (float)v.dwHeight;
    st.clip[0] = v.dvClipX; st.clip[1] = v.dvClipY;
    st.clip[2] = v.dvClipWidth != 0 ? v.dvClipWidth : 2; st.clip[3] = v.dvClipHeight != 0 ? v.dvClipHeight : 2;
    st.clipZ[0] = v.dvMinZ; st.clipZ[1] = v.dvMaxZ != v.dvMinZ ? v.dvMaxZ : v.dvMinZ + 1;

    if (vtype != 0) {
        D3DMATRIX wv; MatMul(world, view, wv);
        memcpy(st.wv, &wv._11, 64);
        memcpy(st.proj, &proj._11, 64);
    }
    st.lighting = false; st.numLights = 0;
    if (vtype == 2) {
        st.lighting = true;
        DWORD amb = ls[D3DLIGHTSTATE_AMBIENT];
        st.ambient[0] = ((amb >> 16) & 0xFF) / 255.0f; st.ambient[1] = ((amb >> 8) & 0xFF) / 255.0f;
        st.ambient[2] = (amb & 0xFF) / 255.0f; st.ambient[3] = 1;
        if (Material* m = MaterialFromHandle(ls[D3DLIGHTSTATE_MATERIAL])) {
            ColorValue(m->data.diffuse, st.matDiffuse); ColorValue(m->data.ambient, st.matAmbient);
            ColorValue(m->data.specular, st.matSpecular); ColorValue(m->data.emissive, st.matEmissive);
            st.matPower = m->data.power;
        }
        if (curVP) {
            for (Light* l : curVP->lights) {
                if (st.numLights >= 8) break;
                const D3DLIGHT2& d = l->data;
                if (!(d.dwFlags & D3DLIGHT_ACTIVE)) continue;
                GpuLight& g = st.lights[st.numLights++];
                memset(&g, 0, sizeof g);
                g.diffuse[0] = d.dcvColor.r; g.diffuse[1] = d.dcvColor.g; g.diffuse[2] = d.dcvColor.b; g.diffuse[3] = 1;
                if (!(d.dwFlags & D3DLIGHT_NO_SPECULAR)) memcpy(g.specular, g.diffuse, 16);
                const float* V = &view._11;
                float px = d.dvPosition.x, py = d.dvPosition.y, pz = d.dvPosition.z;
                g.pos[0] = px * V[0] + py * V[4] + pz * V[8] + V[12];
                g.pos[1] = px * V[1] + py * V[5] + pz * V[9] + V[13];
                g.pos[2] = px * V[2] + py * V[6] + pz * V[10] + V[14];
                float dx = d.dvDirection.x, dy = d.dvDirection.y, dz = d.dvDirection.z;
                g.dir[0] = dx * V[0] + dy * V[4] + dz * V[8];
                g.dir[1] = dx * V[1] + dy * V[5] + dz * V[9];
                g.dir[2] = dx * V[2] + dy * V[6] + dz * V[10];
                g.dir[3] = d.dvRange;
                g.pos[3] = d.dltType == D3DLIGHT_SPOT ? 2.0f : (d.dltType == D3DLIGHT_DIRECTIONAL || d.dltType == D3DLIGHT_PARALLELPOINT) ? 3.0f : 1.0f;
                g.atten[0] = d.dvAttenuation0; g.atten[1] = d.dvAttenuation1; g.atten[2] = d.dvAttenuation2; g.atten[3] = d.dvFalloff;
                if (g.atten[0] == 0 && g.atten[1] == 0 && g.atten[2] == 0) g.atten[0] = 1;
                g.spot[0] = cosf(d.dvTheta / 2); g.spot[1] = cosf(d.dvPhi / 2); g.spot[2] = 1;
            }
        }
    }
}

// Widescreen applies to the game's main 3D view: a viewport starting at the top-left corner
// of the back buffer and spanning its full width (640x360 in missions).
// Once a frame's main view has begun, a full-width viewport at the top that is less tall is a
// doorway's viewport (a doorway that spans the view's width), not the main view: it must stay
// clipped to its own area (drawn as the main view it was unclipped and stretched over the whole
// 3D view, putting other rooms' walls and railings in front of the scene).
bool Device::IsMainView(const D3DVIEWPORT2& v) const {
    if (!(target && target->isBack && g_rend.ExtendedView() &&
          v.dwX == 0 && v.dwY == 0 && (int)v.dwWidth == target->w && (int)v.dwHeight <= target->h && v.dwHeight >= 100)) return false;
    if (target->wideThisFrame && g_rend.MainViewHeight() > 0 && (int)v.dwHeight < g_rend.MainViewHeight()) {
        LogOnce("fullwidthdoor", "doorway viewport across the full width (%lux%lu): drawn clipped to its area", v.dwWidth, v.dwHeight);
        return false;
    }
    return true;
}

// A smaller viewport inside the 3D view during a widescreen frame. The game draws the rooms
// seen through each doorway with a viewport the size of the doorway; those belong in the
// widescreen 3D picture too, at the matching place.
bool Device::InSubView(const D3DVIEWPORT2& v) const {
    if (!target || !target->isBack || !target->wideThisFrame || !g_rend.ExtendedView()) return false;
    if (IsMainView(v) || !v.dwWidth || !v.dwHeight) return false;
    return v.dwX + v.dwWidth <= (DWORD)target->w && v.dwY + v.dwHeight <= (DWORD)g_rend.MainViewHeight();
}

float g_sceneTop = 0, g_sceneHeight = 0.75f;

// First widescreen draw of a frame: size the 3D target and make the matching area of the
// 4:3 layer transparent so the wide 3D view shows through.
extern unsigned g_flipCount;
static unsigned s_wideFrame = 0;
void MenuLeaveOptions();
void Device::BeginWideFrame() {
    MenuLeaveOptions();                    // a mission's 3D view: not on the Options screen
    {   // note when the 3D view comes back after a pause (a mission finished loading, etc.)
        static DWORD last3D = 0; DWORD now = plat::TickCount();
        if (!last3D || now - last3D > 3000) {
            double unix = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            Log("3D view shown again (unix time %.1f)", unix);
            // (timing: the game sets up its screen again as a mission starts loading)
            extern uint64_t g_ddrawReleasedMicros;
            if (g_ddrawReleasedMicros) {
                double s = (plat::Micros() - g_ddrawReleasedMicros) / 1e6;
                if (s < 300) Log("timing: mission loaded in %.2f s (from the game setting up its screen to the 3D view)", s);
                g_ddrawReleasedMicros = 0;
            }
            void PadMissionStarted(); PadMissionStarted();
            void CDAudioMissionStarted(); CDAudioMissionStarted();
        }
        last3D = now;
    }
    // (again, if 2D drawing covered the 3D area since: the game sometimes renders twice per frame)
    if (target->wideThisFrame && (target->hasHole || !target->holeFilled)) return;
    target->wideThisFrame = true;
    s_wideFrame++;
    target->hudTop = target->hudBottom = 0;
    target->ptrOn = false;                 // (a new frame: the game draws its pointer again if it shows it)
    target->holeFilled = false;
    target->dimmed = false;
    target->hasHole = true;
    target->sceneSrc = nullptr;            // shows the live 3D view
    D3DVIEWPORT2 v = curVP ? curVP->vp2 : D3DVIEWPORT2{};
    RECT pr; g_rend.GetPresentRect(target->w, target->h, pr);
    int cw, ch; g_rend.ClientSize(cw, ch);
    g_rend.SetMainViewHeight((int)v.dwHeight);
    int sh = ch - g_rend.HudBand(cw, ch);           // the 3D view: whole screen, or above the HUD's band
    if (!g_rend.WideView()) {                       // its place in the 4:3 picture, at the screen's resolution
        cw = pr.right - pr.left;
        sh = (int)((double)v.dwHeight * (pr.bottom - pr.top) / target->h + 0.5);
    }
    g_rend.EnsureScene(cw, sh);
    g_sceneTop = (float)v.dwY / target->h;
    g_sceneHeight = (float)v.dwHeight / target->h;
    RECT r = { 0, 0, (LONG)v.dwWidth, (LONG)v.dwHeight };
    g_rend.ClearRect(&target->gpu, nullptr, &r, true, 0x00000000, false, 1.0f);
}

void Device::Draw(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, const void* verts, DWORD nv, const WORD* idx, DWORD ni) {
    if (!verts || nv == 0 || !target) return;
    if (!g_rend.Ready()) return;
    target->SyncToGPU();
    if (!target->gpu.tex) return;
    Surface* z = target->GetZBuffer();
    GpuDepth* ds = nullptr;
    if (z) {
        if (!z->depth.d || z->depth.w != target->w || z->depth.h != target->h) g_rend.CreateDepth(z->depth, target->w, target->h);
        ds = &z->depth;
    }

    int vtype = vt == D3DVT_TLVERTEX ? 0 : vt == D3DVT_LVERTEX ? 1 : 2;
    if (vt != D3DVT_TLVERTEX && vt != D3DVT_LVERTEX && vt != D3DVT_VERTEX) { LogOnce("badvt", "unknown vertex type %d", (int)vt); return; }
    // convert vertices
    scratch.resize(nv);
    const uint8_t* src = (const uint8_t*)verts;
    for (DWORD i = 0; i < nv; i++, src += 32) {
        UVert& u = scratch[i];
        const float* f = (const float*)src;
        const DWORD* dw = (const DWORD*)src;
        if (vtype == 0) {            // D3DTLVERTEX: sx sy sz rhw color specular tu tv
            u.x = f[0]; u.y = f[1]; u.z = f[2]; u.w = f[3];
            u.nx = u.ny = u.nz = 0;
            u.diffuse = dw[4]; u.specular = dw[5]; u.u = f[6]; u.v = f[7];
        } else if (vtype == 1) {     // D3DLVERTEX: x y z reserved color specular tu tv
            u.x = f[0]; u.y = f[1]; u.z = f[2]; u.w = 1;
            u.nx = u.ny = u.nz = 0;
            u.diffuse = dw[4]; u.specular = dw[5]; u.u = f[6]; u.v = f[7];
        } else {                     // D3DVERTEX: x y z nx ny nz tu tv
            u.x = f[0]; u.y = f[1]; u.z = f[2]; u.w = 1;
            u.nx = f[3]; u.ny = f[4]; u.nz = f[5];
            u.diffuse = 0xFFFFFFFF; u.specular = 0xFF000000; u.u = f[6]; u.v = f[7];
        }
    }

    gpu::Topology topo;
    const uint16_t* ind = idx;
    UINT nind = idx ? ni : 0;
    switch (pt) {
    case D3DPT_POINTLIST: topo = gpu::Topology::Points; break;
    case D3DPT_LINELIST: topo = gpu::Topology::Lines; break;
    case D3DPT_LINESTRIP: topo = gpu::Topology::LineStrip; break;
    case D3DPT_TRIANGLELIST: topo = gpu::Topology::Triangles; break;
    case D3DPT_TRIANGLESTRIP: topo = gpu::Topology::TriangleStrip; break;
    case D3DPT_TRIANGLEFAN: {
        // no fans on today's graphics cards: expand to a triangle list (first vertex is the hub)
        topo = gpu::Topology::Triangles;
        UINT count = idx ? ni : nv;
        scratchIdx.clear();
        if (count >= 3) {
            scratchIdx.reserve((count - 2) * 3);
            for (UINT i = 1; i + 1 < count; i++) {
                scratchIdx.push_back(idx ? idx[0] : 0);
                scratchIdx.push_back(idx ? idx[i] : (uint16_t)i);
                scratchIdx.push_back(idx ? idx[i + 1] : (uint16_t)(i + 1));
            }
        }
        ind = scratchIdx.data(); nind = (UINT)scratchIdx.size();
        if (!nind) return;
        break;
    }
    default: LogOnce("badpt", "unknown primitive type %d", (int)pt); return;
    }
    RState st;
    BuildState(st, vtype);

    if (vtype == 1 && g_texSkyGradient && nv >= 5 && nv <= 64) {
        // SKY DOME: a painted sky gradient on the game's sky tent (a peak over a ring, the
        // picture's rows running from the ring up to the peak) is drawn by height above the
        // horizon instead (see SkyGradientUV), round and smooth, with no seams or peak
        int top = 0;
        for (DWORD i = 1; i < nv; i++) if (scratch[i].y > scratch[top].y) top = (int)i;
        double rs = 0, hs = 0; int n = 0;
        for (DWORD i = 0; i < nv; i++) {
            if (scratch[i].y > scratch[top].y - 1.0f) continue;
            double dx = scratch[i].x - scratch[top].x, dz = scratch[i].z - scratch[top].z;
            rs += sqrt(dx * dx + dz * dz); hs += scratch[top].y - scratch[i].y; n++;
        }
        float k = n && rs > 0 ? (float)(hs / rs) : 0.0f;
        if (k > 0.05f && k < 5.0f && st.tex && st.tex->h > 0) {
            float* g = st.skyG;
            g[0] = view._21; g[1] = view._22; g[2] = view._23; g[3] = k;
            g[4] = view._11; g[5] = view._12; g[6] = view._13; g[7] = 0.5f / st.tex->h;
            g[8] = view._31; g[9] = view._32; g[10] = view._33; g[11] = 0;
            st.skyGradient = true;
            LogOnce("skygradient", "sky: painted sky gradient drawn by height above the horizon (tent of %lu vertices, height/radius %.2f)", nv, k);
        }
    }
    if (vtype != 0 && g_texWater && g_cfg.waterTest) {
        // [Debug] WaterTest: the water's texture positions as the game gives them (every 2 s)
        static DWORD last = 0; DWORD now = plat::TickCount();
        if (now - last >= 2000) {
            last = now;
            float u0 = 0, u1 = 0, v0 = 0, v1 = 0; int bad = 0; bool any = false;
            for (DWORD i = 0; i < nv; i++) {
                float u = scratch[i].u, v = scratch[i].v;
                if (!(fabsf(u) < 1e6f && fabsf(v) < 1e6f)) { bad++; continue; }
                if (!any) { u0 = u1 = u; v0 = v1 = v; any = true; }
                u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, v); v1 = std::max(v1, v);
            }
            Log("water: %lu vertices (type %d) at %p: u %.3f..%.3f, v %.3f..%.3f, %d not numbers or too large", nv, vtype, verts, u0, u1, v0, v1, bad);
            if (bad) for (DWORD i = 0, n = 0; i < nv && n < 4; i++)
                if (!(fabsf(scratch[i].u) < 1e6f && fabsf(scratch[i].v) < 1e6f)) {
                    uint32_t bu, bv; memcpy(&bu, &scratch[i].u, 4); memcpy(&bv, &scratch[i].v, 4);
                    Log("water:   vertex %lu: u %08x v %08x (x %.1f y %.1f z %.1f)", i, bu, bv, scratch[i].x, scratch[i].y, scratch[i].z); n++;
                }
        }
    }
    if (vtype != 0 && g_texWater) {
        // WATER: SHADER (see WaterShade): the time, and the ripples' strength and size
        float* w = st.waterP;
        w[3] = (float)fmod((double)plat::Micros() / 1e6, 3600.0);
        w[7] = 1.0f;                                    // ripple strength
        w[4] = (float)g_cfg.waterTest;                  // [Debug] WaterTest: 1 no ripples moving the texture, 2 no ripple shading,
                                                        // 3 no ripple fading by distance (fwidth), 4 no ripples at all
        w[11] = 3.0f;                                   // ripples per texture repeat
        st.water = true;
        LogOnce("water-draw", "water: drawn with WATER: SHADER");
    }
    D3DVIEWPORT2 cv = curVP && curVP->haveVP ? curVP->vp2 : D3DVIEWPORT2{};
    bool wide = curVP && curVP->haveVP && IsMainView(cv);
    GpuTex* rt = &target->gpu;
    if (wide) {
        BeginWideFrame();
        rt = g_rend.Scene();
        ds = g_rend.SceneDepth();
        float k = g_rend.WideFactor(), ky = g_rend.TallFactor();
        st.outVP = { 0, 0, (float)rt->w, (float)rt->h, 0, 1 };
        st.scissor = { 0, 0, rt->w, rt->h };
        float vx = st.vp.TopLeftX, vw = st.vp.Width, vy = st.vp.TopLeftY, vh = st.vp.Height;
        if (vtype == 0) {
            // Pre-projected vertices: wide ones (sky) stretch across the view; small ones
            // (crosshair, flares) keep their shape and only have their position spread out.
            float minx = scratch[0].x, maxx = scratch[0].x;
            for (DWORD i = 1; i < nv; i++) { if (scratch[i].x < minx) minx = scratch[i].x; if (scratch[i].x > maxx) maxx = scratch[i].x; }
            float miny = scratch[0].y, maxy = scratch[0].y;
            for (DWORD i = 1; i < nv; i++) { if (scratch[i].y < miny) miny = scratch[i].y; if (scratch[i].y > maxy) maxy = scratch[i].y; }
            bool big = maxx - minx > 0.5f * vw;
            { extern int g_censusFrame; extern void* g_skyLayer;
              if (g_censusFrame > 0) Log("census:   TL %s x %.1f..%.1f y %.1f..%.1f z %.4f rhw %.5f sky=%d vp %.0fx%.0f", big ? "big" : "small", minx, maxx, miny, maxy, scratch[0].z, scratch[0].w, g_skyLayer ? 1 : 0, vw, vh); }
            if (big) {                          // the sky: stretched over the whole view
                st.tl[0] = 2.0f / vw; st.tl[1] = -1.0f - vx * st.tl[0];
                st.tl[2] = -2.0f / vh; st.tl[3] = 1.0f + vy * 2.0f / vh;
                extern void* g_skyLayer;
                if (g_skyLayer && proj._11 != 0 && proj._22 != 0) {
                    // the cloud layer: on a dome (see SkyDomeUV); the projection's scale, the
                    // layer's texture scale and drift
                    const float* L = (const float*)g_skyLayer;
                    float mult = L[0x108 / 4];
                    if (!(mult > 0.01f && mult < 100.0f)) mult = 1.0f;
                    // the dome is fixed in the world, like the real sky: turning the camera
                    // moves it across the screen exactly as the scenery moves; its clouds drift
                    // on their own (camera rotation rows from the view matrix)
                    float* w = st.wv;
                    w[0] = view._11; w[1] = view._12; w[2] = view._13; w[3] = 0;
                    w[4] = view._21; w[5] = view._22; w[6] = view._23; w[7] = 0;
                    w[8] = view._31; w[9] = view._32; w[10] = view._33; w[11] = 0;
                    // the projection as the scenery uses it: x/z = (ndc.x * _34 - _31) / _11, and
                    // likewise for y (the game's matrix divides by 1.26 z, not z)
                    w[12] = proj._11; w[13] = proj._22; w[14] = 2.0f * mult; w[15] = proj._34 != 0 ? proj._34 : 1.0f;
                    // the clouds drift at half the layer's own speed on the dome: the drift is
                    // followed step by step (a step of more than half the texture is the game
                    // wrapping its offset round, not movement) and half of each step is kept
                    static const void* s_driftLayer = nullptr;
                    static float s_driftPrev[2], s_drift[2];
                    const float cur[2] = { L[0x110 / 4], L[0x118 / 4] };
                    if (s_driftLayer != g_skyLayer) {
                        s_driftLayer = g_skyLayer;
                        for (int k = 0; k < 2; k++) { s_driftPrev[k] = cur[k]; s_drift[k] = cur[k] * 0.5f; }
                    }
                    for (int k = 0; k < 2; k++) {
                        float step = cur[k] - s_driftPrev[k];
                        if (!(step > -0.5f && step < 0.5f)) step = 0;
                        s_driftPrev[k] = cur[k];
                        s_drift[k] += step * 0.5f;
                        s_drift[k] -= floorf(s_drift[k]);
                    }
                    st.proj[0] = s_drift[0]; st.proj[1] = s_drift[1]; st.proj[2] = proj._31; st.proj[3] = proj._32;
                    st.skyDome = g_cfg.skyDome != 0;
                    if (st.skyDome) LogOnce("skydome", "sky: cloud layer drawn on a dome (texture scale %.2f)", mult);
                }
            } else {
                // small items (crosshair, flares): position spread over the wider/taller view,
                // shape kept, and sized like the rest of the 2D overlay
                float r = g_rend.TLScale();
                float cx = (minx + maxx) * 0.5f, cy = (miny + maxy) * 0.5f;
                st.tl[0] = 2.0f / (vw * k) * r;
                st.tl[1] = ((cx - vx) / vw * 2.0f - 1.0f) - cx * st.tl[0];
                st.tl[2] = -2.0f / (vh * (ky > 1.0f ? ky : 1.0f)) * r;
                st.tl[3] = (1.0f - (cy - vy) / vh * 2.0f) - cy * st.tl[2];
            }
        }
    } else if (curVP && curVP->haveVP && InSubView(cv)) {
        // a doorway's viewport: draw into the 3D view at the matching (scaled) place
        wide = true;
        rt = g_rend.Scene();
        ds = g_rend.SceneDepth();
        float sx = rt->w / (float)target->w, sy = rt->h / (float)g_rend.MainViewHeight();
        st.scissor = { (LONG)floorf(cv.dwX * sx), (LONG)floorf(cv.dwY * sy),
                       (LONG)ceilf((cv.dwX + cv.dwWidth) * sx), (LONG)ceilf((cv.dwY + cv.dwHeight) * sy) };
        if (vtype == 0) {
            st.outVP = { 0, 0, (float)rt->w, (float)rt->h, 0, 1 };
            st.tl[0] = 2.0f / target->w; st.tl[1] = -1.0f;
            st.tl[2] = -2.0f / g_rend.MainViewHeight(); st.tl[3] = 1.0f;
        } else {
            st.outVP = { st.vp.TopLeftX * sx, st.vp.TopLeftY * sy, st.vp.Width * sx, st.vp.Height * sy, 0, 1 };
        }
        LogOnce("subview", "doorway viewport %lux%lu at %lu,%lu drawn into the widescreen 3D view", cv.dwWidth, cv.dwHeight, cv.dwX, cv.dwY);
    } else {
        float W = (float)target->w, H = (float)target->h;
        if (vtype == 0) st.outVP = { 0, 0, W, H, 0, 1 };
        else st.outVP = st.vp;
        LONG l = (LONG)st.vp.TopLeftX, t = (LONG)st.vp.TopLeftY;
        LONG r = (LONG)(st.vp.TopLeftX + st.vp.Width), b = (LONG)(st.vp.TopLeftY + st.vp.Height);
        if (st.vp.Width <= 0 || st.vp.Height <= 0) { l = t = 0; r = target->w; b = target->h; }
        st.scissor = { l, t, r, b };
        // D3D5 puts pixel centres on whole numbers, D3D11 on halves
        st.tl[0] = 2.0f / W; st.tl[1] = 1.0f / W - 1.0f;
        st.tl[2] = -2.0f / H; st.tl[3] = 1.0f - 1.0f / H;
    }
    extern int g_censusFrame;
    if (g_censusFrame > 0) {
        Log("census: vt=%d pt=%d n=%lu idx=%lu vp=%.0f,%.0f %.0fx%.0f tex=%d blend=%d z=%d/%d fog=%d first=(%.1f,%.1f,%.3f,%.3f) hash=%08x",
            vtype, (int)pt, nv, idx ? ni : 0, st.vp.TopLeftX, st.vp.TopLeftY, st.vp.Width, st.vp.Height, st.tex ? 1 : 0,
            st.blendEnable, st.zEnable, st.zWrite, st.fogEnable, scratch[0].x, scratch[0].y, scratch[0].z, scratch[0].w, g_censusTexHash);
        if (st.blendEnable || st.alphaTest || st.colorKey || vtype == 0)
            Log("census:     src=%lu dst=%lu tblend=%lu key=%d texkey=%d texalpha=%d atest=%d/%lu/%.2f tex %dx%d dif=%08lx zw=%d hash=%08x",
                st.srcBlend, st.dstBlend, st.texBlend, st.colorKey, st.texHasKey, st.texHasAlpha, st.alphaTest, st.alphaFunc, st.alphaRef,
                st.tex ? st.tex->w : 0, st.tex ? st.tex->h : 0, (unsigned long)scratch[0].diffuse, st.zWrite, g_censusTexHash);
    }
    if (g_cfg.logLevel >= 1) {
        char key[64]; snprintf(key, sizeof key, "draw-vt%d-pt%d-%s", vtype, (int)pt, idx ? "idx" : "seq");
        LogOnce(key, "first draw: vertex type %d, primitive %d, %s, viewport %.0fx%.0f at %.0f,%.0f, clip %.3f %.3f %.3f %.3f",
                vtype, (int)pt, idx ? "indexed" : "non-indexed", st.vp.Width, st.vp.Height, st.vp.TopLeftX, st.vp.TopLeftY,
                st.clip[0], st.clip[1], st.clip[2], st.clip[3]);
    }
    if (wide && vtype != 0 && !g_skyLayer && !g_texSkyGradient) {     // the mission's scenery, not its sky (see the blank-view report in DoFlip)
        extern int g_worldDraws; extern float g_worldCam[3];
        g_worldDraws++;
        for (int c = 0; c < 3; c++) {
            const float* m = &view._11;
            g_worldCam[c] = -(view._41 * m[c * 4] + view._42 * m[c * 4 + 1] + view._43 * m[c * 4 + 2]);
        }
    }
    g_rend.BindTarget(rt, ds);
    if (g_cfg.pixelLighting && wide && vtype == 1 && !g_skyLayer && !g_texSkyGradient) {   // PIXEL LIGHTING
        if (ExpSceneDraw(st, topo, scratch.data(), nv, ind, nind, &world._11, &view._11)) return;
    }
    g_rend.Draw(st, topo, scratch.data(), nv, ind, nind);
    if (!wide) target->gpuNewer = true;
}

STDMETHODIMP Device::DrawPrimitive(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, void* v, DWORD n, DWORD) { ApiLock apiLock_;
    Draw(pt, vt, v, n, nullptr, 0);
    return D3D_OK;
}
STDMETHODIMP Device::DrawIndexedPrimitive(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, void* v, DWORD nv, WORD* idx, DWORD ni, DWORD) { ApiLock apiLock_;
    if (!idx || !ni) return D3D_OK;
    Draw(pt, vt, v, nv, idx, ni);
    return D3D_OK;
}

// immediate-mode vertex submission
STDMETHODIMP Device::Begin(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, DWORD) { ApiLock apiLock_;
    immActive = true; immIndexed = false; immPrim = pt; immVT = vt;
    immVerts.clear(); immIdx.clear();
    return D3D_OK;
}
STDMETHODIMP Device::BeginIndexed(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, void* verts, DWORD n, DWORD) { ApiLock apiLock_;
    immActive = true; immIndexed = true; immPrim = pt; immVT = vt;
    immVBase = verts; immVCount = n; immIdx.clear();
    return D3D_OK;
}
STDMETHODIMP Device::Vertex(void* v) { ApiLock apiLock_;
    if (!immActive || immIndexed || !v) return DDERR_INVALIDPARAMS;
    const uint8_t* p = (const uint8_t*)v;
    immVerts.insert(immVerts.end(), p, p + 32);
    return D3D_OK;
}
STDMETHODIMP Device::Index(WORD i) { ApiLock apiLock_;
    if (!immActive || !immIndexed) return DDERR_INVALIDPARAMS;
    immIdx.push_back(i);
    return D3D_OK;
}
STDMETHODIMP Device::End(DWORD) { ApiLock apiLock_;
    if (!immActive) return DDERR_INVALIDPARAMS;
    immActive = false;
    if (immIndexed) Draw(immPrim, immVT, immVBase, immVCount, immIdx.data(), (DWORD)immIdx.size());
    else Draw(immPrim, immVT, immVerts.data(), (DWORD)(immVerts.size() / 32), nullptr, 0);
    return D3D_OK;
}
