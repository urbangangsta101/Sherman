// Sherman - the renderer's graphics card (gpu.h): Direct3D 11 (gpu_d3d11.cpp) or OpenGL
// (gpu_gl.cpp). The Windows build has both (OpenGL with Sherman.ini [Platform] Renderer=OpenGL,
// for testing); the Linux build only OpenGL.
#include "common.h"
#include "gpu.h"

#define GPU_FUNCS(X) \
    X(bool, Init, (void* window, std::string& gpuName), (window, gpuName)) \
    X(bool, Ready, (), ()) \
    X(Tex*, TexCreate, (int w, int h, bool renderTarget, int samples), (w, h, renderTarget, samples)) \
    X(void, TexDestroy, (Tex* t), (t)) \
    X(int, TexSamples, (Tex* t), (t)) \
    X(int, MsaaSupported, (int want), (want)) \
    X(void, TexResolve, (Tex* t), (t)) \
    X(void, TexUpload, (Tex* t, const uint32_t* rgba, int pitchPixels), (t, rgba, pitchPixels)) \
    X(bool, TexRead, (Tex* t, int x, int y, int w, int h, std::vector<uint32_t>& rgba), (t, x, y, w, h, rgba)) \
    X(void, TexCopy, (Tex* dst, int dx, int dy, Tex* src, int sx, int sy, int w, int h), (dst, dx, dy, src, sx, sy, w, h)) \
    X(void, TexCopyAll, (Tex* dst, Tex* src), (dst, src)) \
    X(Tex*, TexMipmapped, (Tex* src, Tex* mips), (src, mips)) \
    X(Depth*, DepthCreate, (int w, int h, int samples, bool readable), (w, h, samples, readable)) \
    X(void, DepthDestroy, (Depth* d), (d)) \
    X(void, SetTarget, (Tex* rt, Depth* ds), (rt, ds)) \
    X(void, ClearColor, (Tex* rt, const float rgba[4]), (rt, rgba)) \
    X(void, ClearDepth, (Depth* d, float z), (d, z)) \
    X(void, Draw, (const DrawCall& s, Topology topo, const Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni), (s, topo, v, nv, idx, ni)) \
    X(void, DrawQuad, (const DrawCall& s), (s)) \
    X(bool, HasProgram, (Program p), (p)) \
    X(void, ScreenSize, (int& w, int& h), (w, h)) \
    X(bool, ScreenResize, (int w, int h), (w, h)) \
    X(int, Present, (bool vsync, bool mayDrop), (vsync, mayDrop)) \
    X(uint32_t, LastResult, (), ()) \
    X(bool, ScreenRead, (std::vector<uint32_t>& rgba, int& w, int& h), (rgba, w, h)) \
    X(bool, DumpShaders, (const char* path), (path))

#define GPU_DECLARE(r, n, params, args) r n params;
namespace gpu_gl { using namespace gpu; GPU_FUNCS(GPU_DECLARE) }
#ifdef _WIN32
namespace gpu_d3d11 { using namespace gpu; GPU_FUNCS(GPU_DECLARE) }
#endif

namespace gpu {
bool g_openGL = false;
#ifdef _WIN32
#define GPU_DISPATCH(r, n, params, args) r n params { return g_openGL ? gpu_gl::n args : gpu_d3d11::n args; }
#else
#define GPU_DISPATCH(r, n, params, args) r n params { return gpu_gl::n args; }
#endif
GPU_FUNCS(GPU_DISPATCH)
}
