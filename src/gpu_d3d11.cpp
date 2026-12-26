// Sherman - the Direct3D 11 backend of the renderer (gpu.h): the graphics card through Direct3D
// 11 and the screen through a DXGI swap chain. The shaders are HLSL, compiled at start-up by the
// system's compiler, or Sherman's precompiled copies of them (shaders.inc) where there is none.
#include "common.h"
#define D3DCOLORVALUE_DEFINED   // d3dtypes.h already declared it
#include <d3d11.h>
#include <dxgi.h>
#include "gpu.h"
#include "platform.h"
#include <d3dcompiler.h>
#include <unordered_map>

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ------------------------------------------------------------------ shaders
static const char* kMainShader = R"HLSL(
struct LightT { float4 d; float4 s; float4 a; float4 pos; float4 dir; float4 att; float4 spot; };
cbuffer CB : register(b0) {
    row_major float4x4 WV;
    row_major float4x4 P;
    float4 Clip;      // x, y, width, height of the D3D5 clip volume
    float4 ClipZ;     // minZ, maxZ
    float4 RT;        // w, h, 1/w, 1/h
    float4 TL;        // TL screen -> NDC: x*TL.x+TL.y, y*TL.z+TL.w
    int4   Mode;      // vtype, texBlend, flags, alphaFunc
    float4 Alpha;     // alphaRef, fogStart, fogEnd, fogDensity
    float4 FogColor;
    int4   Fog;       // tableMode, vertexFog, lighting, numLights
    float4 Ambient;
    float4 MatD; float4 MatA; float4 MatS; float4 MatE; float4 MatPow;
    LightT L[8];
    float4 W[6];      // water (WaterShade)
};
Texture2D Tex : register(t0);
SamplerState Smp : register(s0);

#ifdef FLAT
#define INTERP nointerpolation
#else
#define INTERP
#endif

struct VSIn  { float4 pos : POSITION; float3 nrm : NORMAL; float4 dif : COLOR0; float4 spc : COLOR1; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : SV_Position; INTERP float4 dif : COLOR0; INTERP float4 spc : COLOR1;
               float2 uv : TEXCOORD0; float fog : TEXCOORD1; float depth : TEXCOORD2; float3 vp : TEXCOORD3;
               float3 lt : TEXCOORD4; float3 nv : TEXCOORD5; };
// PIXEL LIGHTING (pixellight.cpp): the map's lights at a view-space point with a normal (L[k]:
// pos view space, d colour, dir.w range); the same at the corners (interpolated) and at the
// pixel: the vertex colours are scaled by their ratio
float3 PixelLight(float3 p, float3 n) {
    float3 s = 0;
    int nl = (int)Fog.w;
    for (int k = 0; k < nl; k++) {
        float3 d = L[k].pos.xyz - p; float dist = length(d);
        float att = saturate(1.0 - dist / max(L[k].dir.w, 1.0));
        s += L[k].d.rgb * (att * att * max(dot(n, d / max(dist, 1e-3)), 0.0));
    }
    return s;
}

VSOut VSMain(VSIn i) {
    VSOut o;
    o.lt = 0; o.nv = 0;
    float4 dif = i.dif.zyxw;           // D3DCOLOR is stored B,G,R,A
    float4 spc = i.spc.zyxw;
    if (Mode.x == 0) {
        // pre-transformed (TL) vertex: screen x,y,z and reciprocal w
        float rhw = i.pos.w;
        float w = (rhw > 1e-8) ? 1.0 / rhw : 1.0;
        float nx = i.pos.x * TL.x + TL.y;
        float ny = i.pos.y * TL.z + TL.w;
        o.pos = float4(nx * w, ny * w, i.pos.z * w, w);
        o.depth = i.pos.z;
        o.vp = float3(0, 0, 0);
    } else {
        float4 vpos = mul(float4(i.pos.xyz, 1.0), WV);
        float4 c = mul(vpos, P);
        // map the D3D5 clip volume onto the D3D11 one
        float x = (c.x - Clip.x * c.w) * (2.0 / Clip.z) - c.w;
        float y = (c.y - (Clip.y - Clip.w) * c.w) * (2.0 / Clip.w) - c.w;
        float z = (c.z - ClipZ.x * c.w) / (ClipZ.y - ClipZ.x);
        o.pos = float4(x, y, z, c.w);
        o.depth = vpos.z;
        o.vp = vpos.xyz;
        if (Mode.x == 1 && (Mode.z & 2048)) {
            float3 n = normalize(mul(float4(i.nrm, 0.0), WV).xyz);
            if (dot(n, -vpos.xyz) < 0) n = -n;
            o.nv = n; o.lt = PixelLight(vpos.xyz, n);
        }
        if (Mode.x == 2) {
            // fixed-function lighting for untransformed, unlit vertices
            float3 n = normalize(mul(float4(i.nrm, 0.0), WV).xyz);
            float3 V = normalize(-vpos.xyz);
            float3 diff = MatE.rgb + Ambient.rgb * MatA.rgb;
            float3 spec = 0;
            if (Fog.z != 0) {
                int nl = (int)Fog.w;
                for (int k = 0; k < nl; k++) {
                    float3 Ld; float att = 1.0;
                    if (L[k].pos.w == 3.0) { Ld = -normalize(L[k].dir.xyz); }
                    else {
                        float3 d = L[k].pos.xyz - vpos.xyz; float dist = length(d); Ld = d / max(dist, 1e-6);
                        // (no 'continue': some HLSL compilers, e.g. Proton's, reject it here)
                        if (L[k].dir.w > 0 && dist > L[k].dir.w) att = 0;
                        else {
                            att = 1.0 / max(L[k].att.x + L[k].att.y * dist + L[k].att.z * dist * dist, 1e-6);
                            if (L[k].pos.w == 2.0) {
                                float rho = dot(-Ld, normalize(L[k].dir.xyz));
                                if (rho <= L[k].spot.y) att = 0;
                                else if (rho < L[k].spot.x) att *= pow(saturate((rho - L[k].spot.y) / max(L[k].spot.x - L[k].spot.y, 1e-6)), max(L[k].att.w, 0.001));
                            }
                        }
                    }
                    float ndl = saturate(dot(n, Ld));
                    diff += att * (L[k].a.rgb * MatA.rgb + ndl * L[k].d.rgb * MatD.rgb);
                    if (MatPow.x > 0 && ndl > 0) {
                        float3 H = normalize(Ld + V);
                        spec += att * pow(saturate(dot(n, H)), MatPow.x) * L[k].s.rgb * MatS.rgb;
                    }
                }
                dif = float4(saturate(diff), MatD.a);
                spc = float4(saturate(spec), spc.a);
            } else {
                dif = float4(1, 1, 1, 1);
            }
        }
    }
    o.dif = dif; o.spc = spc;
    o.uv = i.uv;
    o.fog = spc.a;
    if (Mode.x != 0 && ClipZ.z != 0) {
        float d = o.depth;                       // eye-space distance along the view
        if (ClipZ.z == 3) o.fog = (MatPow.w - d) / max(MatPow.w - MatPow.z, 1e-6);
        else if (ClipZ.z == 1) o.fog = exp(-ClipZ.w * d);
        else { float e = ClipZ.w * d; o.fog = exp(-e * e); }
        o.fog = saturate(o.fog);
    }
    return o;
}

