// Sherman - the OpenGL backend of the renderer (gpu.h): OpenGL 3.3 (core) through SDL3, for the
// Linux build (Stage 2: docs/STAGE2.md). In the Windows build it is chosen with Sherman.ini
// [Platform] Renderer=OpenGL (with Window=SDL); Direct3D 11 stays the default there.
//
// The shaders are gpu_d3d11.cpp's, in GLSL. Two differences from Direct3D are hidden here:
//   - rows: Direct3D numbers a picture's rows from the top, OpenGL from the bottom. Drawing into a
//     picture is done upside down (the vertex shader turns y round), so every picture keeps
//     Direct3D's layout in memory: the first row is the top one, as uploads and reads expect.
//     Only the screen is the right way up (OpenGL shows its first row at the bottom).
//   - depth: Direct3D's clip space runs 0..1 in z, OpenGL's -1..1 (the vertex shader converts).
#include "common.h"
#include "gpu.h"
#include "platform.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>

void* SdlWindowOf(void* hwnd);                  // platform_sdl_window.cpp

// ------------------------------------------------------------------ OpenGL, loaded from the driver
typedef unsigned int GLenum; typedef unsigned int GLuint; typedef int GLint; typedef int GLsizei;
typedef unsigned char GLboolean; typedef float GLfloat; typedef unsigned int GLbitfield; typedef char GLchar;
typedef ptrdiff_t GLsizeiptr; typedef ptrdiff_t GLintptr; typedef double GLdouble;
#ifdef _WIN32
#define GLAPI __stdcall
#else
#define GLAPI
#endif
enum : GLenum {
    GL_POINTS = 0, GL_LINES = 1, GL_LINE_STRIP = 3, GL_TRIANGLES = 4, GL_TRIANGLE_STRIP = 5,
    GL_ZERO = 0, GL_ONE = 1, GL_SRC_COLOR = 0x0300, GL_ONE_MINUS_SRC_COLOR = 0x0301, GL_SRC_ALPHA = 0x0302,
    GL_ONE_MINUS_SRC_ALPHA = 0x0303, GL_DST_ALPHA = 0x0304, GL_ONE_MINUS_DST_ALPHA = 0x0305, GL_DST_COLOR = 0x0306,
    GL_ONE_MINUS_DST_COLOR = 0x0307, GL_SRC_ALPHA_SATURATE = 0x0308,
    GL_NEVER = 0x0200, GL_LESS = 0x0201, GL_EQUAL = 0x0202, GL_LEQUAL = 0x0203, GL_GREATER = 0x0204, GL_NOTEQUAL = 0x0205,
    GL_GEQUAL = 0x0206, GL_ALWAYS = 0x0207,
    GL_FRONT = 0x0404, GL_BACK = 0x0405, GL_FRONT_AND_BACK = 0x0408, GL_CW = 0x0900, GL_CCW = 0x0901,
    GL_CULL_FACE = 0x0B44, GL_DEPTH_TEST = 0x0B71, GL_BLEND = 0x0BE2, GL_SCISSOR_TEST = 0x0C11,
    GL_POLYGON_OFFSET_FILL = 0x8037, GL_POLYGON_OFFSET_LINE = 0x2A02, GL_LINE = 0x1B01, GL_FILL = 0x1B02,
    GL_TEXTURE_2D = 0x0DE1, GL_TEXTURE0 = 0x84C0, GL_RGBA = 0x1908, GL_RGBA8 = 0x8058, GL_UNSIGNED_BYTE = 0x1401,
    GL_UNSIGNED_SHORT = 0x1403, GL_FLOAT = 0x1406, GL_UNPACK_ROW_LENGTH = 0x0CF2, GL_PACK_ROW_LENGTH = 0x0D02,
    GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PACK_ALIGNMENT = 0x0D05,
    GL_TEXTURE_MAG_FILTER = 0x2800, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803,
    GL_TEXTURE_MAX_LEVEL = 0x813D, GL_NEAREST = 0x2600, GL_LINEAR = 0x2601, GL_NEAREST_MIPMAP_NEAREST = 0x2700,
    GL_LINEAR_MIPMAP_LINEAR = 0x2703, GL_REPEAT = 0x2901, GL_MIRRORED_REPEAT = 0x8370, GL_CLAMP_TO_EDGE = 0x812F,
    GL_CLAMP_TO_BORDER = 0x812D, GL_TEXTURE_MAX_ANISOTROPY = 0x84FE, GL_MAX_TEXTURE_MAX_ANISOTROPY = 0x84FF,
    GL_FRAMEBUFFER = 0x8D40, GL_READ_FRAMEBUFFER = 0x8CA8, GL_DRAW_FRAMEBUFFER = 0x8CA9, GL_RENDERBUFFER = 0x8D41,
    GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_DEPTH_STENCIL_ATTACHMENT = 0x821A, GL_DEPTH24_STENCIL8 = 0x88F0,
    GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x0100, GL_STENCIL_BUFFER_BIT = 0x0400,
    GL_MAX_SAMPLES = 0x8D57, GL_NONE = 0, GL_DEPTH_STENCIL = 0x84F9, GL_UNSIGNED_INT_24_8 = 0x84FA,
    GL_ARRAY_BUFFER = 0x8892, GL_ELEMENT_ARRAY_BUFFER = 0x8893, GL_UNIFORM_BUFFER = 0x8A11, GL_STREAM_DRAW = 0x88E0,
    GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82,
    GL_INFO_LOG_LENGTH = 0x8B84, GL_VERSION = 0x1F02, GL_RENDERER = 0x1F01, GL_VENDOR = 0x1F00,
    GL_BACK_LEFT = 0x0402, GL_FUNC_ADD = 0x8006, GL_MAX = 0x8008, GL_INVALID_INDEX = 0xFFFFFFFFu,
};
#define GL_FUNCS(X) \
    X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
    X(void, BlendEquationSeparate, (GLenum, GLenum)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) X(void, DepthRange, (GLdouble, GLdouble)) \
    X(void, CullFace, (GLenum)) X(void, FrontFace, (GLenum)) X(void, PolygonMode, (GLenum, GLenum)) \
    X(void, PolygonOffset, (GLfloat, GLfloat)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, ClearDepth, (GLdouble)) X(void, Clear, (GLbitfield)) X(void, PixelStorei, (GLenum, GLint)) \
    X(void, GenTextures, (GLsizei, GLuint*)) X(void, DeleteTextures, (GLsizei, const GLuint*)) X(void, BindTexture, (GLenum, GLuint)) \
    X(void, ActiveTexture, (GLenum)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, GenerateMipmap, (GLenum)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) X(void, ReadBuffer, (GLenum)) \
    X(void, DrawBuffer, (GLenum)) X(void, GenFramebuffers, (GLsizei, GLuint*)) X(void, DeleteFramebuffers, (GLsizei, const GLuint*)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(void, GenRenderbuffers, (GLsizei, GLuint*)) X(void, DeleteRenderbuffers, (GLsizei, const GLuint*)) \
    X(void, BindRenderbuffer, (GLenum, GLuint)) X(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
    X(void, GenBuffers, (GLsizei, GLuint*)) X(void, BindBuffer, (GLenum, GLuint)) X(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum)) \
    X(void, BindBufferBase, (GLenum, GLuint, GLuint)) X(void, GenVertexArrays, (GLsizei, GLuint*)) X(void, BindVertexArray, (GLuint)) \
    X(void, EnableVertexAttribArray, (GLuint)) X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, DrawElements, (GLenum, GLsizei, GLenum, const void*)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint*)) X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(GLuint, CreateProgram, ()) X(void, AttachShader, (GLuint, GLuint)) X(void, BindAttribLocation, (GLuint, GLuint, const GLchar*)) \
    X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint*)) X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(void, UseProgram, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const GLchar*)) X(void, Uniform1i, (GLint, GLint)) \
    X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) X(GLuint, GetUniformBlockIndex, (GLuint, const GLchar*)) \
    X(void, UniformBlockBinding, (GLuint, GLuint, GLuint)) X(void, GenSamplers, (GLsizei, GLuint*)) X(void, BindSampler, (GLuint, GLuint)) \
    X(void, SamplerParameteri, (GLuint, GLenum, GLint)) X(void, SamplerParameterf, (GLuint, GLenum, GLfloat)) \
    X(void, GetIntegerv, (GLenum, GLint*)) X(void, GetFloatv, (GLenum, GLfloat*)) X(const unsigned char*, GetString, (GLenum)) \
    X(GLenum, GetError, ()) X(void, Finish, ())
