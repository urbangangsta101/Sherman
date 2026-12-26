// DirectDraw objects: DDraw, Surface, Palette, Clipper, plus the DLL exports.
#include <cmath>
#include "objects.h"
#include "platform.h"
#include <stddef.h>
#include <algorithm>

DDraw* g_ddraw = nullptr;
HWND   g_hwnd = nullptr;

static std::vector<Surface*> s_texHandles;   // index + 1 = D3DTEXTUREHANDLE

Surface* TextureFromHandle(D3DTEXTUREHANDLE h) {
    if (h == 0 || h > s_texHandles.size()) return nullptr;
    return s_texHandles[h - 1];
}

// ====================================================================== pixel conversion
struct Chan { int shift, bits; };
static Chan MaskInfo(DWORD m) {
    Chan c = { 0, 0 };
    if (!m) return c;
    while (!(m & 1)) { m >>= 1; c.shift++; }
    while (m & 1) { m >>= 1; c.bits++; }
    return c;
}
static inline uint32_t Expand(uint32_t v, int bits) {
    if (bits >= 8) return v >> (bits - 8);
    if (bits == 0) return 0;
    uint32_t r = v << (8 - bits);
    int filled = bits;
    while (filled < 8) { r |= r >> filled; filled *= 2; }     // replicate high bits into the low ones
    return r & 0xFF;
}
static inline uint32_t Shrink(uint32_t v8, int bits) {
    if (bits >= 8) return v8 << (bits - 8);
    return v8 >> (8 - bits);
}

static inline DWORD ReadPix(const uint8_t* p, int bpp) {
    switch (bpp) {
    case 8:  return p[0];
    case 16: return *(const uint16_t*)p;
    case 24: return p[0] | (p[1] << 8) | (p[2] << 16);
    default: return *(const uint32_t*)p;
    }
}
static inline void WritePix(uint8_t* p, int bpp, DWORD v) {
    switch (bpp) {
    case 8:  p[0] = (uint8_t)v; break;
    case 16: *(uint16_t*)p = (uint16_t)v; break;
    case 24: p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); break;
    default: *(uint32_t*)p = v; break;
    }
}

// raw pixel value -> D3DCOLOR (ARGB)
uint32_t Surface::RGBFromColor(DWORD c) const {
    if (fmt.pal8) {
        const PALETTEENTRY* e = pal ? &pal->entries[c & 0xFF] : nullptr;
        if (!e) return 0xFF000000 | (c * 0x010101);
        return 0xFF000000 | (e->peRed << 16) | (e->peGreen << 8) | e->peBlue;
    }
    Chan r = MaskInfo(fmt.rMask), g = MaskInfo(fmt.gMask), b = MaskInfo(fmt.bMask), a = MaskInfo(fmt.aMask);
    uint32_t R = Expand((c & fmt.rMask) >> r.shift, r.bits);
    uint32_t G = Expand((c & fmt.gMask) >> g.shift, g.bits);
    uint32_t B = Expand((c & fmt.bMask) >> b.shift, b.bits);
    uint32_t A = fmt.aMask ? Expand((c & fmt.aMask) >> a.shift, a.bits) : 0xFF;
    return (A << 24) | (R << 16) | (G << 8) | B;
}

// D3DCOLOR (ARGB) -> raw pixel value
DWORD Surface::ColorFromRGB(uint32_t argb) const {
    uint32_t R = (argb >> 16) & 0xFF, G = (argb >> 8) & 0xFF, B = argb & 0xFF, A = argb >> 24;
    if (fmt.pal8) return 0;
    Chan r = MaskInfo(fmt.rMask), g = MaskInfo(fmt.gMask), b = MaskInfo(fmt.bMask), a = MaskInfo(fmt.aMask);
    DWORD v = (Shrink(R, r.bits) << r.shift) | (Shrink(G, g.bits) << g.shift) | (Shrink(B, b.bits) << b.shift);
    if (fmt.aMask) v |= Shrink(A, a.bits) << a.shift;
    return v;
}

// Convert a whole surface into an RGBA8 buffer (R in the low byte). Keyed pixels get alpha 0.
static void SurfaceToRGBA(const Surface* s, std::vector<uint32_t>& out, bool applyKey, DWORD keyLo, DWORD keyHi) {
    out.resize((size_t)s->w * s->h);
    const PixFmt& f = s->fmt;
    int bytes = f.bpp / 8;
    if (f.pal8) {
        uint32_t lut[256];
        for (int i = 0; i < 256; i++) {
            const PALETTEENTRY* e = s->pal ? &s->pal->entries[i] : nullptr;
            lut[i] = e ? (0xFF000000u | e->peRed | (e->peGreen << 8) | (e->peBlue << 16)) : (0xFF000000u | (i * 0x010101u));
        }
        for (int y = 0; y < s->h; y++) {
            const uint8_t* row = &s->mem[(size_t)y * s->pitch];
            uint32_t* o = &out[(size_t)y * s->w];
            for (int x = 0; x < s->w; x++) {
                uint32_t v = lut[row[x]];
                if (applyKey && row[x] >= keyLo && row[x] <= keyHi) v &= 0x00FFFFFF;
                o[x] = v;
            }
        }
        return;
    }
    Chan r = MaskInfo(f.rMask), g = MaskInfo(f.gMask), b = MaskInfo(f.bMask), a = MaskInfo(f.aMask);
    if (f.bpp == 16) {
        // 64K lookup table: fast and exact
        static std::vector<uint32_t> lut; static DWORD lutKey[4] = { 0, 0, 0, 0 };
        if (lut.empty() || lutKey[0] != f.rMask || lutKey[1] != f.gMask || lutKey[2] != f.bMask || lutKey[3] != f.aMask) {
            lut.resize(65536);
            for (uint32_t c = 0; c < 65536; c++) {
                uint32_t R = Expand((c & f.rMask) >> r.shift, r.bits);
                uint32_t G = Expand((c & f.gMask) >> g.shift, g.bits);
                uint32_t B = Expand((c & f.bMask) >> b.shift, b.bits);
                uint32_t A = f.aMask ? Expand((c & f.aMask) >> a.shift, a.bits) : 0xFF;
                lut[c] = R | (G << 8) | (B << 16) | (A << 24);
            }
            lutKey[0] = f.rMask; lutKey[1] = f.gMask; lutKey[2] = f.bMask; lutKey[3] = f.aMask;
        }
        for (int y = 0; y < s->h; y++) {
            const uint16_t* row = (const uint16_t*)&s->mem[(size_t)y * s->pitch];
            uint32_t* o = &out[(size_t)y * s->w];
            if (applyKey) {
                for (int x = 0; x < s->w; x++) {
                    uint32_t v = lut[row[x]];
                    if (row[x] >= keyLo && row[x] <= keyHi) v &= 0x00FFFFFF;
                    o[x] = v;
                }
            } else {
                for (int x = 0; x < s->w; x++) o[x] = lut[row[x]];
            }
        }
        return;
    }
    for (int y = 0; y < s->h; y++) {
        const uint8_t* row = &s->mem[(size_t)y * s->pitch];
        uint32_t* o = &out[(size_t)y * s->w];
        for (int x = 0; x < s->w; x++) {
            DWORD c = ReadPix(row + x * bytes, f.bpp);
            uint32_t R = Expand((c & f.rMask) >> r.shift, r.bits);
            uint32_t G = Expand((c & f.gMask) >> g.shift, g.bits);
            uint32_t B = Expand((c & f.bMask) >> b.shift, b.bits);
            uint32_t A = f.aMask ? Expand((c & f.aMask) >> a.shift, a.bits) : 0xFF;
            uint32_t v = R | (G << 8) | (B << 16) | (A << 24);
            if (applyKey && c >= keyLo && c <= keyHi) v &= 0x00FFFFFF;
            o[x] = v;
        }
    }
}

static void RGBAToSurface(Surface* s, const std::vector<uint32_t>& in) {
    const PixFmt& f = s->fmt;
    if (f.pal8 || f.zbuf) return;
    Chan r = MaskInfo(f.rMask), g = MaskInfo(f.gMask), b = MaskInfo(f.bMask), a = MaskInfo(f.aMask);
    int bytes = f.bpp / 8;
    for (int y = 0; y < s->h; y++) {
        uint8_t* row = &s->mem[(size_t)y * s->pitch];
        const uint32_t* src = &in[(size_t)y * s->w];
        for (int x = 0; x < s->w; x++) {
            uint32_t v = src[x];
            DWORD c = (Shrink(v & 0xFF, r.bits) << r.shift) | (Shrink((v >> 8) & 0xFF, g.bits) << g.shift) |
                      (Shrink((v >> 16) & 0xFF, b.bits) << b.shift);
            if (f.aMask) c |= Shrink(v >> 24, a.bits) << a.shift;
            WritePix(row + x * bytes, f.bpp, c);
        }
    }
}

// ====================================================================== DDraw
DDraw::DDraw() {
    RegPtr(AsDD1(), this, OT_DDRAW);
    RegPtr(AsDD2(), this, OT_DDRAW);
}
DDraw::~DDraw() { UnregObj(this); if (g_ddraw == this) g_ddraw = nullptr; }

STDMETHODIMP DDraw::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IDirectDraw) { *ppv = AsDD1(); AddRef(); return S_OK; }
    if (riid == IID_IDirectDraw2) { *ppv = AsDD2(); AddRef(); return S_OK; }
    if (riid == IID_IDirect3D) { D3D* d = GetOrCreateD3D(this); *ppv = static_cast<IDirect3D*>(d); return S_OK; }
    if (riid == IID_IDirect3D2) { D3D* d = GetOrCreateD3D(this); *ppv = static_cast<IDirect3D2*>(d); return S_OK; }
    Log("DDraw::QueryInterface unknown IID {%08lx-...}", riid.Data1);
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) DDraw::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) DDraw::Release() { ApiLock apiLock_;
    LONG r = InterlockedDecrement(&ref);
    if (r == 0) { Log("DDraw released"); extern uint64_t g_ddrawReleasedMicros; g_ddrawReleasedMicros = plat::Micros(); delete this; }
    return r;
}
STDMETHODIMP DDraw::Compact() { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP DDraw::CreateClipper(DWORD, LPDIRECTDRAWCLIPPER* out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    *out = new Clipper();
    return DD_OK;
}
STDMETHODIMP DDraw::CreatePalette(DWORD flags, LPPALETTEENTRY entries, LPDIRECTDRAWPALETTE* out, IUnknown*) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    Palette* p = new Palette();
    p->flags = flags;
    int n = (flags & DDPCAPS_8BIT) ? 256 : (flags & DDPCAPS_4BIT) ? 16 : (flags & DDPCAPS_2BIT) ? 4 : (flags & DDPCAPS_1BIT) ? 2 : 256;
    if (entries) memcpy(p->entries, entries, n * sizeof(PALETTEENTRY));
    *out = p;
    return DD_OK;
}

STDMETHODIMP DDraw::CreateSurface(LPDDSURFACEDESC d, LPDIRECTDRAWSURFACE* out, IUnknown*) { ApiLock apiLock_;
    if (!d || !out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    Surface* s = new Surface();
    if (!s->Create(*d, nullptr)) { s->Release(); return DDERR_INVALIDPARAMS; }
    if (s->isPrimary) primary = s;
    if (g_cfg.logLevel >= 2 || s->isPrimary || s->isRT || s->isZ)
        Log("CreateSurface %dx%d bpp=%lu caps=0x%08lx%s%s%s%s", s->w, s->h, s->fmt.bpp, s->caps,
            s->isPrimary ? " primary" : "", s->isBack ? " back" : "", s->isZ ? " z" : "", s->isTexture ? " texture" : "");
    *out = s->As1();
    return DD_OK;
}
STDMETHODIMP DDraw::DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) { ApiLock apiLock_; UNIMPL("DDraw::DuplicateSurface"); return DDERR_UNSUPPORTED; }