bool AlphaPass(float a, int func, float ref) {
    if (func == 1) return false;
    if (func == 2) return a < ref;
    if (func == 3) return abs(a - ref) < (0.5 / 255.0);
    if (func == 4) return a <= ref;
    if (func == 5) return a > ref;
    if (func == 6) return abs(a - ref) >= (0.5 / 255.0);
    if (func == 7) return a >= ref;
    return true;
}

// The mission's cloud sky, on a dome fixed in the world (flag 64): each pixel's direction from
// the view (WV rows 1-3: the camera's rotation; WV._41/_42/_44 and P._13/_14: the projection's
// _11, _22, _34, _31 and _32, exactly as the scenery is projected) is turned into a world direction and mapped round the zenith (azimuthal: the zenith in the
// middle, the horizon at radius 1), scaled by WV._43, plus the layer's drift (P._11/_12).
float Atan2(float y, float x) {          // (not every shader compiler has atan2)
    float ax = abs(x), ay = abs(y);
    float a = min(ax, ay) / max(max(ax, ay), 1e-8);
    float q = a * a;
    float r = ((-0.0464964749 * q + 0.15931422) * q - 0.327622764) * q * a + a;
    if (ay > ax) r = 1.5707963 - r;
    if (x < 0) r = 3.14159265 - r;
    return y < 0 ? -r : r;
}
float2 SkyDomeUV(float2 px) {
    float2 ndc = float2(px.x * RT.z * 2.0 - 1.0, 1.0 - px.y * RT.w * 2.0);
    float3 dv = float3((ndc.x * WV._44 - P._13) / WV._41, (ndc.y * WV._44 - P._14) / WV._42, 1.0);
    float3 dw = float3(dot(dv, WV._11_12_13), dot(dv, WV._21_22_23), dot(dv, WV._31_32_33));
    float elev = Atan2(dw.y, length(dw.xz));
    float r = 1.0 - elev / 1.5707963;
    float az = Atan2(dw.x, dw.z);
    return float2(sin(az), cos(az)) * (r * WV._43) + float2(P._11, P._12);
}

// A painted sky gradient (flag 128; the game draws it on a few big flat triangles, a tent
// whose peak showed the picture's dark bottom edge): each pixel takes the picture's row for its
// height above the horizon, the same for every direction (row 0 overhead, the bottom row at the
// horizon, spread as the game's tent spreads it seen from its middle: L[0].d.w is its height
// over its radius), and its column for the compass direction. L[0].d/s/a: the world's up, x
// and z directions in view space; L[0].s.w: half a texel (the picture's rows are not wrapped).
float2 SkyGradientUV(float3 d) {
    float up = dot(d, L[0].d.xyz);
    float fx = dot(d, L[0].s.xyz), fz = dot(d, L[0].a.xyz);
    float hor = sqrt(fx * fx + fz * fz);
    float s = up > 0 ? up / (up + L[0].d.w * hor) : 0.0;
    float v = clamp(1.0 - s, L[0].s.w, 1.0 - L[0].s.w);
    return float2(frac(Atan2(fx, -fz) * 0.15915494), v);
}

// WATER: SHADER (flag 256): the water moves. Its surface ripples (a sum of waves moving across
// it, fixed to its texture as the game lays it on the water); the texture is seen through the
// ripples slightly bent, and their slopes catch the light a little more or less. Nothing is
// mirrored (no sky, no sun): the water keeps the game's own colour and lighting. Far away, where
// the ripples would be smaller than a few pixels (and show as a repeating pattern), they fade out.
// W[0].w time (s), W[1].w ripple strength, W[2].w ripples per texture repeat.
float2 WaterSlope(float2 p, float t) {
    // (direction, spatial frequency, speed) of each wave; slope = d(height)/d(p)
    const float3 wv[6] = { float3(0.80, 0.60, 1.00), float3(-0.45, 0.89, 1.70), float3(0.20, -0.98, 2.60),
                           float3(-0.93, -0.37, 3.70), float3(0.62, -0.78, 5.30), float3(0.99, 0.12, 7.90) };
    float2 g = 0;
    [unroll] for (int k = 0; k < 6; k++) {
        float2 d = wv[k].xy; float f = wv[k].z * 6.2831853;
        float ph = dot(d, p) * f + t * (1.3 + 0.55 * k);
        ph -= 6.2831853 * floor(ph * 0.15915494);   // (one turn: AMD's own sine and cosine are only right near 0)
        g += d * (cos(ph) / (1.0 + 0.9 * k));
    }
    return g * 0.35;
}
float3 WaterShade(float3 base, float2 g) {
    float shade = 1.0 + (g.x * 0.6 + g.y * 0.8) * 0.10 * W[1].w;   // (the light comes from one side)
    return base * shade;
}

float4 PSMain(VSOut i) : SV_Target {
    int flags = Mode.z;
    float4 dif = i.dif;
    if (flags & 2048) {
        float3 n = normalize(i.nv); if (dot(n, -i.vp) < 0) n = -n;
        float3 r = (PixelLight(i.vp, n) + 0.2) / (i.lt + 0.2);
        dif.rgb = min(dif.rgb * clamp(r, 0.25, 3.0), 1.0);
    }
    float4 c = dif;
    float2 wslope = 0;
    if (flags & 256) {
        float2 p = i.uv * W[2].w;
        float px = W[1].x == 3.0 ? 0.0 : length(fwidth(p));   // ripples per pixel here ([Debug] WaterTest: W[1].x, see d3d.cpp)
        wslope = W[1].x == 4.0 ? float2(0, 0) : WaterSlope(p, W[0].w) * saturate(1.25 - px * 5.0);
    }
    if (flags & 1) {
        float2 uv = (flags & 64) ? SkyDomeUV(i.pos.xy) : (flags & 128) ? SkyGradientUV(i.vp) : i.uv;
        if ((flags & 256) && W[1].x != 1.0) uv += wslope * 0.012;
        float4 t = (flags & 128) ? Tex.SampleLevel(Smp, uv, 0) : Tex.Sample(Smp, uv);
        bool hasAlpha = (flags & 2) != 0;
        // colour key: the key colour's texels have alpha 0. A texture with its own alpha
        // (a glow, smoke) keeps its soft edges: only the key's own texels go, not every texel
        // that is more than half see-through
        if ((flags & 8) && (flags & 4) && t.a < ((flags & 2) ? 0.02 : 0.5)) discard;
        if (!hasAlpha) t.a = 1.0;
        int b = Mode.y;
        if (b == 1)      c = t;                                                  // DECAL
        else if (b == 2) c = float4(t.rgb * dif.rgb, hasAlpha ? t.a : dif.a);    // MODULATE
        else if (b == 3) c = float4(lerp(dif.rgb, t.rgb, t.a), dif.a);          // DECALALPHA
        else if (b == 4) c = t * dif;                                            // MODULATEALPHA
        else if (b == 5) c = float4(t.rgb, dif.a);                               // DECALMASK
        else if (b == 6) c = float4(t.rgb * dif.rgb, dif.a);                     // MODULATEMASK
        else if (b == 7) c = t;                                                  // COPY
        else if (b == 8) c = float4(saturate(t.rgb + dif.rgb), dif.a);          // ADD
        else             c = float4(t.rgb * dif.rgb, hasAlpha ? t.a : dif.a);
    }
    if (flags & 32) c.rgb = saturate(c.rgb + i.spc.rgb);
    if ((flags & 256) && W[1].x != 2.0) c.rgb = WaterShade(c.rgb, wslope);
    if ((flags & 16) && !AlphaPass(c.a, Mode.w, Alpha.x)) discard;
    float f = 1.0;
    if (Fog.x == 3) f = (Alpha.z - i.depth) / max(Alpha.z - Alpha.y, 1e-6);
    else if (Fog.x == 1) f = exp(-Alpha.w * i.depth);
    else if (Fog.x == 2) { float d = Alpha.w * i.depth; f = exp(-d * d); }
    else if (Fog.y != 0) f = i.fog;
    if (Fog.x != 0 || Fog.y != 0) c.rgb = lerp(FogColor.rgb, c.rgb, saturate(f));
    return c;
}
)HLSL";

