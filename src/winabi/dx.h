// Sherman - the DirectX 5 structures the game hands to Sherman (DirectDraw, Direct3D 5,
// DirectSound), for the builds that are not for Windows: the shapes of the Windows build's
// headers (DirectDraw and Direct3D at version 5, DirectSound at 9, as Sherman's Windows build
// compiles them), checked field by field by test/winabi_layout.py. The interfaces themselves
// are in dx_interfaces.h.
#pragma once
#include "base.h"

// ---- DirectDraw
struct IDirectDraw; struct IDirectDraw2; struct IDirectDrawSurface; struct IDirectDrawSurface2; struct IDirectDrawSurface3;
struct IDirectDrawPalette; struct IDirectDrawClipper;
typedef IDirectDraw* LPDIRECTDRAW; typedef IDirectDraw2* LPDIRECTDRAW2;
typedef IDirectDrawSurface* LPDIRECTDRAWSURFACE; typedef IDirectDrawSurface2* LPDIRECTDRAWSURFACE2; typedef IDirectDrawSurface3* LPDIRECTDRAWSURFACE3;
typedef IDirectDrawPalette* LPDIRECTDRAWPALETTE; typedef IDirectDrawClipper* LPDIRECTDRAWCLIPPER;

typedef struct _DDSCAPS { DWORD dwCaps; } DDSCAPS, *LPDDSCAPS;
typedef struct _DDCOLORKEY { DWORD dwColorSpaceLowValue, dwColorSpaceHighValue; } DDCOLORKEY, *LPDDCOLORKEY;
typedef struct _DDPIXELFORMAT {
    DWORD dwSize, dwFlags, dwFourCC;
    union { DWORD dwRGBBitCount, dwYUVBitCount, dwZBufferBitDepth, dwAlphaBitDepth; };
    union { DWORD dwRBitMask, dwYBitMask; };
    union { DWORD dwGBitMask, dwUBitMask; };
    union { DWORD dwBBitMask, dwVBitMask; };
    union { DWORD dwRGBAlphaBitMask, dwYUVAlphaBitMask, dwRGBZBitMask, dwYUVZBitMask; };
} DDPIXELFORMAT, *LPDDPIXELFORMAT;
typedef struct _DDSURFACEDESC {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    union { LONG lPitch; DWORD dwLinearSize; };
    DWORD dwBackBufferCount;
    union { DWORD dwMipMapCount, dwZBufferBitDepth, dwRefreshRate; };
    DWORD dwAlphaBitDepth, dwReserved;
    LPVOID lpSurface;
    DDCOLORKEY ddckCKDestOverlay, ddckCKDestBlt, ddckCKSrcOverlay, ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
} DDSURFACEDESC, *LPDDSURFACEDESC;
typedef struct _DDBLTFX {
    DWORD dwSize, dwDDFX, dwROP, dwDDROP, dwRotationAngle, dwZBufferOpCode, dwZBufferLow, dwZBufferHigh,
          dwZBufferBaseDest, dwZDestConstBitDepth;
    union { DWORD dwZDestConst; LPDIRECTDRAWSURFACE lpDDSZBufferDest; };
    DWORD dwZSrcConstBitDepth;
    union { DWORD dwZSrcConst; LPDIRECTDRAWSURFACE lpDDSZBufferSrc; };
    DWORD dwAlphaEdgeBlendBitDepth, dwAlphaEdgeBlend, dwReserved, dwAlphaDestConstBitDepth;
    union { DWORD dwAlphaDestConst; LPDIRECTDRAWSURFACE lpDDSAlphaDest; };
    DWORD dwAlphaSrcConstBitDepth;
    union { DWORD dwAlphaSrcConst; LPDIRECTDRAWSURFACE lpDDSAlphaSrc; };
    union { DWORD dwFillColor, dwFillDepth, dwFillPixel; LPDIRECTDRAWSURFACE lpDDSPattern; };
    DDCOLORKEY ddckDestColorkey, ddckSrcColorkey;
} DDBLTFX, *LPDDBLTFX;
#define DD_ROP_SPACE (256 / 32)
typedef struct _DDCAPS_DX5 {
    DWORD dwSize, dwCaps, dwCaps2, dwCKeyCaps, dwFXCaps, dwFXAlphaCaps, dwPalCaps, dwSVCaps,
          dwAlphaBltConstBitDepths, dwAlphaBltPixelBitDepths, dwAlphaBltSurfaceBitDepths,
          dwAlphaOverlayConstBitDepths, dwAlphaOverlayPixelBitDepths, dwAlphaOverlaySurfaceBitDepths,
          dwZBufferBitDepths, dwVidMemTotal, dwVidMemFree, dwMaxVisibleOverlays, dwCurrVisibleOverlays,
          dwNumFourCCCodes, dwAlignBoundarySrc, dwAlignSizeSrc, dwAlignBoundaryDest, dwAlignSizeDest,
          dwAlignStrideAlign, dwRops[DD_ROP_SPACE];
    DDSCAPS ddsCaps;
    DWORD dwMinOverlayStretch, dwMaxOverlayStretch, dwMinLiveVideoStretch, dwMaxLiveVideoStretch,
          dwMinHwCodecStretch, dwMaxHwCodecStretch, dwReserved1, dwReserved2, dwReserved3,
          dwSVBCaps, dwSVBCKeyCaps, dwSVBFXCaps, dwSVBRops[DD_ROP_SPACE],
          dwVSBCaps, dwVSBCKeyCaps, dwVSBFXCaps, dwVSBRops[DD_ROP_SPACE],
          dwSSBCaps, dwSSBCKeyCaps, dwSSBFXCaps, dwSSBRops[DD_ROP_SPACE],
          dwMaxVideoPorts, dwCurrVideoPorts, dwSVBCaps2, dwNLVBCaps, dwNLVBCaps2, dwNLVBCKeyCaps,
          dwNLVBFXCaps, dwNLVBRops[DD_ROP_SPACE];
} DDCAPS_DX5, DDCAPS, *LPDDCAPS;
struct _DDBLTBATCH; typedef struct _DDBLTBATCH* LPDDBLTBATCH;           // (never used by the game: their insides are not needed)
struct _DDOVERLAYFX; typedef struct _DDOVERLAYFX* LPDDOVERLAYFX;
struct _RGNDATA; typedef struct _RGNDATA* LPRGNDATA;
typedef HRESULT (WINAPI* LPDDENUMSURFACESCALLBACK)(LPDIRECTDRAWSURFACE, LPDDSURFACEDESC, LPVOID);
typedef HRESULT (WINAPI* LPDDENUMMODESCALLBACK)(LPDDSURFACEDESC, LPVOID);
typedef BOOL (WINAPI* LPDDENUMCALLBACKA)(GUID*, LPSTR, LPSTR, LPVOID);

