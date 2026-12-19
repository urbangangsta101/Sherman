#pragma once
#include "common.h"
#include "renderer.h"

#define DDMETHOD(name) STDMETHODIMP name

// ====================================================================== DirectDraw
struct DDraw : public IDirectDraw, public IDirectDraw2 {
    LONG ref = 1;
    HWND hwnd = nullptr;
    DWORD coopFlags = 0;
    int modeW = 640, modeH = 480, modeBpp = 16;
    D3D* d3d = nullptr;               // lazily created IDirect3D2 object
    Surface* primary = nullptr;

    DDraw();
    ~DDraw();
    IDirectDraw*  AsDD1() { return static_cast<IDirectDraw*>(this); }
    IDirectDraw2* AsDD2() { return static_cast<IDirectDraw2*>(this); }

    // IUnknown (shared)
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    // IDirectDraw / IDirectDraw2 (shared signatures)
    DDMETHOD(Compact)() override;
    DDMETHOD(CreateClipper)(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override;
    DDMETHOD(CreatePalette)(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*) override;
    DDMETHOD(CreateSurface)(LPDDSURFACEDESC, LPDIRECTDRAWSURFACE*, IUnknown*) override;
    DDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override;
    DDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override;
    DDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override;
    DDMETHOD(FlipToGDISurface)() override;
    DDMETHOD(GetCaps)(LPDDCAPS, LPDDCAPS) override;
    DDMETHOD(GetDisplayMode)(LPDDSURFACEDESC) override;
    DDMETHOD(GetFourCCCodes)(LPDWORD, LPDWORD) override;
    DDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE*) override;
    DDMETHOD(GetMonitorFrequency)(LPDWORD) override;
    DDMETHOD(GetScanLine)(LPDWORD) override;
    DDMETHOD(GetVerticalBlankStatus)(WINBOOL*) override;
    DDMETHOD(Initialize)(GUID*) override;
    DDMETHOD(RestoreDisplayMode)() override;
    DDMETHOD(SetCooperativeLevel)(HWND, DWORD) override;
    DDMETHOD(SetDisplayMode)(DWORD, DWORD, DWORD) override;                       // v1
    DDMETHOD(SetDisplayMode)(DWORD, DWORD, DWORD, DWORD, DWORD) override;         // v2
    DDMETHOD(WaitForVerticalBlank)(DWORD, HANDLE) override;
    DDMETHOD(GetAvailableVidMem)(LPDDSCAPS, LPDWORD, LPDWORD) override;
};