static const char* kQuadShader = R"HLSL(
cbuffer QCB : register(b1) { float4 Dst; float4 Src; float4 Color; int4 Flags; };
Texture2D Tex : register(t0);
SamplerState Smp : register(s0);
struct QOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
QOut VSQuad(uint id : SV_VertexID) {
    float2 k = float2((id & 1) ? 1.0 : 0.0, (id & 2) ? 1.0 : 0.0);
    QOut o;
    o.pos = float4(lerp(Dst.x, Dst.z, k.x), lerp(Dst.y, Dst.w, k.y), asfloat(Flags.z), 1.0);
    o.uv = float2(lerp(Src.x, Src.z, k.x), lerp(Src.y, Src.w, k.y));
    return o;
}
float4 PSBlit(QOut i) : SV_Target {
    float4 t = Tex.Sample(Smp, i.uv);
    if (Flags.x != 0 && t.a < 0.5) discard;
    return float4(t.rgb, Flags.y != 0 ? t.a : 1.0);
}
float4 PSFill(QOut i) : SV_Target { return Color; }
// The game's dim-screen stipple continued across the widescreen sides: a one-game-pixel
// checker in the same place and scale as the 4:3 picture, filtered the same way.
// Src = picture origin (x, y) and game-pixel size (x, y); Flags.x = parity, Flags.y = smooth.
float4 PSDim(QOut i) : SV_Target {
    float2 u = (i.pos.xy - Src.xy) / Src.zw;
    float a;
    if (Flags.y != 0) {
        float2 g = u - 0.5; float2 c = floor(g); float2 f = g - c;
        int s = (int)c.x + (int)c.y;
        float v0 = ((s & 1) == Flags.x) ? 1.0 : 0.0, v1 = 1.0 - v0;
        a = v0 * (1 - f.x) * (1 - f.y) + v1 * f.x * (1 - f.y) + v1 * (1 - f.x) * f.y + v0 * f.x * f.y;
    } else {
        float2 c = floor(u);
        a = ((((int)c.x + (int)c.y) & 1) == Flags.x) ? 1.0 : 0.0;
    }
    return float4(Color.rgb, a * Color.a);
}
)HLSL";

// Depth of field (renderer.cpp, [Display] DepthOfField): the 3D view blurred with distance, from
// its picture (t0) and its depth buffer (t1, multisampled or not). Distances are the game's own
// view-space ones: depth d gives A / (d * S + C) (Color.x, .z, .y). The focus is the nearest of a
// few points at the middle of the view (the crosshair), so what is aimed at stays sharp, in the
// scope's zoom too; the blur starts at the focus times Flags.w, never nearer than Color.w, and is
// full Flags.y further on; Flags.x is the largest blur radius in pixels.
static const char* kDofShader = R"HLSL(
cbuffer QCB : register(b1) { float4 Dst; float4 Src; float4 Color; int4 Flags; };
Texture2D Tex : register(t0);
SamplerState Smp : register(s0);
#ifdef DEPTH_MS
Texture2DMS<float> Dep : register(t1);
float RawDepth(int2 p) { return Dep.Load(p, 0); }
#else
Texture2D<float> Dep : register(t1);
float RawDepth(int2 p) { return Dep.Load(int3(p, 0)); }
#endif
struct QOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
float ViewDepth(float2 uv, float2 size) {
    int2 p = int2(clamp(uv * size, float2(0, 0), size - 1.0));
    return Color.x / (RawDepth(p) * Color.z + Color.y);
}
float Radius(float z, float sharp) {
    float t = saturate((z - sharp) / asfloat(Flags.y));
    return t * t * (3.0 - 2.0 * t) * asfloat(Flags.x);
}
float4 PSDof(QOut i) : SV_Target {
    float2 size; Tex.GetDimensions(size.x, size.y);
    float2 c = (Src.xy + Src.zw) * 0.5;
    float2 e = 3.0 / size;                  // (a few pixels round the crosshair's middle)
    float f = ViewDepth(c, size);
    f = min(f, ViewDepth(c + float2(e.x, 0.0), size));
    f = min(f, ViewDepth(c - float2(e.x, 0.0), size));
    f = min(f, ViewDepth(c + float2(0.0, e.y), size));
    f = min(f, ViewDepth(c - float2(0.0, e.y), size));
    float sharp = max(f * asfloat(Flags.w), Color.w);
    float4 c0 = Tex.Sample(Smp, i.uv);
    float r = Radius(ViewDepth(i.uv, size), sharp);
    if (r < 0.5) return c0;
    float2 px = 1.0 / size;
    float3 sum = c0.rgb; float wsum = 1.0;
    [loop] for (int k = 0; k < 24; k++) {
        float a = k * 2.39996323;
        float d = sqrt((k + 0.5) / 24.0) * r;
        float2 uv = i.uv + float2(cos(a), sin(a)) * d * px;
        float w = saturate(Radius(ViewDepth(uv, size), sharp) - d + 1.0);   // (sharper things in front don't spread)
        sum += Tex.Sample(Smp, uv).rgb * w; wsum += w;
    }
    return float4(sum / wsum, c0.a);
}
)HLSL";

