// Sherman - its own sound output (see dsound.cpp): streams of 16-bit samples, mixed with the
// game's sounds and played through Sherman's output.
#pragma once
#include <cstdint>
#include <cstddef>
struct AudioStream;
AudioStream* AudioStreamOpen(int rate, int channels);          // starts unpaused
void AudioStreamWrite(AudioStream* s, const int16_t* pcm, size_t frames);
double AudioStreamQueued(AudioStream* s);                       // seconds still to play
void AudioStreamSetVolume(AudioStream* s, float v);             // 1 = as recorded
void AudioStreamPause(AudioStream* s, bool paused);
void AudioStreamClose(AudioStream* s);
