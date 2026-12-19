// Stand-in for the Voxware voice codec (vct32150.dll), used only when the real DLL is not
// installed. Multiplayer voice chat needs it; every call reports failure, so the game simply
// turns voice compression off.
#include "common.h"
#define F(n, args) static unsigned long __stdcall vct_##n args { return 1; }
F(100, (void*, void*))
F(101, (void*))
F(200, (void*, void*, void*))
F(1100, (void*))
F(1110, (void*))
F(1120, (void*))
F(2100, (void*))
F(2110, (void*))
F(2120, (void*))
void AddOverrideOrdinal(const char* dll, WORD ord, void* fn);
void RegisterVoiceStubs() {
    const char* d = "vct32150.dll#stub";
    AddOverrideOrdinal(d, 100, (void*)vct_100);   AddOverrideOrdinal(d, 101, (void*)vct_101);
    AddOverrideOrdinal(d, 200, (void*)vct_200);   AddOverrideOrdinal(d, 1100, (void*)vct_1100);
    AddOverrideOrdinal(d, 1110, (void*)vct_1110); AddOverrideOrdinal(d, 1120, (void*)vct_1120);
    AddOverrideOrdinal(d, 2100, (void*)vct_2100); AddOverrideOrdinal(d, 2110, (void*)vct_2110);
    AddOverrideOrdinal(d, 2120, (void*)vct_2120);
}

// ------------------------------------------------------------------ the codec self-test
// [Debug] VoiceSelfTest=1 (Rainbow Six): before the game starts, the codec Sherman loaded and a
// copy loaded by the system run the game's own sequence of calls (gameapi offsets from the game's
// voice code, 0x4405a0-0x440cf6) on the same test speech, at several sample formats; everything
// they return is compared byte for byte, and the calls the codec made are listed.
#include "platform.h"
#include <cmath>
void* GameLibraryFind(const char* name);
void* GameLibrarySymbol(const void* handle, const char* name);
std::string GameLibraryPath(const void* handle);
void GameLibraryLogCalls();

