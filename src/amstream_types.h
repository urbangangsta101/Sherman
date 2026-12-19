// Sherman - the multimedia streaming objects Eagle Watch plays its films through (DirectShow's
// IAMMultiMediaStream and the DirectDraw video stream), declared by Sherman itself so that
// amstream.cpp needs nothing of DirectShow. Each interface lists its methods in the order of
// Windows' own (mmstream.h, ddstream.h, amstream.h), which is the order the game calls them by;
// test/amstream_layout.cpp checks that order against Windows' headers. Interfaces the game never
// passes are plain IUnknown pointers here (a pointer is a pointer in the method's arguments).
#pragma once
#include "common.h"

namespace ams {

typedef long long STREAM_TIME;
typedef GUID MSPID;
enum STREAM_TYPE { STREAMTYPE_READ = 0, STREAMTYPE_WRITE = 1, STREAMTYPE_TRANSFORM = 2 };
enum STREAM_STATE { STREAMSTATE_STOP = 0, STREAMSTATE_RUN = 1 };
enum : DWORD { MMSSF_HASCLOCK = 0x1, MMSSF_SUPPORTSEEK = 0x2, MMSSF_ASYNCHRONOUS = 0x4 };
const HRESULT MS_S_ENDOFSTREAM = (HRESULT)0x00040003;          // MS_SUCCESS_CODE(3)
const HRESULT MS_E_PURPOSEID   = (HRESULT)0x80040402;          // MS_ERROR_CODE(2)
const HRESULT MS_E_NOSTREAM    = (HRESULT)0x80040403;          // MS_ERROR_CODE(3)
typedef void (__stdcall* APCFUNC)(ULONG_PTR);                  // (PAPCFUNC)

struct IMultiMediaStream;
struct IMediaStream;
struct IStreamSample;

struct IMultiMediaStream : public IUnknown {
    virtual HRESULT __stdcall GetInformation(DWORD* caps, STREAM_TYPE* type) = 0;
    virtual HRESULT __stdcall GetMediaStream(const MSPID& id, IMediaStream** stream) = 0;
    virtual HRESULT __stdcall EnumMediaStreams(LONG index, IMediaStream** stream) = 0;
    virtual HRESULT __stdcall GetState(STREAM_STATE* state) = 0;
    virtual HRESULT __stdcall SetState(STREAM_STATE state) = 0;
    virtual HRESULT __stdcall GetTime(STREAM_TIME* t) = 0;
    virtual HRESULT __stdcall GetDuration(STREAM_TIME* t) = 0;
    virtual HRESULT __stdcall Seek(STREAM_TIME t) = 0;
    virtual HRESULT __stdcall GetEndOfStreamEventHandle(HANDLE* ev) = 0;
};
struct IMediaStream : public IUnknown {
    virtual HRESULT __stdcall GetMultiMediaStream(IMultiMediaStream** mm) = 0;
    virtual HRESULT __stdcall GetInformation(MSPID* id, STREAM_TYPE* type) = 0;
    virtual HRESULT __stdcall SetSameFormat(IMediaStream* other, DWORD flags) = 0;
    virtual HRESULT __stdcall AllocateSample(DWORD flags, IStreamSample** sample) = 0;
    virtual HRESULT __stdcall CreateSharedSample(IStreamSample* existing, DWORD flags, IStreamSample** sample) = 0;
    virtual HRESULT __stdcall SendEndOfStream(DWORD flags) = 0;
};
struct IStreamSample : public IUnknown {
    virtual HRESULT __stdcall GetMediaStream(IMediaStream** stream) = 0;
    virtual HRESULT __stdcall GetSampleTimes(STREAM_TIME* start, STREAM_TIME* end, STREAM_TIME* current) = 0;
    virtual HRESULT __stdcall SetSampleTimes(const STREAM_TIME* start, const STREAM_TIME* end) = 0;
    virtual HRESULT __stdcall Update(DWORD flags, HANDLE ev, APCFUNC apc, DWORD_PTR ctx) = 0;
    virtual HRESULT __stdcall CompletionStatus(DWORD flags, DWORD timeoutMs) = 0;
};
struct IDirectDrawStreamSample : public IStreamSample {
    virtual HRESULT __stdcall GetSurface(IDirectDrawSurface** surface, RECT* rect) = 0;
    virtual HRESULT __stdcall SetRect(const RECT* rect) = 0;
};
struct IDirectDrawMediaStream : public IMediaStream {
    virtual HRESULT __stdcall GetFormat(DDSURFACEDESC* current, IDirectDrawPalette** palette, DDSURFACEDESC* desired, DWORD* flags) = 0;
    virtual HRESULT __stdcall SetFormat(const DDSURFACEDESC* format, IDirectDrawPalette* palette) = 0;
    virtual HRESULT __stdcall GetDirectDraw(IDirectDraw** dd) = 0;
    virtual HRESULT __stdcall SetDirectDraw(IDirectDraw* dd) = 0;
    virtual HRESULT __stdcall CreateSample(IDirectDrawSurface* surface, const RECT* rect, DWORD flags, IDirectDrawStreamSample** sample) = 0;
    virtual HRESULT __stdcall GetTimePerFrame(STREAM_TIME* t) = 0;
};
struct IAMMultiMediaStream : public IMultiMediaStream {
    virtual HRESULT __stdcall Initialize(STREAM_TYPE type, DWORD flags, IUnknown* graph) = 0;        // (IGraphBuilder)
    virtual HRESULT __stdcall GetFilterGraph(IUnknown** graph) = 0;                                    // (IGraphBuilder)
    virtual HRESULT __stdcall GetFilter(IUnknown** filter) = 0;                                        // (IMediaStreamFilter)
    virtual HRESULT __stdcall AddMediaStream(IUnknown* obj, const MSPID* id, DWORD flags, IMediaStream** stream) = 0;
    virtual HRESULT __stdcall OpenFile(const WCHAR* file, DWORD flags) = 0;
    virtual HRESULT __stdcall OpenMoniker(IUnknown* ctx, IUnknown* moniker, DWORD flags) = 0;          // (IBindCtx, IMoniker)
    virtual HRESULT __stdcall Render(DWORD flags) = 0;
};

}  // namespace ams
