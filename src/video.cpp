// Sherman - built-in video player (replaces RAD's SMACKW32.DLL).
//
// The game plays its three films (data\video\intro.smk, splash.smk, EndSplsh.smk) through nine
// Smacker functions: open, wait, to-buffer, do-frame, to-buffer-rect, next-frame, volume/pan,
// use-DirectSound and close. Sherman answers them itself:
//   - a replacement film with the same name next to the .smk (intro.mp4, .mkv, .webm or .mov)
//     is played instead, decoded by FFmpeg (LGPL 2.1, avcodec/avformat/avutil/swscale/
//     swresample DLLs beside Sherman.exe, loaded when first needed), and shown at the full
//     output resolution;
//   - otherwise the .smk is decoded with libsmacker (LGPL 2.1, src/third_party/libsmacker).
// Sound goes to Sherman's own sound output; the game's DirectSound object is not needed.
#include "common.h"
#include "platform.h"
#include <algorithm>
#include "renderer.h"
#include "audio.h"
#include "winabi_mm.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <set>
#include <vector>
#include <cstddef>
extern "C" {
#include "third_party/libsmacker/smacker.h"
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

void AddOverride(const char* dll, const char* func, void* fn);

// ------------------------------------------------------------------ the game's view of a film
// Only these fields of RAD's Smack structure are read by the game: Width, Height, Frames and
// FrameNum (it stops after drawing frame Frames-1).
struct SmackHeader {
    uint32_t Version, Width, Height, Frames, MSPerFrame;
    uint8_t  unused1[0x374 - 0x14];
    uint32_t FrameNum;
    uint8_t  unused2[0x80];
};
static_assert(offsetof(SmackHeader, FrameNum) == 0x374, "Smack layout");

// ------------------------------------------------------------------ sound
struct WaveOut {                // (Sherman's own sound output; the name is historical)
    AudioStream* st = nullptr;
    int channels = 2;
    std::atomic<float> volume{ 1.0f };
    bool wo = false;            // open?
    bool Open(int rate, int ch) {
        channels = ch;
        st = AudioStreamOpen(rate, ch);
        if (!st) return false;
        AudioStreamPause(st, true);                   // starts with the picture
        wo = true;
        return true;
    }
    void Push(const int16_t* pcm, size_t frames) {
        if (!st || !frames) return;
        AudioStreamSetVolume(st, volume.load());
        AudioStreamWrite(st, pcm, frames);
    }
    double QueuedSeconds() { return AudioStreamQueued(st); }
    void Start() { if (st) AudioStreamPause(st, false); }
    void Close() { if (st) { AudioStreamClose(st); st = nullptr; } wo = false; }
};

// ------------------------------------------------------------------ FFmpeg (loaded on demand)
struct FF {
    bool tried = false, ok = false;
#define FFN(n) decltype(&::n) n = nullptr
    FFN(avformat_open_input); FFN(avformat_find_stream_info); FFN(av_find_best_stream); FFN(av_read_frame);
    FFN(avformat_close_input); FFN(av_seek_frame); FFN(avcodec_flush_buffers);
    FFN(avcodec_find_decoder); FFN(avcodec_alloc_context3); FFN(avcodec_parameters_to_context); FFN(avcodec_open2);
    FFN(avcodec_send_packet); FFN(avcodec_receive_frame); FFN(avcodec_free_context);
    FFN(av_packet_alloc); FFN(av_packet_free); FFN(av_packet_unref); FFN(av_frame_alloc); FFN(av_frame_free);
    FFN(av_frame_unref); FFN(av_channel_layout_default); FFN(av_channel_layout_uninit);
    FFN(sws_getCachedContext); FFN(sws_scale); FFN(sws_freeContext); FFN(sws_setColorspaceDetails); FFN(sws_getCoefficients);
    FFN(swr_alloc_set_opts2); FFN(swr_init); FFN(swr_convert); FFN(swr_free); FFN(swr_get_out_samples);
#undef FFN
    template <class T> bool Get(void* m, T& fn, const char* name) { fn = (T)plat::LibrarySymbol(m, name); return fn != nullptr; }
    std::mutex loadMx;                        // (the film-area scan loads it from its own thread)
    bool Load() {
        std::lock_guard<std::mutex> l(loadMx);
        if (tried) return ok;
        tried = true;
        std::string dir = GameDir();
        void* u = plat::LibraryLoad((dir + "avutil-59.dll").c_str()); void* sr = plat::LibraryLoad((dir + "swresample-5.dll").c_str());
        void* ss = plat::LibraryLoad((dir + "swscale-8.dll").c_str()); void* c = plat::LibraryLoad((dir + "avcodec-61.dll").c_str());
        void* f = plat::LibraryLoad((dir + "avformat-61.dll").c_str());
        if (!u || !sr || !ss || !c || !f) { Log("video: the FFmpeg DLLs are not beside Sherman.exe (replacement films cannot play)"); return false; }
        bool g = true;
#define G(m, n) g &= Get(m, n, #n)
        G(f, avformat_open_input); G(f, avformat_find_stream_info); G(f, av_find_best_stream); G(f, av_read_frame); G(f, avformat_close_input); G(f, av_seek_frame); G(c, avcodec_flush_buffers);
        G(c, avcodec_find_decoder); G(c, avcodec_alloc_context3); G(c, avcodec_parameters_to_context); G(c, avcodec_open2);
        G(c, avcodec_send_packet); G(c, avcodec_receive_frame); G(c, avcodec_free_context); G(c, av_packet_alloc); G(c, av_packet_free);
        G(c, av_packet_unref); G(u, av_frame_alloc); G(u, av_frame_free); G(u, av_frame_unref); G(u, av_channel_layout_default);
        G(u, av_channel_layout_uninit);
        G(ss, sws_getCachedContext); G(ss, sws_scale); G(ss, sws_freeContext); G(ss, sws_setColorspaceDetails); G(ss, sws_getCoefficients);
        G(sr, swr_alloc_set_opts2); G(sr, swr_init); G(sr, swr_convert); G(sr, swr_free); G(sr, swr_get_out_samples);
#undef G
        if (!g) { Log("video: the FFmpeg DLLs are incomplete or the wrong version"); return false; }
        Log("video: FFmpeg loaded");
        ok = true;
        return true;
    }
} s_ff;

struct Frame { LONGLONG pts = 0; int w = 0, h = 0; std::vector<uint32_t> px; };   // RGBA, w*h

// ------------------------------------------------------------------ a film
struct Film {
    SmackHeader hdr = {};                 // must stay first: the game holds a pointer to it
    bool mp4 = false;
    bool own = false;                     // a film of the game's own (Eagle Watch's .avi), not a replacement
    bool skip = false;                    // MOVIES: SKIP - an opening film ended at once
    std::string name;
    std::string original;                 // a replacement: the game's own film it plays in place of
    WaveOut audio;
    bool clockRunning = false; uint64_t t0 = 0;
    // where the game wants the picture (its locked surface)
    uint8_t* buf = nullptr; int pitch = 0, bufH = 0; DWORD bufFlags = 0;
    // .smk
    smk s = nullptr; unsigned long sw = 0, sh = 0; unsigned char yscale = 0; double usf = 66666;
    int aCh = 0, aBits = 0;
    // a replacement film (FFmpeg)
    int cropW = 0, cropH = 0;             // its picture size
    float box[4] = { 0, 0, 1, 1 };        // the picture inside its black bars (MOVIES FULL/STRETCH)
    bool boxKnown = false;
    std::string codecs;                   // for the log
    plat::Thread* thread = nullptr; std::atomic<bool> stop{ false }, eos{ false }, videoEos{ false };
    plat::Event* ready = nullptr;         // set when the first picture is decoded (or decoding failed)
    std::mutex mx; std::deque<Frame> frames;
    Frame cur; bool haveCur = false;
    std::atomic<bool> curNew{ false };

    double Now() {   // microseconds since the picture started
        return (double)(plat::Micros() - t0);
    }
    void StartClock() { if (clockRunning) return; clockRunning = true; t0 = plat::Micros(); audio.Start(); }
};

static std::mutex s_filmsMx;
static Film* s_active = nullptr;                   // the film on screen (for the full-resolution picture)

// .smk sound of the current frame
static void PushSmkAudio(Film* f) {
    if (!f->aCh || !f->audio.wo) return;
    const unsigned char* a = smk_get_audio(f->s, 0);
    unsigned long n = smk_get_audio_size(f->s, 0);
    if (!a || !n) return;
    if (f->aBits == 16) f->audio.Push((const int16_t*)a, n / 2 / f->aCh);
    else {
        std::vector<int16_t> c(n);
        for (unsigned long i = 0; i < n; i++) c[i] = (int16_t)((a[i] - 128) << 8);
        f->audio.Push(c.data(), n / f->aCh);
    }
}

// ------------------------------------------------------------------ replacement films (FFmpeg, own thread)
static std::string ToUtf8(const std::string& path) { return plat::NativePath(path); }   // (FFmpeg's file names)
// a Smacker film, opened through the platform layer (libsmacker reads it from the C library's FILE)
static smk SmkOpen(const std::string& path) {
    FILE* f = plat::StdioOpen(path, "rb");
    return f ? smk_open_filepointer(f, SMK_MODE_DISK) : nullptr;     // (it closes the file when done, or on failure)
}

struct FfDecoder {
    AVFormatContext* fmt = nullptr;
    AVCodecContext* vc = nullptr, *ac = nullptr;
    int vs = -1, as = -1;
    SwsContext* sws = nullptr; SwrContext* swr = nullptr;
    AVPacket* pkt = nullptr; AVFrame* fr = nullptr;
    int outCh = 2;
    ~FfDecoder() {
        if (sws) s_ff.sws_freeContext(sws);
        if (swr) s_ff.swr_free(&swr);
        if (pkt) s_ff.av_packet_free(&pkt);
        if (fr) s_ff.av_frame_free(&fr);
        if (vc) s_ff.avcodec_free_context(&vc);
        if (ac) s_ff.avcodec_free_context(&ac);
        if (fmt) s_ff.avformat_close_input(&fmt);
    }
};

static AVCodecContext* OpenDecoder(AVStream* st) {
    const AVCodec* c = s_ff.avcodec_find_decoder(st->codecpar->codec_id);
    if (!c) return nullptr;
    AVCodecContext* x = s_ff.avcodec_alloc_context3(c);
    if (!x) return nullptr;
    s_ff.avcodec_parameters_to_context(x, st->codecpar);
    x->thread_count = 4;                         // (a 32-bit process: a few threads, not one per core)
    x->pkt_timebase = st->time_base;
    if (s_ff.avcodec_open2(x, c, nullptr) < 0) { s_ff.avcodec_free_context(&x); return nullptr; }
    return x;
}

static bool FfOpen(Film* f, FfDecoder& d) {
    if (!s_ff.Load()) return false;
    std::string u = ToUtf8(f->name);
    if (s_ff.avformat_open_input(&d.fmt, u.c_str(), nullptr, nullptr) < 0) { Log("video: %s could not be opened", f->name.c_str()); return false; }
    if (s_ff.avformat_find_stream_info(d.fmt, nullptr) < 0) { Log("video: %s: no stream information", f->name.c_str()); return false; }
    d.vs = s_ff.av_find_best_stream(d.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (d.vs < 0 || !(d.vc = OpenDecoder(d.fmt->streams[d.vs]))) { Log("video: %s: no picture this player can decode", f->name.c_str()); return false; }
    f->codecs = d.vc->codec->name;
    d.as = s_ff.av_find_best_stream(d.fmt, AVMEDIA_TYPE_AUDIO, -1, d.vs, nullptr, 0);
    if (d.as >= 0 && (d.ac = OpenDecoder(d.fmt->streams[d.as]))) {
        d.outCh = d.ac->ch_layout.nb_channels >= 2 ? 2 : 1;
        AVChannelLayout out; s_ff.av_channel_layout_default(&out, d.outCh);
        if (s_ff.swr_alloc_set_opts2(&d.swr, &out, AV_SAMPLE_FMT_S16, d.ac->sample_rate,
                                     &d.ac->ch_layout, d.ac->sample_fmt, d.ac->sample_rate, 0, nullptr) >= 0 && s_ff.swr_init(d.swr) >= 0
            && f->audio.Open(d.ac->sample_rate, d.outCh)) {
            f->codecs += std::string(", ") + d.ac->codec->name;
        } else { if (d.swr) s_ff.swr_free(&d.swr); s_ff.avcodec_free_context(&d.ac); }
        s_ff.av_channel_layout_uninit(&out);
    } else if (d.ac) s_ff.avcodec_free_context(&d.ac);
    d.pkt = s_ff.av_packet_alloc(); d.fr = s_ff.av_frame_alloc();
    return d.pkt && d.fr;
}

// one decoded picture -> RGBA, queued (waits while the queue is full)
static void FfQueuePicture(Film* f, FfDecoder& d, int64_t& firstPts) {
    AVFrame* fr = d.fr;
    int w = fr->width, h = fr->height;
    if (w <= 0 || h <= 0) return;
    d.sws = s_ff.sws_getCachedContext(d.sws, w, h, (AVPixelFormat)fr->format, w, h, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!d.sws) return;
    {   // the film's own colour matrix and range (unmarked HD films are BT.709)
        int spc = fr->colorspace;
        if (spc == AVCOL_SPC_UNSPECIFIED) spc = h >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_BT470BG;
        const int* coef = s_ff.sws_getCoefficients(spc);
        s_ff.sws_setColorspaceDetails(d.sws, coef, fr->color_range == AVCOL_RANGE_JPEG, coef, 1, 0, 1 << 16, 1 << 16);
    }
    Frame out;
    out.px.resize((size_t)w * h);
    uint8_t* dst[4] = { (uint8_t*)out.px.data(), nullptr, nullptr, nullptr };
    int dstStride[4] = { w * 4, 0, 0, 0 };
    s_ff.sws_scale(d.sws, fr->data, fr->linesize, 0, h, dst, dstStride);
    int64_t pts = fr->best_effort_timestamp;
    AVRational tb = d.fmt->streams[d.vs]->time_base;
    if (pts == AV_NOPTS_VALUE) pts = 0;
    if (firstPts == AV_NOPTS_VALUE) firstPts = pts;
    out.pts = (LONGLONG)((double)(pts - firstPts) * tb.num / tb.den * 1e7);   // 100 ns units
    out.w = w; out.h = h;
    for (;;) {
        { std::lock_guard<std::mutex> l(f->mx); if (f->frames.size() < 6 || f->stop) { if (!f->stop) f->frames.push_back(std::move(out)); break; } }
        plat::SleepMs(2);
    }
    if (f->ready) plat::EventSet(f->ready);
}

static void FfPushAudio(Film* f, FfDecoder& d) {
    AVFrame* fr = d.fr;
    int n = s_ff.swr_get_out_samples(d.swr, fr->nb_samples);
    if (n <= 0) return;
    std::vector<int16_t> pcm((size_t)n * d.outCh);
    uint8_t* out[1] = { (uint8_t*)pcm.data() };
    int got = s_ff.swr_convert(d.swr, out, n, (const uint8_t**)fr->extended_data, fr->nb_samples);
    if (got > 0) f->audio.Push(pcm.data(), (size_t)got);
}

static void FfDrain(Film* f, FfDecoder& d, AVCodecContext* c, bool video, int64_t& firstPts) {
    while (!f->stop && s_ff.avcodec_receive_frame(c, d.fr) >= 0) {
        if (video) FfQueuePicture(f, d, firstPts); else FfPushAudio(f, d);
        s_ff.av_frame_unref(d.fr);
    }
}

static uint32_t FfThread(void* p) {
    Film* f = (Film*)p;
    FfDecoder* d = new FfDecoder();
    if (!FfOpen(f, *d)) { delete d; f->eos = true; f->videoEos = true; plat::EventSet(f->ready); return 0; }
    int64_t firstPts = AV_NOPTS_VALUE;
    while (!f->stop) {
        // (the picture queue holds a few frames: reading waits while it is full)
        if (s_ff.av_read_frame(d->fmt, d->pkt) < 0) break;
        if (d->pkt->stream_index == d->vs) {
            if (s_ff.avcodec_send_packet(d->vc, d->pkt) >= 0) FfDrain(f, *d, d->vc, true, firstPts);
        } else if (d->ac && d->pkt->stream_index == d->as) {
            if (s_ff.avcodec_send_packet(d->ac, d->pkt) >= 0) FfDrain(f, *d, d->ac, false, firstPts);
        }
        s_ff.av_packet_unref(d->pkt);
    }
    if (!f->stop) {   // the end: what the decoders still hold
        s_ff.avcodec_send_packet(d->vc, nullptr); FfDrain(f, *d, d->vc, true, firstPts);
        if (d->ac) { s_ff.avcodec_send_packet(d->ac, nullptr); FfDrain(f, *d, d->ac, false, firstPts); }
    }
    f->videoEos = true; f->eos = true;
    plat::EventSet(f->ready);
    delete d;
    return 0;
}

// ------------------------------------------------------------------ where the picture is (black bars)
// MOVIES FULL and STRETCH show a film without the black bars built into its frames. Where the
// picture is in a film is worked out once (all the frames of an .smk; for other films, frames
// from twelve places through it, found by seeking) and kept in Sherman.ini [FilmAreas] with the
// file's size and date, so a film is shown at its final size from its first frame. Sherman
// looks at the game's films in the background as soon as it starts (the opening films are
// small and done long before they play); a film not looked at yet (a replacement just added)
// is looked at when it opens, before its first frame shows.
struct BoxAcc {
    int w = 0, h = 0; std::vector<int> rows, cols;
    void Init(int W_, int H_) { w = W_; h = H_; rows.assign(h, 0); cols.assign(w, 0); }
    bool Result(float out[4]) {
        int x0 = -1, x1 = -1, y0 = -1, y1 = -1;
        for (int i = 0; i < w; i++) if (cols[i] >= 4) { if (x0 < 0) x0 = i; x1 = i; }
        for (int j = 0; j < h; j++) if (rows[j] >= 4) { if (y0 < 0) y0 = j; y1 = j; }
        if (x0 < 0 || y0 < 0) return false;
        if ((x1 - x0 + 1) * (y1 - y0 + 1) < w * h / 10) return false;     // nearly nothing: keep the whole frame
        out[0] = x0 / (float)w; out[1] = y0 / (float)h; out[2] = (x1 + 1) / (float)w; out[3] = (y1 + 1) / (float)h;
        return true;
    }
};
static inline bool Lit(int r, int g, int b) { return r * 3 + g * 6 + b > 10 * 24; }   // brighter than near-black

static bool ScanSmk(const std::string& path, float box[4]) {
    smk s = SmkOpen(path);
    if (!s) return false;
    unsigned long frame = 0, count = 0, w = 0, h = 0; double usf = 0; unsigned char ys = 0;
    smk_info_all(s, &frame, &count, &usf);
    smk_info_video(s, &w, &h, &ys);
    smk_enable_all(s, 0); smk_enable_video(s, 1);
    BoxAcc acc; acc.Init((int)w, (int)h);
    if (w && h && smk_first(s) >= 0) {
        for (unsigned long n = 0; n < count; n++) {
            const unsigned char* pal = smk_get_palette(s), *px = smk_get_video(s);
            if (pal && px) {
                bool lit[256];
                for (int i = 0; i < 256; i++) lit[i] = Lit(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]);
                for (unsigned long y = 0; y < h; y++) {
                    const unsigned char* row = px + y * w;
                    int n2 = 0;
                    for (unsigned long x = 0; x < w; x++) if (lit[row[x]]) { acc.cols[x]++; n2++; }
                    acc.rows[y] += n2;
                }
            }
            if (n + 1 < count && smk_next(s) < 0) break;
        }
    }
    smk_close(s);
    return acc.Result(box);
}

static bool ScanFf(const std::string& path, float box[4]) {
    if (!s_ff.Load()) return false;
    AVFormatContext* fmt = nullptr; AVCodecContext* vc = nullptr; SwsContext* sws = nullptr;
    AVPacket* pkt = s_ff.av_packet_alloc(); AVFrame* fr = s_ff.av_frame_alloc();
    std::string u = ToUtf8(path);
    BoxAcc acc;
    bool ok = false;
    int vs = -1;
    if (pkt && fr && s_ff.avformat_open_input(&fmt, u.c_str(), nullptr, nullptr) >= 0 && s_ff.avformat_find_stream_info(fmt, nullptr) >= 0
        && (vs = s_ff.av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0)) >= 0 && (vc = OpenDecoder(fmt->streams[vs]))) {
        int64_t dur = fmt->duration;                            // AV_TIME_BASE units
        std::vector<uint32_t> px;
        const int kPlaces = 12;
        for (int k = 0; k < kPlaces; k++) {
            if (dur > 0) {
                int64_t t = (int64_t)(dur * ((k + 0.5) / kPlaces));
                if (s_ff.av_seek_frame(fmt, -1, t, AVSEEK_FLAG_BACKWARD) < 0) break;
                s_ff.avcodec_flush_buffers(vc);
            } else if (k > 0) break;                            // no length: the first picture only
            bool got = false;
            for (int n = 0; n < 400 && !got; n++) {
                if (s_ff.av_read_frame(fmt, pkt) < 0) break;
                if (pkt->stream_index == vs && s_ff.avcodec_send_packet(vc, pkt) >= 0 && s_ff.avcodec_receive_frame(vc, fr) >= 0) got = true;
                s_ff.av_packet_unref(pkt);
            }
            if (!got) { s_ff.avcodec_send_packet(vc, nullptr); got = s_ff.avcodec_receive_frame(vc, fr) >= 0; }
            if (!got) continue;
            int w = fr->width, h = fr->height;
            if (w <= 0 || h <= 0) { s_ff.av_frame_unref(fr); continue; }
            if (acc.w == 0) acc.Init(w, h);
            if (acc.w != w || acc.h != h) { s_ff.av_frame_unref(fr); continue; }
            sws = s_ff.sws_getCachedContext(sws, w, h, (AVPixelFormat)fr->format, w, h, AV_PIX_FMT_RGBA, SWS_POINT, nullptr, nullptr, nullptr);
            if (sws) {
                px.resize((size_t)w * h);
                uint8_t* dst[4] = { (uint8_t*)px.data(), nullptr, nullptr, nullptr };
                int ds[4] = { w * 4, 0, 0, 0 };
                s_ff.sws_scale(sws, fr->data, fr->linesize, 0, h, dst, ds);
                // every pixel counts once per place; four of them make a row or column part of
                // the picture, as for an .smk (whose frames are all looked at)
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                    uint32_t c = px[(size_t)y * w + x];
                    if (Lit(c & 255, (c >> 8) & 255, (c >> 16) & 255)) { acc.rows[y]++; acc.cols[x]++; }
                }
                ok = true;
            }
            s_ff.av_frame_unref(fr);
        }
    }
    if (sws) s_ff.sws_freeContext(sws);
    if (pkt) s_ff.av_packet_free(&pkt);
    if (fr) s_ff.av_frame_free(&fr);
    if (vc) s_ff.avcodec_free_context(&vc);
    if (fmt) s_ff.avformat_close_input(&fmt);
    return ok && acc.Result(box);
}