// ====================================================================== Surface
struct Surface : public IDirectDrawSurface, public IDirectDrawSurface2, public IDirectDrawSurface3,
                 public IDirect3DTexture, public IDirect3DTexture2 {
    LONG ref = 1;
    DDSURFACEDESC desc = {};
    PixFmt fmt;
    int w = 0, h = 0, pitch = 0;
    std::vector<uint8_t> mem;
    DWORD caps = 0;
    bool isPrimary = false, isBack = false, isZ = false, isRT = false, isTexture = false;
    Surface* owner = nullptr;              // implicit surfaces (back buffer, mips) belong to their owner
    std::vector<Surface*> attached;        // flip chain / mip chain / attached z-buffer
    bool hasCkSrc = false; DDCOLORKEY ckSrc = {};
    bool hasCkDst = false; DDCOLORKEY ckDst = {};
    Palette* pal = nullptr;
    Clipper* clip = nullptr;
    // GPU mirror
    GpuTex gpu;
    GpuDepth depth;
    bool cpuDirty = true;                  // CPU memory changed since last upload
    bool gpuNewer = false;                 // render target has GPU content newer than CPU memory
    bool bakedKey = false; DWORD bakedKeyValue = 0;
    uint32_t contentHash = 0;              // of the texture's pixels as last uploaded (enhance.cpp)
    GpuTex enh; uint32_t enhHash = 0; int enhKind = 0;   // an enhanced replacement (ENHANCEMENTS)
    bool isWater = false;                  // one of the missions' water textures (WATER: SHADER, enhance.cpp)
    // locks / GDI
    int lockCount = 0; bool lockReadOnly = false;
    HDC dc = nullptr; HBITMAP dib = nullptr; HGDIOBJ oldBmp = nullptr; void* dibBits = nullptr;
    D3DTEXTUREHANDLE handle = 0;
    bool wideThisFrame = false;            // a widescreen 3D frame was started in this buffer
    bool hasHole = false;                  // the 3D view area is transparent (shows the widescreen view)
    bool holeFilled = false;               // ...until a colour fill (a clear) covered it in this frame
    GpuTex* sceneSrc = nullptr;            // which wide 3D image shows through (null = the live one)
    GpuTex frozenScene;                    // this surface's own copy, when it holds a paused snapshot
    bool dimmed = false;                   // the game laid its "dim screen" pattern over this frame
    int dimTiles = 0;                      // dim-pattern tiles seen in this frame
    int hudTop = 0, hudBottom = 0;                       // 2D drawn across the top edge of the HUD (the chat box) starts here; 0 = none
    bool ptrOn = false; RECT ptrAt = {}; POINT ptrGame = {};   // the game's mouse pointer, drawn by Sherman over the widescreen picture: where (game pixels), and where the game drew it
    uint8_t bgId = 0;                      // 0 = not checked, 1 = ordinary picture, 2 = the Options background
    // Off-screen copies of a widescreen buffer remember which pixels were see-through, so
    // putting them back (the mouse pointer's saved background) restores the 3D view, not black
    std::vector<uint8_t> cov; bool hasCov = false;
    // snapshot taken when a render target is read back, so CPU edits can be told apart
    std::vector<uint8_t> rbMem; std::vector<uint32_t> rbPixels;

    Surface();
    ~Surface();
    bool Create(const DDSURFACEDESC& d, Surface* ownerSurf);
    IDirectDrawSurface*  As1() { return static_cast<IDirectDrawSurface*>(this); }
    IDirectDrawSurface2* As2() { return static_cast<IDirectDrawSurface2*>(this); }
    IDirectDrawSurface3* As3() { return static_cast<IDirectDrawSurface3*>(this); }
    IDirect3DTexture*    AsT1() { return static_cast<IDirect3DTexture*>(this); }
    IDirect3DTexture2*   AsT2() { return static_cast<IDirect3DTexture2*>(this); }
    static Surface* From(const void* iface) { return (Surface*)LookupPtr(iface, OT_SURFACE); }

    // helpers
    void FillDesc(DDSURFACEDESC* out);
    void SyncToCPU();                      // pull GPU content of a render target into memory
    void SyncRectToCPU(const RECT& r);     // same, for one rectangle only (keeps the rest stale)
    void SyncToGPU();                      // push dirty CPU memory to the GPU
    GpuTex* GetTexture(bool needKey, DWORD keyValue);   // texture for sampling/blitting
    Surface* GetBackBuffer();
    Surface* GetZBuffer();
    uint32_t ToRGBA(const uint8_t* p, bool* keyed, bool applyKey, DWORD key) const;
    void FromRGBA(uint32_t rgba, uint8_t* p) const;
    DWORD ColorFromRGB(uint32_t argb) const;
    uint32_t RGBFromColor(DWORD c) const;
    HRESULT DoBlt(LPRECT dst, Surface* src, LPRECT srcr, DWORD flags, LPDDBLTFX fx);
    HRESULT DoBltFast(DWORD x, DWORD y, Surface* src, LPRECT srcr, DWORD trans);
    HRESULT DoFlip();
    HRESULT DoGetAttached(LPDDSCAPS caps, Surface** out);
    HRESULT DoAddAttached(Surface* s);
    HRESULT DoDeleteAttached(Surface* s);
    void Presented();                      // primary changed directly
    void TakeSceneFrom(Surface* src);      // copying a widescreen buffer: keep its 3D image with it

    // IUnknown
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    // methods with per-version surface pointer types
    DDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE) override;
    DDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE2) override;
    DDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE3) override;
    DDMETHOD(Blt)(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDBLTFX) override;
    DDMETHOD(Blt)(LPRECT, LPDIRECTDRAWSURFACE2, LPRECT, DWORD, LPDDBLTFX) override;
    DDMETHOD(Blt)(LPRECT, LPDIRECTDRAWSURFACE3, LPRECT, DWORD, LPDDBLTFX) override;
    DDMETHOD(BltFast)(DWORD, DWORD, LPDIRECTDRAWSURFACE, LPRECT, DWORD) override;
    DDMETHOD(BltFast)(DWORD, DWORD, LPDIRECTDRAWSURFACE2, LPRECT, DWORD) override;
    DDMETHOD(BltFast)(DWORD, DWORD, LPDIRECTDRAWSURFACE3, LPRECT, DWORD) override;
    DDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE) override;
    DDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE2) override;
    DDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE3) override;
    DDMETHOD(Flip)(LPDIRECTDRAWSURFACE, DWORD) override;
    DDMETHOD(Flip)(LPDIRECTDRAWSURFACE2, DWORD) override;
    DDMETHOD(Flip)(LPDIRECTDRAWSURFACE3, DWORD) override;
    DDMETHOD(GetAttachedSurface)(LPDDSCAPS, LPDIRECTDRAWSURFACE*) override;
    DDMETHOD(GetAttachedSurface)(LPDDSCAPS, LPDIRECTDRAWSURFACE2*) override;
    DDMETHOD(GetAttachedSurface)(LPDDSCAPS, LPDIRECTDRAWSURFACE3*) override;
    DDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) override;
    DDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE2, LPRECT, DWORD, LPDDOVERLAYFX) override;
    DDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE3, LPRECT, DWORD, LPDDOVERLAYFX) override;
    DDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE) override;
    DDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE2) override;
    DDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE3) override;
    // shared signatures
    DDMETHOD(AddOverlayDirtyRect)(LPRECT) override;
    DDMETHOD(BltBatch)(LPDDBLTBATCH, DWORD, DWORD) override;
    DDMETHOD(EnumAttachedSurfaces)(LPVOID, LPDDENUMSURFACESCALLBACK) override;
    DDMETHOD(EnumOverlayZOrders)(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) override;
    DDMETHOD(GetBltStatus)(DWORD) override;
    DDMETHOD(GetCaps)(LPDDSCAPS) override;
    DDMETHOD(GetClipper)(LPDIRECTDRAWCLIPPER*) override;
    DDMETHOD(GetColorKey)(DWORD, LPDDCOLORKEY) override;
    DDMETHOD(GetDC)(HDC*) override;
    DDMETHOD(GetFlipStatus)(DWORD) override;
    DDMETHOD(GetOverlayPosition)(LPLONG, LPLONG) override;
    DDMETHOD(GetPalette)(LPDIRECTDRAWPALETTE*) override;
    DDMETHOD(GetPixelFormat)(LPDDPIXELFORMAT) override;
    DDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC) override;
    DDMETHOD(Initialize)(LPDIRECTDRAW, LPDDSURFACEDESC) override;
    DDMETHOD(IsLost)() override;
    DDMETHOD(Lock)(LPRECT, LPDDSURFACEDESC, DWORD, HANDLE) override;
    DDMETHOD(ReleaseDC)(HDC) override;
    DDMETHOD(Restore)() override;
    DDMETHOD(SetClipper)(LPDIRECTDRAWCLIPPER) override;
    DDMETHOD(SetColorKey)(DWORD, LPDDCOLORKEY) override;
    DDMETHOD(SetOverlayPosition)(LONG, LONG) override;
    DDMETHOD(SetPalette)(LPDIRECTDRAWPALETTE) override;
    DDMETHOD(Unlock)(LPVOID) override;
    DDMETHOD(UpdateOverlayDisplay)(DWORD) override;
    DDMETHOD(GetDDInterface)(LPVOID*) override;
    DDMETHOD(PageLock)(DWORD) override;
    DDMETHOD(PageUnlock)(DWORD) override;
    DDMETHOD(SetSurfaceDesc)(LPDDSURFACEDESC, DWORD) override;
    // IDirect3DTexture / IDirect3DTexture2
    DDMETHOD(Initialize)(IDirect3DDevice*, IDirectDrawSurface*) override;
    DDMETHOD(GetHandle)(IDirect3DDevice*, D3DTEXTUREHANDLE*) override;
    DDMETHOD(GetHandle)(IDirect3DDevice2*, D3DTEXTUREHANDLE*) override;
    DDMETHOD(PaletteChanged)(DWORD, DWORD) override;
    DDMETHOD(Load)(IDirect3DTexture*) override;
    DDMETHOD(Load)(IDirect3DTexture2*) override;
    DDMETHOD(Unload)() override;
};

