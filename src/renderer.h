#pragma once
#include "common.h"
#include "gpu.h"

// A GPU copy of a DirectDraw surface (always RGBA8 on the GPU).
struct GpuTex {
    gpu::Tex* tex = nullptr;                  // (null: none yet)
    int w = 0, h = 0;
    bool renderTarget = false;
    uint32_t version = 1;                     // bumped whenever the contents change
    // mipmapped copy for 3D drawing with anisotropic filtering
    gpu::Tex* mipTex = nullptr; uint32_t mipVersion = 0;
    void Release();
};

struct GpuDepth {
    gpu::Depth* d = nullptr;
    int samples = 1;
    int w = 0, h = 0;
    void Release();
};

// Unified vertex fed to the GPU; all three D3D5 vertex types are converted into this.
typedef gpu::Vertex UVert;

// Light in view space, ready for the shader.
struct GpuLight {
    float diffuse[4];
    float specular[4];
    float ambient[4];
    float pos[4];          // view-space position, w = type (1 point, 2 spot, 3 directional)
    float dir[4];          // view-space direction, w = range
    float atten[4];        // a0,a1,a2, falloff
    float spot[4];         // cos(theta/2), cos(phi/2), enabled, 0
};

// All the render state needed to draw a primitive batch.
struct RState {
    // pipeline
    bool  zEnable = true, zWrite = true; DWORD zFunc = D3DCMP_LESSEQUAL;
    bool  blendEnable = false; DWORD srcBlend = D3DBLEND_ONE, dstBlend = D3DBLEND_ZERO;
    DWORD cull = D3DCULL_CCW;
    DWORD fill = D3DFILL_SOLID;
    bool  flat = false;
    float zBias = 0;
    // sampler
    DWORD magFilter = D3DFILTER_NEAREST, minFilter = D3DFILTER_NEAREST;
    DWORD addressU = D3DTADDRESS_WRAP, addressV = D3DTADDRESS_WRAP;
    // texture
    GpuTex* tex = nullptr; bool texHasAlpha = false; bool texHasKey = false;
    DWORD texBlend = D3DTBLEND_MODULATE;
    bool  colorKey = false;
    bool  alphaTest = false; DWORD alphaFunc = D3DCMP_ALWAYS; float alphaRef = 0;
    bool  specular = false;
    // fog
    bool  fogEnable = false; DWORD fogTableMode = D3DFOG_NONE;
    float fogStart = 0, fogEnd = 1, fogDensity = 1; uint32_t fogColor = 0;
    // vertex fog worked out by Direct3D itself (light states), for untransformed vertices
    DWORD vfogMode = D3DFOG_NONE; float vfogStart = 0, vfogEnd = 1, vfogDensity = 1;
    // transform (non-TL)
    int   vtype = 0;                       // 0 = TL, 1 = L (lit), 2 = unlit
    float wv[16], proj[16];
    float clip[4] = { -1, 1, 2, 2 };       // D3D5 clip volume: x, y, width, height
    float clipZ[2] = { 0, 1 };
    gpu::Viewport vp = {};                 // D3D5 viewport rect in render-target pixels
    // where the draw lands in the target, and how TL screen coordinates map to NDC
    gpu::Viewport outVP = {};              // the draw's viewport in the target (for transformed vertices)
    RECT scissor = {};
    float tl[4] = { 0, 0, 0, 0 };          // TL: ndc.x = x*tl[0]+tl[1], ndc.y = y*tl[2]+tl[3]
    bool  skyDome = false;                 // the cloud sky on a dome (parameters in wv / proj, see SkyDomeUV)
    bool  skyGradient = false;             // a painted sky gradient by height above the horizon (see SkyGradientUV)
    float skyG[12] = {};                   // world up, x, z in view space; w: steepness, half a texel, 0
    bool  water = false;                   // WATER: SHADER (see WaterShade): parameters in waterP
    // PIXEL LIGHTING (pixellight.cpp)
    bool  pixelLight = false;              // the vertex colours scaled pixel by pixel by the lights (see PixelLight)
    float waterP[24] = {};                 // [3] time, [7] ripple strength, [11] ripples per texture repeat
    // lighting (unlit vertices)
    bool  lighting = false;
    float ambient[4] = {0,0,0,0};
    float matDiffuse[4] = {1,1,1,1}, matAmbient[4] = {1,1,1,1}, matSpecular[4] = {0,0,0,0}, matEmissive[4] = {0,0,0,0};
    float matPower = 0;
    int   numLights = 0; GpuLight lights[8];
};