typedef HRESULT(WINAPI* PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                         LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
static PFN_D3DCompile s_compile = nullptr;

// Shaders are compiled at start-up with the system's HLSL compiler. As a fallback (no
// compiler, or one that rejects something, as Proton's has) Sherman carries the same shaders
// precompiled; the build makes them by running "Sherman.exe --dump-shaders".
struct ShaderBlob { const char* key; const unsigned char* data; unsigned size; };
#ifdef HAVE_SHADER_BLOBS
#include "shaders.inc"
#else
static const ShaderBlob kShaderBlobs[1] = { { nullptr, nullptr, 0 } };
static const int kShaderBlobCount = 0;
#endif

struct ShaderDef { const char** src; const char* entry; const char* target; const char* define; };
static const ShaderDef kShaderDefs[] = {
    { &kMainShader, "VSMain", "vs_4_0", "SMOOTH" }, { &kMainShader, "PSMain", "ps_4_0", "SMOOTH" },
    { &kMainShader, "VSMain", "vs_4_0", "FLAT" },   { &kMainShader, "PSMain", "ps_4_0", "FLAT" },
    { &kQuadShader, "VSQuad", "vs_4_0", nullptr },  { &kQuadShader, "PSBlit", "ps_4_0", nullptr },
    { &kQuadShader, "PSFill", "ps_4_0", nullptr },  { &kQuadShader, "PSDim", "ps_4_0", nullptr },
    { &kDofShader, "PSDof", "ps_4_1", "DEPTH_MS" },  { &kDofShader, "PSDof", "ps_4_0", "DEPTH_SS" },
};
static const int kShaderDefCount = sizeof kShaderDefs / sizeof kShaderDefs[0];
static std::string ShaderKey(const ShaderDef& d) { return std::string(d.entry) + "_" + (d.define ? d.define : "X"); }

static bool LoadCompiler() {
    if (s_compile) return true;
    const char* dlls[] = { "d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll" };
    for (const char* d : dlls) {
        void* m = plat::LibraryLoad(d);
        if (m && (s_compile = (PFN_D3DCompile)plat::LibrarySymbol(m, "D3DCompile"))) { Log("using %s", d); return true; }
    }
    return false;
}

static bool CompileDef(const ShaderDef& d, std::vector<uint8_t>& code, bool allowBlob) {
    if (LoadCompiler()) {
        D3D_SHADER_MACRO macros[2] = {};
        if (d.define) { macros[0].Name = d.define; macros[0].Definition = "1"; }
        ID3DBlob *out = nullptr, *err = nullptr;
        HRESULT hr = s_compile(*d.src, strlen(*d.src), "sherman", macros, nullptr, d.entry, d.target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &err);
        if (SUCCEEDED(hr) && out) {
            code.assign((const uint8_t*)out->GetBufferPointer(), (const uint8_t*)out->GetBufferPointer() + out->GetBufferSize());
            SafeRelease(out); SafeRelease(err);
            return true;
        }
        Log("shader compile failed (%s %s): 0x%08lx %s", d.entry, d.target, hr, err ? (const char*)err->GetBufferPointer() : "");
        SafeRelease(out); SafeRelease(err);
    }
    if (!allowBlob) return false;
    std::string key = ShaderKey(d);
    for (int i = 0; i < kShaderBlobCount; i++)
        if (key == kShaderBlobs[i].key) {
            code.assign(kShaderBlobs[i].data, kShaderBlobs[i].data + kShaderBlobs[i].size);
            LogOnce("blobs", "using Sherman's precompiled shaders");
            return true;
        }
    Log("ERROR: no shader %s available", key.c_str());
    return false;
}

// build step: write the precompiled shaders as C arrays
namespace gpu_d3d11 { bool DumpShaders(const char* path); }
bool gpu_d3d11::DumpShaders(const char* path) {
    FILE* f = fopen(path, "w");
    if (!f) return false;
    bool ok = true;
    std::vector<std::string> names;
    for (const auto& d : kShaderDefs) {
        std::vector<uint8_t> code;
        if (!CompileDef(d, code, false)) { ok = false; continue; }
        std::string n = "kBlob_" + ShaderKey(d);
        fprintf(f, "static const unsigned char %s[%u] = {", n.c_str(), (unsigned)code.size());
        for (size_t i = 0; i < code.size(); i++) fprintf(f, "%s%u", i ? "," : "", code[i]);
        fprintf(f, "};\n");
        names.push_back(ShaderKey(d));
    }
    fprintf(f, "static const ShaderBlob kShaderBlobs[] = {\n");
    for (auto& n : names) fprintf(f, "  { \"%s\", kBlob_%s, sizeof kBlob_%s },\n", n.c_str(), n.c_str(), n.c_str());
    fprintf(f, "};\nstatic const int kShaderBlobCount = %d;\n", (int)names.size());
    fclose(f);
    return ok;
}


// ------------------------------------------------------------------ the backend
namespace {
struct DxTex {
    ID3D11Texture2D* tex = nullptr;           // the picture (read, sampled)
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;    // where drawing goes: the picture, or its multisampled copy
    ID3D11Texture2D* ms = nullptr;            // (multisampled: drawn into, resolved into tex)
    int w = 0, h = 0, samples = 1;
};
struct DxDepth {
    ID3D11Texture2D* tex = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;  // (readable: the depth of field reads it)
    int w = 0, h = 0, samples = 1;
};
inline DxTex* T(gpu::Tex* t) { return (DxTex*)t; }
inline DxDepth* D(gpu::Depth* d) { return (DxDepth*)d; }
}

namespace {
ID3D11Device* s_dev = nullptr;
ID3D11DeviceContext* s_ctx = nullptr;
IDXGISwapChain* s_swap = nullptr;
ID3D11RenderTargetView* s_backRTV = nullptr;
int s_swapW = 0, s_swapH = 0;
ID3D11VertexShader* s_vs[2] = {};             // [flat]
ID3D11PixelShader* s_ps[2] = {};
ID3D11InputLayout* s_layout = nullptr;
ID3D11VertexShader* s_quadVS = nullptr;
ID3D11PixelShader* s_blitPS = nullptr;
ID3D11PixelShader* s_fillPS = nullptr;
ID3D11PixelShader* s_dimPS = nullptr;
ID3D11PixelShader* s_dofPS[2] = {};           // [multisampled depth]
ID3D11Buffer* s_cb[2] = {};                   // the constants: b0 (main programs), b1 (quads)
UINT s_cbSize[2] = {};
ID3D11Buffer* s_vb = nullptr; UINT s_vbSize = 0, s_vbPos = 0;
ID3D11Buffer* s_ib = nullptr; UINT s_ibSize = 0, s_ibPos = 0;
ID3D11Texture2D* s_staging = nullptr; int s_stagW = 0, s_stagH = 0;
ID3D11Texture2D* s_stagingSmall = nullptr; int s_ssW = 0, s_ssH = 0;
ID3D11Texture2D* s_white = nullptr; ID3D11ShaderResourceView* s_whiteSRV = nullptr;
ID3D11BlendState* s_overBlend = nullptr;
ID3D11BlendState* s_noWrite = nullptr;
HRESULT s_lastHr = S_OK;
std::unordered_map<uint64_t, ID3D11BlendState*> s_blendCache;
std::unordered_map<uint64_t, ID3D11DepthStencilState*> s_depthCache;
std::unordered_map<uint64_t, ID3D11RasterizerState*> s_rasterCache;
std::unordered_map<uint64_t, ID3D11SamplerState*> s_samplerCache;

bool CreateShaders() {
    std::vector<uint8_t> code[kShaderDefCount];
    for (int i = 0; i < kShaderDefCount; i++)
        if (!CompileDef(kShaderDefs[i], code[i], true) && i < 7) return false;   // the dim shader is optional
    for (int flat = 0; flat < 2; flat++) {
        auto& vs = code[flat * 2]; auto& ps = code[flat * 2 + 1];
        s_dev->CreateVertexShader(vs.data(), vs.size(), nullptr, &s_vs[flat]);
        s_dev->CreatePixelShader(ps.data(), ps.size(), nullptr, &s_ps[flat]);
        if (!s_layout) {
            D3D11_INPUT_ELEMENT_DESC el[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM,     0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR",    1, DXGI_FORMAT_R8G8B8A8_UNORM,     0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            };
            if (FAILED(s_dev->CreateInputLayout(el, 5, vs.data(), vs.size(), &s_layout))) {
                Log("ERROR: CreateInputLayout failed"); return false;
            }
        }
    }
    s_dev->CreateVertexShader(code[4].data(), code[4].size(), nullptr, &s_quadVS);
    s_dev->CreatePixelShader(code[5].data(), code[5].size(), nullptr, &s_blitPS);
    s_dev->CreatePixelShader(code[6].data(), code[6].size(), nullptr, &s_fillPS);
    if (!code[7].empty()) s_dev->CreatePixelShader(code[7].data(), code[7].size(), nullptr, &s_dimPS);
    if (!code[8].empty()) s_dev->CreatePixelShader(code[8].data(), code[8].size(), nullptr, &s_dofPS[1]);
    if (!code[9].empty()) s_dev->CreatePixelShader(code[9].data(), code[9].size(), nullptr, &s_dofPS[0]);
    if (!s_vs[0] || !s_ps[0] || !s_quadVS || !s_blitPS || !s_fillPS) { Log("ERROR: shader creation failed"); return false; }
    return true;
}

D3D11_BLEND MapFactor(gpu::Factor f) {
    switch (f) {
    case gpu::Factor::Zero: return D3D11_BLEND_ZERO;
    case gpu::Factor::One: return D3D11_BLEND_ONE;
    case gpu::Factor::SrcColor: return D3D11_BLEND_SRC_COLOR;
    case gpu::Factor::InvSrcColor: return D3D11_BLEND_INV_SRC_COLOR;
    case gpu::Factor::SrcAlpha: return D3D11_BLEND_SRC_ALPHA;
    case gpu::Factor::InvSrcAlpha: return D3D11_BLEND_INV_SRC_ALPHA;
    case gpu::Factor::DestAlpha: return D3D11_BLEND_DEST_ALPHA;
    case gpu::Factor::InvDestAlpha: return D3D11_BLEND_INV_DEST_ALPHA;
    case gpu::Factor::DestColor: return D3D11_BLEND_DEST_COLOR;
    case gpu::Factor::InvDestColor: return D3D11_BLEND_INV_DEST_COLOR;
    case gpu::Factor::SrcAlphaSat: return D3D11_BLEND_SRC_ALPHA_SAT;
    }
    return D3D11_BLEND_ONE;
}
// (the game's blending: the alpha channel only records "something was drawn here", keeping the
// larger value, which the widescreen composition relies on)
ID3D11BlendState* GameBlend(const gpu::Blend& b) {
    uint64_t key = (b.enable ? 1ull : 0ull) | ((uint64_t)b.src << 8) | ((uint64_t)b.dst << 16);
    auto it = s_blendCache.find(key);
    if (it != s_blendCache.end()) return it->second;
    D3D11_BLEND_DESC bd = {};
    auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    if (b.enable) { rt.SrcBlend = MapFactor(b.src); rt.DestBlend = MapFactor(b.dst); }
    else { rt.SrcBlend = D3D11_BLEND_ONE; rt.DestBlend = D3D11_BLEND_ZERO; }
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE; rt.DestBlendAlpha = D3D11_BLEND_ONE; rt.BlendOpAlpha = D3D11_BLEND_OP_MAX;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* s = nullptr;
    s_dev->CreateBlendState(&bd, &s);
    s_blendCache[key] = s;
    return s;
}
void SetBlend(const gpu::Blend& b) {
    float bf[4] = { 0, 0, 0, 0 };
    switch (b.mode) {
    case gpu::Blend::Replace: s_ctx->OMSetBlendState(nullptr, bf, 0xFFFFFFFF); break;   // (plain replace, alpha included)
    case gpu::Blend::Game: s_ctx->OMSetBlendState(GameBlend(b), bf, 0xFFFFFFFF); break;
    case gpu::Blend::Over:
        if (!s_overBlend) {
            D3D11_BLEND_DESC bd = {};
            auto& r = bd.RenderTarget[0];
            r.BlendEnable = TRUE;
            r.SrcBlend = D3D11_BLEND_SRC_ALPHA; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
            r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_ZERO; r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            s_dev->CreateBlendState(&bd, &s_overBlend);
        }
        s_ctx->OMSetBlendState(s_overBlend, bf, 0xFFFFFFFF); break;
    case gpu::Blend::NoWrite:
        if (!s_noWrite) { D3D11_BLEND_DESC bd = {}; bd.RenderTarget[0].RenderTargetWriteMask = 0; s_dev->CreateBlendState(&bd, &s_noWrite); }
        s_ctx->OMSetBlendState(s_noWrite, bf, 0xFFFFFFFF); break;
    }
}

D3D11_COMPARISON_FUNC MapCmp(gpu::Cmp f) {
    switch (f) {
    case gpu::Cmp::Never: return D3D11_COMPARISON_NEVER;
    case gpu::Cmp::Less: return D3D11_COMPARISON_LESS;
    case gpu::Cmp::Equal: return D3D11_COMPARISON_EQUAL;
    case gpu::Cmp::LessEqual: return D3D11_COMPARISON_LESS_EQUAL;
    case gpu::Cmp::Greater: return D3D11_COMPARISON_GREATER;
    case gpu::Cmp::NotEqual: return D3D11_COMPARISON_NOT_EQUAL;
    case gpu::Cmp::GreaterEqual: return D3D11_COMPARISON_GREATER_EQUAL;
    case gpu::Cmp::Always: return D3D11_COMPARISON_ALWAYS;
    }
    return D3D11_COMPARISON_LESS_EQUAL;
}
ID3D11DepthStencilState* GetDepth(const gpu::DepthTest& d) {
    uint64_t key = (d.test ? 1 : 0) | (d.write ? 2 : 0) | ((uint64_t)d.func << 4);
    auto it = s_depthCache.find(key);
    if (it != s_depthCache.end()) return it->second;
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = d.test || d.write;
    dd.DepthWriteMask = d.write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = d.test ? MapCmp(d.func) : D3D11_COMPARISON_ALWAYS;
    ID3D11DepthStencilState* s = nullptr;
    s_dev->CreateDepthStencilState(&dd, &s);
    s_depthCache[key] = s;
    return s;
}
ID3D11RasterizerState* GetRaster(const gpu::Raster& r) {
    uint64_t key = (uint64_t)r.cull | ((uint64_t)r.wireframe << 4) | ((uint64_t)(uint32_t)r.bias << 8);
    auto it = s_rasterCache.find(key);
    if (it != s_rasterCache.end()) return it->second;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = r.wireframe ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
    // FrontCounterClockwise = FALSE: clockwise triangles are the front
    rd.CullMode = r.cull == gpu::Cull::None ? D3D11_CULL_NONE : (r.cull == gpu::Cull::Front ? D3D11_CULL_FRONT : D3D11_CULL_BACK);
    rd.FrontCounterClockwise = FALSE;
    rd.DepthBias = r.bias;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    ID3D11RasterizerState* s = nullptr;
    s_dev->CreateRasterizerState(&rd, &s);
    s_rasterCache[key] = s;
    return s;
}
D3D11_TEXTURE_ADDRESS_MODE MapAddr(gpu::Address a) {
    switch (a) {
    case gpu::Address::Mirror: return D3D11_TEXTURE_ADDRESS_MIRROR;
    case gpu::Address::Clamp: return D3D11_TEXTURE_ADDRESS_CLAMP;
    case gpu::Address::Border: return D3D11_TEXTURE_ADDRESS_BORDER;
    case gpu::Address::Wrap: break;
    }
    return D3D11_TEXTURE_ADDRESS_WRAP;
}
ID3D11SamplerState* GetSampler(const gpu::Sampler& sm) {
    // aniso: -1 = no mipmaps (2D), 0/1 = trilinear, 2-16 = anisotropic
    uint64_t key = (sm.linear ? 1 : 0) | ((uint64_t)sm.u << 4) | ((uint64_t)sm.v << 8) | ((uint64_t)(sm.aniso + 1) << 16);
    auto it = s_samplerCache.find(key);
    if (it != s_samplerCache.end()) return it->second;
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = sm.linear ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (sm.linear && sm.aniso >= 2) sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.AddressU = MapAddr(sm.u); sd.AddressV = MapAddr(sm.v); sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxAnisotropy = sm.aniso >= 2 ? sm.aniso : 1; sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MinLOD = 0; sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* s = nullptr;
    s_dev->CreateSamplerState(&sd, &s);
    s_samplerCache[key] = s;
    return s;
}
void SetConstants(int slot, const void* data, uint32_t size) {
    if (!s_cb[slot] || s_cbSize[slot] != size) {
        SafeRelease(s_cb[slot]);
        D3D11_BUFFER_DESC bd = {};
        bd.Usage = D3D11_USAGE_DYNAMIC; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.ByteWidth = size;
        s_dev->CreateBuffer(&bd, nullptr, &s_cb[slot]);
        s_cbSize[slot] = size;
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (s_cb[slot] && SUCCEEDED(s_ctx->Map(s_cb[slot], 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        memcpy(ms.pData, data, size);
        s_ctx->Unmap(s_cb[slot], 0);
    }
}
void UpdateVB(const gpu::Vertex* v, UINT nv, const uint16_t* idx, UINT ni, UINT& vOff, UINT& iOff) {
    UINT vbytes = nv * sizeof(gpu::Vertex);
    if (vbytes > s_vbSize) {
        SafeRelease(s_vb);
        s_vbSize = vbytes * 2 > 1 << 20 ? vbytes * 2 : 1 << 20;
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = s_vbSize; bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        s_dev->CreateBuffer(&bd, nullptr, &s_vb); s_vbPos = s_vbSize;
    }
    D3D11_MAP mt = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (s_vbPos + vbytes > s_vbSize) { mt = D3D11_MAP_WRITE_DISCARD; s_vbPos = 0; }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(s_ctx->Map(s_vb, 0, mt, 0, &ms))) {
        memcpy((uint8_t*)ms.pData + s_vbPos, v, vbytes);
        s_ctx->Unmap(s_vb, 0);
    }
    vOff = s_vbPos; s_vbPos += vbytes;
    iOff = 0;
    if (idx && ni) {
        UINT ibytes = (ni * 2 + 3) & ~3u;
        if (ibytes > s_ibSize) {
            SafeRelease(s_ib);
            s_ibSize = ibytes * 2 > 1 << 18 ? ibytes * 2 : 1 << 18;
            D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = s_ibSize; bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            s_dev->CreateBuffer(&bd, nullptr, &s_ib); s_ibPos = s_ibSize;
        }
        D3D11_MAP imt = D3D11_MAP_WRITE_NO_OVERWRITE;
        if (s_ibPos + ibytes > s_ibSize) { imt = D3D11_MAP_WRITE_DISCARD; s_ibPos = 0; }
        if (SUCCEEDED(s_ctx->Map(s_ib, 0, imt, 0, &ms))) {
            memcpy((uint8_t*)ms.pData + s_ibPos, idx, ni * 2);
            s_ctx->Unmap(s_ib, 0);
        }
        iOff = s_ibPos; s_ibPos += ibytes;
    }
}
void SetViewScissor(const gpu::Viewport& v, const gpu::Rect& r) {
    D3D11_VIEWPORT vp = { v.TopLeftX, v.TopLeftY, v.Width, v.Height, v.MinDepth, v.MaxDepth };
    D3D11_RECT sc = { (LONG)r.left, (LONG)r.top, (LONG)r.right, (LONG)r.bottom };
    s_ctx->RSSetViewports(1, &vp); s_ctx->RSSetScissorRects(1, &sc);
}
}  // namespace

namespace gpu_d3d11 {
using namespace gpu;

bool Init(void* window, std::string& gpuName) {
    if (s_dev) return true;
    HWND hwnd = (HWND)window;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, &s_dev, &got, &s_ctx);
    if (FAILED(hr)) {
        Log("hardware device failed (0x%08lx), trying WARP", hr);
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3,
                               D3D11_SDK_VERSION, &s_dev, &got, &s_ctx);
    }
    if (FAILED(hr)) { Log("ERROR: D3D11CreateDevice failed 0x%08lx", hr); return false; }
    Log("D3D11 device created, feature level 0x%x", got);

    if (!CreateShaders()) { SafeRelease(s_ctx); SafeRelease(s_dev); return false; }

    uint32_t white = 0xFFFFFFFF;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { &white, 4, 4 };
    s_dev->CreateTexture2D(&td, &sd, &s_white);
    s_dev->CreateShaderResourceView(s_white, nullptr, &s_whiteSRV);

    // swap chain on the game window
    IDXGIDevice* dxgiDev = nullptr; IDXGIAdapter* adapter = nullptr; IDXGIFactory* factory = nullptr;
    s_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev);
    dxgiDev->GetAdapter(&adapter);
    adapter->GetParent(__uuidof(IDXGIFactory), (void**)&factory);
    DXGI_ADAPTER_DESC ad; adapter->GetDesc(&ad);
    char name[128]; plat::WideToUtf8(ad.Description, name, sizeof name);
    gpuName = name;

    int32_t rc[4] = { 0, 0, 0, 0 }; plat::WindowClientRect(hwnd, rc);
    DXGI_SWAP_CHAIN_DESC scd = {};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = rc[2] > 0 ? rc[2] : 640;
    scd.BufferDesc.Height = rc[3] > 0 ? rc[3] : 480;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    // flip model (Windows 10+) gives the lowest latency; fall back to the older blit model
    scd.SwapEffect = (DXGI_SWAP_EFFECT)4;    // DXGI_SWAP_EFFECT_FLIP_DISCARD
    // under Wine (Linux/SteamOS) the flip model can stall each present; the blit model does not
    bool wine = plat::RunningOnWine();
    hr = wine ? E_FAIL : factory->CreateSwapChain(s_dev, &scd, &s_swap);
    if (FAILED(hr)) {
        Log("flip-model swap chain unavailable (0x%08lx), using blit model", hr);
        scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChain(s_dev, &scd, &s_swap);
    } else Log("flip-model swap chain");
    if (SUCCEEDED(hr)) factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    factory->Release(); adapter->Release(); dxgiDev->Release();
    if (FAILED(hr)) { Log("ERROR: CreateSwapChain failed 0x%08lx", hr); return false; }
    s_swapW = s_swapH = 0;
    return true;
}
bool Ready() { return s_dev != nullptr; }

Tex* TexCreate(int w, int h, bool renderTarget, int samples) {
    DxTex* t = new DxTex;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w > 0 ? w : 1; td.Height = h > 0 ? h : 1;
    td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (renderTarget ? D3D11_BIND_RENDER_TARGET : 0);
    if (FAILED(s_dev->CreateTexture2D(&td, nullptr, &t->tex))) { Log("ERROR: CreateTexture2D %dx%d", w, h); delete t; return nullptr; }
    s_dev->CreateShaderResourceView(t->tex, nullptr, &t->srv);
    float black[4] = { 0, 0, 0, 1 };
    if (renderTarget) {
        s_dev->CreateRenderTargetView(t->tex, nullptr, &t->rtv);
        s_ctx->ClearRenderTargetView(t->rtv, black);
    }
    t->w = td.Width; t->h = td.Height;
    if (renderTarget && samples > 1) {
        // anti-aliasing: drawn into a multisampled copy, resolved whenever the picture is used
        D3D11_TEXTURE2D_DESC md = {};
        md.Width = td.Width; md.Height = td.Height; md.MipLevels = 1; md.ArraySize = 1; md.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        md.SampleDesc.Count = samples; md.Usage = D3D11_USAGE_DEFAULT; md.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11RenderTargetView* rtv = nullptr;
        if (SUCCEEDED(s_dev->CreateTexture2D(&md, nullptr, &t->ms)) &&
            SUCCEEDED(s_dev->CreateRenderTargetView(t->ms, nullptr, &rtv))) {
            SafeRelease(t->rtv);
            t->rtv = rtv;
            s_ctx->ClearRenderTargetView(rtv, black);
            t->samples = samples;
        } else SafeRelease(t->ms);
    }
    return (Tex*)t;
}
int TexSamples(Tex* tp) { DxTex* t = T(tp); return t ? t->samples : 1; }
void TexDestroy(Tex* tp) {
    DxTex* t = T(tp);
    if (!t) return;
    SafeRelease(t->rtv); SafeRelease(t->srv); SafeRelease(t->ms); SafeRelease(t->tex);
    delete t;
}
int MsaaSupported(int want) {
    for (int n = want; n >= 2; n /= 2) {
        UINT q1 = 0, q2 = 0;
        s_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, n, &q1);
        s_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, n, &q2);
        if (q1 && q2) return n;
    }
    return 1;
}
void TexResolve(Tex* tp) {
    DxTex* t = T(tp);
    if (t && t->ms) s_ctx->ResolveSubresource(t->tex, 0, t->ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
}
void TexUpload(Tex* tp, const uint32_t* rgba, int pitchPixels) {
    DxTex* t = T(tp);
    if (t) s_ctx->UpdateSubresource(t->tex, 0, nullptr, rgba, pitchPixels * 4, 0);
}
bool TexRead(Tex* tp, int x, int y, int w, int h, std::vector<uint32_t>& out) {
    DxTex* t = T(tp);
    if (!t || w <= 0 || h <= 0) return false;
    if (x == 0 && y == 0 && w == t->w && h == t->h) {
        if (!s_staging || s_stagW != t->w || s_stagH != t->h) {
            SafeRelease(s_staging);
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = t->w; td.Height = t->h; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(s_dev->CreateTexture2D(&td, nullptr, &s_staging))) return false;
            s_stagW = t->w; s_stagH = t->h;
        }
        s_ctx->CopyResource(s_staging, t->tex);
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(s_ctx->Map(s_staging, 0, D3D11_MAP_READ, 0, &ms))) return false;
        out.resize((size_t)t->w * t->h);
        for (int r = 0; r < t->h; r++)
            memcpy(&out[(size_t)r * t->w], (uint8_t*)ms.pData + (size_t)r * ms.RowPitch, t->w * 4);
        s_ctx->Unmap(s_staging, 0);
        return true;
    }
    if (!s_stagingSmall || s_ssW < w || s_ssH < h) {
        SafeRelease(s_stagingSmall);
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w > s_ssW ? w : s_ssW; td.Height = h > s_ssH ? h : s_ssH; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(s_dev->CreateTexture2D(&td, nullptr, &s_stagingSmall))) return false;
        s_ssW = td.Width; s_ssH = td.Height;
    }
    D3D11_BOX box = { (UINT)x, (UINT)y, 0, (UINT)(x + w), (UINT)(y + h), 1 };
    s_ctx->CopySubresourceRegion(s_stagingSmall, 0, 0, 0, 0, t->tex, 0, &box);
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(s_ctx->Map(s_stagingSmall, 0, D3D11_MAP_READ, 0, &ms))) return false;
    out.resize((size_t)w * h);
    for (int r = 0; r < h; r++) memcpy(&out[(size_t)r * w], (uint8_t*)ms.pData + (size_t)r * ms.RowPitch, w * 4);
    s_ctx->Unmap(s_stagingSmall, 0);
    return true;
}
void TexCopy(Tex* dstp, int dx, int dy, Tex* srcp, int sx, int sy, int w, int h) {
    DxTex* dst = T(dstp); DxTex* src = T(srcp);
    if (!dst || !src || w <= 0 || h <= 0) return;
    D3D11_BOX box = { (UINT)sx, (UINT)sy, 0, (UINT)(sx + w), (UINT)(sy + h), 1 };
    s_ctx->CopySubresourceRegion(dst->tex, 0, dx, dy, 0, src->tex, 0, &box);
}
void TexCopyAll(Tex* dst, Tex* src) { if (dst && src) s_ctx->CopyResource(T(dst)->tex, T(src)->tex); }
Tex* TexMipmapped(Tex* srcp, Tex* mipsp) {
    DxTex* src = T(srcp); DxTex* mips = T(mipsp);
    if (!src) return nullptr;
    if (!mips) {
        mips = new DxTex;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = src->w; td.Height = src->h; td.MipLevels = 0; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(s_dev->CreateTexture2D(&td, nullptr, &mips->tex))) { delete mips; return nullptr; }
        if (FAILED(s_dev->CreateShaderResourceView(mips->tex, nullptr, &mips->srv))) { SafeRelease(mips->tex); delete mips; return nullptr; }
        mips->w = src->w; mips->h = src->h;
    }
    s_ctx->CopySubresourceRegion(mips->tex, 0, 0, 0, 0, src->tex, 0, nullptr);
    s_ctx->GenerateMips(mips->srv);
    return (Tex*)mips;
}
Depth* DepthCreate(int w, int h, int samples, bool readable) {
    DxDepth* d = new DxDepth;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; td.SampleDesc.Count = samples > 1 ? samples : 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    d->samples = td.SampleDesc.Count;
    // readable (the depth of field): the same depth buffer, typeless so it can be read as well;
    // if the graphics card can't, the ordinary one (and no depth of field)
    if (readable && s_dofPS[d->samples > 1 ? 1 : 0]) {
        D3D11_TEXTURE2D_DESC rd = td;
        rd.Format = DXGI_FORMAT_R24G8_TYPELESS; rd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(s_dev->CreateTexture2D(&rd, nullptr, &d->tex))) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
            dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dv.ViewDimension = d->samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
            sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            sv.ViewDimension = d->samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            if (FAILED(s_dev->CreateDepthStencilView(d->tex, &dv, &d->dsv)) || FAILED(s_dev->CreateShaderResourceView(d->tex, &sv, &d->srv))) {
                SafeRelease(d->srv); SafeRelease(d->dsv); SafeRelease(d->tex);
            }
        }
        if (!d->tex) Log("depth of field: the graphics card can't read the depth buffer");
    }
    if (!d->tex && FAILED(s_dev->CreateTexture2D(&td, nullptr, &d->tex))) { delete d; return nullptr; }
    if (!d->dsv) s_dev->CreateDepthStencilView(d->tex, nullptr, &d->dsv);
    s_ctx->ClearDepthStencilView(d->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    d->w = w; d->h = h;
    return (Depth*)d;
}
void DepthDestroy(Depth* dp) { DxDepth* d = D(dp); if (!d) return; SafeRelease(d->srv); SafeRelease(d->dsv); SafeRelease(d->tex); delete d; }