STDMETHODIMP DDraw::EnumDisplayModes(DWORD, LPDDSURFACEDESC filter, LPVOID ctx, LPDDENUMMODESCALLBACK cb) { ApiLock apiLock_;
    if (!cb) return DDERR_INVALIDPARAMS;
    static const int modes[][2] = { {640,480}, {800,600}, {1024,768}, {1152,864}, {1280,960}, {1280,1024}, {1600,1200} };
    static const int bpps[] = { 16, 32 };
    for (int bpp : bpps) for (auto& m : modes) {
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof sd;
        sd.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        sd.dwWidth = m[0]; sd.dwHeight = m[1]; sd.lPitch = m[0] * bpp / 8; sd.dwRefreshRate = 60;
        PixFmt f;
        if (bpp == 32) { f.bpp = 32; f.rMask = 0xFF0000; f.gMask = 0xFF00; f.bMask = 0xFF; }
        PixFmtToDD(f, sd.ddpfPixelFormat);
        if (filter) {
            if ((filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != sd.dwWidth) continue;
            if ((filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != sd.dwHeight) continue;
            if ((filter->dwFlags & DDSD_PIXELFORMAT) && filter->ddpfPixelFormat.dwRGBBitCount != (DWORD)bpp) continue;
        }
        if (cb(&sd, ctx) == DDENUMRET_CANCEL) return DD_OK;
    }
    return DD_OK;
}
STDMETHODIMP DDraw::EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) { ApiLock apiLock_; UNIMPL("DDraw::EnumSurfaces"); return DD_OK; }
STDMETHODIMP DDraw::FlipToGDISurface() { ApiLock apiLock_; return DD_OK; }

STDMETHODIMP DDraw::GetCaps(LPDDCAPS hw, LPDDCAPS hel) { ApiLock apiLock_;
    auto fill = [](LPDDCAPS c, bool isHW) {
        if (!c) return;
        DWORD size = c->dwSize ? c->dwSize : sizeof(DDCAPS);
        if (size > sizeof(DDCAPS)) size = sizeof(DDCAPS);
        memset(c, 0, size);
        c->dwSize = size;
        c->dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY |
                    DDCAPS_ZBLTS | DDCAPS_BLTDEPTHFILL | DDCAPS_CANBLTSYSMEM | DDCAPS_PALETTE | DDCAPS_CANCLIP;
        c->dwCaps2 = DDCAPS2_WIDESURFACES | DDCAPS2_NOPAGELOCKREQUIRED;
        c->dwCKeyCaps = DDCKEYCAPS_SRCBLT;
        c->dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKY |
                      DDFXCAPS_BLTSTRETCHXN | DDFXCAPS_BLTSTRETCHYN | DDFXCAPS_BLTSHRINKXN | DDFXCAPS_BLTSHRINKYN;
        c->dwPalCaps = DDPCAPS_8BIT;
        c->dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
        c->dwVidMemTotal = isHW ? 256u << 20 : 0;
        c->dwVidMemFree = isHW ? 240u << 20 : 0;
        c->ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER |
                            DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
                            DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER | DDSCAPS_MIPMAP;
    };
    fill(hw, true);
    fill(hel, false);
    return DD_OK;
}

STDMETHODIMP DDraw::GetDisplayMode(LPDDSURFACEDESC d) { ApiLock apiLock_;
    if (!d) return DDERR_INVALIDPARAMS;
    DWORD size = d->dwSize ? d->dwSize : sizeof(DDSURFACEDESC);
    memset(d, 0, size < sizeof(DDSURFACEDESC) ? size : sizeof(DDSURFACEDESC));
    d->dwSize = sizeof(DDSURFACEDESC);
    d->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = modeW; d->dwHeight = modeH; d->lPitch = modeW * modeBpp / 8; d->dwRefreshRate = 60;
    PixFmt f;
    if (modeBpp == 32) { f.bpp = 32; f.rMask = 0xFF0000; f.gMask = 0xFF00; f.bMask = 0xFF; }
    else if (modeBpp == 8) { f.pal8 = true; f.bpp = 8; }
    PixFmtToDD(f, d->ddpfPixelFormat);
    return DD_OK;
}
STDMETHODIMP DDraw::GetFourCCCodes(LPDWORD n, LPDWORD) { ApiLock apiLock_; if (n) *n = 0; return DD_OK; }
STDMETHODIMP DDraw::GetGDISurface(LPDIRECTDRAWSURFACE* out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    if (!primary) { *out = nullptr; return DDERR_NOTFOUND; }
    primary->AddRef(); *out = primary->As1(); return DD_OK;
}
STDMETHODIMP DDraw::GetMonitorFrequency(LPDWORD f) { ApiLock apiLock_; if (f) *f = 60; return DD_OK; }
STDMETHODIMP DDraw::GetScanLine(LPDWORD l) { ApiLock apiLock_; if (l) *l = 0; return DDERR_VERTICALBLANKINPROGRESS; }
STDMETHODIMP DDraw::GetVerticalBlankStatus(WINBOOL* b) { ApiLock apiLock_; if (b) *b = TRUE; return DD_OK; }
STDMETHODIMP DDraw::Initialize(GUID*) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP DDraw::RestoreDisplayMode() { ApiLock apiLock_; return DD_OK; }

STDMETHODIMP DDraw::SetCooperativeLevel(HWND h, DWORD flags) { ApiLock apiLock_;
    Log("SetCooperativeLevel hwnd=%p flags=0x%lx", h, flags);
    coopFlags = flags;
    if (h && plat::WindowExists(h) && !(flags & DDSCL_NORMAL)) {
        hwnd = h; g_hwnd = h;
        InstallInputHooks(h);
        SetupGameWindow(h, modeW, modeH);
        if (!g_rend.Ready() && !g_rend.Init(h)) {
            plat::MessageBoxText(h, "Sherman could not start Direct3D 11.\nSee ShermanCore.log in the game folder for details.",
                                 "Sherman", MB_ICONERROR);
            return DDERR_GENERIC;
        }
    }
    return DD_OK;
}
STDMETHODIMP DDraw::SetDisplayMode(DWORD w, DWORD h, DWORD bpp) { ApiLock apiLock_; return SetDisplayMode(w, h, bpp, 0, 0); }
STDMETHODIMP DDraw::SetDisplayMode(DWORD w, DWORD h, DWORD bpp, DWORD, DWORD) { ApiLock apiLock_;
    Log("SetDisplayMode %lux%lux%lu", w, h, bpp);
    modeW = w; modeH = h; modeBpp = bpp;
    if (hwnd && plat::WindowExists(hwnd)) SetupGameWindow(hwnd, modeW, modeH);
    return DD_OK;
}
STDMETHODIMP DDraw::WaitForVerticalBlank(DWORD, HANDLE) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP DDraw::GetAvailableVidMem(LPDDSCAPS, LPDWORD total, LPDWORD freeMem) { ApiLock apiLock_;
    if (total) *total = 256u << 20;
    if (freeMem) *freeMem = 240u << 20;
    return DD_OK;
}

// ====================================================================== Surface
Surface::Surface() {
    RegPtr(As1(), this, OT_SURFACE); RegPtr(As2(), this, OT_SURFACE); RegPtr(As3(), this, OT_SURFACE);
    RegPtr(AsT1(), this, OT_SURFACE); RegPtr(AsT2(), this, OT_SURFACE);
}

void ForgetPendingPresent(Surface* s);
void MarkPending(Surface* s);
Surface::~Surface() {
    ForgetPendingPresent(this);
    for (Surface* a : attached) {
        if (a->owner == this) delete a;      // implicit (back buffer / mip level)
        else a->Release();                   // explicitly attached (z-buffer)
    }
    attached.clear();
    if (handle && handle <= s_texHandles.size()) s_texHandles[handle - 1] = nullptr;
    if (pal) pal->Release();
    if (clip) clip->Release();
    if (dc) { plat::DrawSelect(dc, oldBmp); plat::DrawContextDelete(dc); }
    if (dib) plat::DrawDelete(dib);
    gpu.Release(); depth.Release();
    if (frozenScene.tex && g_ddraw && g_ddraw->primary) {
        for (Surface* s = g_ddraw->primary; s; s = s->attached.empty() ? nullptr : s->attached[0]) {
            if (s->sceneSrc == &frozenScene) s->sceneSrc = nullptr;
            if (s->attached.empty() || s->attached[0]->isZ) break;
        }
    }
    frozenScene.Release();
    if (g_ddraw && g_ddraw->primary == this) g_ddraw->primary = nullptr;
    UnregObj(this);
}

bool Surface::Create(const DDSURFACEDESC& d, Surface* ownerSurf) {
    owner = ownerSurf;
    caps = (d.dwFlags & DDSD_CAPS) ? d.ddsCaps.dwCaps : 0;
    isPrimary = (caps & DDSCAPS_PRIMARYSURFACE) != 0;
    isZ = (caps & DDSCAPS_ZBUFFER) != 0;
    isTexture = (caps & DDSCAPS_TEXTURE) != 0;
    isBack = (caps & DDSCAPS_BACKBUFFER) != 0;
    int mw = g_ddraw ? g_ddraw->modeW : 640, mh = g_ddraw ? g_ddraw->modeH : 480;
    if (isPrimary) { w = mw; h = mh; }
    else {
        w = (d.dwFlags & DDSD_WIDTH) ? (int)d.dwWidth : mw;
        h = (d.dwFlags & DDSD_HEIGHT) ? (int)d.dwHeight : mh;
    }
    if (w <= 0 || h <= 0) return false;

    if (isZ) {
        fmt = PixFmt(); fmt.zbuf = true; fmt.rMask = fmt.gMask = fmt.bMask = 0;
        DWORD depthBits = 16;
        if ((d.dwFlags & DDSD_PIXELFORMAT) && (d.ddpfPixelFormat.dwFlags & DDPF_ZBUFFER)) depthBits = d.ddpfPixelFormat.dwZBufferBitDepth;
        else if (d.dwFlags & DDSD_ZBUFFERBITDEPTH) depthBits = d.dwZBufferBitDepth;
        fmt.bpp = depthBits == 32 || depthBits == 24 ? 32 : 16;
    } else if ((d.dwFlags & DDSD_PIXELFORMAT) && !isPrimary) {
        PixFmtFromDD(d.ddpfPixelFormat, fmt);
        if (fmt.bpp != 8 && fmt.bpp != 16 && fmt.bpp != 24 && fmt.bpp != 32) fmt = PixFmt565();
    } else {
        int bpp = g_ddraw ? g_ddraw->modeBpp : 16;
        fmt = PixFmt565();
        if (bpp == 32) { fmt.bpp = 32; fmt.rMask = 0xFF0000; fmt.gMask = 0xFF00; fmt.bMask = 0xFF; }
        else if (bpp == 8) { fmt.pal8 = true; fmt.bpp = 8; fmt.rMask = fmt.gMask = fmt.bMask = 0; }
    }
    pitch = ((w * (int)fmt.bpp / 8) + 3) & ~3;
    mem.assign((size_t)pitch * h, 0);

    isRT = isPrimary || isBack || (caps & DDSCAPS_3DDEVICE) || (ownerSurf && ownerSurf->isRT && !isZ && !(caps & DDSCAPS_MIPMAP));
    if (isZ) isRT = false;

    if (d.dwFlags & DDSD_CKSRCBLT) { hasCkSrc = true; ckSrc = d.ddckCKSrcBlt; }
    if (d.dwFlags & DDSD_CKDESTBLT) { hasCkDst = true; ckDst = d.ddckCKDestBlt; }

    // report the capabilities a real driver would add
    if (!(caps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY))) caps |= DDSCAPS_VIDEOMEMORY;
    if (caps & DDSCAPS_VIDEOMEMORY) caps |= DDSCAPS_LOCALVIDMEM;
    if (isPrimary) caps |= DDSCAPS_VISIBLE | (d.dwBackBufferCount ? DDSCAPS_FRONTBUFFER : 0);

    // flip chain
    if (isPrimary && (d.dwFlags & DDSD_BACKBUFFERCOUNT) && d.dwBackBufferCount > 0) {
        Surface* prev = this;
        for (DWORD i = 0; i < d.dwBackBufferCount; i++) {
            DDSURFACEDESC bd = {};
            bd.dwSize = sizeof bd;
            bd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            bd.dwWidth = w; bd.dwHeight = h;
            bd.ddsCaps.dwCaps = (caps & (DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY | DDSCAPS_SYSTEMMEMORY)) | DDSCAPS_FLIP |
                                DDSCAPS_COMPLEX | (i == 0 ? DDSCAPS_BACKBUFFER : 0);
            Surface* b = new Surface();
            b->Create(bd, prev);
            b->fmt = fmt; b->pitch = pitch; b->mem.assign(mem.size(), 0);
            b->isRT = true; b->ref = 0;
            prev->attached.push_back(b);
            prev = b;
        }
    }
    // mip chain
    if ((caps & DDSCAPS_MIPMAP) && (d.dwFlags & DDSD_MIPMAPCOUNT) && d.dwMipMapCount > 1) {
        Surface* prev = this;
        int mw2 = w, mh2 = h;
        for (DWORD i = 1; i < d.dwMipMapCount; i++) {
            mw2 = mw2 > 1 ? mw2 / 2 : 1; mh2 = mh2 > 1 ? mh2 / 2 : 1;
            DDSURFACEDESC md = d;
            md.dwFlags = (d.dwFlags & ~(DDSD_MIPMAPCOUNT)) | DDSD_WIDTH | DDSD_HEIGHT;
            md.dwWidth = mw2; md.dwHeight = mh2;
            Surface* m = new Surface();
            m->Create(md, prev);
            m->ref = 0;
            prev->attached.push_back(m);
            prev = m;
        }
        Log("mip chain of %lu levels created (%dx%d)", d.dwMipMapCount, w, h);
    }

    desc = d;
    return true;
}

