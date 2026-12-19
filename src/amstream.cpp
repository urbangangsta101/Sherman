// Sherman - Eagle Watch's films (DirectShow multimedia streaming, played by Sherman, without
// DirectShow: the interfaces are Sherman's own declarations, amstream_types.h).
//
// Eagle Watch plays its films (data\video\splash.avi, MPIntro.avi, MPEndSplash.avi: Indeo 3 and
// Cinepak) through Windows' multimedia streaming objects: an AMMultiMediaStream with a
// DirectDraw video stream whose samples are DirectDraw surfaces, and the default sound renderer.
// Those objects need a real DirectDraw, and Sherman's is its own, so Sherman answers them itself:
// the film is decoded by FFmpeg (video.cpp), each picture is written into the sample's surface
// when it is due (Update), and the game copies that surface to the screen as it always did.
// What the game uses (RainbowSixMP.exe 0x4247b0 open, 0x4248e0 set-up, 0x424990 play, 0x4249e0
// next picture): Initialize, AddMediaStream (video with its DirectDraw, sound with the default
// renderer), OpenFile, GetMediaStream, QueryInterface(IDirectDrawMediaStream), GetFormat,
// CreateSample(no surface), SetState, Seek(0), Update, GetSurface.
#include "common.h"
#include "amstream_types.h"
#include "platform.h"
#include <atomic>
#include <string>
#include <vector>

void AddOverride(const char* dll, const char* func, void* fn);
void* FilmOpen(const std::string& path, int& w, int& h);
bool FilmNext(void* p, const std::vector<uint32_t>*& px);
void FilmSetBuffer(void* p, uint8_t* mem);
void FilmClose(void* p);
std::string OverlayRead(const std::string& path);