class Renderer {
public:
    bool Init(HWND hwnd);
    bool Ready() const { return gpu::Ready(); }

    bool CreateTex(GpuTex& t, int w, int h, bool renderTarget);
    bool CreateDepth(GpuDepth& d, int w, int h, int samples = 1, bool readable = false);
    void Upload(GpuTex& t, const uint32_t* rgba, int pitchPixels);
    bool Readback(GpuTex& t, std::vector<uint32_t>& out);   // out = w*h RGBA8
    bool ReadbackRect(GpuTex& t, const RECT& r, std::vector<uint32_t>& out);   // out = rect w*h RGBA8

    // Drawing into a render target
    void BindTarget(GpuTex* rt, GpuDepth* ds);
    void Draw(const RState& st, gpu::Topology topo, const UVert* v, UINT nv,
              const uint16_t* idx, UINT ni);
    void ClearDepth(GpuDepth* d, float z);
    void ClearRect(GpuTex* rt, GpuDepth* ds, const RECT* r, bool color, uint32_t argb, bool depth, float z);
    // 2D operations
    void Blit(GpuTex* dst, const RECT& dr, GpuTex* src, const RECT& sr, bool key, bool linear, bool keepAlpha = false);
    void Fill(GpuTex* dst, const RECT& dr, uint32_t argb);
    void Copy(GpuTex* dst, GpuTex* src);

    // Show a render target on screen. With a scene image, the 3D view is drawn full width
    // behind the 4:3 image (whose transparent pixels let it show through).
    HRESULT Present(GpuTex* src, bool vsync, GpuTex* scene = nullptr, float sceneTop = 0, float sceneHeight = 0, bool dimSides = false);
    void RequestScreenshot(const std::string& path) { m_shotPath = path; }   // the next frame shown, saved as a BMP
    void AllowDrop() { m_dropAllowed = true; }
    // Widescreen 3D view target
    bool EnsureScene(int w, int h);
    GpuTex* Scene() { return &m_scene; }
    GpuDepth* SceneDepth() { return &m_sceneDepth; }
    // How much wider / taller than the game's own 3D view the 3D picture is (1 = same)
    float WideFactor();
    float TallFactor();
    // true when missions draw their 3D view into the separate full-resolution target
    bool ExtendedView();
    bool WideView();                     // WIDESCREEN in effect (wider/taller 3D view)
    void SetMainViewHeight(int h) { if (h > 0) m_mainVH = h; }
    int MainViewHeight() const { return m_mainVH; }
    // The mission layout last shown (3D area of the game image -> screen), for the mouse
    bool FillLayout(RECT& area, double& scale) const { area = m_fillA; scale = m_fillS; return m_fillActive; }
    bool WideSceneShown() const { return m_wideScene; }     // the last picture was the widescreen 3D view (and the game's 2D over it)
    bool MissionViewShown() const { return m_missionView; } // the last picture was a mission's 3D view (in any layout), not a menu
    void ResolveScene();
    static float HudFactor();
    void SetMenuOverlay(GpuTex* t) { m_menuOverlay = t; }
    void SetVideoOverlay(GpuTex* t) { m_videoOverlay = t; }
    // the GOCODE MENU (gamepad.cpp / menu.cpp): its picture (drawn at GoCodeScale() screen pixels
    // per game pixel, gw x gh game pixels), the pointer (fractions of the screen) and its picture
    void SetGoCode(GpuTex* menu, int gw, int gh, bool pointer, float px, float py, GpuTex* cursor) {
        m_goTex = menu; m_goW = gw; m_goH = gh; m_goPtr = pointer; m_goPx = px; m_goPy = py; m_goCursor = cursor;
        if (!menu) m_goRect[0] = m_goRect[1] = m_goRect[2] = m_goRect[3] = 0;
    }
    float GoCodeScale();
    bool GoCodeRect(float r[4]) { if (!m_goTex || m_goRect[2] <= m_goRect[0]) return false; memcpy(r, m_goRect, sizeof m_goRect); return true; }
    void SetHudTop(int y, int bottom) { m_hudTop = y; m_hudBottom = bottom; }
    // the game's mouse pointer over its dialogs in the widescreen 3D view: its picture, and
    // where the game put it (game pixels; it can be outside the game's 640x480)
    void SetGamePointerImage(const uint32_t* rgba, int w, int h);
    void SetGamePointer(bool on, const RECT& at) { m_gpOn = on; m_gpAt = at; }
    bool GamePointerByGame() const { return m_gpOn; }
    // a pointer Sherman draws itself at a place in game pixels (gamepad.cpp: a dialog the game gives none)
    void ForcePointer(bool on, int gx, int gy) { m_forceOn = on; m_forceX = gx; m_forceY = gy; }
    bool GamePointerShown() const { return m_gpShown; }     // drawn by Sherman in the last picture
    void DrawGamePointer(double ax, double ay, double sx, double sy);
    RECT& VideoDst() { return m_videoDst; }
    float* VideoUV() { return m_videoUV; }
    int& VideoMode() { return m_videoMode; }
    void ResetScene() { m_scene.w = 0; }           // recreate the 3D target (anti-aliasing changed)
    // render resolution different from the window: picture drawn at that size, then fitted
    bool Virtual() const;
    void RealToVirtual(double& x, double& y);
    void VirtualToReal(double& x, double& y);
    void FitRect(RECT& r);                     // where the virtual picture lands in the window
    // size of small pre-projected 2D items in the 3D view (crosshair) relative to the 3D scale
    float TLScale() const { return m_tlScale; }
    int HudBand(int cw, int ch);
    void ClientSize(int& w, int& h);
    void LimitFrameRate();
    // Where the game image lands in the window (client pixels).
    void GetPresentRect(int gameW, int gameH, RECT& out);

private:
    void EnsureSwapchain();
    gpu::Tex* MipView(GpuTex* t);