#define GL_DECLARE(r, n, a) typedef r (GLAPI* PFN_##n) a; static PFN_##n gl##n = nullptr;
GL_FUNCS(GL_DECLARE)
typedef void (GLAPI* PFN_ViewportIndexedf)(GLuint, GLfloat, GLfloat, GLfloat, GLfloat);
static PFN_ViewportIndexedf glViewportIndexedf = nullptr;   // (OpenGL 4.1: viewports at fractions of a pixel, as Direct3D's)

// ------------------------------------------------------------------ shaders (gpu_d3d11.cpp's, in GLSL)
// Target: x = -1 drawing into a picture (upside down: see above), +1 drawing on the screen;
// y = the target's height (gl_FragCoord.y, counted from the bottom, made Direct3D's)
static const char* kCommonVS = R"GLSL(
uniform vec4 Target;
vec4 Out(vec4 p) { return vec4(p.x, p.y * Target.x, 2.0 * p.z - p.w, p.w); }
)GLSL";
static const char* kCommonFS = R"GLSL(
uniform vec4 Target;
vec2 PixelPos() { return vec2(gl_FragCoord.x, Target.x < 0.0 ? gl_FragCoord.y : Target.y - gl_FragCoord.y); }
)GLSL";

static const char* kMainBlock = R"GLSL(
struct LightT { vec4 d; vec4 s; vec4 a; vec4 pos; vec4 dir; vec4 att; vec4 spot; };
layout(std140) uniform CB {
    vec4 WV[4];       // rows (Direct3D's row-major matrix)
    vec4 P[4];
    vec4 Clip;        // x, y, width, height of the D3D5 clip volume
    vec4 ClipZ;       // minZ, maxZ
    vec4 RT;          // w, h, 1/w, 1/h
    vec4 TL;          // TL screen -> NDC: x*TL.x+TL.y, y*TL.z+TL.w
    ivec4 Mode;       // vtype, texBlend, flags, alphaFunc
    vec4 Alpha;       // alphaRef, fogStart, fogEnd, fogDensity
    vec4 FogColor;
    ivec4 Fog;        // tableMode, vertexFog, lighting, numLights
    vec4 Ambient;
    vec4 MatD; vec4 MatA; vec4 MatS; vec4 MatE; vec4 MatPow;
    LightT L[8];
    vec4 W[6];        // water (WaterShade)
};
vec4 MulRow(vec4 v, vec4 m0, vec4 m1, vec4 m2, vec4 m3) { return v.x * m0 + v.y * m1 + v.z * m2 + v.w * m3; }
// PIXEL LIGHTING (pixellight.cpp): the map's lights at a view-space point with a normal (L[k]:
// pos view space, d colour, dir.w range); the same at the corners (interpolated) and at the
// pixel: the vertex colours are scaled by their ratio
vec3 PixelLight(vec3 p, vec3 n) {
    vec3 s = vec3(0.0);
    for (int k = 0; k < Fog.w; k++) {
        vec3 d = L[k].pos.xyz - p; float dist = length(d);
        float att = clamp(1.0 - dist / max(L[k].dir.w, 1.0), 0.0, 1.0);
        s += L[k].d.rgb * (att * att * max(dot(n, d / max(dist, 1e-3)), 0.0));
    }
    return s;
}
#ifdef FLAT
#define INTERP flat
#else
#define INTERP
#endif
)GLSL";

static const char* kMainVS = R"GLSL(
layout(location = 0) in vec4 inPos;
layout(location = 1) in vec3 inNrm;
layout(location = 2) in vec4 inDif;
layout(location = 3) in vec4 inSpc;
layout(location = 4) in vec2 inUV;
INTERP out vec4 vDif; INTERP out vec4 vSpc;
out vec2 vUV; out float vFog; out float vDepth; out vec3 vVP; out vec3 vLt; out vec3 vNv;
void main() {
    vLt = vec3(0.0); vNv = vec3(0.0);
    vec4 dif = inDif.zyxw;            // D3DCOLOR is stored B,G,R,A
    vec4 spc = inSpc.zyxw;
    vec4 pos;
    if (Mode.x == 0) {
        // pre-transformed (TL) vertex: screen x,y,z and reciprocal w
        float rhw = inPos.w;
        float w = (rhw > 1e-8) ? 1.0 / rhw : 1.0;
        float nx = inPos.x * TL.x + TL.y;
        float ny = inPos.y * TL.z + TL.w;
        pos = vec4(nx * w, ny * w, inPos.z * w, w);
        vDepth = inPos.z;
        vVP = vec3(0.0);
    } else {
        vec4 vpos = MulRow(vec4(inPos.xyz, 1.0), WV[0], WV[1], WV[2], WV[3]);
        vec4 c = MulRow(vpos, P[0], P[1], P[2], P[3]);
        // map the D3D5 clip volume onto Direct3D 11's
        float x = (c.x - Clip.x * c.w) * (2.0 / Clip.z) - c.w;
        float y = (c.y - (Clip.y - Clip.w) * c.w) * (2.0 / Clip.w) - c.w;
        float z = (c.z - ClipZ.x * c.w) / (ClipZ.y - ClipZ.x);
        pos = vec4(x, y, z, c.w);
        vDepth = vpos.z;
        vVP = vpos.xyz;
        if (Mode.x == 1 && (Mode.z & 2048) != 0) {
            vec3 n = normalize(MulRow(vec4(inNrm, 0.0), WV[0], WV[1], WV[2], WV[3]).xyz);
            if (dot(n, -vpos.xyz) < 0.0) n = -n;
            vNv = n; vLt = PixelLight(vpos.xyz, n);
        }
        if (Mode.x == 2) {
            // fixed-function lighting for untransformed, unlit vertices
            vec3 n = normalize(MulRow(vec4(inNrm, 0.0), WV[0], WV[1], WV[2], WV[3]).xyz);
            vec3 V = normalize(-vpos.xyz);
            vec3 diff = MatE.rgb + Ambient.rgb * MatA.rgb;
            vec3 spec = vec3(0.0);
            if (Fog.z != 0) {
                int nl = Fog.w;
                for (int k = 0; k < nl; k++) {
                    vec3 Ld; float att = 1.0;
                    if (L[k].pos.w == 3.0) { Ld = -normalize(L[k].dir.xyz); }
                    else {
                        vec3 d = L[k].pos.xyz - vpos.xyz; float dist = length(d); Ld = d / max(dist, 1e-6);
                        if (L[k].dir.w > 0.0 && dist > L[k].dir.w) att = 0.0;
                        else {
                            att = 1.0 / max(L[k].att.x + L[k].att.y * dist + L[k].att.z * dist * dist, 1e-6);
                            if (L[k].pos.w == 2.0) {
                                float rho = dot(-Ld, normalize(L[k].dir.xyz));
                                if (rho <= L[k].spot.y) att = 0.0;
                                else if (rho < L[k].spot.x) att *= pow(clamp((rho - L[k].spot.y) / max(L[k].spot.x - L[k].spot.y, 1e-6), 0.0, 1.0), max(L[k].att.w, 0.001));
                            }
                        }
                    }
                    float ndl = clamp(dot(n, Ld), 0.0, 1.0);
                    diff += att * (L[k].a.rgb * MatA.rgb + ndl * L[k].d.rgb * MatD.rgb);
                    if (MatPow.x > 0.0 && ndl > 0.0) {
                        vec3 H = normalize(Ld + V);
                        spec += att * pow(clamp(dot(n, H), 0.0, 1.0), MatPow.x) * L[k].s.rgb * MatS.rgb;
                    }
                }
                dif = vec4(clamp(diff, 0.0, 1.0), MatD.a);
                spc = vec4(clamp(spec, 0.0, 1.0), spc.a);
            } else {
                dif = vec4(1.0);
            }
        }
    }
    vDif = dif; vSpc = spc;
    vUV = inUV;
    vFog = spc.a;
    if (Mode.x != 0 && ClipZ.z != 0.0) {
        float d = vDepth;                        // eye-space distance along the view
        if (ClipZ.z == 3.0) vFog = (MatPow.w - d) / max(MatPow.w - MatPow.z, 1e-6);
        else if (ClipZ.z == 1.0) vFog = exp(-ClipZ.w * d);
        else { float e = ClipZ.w * d; vFog = exp(-e * e); }
        vFog = clamp(vFog, 0.0, 1.0);
    }
    gl_Position = Out(pos);
}
)GLSL";