void Surface::FillDesc(DDSURFACEDESC* out) {
    DWORD size = out->dwSize;
    if (size != sizeof(DDSURFACEDESC)) size = sizeof(DDSURFACEDESC);
    memset(out, 0, size);
    out->dwSize = sizeof(DDSURFACEDESC);
    out->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    out->dwWidth = w; out->dwHeight = h; out->lPitch = pitch;
    out->ddsCaps.dwCaps = caps;
    PixFmtToDD(fmt, out->ddpfPixelFormat);
    if (isZ) { out->dwFlags |= DDSD_ZBUFFERBITDEPTH; out->dwZBufferBitDepth = fmt.bpp; }
    if (hasCkSrc) { out->dwFlags |= DDSD_CKSRCBLT; out->ddckCKSrcBlt = ckSrc; }
    if (hasCkDst) { out->dwFlags |= DDSD_CKDESTBLT; out->ddckCKDestBlt = ckDst; }
    if (isPrimary) {
        int n = 0; for (Surface* s = GetBackBuffer(); s; s = s->attached.empty() ? nullptr : s->attached[0]) { if (!s->isRT) break; n++; if (n > 4) break; }
        if (n) { out->dwFlags |= DDSD_BACKBUFFERCOUNT; out->dwBackBufferCount = n; }
    }
}

Surface* Surface::GetBackBuffer() {
    for (Surface* a : attached) if (a->isBack || ((a->caps & DDSCAPS_FLIP) && a->isRT)) return a;
    return nullptr;
}
Surface* Surface::GetZBuffer() {
    for (Surface* a : attached) if (a->isZ) return a;
    return nullptr;
}

static bool EnsureGpu(Surface* s) {
    if (!g_rend.Ready()) return false;
    if (s->isZ) return false;
    if (!s->gpu.tex || s->gpu.w != s->w || s->gpu.h != s->h) {
        if (!g_rend.CreateTex(s->gpu, s->w, s->h, s->isRT)) return false;
        s->cpuDirty = true; s->gpuNewer = false; s->bakedKey = false;
    }
    return true;
}

void Surface::SyncToCPU() {
    if (!isRT || !gpuNewer || !gpu.tex) return;
    { extern int g_censusFrame; if (g_censusFrame > 0) Log("census:   full readback of %s", isPrimary ? "primary" : isBack ? "back" : "rt"); }
    std::vector<uint32_t> px;
    if (g_rend.Readback(gpu, px)) {
        RGBAToSurface(this, px);
        // remember exactly what the GPU held, so that pixels the game does not change keep
        // their full colour and transparency when the surface is uploaded again
        rbMem = mem;
        rbPixels.swap(px);
    }
    gpuNewer = false;
    cpuDirty = false;
}

void Surface::SyncRectToCPU(const RECT& rc) {
    if (!isRT || !gpuNewer || !gpu.tex) return;
    RECT r = rc;
    if (r.left < 0) r.left = 0; if (r.top < 0) r.top = 0;
    if (r.right > w) r.right = w; if (r.bottom > h) r.bottom = h;
    // a large area is cheaper to fetch in one go and lets the whole surface count as current
    if ((int64_t)(r.right - r.left) * (r.bottom - r.top) * 2 > (int64_t)w * h) { SyncToCPU(); return; }
    std::vector<uint32_t> px;
    if (!g_rend.ReadbackRect(gpu, r, px)) return;
    Chan cr = MaskInfo(fmt.rMask), cg = MaskInfo(fmt.gMask), cb = MaskInfo(fmt.bMask), ca = MaskInfo(fmt.aMask);
    int bytes = fmt.bpp / 8, rw = r.right - r.left;
    for (int y = r.top; y < r.bottom; y++) {
        uint8_t* row = &mem[(size_t)y * pitch + (size_t)r.left * bytes];
        const uint32_t* src = &px[(size_t)(y - r.top) * rw];
        for (int x = 0; x < rw; x++) {
            uint32_t v = src[x];
            DWORD c = (Shrink(v & 0xFF, cr.bits) << cr.shift) | (Shrink((v >> 8) & 0xFF, cg.bits) << cg.shift) |
                      (Shrink((v >> 16) & 0xFF, cb.bits) << cb.shift);
            if (fmt.aMask) c |= Shrink(v >> 24, ca.bits) << ca.shift;
            WritePix(row + x * bytes, fmt.bpp, c);
        }
    }
    // gpuNewer stays set: the rest of the surface may still be out of date in memory
}

void Surface::SyncToGPU() {
    if (!EnsureGpu(this)) return;
    if (!cpuDirty) return;
    { extern int g_censusFrame; if (g_censusFrame > 0) Log("census:   upload of %dx%d %s", w, h, isPrimary ? "primary" : isBack ? "back" : isRT ? "rt" : "surface"); }
    std::vector<uint32_t> px;
    SurfaceToRGBA(this, px, hasCkSrc && !isRT, ckSrc.dwColorSpaceLowValue, ckSrc.dwColorSpaceHighValue);
    if (isRT && rbMem.size() == mem.size() && rbPixels.size() == px.size() && fmt.bpp == 16) {
        for (int y = 0; y < h; y++) {
            const uint16_t* a = (const uint16_t*)&mem[(size_t)y * pitch];
            const uint16_t* b = (const uint16_t*)&rbMem[(size_t)y * pitch];
            if (memcmp(a, b, (size_t)w * 2) == 0) { memcpy(&px[(size_t)y * w], &rbPixels[(size_t)y * w], (size_t)w * 4); continue; }
            for (int x = 0; x < w; x++)
                if (a[x] == b[x]) px[(size_t)y * w + x] = rbPixels[(size_t)y * w + x];
        }
    }
    else if (isRT && rbMem.size() == mem.size() && rbPixels.size() == px.size()) {
        int bytes = fmt.bpp / 8;
        for (int y = 0; y < h; y++) {
            const uint8_t* a = &mem[(size_t)y * pitch];
            const uint8_t* b = &rbMem[(size_t)y * pitch];
            for (int x = 0; x < w; x++)
                if (memcmp(a + x * bytes, b + x * bytes, bytes) == 0) px[(size_t)y * w + x] = rbPixels[(size_t)y * w + x];
        }
    }
    else if (isRT) hasHole = false;                 // a plain upload makes every pixel opaque
    rbMem.clear(); rbPixels.clear();
    enhKind = 0;                                    // (an enhanced copy would be out of date)
    g_rend.Upload(gpu, px.data(), w);
    bakedKey = hasCkSrc; bakedKeyValue = ckSrc.dwColorSpaceLowValue;
    cpuDirty = false;
}

GpuTex* Surface::GetTexture(bool needKey, DWORD keyValue) {
    if (!EnsureGpu(this)) return nullptr;
    if (isRT) {
        // render targets are authoritative on the GPU; push pending CPU edits first
        if (cpuDirty) SyncToGPU();
        return &gpu;
    }
    bool wantKey = needKey || hasCkSrc;
    DWORD wantVal = needKey ? keyValue : ckSrc.dwColorSpaceLowValue;
    if (cpuDirty || bakedKey != wantKey || (wantKey && bakedKeyValue != wantVal)) {
        std::vector<uint32_t> px;
        DWORD hi = (needKey || !hasCkSrc) ? wantVal : ckSrc.dwColorSpaceHighValue;
        SurfaceToRGBA(this, px, wantKey, wantVal, hi < wantVal ? wantVal : hi);
        if (hasCov && cov.size() == px.size())
            for (size_t i = 0; i < px.size(); i++)
                if (cov[i] < (px[i] >> 24)) px[i] = (px[i] & 0x00FFFFFF) | ((uint32_t)cov[i] << 24);
        g_rend.Upload(gpu, px.data(), w);
        bakedKey = wantKey; bakedKeyValue = wantVal;
        cpuDirty = false;
        if (isTexture) {     // the game's textures (not screens or films)
            uint32_t hsh = 2166136261u;
            for (uint32_t v : px) { hsh = (hsh ^ v) * 16777619u; }
            contentHash = hsh;
            void TextureUploaded(Surface* s, const std::vector<uint32_t>& px); TextureUploaded(this, px);
        }
    }
    GpuTex* EnhancedTexture(Surface* s); 
    if (GpuTex* e = EnhancedTexture(this)) return e;
    return &gpu;
}

void Surface::TakeSceneFrom(Surface* src) {
    // A buffer showing the live 3D view is being copied (the game snapshots the screen when it
    // pauses): freeze the 3D image now, because the game may clear the live one afterwards.
    if (src->sceneSrc) { sceneSrc = src->sceneSrc; return; }
    GpuTex* live = g_rend.Scene();
    if (!live->tex) { sceneSrc = nullptr; return; }
    if (!frozenScene.tex || frozenScene.w != live->w || frozenScene.h != live->h)
        g_rend.CreateTex(frozenScene, live->w, live->h, true);
    g_rend.Copy(&frozenScene, live);
    sceneSrc = &frozenScene;
}