    HWND m_hwnd = nullptr;
    int m_swapW = 0, m_swapH = 0;             // the frame being put together (the screen, or the chosen render resolution)
    bool m_screenOk = false;
    gpu::Tex* m_target = nullptr;             // where it is put together (null: the screen)

    int m_statReadbacks = 0, m_statUploads = 0;
    GpuTex m_scene; GpuDepth m_sceneDepth;
    // depth of field ([Display] DepthOfField): the 3D view's projection, seen while it was drawn
    // this frame (P._33, P._43 and P._22, each / P._34; the viewport's z range), and the blurred picture
    float m_dofP[3] = {}, m_dofZ[2] = { 0, 1 }, m_dofFov1 = 0; bool m_dofSeen = false;   // m_dofFov1: P._22 / P._34 of the widest view seen (not zoomed)
    GpuTex m_dofTex;
    GpuTex* DepthOfField(GpuTex* scene);
    int m_sceneSamples = 1;
    bool m_sceneDirty = false;
    int m_mainVH = 360;
    GpuTex m_overlay;
    GpuTex m_outTex;
    int m_hudTop = 0, m_hudBottom = 0;                        // see Surface::hudTop
    GpuTex m_gpTex; bool m_gpOn = false; RECT m_gpAt = {};    // see SetGamePointer
    bool m_forceOn = false; int m_forceX = 0, m_forceY = 0;   // see ForcePointer
    bool m_wideScene = false, m_gpShown = false;
    volatile bool m_missionView = false;
    GpuTex* m_videoOverlay = nullptr; RECT m_videoDst = {}; float m_videoUV[4] = { 0, 0, 1, 1 }; int m_videoMode = 0;   // a film's full-resolution picture, and where the game puts the film
    GpuTex* m_goTex = nullptr; GpuTex* m_goCursor = nullptr;
    int m_goW = 0, m_goH = 0; bool m_goPtr = false; float m_goPx = 0, m_goPy = 0;
    float m_goRect[4] = {}; float m_goScale = 0;
    void DrawGoCode();
    GpuTex* m_menuOverlay = nullptr;          // Sherman's settings over the Options screen                           // the picture at the chosen render resolution                          // game image widened to the screen shape (see Present)
    float m_tlScale = 1.0f;
    bool m_fillActive = false; RECT m_fillA = {}; double m_fillS = 1;
    void Factors(float& kx, float& ky);
    void DrawQuadEx(GpuTex* t, const RECT& dst, const float uv[4], bool blendOver);
    GpuTex* m_boundRT = nullptr;
    GpuDepth* m_boundDS = nullptr;
    bool m_dropAllowed = false;
    std::string m_shotPath;                  // a screenshot to take (F2)
    void SaveScreenshot();
};

extern Renderer g_rend;
// Renderer::Present's result when the frame was dropped (the previous one still queued: a 2D-only
// update that may skip a frame); the value is DXGI's for the same thing
static const HRESULT kPresentDropped = (HRESULT)0x887A000AL;
struct FrameCounters { long draws3d, blits, fills, clears, uploadPixels, creates, createPixels; };
extern FrameCounters g_cnt;
