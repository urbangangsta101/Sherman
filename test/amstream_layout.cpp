// Checks that Sherman's own declarations of the multimedia streaming interfaces
// (src/amstream_types.h) list their methods in the same places as Windows' headers:
//   i686-w64-mingw32-g++ -std=c++17 -Isrc test/amstream_layout.cpp -o amstream_layout.exe -luuid -static -static-libgcc -static-libstdc++
// and run it: it prints every method's place in both, and "all the same" or what differs.
#define DIRECTDRAW_VERSION 0x0500
#include <windows.h>
#include <ddraw.h>
#include <amstream.h>
#include <ddstream.h>
#include <mmstream.h>
#include <cstdio>
#include <cstring>
#undef MS_S_ENDOFSTREAM
#undef MS_E_PURPOSEID
#undef MS_E_NOSTREAM
#include "amstream_types.h"
void Log(const char*, ...) {}
template <class P> static long Slot(P p) { long v; memcpy(&v, &p, sizeof v); return (v - 1) / (long)sizeof(void*); }   // (Itanium ABI: a virtual method's pointer is 1 + its offset)
static int bad = 0;
#define CMP(W, S, m) { long a = Slot(&::W::m), b = Slot(&ams::S::m); printf("%-26s %-26s %2ld %2ld%s\n", #W, #m, a, b, a == b ? "" : "  DIFFERENT"); if (a != b) bad++; }
int main() {
    CMP(IMultiMediaStream, IMultiMediaStream, GetInformation) CMP(IMultiMediaStream, IMultiMediaStream, GetMediaStream)
    CMP(IMultiMediaStream, IMultiMediaStream, EnumMediaStreams) CMP(IMultiMediaStream, IMultiMediaStream, GetState)
    CMP(IMultiMediaStream, IMultiMediaStream, SetState) CMP(IMultiMediaStream, IMultiMediaStream, GetTime)
    CMP(IMultiMediaStream, IMultiMediaStream, GetDuration) CMP(IMultiMediaStream, IMultiMediaStream, Seek)
    CMP(IMultiMediaStream, IMultiMediaStream, GetEndOfStreamEventHandle)
    CMP(IAMMultiMediaStream, IAMMultiMediaStream, Initialize) CMP(IAMMultiMediaStream, IAMMultiMediaStream, GetFilterGraph)
    CMP(IAMMultiMediaStream, IAMMultiMediaStream, GetFilter) CMP(IAMMultiMediaStream, IAMMultiMediaStream, AddMediaStream)
    CMP(IAMMultiMediaStream, IAMMultiMediaStream, OpenFile) CMP(IAMMultiMediaStream, IAMMultiMediaStream, OpenMoniker)
    CMP(IAMMultiMediaStream, IAMMultiMediaStream, Render)
    CMP(IMediaStream, IMediaStream, GetMultiMediaStream) CMP(IMediaStream, IMediaStream, GetInformation)
    CMP(IMediaStream, IMediaStream, SetSameFormat) CMP(IMediaStream, IMediaStream, AllocateSample)
    CMP(IMediaStream, IMediaStream, CreateSharedSample) CMP(IMediaStream, IMediaStream, SendEndOfStream)
    CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, GetFormat) CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, SetFormat)
    CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, GetDirectDraw) CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, SetDirectDraw)
    CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, CreateSample) CMP(IDirectDrawMediaStream, IDirectDrawMediaStream, GetTimePerFrame)
    CMP(IStreamSample, IStreamSample, GetMediaStream) CMP(IStreamSample, IStreamSample, GetSampleTimes)
    CMP(IStreamSample, IStreamSample, SetSampleTimes) CMP(IStreamSample, IStreamSample, Update)
    CMP(IStreamSample, IStreamSample, CompletionStatus)
    CMP(IDirectDrawStreamSample, IDirectDrawStreamSample, GetSurface) CMP(IDirectDrawStreamSample, IDirectDrawStreamSample, SetRect)
    printf(bad ? "%d DIFFERENT\n" : "all the same\n", bad);
    return bad != 0;
}
