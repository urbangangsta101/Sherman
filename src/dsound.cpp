// Sherman - sound: the game's DirectSound, answered by Sherman's own mixer.
//
// The game creates one DirectSound object, a primary buffer with a 3D listener, and secondary
// buffers: static sounds, positioned (3D) sounds, and streams that it refills from its sound
// thread when position notifications fire. Sherman implements those interfaces itself
// (IDirectSound, IDirectSoundBuffer, IDirectSound3DBuffer, IDirectSound3DListener,
// IDirectSoundNotify), mixes every playing buffer in software (resampling, volume, pan and
// 3D distance and direction), and plays the result through the system's shared audio output
// (WASAPI), or the older wave output if that is not available, or a silent clock if there is
// no sound device at all (the game still runs, and its streams still advance).
// Sound capture (voice chat in multiplayer) is not offered.
#include "common.h"
#include "platform.h"
#include <mutex>
#include <map>
#include "winabi_mm.h"
#include "winabi_dsound.h"
#include <atomic>
#include <memory>
#include <vector>
#include <cmath>
#include <cstdarg>

void AddOverride(const char* dll, const char* func, void* fn);

// GUIDs (defined here so no extra libraries are needed)
static const GUID kIID_IUnknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID kIID_DS = { 0x279AFA83, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
static const GUID kIID_DSBuffer = { 0x279AFA85, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
static const GUID kIID_DS3DListener = { 0x279AFA84, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
static const GUID kIID_DS3DBuffer = { 0x279AFA86, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
static const GUID kIID_DSNotify = { 0xB0210783, 0x89CD, 0x11D0, { 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16 } };
static const GUID kGUID_ShermanSound = { 0x5348524D, 0x414E, 0x4453, { 0x6F, 0x75, 0x6E, 0x64, 0x00, 0x00, 0x00, 0x01 } };

// first use of each method, for the log (shows what the game really uses)
#define DS_TRACE(name) LogOnce("ds-" name, "sound: game uses " name)

// ------------------------------------------------------------------ [Debug] SoundLog=1
// Everything the game does with its sound buffers, in ShermanSound.log (the same clock as
// ShermanCore.log): each buffer by number, the sound file its samples came from, Play (looping
// or not), Stop, a sound coming to its end, positions, notifications, status changes, a buffer
// written while it plays, and every 5 s the buffers still playing (looping ones playing for over
// 15 s marked). F11, or both sticks clicked together on a controller, puts a marker in it: for
// the moment a wrong or stuck sound is heard.
static FILE* s_slog = nullptr;
static std::mutex s_slogMx;
static std::atomic<uint32_t> s_bufIds{ 0 };          // (buffer numbers, in the order made)
static void SL(const char* fmt, ...) {
    if (!s_slog) return;
    std::lock_guard<std::mutex> l(s_slogMx);
    DWORD t = plat::TickCount();
    fprintf(s_slog, "[%7lu.%03lu] t%-6u ", t / 1000 % 10000000, t % 1000, plat::ThreadCurrentId() % 1000000);
    va_list ap; va_start(ap, fmt); vfprintf(s_slog, fmt, ap); va_end(ap);
    fputc('\n', s_slog);
    fflush(s_slog);
}
static void SoundLogStart() {
    static bool done = false;
    if (done) return;
    done = true;
    if (!plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "SoundLog", 0)) return;
    s_slog = plat::StdioOpen(GameDir() + "ShermanSound.log", "w");
    if (!s_slog) return;
    Log("sound: every sound call logged in ShermanSound.log ([Debug] SoundLog=1; F11 or both sticks clicked: a marker)");
    SL("Sherman %s sound log ([Debug] SoundLog=1)", SHERMAN_VERSION);
}
// the sound files the game reads: their first samples, to name the buffers they are put in
static std::mutex s_namesMx;
static std::map<uint64_t, std::string> s_names;
static uint64_t Fnv64(const void* p, long n) {
    const uint8_t* b = (const uint8_t*)p; uint64_t h = 1469598103934665603ull;
    for (long i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
static bool Flat(const uint8_t* b, int n) { for (int i = 1; i < n; i++) if (b[i] != b[0]) return false; return true; }
void SoundNoteName(const void* p, long n, const char* file) {
    if (!s_slog || !file || n < 64 || Flat((const uint8_t*)p, 64)) return;
    std::string f = file;
    size_t sl = f.find_last_of("\\/"); if (sl != std::string::npos) f = f.substr(sl + 1);
    std::lock_guard<std::mutex> l(s_namesMx);
    s_names[Fnv64(p, 64)] = f;
}
static std::string NameOf(const void* p, long n) {
    if (n < 64 || Flat((const uint8_t*)p, 64)) return "";
    std::lock_guard<std::mutex> l(s_namesMx);
    auto it = s_names.find(Fnv64(p, 64));
    return it == s_names.end() ? "" : it->second;
}
bool SoundLogOn() { return s_slog != nullptr; }
void SoundLogF(const char* fmt, ...) {
    if (!s_slog) return;
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    SL("%s", b);
}
void SoundLogMark() {
    static uint32_t n = 0;
    if (!s_slog) return;
    SL("=============== MARKER %u (F11 / both sticks) ===============", ++n);
    Log("sound: marker %u in ShermanSound.log", n);
}

static std::recursive_mutex s_mixLock;
struct MixGuard { MixGuard() { s_mixLock.lock(); } ~MixGuard() { s_mixLock.unlock(); } };

static inline float DbToGain(LONG hundredthsDb) {
    if (hundredthsDb <= DSBVOLUME_MIN) return 0.0f;
    if (hundredthsDb >= 0) return 1.0f;
    return powf(10.0f, hundredthsDb / 2000.0f);
}

// ------------------------------------------------------------------ 3D state
struct Vec { float x = 0, y = 0, z = 0; };
static inline Vec V(float x, float y, float z) { Vec v; v.x = x; v.y = y; v.z = z; return v; }
static inline Vec Sub(Vec a, Vec b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec Cross(Vec a, Vec b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float Len(Vec a) { return sqrtf(Dot(a, a)); }

struct ListenerParams {
    Vec pos, vel, front = V(0, 0, 1), top = V(0, 1, 0);
    float distanceFactor = 1.0f, rolloff = 1.0f, doppler = 1.0f;
};
static ListenerParams s_listener, s_listenerPending;
static bool s_listenerDirty = false;

struct Buffer3DParams {
    Vec pos, vel, coneOrient = V(0, 0, 1);
    DWORD inAngle = 360, outAngle = 360; LONG outVolume = 0;
    float minDist = 1.0f, maxDist = 1e9f;
    DWORD mode = DS3DMODE_NORMAL;
};

// ------------------------------------------------------------------ buffers
struct SoundBuffer;
struct Buffer3D;
struct Notify;
static std::vector<SoundBuffer*> s_buffers;            // every secondary buffer (under s_mixLock)
static float s_masterGain = 1.0f;

struct SoundBuffer : IDirectSoundBuffer {
    std::atomic<LONG> refs{ 1 };
    bool primary = false;
    DWORD flags = 0;
    WAVEFORMATEX fmt = {};
    std::shared_ptr<std::vector<uint8_t>> data;          // shared with duplicates
    DWORD bytes = 0, frames = 0;
    // play state (under s_mixLock)
    bool playing = false, looping = false;
    double pos = 0.0;                                     // in frames
    DWORD freq = 0;                                       // 0: the format's own rate
    LONG volume = 0, pan = 0;
    Buffer3DParams p3d, p3dPending; bool p3dDirty = false;
    std::vector<DSBPOSITIONNOTIFY> notes;
    Buffer3D* if3d = nullptr; Notify* ifNotify = nullptr; IDirectSound3DListener* ifListener = nullptr;
    int rumble = -1;                                      // what the sound is for the controller's rumble (-1: not known yet)
    // for the sound log
    uint32_t id = 0, dupOf = 0;
    std::string name;                                     // the sound file its samples came from ("" not known)
    DWORD lastStatus = 0xFFFFFFFF; LONG lastVol = 1; DWORD lastFreq = 0xFFFFFFFF;
    uint32_t loopSince = 0;                               // (TickCount when it began playing looped)
    const char* Name() const { return name.empty() ? "?" : name.c_str(); }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override;
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override;
    // IDirectSoundBuffer
    STDMETHODIMP GetCaps(LPDSBCAPS c) override {
        DS_TRACE("Buffer::GetCaps");
        if (!c || c->dwSize < sizeof(DSBCAPS)) return DSERR_INVALIDPARAM;
        c->dwFlags = (flags & ~DSBCAPS_LOCHARDWARE) | DSBCAPS_LOCSOFTWARE; c->dwBufferBytes = bytes;
        c->dwUnlockTransferRate = 0; c->dwPlayCpuOverhead = 0;
        return DS_OK;
    }
    STDMETHODIMP GetCurrentPosition(LPDWORD play, LPDWORD write) override {
        DS_TRACE("Buffer::GetCurrentPosition");
        MixGuard g;
        // what the mixer has consumed: everything from here on may be rewritten
        DWORD p = primary ? 0 : ((DWORD)pos % (frames ? frames : 1)) * fmt.nBlockAlign;
        if (play) *play = p;
        if (write) *write = p;
        return DS_OK;
    }
    STDMETHODIMP GetFormat(LPWAVEFORMATEX f, DWORD size, LPDWORD written) override {
        DS_TRACE("Buffer::GetFormat");
        DWORD need = sizeof(WAVEFORMATEX);
        if (written) *written = need;
        if (!f) return written ? DS_OK : DSERR_INVALIDPARAM;
        if (size < sizeof(PCMWAVEFORMAT)) return DSERR_INVALIDPARAM;
        memcpy(f, &fmt, size < need ? size : need);
        return DS_OK;
    }
    STDMETHODIMP GetVolume(LPLONG v) override { DS_TRACE("Buffer::GetVolume"); if (!v) return DSERR_INVALIDPARAM; *v = volume; return DS_OK; }
    STDMETHODIMP GetPan(LPLONG p) override { DS_TRACE("Buffer::GetPan"); if (!p) return DSERR_INVALIDPARAM; *p = pan; return DS_OK; }
    STDMETHODIMP GetFrequency(LPDWORD f) override { DS_TRACE("Buffer::GetFrequency"); if (!f) return DSERR_INVALIDPARAM; *f = freq ? freq : fmt.nSamplesPerSec; return DS_OK; }
    STDMETHODIMP GetStatus(LPDWORD s) override {
        if (!s) return DSERR_INVALIDPARAM;
        MixGuard g;
        *s = playing ? (DSBSTATUS_PLAYING | (looping ? DSBSTATUS_LOOPING : 0)) : 0;
        if (s_slog && *s != lastStatus) { SL("#%u %s: GetStatus -> %s%s", id, Name(), *s ? "playing" : "stopped", (*s & DSBSTATUS_LOOPING) ? ", looping" : ""); lastStatus = *s; }
        return DS_OK;
    }
    STDMETHODIMP Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
    STDMETHODIMP Lock(DWORD offset, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD lockFlags) override {
        DS_TRACE("Buffer::Lock");
        if (primary || !data) return DSERR_INVALIDCALL;
        if (lockFlags & DSBLOCK_FROMWRITECURSOR) { DWORD w; GetCurrentPosition(nullptr, &w); offset = w; }
        if (lockFlags & DSBLOCK_ENTIREBUFFER) n = bytes;
        if (!p1 || !n1 || offset >= bytes || n > bytes || n == 0) return DSERR_INVALIDPARAM;
        uint8_t* d = data->data();
        DWORD first = bytes - offset < n ? bytes - offset : n;
        *p1 = d + offset; *n1 = first;
        if (p2) *p2 = first < n ? d : nullptr;
        if (n2) *n2 = first < n ? n - first : 0;
        if (s_slog) SL("#%u %s: Lock %lu bytes at %lu%s%s", id, Name(), (unsigned long)n, (unsigned long)offset, (lockFlags & DSBLOCK_ENTIREBUFFER) ? " (entire buffer)" : "", playing ? " (while playing)" : "");
        return DS_OK;
    }
    STDMETHODIMP Play(DWORD, DWORD, DWORD playFlags) override {
        DS_TRACE("Buffer::Play");
        MixGuard g;
        if (s_slog) {
            float dist = -1;
            if (if3d && p3d.mode != DS3DMODE_DISABLE) { Vec d = p3d.mode == DS3DMODE_HEADRELATIVE ? p3d.pos : Sub(p3d.pos, s_listener.pos); dist = Len(d) * s_listener.distanceFactor; }
            char d3[96] = "";
            if (dist >= 0) snprintf(d3, sizeof d3, ", %d cm away (3D%s: %g-%g)", (int)(dist * 100), p3d.mode == DS3DMODE_HEADRELATIVE ? ", head-relative" : "", p3d.minDist, p3d.maxDist);
            else if (if3d) snprintf(d3, sizeof d3, " (3D off)");
            SL("#%u %s: Play%s%s at %lu, volume %ld, frequency %lu%s", id, Name(), (playFlags & DSBPLAY_LOOPING) ? " LOOPING" : "", playing ? " (already playing)" : "",
               (unsigned long)(((DWORD)pos % (frames ? frames : 1)) * fmt.nBlockAlign), (long)volume, (unsigned long)(freq ? freq : fmt.nSamplesPerSec), d3);
            if ((playFlags & DSBPLAY_LOOPING) && !(playing && looping)) loopSince = plat::TickCount();
        }
        playing = true; looping = (playFlags & DSBPLAY_LOOPING) != 0;
        if (rumble > 0) {                                 // the controller's rumble: how far away it is
            float m = 0;
            if (if3d && p3d.mode != DS3DMODE_DISABLE) {
                Vec d = p3d.mode == DS3DMODE_HEADRELATIVE ? p3d.pos : Sub(p3d.pos, s_listener.pos);
                m = Len(d) * s_listener.distanceFactor;
            }
            void PadRumbleSound(int kind, float metres);
            PadRumbleSound(rumble, m);
        }
        return DS_OK;
    }
    STDMETHODIMP SetCurrentPosition(DWORD p) override {
        DS_TRACE("Buffer::SetCurrentPosition");
        if (primary) return DSERR_INVALIDCALL;
        MixGuard g;
        if (p >= bytes) return DSERR_INVALIDPARAM;
        if (s_slog) SL("#%u %s: SetCurrentPosition %lu%s", id, Name(), (unsigned long)p, playing ? " (while playing)" : "");
        pos = (double)(p / (fmt.nBlockAlign ? fmt.nBlockAlign : 1));
        return DS_OK;
    }
    STDMETHODIMP SetFormat(LPCWAVEFORMATEX f) override {
        DS_TRACE("Buffer::SetFormat");
        if (!primary) return DSERR_INVALIDCALL;
        if (!f) return DSERR_INVALIDPARAM;
        fmt = *f; fmt.cbSize = 0;
        Log("sound: primary format %lu Hz, %u-bit, %u channel(s) (Sherman mixes at the output's own rate)", f->nSamplesPerSec, f->wBitsPerSample, f->nChannels);
        return DS_OK;
    }
    STDMETHODIMP SetVolume(LONG v) override {
        DS_TRACE("Buffer::SetVolume");
        if (v > DSBVOLUME_MAX || v < DSBVOLUME_MIN) return DSERR_INVALIDPARAM;
        MixGuard g;
        volume = v;
        if (s_slog && !primary && v != lastVol && (v <= -10000 || lastVol <= -10000)) SL("#%u %s: SetVolume %ld%s", id, Name(), (long)v, v <= -10000 ? " (silent)" : "");
        lastVol = v;
        if (primary) s_masterGain = DbToGain(v);
        return DS_OK;
    }
    STDMETHODIMP SetPan(LONG p) override {
        DS_TRACE("Buffer::SetPan");
        if (p > DSBPAN_RIGHT || p < DSBPAN_LEFT) return DSERR_INVALIDPARAM;
        MixGuard g; pan = p; return DS_OK;
    }
    STDMETHODIMP SetFrequency(DWORD f) override {
        DS_TRACE("Buffer::SetFrequency");
        if (primary) return DSERR_INVALIDCALL;
        if (f && (f < DSBFREQUENCY_MIN || f > DSBFREQUENCY_MAX)) return DSERR_INVALIDPARAM;
        MixGuard g;
        if (s_slog && f != lastFreq) SL("#%u %s: SetFrequency %lu", id, Name(), (unsigned long)f);
        lastFreq = f; freq = f; return DS_OK;
    }
    STDMETHODIMP Stop() override;
    STDMETHODIMP Unlock(LPVOID p1, DWORD n1, LPVOID, DWORD n2) override {
        DS_TRACE("Buffer::Unlock");
        if (s_slog && p1 && data) {
            std::string nm = NameOf(p1, (long)n1);
            bool atStart = p1 == data->data();
            if (atStart) name = nm;                       // (a sound put in from its start: the buffer is that sound now)
            SL("#%u %s: Unlock %lu+%lu bytes%s%s%s", id, Name(), (unsigned long)n1, (unsigned long)n2, nm.empty() ? "" : " = ", nm.c_str(), playing ? " (while playing)" : "");
        }
        int SoundKindOf(const void* p, long n);
        if (rumble < 0 && data && bytes >= 256) rumble = SoundKindOf(data->data(), bytes);
        return DS_OK;
    }
    STDMETHODIMP Restore() override { return DS_OK; }

    void SignalStop() {                                  // DSBPN_OFFSETSTOP notifications
        for (auto& n : notes) if (n.dwOffset == (DWORD)DSBPN_OFFSETSTOP && n.hEventNotify) { if (s_slog) SL("#%u %s: notification (stop) %p", id, Name(), (void*)n.hEventNotify); GameSetEvent(n.hEventNotify); }
    }
    void SignalCrossed(DWORD fromByte, DWORD toByte, bool wrapped) {
        for (auto& n : notes) {
            if (n.dwOffset == (DWORD)DSBPN_OFFSETSTOP || !n.hEventNotify) continue;
            bool hit = wrapped ? (n.dwOffset >= fromByte || n.dwOffset < toByte) : (n.dwOffset >= fromByte && n.dwOffset < toByte);
            if (hit) { if (s_slog) SL("#%u %s: notification at %lu %p", id, Name(), (unsigned long)n.dwOffset, (void*)n.hEventNotify); GameSetEvent(n.hEventNotify); }
        }
    }
};

HRESULT SoundBuffer::Stop() {
    DS_TRACE("Buffer::Stop");
    MixGuard g;
    if (s_slog) SL("#%u %s: Stop%s at %lu", id, Name(), playing ? (looping ? " (was looping)" : "") : " (was not playing)", (unsigned long)(((DWORD)pos % (frames ? frames : 1)) * fmt.nBlockAlign));
    if (playing) { playing = false; SignalStop(); }
    return DS_OK;
}

// the 3D interface of a buffer
struct Buffer3D : IDirectSound3DBuffer {
    SoundBuffer* b;
    explicit Buffer3D(SoundBuffer* o) : b(o) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override { return b->QueryInterface(riid, out); }
    STDMETHODIMP_(ULONG) AddRef() override { return b->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return b->Release(); }
    Buffer3DParams& P(DWORD apply) { return apply == DS3D_DEFERRED ? (b->p3dDirty = true, b->p3dPending) : b->p3d; }
    void SyncPending() { if (!b->p3dDirty) b->p3dPending = b->p3d; }
    STDMETHODIMP GetAllParameters(LPDS3DBUFFER p) override {
        DS_TRACE("3DBuffer::GetAllParameters");
        if (!p || p->dwSize < sizeof(DS3DBUFFER)) return DSERR_INVALIDPARAM;
        MixGuard g; auto& s = b->p3d;
        p->vPosition = { s.pos.x, s.pos.y, s.pos.z }; p->vVelocity = { s.vel.x, s.vel.y, s.vel.z };
        p->dwInsideConeAngle = s.inAngle; p->dwOutsideConeAngle = s.outAngle;
        p->vConeOrientation = { s.coneOrient.x, s.coneOrient.y, s.coneOrient.z }; p->lConeOutsideVolume = s.outVolume;
        p->flMinDistance = s.minDist; p->flMaxDistance = s.maxDist; p->dwMode = s.mode;
        return DS_OK;
    }
    STDMETHODIMP GetConeAngles(LPDWORD i, LPDWORD o) override { MixGuard g; if (i) *i = b->p3d.inAngle; if (o) *o = b->p3d.outAngle; return DS_OK; }
    STDMETHODIMP GetConeOrientation(LPD3DVECTOR v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = { b->p3d.coneOrient.x, b->p3d.coneOrient.y, b->p3d.coneOrient.z }; return DS_OK; }
    STDMETHODIMP GetConeOutsideVolume(LPLONG v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = b->p3d.outVolume; return DS_OK; }
    STDMETHODIMP GetMaxDistance(LPD3DVALUE v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = b->p3d.maxDist; return DS_OK; }
    STDMETHODIMP GetMinDistance(LPD3DVALUE v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = b->p3d.minDist; return DS_OK; }
    STDMETHODIMP GetMode(LPDWORD m) override { if (!m) return DSERR_INVALIDPARAM; MixGuard g; *m = b->p3d.mode; return DS_OK; }
    STDMETHODIMP GetPosition(LPD3DVECTOR v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = { b->p3d.pos.x, b->p3d.pos.y, b->p3d.pos.z }; return DS_OK; }
    STDMETHODIMP GetVelocity(LPD3DVECTOR v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = { b->p3d.vel.x, b->p3d.vel.y, b->p3d.vel.z }; return DS_OK; }
    STDMETHODIMP SetAllParameters(LPCDS3DBUFFER p, DWORD apply) override {
        DS_TRACE("3DBuffer::SetAllParameters");
        if (!p) return DSERR_INVALIDPARAM;
        MixGuard g; SyncPending(); auto& s = P(apply);
        s.pos = V(p->vPosition.x, p->vPosition.y, p->vPosition.z); s.vel = V(p->vVelocity.x, p->vVelocity.y, p->vVelocity.z);
        s.inAngle = p->dwInsideConeAngle; s.outAngle = p->dwOutsideConeAngle;
        s.coneOrient = V(p->vConeOrientation.x, p->vConeOrientation.y, p->vConeOrientation.z); s.outVolume = p->lConeOutsideVolume;
        s.minDist = p->flMinDistance; s.maxDist = p->flMaxDistance; s.mode = p->dwMode;
        return DS_OK;
    }
    STDMETHODIMP SetConeAngles(DWORD i, DWORD o, DWORD apply) override { DS_TRACE("3DBuffer::SetConeAngles"); MixGuard g; SyncPending(); auto& s = P(apply); s.inAngle = i; s.outAngle = o; return DS_OK; }
    STDMETHODIMP SetConeOrientation(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD apply) override { DS_TRACE("3DBuffer::SetConeOrientation"); MixGuard g; SyncPending(); P(apply).coneOrient = V(x, y, z); return DS_OK; }
    STDMETHODIMP SetConeOutsideVolume(LONG v, DWORD apply) override { DS_TRACE("3DBuffer::SetConeOutsideVolume"); MixGuard g; SyncPending(); P(apply).outVolume = v; return DS_OK; }
    STDMETHODIMP SetMaxDistance(D3DVALUE v, DWORD apply) override { DS_TRACE("3DBuffer::SetMaxDistance"); MixGuard g; SyncPending(); P(apply).maxDist = v; return DS_OK; }
    STDMETHODIMP SetMinDistance(D3DVALUE v, DWORD apply) override { DS_TRACE("3DBuffer::SetMinDistance"); MixGuard g; SyncPending(); P(apply).minDist = v; return DS_OK; }
    STDMETHODIMP SetMode(DWORD m, DWORD apply) override { DS_TRACE("3DBuffer::SetMode"); MixGuard g; SyncPending(); P(apply).mode = m; return DS_OK; }
    STDMETHODIMP SetPosition(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD apply) override { DS_TRACE("3DBuffer::SetPosition"); MixGuard g; SyncPending(); P(apply).pos = V(x, y, z); return DS_OK; }
    STDMETHODIMP SetVelocity(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD apply) override { DS_TRACE("3DBuffer::SetVelocity"); MixGuard g; SyncPending(); P(apply).vel = V(x, y, z); return DS_OK; }
};

// position notifications of a buffer
struct Notify : IDirectSoundNotify {
    SoundBuffer* b;
    explicit Notify(SoundBuffer* o) : b(o) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override { return b->QueryInterface(riid, out); }
    STDMETHODIMP_(ULONG) AddRef() override { return b->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return b->Release(); }
    STDMETHODIMP SetNotificationPositions(DWORD n, LPCDSBPOSITIONNOTIFY p) override {
        DS_TRACE("Notify::SetNotificationPositions");
        if (n && !p) return DSERR_INVALIDPARAM;
        MixGuard g;
        if (s_slog) {
            std::string at;
            for (DWORD i = 0; i < n && i < 16; i++) at += " " + (p[i].dwOffset == (DWORD)DSBPN_OFFSETSTOP ? std::string("stop") : std::to_string(p[i].dwOffset));
            SL("#%u %s: SetNotificationPositions %lu:%s%s", b->id, b->Name(), (unsigned long)n, at.c_str(), b->playing ? " (while playing)" : "");
        }
        b->notes.assign(p, p + n);
        return DS_OK;
    }
};

// the listener (on the primary buffer)
struct Listener : IDirectSound3DListener {
    SoundBuffer* b;
    explicit Listener(SoundBuffer* o) : b(o) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override { return b->QueryInterface(riid, out); }
    STDMETHODIMP_(ULONG) AddRef() override { return b->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return b->Release(); }
    ListenerParams& P(DWORD apply) { if (!s_listenerDirty) s_listenerPending = s_listener; return apply == DS3D_DEFERRED ? (s_listenerDirty = true, s_listenerPending) : s_listener; }
    STDMETHODIMP GetAllParameters(LPDS3DLISTENER p) override {
        DS_TRACE("Listener::GetAllParameters");
        if (!p || p->dwSize < sizeof(DS3DLISTENER)) return DSERR_INVALIDPARAM;
        MixGuard g; auto& s = s_listener;
        p->vPosition = { s.pos.x, s.pos.y, s.pos.z }; p->vVelocity = { s.vel.x, s.vel.y, s.vel.z };
        p->vOrientFront = { s.front.x, s.front.y, s.front.z }; p->vOrientTop = { s.top.x, s.top.y, s.top.z };
        p->flDistanceFactor = s.distanceFactor; p->flRolloffFactor = s.rolloff; p->flDopplerFactor = s.doppler;
        return DS_OK;
    }
    STDMETHODIMP GetDistanceFactor(LPD3DVALUE v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = s_listener.distanceFactor; return DS_OK; }
    STDMETHODIMP GetDopplerFactor(LPD3DVALUE v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = s_listener.doppler; return DS_OK; }
    STDMETHODIMP GetOrientation(LPD3DVECTOR f, LPD3DVECTOR t) override { MixGuard g; if (f) *f = { s_listener.front.x, s_listener.front.y, s_listener.front.z }; if (t) *t = { s_listener.top.x, s_listener.top.y, s_listener.top.z }; return DS_OK; }
    STDMETHODIMP GetPosition(LPD3DVECTOR v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = { s_listener.pos.x, s_listener.pos.y, s_listener.pos.z }; return DS_OK; }
    STDMETHODIMP GetRolloffFactor(LPD3DVALUE v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = s_listener.rolloff; return DS_OK; }
    STDMETHODIMP GetVelocity(LPD3DVECTOR v) override { if (!v) return DSERR_INVALIDPARAM; MixGuard g; *v = { s_listener.vel.x, s_listener.vel.y, s_listener.vel.z }; return DS_OK; }
    STDMETHODIMP SetAllParameters(LPCDS3DLISTENER p, DWORD apply) override {
        DS_TRACE("Listener::SetAllParameters");
        if (!p) return DSERR_INVALIDPARAM;
        MixGuard g; auto& s = P(apply);
        s.pos = V(p->vPosition.x, p->vPosition.y, p->vPosition.z); s.vel = V(p->vVelocity.x, p->vVelocity.y, p->vVelocity.z);
        s.front = V(p->vOrientFront.x, p->vOrientFront.y, p->vOrientFront.z); s.top = V(p->vOrientTop.x, p->vOrientTop.y, p->vOrientTop.z);
        s.distanceFactor = p->flDistanceFactor; s.rolloff = p->flRolloffFactor; s.doppler = p->flDopplerFactor;
        return DS_OK;
    }
    STDMETHODIMP SetDistanceFactor(D3DVALUE v, DWORD apply) override { DS_TRACE("Listener::SetDistanceFactor"); MixGuard g; P(apply).distanceFactor = v; return DS_OK; }
    STDMETHODIMP SetDopplerFactor(D3DVALUE v, DWORD apply) override { DS_TRACE("Listener::SetDopplerFactor"); MixGuard g; P(apply).doppler = v; return DS_OK; }
    STDMETHODIMP SetOrientation(D3DVALUE fx, D3DVALUE fy, D3DVALUE fz, D3DVALUE tx, D3DVALUE ty, D3DVALUE tz, DWORD apply) override {
        DS_TRACE("Listener::SetOrientation");
        MixGuard g; auto& s = P(apply); s.front = V(fx, fy, fz); s.top = V(tx, ty, tz); return DS_OK;
    }
    STDMETHODIMP SetPosition(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD apply) override { DS_TRACE("Listener::SetPosition"); MixGuard g; P(apply).pos = V(x, y, z); return DS_OK; }
    STDMETHODIMP SetRolloffFactor(D3DVALUE v, DWORD apply) override { DS_TRACE("Listener::SetRolloffFactor"); MixGuard g; P(apply).rolloff = v; return DS_OK; }
    STDMETHODIMP SetVelocity(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD apply) override { DS_TRACE("Listener::SetVelocity"); MixGuard g; P(apply).vel = V(x, y, z); return DS_OK; }
    STDMETHODIMP CommitDeferredSettings() override {
        DS_TRACE("Listener::CommitDeferredSettings");
        MixGuard g;
        if (s_listenerDirty) { s_listener = s_listenerPending; s_listenerDirty = false; }
        for (SoundBuffer* sb : s_buffers) if (sb->p3dDirty) { sb->p3d = sb->p3dPending; sb->p3dDirty = false; }
        return DS_OK;
    }
};

HRESULT SoundBuffer::QueryInterface(REFIID riid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (IsEqualGUID(riid, kIID_IUnknown) || IsEqualGUID(riid, kIID_DSBuffer)) *out = static_cast<IDirectSoundBuffer*>(this);
    else if (IsEqualGUID(riid, kIID_DS3DBuffer) && !primary && (flags & DSBCAPS_CTRL3D)) {
        DS_TRACE("QueryInterface(IDirectSound3DBuffer)");
        if (!if3d) if3d = new Buffer3D(this);
        *out = if3d;
    } else if (IsEqualGUID(riid, kIID_DSNotify) && !primary) {
        DS_TRACE("QueryInterface(IDirectSoundNotify)");
        if (!ifNotify) ifNotify = new Notify(this);
        *out = ifNotify;
    } else if (IsEqualGUID(riid, kIID_DS3DListener) && primary) {
        DS_TRACE("QueryInterface(IDirectSound3DListener)");
        if (!ifListener) ifListener = new Listener(this);
        *out = ifListener;
    }
    if (!*out) { LogOnce("ds-qi-unknown", "sound: the game asked a buffer for an interface Sherman does not offer"); return E_NOINTERFACE; }
    AddRef();
    return S_OK;
}

ULONG SoundBuffer::Release() {
    LONG r = --refs;
    if (r == 0) {
        if (s_slog) SL("#%u %s: released%s", id, Name(), playing ? (looping ? " while looping" : " while playing") : "");
        {
            MixGuard g;
            for (size_t i = 0; i < s_buffers.size(); i++) if (s_buffers[i] == this) { s_buffers.erase(s_buffers.begin() + i); break; }
        }
        delete if3d; delete ifNotify; delete (Listener*)ifListener;
        delete this;
    }
    return r;
}

// ------------------------------------------------------------------ mixing
// Adds every playing buffer into out (interleaved float in the output's channels, frames at rate).

// ------------------------------------------------------------------ streams
// Sound that Sherman itself plays (CD music, film sound) goes through the same mixer and output
// as the game's: a queue of 16-bit samples at their own rate, resampled while mixing.
struct AudioStream {
    int rate = 44100, ch = 2;
    std::vector<int16_t> q; size_t head = 0;            // queued samples (interleaved), read from head
    double frac = 0.0;                                   // position between the frame at head and the next
    float volume = 1.0f; bool paused = false;
};
static std::vector<AudioStream*> s_streams;              // under s_mixLock

// the speakers being mixed for (see SpeakersFor): the front pair takes stereo sound, and 3D
// sound is spread round the ring of speakers
struct Speakers {
    int nch = 2, fl = 0, fr = 1;
    int nring = 0; int ring[8]; float ang[8];      // speakers round the listener (no LFE), by angle (degrees, right positive)
};
static Speakers SpeakersFor(int channels, uint32_t mask) {
    Speakers sp; sp.nch = channels;
    if (channels <= 2) return sp;
    bool hasSide = (mask & 0x600) != 0, hasBack = (mask & 0x30) != 0, hasCentre = (mask & 0x4) != 0;
    int c = 0;
    for (int bit = 0; bit < 32 && c < channels; bit++) {
        uint32_t m = 1u << bit;
        if (!(mask & m)) continue;
        float a = 999;
        switch (m) {
        case 0x1: sp.fl = c; a = !hasCentre && !hasSide ? -45.0f : -30.0f; break;
        case 0x2: sp.fr = c; a = !hasCentre && !hasSide ? 45.0f : 30.0f; break;
        case 0x4: a = 0; break;
        case 0x10: a = hasSide ? -150.0f : !hasCentre ? -135.0f : -110.0f; break;
        case 0x20: a = hasSide ? 150.0f : !hasCentre ? 135.0f : 110.0f; break;
        case 0x40: a = -15.0f; break; case 0x80: a = 15.0f; break;
        case 0x100: a = 180.0f; break;
        case 0x200: a = hasBack ? -90.0f : -110.0f; break;
        case 0x400: a = hasBack ? 90.0f : 110.0f; break;
        }
        if (a != 999 && sp.nring < 8) { sp.ring[sp.nring] = c; sp.ang[sp.nring] = a; sp.nring++; }
        c++;
    }
    for (int i = 1; i < sp.nring; i++)                   // (by angle)
        for (int j = i; j > 0 && sp.ang[j] < sp.ang[j - 1]; j--) { std::swap(sp.ang[j], sp.ang[j - 1]); std::swap(sp.ring[j], sp.ring[j - 1]); }
    return sp;
}
// a direction's gains on the ring (constant power between the two speakers either side of it)
static void RingGains(const Speakers& sp, float deg, float* g) {
    for (int c = 0; c < sp.nch; c++) g[c] = 0;
    if (sp.nring < 2) { g[sp.fl] = g[sp.fr] = 0.70710678f; return; }
    while (deg < -180.0f) deg += 360.0f; while (deg > 180.0f) deg -= 360.0f;
    for (int i = 0; i < sp.nring; i++) {
        int j = (i + 1) % sp.nring;
        float a = sp.ang[i], b = sp.ang[j];
        if (j == 0) b += 360.0f;                          // (the gap behind, from the last back round to the first)
        float d = deg; if (d < a) d += 360.0f;
        if (d >= a && d <= b) {
            float t = b > a ? (d - a) / (b - a) : 0.0f;
            g[sp.ring[i]] = cosf(t * 1.57079633f); g[sp.ring[j]] = sinf(t * 1.57079633f);
            return;
        }
    }
    g[sp.fl] = g[sp.fr] = 0.70710678f;
}
static void MixStreams(float* out, int frames, int rate, const Speakers& sp) {
    const int n = sp.nch, L = sp.fl, R = sp.fr;
    for (AudioStream* st : s_streams) {
        if (st->paused) continue;
        double step = (double)st->rate / rate;
        size_t avail = (st->q.size() - st->head) / st->ch;
        for (int i = 0; i < frames && avail >= 2; i++) {
            const int16_t* a = &st->q[st->head]; const int16_t* b = a + st->ch;
            float t = (float)st->frac;
            float l = (a[0] + (b[0] - a[0]) * t) / 32768.0f;
            float r = st->ch > 1 ? (a[1] + (b[1] - a[1]) * t) / 32768.0f : l;
            out[i * n + L] += l * st->volume; out[i * n + R] += r * st->volume;
            st->frac += step;
            while (st->frac >= 1.0 && avail >= 2) { st->frac -= 1.0; st->head += st->ch; avail--; }
        }
        if (avail < 2 && avail > 0 && st->head < st->q.size()) { /* the last frame waits for more */ }
        if (st->head > 65536) { st->q.erase(st->q.begin(), st->q.begin() + st->head); st->head = 0; }
    }
}
struct CaptureBuffer;
static void TickCaptures();
static void DumpMix(const float* mix, int frames, int rate, const Speakers& sp);
static void MixBuffers(float* out, int frames, int rate, const Speakers& sp);
static void MixInto(float* out, int frames, int rate, int channels, uint32_t mask) {
    static int lastCh = -1; static uint32_t lastMask = 0; static Speakers sp;
    if (channels != lastCh || mask != lastMask) {
        lastCh = channels; lastMask = mask; sp = SpeakersFor(channels, mask);
        if (channels > 2) Log("sound: 3D sound spread over %d speakers (channel mask 0x%x)", sp.nring, mask);
    }
    MixBuffers(out, frames, rate, sp);
    TickCaptures();
    DumpMix(out, frames, rate, sp);
}
static void MixBuffers(float* out, int frames, int rate, const Speakers& sp) {
    const int n = sp.nch, CL = sp.fl, CR = sp.fr;
    const bool surround = n > 2;
    memset(out, 0, sizeof(float) * frames * n);
    MixGuard g;
    const ListenerParams& L = s_listener;
    Vec right = Cross(L.top, L.front); float rl = Len(right); if (rl > 0) right = V(right.x / rl, right.y / rl, right.z / rl);
    Vec front = L.front; float fl = Len(front); if (fl > 0) front = V(front.x / fl, front.y / fl, front.z / fl);
    for (SoundBuffer* b : s_buffers) {
        if (!b->playing || !b->frames || !b->data) continue;
        // gains: volume, pan, and for 3D buffers distance and direction
        float gain = DbToGain(b->volume) * s_masterGain;
        float gl = 1.0f, gr = 1.0f;
        float g3[8]; bool ring = false;               // (surround: a 3D buffer's gains on each speaker)
        if (b->pan < 0) gr = DbToGain(b->pan); else if (b->pan > 0) gl = DbToGain(-b->pan);
        if ((b->flags & DSBCAPS_CTRL3D) && b->p3d.mode != DS3DMODE_DISABLE) {
            Vec rel = b->p3d.mode == DS3DMODE_HEADRELATIVE ? b->p3d.pos : Sub(b->p3d.pos, L.pos);
            // (in the game's own units, as the minimum and maximum distances are: DirectSound's
            // distance factor says how many metres a unit is, for the Doppler effect, and leaves
            // the roll-off alone. Rainbow Six's units are centimetres: a reload 100-750 is full
            // within 1 m and as quiet as it gets from 7.5 m)
            float d = Len(rel);
            float mn = b->p3d.minDist > 0 ? b->p3d.minDist : 1.0f, mx = b->p3d.maxDist > mn ? b->p3d.maxDist : mn;
            float dd = d < mn ? mn : d > mx ? mx : d;
            float att = mn / (mn + L.rolloff * (dd - mn));            // DirectSound's distance roll-off
            gain *= att;
            // DSBCAPS_MUTE3DATMAXDISTANCE (the game makes every 3D sound so): beyond its maximum
            // distance a sound is silent, not held at that distance's volume (it plays on, unheard)
            if ((b->flags & 0x00020000) && d > mx) gain = 0.0f;
            float x = 0.0f, z = 1.0f;
            if (d > 1e-4f) {
                Vec dir = rel;
                if (b->p3d.mode != DS3DMODE_HEADRELATIVE) { x = Dot(dir, right) / Len(dir); z = Dot(dir, front) / Len(dir); }
                else { x = dir.x / Len(dir); z = dir.z / Len(dir); }
            }
            if (surround) {
                // direction: round the speakers (the speakers behind are real ones: no quieter
                // there); a sound at the listener itself between the front pair
                if (d > 1e-4f) RingGains(sp, atan2f(x, z) * 57.2957795f, g3);
                else { for (int c = 0; c < n; c++) g3[c] = 0; g3[CL] = g3[CR] = 0.70710678f; }
                for (int c = 0; c < n; c++) g3[c] *= 1.41421356f * (c == CL ? gl : c == CR ? gr : 1.0f);
                ring = true;
            } else {
            // direction: constant-power pan, a little quieter behind the listener
            float a = (x * 0.85f + 1.0f) * 0.25f * 3.14159265f;
            gl *= cosf(a) * 1.41421356f; gr *= sinf(a) * 1.41421356f;
            if (z < 0) gain *= 1.0f + 0.25f * z;
            if (gl > 1.0f) gl = 1.0f; if (gr > 1.0f) gr = 1.0f;
            }
        }
        if (gain <= 0.0f) {
            // silent: still advance (streams and notifications keep going)
        }
        const uint8_t* d = b->data->data();
        int ch = b->fmt.nChannels, bits = b->fmt.wBitsPerSample, ba = b->fmt.nBlockAlign;
        double step = (double)(b->freq ? b->freq : b->fmt.nSamplesPerSec) / rate;
        DWORD startByte = ((DWORD)b->pos % b->frames) * ba;
        bool wrapped = false, ended = false;
        auto sample = [&](DWORD f, int c) -> float {
            const uint8_t* p = d + (size_t)f * ba + (c < ch ? c : 0) * (bits / 8);
            return bits == 16 ? *(const int16_t*)p / 32768.0f : (*p - 128) / 128.0f;
        };
        float l = gain * gl, r = gain * gr;
        for (int i = 0; i < frames; i++) {
            DWORD f0 = (DWORD)b->pos; double t = b->pos - f0;
            DWORD f1 = f0 + 1;
            if (f1 >= b->frames) f1 = b->looping ? 0 : f0;
            if (gain > 0.0f) {
                float s0 = sample(f0, 0), s1 = sample(f1, 0);
                float vl = s0 + (s1 - s0) * (float)t, vr = vl;
                if (ch > 1) { float u0 = sample(f0, 1), u1 = sample(f1, 1); vr = u0 + (u1 - u0) * (float)t; }
                if ((b->flags & DSBCAPS_CTRL3D) && ch > 1) vl = vr = (vl + vr) * 0.5f;
                if (ring) { float v = vl * gain; for (int c = 0; c < n; c++) if (g3[c] > 0) out[i * n + c] += v * g3[c]; }
                else { out[i * n + CL] += vl * l; out[i * n + CR] += vr * r; }
            }
            b->pos += step;
            if (b->pos >= b->frames) {
                if (b->looping) { b->pos = fmod(b->pos, (double)b->frames); wrapped = true; }
                else { b->pos = 0; ended = true; break; }
            }
        }
        DWORD endByte = ((DWORD)b->pos % b->frames) * ba;
        if (ended) { if (s_slog) SL("#%u %s: played to its end", b->id, b->Name()); b->SignalCrossed(startByte, b->bytes, false); b->playing = false; b->SignalStop(); }
        else b->SignalCrossed(startByte, endByte, wrapped || endByte < startByte);
    }
    if (s_slog) {                                         // every 5 s: what is playing
        static DWORD last = 0;
        DWORD now = plat::TickCount();
        if (now - last >= 5000) {
            last = now;
            std::string list; int n = 0;
            for (SoundBuffer* b : s_buffers) {
                if (!b->playing) continue;
                n++;
                char e[160];
                snprintf(e, sizeof e, " #%u %s%s", b->id, b->Name(), b->looping ? (now - b->loopSince > 15000 ? " (LOOPING FOR OVER 15 S)" : " (looping)") : "");
                list += e;
            }
            SL("playing now (%d of %d buffers):%s", n, (int)s_buffers.size(), list.c_str());
        }
    }
    MixStreams(out, frames, rate, sp);
}

// ------------------------------------------------------------------ output
static plat::Thread* s_outThread = nullptr;
static std::atomic<bool> s_outStop{ false };

static inline float Clip(float v) { return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v; }

// no sound device: keep time anyway
static void RunSilent() {
    Log("sound: no sound output available; the game runs silently");
    const int rate = 44100, block = 441;
    std::vector<float> mix(block * 2);
    uint64_t t0 = plat::Micros();
    long long done = 0;
    while (!s_outStop) {
        long long due = (long long)((plat::Micros() - t0) * rate / 1000000);
        while (done + block <= due) { MixInto(mix.data(), block, rate, 2, 0x3); done += block; }
        plat::SleepMs(5);
    }
}

// the sound device is the platform's (platform.h: AudioDeviceRun); it pulls the mix from MixInto
static uint32_t OutputThread(void*) {
    plat::AudioThreadBegin();
    while (!s_outStop) {
        int r = plat::AudioDeviceRun(MixInto, &s_outStop);
        if (r == 1) { if (!s_outStop) plat::SleepMs(500); continue; }    // (device lost: start again)
        if (r == 2) continue;
        RunSilent();
    }
    plat::AudioThreadEnd();
    return 0;
}

static void StartOutput() {
    if (s_outThread) return;
    uint32_t id; s_outThread = plat::ThreadStart(OutputThread, nullptr, id);
}

AudioStream* AudioStreamOpen(int rate, int channels) {
    if (rate <= 0 || channels < 1 || channels > 2) return nullptr;
    StartOutput();
    auto st = new AudioStream(); st->rate = rate; st->ch = channels;
    MixGuard g; s_streams.push_back(st);
    return st;
}
void AudioStreamWrite(AudioStream* st, const int16_t* pcm, size_t frames) {
    if (!st || !frames) return;
    MixGuard g; st->q.insert(st->q.end(), pcm, pcm + frames * st->ch);
}
double AudioStreamQueued(AudioStream* st) {             // seconds not yet played
    if (!st) return 0;
    MixGuard g; return (double)((st->q.size() - st->head) / st->ch) / st->rate;
}
void AudioStreamSetVolume(AudioStream* st, float v) { if (!st) return; MixGuard g; st->volume = v < 0 ? 0 : v; }
void AudioStreamPause(AudioStream* st, bool p) { if (!st) return; MixGuard g; st->paused = p; }
void AudioStreamClose(AudioStream* st) {
    if (!st) return;
    { MixGuard g; for (size_t i = 0; i < s_streams.size(); i++) if (s_streams[i] == st) { s_streams.erase(s_streams.begin() + i); break; } }
    delete st;
}

// ------------------------------------------------------------------ capture (silence)
// The game's voice compression (multiplayer voice chat) needs a capture device to start.
// Sherman offers one that records silence: the game behaves as on a PC with a quiet microphone.
static const GUID kIID_DSCapture = { 0xB0210781, 0x89CD, 0x11D0, { 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16 } };
static const GUID kIID_DSCaptureBuffer = { 0xB0210782, 0x89CD, 0x11D0, { 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16 } };
struct CaptureBuffer;
static std::vector<CaptureBuffer*> s_captures;           // under s_mixLock
struct CaptureNotify;
struct CaptureBuffer : IDirectSoundCaptureBuffer {
    std::atomic<LONG> refs{ 1 };
    WAVEFORMATEX fmt = {};
    std::vector<uint8_t> data; DWORD bytes = 0;
    bool running = false, looping = false;
    uint64_t t0 = 0; DWORD lastPos = 0;           // (t0: plat::Micros at Start)
    std::vector<DSBPOSITIONNOTIFY> notes;
    CaptureNotify* ifNotify = nullptr;
    DWORD Pos() {           // capture position: time since Start, at the buffer's rate
        if (!running) return lastPos;
        unsigned long long b = (unsigned long long)(plat::Micros() - t0) * fmt.nAvgBytesPerSec / 1000000ull;
        b -= b % (fmt.nBlockAlign ? fmt.nBlockAlign : 1);
        if (!looping && b >= bytes) { running = false; lastPos = 0; return 0; }
        return (DWORD)(b % bytes);
    }
    void Tick() {           // (from the mixer) signal notification positions that were passed
        if (!running) return;
        DWORD p = Pos();
        for (auto& n : notes) {
            if (n.dwOffset == (DWORD)DSBPN_OFFSETSTOP || !n.hEventNotify) continue;
            bool hit = p >= lastPos ? (n.dwOffset >= lastPos && n.dwOffset < p) : (n.dwOffset >= lastPos || n.dwOffset < p);
            if (hit) GameSetEvent(n.hEventNotify);
        }
        lastPos = p;
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override;
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP GetCaps(LPDSCBCAPS c) override { if (!c || c->dwSize < sizeof(DSCBCAPS)) return DSERR_INVALIDPARAM; c->dwFlags = 0; c->dwBufferBytes = bytes; c->dwReserved = 0; return DS_OK; }
    STDMETHODIMP GetCurrentPosition(LPDWORD cap, LPDWORD read) override { MixGuard g; DWORD p = Pos(); if (cap) *cap = p; if (read) *read = p; return DS_OK; }
    STDMETHODIMP GetFormat(LPWAVEFORMATEX f, DWORD size, LPDWORD written) override {
        if (written) *written = sizeof(WAVEFORMATEX);
        if (!f) return written ? DS_OK : DSERR_INVALIDPARAM;
        memcpy(f, &fmt, size < sizeof(WAVEFORMATEX) ? size : sizeof(WAVEFORMATEX)); return DS_OK;
    }
    STDMETHODIMP GetStatus(LPDWORD s) override { if (!s) return DSERR_INVALIDPARAM; MixGuard g; Pos(); *s = running ? (DSCBSTATUS_CAPTURING | (looping ? DSCBSTATUS_LOOPING : 0)) : 0; return DS_OK; }
    STDMETHODIMP Initialize(LPDIRECTSOUNDCAPTURE, LPCDSCBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
    STDMETHODIMP Lock(DWORD off, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD flags) override {
        if (flags & DSCBLOCK_ENTIREBUFFER) n = bytes;
        if (!p1 || !n1 || off >= bytes || n > bytes || !n) return DSERR_INVALIDPARAM;
        DWORD first = bytes - off < n ? bytes - off : n;
        *p1 = data.data() + off; *n1 = first;
        if (p2) *p2 = first < n ? data.data() : nullptr;
        if (n2) *n2 = first < n ? n - first : 0;
        return DS_OK;
    }
    STDMETHODIMP Start(DWORD flags) override {
        DS_TRACE("CaptureBuffer::Start");
        MixGuard g;
        if (!running) { t0 = plat::Micros(); lastPos = 0; }
        running = true; looping = (flags & DSCBSTART_LOOPING) != 0;
        return DS_OK;
    }
    STDMETHODIMP Stop() override {
        MixGuard g;
        if (running) { lastPos = Pos(); running = false; for (auto& n : notes) if (n.dwOffset == (DWORD)DSBPN_OFFSETSTOP && n.hEventNotify) GameSetEvent(n.hEventNotify); }
        return DS_OK;
    }
    STDMETHODIMP Unlock(LPVOID, DWORD, LPVOID, DWORD) override { return DS_OK; }
};
struct CaptureNotify : IDirectSoundNotify {
    CaptureBuffer* b;
    explicit CaptureNotify(CaptureBuffer* o) : b(o) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override { return b->QueryInterface(riid, out); }
    STDMETHODIMP_(ULONG) AddRef() override { return b->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return b->Release(); }
    STDMETHODIMP SetNotificationPositions(DWORD n, LPCDSBPOSITIONNOTIFY p) override {
        if (n && !p) return DSERR_INVALIDPARAM;
        MixGuard g; b->notes.assign(p, p + n); return DS_OK;
    }
};
HRESULT CaptureBuffer::QueryInterface(REFIID riid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (IsEqualGUID(riid, kIID_IUnknown) || IsEqualGUID(riid, kIID_DSCaptureBuffer)) *out = static_cast<IDirectSoundCaptureBuffer*>(this);
    else if (IsEqualGUID(riid, kIID_DSNotify)) { if (!ifNotify) ifNotify = new CaptureNotify(this); *out = ifNotify; }
    if (!*out) return E_NOINTERFACE;
    AddRef(); return S_OK;
}
ULONG CaptureBuffer::Release() {
    LONG r = --refs;
    if (!r) {
        { MixGuard g; for (size_t i = 0; i < s_captures.size(); i++) if (s_captures[i] == this) { s_captures.erase(s_captures.begin() + i); break; } }
        delete ifNotify; delete this;
    }
    return r;
}
struct DirectSoundCapture : IDirectSoundCapture {
    std::atomic<LONG> refs{ 1 };
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (IsEqualGUID(riid, kIID_IUnknown) || IsEqualGUID(riid, kIID_DSCapture)) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override { LONG r = --refs; if (!r) delete this; return r; }
    STDMETHODIMP CreateCaptureBuffer(LPCDSCBUFFERDESC d, LPDIRECTSOUNDCAPTUREBUFFER* out, LPUNKNOWN) override {
        DS_TRACE("CreateCaptureBuffer");
        if (!d || !out || !d->lpwfxFormat || d->dwBufferBytes < 4) return DSERR_INVALIDPARAM;
        const WAVEFORMATEX* f = d->lpwfxFormat;
        if (f->wFormatTag != WAVE_FORMAT_PCM || !f->nBlockAlign || !f->nAvgBytesPerSec) return DSERR_BADFORMAT;
        auto b = new CaptureBuffer();
        b->fmt = *f; b->fmt.cbSize = 0;
        b->bytes = d->dwBufferBytes - d->dwBufferBytes % f->nBlockAlign;
        b->data.assign(b->bytes, f->wBitsPerSample == 8 ? 0x80 : 0);
        { MixGuard g; s_captures.push_back(b); }
        *out = b;
        return DS_OK;
    }
    STDMETHODIMP GetCaps(LPDSCCAPS c) override {
        if (!c || c->dwSize < sizeof(DSCCAPS)) return DSERR_INVALIDPARAM;
        c->dwFlags = 0; c->dwFormats = WAVE_FORMAT_1M08 | WAVE_FORMAT_1M16 | WAVE_FORMAT_2M08 | WAVE_FORMAT_2M16 | WAVE_FORMAT_4M08 | WAVE_FORMAT_4M16; c->dwChannels = 1;
        return DS_OK;
    }
    STDMETHODIMP Initialize(LPCGUID) override { return DSERR_ALREADYINITIALIZED; }
};

static void TickCaptures() { MixGuard g; for (CaptureBuffer* c : s_captures) c->Tick(); }

// [Debug] SoundDump=1: the first minute of the mix goes to sherman_mix.wav (for checking)
static void DumpMix(const float* mix, int frames, int rate, const Speakers& sp) {
    static int enabled = -1; static plat::File* f = nullptr; static DWORD written = 0;
    if (enabled < 0) {
        enabled = plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "SoundDump", 0);
        uint32_t err = 0;
        if (enabled) f = plat::FileOpen(GameDir() + "sherman_mix.wav", 2, 1, plat::CreateAlways, 0, err);
        if (f) { uint8_t hdr[44] = {}; uint32_t w; plat::FileWrite(f, hdr, 44, w); }
    }
    if (!enabled || !f) return;
    std::vector<int16_t> pcm(frames * 2);                 // (the front pair)
    for (int i = 0; i < frames; i++) { pcm[i * 2] = (int16_t)(Clip(mix[i * sp.nch + sp.fl]) * 32767.0f); pcm[i * 2 + 1] = (int16_t)(Clip(mix[i * sp.nch + sp.fr]) * 32767.0f); }
    uint32_t w; plat::FileWrite(f, pcm.data(), (uint32_t)pcm.size() * 2, w); written += w;
    if (written >= (DWORD)rate * 4 * 60) {
        struct { char riff[4]; DWORD size; char wave[4], fmt[4]; DWORD fsz; WORD tag, ch; DWORD rate, bps; WORD ba, bits; char data[4]; DWORD dsz; } h =
            { { 'R','I','F','F' }, 36 + written, { 'W','A','V','E' }, { 'f','m','t',' ' }, 16, 1, 2, (DWORD)rate, (DWORD)rate * 4, 4, 16, { 'd','a','t','a' }, written };
        uint64_t pos; plat::FileSeek(f, 0, 0, pos); plat::FileWrite(f, &h, 44, w);
        plat::FileClose(f); f = nullptr; Log("sound: one minute of the mix written to sherman_mix.wav");
    }
}

// ------------------------------------------------------------------ the DirectSound object
struct DirectSound : IDirectSound {
    std::atomic<LONG> refs{ 1 };
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (IsEqualGUID(riid, kIID_IUnknown) || IsEqualGUID(riid, kIID_DS)) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override { LONG r = --refs; if (!r) delete this; return r; }
    STDMETHODIMP CreateSoundBuffer(LPCDSBUFFERDESC desc, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN) override {
        DS_TRACE("CreateSoundBuffer");
        if (!desc || !out || desc->dwSize < sizeof(DSBUFFERDESC1)) return DSERR_INVALIDPARAM;
        *out = nullptr;
        auto b = new SoundBuffer();
        b->flags = desc->dwFlags;
        if (desc->dwFlags & DSBCAPS_PRIMARYBUFFER) {
            b->primary = true;
            b->fmt = { WAVE_FORMAT_PCM, 2, 22050, 22050 * 4, 4, 16, 0 };
            if (desc->dwFlags & DSBCAPS_CTRL3D) DS_TRACE("primary buffer with 3D listener");
        } else {
            const WAVEFORMATEX* f = desc->lpwfxFormat;
            if (!f || f->wFormatTag != WAVE_FORMAT_PCM || (f->wBitsPerSample != 8 && f->wBitsPerSample != 16) ||
                f->nChannels < 1 || f->nChannels > 2 || !f->nSamplesPerSec || desc->dwBufferBytes < 4 || desc->dwBufferBytes > 0x0FFFFFFF) {
                LogOnce("ds-badformat", "sound: the game asked for a buffer format Sherman does not mix");
                delete b; return DSERR_BADFORMAT;
            }
            b->fmt = *f; b->fmt.cbSize = 0;
            b->fmt.nBlockAlign = (WORD)(f->nChannels * f->wBitsPerSample / 8);
            b->bytes = desc->dwBufferBytes - desc->dwBufferBytes % b->fmt.nBlockAlign;
            b->frames = b->bytes / b->fmt.nBlockAlign;
            b->data = std::make_shared<std::vector<uint8_t>>(b->bytes, f->wBitsPerSample == 8 ? 0x80 : 0);
            b->id = ++s_bufIds;
            if (s_slog) SL("#%u: created, %lu bytes, %lu Hz %u-bit %s%s%s (flags 0x%lx)", b->id, (unsigned long)b->bytes, (unsigned long)f->nSamplesPerSec, f->wBitsPerSample,
                           f->nChannels == 1 ? "mono" : "stereo", (desc->dwFlags & DSBCAPS_CTRL3D) ? ", 3D" : "", (desc->dwFlags & 0x100 /* DSBCAPS_CTRLPOSITIONNOTIFY */) ? ", notifications" : "",
                           (unsigned long)desc->dwFlags);
            MixGuard g; s_buffers.push_back(b);
        }
        *out = b;
        return DS_OK;
    }
    STDMETHODIMP GetCaps(LPDSCAPS c) override {
        DS_TRACE("GetCaps");
        if (!c || c->dwSize < sizeof(DSCAPS)) return DSERR_INVALIDPARAM;
        DWORD sz = c->dwSize; memset(c, 0, sz); c->dwSize = sz;
        c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT |
                     DSCAPS_CONTINUOUSRATE | DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
        c->dwMinSecondarySampleRate = DSBFREQUENCY_MIN; c->dwMaxSecondarySampleRate = DSBFREQUENCY_MAX;
        c->dwPrimaryBuffers = 1;
        return DS_OK;
    }
    STDMETHODIMP DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER orig, LPDIRECTSOUNDBUFFER* out) override {
        DS_TRACE("DuplicateSoundBuffer");
        if (!orig || !out) return DSERR_INVALIDPARAM;
        auto o = static_cast<SoundBuffer*>(orig);
        if (o->primary) return DSERR_INVALIDCALL;
        auto b = new SoundBuffer();
        b->flags = o->flags; b->fmt = o->fmt; b->data = o->data; b->bytes = o->bytes; b->frames = o->frames; b->rumble = o->rumble;
        b->id = ++s_bufIds; b->dupOf = o->id; b->name = o->name;
        if (s_slog) SL("#%u %s: duplicate of #%u", b->id, b->Name(), o->id);
        { MixGuard g; b->volume = o->volume; b->pan = o->pan; b->freq = o->freq; b->p3d = o->p3d; s_buffers.push_back(b); }
        *out = b;
        return DS_OK;
    }
    STDMETHODIMP SetCooperativeLevel(HWND, DWORD) override { DS_TRACE("SetCooperativeLevel"); return DS_OK; }
    STDMETHODIMP Compact() override { return DS_OK; }
    STDMETHODIMP GetSpeakerConfig(LPDWORD c) override { if (!c) return DSERR_INVALIDPARAM; *c = DSSPEAKER_STEREO; return DS_OK; }
    STDMETHODIMP SetSpeakerConfig(DWORD) override { return DS_OK; }
    STDMETHODIMP Initialize(LPCGUID) override { return DSERR_ALREADYINITIALIZED; }
};

// ------------------------------------------------------------------ sounds for the controller's rumble
// The game's own gunshots, explosions, wounds and footsteps in water (by their file names, as the
// game reads them: wavefile.cpp) are known again by their first 256 bytes when the game puts them
// in a sound buffer; Play then tells gamepad.cpp what it is and how far away.
int SoundRumbleKind(const char* name) {
    std::string n = name ? name : "";
    size_t sl = n.find_last_of("\\/"); if (sl != std::string::npos) n = n.substr(sl + 1);
    for (auto& c : n) c = (char)toupper((unsigned char)c);
    auto has = [&](const char* t) { return n.find(t) != std::string::npos; };
    auto starts = [&](const char* t) { return n.compare(0, strlen(t), t) == 0; };
    if (starts("C_SB") || starts("C_LG") || starts("C_PS") || starts("C_SH"))     // weapons firing (not their magazines, shells, raising and lowering)
        return has("MAG") || has("SHL") || has("UPDN") || has("PUMP") ? 0 : 1;
    if (starts("C_GRFRAG") || starts("C_GRFLSH") || starts("C_EX") || starts("BOMB")) return 2;   // explosions
    if (starts("C_WM") || starts("C_WF")) return 3;                                        // wounded
    if (starts("F_GWWAT") || starts("F_GWPUD") || starts("F_GRPUD") || starts("F_INWAT") || starts("F_OUTWAT")) return 4;   // water underfoot
    return 0;
}
static std::mutex s_kindMx;
static std::map<uint64_t, int> s_kinds;                  // first 256 bytes -> kind (0: more than one kind)
static uint64_t Fnv(const void* p, long n) {
    const uint8_t* b = (const uint8_t*)p; uint64_t h = 1469598103934665603ull;
    for (long i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
void SoundNoteSamples(const void* p, long n, int kind) {
    const uint8_t* b = (const uint8_t*)p;
    bool flat = true;
    for (int i = 1; i < 256 && flat; i++) if (b[i] != b[0]) flat = false;
    if (flat) return;                                     // (silence: says nothing)
    uint64_t h = Fnv(p, 256);
    std::lock_guard<std::mutex> l(s_kindMx);
    auto it = s_kinds.find(h);
    if (it == s_kinds.end()) s_kinds[h] = kind; else if (it->second != kind) it->second = 0;
}
int SoundKindOf(const void* p, long n) {
    if (n < 256) return 0;
    uint64_t h = Fnv(p, 256);
    std::lock_guard<std::mutex> l(s_kindMx);
    auto it = s_kinds.find(h);
    return it == s_kinds.end() ? 0 : it->second;
}

// ------------------------------------------------------------------ entry points
static HRESULT WINAPI Sh_DirectSoundCreate(LPCGUID, LPDIRECTSOUND* out, LPUNKNOWN) {
    if (!out) return DSERR_INVALIDPARAM;
    SoundLogStart();
    StartOutput();
    *out = new DirectSound();
    Log("sound: DirectSound object created (Sherman's own)");
    return DS_OK;
}
static HRESULT WINAPI Sh_DirectSoundEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) {
    if (!cb) return DSERR_INVALIDPARAM;
    if (cb(nullptr, "Primary Sound Driver", "", ctx)) cb((LPGUID)&kGUID_ShermanSound, "Sherman sound", "sherman", ctx);
    return DS_OK;
}
static HRESULT WINAPI Sh_DirectSoundCaptureCreate(LPCGUID, void** out, LPUNKNOWN) {
    if (!out) return DSERR_INVALIDPARAM;
    StartOutput();
    *out = static_cast<IDirectSoundCapture*>(new DirectSoundCapture());
    LogOnce("ds-capture", "sound: capture device created (records silence: voice chat sends nothing)");
    return DS_OK;
}
static HRESULT WINAPI Sh_DirectSoundCaptureEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) {
    if (!cb) return DSERR_INVALIDPARAM;
    if (cb(nullptr, "Primary Sound Capture Driver", "", ctx)) cb((LPGUID)&kGUID_ShermanSound, "Sherman capture (silent)", "sherman", ctx);
    return DS_OK;
}

void RegisterSoundOverrides() {
    AddOverride("DSOUND.dll", "DirectSoundCreate", (void*)Sh_DirectSoundCreate);
    AddOverride("DSOUND.dll", "DirectSoundEnumerateA", (void*)Sh_DirectSoundEnumerateA);
    AddOverride("DSOUND.dll", "DirectSoundCaptureCreate", (void*)Sh_DirectSoundCaptureCreate);
    AddOverride("DSOUND.dll", "DirectSoundCaptureEnumerateA", (void*)Sh_DirectSoundCaptureEnumerateA);
}
