// Sherman - the game's wave-file (RIFF) reading and writing, on Sherman's file layer.
//
// The game uses the Windows multimedia file functions (mmioOpenA, mmioRead, mmioWrite,
// mmioDescend, mmioAscend, mmioCreateChunk, mmioClose) to read its sounds and to write
// recordings. Sherman answers them itself, with the same results:
//   mmioOpenA      MMIO_EXIST (does the file exist), MMIO_DELETE, MMIO_GETTEMP (a new, unique
//                  temporary file name, written back into the name), and opening for reading,
//                  writing or both (MMIO_CREATE makes or empties the file); buffering requests
//                  (MMIO_ALLOCBUF) need nothing here
//   mmioDescend    into the next chunk, or the next with a given id (MMIO_FINDCHUNK), or the
//                  next RIFF/LIST with a given form type; within the parent chunk if given
//   mmioAscend     out of a chunk; a chunk written since mmioCreateChunk gets its real size
//                  (and a pad byte if the size is odd, as Windows does)
//   mmioCreateChunk  a chunk header (RIFF and LIST with their form type)
#include "common.h"
#include "winabi_mm.h"
#include "platform.h"
#include <mutex>
#include <set>
#include <atomic>
#include <chrono>
#include <random>

void AddOverride(const char* dll, const char* func, void* fn);

struct WaveFile { plat::File* f; bool canWrite; int rumble = 0; std::string name; };
static std::mutex s_mx;
static std::set<WaveFile*> s_open;

static WaveFile* Get(HMMIO h) {
    std::lock_guard<std::mutex> l(s_mx);
    return s_open.count((WaveFile*)h) ? (WaveFile*)h : nullptr;
}
static int64_t Pos(WaveFile* w) { uint64_t p = 0; return plat::FileSeek(w->f, 0, 1, p) ? (int64_t)p : -1; }
static bool SeekTo(WaveFile* w, int64_t at) { uint64_t p = 0; return at >= 0 && plat::FileSeek(w->f, at, 0, p); }
static LONG ReadN(WaveFile* w, void* buf, LONG n) {
    uint32_t got = 0;
    if (n < 0 || !plat::FileRead(w->f, buf, (uint32_t)n, got)) return -1;
    return (LONG)got;
}
static LONG WriteN(WaveFile* w, const void* buf, LONG n) {
    uint32_t put = 0;
    if (n < 0 || !w->canWrite || !plat::FileWrite(w->f, buf, (uint32_t)n, put)) return -1;
    return (LONG)put;
}