// ---- Direct3D 5
typedef float D3DVALUE, *LPD3DVALUE;
typedef DWORD D3DCOLOR, *LPD3DCOLOR;
typedef DWORD D3DMATERIALHANDLE, D3DTEXTUREHANDLE, D3DMATRIXHANDLE;
typedef D3DMATERIALHANDLE* LPD3DMATERIALHANDLE; typedef D3DTEXTUREHANDLE* LPD3DTEXTUREHANDLE; typedef D3DMATRIXHANDLE* LPD3DMATRIXHANDLE;
typedef DWORD D3DCOLORMODEL;
typedef enum _D3DPRIMITIVETYPE { D3DPT_POINTLIST = 1, D3DPT_LINELIST, D3DPT_LINESTRIP, D3DPT_TRIANGLELIST, D3DPT_TRIANGLESTRIP,
                                 D3DPT_TRIANGLEFAN, D3DPT_FORCE_DWORD = 0x7fffffff } D3DPRIMITIVETYPE;
typedef enum _D3DVERTEXTYPE { D3DVT_VERTEX = 1, D3DVT_LVERTEX, D3DVT_TLVERTEX, D3DVT_FORCE_DWORD = 0x7fffffff } D3DVERTEXTYPE;
typedef enum _D3DLIGHTTYPE { D3DLIGHT_POINT = 1, D3DLIGHT_SPOT, D3DLIGHT_DIRECTIONAL, D3DLIGHT_PARALLELPOINT,
                             D3DLIGHT_GLSPOT, D3DLIGHT_FORCE_DWORD = 0x7fffffff } D3DLIGHTTYPE;
