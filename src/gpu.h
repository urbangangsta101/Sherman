// Sherman - the graphics card, for the renderer (renderer.cpp): pictures, depth buffers, drawing,
// the screen. renderer.cpp says what to draw; a backend draws it: Direct3D 11 (gpu_d3d11.cpp),
// and an OpenGL one for the Linux build (Stage 2: docs/STAGE2.md). Nothing here is Direct3D's
// own: the backend translates.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace gpu {

struct Tex;                 // a picture (RGBA8); a render target can be multisampled
struct Depth;               // a depth buffer

// The vertex every draw uses (the game's three Direct3D 5 vertex types become this).
struct Vertex {
    float x, y, z, w;       // pre-transformed: screen x, y, z, 1/w; otherwise model x, y, z, 1
    float nx, ny, nz;       // the normal (unlit vertices)
    uint32_t diffuse;       // ARGB
    uint32_t specular;      // ARGB; alpha: the vertex's fog
    float u, v;
};
static_assert(sizeof(Vertex) == 44, "Vertex layout");

enum class Topology { Points, Lines, LineStrip, Triangles, TriangleStrip };
enum class Factor { Zero, One, SrcColor, InvSrcColor, SrcAlpha, InvSrcAlpha, DestAlpha, InvDestAlpha,
                    DestColor, InvDestColor, SrcAlphaSat };
enum class Cmp { Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always };
enum class Cull { None, Front, Back };          // which side is removed (front = clockwise)
enum class Address { Wrap, Mirror, Clamp, Border };
// the shader programs: the game's drawing (smooth or flat shading), and the 2D ones (a quad
// over a rectangle: a picture, a colour, the dim-screen stipple; the depth-of-field blur of the
// 3D view, from its picture and its depth buffer)
enum class Program { MainSmooth, MainFlat, Blit, Fill, Dim, Dof };

struct Blend {
    // Replace: no blending. Game: the colour blended by the game's factors (or replaced when
    // off); the alpha channel keeps the larger value (it records that something was drawn).
    // Over: alpha blending of a picture over another. NoWrite: nothing written.
    enum Mode { Replace, Game, Over, NoWrite } mode = Replace;
    bool enable = false;                        // (Game) blending on
    Factor src = Factor::One, dst = Factor::Zero;
};
struct DepthTest { bool test = false, write = false; Cmp func = Cmp::Always; };
struct Raster { Cull cull = Cull::None; bool wireframe = false; int bias = 0; };   // bias: in the depth buffer's units
struct Sampler { bool linear = false; Address u = Address::Clamp, v = Address::Clamp; int aniso = -1; };   // aniso -1: no mipmaps
struct Viewport { float TopLeftX, TopLeftY, Width, Height, MinDepth, MaxDepth; };
struct Rect { long left, top, right, bottom; };

// everything a draw needs besides its vertices
struct DrawCall {
    Program prog = Program::Blit;
    const void* consts = nullptr; uint32_t constSize = 0;   // the program's constants (renderer.cpp's CBDraw / CBQuad)
    Tex* tex = nullptr;                         // (none: plain white)
    Depth* depthTex = nullptr;                  // (Dof) the depth buffer read, made readable (DepthCreate)
    Sampler sampler;
    Blend blend; DepthTest depth; Raster raster;
    Viewport vp = {}; Rect scissor = {};
};

extern bool g_openGL;                           // (the Windows build: OpenGL in place of Direct3D 11)
bool Init(void* window, std::string& gpuName);  // the device and the screen's swap chain
bool Ready();
Tex* TexCreate(int w, int h, bool renderTarget, int samples = 1);   // cleared to black (a render target)
void TexDestroy(Tex* t);
int  TexSamples(Tex* t);                        // a render target's samples (1: not multisampled)
int  MsaaSupported(int want);                   // the most samples up to want for a 3D target (1: none)
void TexResolve(Tex* t);                        // a multisampled target: its drawing into the picture read from it
void TexUpload(Tex* t, const uint32_t* rgba, int pitchPixels);
bool TexRead(Tex* t, int x, int y, int w, int h, std::vector<uint32_t>& rgba);   // (the whole picture: 0, 0, its size)
void TexCopy(Tex* dst, int dx, int dy, Tex* src, int sx, int sy, int w, int h);
void TexCopyAll(Tex* dst, Tex* src);            // the same size
Tex* TexMipmapped(Tex* src, Tex* mips);         // src's mipmapped copy (made if mips is null, refreshed): null if not possible
Depth* DepthCreate(int w, int h, int samples, bool readable = false);  // cleared to 1; readable: by Dof
void DepthDestroy(Depth* d);
void SetTarget(Tex* rt, Depth* ds);             // rt null: the screen; ds only if its size is the target's
void ClearColor(Tex* rt, const float rgba[4]);  // rt null: the screen
void ClearDepth(Depth* d, float z);
void Draw(const DrawCall& s, Topology topo, const Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni);
void DrawQuad(const DrawCall& s);              // the 2D programs: one quad, from the constants
bool HasProgram(Program p);                     // (the dim-screen stipple and the depth of field are optional)
void ScreenSize(int& w, int& h);
bool ScreenResize(int w, int h);
int  Present(bool vsync, bool mayDrop);         // 0 shown, 1 dropped (the last frame still queued), -1 failed
uint32_t LastResult();                          // the backend's result code of the last failure (for the log)
bool ScreenRead(std::vector<uint32_t>& rgba, int& w, int& h);   // the frame about to be shown
bool DumpShaders(const char* path);             // (Direct3D: the build's precompiled shaders)

}  // namespace gpu