// MMIO_GETTEMP: a new temporary file, its name written back into the caller's buffer (at least 128
// characters, as Windows asks). The game swaps sounds it is not playing out to such files and back in
// later, each to its own file; the name the game passes ("RSE") is only the start of the name.
// Every name is new (the file is made here, so no two can be the same); the game deletes each one
// when it is done with it, and any still left are deleted when the game ends. Files left by an
// earlier session that did not end normally are deleted once they are a day old.
bool SoundLogOn(); void SoundLogF(const char* fmt, ...);
static std::mutex s_tmpMx;
static std::set<std::string> s_tmpFiles;        // (lower case)
static std::string Low(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }
static void TempForget(const std::string& path) { std::lock_guard<std::mutex> l(s_tmpMx); s_tmpFiles.erase(Low(path)); }
static void TempOldClean(const std::string& dir) {
    uint64_t now = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    now = (now + 11644473600ull) * 10000000ull;
    const uint64_t day = 24ull * 3600 * 10000000ull;
    plat::FindEntry e; uint32_t err = 0;
    std::vector<std::string> old;
    if (plat::Find* f = plat::FindFirst(dir + "Sherman-snd-*.tmp", e, err)) {
        do { if (!e.dir && e.written && e.written + day < now) old.push_back(dir + e.name); } while (plat::FindNext(f, e, err));
        plat::FindClose(f);
    }
    for (auto& o : old) { uint32_t er = 0; plat::Remove(o, er); }
    if (!old.empty()) Log("wave files: deleted %d sound swap files left by an earlier session", (int)old.size());
}
static MMRESULT TempName(LPSTR name) {
    static std::atomic<uint32_t> s_next{ 0 };
    static uint32_t s_session = 0;
    static std::string s_dir;
    {
        std::lock_guard<std::mutex> l(s_tmpMx);
        if (s_dir.empty()) {
            s_dir = plat::TempFolder();
            std::random_device rd;
            s_session = rd() ^ (plat::TickCount() * 2654435761u);
            TempOldClean(s_dir);
        }
    }
    std::string pre;                                   // the letters asked for (after any "X:" drive)
    const char* p = name;
    if (p[0] && p[1] == ':') p += 2;
    for (; *p && pre.size() < 8; p++)
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) pre += *p;
    for (int tries = 0; tries < 1000; tries++) {
        char tail[64];
        snprintf(tail, sizeof tail, "%08X-%u.tmp", s_session, (unsigned)++s_next);
        std::string path = s_dir + "Sherman-snd-" + (pre.empty() ? std::string() : pre + "-") + tail;
        if (path.size() >= 128) { LogOnce("mmio-tempname", "wave files: the temporary folder's name is too long for a sound swap file (%s)", s_dir.c_str()); return MMIOERR_FILENOTFOUND; }
        uint32_t err = 0;
        plat::File* f = plat::FileOpen(path, 3, 0, plat::CreateNew, 0, err);
        if (!f) { if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) continue; break; }
        plat::FileClose(f);
        strcpy(name, path.c_str());
        { std::lock_guard<std::mutex> l(s_tmpMx); s_tmpFiles.insert(Low(path)); }
        LogOnce("mmio-gettemp", "wave files: the game swaps sounds out to temporary files (%s)", path.c_str());
        return 0;
    }
    LogOnce("mmio-tempfail", "wave files: could not make a sound swap file in %s", s_dir.c_str());
    return MMIOERR_FILENOTFOUND;
}
// when the game ends: the swap files it did not delete
void WaveTempCleanup() {
    std::set<std::string> left;
    { std::lock_guard<std::mutex> l(s_tmpMx); left.swap(s_tmpFiles); }
    for (auto& f : left) { uint32_t e = 0; plat::Remove(f, e); }
}

static HMMIO WINAPI Api_mmioOpenA(LPSTR name, LPMMIOINFO info, DWORD flags) {
    if (info) {
        info->wErrorRet = 0;
        if (info->fccIOProc || info->pIOProc || info->pchBuffer) {
            LogOnce("mmio-custom", "wave files: a custom or memory file was asked for (not supported)");
            info->wErrorRet = MMIOERR_INVALIDFILE;
            return nullptr;
        }
    }
    if (!name) { if (info) info->wErrorRet = MMIOERR_INVALIDFILE; return nullptr; }
    std::string OverlayRead(const std::string& path); std::string OverlayWrite(const std::string& path, bool copyFirst);
    bool OverlayRemove(const std::string& path, uint32_t& err);
    std::string ReadPath(const std::string& path);
    if (flags & MMIO_GETTEMP) {
        MMRESULT r = TempName(name);
        if (SoundLogOn()) SoundLogF("mmio: temporary file %s for \"%s\"", r ? "FAILED" : name, r ? name : "");
        return (HMMIO)(uintptr_t)r;
    }
    if (flags & MMIO_EXIST) return (HMMIO)(uintptr_t)(plat::Exists(ReadPath(name)) ? TRUE : FALSE);
    if (flags & MMIO_DELETE) {
        uint32_t err = 0;
        TempForget(plat::FullPath(name));
        if (SoundLogOn()) SoundLogF("mmio: delete %s", name);
        return (HMMIO)(uintptr_t)((g_missionPack ? OverlayRemove(name, err) : plat::Remove(name, err)) ? TRUE : MMIOERR_FILENOTFOUND);
    }
    if (flags & MMIO_PARSE) {             // (the full path written back into name)
        std::string full = plat::FullPath(name);
        if (full.size() >= 128) { if (info) info->wErrorRet = MMIOERR_OUTOFMEMORY; return nullptr; }
        strcpy(name, full.c_str());
        return (HMMIO)(uintptr_t)TRUE;
    }
    int rw = flags & (MMIO_READ | MMIO_WRITE | MMIO_READWRITE);
    int access = rw == MMIO_WRITE ? 2 : rw == MMIO_READWRITE ? 3 : 1;
    plat::OpenMode mode = (flags & MMIO_CREATE) ? plat::CreateAlways : plat::OpenExisting;
    uint32_t err = 0;
    std::string path = name;
    if ((access & 2) || mode == plat::CreateAlways) { if (g_missionPack) path = OverlayWrite(path, mode == plat::OpenExisting); }
    else path = ReadPath(path);
    plat::File* f = plat::FileOpen(path, access, 1 /* others may read */, mode, 0, err);
    if (!f) {
        if (info) info->wErrorRet = (mode == plat::OpenExisting) ? MMIOERR_FILENOTFOUND : MMIOERR_CANNOTOPEN;
        return nullptr;
    }
    if (access != 1) LogOnce("mmio-write", "wave files: the game writes %s", name);
    if (SoundLogOn()) SoundLogF("mmio: open %s for %s", name, access == 1 ? "reading" : "writing");
    WaveFile* w = new WaveFile{ f, access != 1 };
    w->name = name;
    int SoundRumbleKind(const char* name);
    w->rumble = access == 1 ? SoundRumbleKind(name) : 0;
    { std::lock_guard<std::mutex> l(s_mx); s_open.insert(w); }
    return (HMMIO)w;
}