typedef DWORD D3DRENDERSTATETYPE, D3DLIGHTSTATETYPE, D3DTRANSFORMSTATETYPE;   // (enums of 32 bits: their values are in consts.h)
typedef struct _D3DCOLORVALUE { union { D3DVALUE r, dvR; }; union { D3DVALUE g, dvG; }; union { D3DVALUE b, dvB; }; union { D3DVALUE a, dvA; }; } D3DCOLORVALUE, *LPD3DCOLORVALUE;
typedef struct _D3DVECTOR { union { D3DVALUE x, dvX; }; union { D3DVALUE y, dvY; }; union { D3DVALUE z, dvZ; }; } D3DVECTOR, *LPD3DVECTOR;
typedef struct _D3DMATRIX { D3DVALUE _11, _12, _13, _14, _21, _22, _23, _24, _31, _32, _33, _34, _41, _42, _43, _44; } D3DMATRIX, *LPD3DMATRIX;
typedef struct _D3DRECT { union { LONG x1, lX1; }; union { LONG y1, lY1; }; union { LONG x2, lX2; }; union { LONG y2, lY2; }; } D3DRECT, *LPD3DRECT;
typedef struct _D3DVIEWPORT { DWORD dwSize, dwX, dwY, dwWidth, dwHeight; D3DVALUE dvScaleX, dvScaleY, dvMaxX, dvMaxY, dvMinZ, dvMaxZ; } D3DVIEWPORT, *LPD3DVIEWPORT;
typedef struct _D3DVIEWPORT2 { DWORD dwSize, dwX, dwY, dwWidth, dwHeight; D3DVALUE dvClipX, dvClipY, dvClipWidth, dvClipHeight, dvMinZ, dvMaxZ; } D3DVIEWPORT2, *LPD3DVIEWPORT2;
typedef struct _D3DLIGHT {
    DWORD dwSize; D3DLIGHTTYPE dltType; D3DCOLORVALUE dcvColor; D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi;
} D3DLIGHT, *LPD3DLIGHT;
typedef struct _D3DLIGHT2 {
    DWORD dwSize; D3DLIGHTTYPE dltType; D3DCOLORVALUE dcvColor; D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi; DWORD dwFlags;
} D3DLIGHT2, *LPD3DLIGHT2;
typedef struct _D3DMATERIAL {
    DWORD dwSize;
    union { D3DCOLORVALUE diffuse, dcvDiffuse; }; union { D3DCOLORVALUE ambient, dcvAmbient; };
    union { D3DCOLORVALUE specular, dcvSpecular; }; union { D3DCOLORVALUE emissive, dcvEmissive; };
    union { D3DVALUE power, dvPower; };
    D3DTEXTUREHANDLE hTexture; DWORD dwRampSize;
} D3DMATERIAL, *LPD3DMATERIAL;
typedef struct _D3DTLVERTEX {
    union { D3DVALUE sx, dvSX; }; union { D3DVALUE sy, dvSY; }; union { D3DVALUE sz, dvSZ; }; union { D3DVALUE rhw, dvRHW; };
    union { D3DCOLOR color, dcColor; }; union { D3DCOLOR specular, dcSpecular; }; union { D3DVALUE tu, dvTU; }; union { D3DVALUE tv, dvTV; };
} D3DTLVERTEX, *LPD3DTLVERTEX;
typedef struct _D3DLVERTEX {
    union { D3DVALUE x, dvX; }; union { D3DVALUE y, dvY; }; union { D3DVALUE z, dvZ; }; DWORD dwReserved;
    union { D3DCOLOR color, dcColor; }; union { D3DCOLOR specular, dcSpecular; }; union { D3DVALUE tu, dvTU; }; union { D3DVALUE tv, dvTV; };
} D3DLVERTEX, *LPD3DLVERTEX;
typedef struct _D3DVERTEX {
    union { D3DVALUE x, dvX; }; union { D3DVALUE y, dvY; }; union { D3DVALUE z, dvZ; };
    union { D3DVALUE nx, dvNX; }; union { D3DVALUE ny, dvNY; }; union { D3DVALUE nz, dvNZ; }; union { D3DVALUE tu, dvTU; }; union { D3DVALUE tv, dvTV; };
} D3DVERTEX, *LPD3DVERTEX;
typedef struct _D3DTRANSFORMCAPS { DWORD dwSize, dwCaps; } D3DTRANSFORMCAPS;
typedef struct _D3DLIGHTINGCAPS { DWORD dwSize, dwCaps, dwLightingModel, dwNumLights; } D3DLIGHTINGCAPS;
typedef struct _D3DPrimCaps {
    DWORD dwSize, dwMiscCaps, dwRasterCaps, dwZCmpCaps, dwSrcBlendCaps, dwDestBlendCaps, dwAlphaCmpCaps, dwShadeCaps,
          dwTextureCaps, dwTextureFilterCaps, dwTextureBlendCaps, dwTextureAddressCaps, dwStippleWidth, dwStippleHeight;
} D3DPRIMCAPS;
typedef struct _D3DDeviceDesc {
    DWORD dwSize, dwFlags; D3DCOLORMODEL dcmColorModel; DWORD dwDevCaps; D3DTRANSFORMCAPS dtcTransformCaps;
    BOOL bClipping; D3DLIGHTINGCAPS dlcLightingCaps; D3DPRIMCAPS dpcLineCaps, dpcTriCaps;
    DWORD dwDeviceRenderBitDepth, dwDeviceZBufferBitDepth, dwMaxBufferSize, dwMaxVertexCount;
    DWORD dwMinTextureWidth, dwMinTextureHeight, dwMaxTextureWidth, dwMaxTextureHeight;
    DWORD dwMinStippleWidth, dwMaxStippleWidth, dwMinStippleHeight, dwMaxStippleHeight;
    DWORD dwMaxTextureRepeat, dwMaxTextureAspectRatio, dwMaxAnisotropy;
    D3DVALUE dvGuardBandLeft, dvGuardBandTop, dvGuardBandRight, dvGuardBandBottom, dvExtentsAdjust;
    DWORD dwStencilCaps, dwFVFCaps, dwTextureOpCaps; WORD wMaxTextureBlendStages, wMaxSimultaneousTextures;
} D3DDEVICEDESC, *LPD3DDEVICEDESC;
typedef struct _D3DSTATS { DWORD dwSize, dwTrianglesDrawn, dwLinesDrawn, dwPointsDrawn, dwSpansDrawn, dwVerticesProcessed; } D3DSTATS, *LPD3DSTATS;
typedef struct _D3DCLIPSTATUS { DWORD dwFlags, dwStatus; float minx, maxx, miny, maxy, minz, maxz; } D3DCLIPSTATUS, *LPD3DCLIPSTATUS;
typedef struct _D3DFINDDEVICESEARCH { DWORD dwSize, dwFlags; BOOL bHardware; D3DCOLORMODEL dcmColorModel; GUID guid; DWORD dwCaps; D3DPRIMCAPS dpcPrimCaps; } D3DFINDDEVICESEARCH, *LPD3DFINDDEVICESEARCH;
typedef struct _D3DFINDDEVICERESULT { DWORD dwSize; GUID guid; D3DDEVICEDESC ddHwDesc, ddSwDesc; } D3DFINDDEVICERESULT, *LPD3DFINDDEVICERESULT;
typedef struct _D3DExecuteBufferDesc { DWORD dwSize, dwFlags, dwCaps, dwBufferSize; void* lpData; } D3DEXECUTEBUFFERDESC, *LPD3DEXECUTEBUFFERDESC;
struct _D3DEXECUTEDATA; typedef struct _D3DEXECUTEDATA D3DEXECUTEDATA, *LPD3DEXECUTEDATA;   // (the execute buffers of Direct3D 3: the game draws without them)
struct _D3DTRANSFORMDATA; typedef struct _D3DTRANSFORMDATA D3DTRANSFORMDATA, *LPD3DTRANSFORMDATA;
struct _D3DLIGHTDATA; typedef struct _D3DLIGHTDATA D3DLIGHTDATA, *LPD3DLIGHTDATA;
struct _D3DPICKRECORD; typedef struct _D3DPICKRECORD D3DPICKRECORD, *LPD3DPICKRECORD;
typedef HRESULT (CALLBACK* LPD3DENUMDEVICESCALLBACK)(GUID*, LPSTR, LPSTR, LPD3DDEVICEDESC, LPD3DDEVICEDESC, LPVOID);
typedef HRESULT (CALLBACK* LPD3DENUMTEXTUREFORMATSCALLBACK)(LPDDSURFACEDESC, LPVOID);
typedef HRESULT (CALLBACK* LPD3DVALIDATECALLBACK)(LPVOID, DWORD);