// the cache: [FilmAreas] <path from the game folder>=<size>:<date>:<left>,<top>,<right>,<bottom>
// (fractions of the frame; "whole" when no bars were found)
static std::string AreaKey(const std::string& path, std::string& stamp) {
    uint64_t size, written;
    if (!plat::FileStamp(path, size, written)) return "";
    char b[64]; snprintf(b, sizeof b, "%lu:%08lx%08lx", (unsigned long)(uint32_t)size, (unsigned long)(uint32_t)(written >> 32), (unsigned long)(uint32_t)written);
    stamp = b;
    std::string full = path, dir = GameDir();
    if (full.size() > dir.size() && _strnicmp(full.c_str(), dir.c_str(), dir.size()) == 0) full = full.substr(dir.size());
    for (auto& c : full) c = (char)tolower((unsigned char)c);
    return full;
}
static bool AreaCached(const std::string& path, float box[4]) {
    std::string stamp, key = AreaKey(path, stamp);
    if (key.empty()) return false;
    std::string v = plat::IniGet(GameDir() + "Sherman.ini", "FilmAreas", key.c_str(), "");
    if (v.compare(0, stamp.size() + 1, stamp + ":") != 0) return false;
    std::string r = v.substr(stamp.size() + 1);
    if (r == "whole") { box[0] = 0; box[1] = 0; box[2] = 1; box[3] = 1; return true; }
    float t[4];
    if (sscanf(r.c_str(), "%f,%f,%f,%f", &t[0], &t[1], &t[2], &t[3]) != 4) return false;
    if (!(t[0] >= 0 && t[1] >= 0 && t[2] <= 1 && t[3] <= 1 && t[0] < t[2] && t[1] < t[3])) return false;
    memcpy(box, t, sizeof t);
    return true;
}
static std::mutex s_areaMx;
static std::condition_variable s_areaCv;
static std::set<std::string> s_areaBusy;              // films being looked at (lower case)
// the film's picture area: from the cache, or looked at now (waiting for the background
// look if it is on this film already)
static void FilmArea(const std::string& path, float box[4]) {
    box[0] = 0; box[1] = 0; box[2] = 1; box[3] = 1;
    std::string low = path; for (auto& c : low) c = (char)tolower((unsigned char)c);
    {
        std::unique_lock<std::mutex> l(s_areaMx);
        s_areaCv.wait(l, [&] { return !s_areaBusy.count(low); });
        if (AreaCached(path, box)) return;
        s_areaBusy.insert(low);
    }
    DWORD t0 = plat::TickCount();
    size_t dot = low.find_last_of('.');
    bool isSmk = dot != std::string::npos && low.substr(dot) == ".smk";
    float b[4];
    bool found = isSmk ? ScanSmk(path, b) : ScanFf(path, b);
    std::string stamp, key = AreaKey(path, stamp);
    if (!key.empty()) {
        char v[160];
        if (found) snprintf(v, sizeof v, "%s:%.5f,%.5f,%.5f,%.5f", stamp.c_str(), b[0], b[1], b[2], b[3]);
        else snprintf(v, sizeof v, "%s:whole", stamp.c_str());
        plat::IniSet(GameDir() + "Sherman.ini", "FilmAreas", key.c_str(), v);
    }
    if (found) {
        memcpy(box, b, sizeof b);
        Log("video: %s: picture area %.0f%%-%.0f%% across, %.0f%%-%.0f%% down (%lu ms)", key.c_str(), b[0] * 100, b[2] * 100, b[1] * 100, b[3] * 100, plat::TickCount() - t0);
    } else Log("video: %s: no black bars (%lu ms)", key.c_str(), plat::TickCount() - t0);
    std::lock_guard<std::mutex> l(s_areaMx);
    s_areaBusy.erase(low);
    s_areaCv.notify_all();
}
// the background look at the game's films (data\video, and Eagle Watch's), started at start-up
static uint32_t FilmAreaThread(void*) {
    plat::ThreadBackground();
    // (Eagle Watch plays only its own films)
    std::vector<std::string> dirs = { GameDir() + (g_missionPack ? "mpack\\video\\" : "data\\video\\") };
    std::vector<std::string> films;
    for (auto& d : dirs) {
        plat::FindEntry fe; uint32_t ferr = 0; plat::Find* h = plat::FindFirst(d + "*", fe, ferr);
        if (!h) continue;
        do {
            if (fe.dir) continue;
            std::string n = fe.name, low = n;
            for (auto& c : low) c = (char)tolower((unsigned char)c);
            size_t dot = low.find_last_of('.');
            std::string ext = dot == std::string::npos ? "" : low.substr(dot);
            if (ext == ".smk" || ext == ".avi" || ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".mov") films.push_back(d + n);
        } while (plat::FindNext(h, fe, ferr));
        plat::FindClose(h);
    }
    // the opening films first
    auto rank = [](const std::string& p) {
        std::string l = p; for (auto& c : l) c = (char)tolower((unsigned char)c);
        return l.find("splash.") != std::string::npos && l.find("endspl") == std::string::npos ? 0 : l.find("intro.") != std::string::npos ? 1 : 2;
    };
    std::stable_sort(films.begin(), films.end(), [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
    for (auto& f : films) { float b[4]; FilmArea(f, b); }
    return 0;
}
// the size of a film's pictures (0 when it cannot be read)
static void FilmSize(const std::string& path, int& w, int& h) {
    w = h = 0;
    std::string low = path; for (auto& c : low) c = (char)tolower((unsigned char)c);
    if (low.size() > 4 && low.substr(low.size() - 4) == ".smk") {
        if (smk s = SmkOpen(path)) {
            unsigned long sw = 0, sh = 0; unsigned char ys = 0;
            smk_info_video(s, &sw, &sh, &ys);
            w = (int)sw; h = (int)sh;
            if (ys == SMK_FLAG_Y_DOUBLE || ys == SMK_FLAG_Y_INTERLACE) h *= 2;
            smk_close(s);
        }
        return;
    }
    if (!s_ff.Load()) return;
    AVFormatContext* fmt = nullptr;
    std::string u = ToUtf8(path);
    if (s_ff.avformat_open_input(&fmt, u.c_str(), nullptr, nullptr) >= 0) {
        if (s_ff.avformat_find_stream_info(fmt, nullptr) >= 0) {
            int vs = s_ff.av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            if (vs >= 0) { w = fmt->streams[vs]->codecpar->width; h = fmt->streams[vs]->codecpar->height; }
        }
        s_ff.avformat_close_input(&fmt);
    }
}
// Where the picture is in a replacement film: where it is in the game's own film it replaces,
// when it has the same shape (an enlarged copy of the film: the same picture at another size,
// so the same place, found from every frame of the original); a film of another shape is
// looked at itself.
static bool SameShape(Film* f) {
    if (f->original.empty() || f->cropW <= 0 || f->cropH <= 0) return false;
    int ow = 0, oh = 0; FilmSize(f->original, ow, oh);
    if (ow <= 0 || oh <= 0) return false;
    double a = f->cropW / (double)f->cropH, b = ow / (double)oh;
    return fabs(a - b) < 0.01 * b;
}
// a film's picture area when it opens: MOVIES FULL or STRETCH wait for it, if it is not known yet
static void SetFilmBox(Film* f) {
    const std::string& from = SameShape(f) ? f->original : f->name;
    if (&from != &f->name) LogOnce(("filmarea" + f->name).c_str(), "video: %s: the picture area of %s (the same film at another size)", f->name.c_str(), f->original.c_str());
    if (g_cfg.movieMode == 1 || g_cfg.movieMode == 2) { FilmArea(from, f->box); f->boxKnown = true; }
    else f->boxKnown = AreaCached(from, f->box);
}
void StartFilmAreas() {
    uint32_t id; plat::Thread* h = plat::ThreadStart(FilmAreaThread, nullptr, id);
    if (h) plat::ThreadClose(h);
}

static bool OpenReplacement(Film* f, const std::string& path) {
    f->mp4 = true;
    f->ready = plat::EventCreate(true, false);
    { uint32_t id; f->thread = plat::ThreadStart(FfThread, f, id); }
    if (!f->thread) return false;
    plat::WaitEvents(&f->ready, 1, true, 10000);  // the first picture (up to 10 s)
    {
        std::lock_guard<std::mutex> l(f->mx);
        if (f->frames.empty()) { Log("video: %s: no pictures decoded", path.c_str()); return false; }
        f->cur = std::move(f->frames.front()); f->frames.pop_front(); f->haveCur = true; f->curNew = true;
        f->cropW = f->cur.w; f->cropH = f->cur.h;
    }
    // the game's own surface is 640x480; Sherman shows the full-resolution picture over it
    f->hdr.Width = 640; f->hdr.Height = 480;
    f->hdr.Frames = 0x7fffffff;
    Log("video: playing %s (%dx%d, %s%s)", path.c_str(), f->cropW, f->cropH, f->codecs.c_str(), f->audio.wo ? "" : ", no sound");
    return true;
}

static bool OpenSmk(Film* f, const std::string& path) {
    f->s = SmkOpen(path);
    if (!f->s) return false;
    unsigned long frame = 0, count = 0;
    smk_info_all(f->s, &frame, &count, &f->usf);
    smk_info_video(f->s, &f->sw, &f->sh, &f->yscale);
    unsigned char mask = 0, ch[7] = {}, bits[7] = {}; unsigned long rate[7] = {};
    smk_info_audio(f->s, &mask, ch, bits, rate);
    smk_enable_video(f->s, 1);
    if ((mask & SMK_AUDIO_TRACK_0) && ch[0] && rate[0] && (bits[0] == 8 || bits[0] == 16)) {
        smk_enable_audio(f->s, 0, 1);
        f->aCh = ch[0]; f->aBits = bits[0];
        if (!f->audio.Open((int)rate[0], ch[0])) f->aCh = 0;
    }
    if (smk_first(f->s) < 0) { smk_close(f->s); f->s = nullptr; f->audio.Close(); return false; }
    PushSmkAudio(f);
    f->hdr.Width = f->sw;
    f->hdr.Height = f->yscale != SMK_FLAG_Y_NONE ? f->sh * 2 : f->sh;
    f->hdr.Frames = count;
    f->hdr.MSPerFrame = (uint32_t)(f->usf / 1000.0 + 0.5);
    Log("video: playing %s (%lux%lu, %lu frames%s)", path.c_str(), f->sw, f->sh, count, f->aCh ? ", with sound" : "");
    return true;
}

static void CloseFilm(Film* f) {
    Log("video: closed %s at frame %u", f->name.c_str(), f->hdr.FrameNum);
    { std::lock_guard<std::mutex> l(s_filmsMx); if (s_active == f) s_active = nullptr; }
    if (f->thread) { f->stop = true; plat::ThreadWait(f->thread, 5000); plat::ThreadClose(f->thread); }
    if (f->ready) plat::EventDestroy(f->ready);
    f->audio.Close();
    if (f->s) smk_close(f->s);
    delete f;
}

// ------------------------------------------------------------------ the SMACKW32 functions
static Film* AsFilm(void* p) { return (Film*)p; }

static void* WINAPI Smack_Open(const char* name, DWORD flags, DWORD extraBuf) {
    if (!name) return nullptr;
    std::string path = name;
    Film* f = new Film();
    f->name = path;
    size_t dot = path.find_last_of('.'), sl = path.find_last_of("\\/");
    std::string stem = dot != std::string::npos && (sl == std::string::npos || dot > sl) ? path.substr(0, dot) : path;
    bool ok = false;
    std::string ReadPath(const std::string& path);
    for (const char* ext : { ".mp4", ".mkv", ".webm", ".mov" }) {   // a replacement film beside the .smk (or in mods\data)
        std::string rp = ReadPath(stem + ext);
        uint32_t aerr = 0, a = plat::Attributes(rp, aerr);
        if (a == 0xFFFFFFFFu || (a & FILE_ATTRIBUTE_DIRECTORY)) continue;
        f->name = rp;
        f->original = ReadPath(path);
        ok = OpenReplacement(f, rp);
        if (!ok) {   // fall back to the original film
            if (f->thread) { f->stop = true; plat::ThreadWait(f->thread, 5000); plat::ThreadClose(f->thread); f->thread = nullptr; }
            if (f->ready) { plat::EventDestroy(f->ready); f->ready = nullptr; }
            f->audio.Close();
            f->frames.clear(); f->mp4 = false; f->eos = false; f->videoEos = false; f->stop = false;
            f->name = path; f->original.clear();
        }
        break;
    }
    if (!ok) { std::string sp = ReadPath(path); f->name = sp; ok = OpenSmk(f, sp); }
    if (!ok) { Log("video: %s could not be played", path.c_str()); f->audio.Close(); delete f; return nullptr; }
    if (g_cfg.movieMode == 3) {
        // MOVIES: SKIP - the films before the title screen (Red Storm's splash and the intro)
        // end as soon as they start: silent, black, at their last frame
        std::string base = path.substr(sl == std::string::npos ? 0 : sl + 1);
        for (auto& c : base) c = (char)tolower((unsigned char)c);
        if (base == "splash.smk" || base == "intro.smk") {
            f->skip = true;
            f->audio.Close();
            if (f->hdr.Frames > 0) f->hdr.FrameNum = f->hdr.Frames - 1;
            Log("video: %s skipped (MOVIES: SKIP)", base.c_str());
        }
    }
    if (!f->skip) SetFilmBox(f);
    {
        // The game sometimes opens a film again without closing the first (splash.smk at start-up).
        // Only one film is ever on screen, so the one it replaces is silenced and stops decoding;
        // its small header stays valid in case the game still looks at it.
        std::lock_guard<std::mutex> l(s_filmsMx);
        if (s_active && s_active != f) {
            Film* old = s_active;
            if (old->thread) { old->stop = true; plat::ThreadWait(old->thread, 5000); plat::ThreadClose(old->thread); old->thread = nullptr; }
            old->audio.Close();
        }
        s_active = f;
    }
    return f;
}

static void WINAPI Smack_Close(void* p) { if (p) CloseFilm(AsFilm(p)); }

// non-zero: not yet time for the current frame
static DWORD WINAPI Smack_Wait(void* p) {
    Film* f = AsFilm(p);
    if (!f) return 0;
    if (!f->clockRunning) { f->StartClock(); return 0; }
    double now = f->Now();
    if (f->mp4) return now < f->cur.pts / 10.0 ? 1 : 0;
    return now < f->hdr.FrameNum * f->usf ? 1 : 0;
}

static void WINAPI Smack_ToBuffer(void* p, DWORD left, DWORD top, DWORD pitch, DWORD destHeight, void* buf, DWORD flags) {
    Film* f = AsFilm(p);
    if (!f) return;
    f->buf = (uint8_t*)buf + top * pitch + left * 2; f->pitch = (int)pitch; f->bufH = (int)destHeight; f->bufFlags = flags;
}

static inline uint16_t Pack16(int r, int g, int b, bool is555) {
    return is555 ? (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) : (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static DWORD WINAPI Smack_DoFrame(void* p) {
    Film* f = AsFilm(p);
    if (!f || !f->buf) return 0;
    if (f->skip) {                                   // a skipped film: black
        int H = std::min((int)f->hdr.Height, f->bufH);
        for (int y = 0; y < H; y++) memset(f->buf + (size_t)y * f->pitch, 0, (size_t)f->hdr.Width * 2);
        return 0;
    }
    if (!f->clockRunning) f->StartClock();
    bool is555 = (f->bufFlags & 0xC0000000u) == 0x80000000u;
    int W = (int)f->hdr.Width, H = (int)f->hdr.Height;
    if (H > f->bufH) H = f->bufH;
    if (f->mp4) {
        if (!f->haveCur) return 0;
        // a plain copy at the game's size (shown only if the full-resolution picture is not)
        for (int y = 0; y < H; y++) {
            uint16_t* o = (uint16_t*)(f->buf + (size_t)y * f->pitch);
            const uint32_t* row = &f->cur.px[(size_t)(y * f->cropH / H) * f->cropW];
            for (int x = 0; x < W; x++) {
                uint32_t c = row[x * f->cropW / W];
                o[x] = Pack16(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, is555);
            }
        }
        return 0;
    }
    const unsigned char* pal = smk_get_palette(f->s);
    const unsigned char* px = smk_get_video(f->s);
    if (!pal || !px) return 0;
    uint16_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = Pack16(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], is555);
    for (int y = 0; y < H; y++) {
        uint16_t* o = (uint16_t*)(f->buf + (size_t)y * f->pitch);
        int sy = y;
        if (f->yscale == SMK_FLAG_Y_DOUBLE) sy = y / 2;
        else if (f->yscale == SMK_FLAG_Y_INTERLACE) { if (y & 1) { memset(o, 0, W * 2); continue; } sy = y / 2; }
        const unsigned char* row = px + (size_t)sy * f->sw;
        for (int x = 0; x < W; x++) o[x] = lut[row[x]];
    }
    // the same frame in full colour, for MOVIES = FULL / STRETCH (Sherman shows it itself)
    if (g_cfg.movieMode != 0) {
        std::lock_guard<std::mutex> l(s_filmsMx);
        f->cropW = (int)f->hdr.Width; f->cropH = (int)f->hdr.Height;
        f->cur.px.resize((size_t)f->cropW * f->cropH);
        for (int y = 0; y < f->cropH; y++) {
            int sy = f->yscale != SMK_FLAG_Y_NONE ? y / 2 : y;
            bool blank = f->yscale == SMK_FLAG_Y_INTERLACE && (y & 1);
            const unsigned char* row = px + (size_t)sy * f->sw;
            uint32_t* o = &f->cur.px[(size_t)y * f->cropW];
            for (int x = 0; x < f->cropW; x++) {
                const unsigned char* c = pal + row[x] * 3;
                o[x] = blank ? 0xff000000u : (c[0] | (c[1] << 8) | (c[2] << 16) | 0xff000000u);
            }
        }
        f->haveCur = true; f->curNew = true;
    }
    return 0;
}

static DWORD WINAPI Smack_ToBufferRect(void* p, DWORD sourceFlag) { return 0; }   // whole frames only

static void WINAPI Smack_NextFrame(void* p) {
    Film* f = AsFilm(p);
    if (!f) return;
    if (f->skip) { if (f->hdr.Frames > 0) f->hdr.FrameNum = f->hdr.Frames - 1; return; }
    if (f->mp4) {
        std::lock_guard<std::mutex> l(f->mx);
        if (!f->frames.empty()) {
            f->cur = std::move(f->frames.front()); f->frames.pop_front(); f->curNew = true;
            f->hdr.FrameNum++;
        } else if (f->eos || f->videoEos) {
            f->hdr.FrameNum = f->hdr.Frames - 1;      // the end: the game stops after this frame
        }
        // (otherwise the decoder is behind: the same frame stays up)
        return;
    }
    if (f->hdr.FrameNum + 1 >= f->hdr.Frames) return;
    if (smk_next(f->s) < 0) { f->hdr.FrameNum = f->hdr.Frames - 1; return; }
    f->hdr.FrameNum++;
    PushSmkAudio(f);
}

static void WINAPI Smack_VolumePan(void* p, DWORD tracks, DWORD volume, DWORD pan) {
    Film* f = AsFilm(p);
    if (!f) return;
    float v = volume / 32768.0f;
    f->audio.volume = v < 0 ? 0 : v > 1 ? 1 : v;
}

static DWORD WINAPI Smack_SoundUseDirectSound(void* ds) { return 1; }

void RegisterVideoOverrides() {
    AddOverride("smackw32.dll", "_SmackOpen@12", (void*)Smack_Open);
    AddOverride("smackw32.dll", "_SmackClose@4", (void*)Smack_Close);
    AddOverride("smackw32.dll", "_SmackWait@4", (void*)Smack_Wait);
    AddOverride("smackw32.dll", "_SmackToBuffer@28", (void*)Smack_ToBuffer);
    AddOverride("smackw32.dll", "_SmackDoFrame@4", (void*)Smack_DoFrame);
    AddOverride("smackw32.dll", "_SmackToBufferRect@8", (void*)Smack_ToBufferRect);
    AddOverride("smackw32.dll", "_SmackNextFrame@4", (void*)Smack_NextFrame);
    AddOverride("smackw32.dll", "_SmackVolumePan@16", (void*)Smack_VolumePan);
    AddOverride("smackw32.dll", "_SmackSoundUseDirectSound@4", (void*)Smack_SoundUseDirectSound);
}

// ------------------------------------------------------------------ films for Sherman's other players
// (Eagle Watch's films, amstream.cpp): FFmpeg decoding, paced by the film's own clock
void* FilmOpen(const std::string& path, int& w, int& h) {
    Film* f = new Film();
    f->own = true;
    size_t dot = path.find_last_of('.'), sl = path.find_last_of("\\/");
    std::string stem = dot != std::string::npos && (sl == std::string::npos || dot > sl) ? path.substr(0, dot) : path;
    std::string use = path;
    std::string ReadPath(const std::string& path);
    for (const char* ext : { ".mp4", ".mkv", ".webm", ".mov" }) {   // a replacement film beside it (or in its mods\data)
        std::string rp = ReadPath(stem + ext);
        uint32_t aerr = 0, a = plat::Attributes(rp, aerr);
        if (a != 0xFFFFFFFFu && !(a & FILE_ATTRIBUTE_DIRECTORY)) { use = rp; f->own = false; f->original = path; break; }
    }
    f->name = use;
    if (!OpenReplacement(f, use)) {
        if (f->thread) { f->stop = true; plat::ThreadWait(f->thread, 5000); plat::ThreadClose(f->thread); }
        if (f->ready) plat::EventDestroy(f->ready);
        f->audio.Close(); delete f;
        return nullptr;
    }
    w = f->cropW; h = f->cropH;
    SetFilmBox(f);
    {
        std::lock_guard<std::mutex> l(s_filmsMx);
        if (s_active && s_active != f) { Film* old = s_active; if (old->thread) { old->stop = true; plat::ThreadWait(old->thread, 5000); plat::ThreadClose(old->thread); old->thread = nullptr; } old->audio.Close(); }
        s_active = f;
    }
    return f;
}
// the next picture, when it is due (waits); false at the end. The first call starts the clock.
bool FilmNext(void* p, const std::vector<uint32_t>*& px) {
    Film* f = (Film*)p;
    if (!f) return false;
    if (!f->clockRunning) f->StartClock();
    else {
        for (;;) {
            { std::lock_guard<std::mutex> l(f->mx);
              if (!f->frames.empty()) { std::lock_guard<std::mutex> g(s_filmsMx); f->cur = std::move(f->frames.front()); f->frames.pop_front(); break; } }
            if (f->eos) return false;
            plat::SleepMs(2);
        }
    }
    for (double due = f->cur.pts / 10.0; f->Now() < due - 1000; ) plat::SleepMs(1);
    f->curNew = true; f->haveCur = true; f->hdr.FrameNum++;
    px = &f->cur.px;
    return true;
}
// where the game keeps the picture (its surface), so its copy to the screen is recognised
void FilmSetBuffer(void* p, uint8_t* mem) { if (p) ((Film*)p)->buf = mem; }
void FilmVolume(void* p, float v) { if (p) ((Film*)p)->audio.volume = v; }
void FilmClose(void* p) { if (p) CloseFilm((Film*)p); }

// ------------------------------------------------------------------ full-resolution picture
static DWORD s_lastVideoBlit = 0;
static RECT s_videoDst = {};

// ddraw: the game copied a surface to the screen; is it the film's?
void VideoNoteBlit(const uint8_t* srcMem, size_t srcBytes, const RECT& dst) {
    std::lock_guard<std::mutex> l(s_filmsMx);
    Film* f = s_active;
    if (!f || !f->buf) return;
    if (f->buf >= srcMem && f->buf < srcMem + srcBytes) { s_lastVideoBlit = plat::TickCount(); s_videoDst = dst; }
}

// the film's own picture, if Sherman shows it (called before each Present): .mp4 films always,
// .smk films when MOVIES is FULL or STRETCH. uv: the part of the frame to show; mode: MOVIES
GpuTex* VideoOverlay(RECT& gameDst, float* uv, int& mode) {
    static GpuTex tex;
    std::lock_guard<std::mutex> l(s_filmsMx);
    Film* f = s_active;
    mode = g_cfg.movieMode;
    if (!f || !f->haveCur || plat::TickCount() - s_lastVideoBlit > 500) return nullptr;
    if ((!f->mp4 || f->own) && mode == 0) return nullptr;         // the game shows its own film
    if (f->cur.px.size() != (size_t)f->cropW * f->cropH) return nullptr;
    if (!tex.tex || tex.w != f->cropW || tex.h != f->cropH) { g_rend.CreateTex(tex, f->cropW, f->cropH, false); f->curNew = true; }
    if (f->curNew) { g_rend.Upload(tex, f->cur.px.data(), f->cropW); f->curNew = false; }
    gameDst = s_videoDst;
    uv[0] = 0; uv[1] = 0; uv[2] = 1; uv[3] = 1;
    if (mode != 0) {
        // FULL / STRETCH: without the film's black bars (known before its first frame; if MOVIES
        // was changed while it plays, from the background look when it has one)
        static DWORD lastTry = 0;
        if (!f->boxKnown && plat::TickCount() - lastTry > 1000) { lastTry = plat::TickCount(); f->boxKnown = AreaCached(f->name, f->box); }
        if (f->boxKnown) memcpy(uv, f->box, sizeof f->box);
    }
    return tex.tex ? &tex : nullptr;
}
