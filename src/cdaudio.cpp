// Sherman - built-in CD music.
//
// The game plays its soundtrack as CD audio tracks through MCI ("cdaudio": open, set time
// format, number of tracks, play track N with notify, stop, close). Sherman answers those
// commands itself and plays music\TrackNN.ogg / .mp3 / .flac / .wav from the game folder
// (track 1 on the CD is data, so the music starts at Track02). No CD drive, wincd.dll or
// wincd.ini is needed. All other MCI commands go to the real Windows multimedia library.
#include "common.h"
#include "platform.h"
#include <mutex>
#include "audio.h"
#include "winabi_mm.h"
#include <atomic>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY
#define DR_MP3_IMPLEMENTATION
#include "third_party/dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#include "third_party/dr_flac.h"
#include "third_party/stb_vorbis.c"

void AddOverride(const char* dll, const char* func, void* fn);
std::string GameDir();

static const MCIDEVICEID kCdId = 0x5348;          // the id handed to the game for "cdaudio"

// ------------------------------------------------------------------ decoders
struct Decoder {
    virtual ~Decoder() {}
    int channels = 2, rate = 44100;
    virtual size_t Read(int16_t* out, size_t frames) = 0;    // returns frames read, 0 at the end
};
struct OggDecoder : Decoder {
    stb_vorbis* v = nullptr;
    ~OggDecoder() { if (v) stb_vorbis_close(v); }
    bool Open(const std::string& p) {
        int err = 0; FILE* f = plat::StdioOpen(p, "rb"); v = f ? stb_vorbis_open_file(f, 1, &err, nullptr) : nullptr;   // (closed by it on failure too)
        if (!v) return false;
        stb_vorbis_info i = stb_vorbis_get_info(v); channels = i.channels; rate = i.sample_rate;
        return channels > 0;
    }
    size_t Read(int16_t* out, size_t frames) override {
        return (size_t)stb_vorbis_get_samples_short_interleaved(v, channels, out, (int)(frames * channels));
    }
};
struct Mp3Decoder : Decoder {
    drmp3 m; bool ok = false;
    ~Mp3Decoder() { if (ok) drmp3_uninit(&m); }
    bool Open(const std::string& p) {
        ok = drmp3_init_file(&m, p.c_str(), nullptr) != 0;
        if (ok) { channels = m.channels; rate = m.sampleRate; }
        return ok;
    }
    size_t Read(int16_t* out, size_t frames) override { return (size_t)drmp3_read_pcm_frames_s16(&m, frames, out); }
};
struct FlacDecoder : Decoder {
    drflac* f = nullptr;
    ~FlacDecoder() { if (f) drflac_close(f); }
    bool Open(const std::string& p) {
        f = drflac_open_file(p.c_str(), nullptr);
        if (f) { channels = f->channels; rate = f->sampleRate; }
        return f != nullptr;
    }
    size_t Read(int16_t* out, size_t frames) override { return (size_t)drflac_read_pcm_frames_s16(f, frames, out); }
};
struct WavDecoder : Decoder {      // plain 16-bit PCM .wav
    FILE* fp = nullptr; size_t left = 0;
    ~WavDecoder() { if (fp) fclose(fp); }
    bool Open(const std::string& p) {
        fp = plat::StdioOpen(p, "rb"); if (!fp) return false;
        char id[4]; uint32_t sz; uint16_t fmt = 0, bits = 0;
        if (fread(id, 1, 4, fp) != 4 || memcmp(id, "RIFF", 4)) return false;
        fseek(fp, 8, SEEK_SET);
        while (fread(id, 1, 4, fp) == 4 && fread(&sz, 4, 1, fp) == 1) {
            if (!memcmp(id, "fmt ", 4)) {
                uint16_t ch; uint32_t sr;
                fread(&fmt, 2, 1, fp); fread(&ch, 2, 1, fp); fread(&sr, 4, 1, fp);
                fseek(fp, 6, SEEK_CUR); fread(&bits, 2, 1, fp);
                channels = ch; rate = (int)sr;
                fseek(fp, (long)sz - 16, SEEK_CUR);
            } else if (!memcmp(id, "data", 4)) { left = sz / 2; break; }
            else fseek(fp, (long)sz, SEEK_CUR);
        }
        return fmt == 1 && bits == 16 && left > 0 && channels > 0;
    }
    size_t Read(int16_t* out, size_t frames) override {
        size_t want = frames * channels; if (want > left) want = left;
        size_t got = fread(out, 2, want, fp); left -= got;
        return got / channels;
    }
};

static std::string FindTrack(int n) {
    const char* exts[] = { ".ogg", ".mp3", ".flac", ".wav" };
    char name[32];
    for (int pad = 0; pad < 2; pad++)
        for (const char* e : exts) {
            snprintf(name, sizeof name, pad == 0 ? "Track%02d%s" : "Track%d%s", n, e);
            std::string p = GameDir() + "music\\" + name;
            if (plat::Exists(p)) return p;
        }
    return std::string();
}