static const char* kMainPS = R"GLSL(
INTERP in vec4 vDif; INTERP in vec4 vSpc;
in vec2 vUV; in float vFog; in float vDepth; in vec3 vVP; in vec3 vLt; in vec3 vNv;
uniform sampler2D Tex;
out vec4 outColor;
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
float Atan2(float y, float x) {
    float ax = abs(x), ay = abs(y);
    float a = min(ax, ay) / max(max(ax, ay), 1e-8);
    float q = a * a;
    float r = ((-0.0464964749 * q + 0.15931422) * q - 0.327622764) * q * a + a;
    if (ay > ax) r = 1.5707963 - r;
    if (x < 0.0) r = 3.14159265 - r;
    return y < 0.0 ? -r : r;
}
// (WV._rc is WV[r-1][c-1]: the rows of Direct3D's matrix)
vec2 SkyDomeUV(vec2 px) {
    vec2 ndc = vec2(px.x * RT.z * 2.0 - 1.0, 1.0 - px.y * RT.w * 2.0);
    vec3 dv = vec3((ndc.x * WV[3][3] - P[0][2]) / WV[3][0], (ndc.y * WV[3][3] - P[0][3]) / WV[3][1], 1.0);
    vec3 dw = vec3(dot(dv, WV[0].xyz), dot(dv, WV[1].xyz), dot(dv, WV[2].xyz));
    float elev = Atan2(dw.y, length(dw.xz));
    float r = 1.0 - elev / 1.5707963;
    float az = Atan2(dw.x, dw.z);
    return vec2(sin(az), cos(az)) * (r * WV[3][2]) + vec2(P[0][0], P[0][1]);
}
vec2 SkyGradientUV(vec3 d) {
    float up = dot(d, L[0].d.xyz);
    float fx = dot(d, L[0].s.xyz), fz = dot(d, L[0].a.xyz);
    float hor = sqrt(fx * fx + fz * fz);
    float s = up > 0.0 ? up / (up + L[0].d.w * hor) : 0.0;
    float v = clamp(1.0 - s, L[0].s.w, 1.0 - L[0].s.w);
    return vec2(fract(Atan2(fx, -fz) * 0.15915494), v);
}
vec2 WaterSlope(vec2 p, float t) {
    const vec3 wv[6] = vec3[6](vec3(0.80, 0.60, 1.00), vec3(-0.45, 0.89, 1.70), vec3(0.20, -0.98, 2.60),
                               vec3(-0.93, -0.37, 3.70), vec3(0.62, -0.78, 5.30), vec3(0.99, 0.12, 7.90));
    vec2 g = vec2(0.0);
    for (int k = 0; k < 6; k++) {
        vec2 d = wv[k].xy; float f = wv[k].z * 6.2831853;
        float ph = dot(d, p) * f + t * (1.3 + 0.55 * float(k));
        ph -= 6.2831853 * floor(ph * 0.15915494);   // (one turn: AMD's own sine and cosine are only right near 0)
        g += d * (cos(ph) / (1.0 + 0.9 * float(k)));
    }
    return g * 0.35;
}
vec3 WaterShade(vec3 base, vec2 g) {
    float shade = 1.0 + (g.x * 0.6 + g.y * 0.8) * 0.10 * W[1].w;
    return base * shade;
}
void main() {
    int flags = Mode.z;
    vec4 dif = vDif;
    if ((flags & 2048) != 0) {
        vec3 n = normalize(vNv); if (dot(n, -vVP) < 0.0) n = -n;
        vec3 r = (PixelLight(vVP, n) + 0.2) / (vLt + 0.2);
        dif.rgb = min(dif.rgb * clamp(r, vec3(0.25), vec3(3.0)), vec3(1.0));
    }
    vec4 c = dif;
    vec2 wslope = vec2(0.0);
    if ((flags & 256) != 0) {
        vec2 p = vUV * W[2].w;
        float px = W[1].x == 3.0 ? 0.0 : length(fwidth(p));   // ([Debug] WaterTest: W[1].x, see d3d.cpp)
        // (written so that a NaN gives 0, as Direct3D's saturate() does: GLSL leaves clamp() of a NaN undefined)
        float fade = 1.25 - px * 5.0;
        fade = fade > 0.0 ? min(fade, 1.0) : 0.0;
        vec2 raw = WaterSlope(p, W[0].w);
        vec2 g = W[1].x == 4.0 ? vec2(0.0) : raw * fade;
        // [Debug] WaterTest=5: the water coloured by what is wrong at each pixel (failed tests: a NaN or
        // an impossible size): magenta its texture position, cyan the time, yellow the distance
        // measure, red the ripples; otherwise green, brighter where ripples show (dark: faded out)
        // [Debug] WaterTest=6: the parts of that texture position: magenta the texture's own
        // coordinates (vUV) faulty, cyan the ripples' size (W[2].w); otherwise the coordinates
        // themselves, as bands (red across, blue along: one band per texture repeat)
        if (W[1].x == 6.0) {
            vec3 diag = !(abs(vUV.x) < 1e6 && abs(vUV.y) < 1e6) ? vec3(1.0, 0.0, 1.0)
                      : !(abs(W[2].w) < 1e6) ? vec3(0.0, 1.0, 1.0)
                      : vec3(fract(vUV.x), 0.0, fract(vUV.y));
            outColor = vec4(diag, 1.0);
            return;
        }
        if (W[1].x == 5.0) {
            vec3 diag = !(abs(p.x) < 1e6 && abs(p.y) < 1e6) ? vec3(1.0, 0.0, 1.0)
                      : !(abs(W[0].w) < 1e5) ? vec3(0.0, 1.0, 1.0)
                      : !(px < 1e6) ? vec3(1.0, 1.0, 0.0)
                      : !(abs(raw.x) < 4.0 && abs(raw.y) < 4.0) ? vec3(1.0, 0.0, 0.0)
                      : vec3(0.0, 0.25 + 0.75 * fade, 0.0);
            outColor = vec4(diag, 1.0);
            return;
        }
        // A ripple never reaches 1; anything else (a NaN, which AMD's drivers give on some of Angel Wire's
        // sea, fails both tests) would shade the water black: no ripple there
        wslope = abs(g.x) < 4.0 && abs(g.y) < 4.0 ? g : vec2(0.0);
    }
    if ((flags & 1) != 0) {
        vec2 uv = ((flags & 64) != 0) ? SkyDomeUV(PixelPos()) : ((flags & 128) != 0) ? SkyGradientUV(vVP) : vUV;
        if ((flags & 256) != 0 && W[1].x != 1.0) uv += wslope * 0.012;
        vec4 t = ((flags & 128) != 0) ? textureLod(Tex, uv, 0.0) : texture(Tex, uv);
        bool hasAlpha = (flags & 2) != 0;
        if ((flags & 8) != 0 && (flags & 4) != 0 && t.a < (((flags & 2) != 0) ? 0.02 : 0.5)) discard;
        if (!hasAlpha) t.a = 1.0;
        int b = Mode.y;
        if (b == 1)      c = t;
        else if (b == 2) c = vec4(t.rgb * dif.rgb, hasAlpha ? t.a : dif.a);
        else if (b == 3) c = vec4(mix(dif.rgb, t.rgb, t.a), dif.a);
        else if (b == 4) c = t * dif;
        else if (b == 5) c = vec4(t.rgb, dif.a);
        else if (b == 6) c = vec4(t.rgb * dif.rgb, dif.a);
        else if (b == 7) c = t;
        else if (b == 8) c = vec4(clamp(t.rgb + dif.rgb, 0.0, 1.0), dif.a);
        else             c = vec4(t.rgb * dif.rgb, hasAlpha ? t.a : dif.a);
    }
    if ((flags & 32) != 0) c.rgb = clamp(c.rgb + vSpc.rgb, 0.0, 1.0);
    if ((flags & 256) != 0 && W[1].x != 2.0) c.rgb = WaterShade(c.rgb, wslope);
    if ((flags & 16) != 0 && !AlphaPass(c.a, Mode.w, Alpha.x)) discard;
    float f = 1.0;
    if (Fog.x == 3) f = (Alpha.z - vDepth) / max(Alpha.z - Alpha.y, 1e-6);
    else if (Fog.x == 1) f = exp(-Alpha.w * vDepth);
    else if (Fog.x == 2) { float d = Alpha.w * vDepth; f = exp(-d * d); }
    else if (Fog.y != 0) f = vFog;
    if (Fog.x != 0 || Fog.y != 0) c.rgb = mix(FogColor.rgb, c.rgb, clamp(f, 0.0, 1.0));
    outColor = c;
}
)GLSL";