// The game also draws straight onto the visible screen (menus, the mouse pointer, loading
// progress). Each such change is shown, but at most once per display refresh: presenting
// after every small blit made the screen wait on the GPU over and over (slow loading).
// A change that is not shown yet is shown at the next chance: the next blit, the game's
// next message-queue check, or its next flip.
static Surface* s_pendingPrimary = nullptr;
static Surface* s_shownFront = nullptr;          // the primary surface, as last flipped (RepresentFront)
int g_dimParity = -1; uint32_t g_dimColor = 0;
static uint64_t s_lastPrimaryPresent = 0;       // (Micros)
GpuTex* MenuFrame();
GpuTex* VideoOverlay(RECT& gameDst, float* uv, int& mode);
static void ShowPrimary(Surface* s, bool force) {
    uint64_t now = plat::Micros();
    if (!force && s_lastPrimaryPresent && now - s_lastPrimaryPresent < 1000000 / 240) {
        s_pendingPrimary = s;
        return;
    }
    GpuTex* t = s->GetTexture(false, 0);
    if (!t) return;
    extern float g_sceneTop, g_sceneHeight;
    g_rend.AllowDrop();
    HRESULT hr = s->hasHole
        ? ((g_rend.SetGamePointer(s->ptrOn, s->ptrAt), g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(VideoOverlay(g_rend.VideoDst(), g_rend.VideoUV(), g_rend.VideoMode()))), (g_rend.SetHudTop(s->hudTop, s->hudBottom), g_rend.Present(t, g_cfg.vsync != 0, s->sceneSrc ? s->sceneSrc : g_rend.Scene(), g_sceneTop, g_sceneHeight, s->dimmed)))
        : ((g_rend.SetGamePointer(s->ptrOn, s->ptrAt), g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(VideoOverlay(g_rend.VideoDst(), g_rend.VideoUV(), g_rend.VideoMode()))), g_rend.Present(t, g_cfg.vsync != 0));
    // a frame dropped because the GPU was still busy stays pending
    s_pendingPrimary = hr == kPresentDropped ? s : nullptr;
    if (!s_pendingPrimary) s_lastPrimaryPresent = now;
}
void MarkPending(Surface* s) { s_pendingPrimary = s; }
void Surface::Presented() {
    if (!isPrimary) return;
    ShowPrimary(this, false);
}
void FlushPendingPresent() {
    ApiLock apiLock_;
    if (s_pendingPrimary) ShowPrimary(s_pendingPrimary, false);
}
void ForgetPendingPresent(Surface* s) { if (!s || s_pendingPrimary == s) s_pendingPrimary = nullptr; }

// ---------------------------------------------------------------- IUnknown
STDMETHODIMP Surface::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IDirectDrawSurface) { *ppv = As1(); AddRef(); return S_OK; }
    if (riid == IID_IDirectDrawSurface2) { *ppv = As2(); AddRef(); return S_OK; }
    if (riid == IID_IDirectDrawSurface3) { *ppv = As3(); AddRef(); return S_OK; }
    if (riid == IID_IDirect3DTexture) { *ppv = AsT1(); AddRef(); return S_OK; }
    if (riid == IID_IDirect3DTexture2) { *ppv = AsT2(); AddRef(); return S_OK; }
    Log("Surface::QueryInterface unknown IID {%08lx-%04x-%04x}", riid.Data1, riid.Data2, riid.Data3);
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Surface::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Surface::Release() { ApiLock apiLock_;
    LONG r = InterlockedDecrement(&ref);
    if (r < 0) { ref = 0; r = 0; }
    if (r == 0 && !owner) { if (s_shownFront == this) s_shownFront = nullptr; delete this; }   // implicit surfaces live as long as their owner
    return r;
}

