// Sherman - the sound device on Windows (platform.h: AudioDeviceRun): shared-mode WASAPI, or the
// older wave output where WASAPI cannot be used. The mix itself is Sherman's own (dsound.cpp); the
// device pulls it, converts it to the device's format and plays it.
#include "common.h"
#include "platform.h"
#include <mmsystem.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <atomic>
#include <vector>

static const CLSID kCLSID_MMDeviceEnumerator = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID kIID_IMMDeviceEnumerator = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID kIID_IAudioClient = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const IID kIID_IAudioRenderClient = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const GUID kSubFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kSubPCM = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

static inline float Clip(float v) { return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v; }

// shared-mode WASAPI; returns false if it cannot be used at all
static bool RunWasapi(plat::AudioFill MixInto, const std::atomic<bool>* stopFlag) {
    IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr; IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr;
    WAVEFORMATEX* mf = nullptr; HANDLE ev = nullptr; bool started = false;
    auto cleanup = [&] {
        if (ac && started) ac->Stop();
        if (rc) rc->Release(); if (ac) ac->Release(); if (dev) dev->Release(); if (en) en->Release();
        if (mf) CoTaskMemFree(mf); if (ev) CloseHandle(ev);
    };
    if (FAILED(CoCreateInstance(kCLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, kIID_IMMDeviceEnumerator, (void**)&en)) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
        FAILED(dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, (void**)&ac)) ||
        FAILED(ac->GetMixFormat(&mf))) { cleanup(); return false; }
    bool isFloat = false, is16 = false;
    if (mf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && mf->wBitsPerSample == 32) isFloat = true;
    else if (mf->wFormatTag == WAVE_FORMAT_PCM && mf->wBitsPerSample == 16) is16 = true;
    else if (mf->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        auto ext = (WAVEFORMATEXTENSIBLE*)mf;
        if (IsEqualGUID(ext->SubFormat, kSubFloat) && mf->wBitsPerSample == 32) isFloat = true;
        else if (IsEqualGUID(ext->SubFormat, kSubPCM) && mf->wBitsPerSample == 16) is16 = true;
    }
    if (!isFloat && !is16) { cleanup(); return false; }
    ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 300000 /* 30 ms */, 0, mf, nullptr)) ||
        FAILED(ac->SetEventHandle(ev)) || FAILED(ac->GetService(kIID_IAudioRenderClient, (void**)&rc))) { cleanup(); return false; }
    UINT32 bufFrames = 0; ac->GetBufferSize(&bufFrames);
    int rate = (int)mf->nSamplesPerSec, chs = mf->nChannels;
    // surround ([Audio] Speakers=Surround, an output of 4, 6 or 8 channels): the mix in the output's
    // own channels; otherwise stereo, into its first two
    uint32_t mask = mf->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? (uint32_t)((WAVEFORMATEXTENSIBLE*)mf)->dwChannelMask : 0;
    if (!mask) mask = chs == 4 ? 0x33 : chs == 6 ? 0x3F : chs == 8 ? 0x63F : 0;
    int popcount = 0; for (uint32_t m = mask; m; m &= m - 1) popcount++;
    const int speakersSetting = g_cfg.speakers;
    const bool surround = speakersSetting == 0 && (chs == 4 || chs == 6 || chs == 8) && popcount == chs;
    const int mixCh = surround ? chs : 2;
    Log("sound: Sherman's mixer -> WASAPI shared output, %d Hz, %d channel(s)%s, %s, buffer %u frames", rate, chs,
        surround ? " (surround)" : chs > 2 ? (speakersSetting ? " (stereo: [Audio] Speakers=Stereo)" : " (stereo: its speakers not known)") : "", isFloat ? "float" : "16-bit", bufFrames);
    std::vector<float> mix;
    if (FAILED(ac->Start())) { cleanup(); return false; }
    started = true;
    while (!*stopFlag) {
        if (g_cfg.speakers != speakersSetting) { Log("sound: SPEAKERS changed: the output opened again"); cleanup(); return true; }
        if (WaitForSingleObject(ev, 200) != WAIT_OBJECT_0) continue;
        UINT32 pad = 0;
        if (FAILED(ac->GetCurrentPadding(&pad))) { Log("sound: output device lost"); cleanup(); return true; }
        UINT32 n = bufFrames - pad;
        if (!n) continue;
        BYTE* p = nullptr;
        if (FAILED(rc->GetBuffer(n, &p))) continue;
        mix.resize((size_t)n * mixCh);
        MixInto(mix.data(), (int)n, rate, mixCh, surround ? mask : 0x3);
        if (surround) {
            for (UINT32 k = 0; k < n * (UINT32)chs; k++) {
                float v = Clip(mix[k]);
                if (isFloat) ((float*)p)[k] = v; else ((int16_t*)p)[k] = (int16_t)(v * 32767.0f);
            }
        } else
        for (UINT32 i = 0; i < n; i++) {
            float l = Clip(mix[i * 2]), r = Clip(mix[i * 2 + 1]);
            for (int c = 0; c < chs; c++) {
                float v = chs == 1 ? (l + r) * 0.5f : c == 0 ? l : c == 1 ? r : 0.0f;
                if (isFloat) ((float*)p)[i * chs + c] = v;
                else ((int16_t*)p)[i * chs + c] = (int16_t)(v * 32767.0f);
            }
        }
        rc->ReleaseBuffer(n, 0);
    }
    cleanup();
    return true;
}

// the older wave output: 44.1 kHz stereo, 4 x 20 ms
static bool RunWaveOut(plat::AudioFill MixInto, const std::atomic<bool>* stopFlag) {
    const int rate = 44100, block = 882, nbuf = 4;
    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16, 0 };
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT wo = nullptr;
    if (waveOutOpen(&wo, WAVE_MAPPER, &wf, (DWORD_PTR)ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { CloseHandle(ev); return false; }
    Log("sound: Sherman's mixer -> wave output, 44100 Hz stereo");
    std::vector<int16_t> pcm[nbuf]; WAVEHDR hdr[nbuf] = {};
    std::vector<float> mix(block * 2);
    for (int i = 0; i < nbuf; i++) {
        pcm[i].assign(block * 2, 0);
        hdr[i].lpData = (LPSTR)pcm[i].data(); hdr[i].dwBufferLength = block * 4;
        waveOutPrepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
        hdr[i].dwFlags |= WHDR_DONE;
    }
    while (!*stopFlag) {
        bool wrote = false;
        for (int i = 0; i < nbuf; i++) {
            if (!(hdr[i].dwFlags & WHDR_DONE)) continue;
            MixInto(mix.data(), block, rate, 2, 0x3);
            for (int k = 0; k < block * 2; k++) pcm[i][k] = (int16_t)(Clip(mix[k]) * 32767.0f);
            hdr[i].dwFlags &= ~WHDR_DONE;
            waveOutWrite(wo, &hdr[i], sizeof(WAVEHDR));
            wrote = true;
        }
        if (!wrote) WaitForSingleObject(ev, 50);
    }
    waveOutReset(wo);
    for (int i = 0; i < nbuf; i++) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
    waveOutClose(wo); CloseHandle(ev);
    return true;
}

namespace plat {
static HRESULT s_co = E_FAIL;
void AudioThreadBegin() {
    s_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
}
void AudioThreadEnd() { if (SUCCEEDED(s_co)) CoUninitialize(); }
int AudioDeviceRun(AudioFill fill, const std::atomic<bool>* stop) {
    if (RunWasapi(fill, stop)) return 1;
    if (RunWaveOut(fill, stop)) return 2;
    return 0;
}
}