static const char* kQuadBlock = R"GLSL(
layout(std140) uniform QCB { vec4 Dst; vec4 Src; vec4 Color; ivec4 Flags; };
)GLSL";
static const char* kQuadVS = R"GLSL(
out vec2 vUV;
void main() {
    int id = gl_VertexID;
    vec2 k = vec2((id & 1) != 0 ? 1.0 : 0.0, (id & 2) != 0 ? 1.0 : 0.0);
    gl_Position = Out(vec4(mix(Dst.x, Dst.z, k.x), mix(Dst.y, Dst.w, k.y), intBitsToFloat(Flags.z), 1.0));
    vUV = vec2(mix(Src.x, Src.z, k.x), mix(Src.y, Src.w, k.y));
}
)GLSL";
static const char* kBlitPS = R"GLSL(
in vec2 vUV;
uniform sampler2D Tex;
out vec4 outColor;
void main() {
    vec4 t = texture(Tex, vUV);
    if (Flags.x != 0 && t.a < 0.5) discard;
    outColor = vec4(t.rgb, Flags.y != 0 ? t.a : 1.0);
}
)GLSL";
// the depth of field (see gpu_d3d11.cpp's kDofShader); the depth is a single-sample copy
static const char* kDofPS = R"GLSL(
in vec2 vUV;
uniform sampler2D Tex;
uniform sampler2D Dep;
out vec4 outColor;
float ViewDepth(vec2 uv, vec2 size) {
    ivec2 p = ivec2(clamp(uv * size, vec2(0.0), size - 1.0));
    return Color.x / (texelFetch(Dep, p, 0).r * Color.z + Color.y);
}
float Radius(float z, float sharp) {
    float t = clamp((z - sharp) / intBitsToFloat(Flags.y), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t) * intBitsToFloat(Flags.x);
}
void main() {
    vec2 size = vec2(textureSize(Tex, 0));
    vec2 c = (Src.xy + Src.zw) * 0.5;
    vec2 e = 3.0 / size;
    float f = ViewDepth(c, size);
    f = min(f, ViewDepth(c + vec2(e.x, 0.0), size));
    f = min(f, ViewDepth(c - vec2(e.x, 0.0), size));
    f = min(f, ViewDepth(c + vec2(0.0, e.y), size));
    f = min(f, ViewDepth(c - vec2(0.0, e.y), size));
    float sharp = max(f * intBitsToFloat(Flags.w), Color.w);
    vec4 c0 = texture(Tex, vUV);
    float r = Radius(ViewDepth(vUV, size), sharp);
    if (r < 0.5) { outColor = c0; return; }
    vec2 px = 1.0 / size;
    vec3 sum = c0.rgb; float wsum = 1.0;
    for (int k = 0; k < 24; k++) {
        float a = float(k) * 2.39996323;
        float d = sqrt((float(k) + 0.5) / 24.0) * r;
        vec2 uv = vUV + vec2(cos(a), sin(a)) * d * px;
        float w = clamp(Radius(ViewDepth(uv, size), sharp) - d + 1.0, 0.0, 1.0);
        sum += texture(Tex, uv).rgb * w; wsum += w;
    }
    outColor = vec4(sum / wsum, c0.a);
}
)GLSL";
static const char* kFillPS = R"GLSL(
out vec4 outColor;
void main() { outColor = Color; }
)GLSL";
static const char* kDimPS = R"GLSL(
out vec4 outColor;
void main() {
    vec2 u = (PixelPos() - Src.xy) / Src.zw;
    float a;
    if (Flags.y != 0) {
        vec2 g = u - 0.5; vec2 c = floor(g); vec2 f = g - c;
        int s = int(c.x) + int(c.y);
        float v0 = ((s & 1) == Flags.x) ? 1.0 : 0.0, v1 = 1.0 - v0;
        a = v0 * (1.0 - f.x) * (1.0 - f.y) + v1 * f.x * (1.0 - f.y) + v1 * (1.0 - f.x) * f.y + v0 * f.x * f.y;
    } else {
        vec2 c = floor(u);
        a = (((int(c.x) + int(c.y)) & 1) == Flags.x) ? 1.0 : 0.0;
    }
    outColor = vec4(Color.rgb, a * Color.a);
}
)GLSL";