// ---------------------------------------------------------------- attachments
HRESULT Surface::DoAddAttached(Surface* s) {
    if (!s) return DDERR_INVALIDPARAMS;
    for (Surface* a : attached) if (a == s) return DDERR_SURFACEALREADYATTACHED;
    s->AddRef();
    attached.push_back(s);
    if (s->isZ) Log("z-buffer %dx%d attached to %dx%d surface", s->w, s->h, w, h);
    return DD_OK;
}
HRESULT Surface::DoDeleteAttached(Surface* s) {
    for (size_t i = 0; i < attached.size(); i++) {
        if (!s || attached[i] == s) {
            Surface* a = attached[i];
            if (a->owner == this) return DDERR_CANNOTDETACHSURFACE;
            attached.erase(attached.begin() + i);
            a->Release();
            return DD_OK;
        }
    }
    return DDERR_SURFACENOTATTACHED;
}
HRESULT Surface::DoGetAttached(LPDDSCAPS c, Surface** out) {
    *out = nullptr;
    if (!c) return DDERR_INVALIDPARAMS;
    DWORD want = c->dwCaps;
    for (Surface* a : attached) {
        DWORD have = a->caps;
        if (a->isZ) have |= DDSCAPS_ZBUFFER;
        if ((have & want) == want) { a->AddRef(); *out = a; return DD_OK; }
    }
    // flip chains loop back to the front buffer
    if ((want & DDSCAPS_FLIP) && owner && owner->isPrimary && attached.empty()) {
        owner->AddRef(); *out = owner; return DD_OK;
    }
    return DDERR_NOTFOUND;
}
STDMETHODIMP Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE s) { ApiLock apiLock_; return DoAddAttached(From(s)); }
STDMETHODIMP Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE2 s) { ApiLock apiLock_; return DoAddAttached(From(s)); }
STDMETHODIMP Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE3 s) { ApiLock apiLock_; return DoAddAttached(From(s)); }
STDMETHODIMP Surface::DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE s) { ApiLock apiLock_; return DoDeleteAttached(From(s)); }
STDMETHODIMP Surface::DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE2 s) { ApiLock apiLock_; return DoDeleteAttached(From(s)); }
STDMETHODIMP Surface::DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE3 s) { ApiLock apiLock_; return DoDeleteAttached(From(s)); }
STDMETHODIMP Surface::GetAttachedSurface(LPDDSCAPS c, LPDIRECTDRAWSURFACE* o) { ApiLock apiLock_;
    if (!o) return DDERR_INVALIDPARAMS;
    Surface* s; HRESULT hr = DoGetAttached(c, &s); *o = s ? s->As1() : nullptr; return hr;
}
STDMETHODIMP Surface::GetAttachedSurface(LPDDSCAPS c, LPDIRECTDRAWSURFACE2* o) { ApiLock apiLock_;
    if (!o) return DDERR_INVALIDPARAMS;
    Surface* s; HRESULT hr = DoGetAttached(c, &s); *o = s ? s->As2() : nullptr; return hr;
}
STDMETHODIMP Surface::GetAttachedSurface(LPDDSCAPS c, LPDIRECTDRAWSURFACE3* o) { ApiLock apiLock_;
    if (!o) return DDERR_INVALIDPARAMS;
    Surface* s; HRESULT hr = DoGetAttached(c, &s); *o = s ? s->As3() : nullptr; return hr;
}
STDMETHODIMP Surface::EnumAttachedSurfaces(LPVOID ctx, LPDDENUMSURFACESCALLBACK cb) { ApiLock apiLock_;
    if (!cb) return DDERR_INVALIDPARAMS;
    std::vector<Surface*> list = attached;
    for (Surface* a : list) {
        DDSURFACEDESC d; d.dwSize = sizeof d; a->FillDesc(&d);
        a->AddRef();
        if (cb(a->As1(), &d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}

// ---------------------------------------------------------------- blits
static bool ClipRects(RECT& dr, RECT& sr, int dw, int dh, int sw, int sh) {
    // only clip unstretched blits precisely; stretched blits are clipped to the target
    LONG dW = dr.right - dr.left, dH = dr.bottom - dr.top, sW = sr.right - sr.left, sH = sr.bottom - sr.top;
    if (dW <= 0 || dH <= 0 || sW <= 0 || sH <= 0) return false;
    if (dW == sW && dH == sH) {
        if (sr.left < 0) { dr.left -= sr.left; sr.left = 0; }
        if (sr.top < 0) { dr.top -= sr.top; sr.top = 0; }
        if (sr.right > sw) { dr.right -= sr.right - sw; sr.right = sw; }
        if (sr.bottom > sh) { dr.bottom -= sr.bottom - sh; sr.bottom = sh; }
        if (dr.left < 0) { sr.left -= dr.left; dr.left = 0; }
        if (dr.top < 0) { sr.top -= dr.top; dr.top = 0; }
        if (dr.right > dw) { sr.right -= dr.right - dw; dr.right = dw; }
        if (dr.bottom > dh) { sr.bottom -= dr.bottom - dh; dr.bottom = dh; }
    } else {
        if (sr.left < 0) sr.left = 0; if (sr.top < 0) sr.top = 0;
        if (sr.right > sw) sr.right = sw; if (sr.bottom > sh) sr.bottom = sh;
    }
    return dr.right > dr.left && dr.bottom > dr.top && sr.right > sr.left && sr.bottom > sr.top;
}

// Converts raw pixel values from one surface format to another. Built once per pair of
// formats; 8- and 16-bit sources use a lookup table, so converting is one table read per pixel.
struct PixConverter {
    PixFmt src, dst;
    const Palette* pal = nullptr;
    std::vector<uint32_t> lut;      // for 8/16-bit sources: src value -> dst value
    Chan sr, sg, sb, sa, dr, dg, db, da;
    void Build(const Surface* s, const Surface* d) {
        src = s->fmt; dst = d->fmt; pal = s->pal;
        sr = MaskInfo(src.rMask); sg = MaskInfo(src.gMask); sb = MaskInfo(src.bMask); sa = MaskInfo(src.aMask);
        dr = MaskInfo(dst.rMask); dg = MaskInfo(dst.gMask); db = MaskInfo(dst.bMask); da = MaskInfo(dst.aMask);
        lut.clear();
        if (src.bpp == 8 || src.bpp == 16) {
            uint32_t n = src.bpp == 8 ? 256 : 65536;
            lut.resize(n);
            for (uint32_t c = 0; c < n; c++) lut[c] = Slow(c);
        }
    }
    uint32_t Slow(uint32_t c) const {
        uint32_t R, G, B, A = 0xFF;
        if (src.pal8) {
            if (pal) { R = pal->entries[c & 0xFF].peRed; G = pal->entries[c & 0xFF].peGreen; B = pal->entries[c & 0xFF].peBlue; }
            else R = G = B = c & 0xFF;
        } else {
            R = Expand((c & src.rMask) >> sr.shift, sr.bits);
            G = Expand((c & src.gMask) >> sg.shift, sg.bits);
            B = Expand((c & src.bMask) >> sb.shift, sb.bits);
            if (src.aMask) A = Expand((c & src.aMask) >> sa.shift, sa.bits);
        }
        if (dst.pal8) return 0;
        uint32_t v = (Shrink(R, dr.bits) << dr.shift) | (Shrink(G, dg.bits) << dg.shift) | (Shrink(B, db.bits) << db.shift);
        if (dst.aMask) v |= Shrink(A, da.bits) << da.shift;
        return v;
    }
    inline uint32_t Convert(uint32_t c) const { return lut.empty() ? Slow(c) : lut[c]; }
    bool Matches(const Surface* s, const Surface* d) const {
        return memcmp(&src, &s->fmt, sizeof src) == 0 && memcmp(&dst, &d->fmt, sizeof dst) == 0 && (!src.pal8 || pal == s->pal);
    }
};

static const PixConverter& GetConverter(const Surface* s, const Surface* d) {
    // a handful of format pairs are used, so keep a small cache
    static PixConverter cache[8]; static int next = 0;
    for (auto& c : cache) if (!c.lut.empty() && c.Matches(s, d)) return c;
    PixConverter& c = cache[next]; next = (next + 1) % 8;
    c.Build(s, d);
    if (g_cfg.logLevel >= 2) Log("pixel converter %lubpp(%lx/%lx/%lx/%lx) -> %lubpp(%lx/%lx/%lx/%lx)", s->fmt.bpp, s->fmt.rMask, s->fmt.gMask,
                                 s->fmt.bMask, s->fmt.aMask, d->fmt.bpp, d->fmt.rMask, d->fmt.gMask, d->fmt.bMask, d->fmt.aMask);
    return c;
}

// CPU blit between two CPU-side surfaces (handles format conversion, stretching and source colour key)
static void CpuBlit(Surface* dst, const RECT& dr, Surface* src, const RECT& sr, bool key, DWORD keyLo, DWORD keyHi) {
    int dW = dr.right - dr.left, dH = dr.bottom - dr.top, sW = sr.right - sr.left, sH = sr.bottom - sr.top;
    int db = dst->fmt.bpp / 8, sb = src->fmt.bpp / 8;
    bool sameFmt = dst->fmt.bpp == src->fmt.bpp && dst->fmt.rMask == src->fmt.rMask && dst->fmt.gMask == src->fmt.gMask &&
                   dst->fmt.bMask == src->fmt.bMask && dst->fmt.aMask == src->fmt.aMask && dst->fmt.pal8 == src->fmt.pal8;
    const PixConverter* conv = sameFmt ? nullptr : &GetConverter(src, dst);
    // overlapping copy within the same surface needs a temporary copy of the source
    std::vector<uint8_t> tmp;
    const uint8_t* sbase = src->mem.data();
    if (src == dst) { tmp = src->mem; sbase = tmp.data(); }
    bool stretch = dW != sW;
    for (int y = 0; y < dH; y++) {
        int sy = sr.top + (int)((int64_t)y * sH / dH);
        uint8_t* drow = &dst->mem[(size_t)(dr.top + y) * dst->pitch + (size_t)dr.left * db];
        const uint8_t* srow = sbase + (size_t)sy * src->pitch + (size_t)sr.left * sb;
        if (sameFmt && !key && !stretch) { memcpy(drow, srow, (size_t)dW * db); continue; }
        if (sb == 2 && db == 2 && !stretch) {
            const uint16_t* sp = (const uint16_t*)srow; uint16_t* dp = (uint16_t*)drow;
            for (int x = 0; x < dW; x++) {
                uint32_t c = sp[x];
                if (key && c >= keyLo && c <= keyHi) continue;
                dp[x] = (uint16_t)(conv ? conv->lut[c] : c);
            }
            continue;
        }
        for (int x = 0; x < dW; x++) {
            int sx = stretch ? (int)((int64_t)x * sW / dW) : x;
            DWORD c = ReadPix(srow + (size_t)sx * sb, src->fmt.bpp);
            if (key && c >= keyLo && c <= keyHi) continue;
            if (conv) c = conv->Convert(c);
            WritePix(drow + (size_t)x * db, dst->fmt.bpp, c);
        }
    }
}

static void CpuFill(Surface* dst, const RECT& r, DWORD color) {
    int db = dst->fmt.bpp / 8;
    for (int y = r.top; y < r.bottom; y++) {
        uint8_t* row = &dst->mem[(size_t)y * dst->pitch + (size_t)r.left * db];
        if (db == 2) { uint16_t* p = (uint16_t*)row; for (int x = r.left; x < r.right; x++) *p++ = (uint16_t)color; }
        else for (int x = r.left; x < r.right; x++) { WritePix(row, dst->fmt.bpp, color); row += db; }
    }
}

// An ordinary write makes the written pixels of an off-screen copy solid again.
static void SolidCoverage(Surface* s, const RECT& r) {
    if (!s->hasCov) return;
    for (int y = r.top; y < r.bottom; y++)
        memset(&s->cov[(size_t)y * s->w + r.left], 255, r.right - r.left);
}

// Does a 2D operation cover the whole widescreen 3D area of this buffer?
static bool CoversHole(const Surface* s, const RECT& r) {
    extern float g_sceneTop, g_sceneHeight;
    LONG top = (LONG)(g_sceneTop * s->h), bottom = (LONG)((g_sceneTop + g_sceneHeight) * s->h);
    return r.left <= 0 && r.right >= s->w && r.top <= top && r.bottom >= bottom;
}

void MenuNoteBackground(const uint16_t* px, int pitchBytes, int w, int h, uint8_t& cache, bool fullScreen);
void MenuLeaveOptions();
void VideoNoteBlit(const uint8_t* srcMem, size_t srcBytes, const RECT& dst);
GpuTex* VideoOverlay(RECT& gameDst, float* uv, int& mode);
// where the game's message lines land in its picture this frame (camera.cpp: g_msgDrawing)
extern volatile bool g_msgDrawing;
static RECT s_msgRect = {};
static void NoteMessageDraw(LONG l, LONG t, LONG r, LONG b) {
    if (r <= l || b <= t) return;
    if (s_msgRect.right <= s_msgRect.left) s_msgRect = { l, t, r, b };
    else { if (l < s_msgRect.left) s_msgRect.left = l; if (t < s_msgRect.top) s_msgRect.top = t;
           if (r > s_msgRect.right) s_msgRect.right = r; if (b > s_msgRect.bottom) s_msgRect.bottom = b; }
}
// (a frame shown again with no new one drawn - the GoCode menu's pause, a window change - keeps the
// messages where the frame last had them)
static RECT s_lastMsgRect = {};
static bool s_representing = false;
RECT TakeMessageRect(bool paused) {
    if (s_representing) return s_lastMsgRect;
    RECT r = s_msgRect; s_msgRect = {};
    // a paused frame (the game's pause menu) shows the messages of the frame before it without
    // drawing them again: they stay where that frame had them
    if (paused && r.right <= r.left) return s_lastMsgRect;
    s_lastMsgRect = r;
    return r;
}
// The game's mouse pointer (a 32x32 picture with a see-through colour) is drawn by the game
// into its 640x480 picture, after it saves what the pointer will cover (a 68x64 copy starting
// 3 pixels to its left) and before the flip; next frame it puts the saved copy back. Over the
// widescreen 3D view (the pause menu, the mission's start prompt) the game's dialogs are drawn
// at the HUD's scale in the middle of the screen, so a pointer drawn into the picture would only
// show inside the game's 640x480 there (and split where the HUD's rows are drawn elsewhere).
// There Sherman leaves the pointer out of the picture and draws it itself, on top, at the
// place the game chose: wherever the real pointer is.
static Surface* s_saveFrom = nullptr; static RECT s_saveRect = {};
static bool GamePointerBlt(Surface* dst, const RECT* dstRect, Surface* src, const RECT* srcRect, DWORD flags) {
    if (!src || !dstRect) return false;
    // the save of what the pointer covers
    if (!dst->isRT && dst->w == 68 && dst->h == 64 && src->isRT && srcRect) { s_saveFrom = src; s_saveRect = *srcRect; return false; }
    if (!dst->isRT || src->isRT) return false;
    // the saved copy put back: the pointer is gone from that picture
    if (src->w == 68 && src->h == 64 && dst->ptrOn && dstRect->left == dst->ptrGame.x - 3 && dstRect->top == dst->ptrGame.y) {
        dst->ptrOn = false;
        return false;
    }
    // the pointer itself, right after the save of its place
    if (src->w != 32 || src->h != 32 || !(flags & DDBLT_KEYSRC) || !src->hasCkSrc) return false;
    RECT sr = srcRect ? *srcRect : RECT{ 0, 0, 32, 32 };
    if (dstRect->right - dstRect->left != sr.right - sr.left || dstRect->bottom - dstRect->top != sr.bottom - sr.top) return false;
    RECT at = { dstRect->left - sr.left, dstRect->top - sr.top, 0, 0 };
    at.right = at.left + 32; at.bottom = at.top + 32;
    if (s_saveFrom != dst || s_saveRect.top != at.top || s_saveRect.left > at.left || s_saveRect.right < at.left + 1) return false;
    s_saveFrom = nullptr;
    POINT game = { at.left, at.top };
    // (the game was given the nearest place inside its picture: shown where the real pointer is)
    bool InputPointerShift(LONG x, LONG y, double& dx, double& dy);
    double sx, sy;
    if (InputPointerShift(at.left + 1, at.top + 1, sx, sy)) {
        LONG ox = (LONG)floor(sx + 0.5), oy = (LONG)floor(sy + 0.5);
        at.left += ox; at.right += ox; at.top += oy; at.bottom += oy;
    }
    if (src->mem.empty()) return false;
    std::vector<uint32_t> px;
    DWORD lo = src->ckSrc.dwColorSpaceLowValue, hi = src->ckSrc.dwColorSpaceHighValue;
    SurfaceToRGBA(src, px, true, lo, hi < lo ? lo : hi);
    if (px.size() != (size_t)src->w * src->h) return false;
    g_rend.SetGamePointerImage(px.data(), src->w, src->h);
    dst->ptrOn = true; dst->ptrAt = at; dst->ptrGame = game;
    LogOnce("gamepointer", "mouse pointer drawn by Sherman (on top, anywhere on the screen)");
    if (g_cfg.logLevel >= 2) { static int n = 0; static RECT last = {}; if ((at.left != last.left || at.top != last.top) && n++ < 200) Log("pointer: at %ld,%ld", at.left, at.top); last = at; }
    if (dst->isPrimary) dst->Presented();
    return true;
}
HRESULT Surface::DoBlt(LPRECT dstRect, Surface* src, LPRECT srcRect, DWORD flags, LPDDBLTFX fx) {
    if (GamePointerBlt(this, dstRect, src, srcRect, flags)) return DD_OK;
    if (g_msgDrawing && isRT && dstRect) NoteMessageDraw(dstRect->left, dstRect->top, dstRect->right, dstRect->bottom);
    // 2D drawn across the line between the 3D view and the HUD (the chat box) belongs with the HUD
    if (isRT && wideThisFrame) {
        RECT d = dstRect ? *dstRect : RECT{ 0, 0, w, h };
        int vh = g_rend.MainViewHeight();
        // (a wide, short strip such as the chat box (480x28) - not the mouse pointer or what it covers)
        if (vh > 0 && d.top < vh && d.bottom > vh && d.top >= vh - 64 && (d.left > 0 || d.right < w) &&
            d.right - d.left >= 200 && d.bottom - d.top <= 48)
            { if (!hudTop || d.top < hudTop) hudTop = d.top; if (d.bottom > hudBottom) hudBottom = d.bottom; }
    }
    // a film frame going on screen (Sherman can show the film's own full-resolution picture)
    if (isRT && src && !src->isRT && !src->mem.empty()) VideoNoteBlit(src->mem.data(), src->mem.size(), dstRect ? *dstRect : RECT{ 0, 0, w, h });
    // the Options screen is recognised by its background picture going on screen
    if (isRT && src && !src->isRT && src->w == 640 && src->h == 480 && src->fmt.bpp == 16 && !src->mem.empty())
    {
        RECT d = dstRect ? *dstRect : RECT{ 0, 0, w, h };
        bool full = d.left <= 0 && d.top <= 0 && d.right >= w && d.bottom >= h;
        MenuNoteBackground((const uint16_t*)src->mem.data(), src->pitch, src->w, src->h, src->bgId, full);
    }
    if (src && src->hasHole && g_cfg.logLevel >= 2) Log("holecopy: %dx%d rt=%d caps=%lx <- src caps=%lx", w, h, isRT, caps, src->caps);
    if (src && src->hasHole) {
        char key[96]; snprintf(key, sizeof key, "holecopy-%dx%d-%d", w, h, isRT);
        LogOnce(key, "copy from widescreen buffer into %dx%d surface (rt=%d) src=%s", w, h, isRT,
                srcRect ? "rect" : "full");
    }
    if (hasHole) {
        RECT full = dstRect ? *dstRect : RECT{ 0, 0, w, h };
        bool keyed = (flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE)) != 0;
        bool opaqueOp = !keyed && ((flags & DDBLT_COLORFILL) || (src && !src->isRT));
        if (opaqueOp && CoversHole(this, full)) { hasHole = false; if (flags & DDBLT_COLORFILL) holeFilled = true; }
    }
    if (isRT && dimmed) {
        RECT full = dstRect ? *dstRect : RECT{ 0, 0, w, h };
        bool keyed = (flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE)) != 0;
        bool opaqueOp = !keyed && ((flags & DDBLT_COLORFILL) || src);
        if (opaqueOp && full.left <= 0 && full.top <= 0 && full.right >= w && full.bottom >= h) dimmed = false;
    }
    // a straight copy of a whole render target carries its widescreen state along
    if (src && src->isRT && src != this && isRT && !(flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE | DDBLT_COLORFILL))) {
        RECT full = dstRect ? *dstRect : RECT{ 0, 0, w, h };
        if (CoversHole(this, full)) {
            hasHole = src->hasHole;
            if (hasHole) TakeSceneFrom(src);
            if (full.left <= 0 && full.top <= 0 && full.right >= w && full.bottom >= h) dimmed = src->dimmed;
        }
    }
    extern int g_censusFrame;
    if (g_censusFrame > 0 && !isRT && src && src->isRT)
        Log("census: blt from %s to offscreen %dx%d src rect=%ld,%ld-%ld,%ld", src->isPrimary ? "primary" : "back", w, h,
            srcRect ? srcRect->left : 0, srcRect ? srcRect->top : 0, srcRect ? srcRect->right : src->w, srcRect ? srcRect->bottom : src->h);
    if (g_censusFrame > 0 && isRT)
        Log("census: blt to %s %dx%d dst=%ld,%ld-%ld,%ld src=%dx%d srcRT=%d srcHole=%d srcCaps=%lx flags=%lx", isPrimary ? "primary" : "back", w, h,
            dstRect ? dstRect->left : 0, dstRect ? dstRect->top : 0, dstRect ? dstRect->right : w, dstRect ? dstRect->bottom : h,
            src ? src->w : 0, src ? src->h : 0, src ? src->isRT : 0, src ? src->hasHole : 0, src ? src->caps : 0, flags);
    RECT dr = dstRect ? *dstRect : RECT{ 0, 0, w, h };
    if (flags & DDBLT_COLORFILL) {
        if (!fx) return DDERR_INVALIDPARAMS;
        if (dr.left < 0) dr.left = 0; if (dr.top < 0) dr.top = 0;
        if (dr.right > w) dr.right = w; if (dr.bottom > h) dr.bottom = h;
        if (dr.right <= dr.left || dr.bottom <= dr.top) return DD_OK;
        if (isRT && (isPrimary || gpuNewer) && EnsureGpu(this)) {
            SyncToGPU();
            g_rend.Fill(&gpu, dr, RGBFromColor(fx->dwFillColor));
            gpuNewer = true;
            // a cleared screen is shown with whatever the game draws next, not on its own
            if (isPrimary) MarkPending(this);
        } else {
            CpuFill(this, dr, fx->dwFillColor);
            SolidCoverage(this, dr);
            cpuDirty = true;
        }
        return DD_OK;
    }
    if (flags & DDBLT_DEPTHFILL) {
        float z = fmt.bpp == 16 ? (fx ? (fx->dwFillDepth & 0xFFFF) / 65535.0f : 1.0f) : (fx ? fx->dwFillDepth / 4294967295.0f : 1.0f);
        if (z > 1) z = 1;
        if (isZ && depth.d) g_rend.ClearDepth(&depth, z);
        // the widescreen 3D view has its own depth buffer
        if (isZ && g_rend.SceneDepth()->d) g_rend.ClearDepth(g_rend.SceneDepth(), z);
        return DD_OK;
    }
    if (!src) {
        if (flags & DDBLT_ROP) { LogOnce("bltrop", "Blt with ROP and no source (rop=0x%lx) ignored", fx ? fx->dwROP : 0); return DD_OK; }
        return DDERR_INVALIDPARAMS;
    }
    RECT sr = srcRect ? *srcRect : RECT{ 0, 0, src->w, src->h };
    if (!dstRect && !srcRect && (src->w != w || src->h != h)) { sr = RECT{ 0, 0, src->w, src->h }; }
    if (!ClipRects(dr, sr, w, h, src->w, src->h)) return DD_OK;

    bool key = false; DWORD kLo = 0, kHi = 0;
    if ((flags & DDBLT_KEYSRCOVERRIDE) && fx) { key = true; kLo = fx->ddckSrcColorkey.dwColorSpaceLowValue; kHi = fx->ddckSrcColorkey.dwColorSpaceHighValue; }
    else if ((flags & DDBLT_KEYSRC) && src->hasCkSrc) { key = true; kLo = src->ckSrc.dwColorSpaceLowValue; kHi = src->ckSrc.dwColorSpaceHighValue; }
    if (kHi < kLo) kHi = kLo;
    if (flags & (DDBLT_KEYDEST | DDBLT_KEYDESTOVERRIDE)) LogOnce("bltkeydest", "Blt: destination colour key not supported");

    bool stretch = (dr.right - dr.left) != (sr.right - sr.left) || (dr.bottom - dr.top) != (sr.bottom - sr.top);
    // The game dims the screen behind its dialogs by laying a see-through 64x64 pattern
    // across the whole 640x480 picture. Remember it, so the widescreen sides get dimmed too.
    if (isRT && key && !src->isRT && src->w == 64 && src->h == 64 && dr.left % 64 == 0 && dr.top % 64 == 0) {
        if (++dimTiles >= 60 && !dimmed) {
            dimmed = true;
            // learn the pattern: a one-pixel checker of one colour (anything else: plain 50% dim)
            extern int g_dimParity; extern uint32_t g_dimColor;
            std::vector<uint32_t> px;
            SurfaceToRGBA(src, px, true, kLo, kHi);
            bool checker = true;
            for (int y = 0; y < 64 && checker; y++)
                for (int x = 0; x < 64; x++)
                    if (((px[y * 64 + x] >> 24) != 0) != ((((x + y) & 1) == 0) == ((px[0] >> 24) != 0))) { checker = false; break; }
            g_dimParity = checker ? ((px[0] >> 24) != 0 ? 0 : 1) : -1;
            g_dimColor = (px[0] >> 24) != 0 ? (px[0] & 0xFFFFFF) : (px[1] & 0xFFFFFF);
            if (!checker) g_dimColor = 0;
            LogOnce("dimscreen", "dim-screen pattern detected: dimming the widescreen sides as well");
        }
    }
    // While a back buffer's memory copy is current (the game has just drawn into it directly),
    // 2D pictures are drawn into memory too: going to the GPU and back after every small
    // picture made screens that mix both (the planning map) slow.
    bool cpuCurrent = isRT && !isPrimary && !gpuNewer && !src->isRT && !src->hasCov;
    if (isRT && src != this && !cpuCurrent && EnsureGpu(this)) {
        SyncToGPU();
        GpuTex* st = src->GetTexture(key, kLo);
        if (st) {
            g_rend.Blit(&gpu, dr, st, sr, key, false, (src->isRT || src->hasCov) && !key);
            gpuNewer = true;
            if (isPrimary) Presented();
            return DD_OK;
        }
    }
    // CPU path
    if (isRT) SyncToCPU();
    if (src->isRT && src != this) src->SyncRectToCPU(sr); else src->SyncToCPU();
    CpuBlit(this, dr, src, sr, key, kLo, kHi);
    if (!isRT) {
        if (src->isRT && src->hasHole && !stretch && !key && EnsureGpu(src)) {
            // copying part of a widescreen buffer: keep note of its see-through pixels
            std::vector<uint32_t> px;
            if (g_rend.ReadbackRect(src->gpu, sr, px)) {
                if (!hasCov) { cov.assign((size_t)w * h, 255); hasCov = true; }
                int rw = sr.right - sr.left;
                for (int y = 0; y < dr.bottom - dr.top; y++)
                    for (int x = 0; x < dr.right - dr.left; x++)
                        cov[(size_t)(dr.top + y) * w + dr.left + x] = (uint8_t)(px[(size_t)y * rw + x] >> 24);
            }
        } else if (src->hasCov && !stretch && !key) {
            if (!hasCov) { cov.assign((size_t)w * h, 255); hasCov = true; }
            for (int y = 0; y < dr.bottom - dr.top; y++)
                memcpy(&cov[(size_t)(dr.top + y) * w + dr.left], &src->cov[(size_t)(sr.top + y) * src->w + sr.left], dr.right - dr.left);
        } else SolidCoverage(this, dr);
    }
    cpuDirty = true;
    if (isRT && isPrimary) Presented();     // other render targets upload when the GPU next needs them
    (void)stretch;
    return DD_OK;
}