// ====================================================================== Palette / Clipper
struct Palette : public IDirectDrawPalette {
    LONG ref = 1;
    DWORD flags = 0;
    PALETTEENTRY entries[256] = {};
    std::vector<Surface*> users;
    Palette();
    ~Palette();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(GetCaps)(LPDWORD) override;
    DDMETHOD(GetEntries)(DWORD, DWORD, DWORD, LPPALETTEENTRY) override;
    DDMETHOD(Initialize)(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) override;
    DDMETHOD(SetEntries)(DWORD, DWORD, DWORD, LPPALETTEENTRY) override;
};

struct Clipper : public IDirectDrawClipper {
    LONG ref = 1;
    HWND hwnd = nullptr;
    Clipper();
    ~Clipper();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(GetClipList)(LPRECT, LPRGNDATA, LPDWORD) override;
    DDMETHOD(GetHWnd)(HWND*) override;
    DDMETHOD(Initialize)(LPDIRECTDRAW, DWORD) override;
    DDMETHOD(IsClipListChanged)(WINBOOL*) override;
    DDMETHOD(SetClipList)(LPRGNDATA, DWORD) override;
    DDMETHOD(SetHWnd)(DWORD, HWND) override;
};

// ====================================================================== Direct3D
struct D3D : public IDirect3D, public IDirect3D2 {
    LONG ref = 1;
    DDraw* dd;
    D3D(DDraw* owner);
    ~D3D();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(Initialize)(REFIID) override;
    DDMETHOD(EnumDevices)(LPD3DENUMDEVICESCALLBACK, void*) override;
    DDMETHOD(CreateLight)(IDirect3DLight**, IUnknown*) override;
    DDMETHOD(CreateMaterial)(IDirect3DMaterial**, IUnknown*) override;
    DDMETHOD(CreateMaterial)(IDirect3DMaterial2**, IUnknown*) override;
    DDMETHOD(CreateViewport)(IDirect3DViewport**, IUnknown*) override;
    DDMETHOD(CreateViewport)(IDirect3DViewport2**, IUnknown*) override;
    DDMETHOD(FindDevice)(D3DFINDDEVICESEARCH*, D3DFINDDEVICERESULT*) override;
    DDMETHOD(CreateDevice)(REFCLSID, IDirectDrawSurface*, IDirect3DDevice2**) override;
};