// ------------------------------------------------------------------ the backend
namespace {
struct GlTex {
    GLuint tex = 0;
    GLuint fbo = 0;                 // (a render target: drawn through this)
    GLuint msColor = 0, msFbo = 0;  // (multisampled: drawn into these, resolved into tex)
    GLuint attachedDepth = 0;       // the depth buffer last attached to the framebuffer drawn through
    int w = 0, h = 0, samples = 1;
    bool rt = false, mips = false;
};
struct GlDepth { GLuint rb = 0; int w = 0, h = 0, samples = 1; GLuint rtex = 0, rfbo = 0; };   // rtex: (readable) a single-sample copy, for the depth of field
inline GlTex* T(gpu::Tex* t) { return (GlTex*)t; }
inline GlDepth* D(gpu::Depth* d) { return (GlDepth*)d; }

SDL_Window* s_win = nullptr;
SDL_GLContext s_ctx = nullptr;
GLuint s_prog[6] = {};                       // by gpu::Program
GLint s_targetLoc[6] = {};
GLuint s_ubo[2] = {};                        // the constants: CB (main programs), QCB (quads)
GLuint s_vao = 0, s_vbo = 0, s_ibo = 0, s_quadVao = 0;
GLuint s_white = 0;
GLuint s_readFbo = 0, s_drawFbo = 0, s_depthFbo = 0;
int s_screenW = 0, s_screenH = 0, s_swap = -1;
GlTex* s_target = nullptr;                   // where drawing goes (null: the screen)
GlDepth* s_targetDepth = nullptr;
float s_maxAniso = 1;
std::unordered_map<uint64_t, GLuint> s_samplers;

GLuint Compile(GLenum kind, const char* define, const char* const* parts, int n) {
    std::vector<const char*> src;
    std::string head = "#version 330 core\n";
    if (define) head += std::string("#define ") + define + " 1\n";
    src.push_back(head.c_str());
    src.push_back(kind == GL_VERTEX_SHADER ? kCommonVS : kCommonFS);
    for (int i = 0; i < n; i++) src.push_back(parts[i]);
    GLuint s = glCreateShader(kind);
    glShaderSource(s, (GLsizei)src.size(), src.data(), nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096] = {}; glGetShaderInfoLog(s, sizeof log, nullptr, log);
        Log("OpenGL: a shader did not compile: %s", log);
        return 0;
    }
    return s;
}
GLuint Link(GLuint vs, GLuint fs) {
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs); glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[4096] = {}; glGetProgramInfoLog(p, sizeof log, nullptr, log); Log("OpenGL: a program did not link: %s", log); return 0; }
    return p;
}
bool CreatePrograms() {
    for (int flat = 0; flat < 2; flat++) {
        const char* d = flat ? "FLAT" : nullptr;
        const char* vsParts[] = { kMainBlock, kMainVS }; const char* fsParts[] = { kMainBlock, kMainPS };
        s_prog[flat] = Link(Compile(GL_VERTEX_SHADER, d, vsParts, 2), Compile(GL_FRAGMENT_SHADER, d, fsParts, 2));
    }
    const char* qvs[] = { kQuadBlock, kQuadVS };
    GLuint vs = Compile(GL_VERTEX_SHADER, nullptr, qvs, 2);
    const char* ps[3][2] = { { kQuadBlock, kBlitPS }, { kQuadBlock, kFillPS }, { kQuadBlock, kDimPS } };
    for (int i = 0; i < 3; i++) s_prog[2 + i] = Link(vs, Compile(GL_FRAGMENT_SHADER, nullptr, ps[i], 2));
    const char* dof[2] = { kQuadBlock, kDofPS };
    s_prog[5] = Link(vs, Compile(GL_FRAGMENT_SHADER, nullptr, dof, 2));   // (optional)
    for (int i = 0; i < 6; i++) {
        if (!s_prog[i]) { if (i == 5) break; return false; }
        s_targetLoc[i] = glGetUniformLocation(s_prog[i], "Target");
        glUseProgram(s_prog[i]);
        GLint tl = glGetUniformLocation(s_prog[i], "Tex"); if (tl >= 0) glUniform1i(tl, 0);
        GLint dl = glGetUniformLocation(s_prog[i], "Dep"); if (dl >= 0) glUniform1i(dl, 1);
        GLuint b = glGetUniformBlockIndex(s_prog[i], i < 2 ? "CB" : "QCB");
        if (b != GL_INVALID_INDEX) glUniformBlockBinding(s_prog[i], b, i < 2 ? 0 : 1);
    }
    return true;
}

GLenum MapFactor(gpu::Factor f) {
    switch (f) {
    case gpu::Factor::Zero: return GL_ZERO; case gpu::Factor::One: return GL_ONE;
    case gpu::Factor::SrcColor: return GL_SRC_COLOR; case gpu::Factor::InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
    case gpu::Factor::SrcAlpha: return GL_SRC_ALPHA; case gpu::Factor::InvSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
    case gpu::Factor::DestAlpha: return GL_DST_ALPHA; case gpu::Factor::InvDestAlpha: return GL_ONE_MINUS_DST_ALPHA;
    case gpu::Factor::DestColor: return GL_DST_COLOR; case gpu::Factor::InvDestColor: return GL_ONE_MINUS_DST_COLOR;
    case gpu::Factor::SrcAlphaSat: return GL_SRC_ALPHA_SATURATE;
    }
    return GL_ONE;
}
GLenum MapCmp(gpu::Cmp c) {
    switch (c) {
    case gpu::Cmp::Never: return GL_NEVER; case gpu::Cmp::Less: return GL_LESS; case gpu::Cmp::Equal: return GL_EQUAL;
    case gpu::Cmp::LessEqual: return GL_LEQUAL; case gpu::Cmp::Greater: return GL_GREATER; case gpu::Cmp::NotEqual: return GL_NOTEQUAL;
    case gpu::Cmp::GreaterEqual: return GL_GEQUAL; case gpu::Cmp::Always: return GL_ALWAYS;
    }
    return GL_LEQUAL;
}
void SetBlend(const gpu::Blend& b) {
    glColorMask(1, 1, 1, 1);
    switch (b.mode) {
    case gpu::Blend::Replace: glDisable(GL_BLEND); break;
    case gpu::Blend::Game:
        glEnable(GL_BLEND);
        if (b.enable) glBlendFuncSeparate(MapFactor(b.src), MapFactor(b.dst), GL_ONE, GL_ONE);
        else glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ONE);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
        break;
    case gpu::Blend::Over:
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        break;
    case gpu::Blend::NoWrite: glDisable(GL_BLEND); glColorMask(0, 0, 0, 0); break;
    }
}
void SetDepth(const gpu::DepthTest& d) {
    // (as Direct3D: the test on when it tests or writes; a write without a test passes always)
    if (d.test || d.write) { glEnable(GL_DEPTH_TEST); glDepthFunc(d.test ? MapCmp(d.func) : GL_ALWAYS); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(d.write ? 1 : 0);
}
void SetRaster(const gpu::Raster& r) {
    // front faces are clockwise as Direct3D sees them; drawn upside down into a picture they
    // are anticlockwise to OpenGL
    glFrontFace(s_target ? GL_CCW : GL_CW);
    if (r.cull == gpu::Cull::None) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glCullFace(r.cull == gpu::Cull::Front ? GL_FRONT : GL_BACK); }
    glPolygonMode(GL_FRONT_AND_BACK, r.wireframe ? GL_LINE : GL_FILL);
    if (r.bias) { glEnable(GL_POLYGON_OFFSET_FILL); glEnable(GL_POLYGON_OFFSET_LINE); glPolygonOffset(0, (float)r.bias); }
    else { glDisable(GL_POLYGON_OFFSET_FILL); glDisable(GL_POLYGON_OFFSET_LINE); }
}
void SetViewScissor(const gpu::Viewport& v, const gpu::Rect& r) {
    int th = s_target ? s_target->h : s_screenH;
    // (a picture: rows from the top, as Direct3D's; the screen: from the bottom)
    float vy = s_target ? v.TopLeftY : th - (v.TopLeftY + v.Height);
    if (glViewportIndexedf) glViewportIndexedf(0, v.TopLeftX, vy, v.Width, v.Height);
    else glViewport((GLint)floorf(v.TopLeftX + 0.5f), (GLint)floorf(vy + 0.5f), (GLsizei)(v.Width + 0.5f), (GLsizei)(v.Height + 0.5f));
    glDepthRange(v.MinDepth, v.MaxDepth);
    glEnable(GL_SCISSOR_TEST);
    long sy = s_target ? r.top : th - r.bottom;
    glScissor((GLint)r.left, (GLint)sy, (GLsizei)(r.right > r.left ? r.right - r.left : 0), (GLsizei)(r.bottom > r.top ? r.bottom - r.top : 0));
}
GLuint SamplerFor(const gpu::Sampler& sm) {
    uint64_t key = (sm.linear ? 1 : 0) | ((uint64_t)sm.u << 4) | ((uint64_t)sm.v << 8) | ((uint64_t)(sm.aniso + 1) << 16);
    auto it = s_samplers.find(key);
    if (it != s_samplers.end()) return it->second;
    GLuint s = 0; glGenSamplers(1, &s);
    auto wrap = [](gpu::Address a) -> GLint {
        switch (a) { case gpu::Address::Mirror: return GL_MIRRORED_REPEAT; case gpu::Address::Clamp: return GL_CLAMP_TO_EDGE;
                     case gpu::Address::Border: return GL_CLAMP_TO_BORDER; default: return GL_REPEAT; } };
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, sm.linear ? GL_LINEAR : GL_NEAREST);
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, sm.linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
    glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap(sm.u));
    glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap(sm.v));
    if (sm.linear && sm.aniso >= 2 && s_maxAniso > 1) glSamplerParameterf(s, GL_TEXTURE_MAX_ANISOTROPY, (float)(sm.aniso < s_maxAniso ? sm.aniso : s_maxAniso));
    s_samplers[key] = s;
    return s;
}
void BindDrawTarget() {
    GlTex* t = s_target;
    GLuint fbo = t ? (t->msFbo ? t->msFbo : t->fbo) : 0;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (t) {
        GLuint want = s_targetDepth ? s_targetDepth->rb : 0;
        if (t->attachedDepth != want) { glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, want); t->attachedDepth = want; }
    }
}
void SetTargetUniform(int prog) {
    glUniform4f(s_targetLoc[prog], s_target ? -1.0f : 1.0f, (float)(s_target ? s_target->h : s_screenH), 0, 0);
}
GLuint MakeFbo(GLuint tex) {
    GLuint f = 0; glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return f;
}
void ClearFbo(GLuint fbo, const float c[4]) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glClearColor(c[0], c[1], c[2], c[3]);
    glClear(GL_COLOR_BUFFER_BIT);
}
}  // namespace