static MMRESULT WINAPI Api_mmioClose(HMMIO h, UINT) {
    WaveFile* w = Get(h);
    if (!w) return MMSYSERR_INVALHANDLE;
    { std::lock_guard<std::mutex> l(s_mx); s_open.erase(w); }
    plat::FileClose(w->f);
    delete w;
    return 0;
}

static LONG WINAPI Api_mmioRead(HMMIO h, HPSTR buf, LONG n) {
    WaveFile* w = Get(h);
    LONG got = w ? ReadN(w, buf, n) : -1;
    // the sound's first samples, to know it again when the game puts it in a sound buffer
    void SoundNoteSamples(const void* p, long n, int kind);
    if (w && w->rumble && got >= 256) SoundNoteSamples(buf, got, w->rumble);
    void SoundNoteName(const void* p, long n, const char* file);     // ([Debug] SoundLog=1: which file a buffer's sound came from)
    if (w && !w->canWrite && got >= 64 && w->name.find("Sherman-snd-") == std::string::npos) SoundNoteName(buf, got, w->name.c_str());   // (a swapped-out sound keeps its own name)
    return got;
}
static LONG WINAPI Api_mmioWrite(HMMIO h, const char* buf, LONG n) {
    WaveFile* w = Get(h);
    return w ? WriteN(w, buf, n) : -1;
}

static MMRESULT WINAPI Api_mmioDescend(HMMIO h, LPMMCKINFO ck, const MMCKINFO* parent, UINT flags) {
    WaveFile* w = Get(h);
    if (!w || !ck) return MMSYSERR_INVALPARAM;
    int64_t pos = Pos(w), start = pos;
    int64_t end = parent ? (int64_t)parent->dwDataOffset + parent->cksize : -1;
    FOURCC wantId = 0, wantType = 0;
    if (flags & MMIO_FINDCHUNK) wantId = ck->ckid;
    if (flags & MMIO_FINDRIFF) { wantId = FOURCC_RIFF; wantType = ck->fccType; }
    if (flags & MMIO_FINDLIST) { wantId = FOURCC_LIST; wantType = ck->fccType; }
    for (;;) {
        DWORD hdr[3] = {};
        if (end >= 0 && pos + 8 > end) { SeekTo(w, start); return MMIOERR_CHUNKNOTFOUND; }
        if (!SeekTo(w, pos) || ReadN(w, hdr, 8) != 8) { SeekTo(w, start); return MMIOERR_CHUNKNOTFOUND; }
        bool group = hdr[0] == FOURCC_RIFF || hdr[0] == FOURCC_LIST;
        if (group && ReadN(w, &hdr[2], 4) != 4) { SeekTo(w, start); return MMIOERR_CHUNKNOTFOUND; }
        DWORD dataOffset = (DWORD)(pos + 8);
        if ((!wantId || hdr[0] == wantId) && (!wantType || (group && hdr[2] == wantType))) {
            ck->ckid = hdr[0]; ck->cksize = hdr[1]; ck->dwDataOffset = dataOffset; ck->dwFlags = 0;
            if (group) { ck->fccType = hdr[2]; SeekTo(w, (int64_t)dataOffset + 4); }   // after the form type
            else { ck->fccType = 0; SeekTo(w, dataOffset); }
            return 0;
        }
        pos = (int64_t)dataOffset + ((hdr[1] + 1) & ~1u);           // the next chunk (sizes are even-padded)
    }
}