struct Light : public IDirect3DLight {
    LONG ref = 1;
    D3DLIGHT2 data = {};
    Viewport* vp = nullptr;
    Light(); ~Light();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(Initialize)(IDirect3D*) override;
    DDMETHOD(SetLight)(D3DLIGHT*) override;
    DDMETHOD(GetLight)(D3DLIGHT*) override;
};

struct Material : public IDirect3DMaterial, public IDirect3DMaterial2 {
    LONG ref = 1;
    D3DMATERIAL data = {};
    D3DMATERIALHANDLE handle = 0;
    Material(); ~Material();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(Initialize)(IDirect3D*) override;
    DDMETHOD(SetMaterial)(D3DMATERIAL*) override;
    DDMETHOD(GetMaterial)(D3DMATERIAL*) override;
    DDMETHOD(GetHandle)(IDirect3DDevice*, D3DMATERIALHANDLE*) override;
    DDMETHOD(GetHandle)(IDirect3DDevice2*, D3DMATERIALHANDLE*) override;
    DDMETHOD(Reserve)() override;
    DDMETHOD(Unreserve)() override;
};

struct Viewport : public IDirect3DViewport2 {
    LONG ref = 1;
    Device* dev = nullptr;
    D3DVIEWPORT2 vp2 = {};
    bool haveVP = false;
    D3DMATERIALHANDLE background = 0;
    std::vector<Light*> lights;
    Viewport(); ~Viewport();
    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(Initialize)(IDirect3D*) override;
    DDMETHOD(GetViewport)(D3DVIEWPORT*) override;
    DDMETHOD(SetViewport)(D3DVIEWPORT*) override;
    DDMETHOD(TransformVertices)(DWORD, D3DTRANSFORMDATA*, DWORD, DWORD*) override;
    DDMETHOD(LightElements)(DWORD, D3DLIGHTDATA*) override;
    DDMETHOD(SetBackground)(D3DMATERIALHANDLE) override;
    DDMETHOD(GetBackground)(D3DMATERIALHANDLE*, WINBOOL*) override;
    DDMETHOD(SetBackgroundDepth)(IDirectDrawSurface*) override;
    DDMETHOD(GetBackgroundDepth)(IDirectDrawSurface**, WINBOOL*) override;
    DDMETHOD(Clear)(DWORD, D3DRECT*, DWORD) override;
    DDMETHOD(AddLight)(IDirect3DLight*) override;
    DDMETHOD(DeleteLight)(IDirect3DLight*) override;
    DDMETHOD(NextLight)(IDirect3DLight*, IDirect3DLight**, DWORD) override;
    DDMETHOD(GetViewport2)(D3DVIEWPORT2*) override;
    DDMETHOD(SetViewport2)(D3DVIEWPORT2*) override;
};