HRESULT Surface::DoBltFast(DWORD x, DWORD y, Surface* src, LPRECT srcRect, DWORD trans) {
    if (g_msgDrawing && isRT && srcRect) NoteMessageDraw((LONG)x, (LONG)y, (LONG)x + srcRect->right - srcRect->left, (LONG)y + srcRect->bottom - srcRect->top);
    if (!src) return DDERR_INVALIDPARAMS;
    RECT sr = srcRect ? *srcRect : RECT{ 0, 0, src->w, src->h };
    RECT dr = { (LONG)x, (LONG)y, (LONG)x + (sr.right - sr.left), (LONG)y + (sr.bottom - sr.top) };
    DWORD flags = 0;
    if (trans & DDBLTFAST_SRCCOLORKEY) flags |= DDBLT_KEYSRC;
    if (trans & DDBLTFAST_DESTCOLORKEY) flags |= DDBLT_KEYDEST;
    return DoBlt(&dr, src, &sr, flags, nullptr);
}

static HRESULT TimedBlt(Surface* dst, LPRECT d, Surface* src, LPRECT sr, DWORD f, LPDDBLTFX fx) {
    uint64_t a = plat::Micros();
    HRESULT hr = dst->DoBlt(d, src, sr, f, fx);
    double ms = (plat::Micros() - a) / 1000.0;
    static int slow = 0;
    if (ms > 4 && slow < 40 && g_cfg.logLevel >= 2) {
        slow++;
        Log("slow Blt %.1f ms: dst %dx%d bpp%lu rt=%d tex=%d  src %dx%d bpp%lu rt=%d tex=%d  flags=%lx rect=%s",
            ms, dst->w, dst->h, dst->fmt.bpp, dst->isRT, dst->isTexture, src ? src->w : 0, src ? src->h : 0, src ? src->fmt.bpp : 0,
            src ? src->isRT : 0, src ? src->isTexture : 0, f, d ? "yes" : "no");
    }
    return hr;
}
STDMETHODIMP Surface::Blt(LPRECT d, LPDIRECTDRAWSURFACE s, LPRECT sr, DWORD f, LPDDBLTFX fx) { ApiLock apiLock_; return TimedBlt(this, d, From(s), sr, f, fx); }
STDMETHODIMP Surface::Blt(LPRECT d, LPDIRECTDRAWSURFACE2 s, LPRECT sr, DWORD f, LPDDBLTFX fx) { ApiLock apiLock_; return DoBlt(d, From(s), sr, f, fx); }
STDMETHODIMP Surface::Blt(LPRECT d, LPDIRECTDRAWSURFACE3 s, LPRECT sr, DWORD f, LPDDBLTFX fx) { ApiLock apiLock_; return DoBlt(d, From(s), sr, f, fx); }
STDMETHODIMP Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE s, LPRECT r, DWORD t) { ApiLock apiLock_; return DoBltFast(x, y, From(s), r, t); }
STDMETHODIMP Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE2 s, LPRECT r, DWORD t) { ApiLock apiLock_; return DoBltFast(x, y, From(s), r, t); }
STDMETHODIMP Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE3 s, LPRECT r, DWORD t) { ApiLock apiLock_; return DoBltFast(x, y, From(s), r, t); }
STDMETHODIMP Surface::BltBatch(LPDDBLTBATCH, DWORD, DWORD) { ApiLock apiLock_; UNIMPL("Surface::BltBatch"); return DDERR_UNSUPPORTED; }