void SetTarget(Tex* rtp, Depth* dsp) {
    DxTex* rt = T(rtp); DxDepth* ds = D(dsp);
    // (a picture can't be read and drawn into at once)
    ID3D11ShaderResourceView* nullSRV = nullptr;
    s_ctx->PSSetShaderResources(0, 1, &nullSRV);
    ID3D11RenderTargetView* rtv = rt ? rt->rtv : s_backRTV;
    ID3D11DepthStencilView* dsv = (ds && rt && ds->w == rt->w && ds->h == rt->h) ? ds->dsv : nullptr;
    s_ctx->OMSetRenderTargets(1, &rtv, dsv);
}
void ClearColor(Tex* rtp, const float rgba[4]) {
    DxTex* rt = T(rtp);
    ID3D11RenderTargetView* rtv = rt ? rt->rtv : s_backRTV;
    if (rtv) s_ctx->ClearRenderTargetView(rtv, rgba);
}
void ClearDepth(Depth* dp, float z) { DxDepth* d = D(dp); if (d && d->dsv) s_ctx->ClearDepthStencilView(d->dsv, D3D11_CLEAR_DEPTH, z, 0); }

void Draw(const DrawCall& s, Topology topo, const Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni) {
    SetConstants(0, s.consts, s.constSize);
    UINT vOff, iOff;
    UpdateVB(v, nv, idx, ni, vOff, iOff);
    UINT stride = sizeof(Vertex);
    s_ctx->IASetVertexBuffers(0, 1, &s_vb, &stride, &vOff);
    if (idx && ni) s_ctx->IASetIndexBuffer(s_ib, DXGI_FORMAT_R16_UINT, iOff);
    s_ctx->IASetInputLayout(s_layout);
    D3D11_PRIMITIVE_TOPOLOGY t = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    switch (topo) {
    case Topology::Points: t = D3D11_PRIMITIVE_TOPOLOGY_POINTLIST; break;
    case Topology::Lines: t = D3D11_PRIMITIVE_TOPOLOGY_LINELIST; break;
    case Topology::LineStrip: t = D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP; break;
    case Topology::Triangles: t = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST; break;
    case Topology::TriangleStrip: t = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP; break;
    }
    s_ctx->IASetPrimitiveTopology(t);
    int flat = s.prog == Program::MainFlat ? 1 : 0;
    s_ctx->VSSetShader(s_vs[flat], nullptr, 0);
    s_ctx->PSSetShader(s_ps[flat], nullptr, 0);
    s_ctx->VSSetConstantBuffers(0, 1, &s_cb[0]);
    s_ctx->PSSetConstantBuffers(0, 1, &s_cb[0]);
    ID3D11ShaderResourceView* srv = s.tex ? T(s.tex)->srv : s_whiteSRV;
    s_ctx->PSSetShaderResources(0, 1, &srv);
    ID3D11SamplerState* smp = GetSampler(s.sampler);
    s_ctx->PSSetSamplers(0, 1, &smp);
    SetBlend(s.blend);
    s_ctx->OMSetDepthStencilState(GetDepth(s.depth), 0);
    SetViewScissor(s.vp, s.scissor);
    s_ctx->RSSetState(GetRaster(s.raster));
    if (idx && ni) s_ctx->DrawIndexed(ni, 0, 0);
    else s_ctx->Draw(nv, 0);
}
void DrawQuad(const DrawCall& s) {
    SetConstants(1, s.consts, s.constSize);
    s_ctx->IASetInputLayout(nullptr);
    s_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    s_ctx->VSSetShader(s_quadVS, nullptr, 0);
    s_ctx->VSSetConstantBuffers(1, 1, &s_cb[1]);
    s_ctx->PSSetConstantBuffers(1, 1, &s_cb[1]);
    SetBlend(s.blend);
    s_ctx->RSSetState(GetRaster(s.raster));
    s_ctx->OMSetDepthStencilState(GetDepth(s.depth), 0);
    DxDepth* dd = s.prog == Program::Dof ? D(s.depthTex) : nullptr;
    if (s.prog == Program::Dof && (!dd || !dd->srv)) return;
    ID3D11PixelShader* ps = s.prog == Program::Fill ? s_fillPS : s.prog == Program::Dim ? s_dimPS
                          : s.prog == Program::Dof ? s_dofPS[dd->samples > 1 ? 1 : 0] : s_blitPS;
    if (!ps) return;
    s_ctx->PSSetShader(ps, nullptr, 0);
    bool textured = s.prog == Program::Blit || s.prog == Program::Dof;
    if (textured) {
        ID3D11ShaderResourceView* srv[2] = { s.tex ? T(s.tex)->srv : s_whiteSRV, dd ? dd->srv : nullptr };
        s_ctx->PSSetShaderResources(0, dd ? 2 : 1, srv);
        ID3D11SamplerState* smp = GetSampler(s.sampler);
        s_ctx->PSSetSamplers(0, 1, &smp);
    }
    SetViewScissor(s.vp, s.scissor);
    s_ctx->Draw(4, 0);
    if (textured) { ID3D11ShaderResourceView* nullSRV[2] = {}; s_ctx->PSSetShaderResources(0, dd ? 2 : 1, nullSRV); }
}