static Decoder* OpenTrack(int n) {
    std::string p = FindTrack(n);
    if (p.empty()) return nullptr;
    std::string ext = p.substr(p.size() - 4);
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    Decoder* d = nullptr;
    if (ext == ".ogg") { auto* o = new OggDecoder; if (o->Open(p)) d = o; else delete o; }
    else if (ext == ".mp3") { auto* o = new Mp3Decoder; if (o->Open(p)) d = o; else delete o; }
    else if (ext == "flac") { auto* o = new FlacDecoder; if (o->Open(p)) d = o; else delete o; }
    else if (ext == ".wav") { auto* o = new WavDecoder; if (o->Open(p)) d = o; else delete o; }
    if (!d) Log("music: could not read %s", p.c_str());
    else if (d->channels > 2) { Log("music: %s has %d channels (only mono/stereo)", p.c_str(), d->channels); delete d; d = nullptr; }
    return d;
}

// ------------------------------------------------------------------ player
static std::recursive_mutex s_lock;
static plat::Thread* s_thread = nullptr;
static std::atomic<bool> s_stop{ false };
static std::atomic<bool> s_playing{ false };
static std::atomic<int> s_track{ 0 };
static HWND s_notifyWnd = nullptr;
static bool s_notify = false;
static DWORD s_timeFormat = MCI_FORMAT_MSF;

struct PlayArgs { Decoder* dec; HWND wnd; bool notify; };
static void PlayerThread(Decoder* dec, HWND notifyWnd, bool notify);
static uint32_t PlayerThreadProc(void* p) {
    PlayArgs a = *(PlayArgs*)p; delete (PlayArgs*)p;
    PlayerThread(a.dec, a.wnd, a.notify);
    return 0;
}
static void PlayerThread(Decoder* dec, HWND notifyWnd, bool notify) {
    // decoded a little ahead into Sherman's sound output (mixed with the game's sounds)
    bool finished = false;
    AudioStream* st = AudioStreamOpen(dec->rate, dec->channels);
    if (!st) Log("music: could not open the sound output");
    else {
        const size_t frames = (size_t)dec->rate / 10;              // 0.1 s at a time
        std::vector<int16_t> buf(frames * dec->channels);
        bool eof = false;
        while (!s_stop) {
            AudioStreamSetVolume(st, g_cfg.musicVolume / 100.0f);   // (follows the setting while playing)
            if (!eof && AudioStreamQueued(st) < 0.5) {
                size_t got = dec->Read(buf.data(), frames);
                if (got == 0) eof = true;
                else { AudioStreamWrite(st, buf.data(), got); continue; }
            }
            if (eof && AudioStreamQueued(st) <= 0.0001) { finished = true; break; }
            plat::SleepMs(20);
        }
        AudioStreamClose(st);
    }
    delete dec;
    s_playing = false;
    // tell the game the track has ended, as a CD drive would; the game then picks the next one
    if (finished && notify && notifyWnd) plat::WindowPost(notifyWnd, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, kCdId);
}

static void StopLocked(bool abortedNotify) {
    if (s_thread) {
        s_stop = true;
        plat::ThreadWait(s_thread, 5000);
        plat::ThreadClose(s_thread);
        s_thread = nullptr;
        s_stop = false;
    }
    if (abortedNotify && s_notify && s_notifyWnd) plat::WindowPost(s_notifyWnd, MM_MCINOTIFY, MCI_NOTIFY_ABORTED, kCdId);
    s_notify = false;
    s_playing = false;
}

static int TrackCount() {
    static int count = -1;
    if (count < 0) {
        count = 0;
        for (int n = 2; n <= 99; n++) if (!FindTrack(n).empty()) count = n;
        Log("music: %s", count ? "playing CD tracks from the music folder" : "no TrackNN files in the music folder");
    }
    return count;
}

// first track number in a time value of the current format
static int TrackFromTime(DWORD t) {
    if (s_timeFormat == MCI_FORMAT_TMSF) return MCI_TMSF_TRACK(t);
    return 0;
}

typedef MCIERROR (WINAPI *MciSendCommandFn)(MCIDEVICEID, UINT, DWORD_PTR, DWORD_PTR);
static MciSendCommandFn s_realMci = nullptr;

// The ADVANCED page switched the music on or off. Off stops the track at once (the game is
// told nothing, so it does not ask for another). On again: the game is told its track ended,
// so it starts the next one.
static HWND s_resumeWnd = nullptr;
void CDAudioSetEnabled(bool on) {
    std::lock_guard<std::recursive_mutex> guard(s_lock);
    if (!on) {
        if (s_playing) {
            s_resumeWnd = s_notify ? s_notifyWnd : nullptr;
            StopLocked(false);
            Log("music: switched off, track stopped");
        }
    } else if (s_resumeWnd) {
        plat::WindowPost(s_resumeWnd, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, kCdId);
        s_resumeWnd = nullptr;
        Log("music: switched on, the game is asked for its next track");
    }
}