static MMRESULT WINAPI Api_mmioAscend(HMMIO h, LPMMCKINFO ck, UINT) {
    WaveFile* w = Get(h);
    if (!w || !ck) return MMSYSERR_INVALPARAM;
    if (ck->dwFlags & MMIO_DIRTY) {
        // a chunk written since mmioCreateChunk: its size is how far the writing got
        int64_t pos = Pos(w);
        if (pos < 0) return MMIOERR_CANNOTSEEK;
        DWORD size = (DWORD)(pos - ck->dwDataOffset);
        if (size != ck->cksize) {
            ck->cksize = size;
            if (!SeekTo(w, (int64_t)ck->dwDataOffset - 4) || WriteN(w, &size, 4) != 4) return MMIOERR_CANNOTWRITE;
        }
        if (size & 1) {                                   // pad byte after an odd-sized chunk
            BYTE zero = 0;
            if (!SeekTo(w, (int64_t)ck->dwDataOffset + size) || WriteN(w, &zero, 1) != 1) return MMIOERR_CANNOTWRITE;
        }
        ck->dwFlags &= ~MMIO_DIRTY;
    }
    if (!SeekTo(w, (int64_t)ck->dwDataOffset + ((ck->cksize + 1) & ~1u))) return MMIOERR_CANNOTSEEK;
    return 0;
}

static MMRESULT WINAPI Api_mmioCreateChunk(HMMIO h, LPMMCKINFO ck, UINT flags) {
    WaveFile* w = Get(h);
    if (!w || !ck) return MMSYSERR_INVALPARAM;
    int64_t pos = Pos(w);
    if (pos < 0) return MMIOERR_CANNOTSEEK;
    if (flags & MMIO_CREATERIFF) ck->ckid = FOURCC_RIFF;
    if (flags & MMIO_CREATELIST) ck->ckid = FOURCC_LIST;
    bool group = ck->ckid == FOURCC_RIFF || ck->ckid == FOURCC_LIST;
    DWORD hdr[3] = { ck->ckid, ck->cksize, ck->fccType };
    LONG n = group ? 12 : 8;
    ck->dwDataOffset = (DWORD)(pos + 8);                 // (a RIFF/LIST chunk's data starts with its form type)
    ck->dwFlags = MMIO_DIRTY;
    if (WriteN(w, hdr, n) != n) { SeekTo(w, pos); return MMIOERR_CANNOTWRITE; }
    return 0;
}

void RegisterWaveFileApi() {
    const char* mm = "WINMM.dll";
    AddOverride(mm, "mmioOpenA", (void*)Api_mmioOpenA);
    AddOverride(mm, "mmioClose", (void*)Api_mmioClose);
    AddOverride(mm, "mmioRead", (void*)Api_mmioRead);
    AddOverride(mm, "mmioWrite", (void*)Api_mmioWrite);
    AddOverride(mm, "mmioDescend", (void*)Api_mmioDescend);
    AddOverride(mm, "mmioAscend", (void*)Api_mmioAscend);
    AddOverride(mm, "mmioCreateChunk", (void*)Api_mmioCreateChunk);
}