namespace {
typedef uint32_t(__stdcall* F1)(void*);
typedef uint32_t(__stdcall* F2)(void*, void*);
typedef uint32_t(__stdcall* F3)(uint32_t, uint32_t, void*);
struct Codec { F2 init; F1 cleanup; F3 classInfo; F1 cmpInit, cmpFree, cmpConvert, dcmpInit, dcmpFree, dcmpConvert; };
template <class T> void Put(uint8_t* p, int off, T v) { memcpy(p + off, &v, sizeof v); }
template <class T> T Get(const uint8_t* p, int off) { T v; memcpy(&v, p + off, sizeof v); return v; }

// test speech: a voice with a gliding pitch and three formants, pauses, a little noise
std::vector<int16_t> Speech(int rate, int seconds) {
    std::vector<int16_t> s((size_t)rate * seconds);
    uint32_t rng = 12345; double ph = 0;
    for (size_t i = 0; i < s.size(); i++) {
        double t = (double)i / rate;
        double f0 = 120 + 60 * sin(t * 2.1) + 25 * sin(t * 7.3);
        ph += f0 / rate; if (ph >= 1) ph -= 1;
        double v = 0;
        for (int k = 1; k * f0 < rate / 2 && k < 40; k++) {
            double f = k * f0;
            double g = exp(-pow((f - 650) / 250, 2)) + 0.7 * exp(-pow((f - 1200 - 300 * sin(t * 1.7)) / 300, 2)) + 0.4 * exp(-pow((f - 2600) / 400, 2));
            v += g * sin(6.283185307179586 * k * ph) / k;
        }
        double env = 0.5 + 0.5 * sin(t * 3.0); if (fmod(t, 1.6) > 1.25) env = 0;        // syllables and pauses
        rng = rng * 1103515245 + 12345;
        double noise = ((int)(rng >> 16) % 2001 - 1000) / 1000.0;
        double x = env * v * 9000 + noise * 120;
        s[i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
    }
    return s;
}

struct Result { std::string log; std::vector<uint8_t> data; };   // everything returned, in order

void Run(const Codec& c, int rate, int bits, const uint8_t* key, Result& out) {
    auto note = [&](const char* what, uint32_t v) { char b[96]; snprintf(b, sizeof b, "%s=%lu ", what, (unsigned long)v); out.log += b;
                                                    out.data.insert(out.data.end(), (uint8_t*)&v, (uint8_t*)&v + 4); };
    auto keep = [&](const uint8_t* p, size_t n) { out.data.insert(out.data.end(), p, p + n); };
    uint8_t cfg[0x62] = {};
    Put<uint32_t>(cfg, 0, 0x62); Put<uint32_t>(cfg, 4, 0x10005); Put<uint32_t>(cfg, 8, 0x2e); Put<uint32_t>(cfg, 0xc, (uint32_t)(uintptr_t)key);
    uint32_t h = 0;
    uint32_t r = c.init(&h, cfg) & 0xffff; note("init", r);
    if (r) return;
    keep(cfg + 0x10, 0x62 - 0x10);
    int count = Get<uint16_t>(cfg, 0x20); note("codecs", count);
    uint32_t codec = 0, frameBits = 0; float frameMs = 0; bool found = false;
    for (int i = 0; i < count; i++) {
        uint8_t info[0x400] = {};
        r = c.classInfo(h, i, info) & 0xffff; note("info", r);
        if (r) break;
        keep(info + 4, 0x164);                  // (its first field is the codec's id)
        if (Get<uint32_t>(info, 0x164) == 2400) { codec = Get<uint32_t>(info, 0); frameBits = Get<uint32_t>(info, 0x160); frameMs = Get<float>(info, 0x152); found = true; break; }
    }
    note("found", found);
    if (!found) { c.cleanup(&h); return; }
    int spf = (int)((long double)rate * (long double)0.001f * (long double)frameMs);
    int inFrame = (bits / 8) * spf, outFrame = (int)(frameBits / 8 + (frameBits % 8 ? 1 : 0));
    note("samplesPerFrame", spf); note("bytesPerFrame", outFrame);
    if (spf <= 0 || outFrame <= 0) { c.cleanup(&h); return; }

    std::vector<int16_t> speech = Speech(rate, 4);
    std::vector<uint8_t> pcm;
    for (int16_t v : speech) { if (bits == 16) { pcm.push_back((uint8_t)v); pcm.push_back((uint8_t)(v >> 8)); } else pcm.push_back((uint8_t)((v >> 8) + 128)); }
    const int per = 4;                          // frames per call
    int frames = (int)(pcm.size() / inFrame) / per * per;

    uint8_t cs[0x7c] = {};
    Put<uint16_t>(cs, 0, 0x7c); Put<uint32_t>(cs, 2, h); Put<uint32_t>(cs, 0x10, 0x20200); Put<uint32_t>(cs, 0x22, rate);
    Put<uint16_t>(cs, 0x26, bits / 8); Put<uint16_t>(cs, 0x28, 1); Put<uint32_t>(cs, 0x2a, 0x20201); Put<uint32_t>(cs, 0x6a, codec);
    r = c.cmpInit(cs) & 0xffff; note("cmpInit", r);
    std::vector<uint8_t> vox;
    if (!r) {
        for (int f = 0; f < frames; f += per) {
            std::vector<uint8_t> o(per * outFrame + 64, 0xcd);
            Put<uint32_t>(cs, 0x14, (uint32_t)(uintptr_t)(pcm.data() + (size_t)f * inFrame)); Put<uint32_t>(cs, 0x18, per * inFrame);
            Put<uint32_t>(cs, 0x1c, 0); cs[0x20] = 0;
            Put<uint32_t>(cs, 0x2e, (uint32_t)(uintptr_t)o.data()); Put<uint32_t>(cs, 0x32, per * outFrame); Put<uint32_t>(cs, 0x36, 0); cs[0x3a] = 0;
            r = c.cmpConvert(cs) & 0xffff;
            if (r) { note("cmpConvert", r); break; }
            vox.insert(vox.end(), o.begin(), o.begin() + per * outFrame);
            uint8_t back[0x7c]; memcpy(back, cs, sizeof back);
            memset(back + 0x5c, 0, 4);          // (a pointer of the codec's own, different in each copy,
            memset(back + 0x14, 0, 4);          //  and the test's own buffers)
            memset(back + 0x2e, 0, 4);
            keep(back + 0x1c, 0x7c - 0x1c);     // (what it reports back)
        }
        note("voxBytes", (uint32_t)vox.size()); keep(vox.data(), vox.size());
        c.cmpFree(cs);
    }
    uint8_t ds[0x7c] = {};
    Put<uint16_t>(ds, 0, 0x7c); Put<uint32_t>(ds, 2, h); Put<uint32_t>(ds, 0x10, 0x20201); Put<uint32_t>(ds, 0x2a, 0x20200);
    Put<uint32_t>(ds, 0x6a, codec); Put<uint32_t>(ds, 0x3c, rate); Put<uint16_t>(ds, 0x40, bits / 8); Put<uint16_t>(ds, 0x42, 1);
    r = c.dcmpInit(ds) & 0xffff; note("dcmpInit", r);
    if (!r) {
        std::vector<uint8_t> back;
        for (size_t at = 0; at + per * outFrame <= vox.size(); at += per * outFrame) {
            std::vector<uint8_t> o(per * inFrame + 64, 0xcd);
            Put<uint32_t>(ds, 0x14, (uint32_t)(uintptr_t)(vox.data() + at)); Put<uint32_t>(ds, 0x18, per * outFrame);
            Put<uint32_t>(ds, 0x1c, 0); ds[0x20] = 0;
            Put<uint32_t>(ds, 0x2e, (uint32_t)(uintptr_t)o.data()); Put<uint32_t>(ds, 0x32, per * inFrame); Put<uint32_t>(ds, 0x36, 0); ds[0x3a] = 0;
            r = c.dcmpConvert(ds) & 0xffff;
            if (r) { note("dcmpConvert", r); break; }
            uint32_t got = Get<uint32_t>(ds, 0x36);
            if (got > (uint32_t)per * inFrame) got = per * inFrame;
            back.insert(back.end(), o.begin(), o.begin() + got);
        }
        note("pcmBytes", (uint32_t)back.size()); keep(back.data(), back.size());
        // how close it came back (signal to error, dB), for the record
        if (bits == 16 && back.size() >= 2) {
            double sig = 0, err = 0; size_t n = back.size() / 2;
            for (size_t i = 0; i < n && i < speech.size(); i++) { int16_t v = (int16_t)(back[2 * i] | (back[2 * i + 1] << 8)); sig += (double)v * v; }
            (void)err; char b[64]; snprintf(b, sizeof b, "outRms=%.0f ", sqrt(sig / n)); out.log += b;
        }
        c.dcmpFree(ds);
    }
    r = c.cleanup(&h) & 0xffff; note("cleanup", r);
}

bool Bind(Codec& c, void* lib, bool ours) {
    auto sym = [&](int ord) { return ours ? GameLibrarySymbol(lib, (const char*)(uintptr_t)ord) : plat::LibrarySymbol(lib, (const char*)(uintptr_t)ord); };
    c.init = (F2)sym(100); c.cleanup = (F1)sym(101); c.classInfo = (F3)sym(200);
    c.cmpInit = (F1)sym(1100); c.cmpFree = (F1)sym(1110); c.cmpConvert = (F1)sym(1120);
    c.dcmpInit = (F1)sym(2100); c.dcmpFree = (F1)sym(2110); c.dcmpConvert = (F1)sym(2120);
    return c.init && c.cleanup && c.classInfo && c.cmpInit && c.cmpFree && c.cmpConvert && c.dcmpInit && c.dcmpFree && c.dcmpConvert;
}
}  // namespace

void VoiceSelfTest() {
    if (g_missionPack) { Log("voice self-test: Rainbow Six only"); return; }
    void* ours = GameLibraryFind("vct32150.dll");
    if (!ours) { Log("voice self-test: the codec is not loaded"); return; }
    void* sys = plat::LibraryLoad(GameLibraryPath(ours).c_str());
    Codec a, b;
    if (!sys || !Bind(a, ours, true) || !Bind(b, sys, false)) { Log("voice self-test: could not bind both copies"); return; }
    const uint8_t* key = *(const uint8_t* const*)(uintptr_t)0x89af50;    // (the game's licence string)
    static const int fmts[][2] = { { 8000, 16 }, { 11025, 16 }, { 22050, 16 }, { 8000, 8 }, { 11025, 8 } };
    bool all = true;
    for (auto& f : fmts) {
        Result ra, rb;
        Run(a, f[0], f[1], key, ra);
        Run(b, f[0], f[1], key, rb);
        { Result rb2; Run(b, f[0], f[1], key, rb2); Log("  system's copy run twice: %s", rb2.data == rb.data ? "same" : "DIFFERENT"); }
        bool same = ra.data == rb.data && ra.log == rb.log;
        if (!same) {
            size_t i = 0; while (i < ra.data.size() && i < rb.data.size() && ra.data[i] == rb.data[i]) i++;
            size_t diffs = 0; for (size_t k = 0; k < ra.data.size() && k < rb.data.size(); k++) diffs += ra.data[k] != rb.data[k];
            Log("  first difference at byte %lu of %lu/%lu; %lu bytes differ", (unsigned long)i, (unsigned long)ra.data.size(), (unsigned long)rb.data.size(), (unsigned long)diffs);
            char fn[64]; snprintf(fn, sizeof fn, "voicetest_%d_%d_", f[0], f[1]);
            for (int w = 0; w < 2; w++) {
                uint32_t e = 0; plat::File* o = plat::FileOpen(GameDir() + fn + (w ? "sys.bin" : "own.bin"), 2, 0, plat::CreateAlways, 0, e);
                if (o) { uint32_t put; auto& d = w ? rb.data : ra.data; plat::FileWrite(o, d.data(), (uint32_t)d.size(), put); plat::FileClose(o); }
            }
        }
        all = all && same;
        Log("voice self-test %d Hz %d-bit: %s (%lu bytes compared)", f[0], f[1], same ? "IDENTICAL" : "DIFFERENT", (unsigned long)ra.data.size());
        Log("  Sherman's: %s", ra.log.c_str());
        if (!same) Log("  system's:  %s", rb.log.c_str());
    }
    Log("voice self-test: %s", all ? "all identical" : "DIFFERENCES FOUND");
    Log("voice self-test: the calls Sherman's copy made:");
    GameLibraryLogCalls();
}