// ---- DirectSound (9)
struct IDirectSound; struct IDirectSoundBuffer; struct IDirectSound3DBuffer; struct IDirectSound3DListener;
struct IDirectSoundNotify; struct IDirectSoundCapture; struct IDirectSoundCaptureBuffer;
typedef IDirectSound* LPDIRECTSOUND; typedef IDirectSoundBuffer* LPDIRECTSOUNDBUFFER; typedef LPDIRECTSOUNDBUFFER* LPLPDIRECTSOUNDBUFFER;
typedef IDirectSound3DBuffer* LPDIRECTSOUND3DBUFFER; typedef IDirectSound3DListener* LPDIRECTSOUND3DLISTENER;
typedef IDirectSoundNotify* LPDIRECTSOUNDNOTIFY; typedef IDirectSoundCapture* LPDIRECTSOUNDCAPTURE;
typedef IDirectSoundCaptureBuffer* LPDIRECTSOUNDCAPTUREBUFFER;
typedef const GUID* LPCGUID;
typedef struct _DSCAPS {
    DWORD dwSize, dwFlags, dwMinSecondarySampleRate, dwMaxSecondarySampleRate, dwPrimaryBuffers,
          dwMaxHwMixingAllBuffers, dwMaxHwMixingStaticBuffers, dwMaxHwMixingStreamingBuffers,
          dwFreeHwMixingAllBuffers, dwFreeHwMixingStaticBuffers, dwFreeHwMixingStreamingBuffers,
          dwMaxHw3DAllBuffers, dwMaxHw3DStaticBuffers, dwMaxHw3DStreamingBuffers,
          dwFreeHw3DAllBuffers, dwFreeHw3DStaticBuffers, dwFreeHw3DStreamingBuffers,
          dwTotalHwMemBytes, dwFreeHwMemBytes, dwMaxContigFreeHwMemBytes, dwUnlockTransferRateHwBuffers,
          dwPlayCpuOverheadSwBuffers, dwReserved1, dwReserved2;
} DSCAPS, *LPDSCAPS;
typedef struct _DSBCAPS { DWORD dwSize, dwFlags, dwBufferBytes, dwUnlockTransferRate, dwPlayCpuOverhead; } DSBCAPS, *LPDSBCAPS;
typedef struct _DSBUFFERDESC { DWORD dwSize, dwFlags, dwBufferBytes, dwReserved; LPWAVEFORMATEX lpwfxFormat; GUID guid3DAlgorithm; } DSBUFFERDESC, *LPDSBUFFERDESC;
typedef const DSBUFFERDESC* LPCDSBUFFERDESC;
typedef struct _DS3DBUFFER {
    DWORD dwSize; D3DVECTOR vPosition, vVelocity; DWORD dwInsideConeAngle, dwOutsideConeAngle; D3DVECTOR vConeOrientation;
    LONG lConeOutsideVolume; D3DVALUE flMinDistance, flMaxDistance; DWORD dwMode;
} DS3DBUFFER, *LPDS3DBUFFER;
typedef const DS3DBUFFER* LPCDS3DBUFFER;
typedef struct _DS3DLISTENER {
    DWORD dwSize; D3DVECTOR vPosition, vVelocity, vOrientFront, vOrientTop; D3DVALUE flDistanceFactor, flRolloffFactor, flDopplerFactor;
} DS3DLISTENER, *LPDS3DLISTENER;
typedef const DS3DLISTENER* LPCDS3DLISTENER;
typedef struct _DSBPOSITIONNOTIFY { DWORD dwOffset; HANDLE hEventNotify; } DSBPOSITIONNOTIFY, *LPDSBPOSITIONNOTIFY;
typedef const DSBPOSITIONNOTIFY* LPCDSBPOSITIONNOTIFY;
typedef struct _DSCCAPS { DWORD dwSize, dwFlags, dwFormats, dwChannels; } DSCCAPS, *LPDSCCAPS;
typedef struct _DSCBCAPS { DWORD dwSize, dwFlags, dwBufferBytes, dwReserved; } DSCBCAPS, *LPDSCBCAPS;
struct _DSCEFFECTDESC; typedef struct _DSCEFFECTDESC* LPDSCEFFECTDESC;
typedef struct _DSCBUFFERDESC { DWORD dwSize, dwFlags, dwBufferBytes, dwReserved; LPWAVEFORMATEX lpwfxFormat; DWORD dwFXCount; LPDSCEFFECTDESC lpDSCFXDesc; } DSCBUFFERDESC, *LPDSCBUFFERDESC;
typedef const DSCBUFFERDESC* LPCDSCBUFFERDESC;
typedef BOOL (CALLBACK* LPDSENUMCALLBACKA)(LPGUID, LPCSTR, LPCSTR, LPVOID);

#include "dx_interfaces.h"