// ------------------------------------------------------------------ the OpenGL thread
// OpenGL draws from one thread at a time, and the game draws from two (its loading screens from
// the main thread while another loads the mission's textures). So OpenGL has a thread of its
// own: every call is queued for it in order, with what it needs copied, and the caller goes on;
// a caller waits only for an answer (a picture read back, the screen's picture), and a frame
// waits for the one before it to be shown.
namespace {
std::mutex s_qMx;
std::condition_variable s_qCv, s_qDone;
std::deque<std::function<void()>> s_queue;
uint64_t s_pushed = 0, s_ran = 0, s_presPushed = 0, s_presRan = 0;
SDL_Thread* s_thread = nullptr;
bool s_initDone = false, s_initOk = false;
std::string s_initName;
int s_callerW = 0, s_callerH = 0;          // (the screen's size, for the callers)

void Push(std::function<void()> f) {
    std::lock_guard<std::mutex> l(s_qMx);
    s_queue.push_back(std::move(f));
    s_pushed++;
    s_qCv.notify_one();
}
void Sync() {                                // everything queued so far done
    std::unique_lock<std::mutex> l(s_qMx);
    uint64_t want = s_pushed;
    s_qDone.wait(l, [&] { return s_ran >= want; });
}

bool DoInit(std::string& name);
int SDLCALL GlThread(void*) {
    std::string name;
    bool ok = DoInit(name);
    {
        std::lock_guard<std::mutex> l(s_qMx);
        s_initOk = ok; s_initDone = true; s_initName = name;
    }
    s_qDone.notify_all();
    if (!ok) return 0;
    for (;;) {
        std::function<void()> f;
        {
            std::unique_lock<std::mutex> l(s_qMx);
            s_qCv.wait(l, [] { return !s_queue.empty(); });
            f = std::move(s_queue.front()); s_queue.pop_front();
        }
        f();
        { std::lock_guard<std::mutex> l(s_qMx); s_ran++; }
        s_qDone.notify_all();
    }
}

// ---- on the OpenGL thread
// [Debug] GLDebug=1: the driver's own reports (errors, undefined use, slow paths) in the log
typedef void (GLAPI* DebugProc)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar*, const void*);
typedef void (GLAPI* PFN_DebugMessageCallback)(DebugProc, const void*);
void GLAPI DebugMessage(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    static int n = 0;
    if (severity == 0x826B) return;                // (notifications)
    if (n++ < 300) Log("OpenGL report (source %x, type %x, id %u, severity %x): %s", source, type, id, severity, msg ? msg : "");
}
void DebugOutputStart() {
    if (!plat::IniGetInt(GameDir() + "Sherman.ini", "Debug", "GLDebug", 0)) return;
    auto cb = (PFN_DebugMessageCallback)(void*)SDL_GL_GetProcAddress("glDebugMessageCallback");
    if (!cb) { Log("OpenGL: no debug output (glDebugMessageCallback missing)"); return; }
    glEnable(0x92E0);                              // GL_DEBUG_OUTPUT
    glEnable(0x8242);                              // GL_DEBUG_OUTPUT_SYNCHRONOUS
    cb(DebugMessage, nullptr);
    Log("OpenGL: the driver's debug output is in this log ([Debug] GLDebug=1)");
}
bool DoInit(std::string& gpuName) {
    s_ctx = SDL_GL_CreateContext(s_win);
    if (!s_ctx) { Log("OpenGL: no context: %s", SDL_GetError()); return false; }
    bool all = true;
#define GL_LOAD(r, n, a) gl##n = (PFN_##n)(void*)SDL_GL_GetProcAddress("gl" #n); if (!gl##n) { Log("OpenGL: gl" #n " missing"); all = false; }
    GL_FUNCS(GL_LOAD)
    glViewportIndexedf = (PFN_ViewportIndexedf)(void*)SDL_GL_GetProcAddress("glViewportIndexedf");
    if (!all) return false;
    Log("OpenGL: %s, %s (%s)", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VENDOR));
    gpuName = (const char*)glGetString(GL_RENDERER);
    if (!CreatePrograms()) { Log("ERROR: OpenGL shaders"); return false; }
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &s_maxAniso); glGetError();
    glGenBuffers(2, s_ubo);
    glGenVertexArrays(1, &s_vao); glBindVertexArray(s_vao);
    glGenBuffers(1, &s_vbo); glGenBuffers(1, &s_ibo);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s_ibo);
    const GLsizei st = sizeof(gpu::Vertex);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, 0, st, (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, 0, st, (void*)16);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, 1, st, (void*)28);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, 1, st, (void*)32);
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 2, GL_FLOAT, 0, st, (void*)36);
    glGenVertexArrays(1, &s_quadVao);
    glBindVertexArray(0);
    uint32_t white = 0xFFFFFFFF;
    glGenTextures(1, &s_white); glBindTexture(GL_TEXTURE_2D, s_white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    DebugOutputStart();
    glGenFramebuffers(1, &s_readFbo); glGenFramebuffers(1, &s_drawFbo); glGenFramebuffers(1, &s_depthFbo);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_PACK_ALIGNMENT, 4);
    int w = 0, h = 0; SDL_GetWindowSizeInPixels(s_win, &w, &h);
    s_screenW = w; s_screenH = h;
    return true;
}
void DoTexCreate(GlTex* t, int samples) {
    glGenTextures(1, &t->tex); glBindTexture(GL_TEXTURE_2D, t->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->w, t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);       // (one level: complete for any filter)
    float black[4] = { 0, 0, 0, 1 };
    if (t->rt) {
        t->fbo = MakeFbo(t->tex);
        ClearFbo(t->fbo, black);
        if (samples > 1) {
            glGenRenderbuffers(1, &t->msColor); glBindRenderbuffer(GL_RENDERBUFFER, t->msColor);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, t->w, t->h);
            glGenFramebuffers(1, &t->msFbo); glBindFramebuffer(GL_FRAMEBUFFER, t->msFbo);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t->msColor);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) { ClearFbo(t->msFbo, black); t->samples = samples; }
            else { glDeleteFramebuffers(1, &t->msFbo); glDeleteRenderbuffers(1, &t->msColor); t->msFbo = t->msColor = 0; }
        }
        BindDrawTarget();
    }
}
void DoTexCopy(GlTex* dst, int dx, int dy, GlTex* src, int sx, int sy, int w, int h) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s_readFbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src->tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_drawFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst->tex, 0);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(sx, sy, sx + w, sy + h, dx, dy, dx + w, dy + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    BindDrawTarget();
}
void DoClearDepth(GlDepth* d, float z) {
    glBindFramebuffer(GL_FRAMEBUFFER, s_depthFbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, d->rb);
    glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
    glDisable(GL_SCISSOR_TEST); glDepthMask(1);
    glClearDepth(z);
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    BindDrawTarget();
}
void DoDraw(const gpu::DrawCall& s, gpu::Topology topo, const gpu::Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni) {
    int prog = s.prog == gpu::Program::MainFlat ? 1 : 0;
    glUseProgram(s_prog[prog]);
    SetTargetUniform(prog);
    glBindBuffer(GL_UNIFORM_BUFFER, s_ubo[0]);
    glBufferData(GL_UNIFORM_BUFFER, s.constSize, s.consts, GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, s_ubo[0]);
    glBindVertexArray(s_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nv * sizeof(gpu::Vertex), v, GL_STREAM_DRAW);
    if (idx && ni) glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ni * 2, idx, GL_STREAM_DRAW);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.tex ? T(s.tex)->tex : s_white);
    glBindSampler(0, SamplerFor(s.sampler));
    SetBlend(s.blend); SetDepth(s.depth); SetRaster(s.raster); SetViewScissor(s.vp, s.scissor);
    GLenum mode = GL_TRIANGLES;
    switch (topo) {
    case gpu::Topology::Points: mode = GL_POINTS; break; case gpu::Topology::Lines: mode = GL_LINES; break;
    case gpu::Topology::LineStrip: mode = GL_LINE_STRIP; break; case gpu::Topology::Triangles: mode = GL_TRIANGLES; break;
    case gpu::Topology::TriangleStrip: mode = GL_TRIANGLE_STRIP; break;
    }
    if (idx && ni) glDrawElements(mode, (GLsizei)ni, GL_UNSIGNED_SHORT, nullptr);
    else glDrawArrays(mode, 0, (GLsizei)nv);
    glBindVertexArray(0);
}
// the depth of field's copy of a depth buffer (multisampled or not) brought up to date
bool DoDepthCopy(GlDepth* d) {
    if (!d || !d->rtex || !d->rfbo) return false;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s_depthFbo);
    glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, d->rb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, d->rfbo);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(0, 0, d->w, d->h, 0, 0, d->w, d->h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    BindDrawTarget();
    return true;
}
void DoDrawQuad(const gpu::DrawCall& s) {
    if (s.prog == gpu::Program::Dof && (!s_prog[5] || !DoDepthCopy(D(s.depthTex)))) return;
    int prog = s.prog == gpu::Program::Fill ? 3 : s.prog == gpu::Program::Dim ? 4 : s.prog == gpu::Program::Dof ? 5 : 2;
    glUseProgram(s_prog[prog]);
    SetTargetUniform(prog);
    glBindBuffer(GL_UNIFORM_BUFFER, s_ubo[1]);
    glBufferData(GL_UNIFORM_BUFFER, s.constSize, s.consts, GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, s_ubo[1]);
    if (prog == 2 || prog == 5) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, s.tex ? T(s.tex)->tex : s_white);
        glBindSampler(0, SamplerFor(s.sampler));
    }
    if (prog == 5) {
        glActiveTexture(GL_TEXTURE0 + 1);
        glBindTexture(GL_TEXTURE_2D, D(s.depthTex)->rtex);
        glBindSampler(1, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    SetBlend(s.blend); SetDepth(s.depth); SetRaster(s.raster); SetViewScissor(s.vp, s.scissor);
    glBindVertexArray(s_quadVao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}
// a draw's state with its own copy of the constants
struct CallCopy { gpu::DrawCall call; std::vector<uint8_t> consts; };
CallCopy CopyCall(const gpu::DrawCall& s) {
    CallCopy c; c.call = s;
    if (s.consts && s.constSize) c.consts.assign((const uint8_t*)s.consts, (const uint8_t*)s.consts + s.constSize);
    return c;
}
}  // namespace

void* SdlWindowOf(void* hwnd);
namespace gpu_gl {
using namespace gpu;

bool Init(void* window, std::string& gpuName) {
    if (s_thread) { gpuName = s_initName; return s_initOk; }
    s_win = (SDL_Window*)SdlWindowOf(window);
    if (!s_win) { Log("OpenGL: the game's window is not an SDL window ([Platform] Window=SDL is needed)"); return false; }
    SDL_GL_MakeCurrent(s_win, nullptr);     // (the context is made on the OpenGL thread)
    s_thread = SDL_CreateThread(GlThread, "Sherman OpenGL", nullptr);
    if (!s_thread) { Log("OpenGL: no thread: %s", SDL_GetError()); return false; }
    {
        std::unique_lock<std::mutex> l(s_qMx);
        s_qDone.wait(l, [] { return s_initDone; });
    }
    gpuName = s_initName;
    return s_initOk;
}
bool Ready() { return s_initOk; }

Tex* TexCreate(int w, int h, bool renderTarget, int samples) {
    GlTex* t = new GlTex;
    t->w = w > 0 ? w : 1; t->h = h > 0 ? h : 1; t->rt = renderTarget;
    Push([t, samples] { DoTexCreate(t, samples); });
    if (renderTarget && samples > 1) Sync();       // (its samples are known once made)
    return (Tex*)t;
}
int TexSamples(Tex* t) { return t ? T(t)->samples : 1; }
void TexDestroy(Tex* tp) {
    GlTex* t = T(tp);
    if (!t) return;
    Push([t] {
        if (s_target == t) { s_target = nullptr; s_targetDepth = nullptr; }
        if (t->msFbo) glDeleteFramebuffers(1, &t->msFbo);
        if (t->msColor) glDeleteRenderbuffers(1, &t->msColor);
        if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
        if (t->tex) glDeleteTextures(1, &t->tex);
        delete t;
    });
}
int MsaaSupported(int want) {
    GLint mx = 1;
    Push([&mx] { glGetIntegerv(GL_MAX_SAMPLES, &mx); });
    Sync();
    int n = want;
    while (n > 1 && n > mx) n /= 2;
    return n < 1 ? 1 : n;
}
void TexResolve(Tex* tp) {
    GlTex* t = T(tp);
    if (!t || !t->rt) return;
    Push([t] {
        if (!t->msFbo) return;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, t->msFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, t->w, t->h, 0, 0, t->w, t->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        BindDrawTarget();
    });
}
void TexUpload(Tex* tp, const uint32_t* rgba, int pitchPixels) {
    GlTex* t = T(tp);
    if (!t || !rgba) return;
    std::vector<uint32_t> px((size_t)t->w * t->h);
    for (int y = 0; y < t->h; y++) memcpy(&px[(size_t)y * t->w], rgba + (size_t)y * pitchPixels, (size_t)t->w * 4);
    Push([t, px = std::move(px)] {
        glBindTexture(GL_TEXTURE_2D, t->tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    });
}
bool TexRead(Tex* tp, int x, int y, int w, int h, std::vector<uint32_t>& out) {
    GlTex* t = T(tp);
    if (!t || w <= 0 || h <= 0) return false;
    out.resize((size_t)w * h);
    uint32_t* dst = out.data();
    Push([t, x, y, w, h, dst] {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, s_readFbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, dst);   // (rows from the top: see above)
        BindDrawTarget();
    });
    Sync();
    return true;
}
void TexCopy(Tex* dstp, int dx, int dy, Tex* srcp, int sx, int sy, int w, int h) {
    GlTex* dst = T(dstp); GlTex* src = T(srcp);
    if (!dst || !src || w <= 0 || h <= 0) return;
    Push([=] { DoTexCopy(dst, dx, dy, src, sx, sy, w, h); });
}
void TexCopyAll(Tex* dst, Tex* src) { if (dst && src) gpu_gl::TexCopy(dst, 0, 0, src, 0, 0, T(src)->w, T(src)->h); }
Tex* TexMipmapped(Tex* srcp, Tex* mipsp) {
    GlTex* src = T(srcp); GlTex* m = T(mipsp);
    if (!src) return nullptr;
    bool make = !m;
    if (make) { m = new GlTex; m->w = src->w; m->h = src->h; m->mips = true; }
    Push([src, m, make] {
        if (make) {
            glGenTextures(1, &m->tex); glBindTexture(GL_TEXTURE_2D, m->tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m->w, m->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
        DoTexCopy(m, 0, 0, src, 0, 0, src->w, src->h);
        glBindTexture(GL_TEXTURE_2D, m->tex);
        glGenerateMipmap(GL_TEXTURE_2D);
    });
    return (Tex*)m;
}
Depth* DepthCreate(int w, int h, int samples, bool readable) {
    GlDepth* d = new GlDepth;
    d->w = w; d->h = h; d->samples = samples > 1 ? samples : 1;
    Push([d, readable] {
        glGenRenderbuffers(1, &d->rb); glBindRenderbuffer(GL_RENDERBUFFER, d->rb);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, d->samples > 1 ? d->samples : 0, GL_DEPTH24_STENCIL8, d->w, d->h);
        DoClearDepth(d, 1.0f);
        if (readable && s_prog[5]) {
            glGenTextures(1, &d->rtex); glBindTexture(GL_TEXTURE_2D, d->rtex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, d->w, d->h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glGenFramebuffers(1, &d->rfbo); glBindFramebuffer(GL_FRAMEBUFFER, d->rfbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d->rtex, 0);
            glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                Log("depth of field: the graphics card can't read the depth buffer");
                glDeleteFramebuffers(1, &d->rfbo); glDeleteTextures(1, &d->rtex); d->rfbo = d->rtex = 0;
            }
            BindDrawTarget();
        }
    });
    return (Depth*)d;
}
void DepthDestroy(Depth* dp) {
    GlDepth* d = D(dp);
    if (!d) return;
    Push([d] {
        if (s_targetDepth == d) s_targetDepth = nullptr;
        glDeleteRenderbuffers(1, &d->rb);
        if (d->rfbo) glDeleteFramebuffers(1, &d->rfbo);
        if (d->rtex) glDeleteTextures(1, &d->rtex);
        delete d;
    });
}
void SetTarget(Tex* rtp, Depth* dsp) {
    GlTex* rt = T(rtp); GlDepth* ds = D(dsp);
    Push([rt, ds] {
        s_target = rt;
        s_targetDepth = (ds && rt && ds->w == rt->w && ds->h == rt->h) ? ds : nullptr;
        BindDrawTarget();
    });
}
void ClearColor(Tex* rtp, const float rgba[4]) {
    GlTex* rt = T(rtp);
    float c[4] = { rgba[0], rgba[1], rgba[2], rgba[3] };
    Push([rt, c0 = c[0], c1 = c[1], c2 = c[2], c3 = c[3]] {
        float cc[4] = { c0, c1, c2, c3 };
        if (rt) ClearFbo(rt->msFbo ? rt->msFbo : rt->fbo, cc);
        else ClearFbo(0, cc);
        BindDrawTarget();
    });
}
void ClearDepth(Depth* dp, float z) {
    GlDepth* d = D(dp);
    if (!d) return;
    Push([d, z] { DoClearDepth(d, z); });
}
void Draw(const DrawCall& s, Topology topo, const Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni) {
    CallCopy c = CopyCall(s);
    std::vector<Vertex> vv(v, v + nv);
    std::vector<uint16_t> ii; if (idx && ni) ii.assign(idx, idx + ni);
    Push([c = std::move(c), topo, vv = std::move(vv), ii = std::move(ii)]() mutable {
        c.call.consts = c.consts.empty() ? nullptr : c.consts.data();
        DoDraw(c.call, topo, vv.data(), (uint32_t)vv.size(), ii.empty() ? nullptr : ii.data(), (uint32_t)ii.size());
    });
}
void DrawQuad(const DrawCall& s) {
    CallCopy c = CopyCall(s);
    Push([c = std::move(c)]() mutable {
        c.call.consts = c.consts.empty() ? nullptr : c.consts.data();
        DoDrawQuad(c.call);
    });
}
bool HasProgram(Program p) { return p != Program::Dof || s_prog[5] != 0; }
void ScreenSize(int& w, int& h) { w = s_callerW; h = s_callerH; }
bool ScreenResize(int w, int h) {                // (the window's own size)
    s_callerW = w; s_callerH = h;
    Push([w, h] { s_screenW = w; s_screenH = h; });
    return true;
}
int Present(bool vsync, bool) {
    // (the game may run one frame ahead of the screen, no more)
    {
        std::unique_lock<std::mutex> l(s_qMx);
        uint64_t before = s_presPushed;
        s_qDone.wait(l, [&] { return s_presRan >= before; });
        s_presPushed++;
    }
    Push([vsync] {
        if ((vsync ? 1 : 0) != s_swap) { s_swap = vsync ? 1 : 0; SDL_GL_SetSwapInterval(s_swap); }
        if (s_win) SDL_GL_SwapWindow(s_win);
        std::lock_guard<std::mutex> l(s_qMx); s_presRan++;
    });
    return 0;
}
// the game closes its window: nothing more is shown in it (the OpenGL thread showed one more
// picture into the closed window when the game quit, and crashed on Linux)
void WindowClosing(void* sdlWindow) {
    if (!sdlWindow || sdlWindow != (void*)s_win || !s_ctx) return;
    Push([] { s_win = nullptr; });
    Sync();
}
uint32_t LastResult() { return 0; }
bool ScreenRead(std::vector<uint32_t>& out, int& w, int& h) {
    w = s_callerW; h = s_callerH;
    if (w <= 0 || h <= 0) return false;
    std::vector<uint32_t> up((size_t)w * h);
    uint32_t* dst = up.data(); int ww = w, hh = h;
    Push([dst, ww, hh] {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, ww, hh, GL_RGBA, GL_UNSIGNED_BYTE, dst);
        BindDrawTarget();
    });
    Sync();
    out.resize(up.size());
    for (int y = 0; y < h; y++) memcpy(&out[(size_t)y * w], &up[(size_t)(h - 1 - y) * w], (size_t)w * 4);   // (the screen's rows from the bottom)
    return true;
}
bool DumpShaders(const char*) { return false; }

}  // namespace gpu_gl