static const GUID kCLSID_AMMultiMediaStream = { 0x49c47ce5, 0x9ba4, 0x11d0, { 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45 } };
static const GUID kIID_IAMMultiMediaStream = { 0xbebe595c, 0x9a6f, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kIID_IMultiMediaStream = { 0xb502d1bc, 0x9a57, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kIID_IMediaStream = { 0xb502d1bd, 0x9a57, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kIID_IStreamSample = { 0xb502d1be, 0x9a57, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kIID_IDirectDrawMediaStream = { 0xf4104fce, 0x9a70, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kIID_IDirectDrawStreamSample = { 0xf4104fcf, 0x9a70, 0x11d0, { 0x8f, 0xde, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kMSPID_PrimaryVideo = { 0xa35ff56a, 0x9fda, 0x11d0, { 0x8f, 0xdf, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };
static const GUID kMSPID_PrimaryAudio = { 0xa35ff56b, 0x9fda, 0x11d0, { 0x8f, 0xdf, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d } };

using namespace ams;
class MMStream;
class DDVideoStream;

// ------------------------------------------------------------------ the sample: a surface the picture goes into
class DDSample : public IDirectDrawStreamSample {
    std::atomic<LONG> ref{ 1 };
public:
    DDVideoStream* stream;
    IDirectDrawSurface* surf;
    RECT rect;
    DDSample(DDVideoStream* s, IDirectDrawSurface* sf, const RECT& r);
    ~DDSample() { if (surf) surf->Release(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_IStreamSample || riid == kIID_IDirectDrawStreamSample) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref; }
    STDMETHODIMP_(ULONG) Release() override { LONG r = --ref; if (!r) delete this; return r; }
    STDMETHODIMP GetMediaStream(IMediaStream** pp) override;
    STDMETHODIMP GetSampleTimes(STREAM_TIME* a, STREAM_TIME* b, STREAM_TIME* c) override { if (a) *a = 0; if (b) *b = 0; if (c) *c = 0; return S_OK; }
    STDMETHODIMP SetSampleTimes(const STREAM_TIME*, const STREAM_TIME*) override { return E_NOTIMPL; }
    STDMETHODIMP Update(DWORD flags, HANDLE ev, APCFUNC apc, DWORD_PTR ctx) override;
    STDMETHODIMP CompletionStatus(DWORD, DWORD) override { return S_OK; }
    STDMETHODIMP GetSurface(IDirectDrawSurface** pp, RECT* r) override {
        if (pp) { *pp = surf; if (surf) surf->AddRef(); }
        if (r) *r = rect;
        return S_OK;
    }
    STDMETHODIMP SetRect(const RECT* r) override { if (r) rect = *r; return S_OK; }
};

// ------------------------------------------------------------------ the video stream
class DDVideoStream : public IDirectDrawMediaStream {
    std::atomic<LONG> ref{ 1 };
public:
    MMStream* owner;
    IDirectDraw* dd = nullptr;
    DDVideoStream(MMStream* o, IDirectDraw* d) : owner(o), dd(d) { if (dd) dd->AddRef(); }
    ~DDVideoStream() { if (dd) dd->Release(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_IMediaStream || riid == kIID_IDirectDrawMediaStream) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref; }
    STDMETHODIMP_(ULONG) Release() override { LONG r = --ref; if (!r) delete this; return r; }
    STDMETHODIMP GetMultiMediaStream(IMultiMediaStream** pp) override;
    STDMETHODIMP GetInformation(MSPID* id, STREAM_TYPE* t) override { if (id) *id = kMSPID_PrimaryVideo; if (t) *t = STREAMTYPE_READ; return S_OK; }
    STDMETHODIMP SetSameFormat(IMediaStream*, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP AllocateSample(DWORD, IStreamSample**) override { return E_NOTIMPL; }
    STDMETHODIMP CreateSharedSample(IStreamSample*, DWORD, IStreamSample**) override { return E_NOTIMPL; }
    STDMETHODIMP SendEndOfStream(DWORD) override { return S_OK; }
    STDMETHODIMP GetFormat(DDSURFACEDESC* cur, IDirectDrawPalette** pal, DDSURFACEDESC* desired, DWORD* flags) override;
    STDMETHODIMP SetFormat(const DDSURFACEDESC*, IDirectDrawPalette*) override { return S_OK; }
    STDMETHODIMP GetDirectDraw(IDirectDraw** pp) override { if (pp) { *pp = dd; if (dd) dd->AddRef(); } return S_OK; }
    STDMETHODIMP SetDirectDraw(IDirectDraw* d) override { if (d) d->AddRef(); if (dd) dd->Release(); dd = d; return S_OK; }
    STDMETHODIMP CreateSample(IDirectDrawSurface* s, const RECT* r, DWORD flags, IDirectDrawStreamSample** pp) override;
    STDMETHODIMP GetTimePerFrame(STREAM_TIME* t) override { if (t) *t = 666666; return S_OK; }
};

// ------------------------------------------------------------------ the multimedia stream
class MMStream : public IAMMultiMediaStream {
    std::atomic<LONG> ref{ 1 };
public:
    DDVideoStream* video = nullptr;
    bool wantSound = false;
    void* film = nullptr;
    int w = 0, h = 0;
    STREAM_STATE state = STREAMSTATE_STOP;
    std::string name;
    ~MMStream() { if (film) FilmClose(film); if (video) video->Release(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_IMultiMediaStream || riid == kIID_IAMMultiMediaStream) { *ppv = this; AddRef(); return S_OK; }
        Log("video: multimedia stream asked for {%08lx-%04x-%04x}", riid.Data1, riid.Data2, riid.Data3);
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref; }
    STDMETHODIMP_(ULONG) Release() override { LONG r = --ref; if (!r) delete this; return r; }
    STDMETHODIMP GetInformation(DWORD* caps, STREAM_TYPE* t) override { if (caps) *caps = MMSSF_HASCLOCK | MMSSF_SUPPORTSEEK; if (t) *t = STREAMTYPE_READ; return S_OK; }
    STDMETHODIMP GetMediaStream(const MSPID& id, IMediaStream** pp) override {
        if (!pp) return E_POINTER;
        if (id == kMSPID_PrimaryVideo && video) { *pp = video; video->AddRef(); return S_OK; }
        *pp = nullptr; return MS_E_NOSTREAM;
    }
    STDMETHODIMP EnumMediaStreams(LONG, IMediaStream**) override { return S_FALSE; }
    STDMETHODIMP GetState(STREAM_STATE* s) override { if (s) *s = state; return S_OK; }
    STDMETHODIMP SetState(STREAM_STATE s) override { state = s; return S_OK; }
    STDMETHODIMP GetTime(STREAM_TIME* t) override { if (t) *t = 0; return S_OK; }
    STDMETHODIMP GetDuration(STREAM_TIME* t) override { if (t) *t = 0; return S_OK; }
    STDMETHODIMP Seek(STREAM_TIME t) override { return S_OK; }      // (the game seeks to the start before playing)
    STDMETHODIMP GetEndOfStreamEventHandle(HANDLE* h) override { if (h) *h = nullptr; return E_NOTIMPL; }
    STDMETHODIMP Initialize(STREAM_TYPE t, DWORD f, IUnknown* g) override { if (g_cfg.logLevel >= 2) Log("video: amstream Initialize(%d, %lu, %p)", (int)t, f, (void*)g); return S_OK; }
    STDMETHODIMP GetFilterGraph(IUnknown** pp) override { if (pp) *pp = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetFilter(IUnknown** pp) override { if (pp) *pp = nullptr; return E_NOTIMPL; }
    STDMETHODIMP AddMediaStream(IUnknown* obj, const MSPID* id, DWORD flags, IMediaStream** pp) override {
        if (pp) *pp = nullptr;
        if (!id) return E_POINTER;
        if (g_cfg.logLevel >= 2) Log("video: amstream AddMediaStream(%p, {%08lx}, %lu)", (void*)obj, id->Data1, flags);
        if (*id == kMSPID_PrimaryVideo) {
            IDirectDraw* dd = nullptr;
            if (obj) obj->QueryInterface(IID_IDirectDraw, (void**)&dd);
            if (video) video->Release();
            video = new DDVideoStream(this, dd);
            if (dd) dd->Release();
            if (pp) { *pp = video; video->AddRef(); }
            return S_OK;
        }
        if (*id == kMSPID_PrimaryAudio) { wantSound = true; return S_OK; }   // (played with the picture)
        return MS_E_PURPOSEID;
    }
    STDMETHODIMP OpenFile(const WCHAR* file, DWORD) override {
        if (!file) return E_POINTER;
        char b[MAX_PATH * 2]; plat::WideToText(file, b, sizeof b);
        std::string ReadPath(const std::string& path);
        name = ReadPath(b);
        std::string base = name.substr(name.find_last_of("\\/") + 1);
        for (auto& c : base) c = (char)tolower((unsigned char)c);
        if (g_cfg.movieMode == 3 && (base == "splash.avi" || base == "mpintro.avi")) {
            Log("video: %s skipped (MOVIES: SKIP)", base.c_str());
            return (HRESULT)0x80040216;
        }
        film = FilmOpen(name, w, h);
        if (!film) { Log("video: %s could not be played", name.c_str()); return (HRESULT)0x80040216; }
        return S_OK;
    }
    STDMETHODIMP OpenMoniker(IUnknown*, IUnknown*, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Render(DWORD) override { return S_OK; }
};

DDSample::DDSample(DDVideoStream* s, IDirectDrawSurface* sf, const RECT& r) : stream(s), surf(sf), rect(r) { stream->AddRef(); }
STDMETHODIMP DDSample::GetMediaStream(IMediaStream** pp) { if (pp) { *pp = stream; stream->AddRef(); } return S_OK; }
STDMETHODIMP DDVideoStream::GetMultiMediaStream(IMultiMediaStream** pp) { if (pp) { *pp = owner; owner->AddRef(); } return S_OK; }

// the game's screen format (16-bit), at the film's size
static void FilmFormat(IDirectDraw* dd, int w, int h, DDSURFACEDESC& d) {
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = w; d.dwHeight = h;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    DDSURFACEDESC mode = {}; mode.dwSize = sizeof mode;
    if (dd && SUCCEEDED(dd->GetDisplayMode(&mode)) && mode.ddpfPixelFormat.dwRGBBitCount == 16) d.ddpfPixelFormat = mode.ddpfPixelFormat;
    else {
        d.ddpfPixelFormat.dwSize = sizeof d.ddpfPixelFormat; d.ddpfPixelFormat.dwFlags = DDPF_RGB; d.ddpfPixelFormat.dwRGBBitCount = 16;
        d.ddpfPixelFormat.dwRBitMask = 0xF800; d.ddpfPixelFormat.dwGBitMask = 0x07E0; d.ddpfPixelFormat.dwBBitMask = 0x001F;
    }
}

STDMETHODIMP DDVideoStream::GetFormat(DDSURFACEDESC* cur, IDirectDrawPalette** pal, DDSURFACEDESC* desired, DWORD* flags) {
    if (pal) *pal = nullptr;
    if (flags) *flags = 0;
    DDSURFACEDESC d; FilmFormat(dd, owner->w, owner->h, d);
    if (cur) { DWORD sz = cur->dwSize ? cur->dwSize : sizeof d; memcpy(cur, &d, sz < sizeof d ? sz : sizeof d); cur->dwSize = sz; }
    if (desired) { DWORD sz = desired->dwSize ? desired->dwSize : sizeof d; memcpy(desired, &d, sz < sizeof d ? sz : sizeof d); desired->dwSize = sz; }
    return owner->film ? S_OK : MS_E_NOSTREAM;
}

STDMETHODIMP DDVideoStream::CreateSample(IDirectDrawSurface* s, const RECT* r, DWORD, IDirectDrawStreamSample** pp) {
    if (!pp) return E_POINTER;
    *pp = nullptr;
    if (!owner->film) return MS_E_NOSTREAM;
    RECT rc = { 0, 0, owner->w, owner->h };
    if (r) rc = *r;
    if (s) s->AddRef();
    else {
        if (!dd) return E_FAIL;
        DDSURFACEDESC d; FilmFormat(dd, owner->w, owner->h, d);
        if (FAILED(dd->CreateSurface(&d, &s, nullptr)) || !s) { Log("video: no surface for the film"); return E_FAIL; }
    }
    *pp = new DDSample(this, s, rc);
    return S_OK;
}

// the next picture, written into the surface when it is due; MS_S_ENDOFSTREAM at the end
STDMETHODIMP DDSample::Update(DWORD flags, HANDLE ev, APCFUNC apc, DWORD_PTR ctx) {
    MMStream* m = stream->owner;
    if (!m->film) return MS_S_ENDOFSTREAM;
    const std::vector<uint32_t>* px = nullptr;
    if (!FilmNext(m->film, px) || !px) return MS_S_ENDOFSTREAM;
    DDSURFACEDESC d = {}; d.dwSize = sizeof d;
    if (SUCCEEDED(surf->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr))) {
        bool is555 = d.ddpfPixelFormat.dwGBitMask == 0x03E0;
        int W = std::min<int>(m->w, (int)d.dwWidth), H = std::min<int>(m->h, (int)d.dwHeight);
        for (int y = 0; y < H; y++) {
            uint16_t* o = (uint16_t*)((uint8_t*)d.lpSurface + (size_t)y * d.lPitch);
            const uint32_t* row = px->data() + (size_t)y * m->w;
            for (int x = 0; x < W; x++) {
                uint32_t c = row[x]; int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
                o[x] = is555 ? (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) : (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            }
        }
        FilmSetBuffer(m->film, (uint8_t*)d.lpSurface);
        surf->Unlock(nullptr);
    }
    if (ev) plat::HandleSignal(ev);
    return S_OK;
}

// ------------------------------------------------------------------ CoCreateInstance
static HRESULT WINAPI Api_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID riid, LPVOID* ppv) {
    if (clsid == kCLSID_AMMultiMediaStream) {
        if (!ppv) return E_POINTER;
        MMStream* m = new MMStream();
        HRESULT hr = m->QueryInterface(riid, ppv);
        m->Release();
        LogOnce("amstream", "video: the game's multimedia streams are played by Sherman (FFmpeg)");
        return hr;
    }
    return (HRESULT)plat::ComCreate(&clsid, outer, ctx, &riid, ppv);
}

void RegisterAmStreamOverrides() {
    AddOverride("OLE32.dll", "CoCreateInstance", (void*)Api_CoCreateInstance);
}