bool HasProgram(Program p) {
    if (p == Program::Dim) return s_dimPS != nullptr;
    if (p == Program::Dof) return s_dofPS[0] != nullptr;
    return true;
}
void ScreenSize(int& w, int& h) { w = s_swapW; h = s_swapH; }
bool ScreenResize(int w, int h) {
    SafeRelease(s_backRTV);
    s_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    HRESULT hr = s_swap->ResizeBuffers(2, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    if (FAILED(hr)) Log("ResizeBuffers(%d,%d) failed 0x%08lx", w, h, hr);
    ID3D11Texture2D* bb = nullptr;
    s_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    if (bb) { s_dev->CreateRenderTargetView(bb, nullptr, &s_backRTV); bb->Release(); }
    s_swapW = w; s_swapH = h;
    return s_backRTV != nullptr;
}
int Present(bool vsync, bool mayDrop) {
    HRESULT hr = s_swap->Present(vsync ? 1 : 0, mayDrop ? DXGI_PRESENT_DO_NOT_WAIT : 0);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 1;
    if (FAILED(hr)) { s_lastHr = hr; return -1; }
    return 0;
}
uint32_t LastResult() { return (uint32_t)s_lastHr; }
bool ScreenRead(std::vector<uint32_t>& out, int& w, int& h) {
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(s_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return false;
    D3D11_TEXTURE2D_DESC td; bb->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    td.SampleDesc.Count = 1; td.SampleDesc.Quality = 0; td.MipLevels = 1; td.ArraySize = 1;
    ID3D11Texture2D* st = nullptr;
    if (FAILED(s_dev->CreateTexture2D(&td, nullptr, &st))) { bb->Release(); return false; }
    s_ctx->CopyResource(st, bb);
    bb->Release();
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(s_ctx->Map(st, 0, D3D11_MAP_READ, 0, &ms))) { st->Release(); return false; }
    bool bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
    w = (int)td.Width; h = (int)td.Height;
    out.resize((size_t)w * h);
    for (int y = 0; y < h; y++) {
        const uint8_t* src = (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch;
        for (int x = 0; x < w; x++, src += 4)
            out[(size_t)y * w + x] = bgra ? (uint32_t)src[2] | (uint32_t)src[1] << 8 | (uint32_t)src[0] << 16 | (uint32_t)src[3] << 24
                                          : (uint32_t)src[0] | (uint32_t)src[1] << 8 | (uint32_t)src[2] << 16 | (uint32_t)src[3] << 24;
    }
    s_ctx->Unmap(st, 0); st->Release();
    return true;
}

}  // namespace gpu_d3d11