struct Device : public IDirect3DDevice2 {
    LONG ref = 1;
    D3D* d3d;
    Surface* target = nullptr;
    std::vector<Viewport*> viewports;
    Viewport* curVP = nullptr;
    DWORD rs[256] = {};             // render states
    DWORD ls[16] = {};              // light states
    D3DMATRIX world, view, proj;
    bool inScene = false;
    // Begin/Vertex/End immediate API
    bool immActive = false; D3DPRIMITIVETYPE immPrim = D3DPT_TRIANGLELIST; D3DVERTEXTYPE immVT = D3DVT_TLVERTEX;
    std::vector<uint8_t> immVerts; std::vector<WORD> immIdx; bool immIndexed = false; void* immVBase = nullptr; DWORD immVCount = 0;
    std::vector<UVert> scratch; std::vector<uint16_t> scratchIdx;

    Device(D3D* owner, Surface* rt);
    ~Device();
    void Draw(D3DPRIMITIVETYPE pt, D3DVERTEXTYPE vt, const void* verts, DWORD nv, const WORD* idx, DWORD ni);
    void BuildState(RState& st, int vtype);
    bool IsMainView(const D3DVIEWPORT2& v) const;   // the mission's 3D view (widescreen candidate)
    bool InSubView(const D3DVIEWPORT2& v) const;
    void BeginWideFrame();

    DDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    DDMETHOD(GetCaps)(D3DDEVICEDESC*, D3DDEVICEDESC*) override;
    DDMETHOD(SwapTextureHandles)(IDirect3DTexture2*, IDirect3DTexture2*) override;
    DDMETHOD(GetStats)(D3DSTATS*) override;
    DDMETHOD(AddViewport)(IDirect3DViewport2*) override;
    DDMETHOD(DeleteViewport)(IDirect3DViewport2*) override;
    DDMETHOD(NextViewport)(IDirect3DViewport2*, IDirect3DViewport2**, DWORD) override;
    DDMETHOD(EnumTextureFormats)(LPD3DENUMTEXTUREFORMATSCALLBACK, void*) override;
    DDMETHOD(BeginScene)() override;
    DDMETHOD(EndScene)() override;
    DDMETHOD(GetDirect3D)(IDirect3D2**) override;
    DDMETHOD(SetCurrentViewport)(IDirect3DViewport2*) override;
    DDMETHOD(GetCurrentViewport)(IDirect3DViewport2**) override;
    DDMETHOD(SetRenderTarget)(IDirectDrawSurface*, DWORD) override;
    DDMETHOD(GetRenderTarget)(IDirectDrawSurface**) override;
    DDMETHOD(Begin)(D3DPRIMITIVETYPE, D3DVERTEXTYPE, DWORD) override;
    DDMETHOD(BeginIndexed)(D3DPRIMITIVETYPE, D3DVERTEXTYPE, void*, DWORD, DWORD) override;
    DDMETHOD(Vertex)(void*) override;
    DDMETHOD(Index)(WORD) override;
    DDMETHOD(End)(DWORD) override;
    DDMETHOD(GetRenderState)(D3DRENDERSTATETYPE, LPDWORD) override;
    DDMETHOD(SetRenderState)(D3DRENDERSTATETYPE, DWORD) override;
    DDMETHOD(GetLightState)(D3DLIGHTSTATETYPE, LPDWORD) override;
    DDMETHOD(SetLightState)(D3DLIGHTSTATETYPE, DWORD) override;
    DDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE, D3DMATRIX*) override;
    DDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE, D3DMATRIX*) override;
    DDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE, D3DMATRIX*) override;
    DDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE, D3DVERTEXTYPE, void*, DWORD, DWORD) override;
    DDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE, D3DVERTEXTYPE, void*, DWORD, WORD*, DWORD, DWORD) override;
    DDMETHOD(SetClipStatus)(D3DCLIPSTATUS*) override;
    DDMETHOD(GetClipStatus)(D3DCLIPSTATUS*) override;
};

// texture / material handle tables
Surface*  TextureFromHandle(D3DTEXTUREHANDLE h);
Material* MaterialFromHandle(D3DMATERIALHANDLE h);
D3D* GetOrCreateD3D(DDraw* dd);
void InstallInputHooks(HWND hwnd);
void SetupGameWindow(HWND hwnd, int gameW, int gameH);