// ---------------------------------------------------------------- flip
int g_censusFrame = 0;
int g_worldDraws = 0; float g_worldCam[3] = { 0, 0, 0 };
// A mission frame in which none of the scenery was drawn (the view all black, which can happen at
// some doorways): logged with where the camera last was, so the place can be found
bool GameInMission();
static void ReportBlankView() {
    static int blank = 0, reports = 0;
    bool inMission = GameInMission();
    if (inMission && g_worldDraws == 0) {
        if (blank++ == 0 && reports < 40) {
            reports++;
            Log("view: nothing of the scenery drawn (camera last at %.1f %.1f %.1f)", g_worldCam[0], g_worldCam[1], g_worldCam[2]);
        }
    } else if (blank) {
        if (inMission && reports <= 40) Log("view: scenery drawn again after %d frames (camera at %.1f %.1f %.1f)", blank, g_worldCam[0], g_worldCam[1], g_worldCam[2]);
        blank = 0;
    }
    g_worldDraws = 0;
}
// The picture last shown, shown again (the GOCODE MENU keeps the game still and redraws over it)
void RepresentFront() {
    ApiLock apiLock_;
    struct Flag { Flag() { s_representing = true; } ~Flag() { s_representing = false; } } flag;
    Surface* front = s_shownFront;
    if (!front || !front->gpu.tex) return;
    extern float g_sceneTop, g_sceneHeight;
    if (front->hasHole)
        { (g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(nullptr)); g_rend.SetHudTop(front->hudTop, front->hudBottom); g_rend.SetGamePointer(front->ptrOn, front->ptrAt); g_rend.Present(&front->gpu, g_cfg.vsync != 0, front->sceneSrc ? front->sceneSrc : g_rend.Scene(), g_sceneTop, g_sceneHeight, front->dimmed); }
    else { g_rend.SetGamePointer(front->ptrOn, front->ptrAt); (g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(nullptr)); g_rend.Present(&front->gpu, g_cfg.vsync != 0); }
}
uint64_t g_ddrawReleasedMicros = 0;          // (timing: d3d.cpp)
unsigned g_flipCount = 0;                         // frames shown (d3d.cpp)
bool PadHideBeforeFlip();                     // (gamepad.cpp: the Multiplayer screen's M PLAYER button)
HRESULT Surface::DoFlip() {
    g_flipCount++;
    ReportBlankView();
    { static int frames = 0; frames++;
      if (g_censusFrame > 0) { Log("census: ---- end of frame"); g_censusFrame = 0; }
      extern int g_framesSinceDevice; g_framesSinceDevice++;
      bool trigger = false;
      if (g_cfg.logLevel >= 2 && frames % 30 == 0 && plat::Exists("census.trigger")) {
          uint32_t err; plat::Remove("census.trigger", err); trigger = true;
      }
      if (g_cfg.logLevel >= 2 && (trigger || frames % 900 == 0 || g_framesSinceDevice <= 4 || g_framesSinceDevice == 40)) { g_censusFrame = 1; Log("census: ---- frame %d (%d after device)", frames, g_framesSinceDevice); } }
    Surface* front = this;
    while (front->owner) front = front->owner;
    Surface* back = front->GetBackBuffer();
    if (!back) return DDERR_NOTFLIPPABLE;
    if (!EnsureGpu(front) || !EnsureGpu(back)) return DD_OK;
    front->SyncToGPU();
    back->SyncToGPU();
    // A real flip exchanges the buffers: afterwards the back buffer holds the frame shown
    // before. The game relies on this (it erases its mouse pointer separately in each buffer),
    // so swap the contents rather than copying.
    std::swap(front->gpu, back->gpu);
    std::swap(front->mem, back->mem);
    std::swap(front->cpuDirty, back->cpuDirty);
    std::swap(front->gpuNewer, back->gpuNewer);
    std::swap(front->rbMem, back->rbMem);
    std::swap(front->rbPixels, back->rbPixels);
    std::swap(front->hasHole, back->hasHole);
    std::swap(front->sceneSrc, back->sceneSrc);
    std::swap(front->dimmed, back->dimmed);
    std::swap(front->hudTop, back->hudTop);
    std::swap(front->hudBottom, back->hudBottom);
    std::swap(front->ptrOn, back->ptrOn);
    std::swap(front->ptrAt, back->ptrAt);
    std::swap(front->ptrGame, back->ptrGame);
    front->dimTiles = back->dimTiles = 0;
    front->holeFilled = back->holeFilled = false;
    front->wideThisFrame = back->wideThisFrame = false;
    extern float g_sceneTop, g_sceneHeight;
    extern int g_censusFrame;
    if (g_censusFrame > 0) Log("census: flip, front hole=%d frozen=%d", front->hasHole, front->sceneSrc != nullptr);
    ForgetPendingPresent(nullptr);            // the flip shows the latest picture anyway
    if (PadHideBeforeFlip()) return DD_OK;    // (its first picture, with the button: not shown)
    s_shownFront = front;
    if (front->hasHole)
        { (g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(VideoOverlay(g_rend.VideoDst(), g_rend.VideoUV(), g_rend.VideoMode()))); g_rend.SetHudTop(front->hudTop, front->hudBottom); g_rend.SetGamePointer(front->ptrOn, front->ptrAt); g_rend.Present(&front->gpu, g_cfg.vsync != 0, front->sceneSrc ? front->sceneSrc : g_rend.Scene(), g_sceneTop, g_sceneHeight, front->dimmed); }
    else { g_rend.SetGamePointer(front->ptrOn, front->ptrAt); (g_rend.SetMenuOverlay(MenuFrame()), g_rend.SetVideoOverlay(VideoOverlay(g_rend.VideoDst(), g_rend.VideoUV(), g_rend.VideoMode()))); g_rend.Present(&front->gpu, g_cfg.vsync != 0); }
    return DD_OK;
}
STDMETHODIMP Surface::Flip(LPDIRECTDRAWSURFACE, DWORD) { ApiLock apiLock_; return DoFlip(); }
STDMETHODIMP Surface::Flip(LPDIRECTDRAWSURFACE2, DWORD) { ApiLock apiLock_; return DoFlip(); }
STDMETHODIMP Surface::Flip(LPDIRECTDRAWSURFACE3, DWORD) { ApiLock apiLock_; return DoFlip(); }

// ---------------------------------------------------------------- overlays (unused)
STDMETHODIMP Surface::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE2, LPRECT, DWORD, LPDDOVERLAYFX) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE3, LPRECT, DWORD, LPDDOVERLAYFX) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE2) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE3) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::AddOverlayDirtyRect(LPRECT) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }
STDMETHODIMP Surface::GetOverlayPosition(LPLONG, LPLONG) { ApiLock apiLock_; return DDERR_NOTAOVERLAYSURFACE; }
STDMETHODIMP Surface::SetOverlayPosition(LONG, LONG) { ApiLock apiLock_; return DDERR_NOTAOVERLAYSURFACE; }
STDMETHODIMP Surface::UpdateOverlayDisplay(DWORD) { ApiLock apiLock_; return DDERR_UNSUPPORTED; }

// ---------------------------------------------------------------- misc
STDMETHODIMP Surface::GetBltStatus(DWORD) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Surface::GetFlipStatus(DWORD) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Surface::GetCaps(LPDDSCAPS c) { ApiLock apiLock_; if (!c) return DDERR_INVALIDPARAMS; c->dwCaps = caps; return DD_OK; }
STDMETHODIMP Surface::GetClipper(LPDIRECTDRAWCLIPPER* c) { ApiLock apiLock_;
    if (!c) return DDERR_INVALIDPARAMS;
    if (!clip) { *c = nullptr; return DDERR_NOCLIPPERATTACHED; }
    clip->AddRef(); *c = clip; return DD_OK;
}
STDMETHODIMP Surface::SetClipper(LPDIRECTDRAWCLIPPER c) { ApiLock apiLock_;
    Clipper* cl = (Clipper*)LookupPtr(c, OT_CLIPPER);
    if (cl) cl->AddRef();
    if (clip) clip->Release();
    clip = cl;
    return DD_OK;
}
STDMETHODIMP Surface::GetColorKey(DWORD flags, LPDDCOLORKEY k) { ApiLock apiLock_;
    if (!k) return DDERR_INVALIDPARAMS;
    if (flags & DDCKEY_SRCBLT) { if (!hasCkSrc) return DDERR_NOCOLORKEY; *k = ckSrc; return DD_OK; }
    if (flags & DDCKEY_DESTBLT) { if (!hasCkDst) return DDERR_NOCOLORKEY; *k = ckDst; return DD_OK; }
    return DDERR_INVALIDPARAMS;
}
STDMETHODIMP Surface::SetColorKey(DWORD flags, LPDDCOLORKEY k) { ApiLock apiLock_;
    if (flags & DDCKEY_SRCBLT) {
        hasCkSrc = k != nullptr;
        if (k) { ckSrc = *k; if (!(flags & DDCKEY_COLORSPACE)) ckSrc.dwColorSpaceHighValue = ckSrc.dwColorSpaceLowValue; }
        if (!isRT) cpuDirty = true;            // re-bake the key into the GPU copy
        return DD_OK;
    }
    if (flags & DDCKEY_DESTBLT) {
        hasCkDst = k != nullptr;
        if (k) ckDst = *k;
        return DD_OK;
    }
    return DD_OK;
}