// A mission's 3D view has started. The game stops the CD before a mission, except on the
// Retry Action path, where the debriefing's track would carry on into the mission.
// (done on a thread of its own, so the mission's first frames never wait for the sound output)
static uint32_t MissionStopThread(void*) {
    std::lock_guard<std::recursive_mutex> guard(s_lock);
    if (s_playing) { StopLocked(true); Log("music: mission started, track stopped"); }
    return 0;
}
void CDAudioMissionStarted() {
    if (!s_playing) return;
    uint32_t id; plat::Thread* t = plat::ThreadStart(MissionStopThread, nullptr, id);
    if (t) plat::ThreadClose(t);
}

static MCIERROR WINAPI Hook_mciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR parms) {
    if (!s_realMci) s_realMci = (MciSendCommandFn)plat::LibrarySymbol(plat::LibraryLoad("winmm.dll"), "mciSendCommandA");
    if (msg == MCI_OPEN && parms && g_cfg.cdMusic) {
        MCI_OPEN_PARMSA* p = (MCI_OPEN_PARMSA*)parms;
        bool cd = false;
        if (flags & MCI_OPEN_TYPE) {
            if (flags & MCI_OPEN_TYPE_ID) cd = LOWORD((DWORD_PTR)p->lpstrDeviceType) == MCI_DEVTYPE_CD_AUDIO;
            else cd = p->lpstrDeviceType && _stricmp(p->lpstrDeviceType, "cdaudio") == 0;
        }
        if (cd) {
            TrackCount();
            p->wDeviceID = kCdId;
            return 0;
        }
    }
    if (id != kCdId || !g_cfg.cdMusic) return s_realMci ? s_realMci(id, msg, flags, parms) : MCIERR_DEVICE_NOT_INSTALLED;

    std::lock_guard<std::recursive_mutex> guard(s_lock);
    if (g_cfg.logLevel >= 2 && msg != MCI_STATUS && msg != MCI_SET) Log("music: MCI command 0x%x flags 0x%lx%s", msg, (unsigned long)flags, s_playing ? " (playing)" : "");
    switch (msg) {
    case MCI_SET:
        if ((flags & MCI_SET_TIME_FORMAT) && parms) s_timeFormat = ((MCI_SET_PARMS*)parms)->dwTimeFormat;
        return 0;
    case MCI_STATUS: {
        if (!parms) return MCIERR_NULL_PARAMETER_BLOCK;
        MCI_STATUS_PARMS* p = (MCI_STATUS_PARMS*)parms;
        switch (p->dwItem) {
        case MCI_STATUS_NUMBER_OF_TRACKS: p->dwReturn = TrackCount(); break;
        case MCI_STATUS_MODE: p->dwReturn = s_playing ? MCI_MODE_PLAY : MCI_MODE_STOP; break;
        case MCI_STATUS_MEDIA_PRESENT: p->dwReturn = TrackCount() > 0; break;
        case MCI_STATUS_READY: p->dwReturn = TRUE; break;
        case MCI_STATUS_CURRENT_TRACK: p->dwReturn = s_track; break;
        case MCI_STATUS_TIME_FORMAT: p->dwReturn = s_timeFormat; break;
        case MCI_STATUS_POSITION: p->dwReturn = s_timeFormat == MCI_FORMAT_TMSF ? MCI_MAKE_TMSF(s_track, 0, 0, 0) : 0; break;
        case MCI_STATUS_LENGTH: p->dwReturn = 0; break;
        default: p->dwReturn = 0; break;
        }
        return 0;
    }
    case MCI_PLAY: {
        MCI_PLAY_PARMS* p = (MCI_PLAY_PARMS*)parms;
        int track = (flags & MCI_FROM) && p ? TrackFromTime(p->dwFrom) : 2;
        if (track < 1) track = 2;
        StopLocked(s_notify);             // a new play supersedes the last one
        Decoder* d = OpenTrack(track);
        if (!d) { Log("music: no file for CD track %d", track); return 0; }
        s_track = track;
        s_notify = (flags & MCI_NOTIFY) != 0;
        s_notifyWnd = s_notify && p ? (HWND)p->dwCallback : nullptr;
        s_playing = true;
        uint32_t tid; s_thread = plat::ThreadStart(PlayerThreadProc, new PlayArgs{ d, s_notifyWnd, s_notify }, tid);
        if (g_cfg.logLevel >= 1) Log("music: playing CD track %d", track);
        return 0;
    }
    case MCI_STOP: case MCI_PAUSE:
        StopLocked(true);
        return 0;
    case MCI_CLOSE:
        StopLocked(false);
        return 0;
    default:
        return 0;
    }
}

void RegisterCDAudioOverrides() {
    // (games patched by the old CD-music mod import it from "wincd.dll": the game image reader
    // turns that back into WINMM.dll, so the mod itself is never used)
    AddOverride("WINMM.dll", "mciSendCommandA", (void*)Hook_mciSendCommandA);
}