STDMETHODIMP Surface::GetDC(HDC* out) { ApiLock apiLock_;
    if (!out) return DDERR_INVALIDPARAMS;
    extern int g_censusFrame;
    if (g_censusFrame > 0 && isRT) Log("census: GetDC on %s", isPrimary ? "primary" : "back");
    if (dc) return DDERR_DCALREADYCREATED;
    SyncToCPU();
    struct { BITMAPINFOHEADER h; DWORD masks[256]; } bi = {};
    bi.h.biSize = sizeof(BITMAPINFOHEADER);
    bi.h.biWidth = pitch / (fmt.bpp / 8);
    bi.h.biHeight = -h;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = (WORD)fmt.bpp;
    if (fmt.pal8) {
        bi.h.biCompression = BI_RGB;
        RGBQUAD* q = (RGBQUAD*)bi.masks;
        for (int i = 0; i < 256; i++) {
            const PALETTEENTRY* e = pal ? &pal->entries[i] : nullptr;
            q[i].rgbRed = e ? e->peRed : i; q[i].rgbGreen = e ? e->peGreen : i; q[i].rgbBlue = e ? e->peBlue : i;
        }
    } else if (fmt.bpp == 16 || fmt.bpp == 32) {
        bi.h.biCompression = BI_BITFIELDS;
        bi.masks[0] = fmt.rMask; bi.masks[1] = fmt.gMask; bi.masks[2] = fmt.bMask;
    }
    HDC screen = (HDC)plat::DrawContextFor(nullptr);
    dib = (HBITMAP)plat::BitmapWithBits(screen, &bi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    dc = (HDC)plat::DrawContextLike(screen);
    plat::DrawContextRelease(nullptr, screen);
    if (!dib || !dc) { Log("GetDC: DIB creation failed"); if (dc) plat::DrawContextDelete(dc); if (dib) plat::DrawDelete(dib); dc = nullptr; dib = nullptr; return DDERR_GENERIC; }
    oldBmp = (HGDIOBJ)plat::DrawSelect(dc, dib);
    memcpy(dibBits, mem.data(), mem.size());
    *out = dc;
    return DD_OK;
}
STDMETHODIMP Surface::ReleaseDC(HDC hdc) { ApiLock apiLock_;
    if (!dc || hdc != dc) return DDERR_NODC;
    plat::DrawFlush();
    memcpy(mem.data(), dibBits, mem.size());
    plat::DrawSelect(dc, oldBmp); plat::DrawContextDelete(dc); plat::DrawDelete(dib);
    dc = nullptr; dib = nullptr; dibBits = nullptr;
    cpuDirty = true;
    if (isRT && isPrimary) Presented();     // other render targets upload when the GPU next needs them
    return DD_OK;
}

STDMETHODIMP Surface::GetPalette(LPDIRECTDRAWPALETTE* p) { ApiLock apiLock_;
    if (!p) return DDERR_INVALIDPARAMS;
    if (!pal) { *p = nullptr; return DDERR_NOPALETTEATTACHED; }
    pal->AddRef(); *p = pal; return DD_OK;
}
STDMETHODIMP Surface::SetPalette(LPDIRECTDRAWPALETTE p) { ApiLock apiLock_;
    Palette* np = (Palette*)LookupPtr(p, OT_PALETTE);
    if (np) np->AddRef();
    if (pal) pal->Release();
    pal = np;
    cpuDirty = true;
    return DD_OK;
}
STDMETHODIMP Surface::GetPixelFormat(LPDDPIXELFORMAT pf) { ApiLock apiLock_; if (!pf) return DDERR_INVALIDPARAMS; PixFmtToDD(fmt, *pf); return DD_OK; }
STDMETHODIMP Surface::GetSurfaceDesc(LPDDSURFACEDESC d) { ApiLock apiLock_; if (!d) return DDERR_INVALIDPARAMS; FillDesc(d); return DD_OK; }
STDMETHODIMP Surface::Initialize(LPDIRECTDRAW, LPDDSURFACEDESC) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Surface::IsLost() { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Surface::Restore() { ApiLock apiLock_; return DD_OK; }

STDMETHODIMP Surface::Lock(LPRECT r, LPDDSURFACEDESC d, DWORD flags, HANDLE) { ApiLock apiLock_;
    if (!d) return DDERR_INVALIDPARAMS;
    extern int g_censusFrame;
    if (g_censusFrame > 0 && isRT) Log("census: lock %s rect=%s flags=%lx", isPrimary ? "primary" : "back",
        r ? "yes" : "no", flags);
    if (isZ) LogOnce("lockz", "Lock on z-buffer: contents are not available (returning empty memory)");
    SyncToCPU();
    FillDesc(d);
    size_t off = 0;
    if (r) off = (size_t)r->top * pitch + (size_t)r->left * (fmt.bpp / 8);
    d->dwFlags |= DDSD_LPSURFACE;
    d->lpSurface = mem.data() + off;
    lockCount++;
    lockReadOnly = (flags & DDLOCK_READONLY) != 0;
    if (!lockReadOnly && hasCov) { hasCov = false; cov.clear(); }
    return DD_OK;
}
STDMETHODIMP Surface::Unlock(LPVOID) { ApiLock apiLock_;
    if (lockCount > 0) lockCount--;
    if (!lockReadOnly && !isZ) {
        cpuDirty = true;
        bgId = 0;
        if (isRT && isPrimary) Presented();     // other render targets upload when the GPU next needs them
    }
    lockReadOnly = false;
    return DD_OK;
}

STDMETHODIMP Surface::GetDDInterface(LPVOID* p) { ApiLock apiLock_;
    if (!p) return DDERR_INVALIDPARAMS;
    if (!g_ddraw) return DDERR_GENERIC;
    g_ddraw->AddRef(); *p = g_ddraw->AsDD1(); return DD_OK;
}
STDMETHODIMP Surface::PageLock(DWORD) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Surface::PageUnlock(DWORD) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Surface::SetSurfaceDesc(LPDDSURFACEDESC, DWORD) { ApiLock apiLock_; UNIMPL("Surface::SetSurfaceDesc"); return DDERR_UNSUPPORTED; }

// ---------------------------------------------------------------- IDirect3DTexture(2)
STDMETHODIMP Surface::Initialize(IDirect3DDevice*, IDirectDrawSurface*) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
static D3DTEXTUREHANDLE AssignHandle(Surface* s) {
    if (!s->handle) { s_texHandles.push_back(s); s->handle = (D3DTEXTUREHANDLE)s_texHandles.size(); }
    return s->handle;
}
STDMETHODIMP Surface::GetHandle(IDirect3DDevice*, D3DTEXTUREHANDLE* h) { ApiLock apiLock_; if (!h) return DDERR_INVALIDPARAMS; *h = AssignHandle(this); return D3D_OK; }
STDMETHODIMP Surface::GetHandle(IDirect3DDevice2*, D3DTEXTUREHANDLE* h) { ApiLock apiLock_; if (!h) return DDERR_INVALIDPARAMS; *h = AssignHandle(this); return D3D_OK; }
STDMETHODIMP Surface::PaletteChanged(DWORD, DWORD) { ApiLock apiLock_; cpuDirty = true; return D3D_OK; }
static HRESULT LoadFrom(Surface* dst, Surface* src) {
    if (!src) return DDERR_INVALIDPARAMS;
    src->SyncToCPU();
    if (src->w == dst->w && src->h == dst->h && src->fmt.bpp == dst->fmt.bpp && src->pitch == dst->pitch) {
        dst->mem = src->mem;
    } else {
        RECT r = { 0, 0, dst->w, dst->h }, sr = { 0, 0, src->w, src->h };
        CpuBlit(dst, r, src, sr, false, 0, 0);
    }
    if (src->pal) { if (dst->pal != src->pal) { src->pal->AddRef(); if (dst->pal) dst->pal->Release(); dst->pal = src->pal; } }
    if (src->hasCkSrc) { dst->hasCkSrc = true; dst->ckSrc = src->ckSrc; }
    dst->cpuDirty = true;
    return D3D_OK;
}
STDMETHODIMP Surface::Load(IDirect3DTexture* t) { ApiLock apiLock_; return LoadFrom(this, From(t)); }
STDMETHODIMP Surface::Load(IDirect3DTexture2* t) { ApiLock apiLock_; return LoadFrom(this, From(t)); }
STDMETHODIMP Surface::Unload() { ApiLock apiLock_; return D3D_OK; }

// ====================================================================== Palette
Palette::Palette() { RegPtr(static_cast<IDirectDrawPalette*>(this), this, OT_PALETTE); }
Palette::~Palette() { UnregObj(this); }
STDMETHODIMP Palette::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirectDrawPalette) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Palette::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Palette::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Palette::GetCaps(LPDWORD c) { ApiLock apiLock_; if (c) *c = flags; return DD_OK; }
STDMETHODIMP Palette::GetEntries(DWORD, DWORD base, DWORD n, LPPALETTEENTRY e) { ApiLock apiLock_;
    if (!e || base + n > 256) return DDERR_INVALIDPARAMS;
    memcpy(e, &entries[base], n * sizeof(PALETTEENTRY)); return DD_OK;
}
STDMETHODIMP Palette::Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Palette::SetEntries(DWORD, DWORD start, DWORD n, LPPALETTEENTRY e) { ApiLock apiLock_;
    if (!e || start + n > 256) return DDERR_INVALIDPARAMS;
    memcpy(&entries[start], e, n * sizeof(PALETTEENTRY));
    if (g_ddraw && g_ddraw->primary && g_ddraw->primary->pal == this) { g_ddraw->primary->cpuDirty = true; g_ddraw->primary->Presented(); }
    return DD_OK;
}

// ====================================================================== Clipper
Clipper::Clipper() { RegPtr(static_cast<IDirectDrawClipper*>(this), this, OT_CLIPPER); }
Clipper::~Clipper() { UnregObj(this); }
STDMETHODIMP Clipper::QueryInterface(REFIID riid, void** ppv) { ApiLock apiLock_;
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDirectDrawClipper) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) Clipper::AddRef() { ApiLock apiLock_; return InterlockedIncrement(&ref); }
STDMETHODIMP_(ULONG) Clipper::Release() { ApiLock apiLock_; LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
STDMETHODIMP Clipper::GetClipList(LPRECT, LPRGNDATA, LPDWORD sz) { ApiLock apiLock_; if (sz) *sz = 0; return DDERR_NOCLIPLIST; }
STDMETHODIMP Clipper::GetHWnd(HWND* h) { ApiLock apiLock_; if (h) *h = hwnd; return DD_OK; }
STDMETHODIMP Clipper::Initialize(LPDIRECTDRAW, DWORD) { ApiLock apiLock_; return DDERR_ALREADYINITIALIZED; }
STDMETHODIMP Clipper::IsClipListChanged(WINBOOL* b) { ApiLock apiLock_; if (b) *b = FALSE; return DD_OK; }
STDMETHODIMP Clipper::SetClipList(LPRGNDATA, DWORD) { ApiLock apiLock_; return DD_OK; }
STDMETHODIMP Clipper::SetHWnd(DWORD, HWND h) { ApiLock apiLock_; hwnd = h; return DD_OK; }

// ====================================================================== entry points
// The game imports these two from DDRAW.dll; Sherman binds them directly.
static HRESULT WINAPI Sherman_DirectDrawCreate(GUID* guid, LPDIRECTDRAW* out, IUnknown*) {
    ApiLock apiLock_;
    Log("DirectDrawCreate(guid=%p)", guid);
    if (!out) return DDERR_INVALIDPARAMS;
    if (g_ddraw) { g_ddraw->AddRef(); *out = g_ddraw->AsDD1(); return DD_OK; }
    g_ddraw = new DDraw();
    *out = g_ddraw->AsDD1();
    return DD_OK;
}

static HRESULT WINAPI Sherman_DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx) {
    if (!cb) return DDERR_INVALIDPARAMS;
    cb(nullptr, (LPSTR)"Primary Display Driver", (LPSTR)"display", ctx);
    return DD_OK;
}

void AddOverride(const char* dll, const char* func, void* fn);
void RegisterDDrawOverrides() {
    AddOverride("DDRAW.dll", "DirectDrawCreate", (void*)Sherman_DirectDrawCreate);
    AddOverride("DDRAW.dll", "DirectDrawEnumerateA", (void*)Sherman_DirectDrawEnumerateA);
}
