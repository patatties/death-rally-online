/* scale.c - how the game's frame reaches the screen: smooth or sharp scaling at any window size and aspect.
 *
 * dr.exe (OpenGL path, its present function at 0x43b580) converts its 8-bit frame to RGBA and uploads it with
 * glTexSubImage2D into one of two textures: 320x200 (races, intro) into a 512x256 texture, 640x480 (menus) into
 * a 1024x512 one. It then clears and draws one quad: in a window over the whole viewport, in fullscreen over a
 * 4:3 part of it. glViewport is only set when the video mode changes (to the size it asked SDL for).
 * Races use GL_NEAREST (GL_LINEAR after F12 / -smooth), menus always GL_LINEAR.
 *
 * We draw the frame again just before SDL_GL_SwapBuffers, over the game's own picture, into the real client
 * area of the window (whatever its size: borderless on a 4K or 21:9 monitor, a resized window):
 *   scaling=scale2x  (default; also "epx") 4:3, pillarboxed/letterboxed. The pixel art doubled the way it should
 *                    look: Scale2x/EPX, an exact rule-based doubler (every new pixel is a copy of the source pixel
 *                    or of one of its four neighbours: no new colours, no blur, no curves). Applied at the
 *                    largest of 2x, 3x (Scale3x) or 4x (Scale2x twice) that fits the 4:3 rectangle (up to
 *                    scale2x_max), into a framebuffer object; that is drawn
 *                    to the screen by whole multiples with nearest sampling
 *                    when it fits exactly (e.g. menus at 1440 lines: Scale3x, 1920x1440), else sharp-bilinear
 *                    for only the remaining fractional step (one blended screen pixel on a block edge).
 *                    Written from the public description of the rules (Andrea Mazzoleni's Scale2x/Scale3x,
 *                    Eric Johnston's EPX); no code taken. Without FBOs or a window too small for 2x: sharp.
 *                    Races at 4:3 (320x200 shown 4:3, non-square pixels) never fit whole multiples on both axes
 *                    at common sizes, so their last step is always partly sharp-bilinear.
 *   scaling=hq       4:3, pillarboxed/letterboxed, an edge-directed pixel-art upscaler: xBR level 2
 *                    (Hyllian's algorithm, after his MIT-licensed xBR-lv2 shader, see hq_src below). Staircases
 *                    and curves become smooth, anti-aliased lines; flat areas and straight edges stay crisp.
 *                    Evaluated per screen pixel, so it works at any (non-integer, non-square) scale in one pass.
 *   scaling=sharp    4:3, sharp-bilinear: every source pixel stays a solid block, only the one output pixel on a
 *                    block edge is blended (no blur, no uneven pixels)
 *   scaling=integer  whole multiples only (largest that fits, per axis, as close to 4:3 as possible), nearest
 *   scaling=smooth   4:3, plain bilinear (soft)
 *   scaling=stretch  the whole window (ignores the aspect), sharp-bilinear
 *   scaling_race=, scaling_menu=   the same values for the 320x200 frames (races, intro) or the 640x480 ones
 *                    (menus) only; scaling= sets both
 *   crt=on           light scanlines (only where a source line covers 3 or more screen lines)
 *   scale2x_max=N    the largest scale2x step, 2, 3 or 4, for both frame sizes; scale2x_max_race= and
 *                    scale2x_max_menu= for one (defaults: races 2, menus 4). Races stay at one Scale2x pass:
 *                    Scale3x and Scale2x twice turn the dithered ground textures into worm-like blobs (tested);
 *                    the menus are high-resolution artwork that hardly changes, and 3x fits 1440 lines exactly.
 *   hq_max_pixels=N  see below (lower it for a weak GPU at a high resolution)
 *   perf_log=on      log the GPU time of our pass and the time between presents (always on in test runs)
 * Both frame sizes are shown at 4:3: that is how a VGA monitor showed 320x200 (mode 13h, non-square pixels) and
 * 640x480, and how the 2009 port shows them. F12 in a race still switches to plain bilinear, as in the game.
 * The filters work on the RGBA frame after the game's palette conversion, so palette fades and flashes are
 * filtered like any other frame (xBR and Scale2x compare colours within each frame only; no history).
 * scale2x, hq and sharp need GLSL fragment shaders (OpenGL 2.0). Without them (Microsoft's GDI renderer) all
 * modes fall back to nearest and crt is off; if only the hq or scale2x shader fails to build, or there are no
 * FBOs for scale2x, that mode falls back to sharp. hq is one pass straight into the window up to hq_max_pixels (default 3.7 million, 1440p/1600p);
 * above that (4K, 5K) xBR goes into a framebuffer object at a whole multiple of the frame and sharp-bilinear
 * scales the rest of the way, so its cost stays at the 1440p level (no FBOs: one pass at every size).
 *
 * Nothing here changes the game's timing: the frame is drawn once per game present, the swap is the game's.
 * Window handling: windows get a resizable frame and start at the largest whole multiple of 640x480 that fits;
 * a borderless window follows the monitor it is on (resolution changes, moved to another monitor).
 */
#include "dronline.h"
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SC_SHARP, SC_INTEGER, SC_SMOOTH, SC_STRETCH, SC_HQ, SC_SCALE2X, SC_COUNT };
static const char *const mode_names[SC_COUNT] = { "sharp", "integer", "smooth", "stretch", "hq", "scale2x" };
static int g_mode_race = SC_SCALE2X, g_mode_menu = SC_SCALE2X;   /* 320x200 frames (races, intro) / 640x480 (menus) */
static BOOL g_crt, g_perf;
static int g_force = -1;                                /* test: this mode for one redraw (scale_redraw) */
static long g_hq_max = 3700000;                        /* hq_max_pixels: above it xBR goes through an FBO */
static int g_epx_max_race = 2, g_epx_max_menu = 4;      /* scale2x_max(_race/_menu): the largest scale2x step */
static int g_perf_repeat = 1;                          /* test runs: perf_repeat=N draws our pass N times (GPU benchmark) */

/* ---- what the game does with its textures */
typedef void (WINAPI *bind_fn)(GLenum, GLuint);
typedef void (WINAPI *teximage_fn)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
typedef void (WINAPI *texparam_fn)(GLenum, GLenum, GLint);
static bind_fn real_bind;
static teximage_fn real_teximage;
static texparam_fn real_texparam;

static GLuint g_bound;                                      /* the game's bound 2D texture */
static struct { GLuint id; int w, h; GLint mag; } g_tex[8];  /* its textures: size, last mag filter it set */
static int g_frame_slot = -1, g_frame_w, g_frame_h;         /* the texture and size of the last frame */

static int slot_of(GLuint id, BOOL make)
{
    for (int i = 0; i < 8; i++) if (g_tex[i].id == id && g_tex[i].w) return i;
    if (!make) return -1;
    for (int i = 0; i < 8; i++) if (!g_tex[i].w) { g_tex[i].id = id; return i; }
    return -1;
}

static void WINAPI my_bind(GLenum target, GLuint id)
{
    if (target == GL_TEXTURE_2D) g_bound = id;
    real_bind(target, id);
}

static void WINAPI my_teximage(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *px)
{
    if (target == GL_TEXTURE_2D && level == 0) {
        int s = slot_of(g_bound, TRUE);
        if (s >= 0) { g_tex[s].w = w; g_tex[s].h = h; }
        dr_log("scale: texture %u is %dx%d", g_bound, w, h);
    }
    real_teximage(target, level, ifmt, w, h, border, fmt, type, px);
}

static void WINAPI my_texparam(GLenum target, GLenum pname, GLint v)
{
    if (target == GL_TEXTURE_2D && pname == GL_TEXTURE_MAG_FILTER) {
        int s = slot_of(g_bound, FALSE);
        if (s >= 0 && g_tex[s].mag != v) {
            dr_log("scale: the game sets texture %u to %s", g_bound, v == GL_LINEAR ? "GL_LINEAR" : "GL_NEAREST");
            g_tex[s].mag = v;
        }
    }
    real_texparam(target, pname, v);
}

/* overlay.c's glTexSubImage2D hook: a whole frame was uploaded into the bound texture */
void scale_frame(int w, int h)
{
    int s = slot_of(g_bound, FALSE);
    if (s < 0) return;
    g_frame_slot = s; g_frame_w = w; g_frame_h = h;
}

/* a scaling= value; smooth-hq and xbr are other names for hq, epx for scale2x */
static int parse_mode(const char *m, int def)
{
    if (!m || !*m) return def;
    for (int i = 0; i < SC_COUNT; i++) if (!_stricmp(m, mode_names[i])) return i;
    if (!_stricmp(m, "smooth-hq") || !_stricmp(m, "xbr")) return SC_HQ;
    if (!_stricmp(m, "epx")) return SC_SCALE2X;
    dr_log("scale: unknown scaling '%s', using %s", m, mode_names[def]);
    return def;
}

static BOOL is_on(const char *v)
{
    return !_stricmp(v, "on") || !_stricmp(v, "1") || !_stricmp(v, "yes") || !_stricmp(v, "true");
}

void scale_hook(void)
{
    int all = parse_mode(setting("scaling", "scale2x"), SC_SCALE2X);
    g_mode_race = parse_mode(setting("scaling_race", ""), all);
    g_mode_menu = parse_mode(setting("scaling_menu", ""), all);
    const char *c = setting("crt", "off");
    g_crt = is_on(c) || !_stricmp(c, "light");
    g_perf = g_test || is_on(setting("perf_log", "off"));
    long mx = atol(setting("hq_max_pixels", "3700000"));
    if (mx >= 64000) g_hq_max = mx;
    int em = atoi(setting("scale2x_max", "0")), er = atoi(setting("scale2x_max_race", "0")), en = atoi(setting("scale2x_max_menu", "0"));
    if (em >= 2 && em <= 4) g_epx_max_race = g_epx_max_menu = em;
    if (er >= 2 && er <= 4) g_epx_max_race = er;
    if (en >= 2 && en <= 4) g_epx_max_menu = en;
    if (g_test) { g_perf_repeat = atoi(setting("perf_repeat", "1")); if (g_perf_repeat < 1 || g_perf_repeat > 1000) g_perf_repeat = 1; }
    dr_log("scale: scaling race=%s menu=%s crt=%s scale2x_max race=%d menu=%d", mode_names[g_mode_race], mode_names[g_mode_menu],
           g_crt ? "on" : "off", g_epx_max_race, g_epx_max_menu);
    HMODULE exe = GetModuleHandleA(NULL);
    real_bind = (bind_fn)iat_patch(exe, "OPENGL32.dll", "glBindTexture", (void *)my_bind);
    if (!real_bind) real_bind = glBindTexture;
    real_teximage = (teximage_fn)iat_patch(exe, "OPENGL32.dll", "glTexImage2D", (void *)my_teximage);
    if (!real_teximage) real_teximage = glTexImage2D;
    real_texparam = (texparam_fn)iat_patch(exe, "OPENGL32.dll", "glTexParameteri", (void *)my_texparam);
    if (!real_texparam) real_texparam = glTexParameteri;
}

/* ---------------------------------------------------------------- the shaders */

typedef GLuint (APIENTRY *createshader_fn)(GLenum);
typedef void (APIENTRY *shadersource_fn)(GLuint, GLsizei, const char *const *, const GLint *);
typedef void (APIENTRY *uint_fn)(GLuint);
typedef void (APIENTRY *getiv_fn)(GLuint, GLenum, GLint *);
typedef void (APIENTRY *getlog_fn)(GLuint, GLsizei, GLsizei *, char *);
typedef GLuint (APIENTRY *create_fn)(void);
typedef void (APIENTRY *attach_fn)(GLuint, GLuint);
typedef GLint (APIENTRY *getloc_fn)(GLuint, const char *);
typedef void (APIENTRY *uniform1i_fn)(GLint, GLint);
typedef void (APIENTRY *uniform1f_fn)(GLint, GLfloat);
typedef void (APIENTRY *uniform2f_fn)(GLint, GLfloat, GLfloat);
typedef void (APIENTRY *genq_fn)(GLsizei, GLuint *);
typedef void (APIENTRY *beginq_fn)(GLenum, GLuint);
typedef void (APIENTRY *endq_fn)(GLenum);
typedef void (APIENTRY *getqi_fn)(GLuint, GLenum, GLint *);
typedef void (APIENTRY *getq64_fn)(GLuint, GLenum, unsigned long long *);
typedef void (APIENTRY *fbtex_fn)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef GLenum (APIENTRY *fbstatus_fn)(GLenum);
static struct {
    createshader_fn CreateShader; shadersource_fn ShaderSource; uint_fn CompileShader, LinkProgram, UseProgram;
    getiv_fn GetShaderiv, GetProgramiv; getlog_fn GetShaderInfoLog, GetProgramInfoLog; create_fn CreateProgram;
    attach_fn AttachShader; getloc_fn GetUniformLocation; uniform1i_fn Uniform1i; uniform1f_fn Uniform1f;
    uniform2f_fn Uniform2f;
    genq_fn GenQueries; beginq_fn BeginQuery; endq_fn EndQuery; getqi_fn GetQueryObjectiv; getq64_fn GetQueryObjectui64v;
    genq_fn GenFramebuffers; beginq_fn BindFramebuffer; fbtex_fn FramebufferTexture2D; fbstatus_fn CheckFramebufferStatus;
} gl;

static HGLRC g_ctx;            /* the context the programs below belong to (the game may recreate it) */
typedef struct { GLuint id; GLint tex, tex_size, src_size, scale, aa, crt, crt_div, factor; } prog_t;
static prog_t g_sharp, g_hq, g_epx;

/* sharp-bilinear ("sharp-bilinear-simple" formula); also plain bilinear (scale 1) and nearest-like (integer) */
static const char *const sharp_src =
    "#version 110\n"
    "uniform sampler2D tex;\n"
    "uniform vec2 tex_size;\n"   /* the texture in texels (512x256, 1024x512) */
    "uniform vec2 src_size;\n"   /* the frame in it (320x200, 640x480) */
    "uniform vec2 scale;\n"      /* screen pixels per frame pixel (1: plain bilinear) */
    "uniform float crt;\n"
    "uniform float crt_div;\n"   /* texels per line of the game's frame (scale2x: its factor), for the scanlines */
    "void main() {\n"
    "    vec2 texel = gl_TexCoord[0].xy * tex_size;\n"
    "    vec2 base = floor(texel);\n"
    "    vec2 d = fract(texel) - 0.5;\n"
    "    vec2 range = 0.5 - 0.5 / scale;\n"   /* inside it the pixel is solid; the rest blends over 1 screen pixel */
    "    vec2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    vec2 t = clamp(base + f, vec2(0.5), src_size - 0.5);\n"   /* never sample outside the frame */
    "    vec3 c = texture2D(tex, t / tex_size).rgb;\n"
    "    if (crt > 0.5) {\n"                  /* light scanlines: darker between the frame's lines */
    "        float y = abs(fract(texel.y / crt_div) - 0.5) * 2.0;\n"
    "        c *= (1.0 - 0.42 * y * y) * 1.12;\n"
    "    }\n"
    "    gl_FragColor = vec4(c, 1.0);\n"
    "}\n";

/* scale2x: one exact enlargement step, drawn at exactly factor x the input (2: Scale2x/EPX, 3: Scale3x) into an
 * FBO, nearest sampling. Every output pixel is a copy of E or of a neighbour; colours are compared exactly.
 * Neighbourhood (texture orientation; the rules are symmetric, so a flipped texture gives the same picture):
 *   A B C
 *   D E F
 *   G H I
 * The output pixel's place in E's block is mirrored into the top left quarter (swapping the neighbours to match),
 * so only the top left rules are needed:
 *   Scale2x, top left:  D == B, D != H, B != F  ->  D
 *   Scale3x, corner:    the same rule             ->  D
 *            top edge:  (corner rule and E != C) or (B == F, B != D, F != H and E != A)  ->  B
 *            left edge: (corner rule and E != G) or (D == H, D != B, H != F and E != A)  ->  D
 *            centre:    E */
static const char *const epx_src =
    "#version 110\n"
    "uniform sampler2D tex;\n"
    "uniform vec2 tex_size;\n"
    "uniform vec2 src_size;\n"
    "uniform float factor;\n"    /* 2.0 or 3.0 */
    "vec2 base;\n"
    "vec3 T(float x, float y) { return texture2D(tex, clamp(base + vec2(x, y), vec2(0.5), src_size - 0.5) / tex_size).rgb; }\n"
    "bool same(vec3 a, vec3 b) { return all(equal(a, b)); }\n"
    "void main() {\n"
    "    vec2 texel = gl_TexCoord[0].xy * tex_size;\n"
    "    base = floor(texel) + 0.5;\n"
    "    vec2 sub = floor(fract(texel) * factor);\n"        /* this pixel's place in the block: 0 .. factor-1 */
    "    vec3 E = T(0.0, 0.0), B = T(0.0, -1.0), D = T(-1.0, 0.0), F = T(1.0, 0.0), H = T(0.0, 1.0);\n"
    "    vec3 A = E, C = E, G = E, I = E, t;\n"
    "    if (factor > 2.5) { A = T(-1.0, -1.0); C = T(1.0, -1.0); G = T(-1.0, 1.0); I = T(1.0, 1.0); }\n"
    "    if (sub.x > factor - 1.5) { t = D; D = F; F = t; t = A; A = C; C = t; t = G; G = I; I = t; sub.x = 0.0; }\n"
    "    if (sub.y > factor - 1.5) { t = B; B = H; H = t; t = A; A = G; G = t; t = C; C = I; I = t; sub.y = 0.0; }\n"
    "    bool tl = same(D, B) && !same(D, H) && !same(B, F);\n"
    "    vec3 c = E;\n"
    "    if (sub.x < 0.5 && sub.y < 0.5) { if (tl) c = D; }\n"
    "    else if (sub.y < 0.5) {\n"                          /* Scale3x top edge */
    "        if ((tl && !same(E, C)) || (same(B, F) && !same(B, D) && !same(F, H) && !same(E, A))) c = B;\n"
    "    } else if (sub.x < 0.5) {\n"                        /* Scale3x left edge */
    "        if ((tl && !same(E, G)) || (same(D, H) && !same(D, B) && !same(H, F) && !same(E, A))) c = D;\n"
    "    }\n"
    "    gl_FragColor = vec4(c, 1.0);\n"
    "}\n";

/* hq: xBR level 2, ported from Hyllian's xBR-lv2 shader (libretro glsl-shaders, xbr/shaders/xbr-lv2.glsl,
 * "Hyllian's xBR-lv2 Shader, Copyright (C) 2011-2016 Hyllian - sergiogdb@gmail.com", MIT licence; it
 * "incorporates some of the ideas from SABR shader. Thanks to Joshua Street"). Its licence:
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
 *   associated documentation files (the "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the
 *   following conditions: The above copyright notice and this permission notice shall be included in all
 *   copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
 *   KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
 *   PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
 *   ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * Its default path (CORNER_C, smooth tips, no "small details"). Changes: GLSL 1.10 without a vertex shader
 * (fixed-function quad, neighbours fetched at texel centres, clamped to the frame inside the larger texture),
 * and the anti-aliasing width of the edge lines ("aa", 1/XBR_SCALE in the original) follows the real screen
 * scale, so the lines are about one screen pixel soft at any size. Optional scanlines as in the sharp shader. */
static const char *const hq_src =
    "#version 110\n"
    "uniform sampler2D tex;\n"
    "uniform vec2 tex_size;\n"
    "uniform vec2 src_size;\n"
    "uniform float aa;\n"        /* source pixels per screen pixel (the edge lines' blend width) */
    "uniform float crt;\n"
    "const vec3 rgbw = vec3(14.352, 28.176, 5.472);\n"
    "const vec4 Ao = vec4(1.0, -1.0, -1.0, 1.0), Bo = vec4(1.0, 1.0, -1.0, -1.0), Co = vec4(1.5, 0.5, -0.5, 0.5);\n"
    "const vec4 Ax = vec4(1.0, -1.0, -1.0, 1.0), Bx = vec4(0.5, 2.0, -0.5, -2.0), Cx = vec4(1.0, 1.0, -0.5, 0.0);\n"
    "const vec4 Ay = vec4(1.0, -1.0, -1.0, 1.0), By = vec4(2.0, 0.5, -2.0, -0.5), Cy = vec4(2.0, 0.0, -1.0, 0.5);\n"
    "const vec4 Ci = vec4(0.25);\n"
    "vec2 base;\n"
    "vec3 T(float x, float y) { return texture2D(tex, clamp(base + vec2(x, y), vec2(0.5), src_size - 0.5) / tex_size).rgb; }\n"
    "vec4 df(vec4 a, vec4 b) { return abs(a - b); }\n"
    "vec4 eq(vec4 a, vec4 b) { return step(df(a, b), vec4(15.0)); }\n"
    "vec4 neq(vec4 a, vec4 b) { return vec4(1.0) - eq(a, b); }\n"
    "vec4 diff(vec4 a, vec4 b) { return vec4(notEqual(a, b)); }\n"
    "vec4 wd(vec4 a, vec4 b, vec4 c, vec4 d, vec4 e, vec4 f, vec4 g, vec4 h) {\n"
    "    return df(a, b) + df(a, c) + df(d, e) + df(d, f) + 4.0 * df(g, h);\n"
    "}\n"
    "float c_df(vec3 a, vec3 b) { vec3 d = abs(a - b); return d.r + d.g + d.b; }\n"
    "void main() {\n"
    "    vec2 texel = gl_TexCoord[0].xy * tex_size;\n"
    "    base = floor(texel) + 0.5;\n"
    "    vec2 fp = fract(texel);\n"
    /*   A1 B1 C1      the 5x5 neighbourhood without its corners; E is this pixel
     * A0 A  B  C  C4
     * D0 D  E  F  F4
     * G0 G  H  I  I4
     *    G5 H5 I5 */
    "    vec3 B = T(0.0, -1.0), D = T(-1.0, 0.0), E = T(0.0, 0.0), F = T(1.0, 0.0), H = T(0.0, 1.0);\n"
    "    vec4 b = vec4(dot(B, rgbw), dot(D, rgbw), dot(H, rgbw), dot(F, rgbw));\n"
    "    vec4 e = vec4(dot(E, rgbw)), f = b.wxyz, h = b.zwxy;\n"
    "    vec4 irlv0 = diff(e, f) * diff(e, h);\n"
    "    vec3 col = E;\n"
    /* no corner where E differs from both its neighbours: every rule below is 0 and xBR returns E unchanged.
     * (flat areas, straight edges): skipping the other 16 fetches there gives exactly the same picture. */
    "    if (dot(irlv0, vec4(1.0)) > 0.0) {\n"
    "        vec3 A1 = T(-1.0, -2.0), B1 = T(0.0, -2.0), C1 = T(1.0, -2.0);\n"
    "        vec3 A = T(-1.0, -1.0), C = T(1.0, -1.0), G = T(-1.0, 1.0), I = T(1.0, 1.0);\n"
    "        vec3 G5 = T(-1.0, 2.0), H5 = T(0.0, 2.0), I5 = T(1.0, 2.0);\n"
    "        vec3 A0 = T(-2.0, -1.0), D0 = T(-2.0, 0.0), G0 = T(-2.0, 1.0);\n"
    "        vec3 C4 = T(2.0, -1.0), F4 = T(2.0, 0.0), I4 = T(2.0, 1.0);\n"
    "        vec4 c = vec4(dot(C, rgbw), dot(A, rgbw), dot(G, rgbw), dot(I, rgbw));\n"
    "        vec4 d = b.yzwx, g = c.zwxy, i = c.wxyz;\n"
    "        vec4 i4 = vec4(dot(I4, rgbw), dot(C1, rgbw), dot(A0, rgbw), dot(G5, rgbw));\n"
    "        vec4 i5 = vec4(dot(I5, rgbw), dot(C4, rgbw), dot(A1, rgbw), dot(G0, rgbw));\n"
    "        vec4 h5 = vec4(dot(H5, rgbw), dot(F4, rgbw), dot(B1, rgbw), dot(D0, rgbw));\n"
    "        vec4 f4 = h5.yzwx;\n"
    "        vec4 fx = Ao * fp.y + Bo * fp.x, fx_l = Ax * fp.y + Bx * fp.x, fx_u = Ay * fp.y + By * fp.x;\n"
    "        vec4 irlv1 = irlv0 * (neq(f, b) * neq(f, c) + neq(h, d) * neq(h, g)\n"
    "                     + eq(e, i) * (neq(f, f4) * neq(f, i4) + neq(h, h5) * neq(h, i5)) + eq(e, g) + eq(e, c));\n"
    "        vec4 irlv2l = diff(e, g) * diff(d, g), irlv2u = diff(e, c) * diff(b, c);\n"
    "        vec4 delta = vec4(aa), delta_l = vec4(0.5 * aa, aa, 0.5 * aa, aa), delta_u = delta_l.yxwz;\n"
    "        vec4 fx45i = clamp((fx + delta - Co - Ci) / (2.0 * delta), 0.0, 1.0);\n"
    "        vec4 fx45 = clamp((fx + delta - Co) / (2.0 * delta), 0.0, 1.0);\n"
    "        vec4 fx30 = clamp((fx_l + delta_l - Cx) / (2.0 * delta_l), 0.0, 1.0);\n"
    "        vec4 fx60 = clamp((fx_u + delta_u - Cy) / (2.0 * delta_u), 0.0, 1.0);\n"
    "        vec4 wd1 = wd(e, c, g, i, h5, f4, h, f), wd2 = wd(h, d, i5, f, i4, b, e, i);\n"
    "        vec4 edri = step(wd1, wd2) * irlv0;\n"
    "        vec4 edr = step(wd1 + vec4(0.1), wd2) * step(vec4(0.5), irlv1);\n"
    "        vec4 edr_l = step(2.0 * df(f, g), df(h, c)) * irlv2l * edr;\n"
    "        vec4 edr_u = step(2.0 * df(h, c), df(f, g)) * irlv2u * edr;\n"
    "        vec4 m = max(max(fx30 * edr_l, fx60 * edr_u), max(fx45 * edr, fx45i * edri));\n"
    "        vec4 px = step(df(e, f), df(e, h));\n"
    "        vec3 r1 = mix(mix(E, mix(H, F, px.x), m.x), mix(B, D, px.z), m.z);\n"
    "        vec3 r2 = mix(mix(E, mix(F, B, px.y), m.y), mix(D, H, px.w), m.w);\n"
    "        col = mix(r1, r2, step(c_df(E, r1), c_df(E, r2)));\n"
    "    }\n"
    "    if (crt > 0.5) {\n"
    "        float y = abs(fract(texel.y) - 0.5) * 2.0;\n"
    "        col *= (1.0 - 0.42 * y * y) * 1.12;\n"
    "    }\n"
    "    gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

static void *glproc(const char *name)
{
    void *p = (void *)wglGetProcAddress(name);
    if (p == (void *)1 || p == (void *)2 || p == (void *)3 || p == (void *)-1) p = NULL;
    return p;
}

static BOOL build(prog_t *pr, const char *name, const char *src)
{
    memset(pr, 0, sizeof *pr);
    GLuint sh = gl.CreateShader(0x8B30 /* GL_FRAGMENT_SHADER */);
    gl.ShaderSource(sh, 1, &src, NULL);
    gl.CompileShader(sh);
    GLint ok = 0; char msg[1024] = "";
    gl.GetShaderiv(sh, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!ok) { gl.GetShaderInfoLog(sh, sizeof msg, NULL, msg); dr_log("scale: %s shader does not compile: %s", name, msg); return FALSE; }
    GLuint p = gl.CreateProgram();
    gl.AttachShader(p, sh);
    gl.LinkProgram(p);
    gl.GetProgramiv(p, 0x8B82 /* GL_LINK_STATUS */, &ok);
    if (!ok) { gl.GetProgramInfoLog(p, sizeof msg, NULL, msg); dr_log("scale: %s shader does not link: %s", name, msg); return FALSE; }
    pr->tex = gl.GetUniformLocation(p, "tex");
    pr->tex_size = gl.GetUniformLocation(p, "tex_size");
    pr->src_size = gl.GetUniformLocation(p, "src_size");
    pr->scale = gl.GetUniformLocation(p, "scale");
    pr->aa = gl.GetUniformLocation(p, "aa");
    pr->crt = gl.GetUniformLocation(p, "crt");
    pr->crt_div = gl.GetUniformLocation(p, "crt_div");
    pr->factor = gl.GetUniformLocation(p, "factor");
    pr->id = p;
    dr_log("scale: %s shader ready", name);
    return TRUE;
}

/* ---- perf_log: GPU time of our pass (timer queries, GL 3.3 / ARB_timer_query) and the time between presents */
#define NQ 4
static struct {
    BOOL ok; GLuint q[NQ]; BOOL busy[NQ]; unsigned slot;
    int mode, w, h, n, gn; double gpu_sum, gpu_max, dt_sum, dt_max; LARGE_INTEGER last, freq;
} pf;

static void perf_init(void)
{
    pf.ok = FALSE;
    memset(pf.busy, 0, sizeof pf.busy);
    if (!g_perf) return;
#define Q(n) (*(void **)&gl.n = glproc("gl" #n))
    if (Q(GenQueries) && Q(BeginQuery) && Q(EndQuery) && Q(GetQueryObjectiv) && Q(GetQueryObjectui64v)) {
        gl.GenQueries(NQ, pf.q);
        pf.ok = TRUE;
    } else dr_log("scale: no timer queries: perf_log without GPU times");
#undef Q
    QueryPerformanceFrequency(&pf.freq);
}

static void perf_flush(const char *why)
{
    if (pf.n >= 30)
        dr_log("scale: perf %s %dx%d: gpu %.3f ms avg, %.3f max (%d samples); present every %.2f ms avg (%.1f fps), %.2f max; %d frames%s",
               mode_names[pf.mode], pf.w, pf.h, pf.gn ? pf.gpu_sum / pf.gn : -1.0, pf.gpu_max, pf.gn,
               pf.dt_sum / pf.n, pf.dt_sum > 0 ? 1000.0 * pf.n / pf.dt_sum : 0.0, pf.dt_max, pf.n, why);
    pf.n = pf.gn = 0; pf.gpu_sum = pf.gpu_max = pf.dt_sum = pf.dt_max = 0;
}

/* before our draw: collect finished queries, count the present, start a query */
static void perf_begin(int mode, int w, int h)
{
    if (!g_perf || g_force >= 0) return;
    if (mode != pf.mode || w != pf.w || h != pf.h) { perf_flush(""); pf.mode = mode; pf.w = w; pf.h = h; }
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (pf.last.QuadPart && pf.freq.QuadPart) {
        double dt = 1000.0 * (double)(now.QuadPart - pf.last.QuadPart) / (double)pf.freq.QuadPart;
        if (dt < 1000) { pf.dt_sum += dt; if (dt > pf.dt_max) pf.dt_max = dt; pf.n++; }
    }
    pf.last = now;
    if (pf.n >= 600) perf_flush(", interval");
    if (!pf.ok) return;
    unsigned s = pf.slot++ % NQ;
    if (pf.busy[s]) {
        GLint avail = 0;
        gl.GetQueryObjectiv(pf.q[s], 0x8867 /* GL_QUERY_RESULT_AVAILABLE */, &avail);
        if (avail) {
            unsigned long long ns = 0;
            gl.GetQueryObjectui64v(pf.q[s], 0x8866 /* GL_QUERY_RESULT */, &ns);
            double ms = ns / 1e6 / g_perf_repeat;   /* one draw (perf_repeat draws it several times) */
            pf.gpu_sum += ms; if (ms > pf.gpu_max) pf.gpu_max = ms; pf.gn++;
        } else {
            gl.GetQueryObjectui64v(pf.q[s], 0x8866, &(unsigned long long){0});   /* rare: wait, the slot is needed */
        }
        pf.busy[s] = FALSE;
    }
    gl.BeginQuery(0x88BF /* GL_TIME_ELAPSED */, pf.q[s]);
    pf.busy[s] = TRUE;
}

static void perf_end(void)
{
    if (g_perf && pf.ok && g_force < 0) gl.EndQuery(0x88BF);
}

/* ---- framebuffer objects (GL 3.0 / ARB or EXT_framebuffer_object): FB_HQ for hq above its pixel budget,
 * FB_EPX1 / FB_EPX2 for the scale2x steps (2x or 3x; 4x is 2x into FB_EPX1, then 2x of that into FB_EPX2).
 *
 * hq above a pixel budget: xBR costs about 20 times sharp per screen pixel. When the frame's rectangle has
 * more than hq_max_pixels (default 3.7 million: 1920x1440 and 2133x1600 are drawn directly), xBR is drawn
 * into an FBO at the largest whole multiple of the frame within that budget (4K: 2240x1400 for a race,
 * 1920x1440 for a menu) and sharp-bilinear scales that the rest of the way. So 4K and 5K cost about what 1440p
 * costs. Without FBOs hq is drawn directly at any size. */
enum { FB_HQ, FB_EPX1, FB_EPX2, FB_COUNT };
static BOOL g_fbo_ok;
static struct { GLuint fb, tex; int w, h; } g_fbo[FB_COUNT];

static void fbo_init(void)
{
    memset(g_fbo, 0, sizeof g_fbo);
#define F(n) ((*(void **)&gl.n = glproc("gl" #n)) || (*(void **)&gl.n = glproc("gl" #n "EXT")))
    g_fbo_ok = F(GenFramebuffers) && F(BindFramebuffer) && F(FramebufferTexture2D) && F(CheckFramebufferStatus);
#undef F
    if (!g_fbo_ok) dr_log("scale: no framebuffer objects: hq is drawn directly at every size, scale2x becomes sharp");
}

/* FBO i at w x h (made or resized when needed); FALSE when it cannot be made */
static BOOL fbo_size(int i, int w, int h)
{
    if (!g_fbo_ok) return FALSE;
    if (g_fbo[i].w == w && g_fbo[i].h == h) return TRUE;
    if (!g_fbo[i].tex) glGenTextures(1, &g_fbo[i].tex);
    if (!g_fbo[i].fb) gl.GenFramebuffers(1, &g_fbo[i].fb);
    GLint prev_fb = 0;
    glGetIntegerv(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &prev_fb);
    glBindTexture(GL_TEXTURE_2D, g_fbo[i].tex);
    glTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /* GL_CLAMP_TO_EDGE */);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    gl.BindFramebuffer(0x8D40 /* GL_FRAMEBUFFER */, g_fbo[i].fb);
    gl.FramebufferTexture2D(0x8D40, 0x8CE0 /* GL_COLOR_ATTACHMENT0 */, GL_TEXTURE_2D, g_fbo[i].tex, 0);
    GLenum st = gl.CheckFramebufferStatus(0x8D40);
    gl.BindFramebuffer(0x8D40, (GLuint)prev_fb);
    if (st != 0x8CD5 /* GL_FRAMEBUFFER_COMPLETE */) {
        dr_log("scale: framebuffer %dx%d not complete (0x%x): no FBO steps (hq direct, scale2x as sharp)", w, h, st);
        g_fbo_ok = FALSE;
        return FALSE;
    }
    g_fbo[i].w = w; g_fbo[i].h = h;
    dr_dbg("scale: framebuffer %d at %dx%d", i, w, h);
    return TRUE;
}

/* 0: draw hq directly; else the multiple of the frame xBR is drawn at before sharp-bilinear takes over */
static int hq_factor(int fw, int fh, int w, int h)
{
    if (!g_sharp.id || (double)w * h <= (double)g_hq_max) return 0;
    int k = w / fw < h / fh ? w / fw : h / fh;          /* never larger than the window: scale >= 1 after */
    while (k > 2 && (double)fw * k * fh * k > (double)g_hq_max) k--;
    if (k < 2 || !fbo_size(FB_HQ, fw * k, fh * k)) return 0;
    return k;
}

/* scale2x: the largest of 4, 3 and 2 whose enlargement of the frame fits the w x h rectangle (so the last step
 * to the screen only enlarges); 0 when none fits or the FBOs or shaders are missing (then: sharp) */
static int epx_factor(int fw, int fh, int w, int h)
{
    if (!g_epx.id || !g_sharp.id) return 0;
    for (int k = fw <= 320 ? g_epx_max_race : g_epx_max_menu; k >= 2; k--) {
        if (fw * k > w || fh * k > h) continue;
        if (k == 4 ? fbo_size(FB_EPX1, fw * 2, fh * 2) && fbo_size(FB_EPX2, fw * 4, fh * 4) : fbo_size(FB_EPX1, fw * k, fh * k))
            return k;
        return 0;
    }
    return 0;
}

static void use_prog(const prog_t *pr, float tw, float th, float fw, float fh, float sx, float sy, BOOL crt, float crt_div)
{
    gl.UseProgram(pr->id);
    gl.Uniform1i(pr->tex, 0);
    gl.Uniform2f(pr->tex_size, tw, th);
    gl.Uniform2f(pr->src_size, fw, fh);
    if (pr->scale >= 0) gl.Uniform2f(pr->scale, sx, sy);
    /* xBR's edge lines blend over about one screen pixel: half a screen pixel either side, in source pixels */
    if (pr->aa >= 0) gl.Uniform1f(pr->aa, 0.5f * (1.0f / sx + 1.0f / sy));
    if (pr->factor >= 0) gl.Uniform1f(pr->factor, sx);
    if (pr->crt >= 0) gl.Uniform1f(pr->crt, crt ? 1.0f : 0.0f);
    if (pr->crt_div >= 0) gl.Uniform1f(pr->crt_div, crt_div);
}

/* x, y: bottom left; (u0, v0) is the frame's top left */
static void quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(u0, v1); glVertex2f(x, y);
    glTexCoord2f(u1, v1); glVertex2f(x + w, y);
    glTexCoord2f(u1, v0); glVertex2f(x + w, y + h);
    glTexCoord2f(u0, v0); glVertex2f(x, y + h);
    glEnd();
}

/* draw into FBO i (its whole area); the caller binds the input texture and program first */
static void fbo_draw(int i, float u0, float v0, float u1, float v1)
{
    int FW = g_fbo[i].w, FH = g_fbo[i].h;
    gl.BindFramebuffer(0x8D40 /* GL_FRAMEBUFFER */, g_fbo[i].fb);
    glViewport(0, 0, FW, FH);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, FW, 0, FH, -1, 1); glMatrixMode(GL_MODELVIEW);
    quad(0, 0, (float)FW, (float)FH, u0, v0, u1, v1);
}

/* bind FBO i's picture as the texture, with this filter */
static void fbo_bind_tex(int i, GLint filt)
{
    glBindTexture(GL_TEXTURE_2D, g_fbo[i].tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
}

static void shader_init(void)
{
    memset(&g_sharp, 0, sizeof g_sharp); memset(&g_hq, 0, sizeof g_hq); memset(&g_epx, 0, sizeof g_epx);
    dr_log("scale: OpenGL %s, %s, %s", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER),
           (const char *)glGetString(GL_VENDOR));
#define P(n) if (!(*(void **)&gl.n = glproc("gl" #n))) { dr_log("scale: no gl" #n ": no shaders, nearest/bilinear only"); return; }
    P(CreateShader) P(ShaderSource) P(CompileShader) P(LinkProgram) P(UseProgram) P(GetShaderiv) P(GetProgramiv)
    P(GetShaderInfoLog) P(GetProgramInfoLog) P(CreateProgram) P(AttachShader) P(GetUniformLocation) P(Uniform1i)
    P(Uniform1f) P(Uniform2f)
#undef P
    build(&g_sharp, "sharp-bilinear", sharp_src);
    build(&g_hq, "hq (xBR-lv2)", hq_src);
    build(&g_epx, "scale2x (Scale2x/Scale3x)", epx_src);
    fbo_init();
    perf_init();
}

/* ---------------------------------------------------------------- where the frame goes */

static HWND g_hwnd;
static int g_cw, g_ch;                      /* the client area at the last present */
static struct { int x, y, w, h, fw, fh; BOOL valid; } g_dest;   /* the frame's rectangle, GL (from the bottom) */

/* the frame's rectangle in a cw x ch client area for a fw x fh frame; returns the mode used */
static int place(int mode, int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h)
{
    if (mode == SC_STRETCH) { *x = 0; *y = 0; *w = cw; *h = ch; return mode; }
    if (mode == SC_INTEGER) {
        for (int ky = ch / fh; ky >= 1; ky--) {
            int kx = (int)((double)ky * fh * 4.0 / 3.0 / fw + 0.5);
            if (kx < 1) kx = 1;
            while (kx > 1 && kx * fw > cw) kx--;
            if (kx * fw > cw) continue;
            /* not much further from 4:3 than the next smaller ky would be: take it */
            *w = kx * fw; *h = ky * fh; *x = (cw - *w) / 2; *y = (ch - *h) / 2;
            return mode;
        }
        mode = SC_SHARP;                    /* the window is smaller than the frame */
    }
    int w43 = ch * 4 / 3;
    if (w43 <= cw) { *w = w43; *h = ch; } else { *w = cw; *h = cw * 3 / 4; }
    *x = (cw - *w) / 2; *y = (ch - *h) / 2;
    return mode;
}

static int monitor_of(HWND h, RECT *r, BOOL work)
{
    MONITORINFO mi = { sizeof mi };
    HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    if (!m || !GetMonitorInfoA(m, &mi)) return 0;
    *r = work ? mi.rcWork : mi.rcMonitor;
    return 1;
}

/* SDL 1.2 pins a window that is not SDL_RESIZABLE (a borderless one too) to the video mode's size in
 * WM_GETMINMAXINFO, so it could not follow a monitor change, and Windows limits windows to about the desktop
 * size (test runs use bigger virtual screens). We answer that message ourselves. */
static WNDPROC g_old_proc;
static BOOL g_borderless;

static LRESULT CALLBACK my_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_GETMINMAXINFO) {
        LRESULT r = DefWindowProcA(h, msg, wp, lp);
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMaxTrackSize.x = mm->ptMaxTrackSize.y = 16384;
        mm->ptMinTrackSize.x = 160; mm->ptMinTrackSize.y = 120;
        return r;
    }
    return CallWindowProcA(g_old_proc, h, msg, wp, lp);
}

static void subclass(HWND h)
{
    if (!h || (WNDPROC)GetWindowLongPtrA(h, GWLP_WNDPROC) == my_proc) return;
    g_old_proc = (WNDPROC)SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)my_proc);
}

static BOOL parse_size(const char *s, int *w, int *h)
{
    return s && sscanf(s, "%dx%d", w, h) == 2 && *w >= 160 && *h >= 120 && *w <= 16384 && *h <= 16384;
}

/* a window's client size (test runs: DR_TEST_SIZE; settings.ini window_size=WxH; else the largest whole
 * multiple of 640x480 that fits the monitor's work area) */
static void window_size(HWND h, DWORD style, DWORD exstyle, int *cw, int *ch)
{
    char v[32] = "";
    if (g_test) {                                    /* test runs: 640x480 unless DR_TEST_SIZE says otherwise */
        if (!GetEnvironmentVariableA("DR_TEST_SIZE", v, sizeof v) || !parse_size(v, cw, ch)) { *cw = 640; *ch = 480; }
        return;
    }
    if (parse_size(setting("window_size", "auto"), cw, ch)) return;
    RECT wa = { 0, 0, 1280, 960 };
    monitor_of(h, &wa, TRUE);
    RECT fr = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&fr, style, FALSE, exstyle);
    int aw = (wa.right - wa.left) - (fr.right - fr.left), ah = (wa.bottom - wa.top) - (fr.bottom - fr.top);
    int k = 1;
    while (640 * (k + 1) <= aw && 480 * (k + 1) <= ah) k++;
    *cw = 640 * k; *ch = 480 * k;
}

/* after SDL_SetVideoMode: our window proc, and the window's real size */
void scale_video_mode(SDL_Surface *s, uint32_t flags, BOOL borderless)
{
    if (!s || !(flags & SDL_OPENGL)) return;        /* the software renderer draws at the surface size */
    HDC dc = wglGetCurrentDC();
    HWND h = dc ? WindowFromDC(dc) : NULL;
    if (!h) { dr_log("scale: no window for the GL context"); return; }
    g_hwnd = h;
    g_borderless = borderless;
    subclass(h);
    if (flags & SDL_FULLSCREEN) return;             /* a real display mode: the game's size */
    if (borderless) {
        RECT m;
        if (monitor_of(h, &m, FALSE))
            SetWindowPos(h, NULL, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    DWORD style = (DWORD)GetWindowLongPtrA(h, GWL_STYLE), ex = (DWORD)GetWindowLongPtrA(h, GWL_EXSTYLE);
    int cw, ch;
    window_size(h, style, ex, &cw, &ch);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRectEx(&r, style, FALSE, ex);
    int ww = r.right - r.left, wh = r.bottom - r.top, x = 0, y = 0;
    RECT wa;
    if (!g_test && monitor_of(h, &wa, TRUE)) {
        x = wa.left + ((wa.right - wa.left) - ww) / 2; y = wa.top + ((wa.bottom - wa.top) - wh) / 2;
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
    }
    SetWindowPos(h, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    RECT c; GetClientRect(h, &c);
    dr_log("scale: window client %ldx%ld (asked %dx%d)", c.right, c.bottom, cw, ch);
}

/* test helper (dr-test-<pid>.size): resize the window's inside, as a user dragging its edge would */
void scale_resize_client(int cw, int ch)
{
    if (!g_hwnd || cw < 160 || ch < 120) return;
    DWORD style = (DWORD)GetWindowLongPtrA(g_hwnd, GWL_STYLE), ex = (DWORD)GetWindowLongPtrA(g_hwnd, GWL_EXSTYLE);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRectEx(&r, style, FALSE, ex);
    SetWindowPos(g_hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
    dr_log("scale: window resized to an inside of %dx%d", cw, ch);
}

/* a borderless window covers the monitor it is on, also after a resolution change or a move */
static void follow_monitor(HWND h)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (!g_borderless || now - last < 500 || IsIconic(h)) return;
    last = now;
    RECT m, w;
    if (!monitor_of(h, &m, FALSE) || !GetWindowRect(h, &w)) return;
    if (!EqualRect(&m, &w)) {
        dr_log("scale: borderless window %ldx%ld at %ld,%ld -> monitor %ldx%ld at %ld,%ld", w.right - w.left, w.bottom - w.top,
               w.left, w.top, m.right - m.left, m.bottom - m.top, m.left, m.top);
        SetWindowPos(h, NULL, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

/* before SDL_GL_SwapBuffers: the frame again, scaled into the whole client area. *cw, *ch: the client size. */
void scale_present(int *cw, int *ch)
{
    HGLRC ctx = wglGetCurrentContext();
    HDC dc = wglGetCurrentDC();
    HWND h = dc ? WindowFromDC(dc) : NULL;
    g_dest.valid = FALSE;
    if (!ctx || !h || g_frame_slot < 0) return;
    if (ctx != g_ctx) { g_ctx = ctx; shader_init(); }
    if (h != g_hwnd) { g_hwnd = h; subclass(h); }
    follow_monitor(h);
    RECT rc;
    if (!GetClientRect(h, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
    int W = rc.right, H = rc.bottom;
    if (W != g_cw || H != g_ch) { dr_log("scale: client area %dx%d", W, H); g_cw = W; g_ch = H; }
    *cw = W; *ch = H;

    int fw = g_frame_w, fh = g_frame_h, tw = g_tex[g_frame_slot].w, th = g_tex[g_frame_slot].h;
    if (fw <= 0 || fh <= 0 || tw < fw || th < fh) return;
    int mode = fw <= 320 ? g_mode_race : g_mode_menu;
    if (fw == 320 && g_tex[g_frame_slot].mag == GL_LINEAR) mode = SC_SMOOTH;   /* F12 / -smooth in a race */
    if (g_force >= 0) mode = g_force;                                         /* test: scale_redraw */
    if (mode == SC_HQ && !g_hq.id) mode = SC_SHARP;                           /* no hq shader: sharp */
    int x, y, w, hh;
    mode = place(mode, W, H, fw, fh, &x, &y, &w, &hh);
    g_dest.x = x; g_dest.y = y; g_dest.w = w; g_dest.h = hh; g_dest.fw = fw; g_dest.fh = fh; g_dest.valid = TRUE;
    int k = mode == SC_HQ ? hq_factor(fw, fh, w, hh) : 0;   /* >0: xBR into the FBO at k x the frame, then sharp */
    int e = mode == SC_SCALE2X ? epx_factor(fw, fh, w, hh) : 0;   /* scale2x: 2, 3 or 4 x the frame, then the screen */
    if (mode == SC_SCALE2X && !e) mode = SC_SHARP;                            /* too small for 2x, or no FBOs */
    /* scale2x's last step: whole multiples (nearest, only the frame's own colours) or sharp-bilinear */
    BOOL e_int = e && w % (fw * e) == 0 && hh % (fh * e) == 0;
    const prog_t *pr = mode == SC_HQ ? &g_hq : g_sharp.id ? &g_sharp : NULL;

    static int last_mode = -1, last_fw, lw, lh, lk;
    if (mode != last_mode || fw != last_fw || w != lw || hh != lh || k + 8 * e != lk) {
        char via[80] = "";
        if (k) snprintf(via, sizeof via, ", xBR at %dx%d then sharp", fw * k, fh * k);
        if (e) snprintf(via, sizeof via, ", %s to %dx%d then %s", e == 3 ? "Scale3x" : e == 4 ? "Scale2x twice" : "Scale2x",
                        fw * e, fh * e, e_int ? "whole multiples" : "sharp");
        dr_log("scale: %dx%d frame -> %dx%d at %d,%d in %dx%d (%s%s%s%s)", fw, fh, w, hh, x, y, W, H, mode_names[mode],
               via, pr ? "" : ", no shader", g_crt && pr ? ", crt" : "");
        last_mode = mode; last_fw = fw; lw = w; lh = hh; lk = k + 8 * e;
    }

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glMatrixMode(GL_TEXTURE); glPushMatrix(); glLoadIdentity();
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_LIGHTING);
    glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE);
    perf_begin(mode, w, hh);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glColor4f(1, 1, 1, 1);
    real_bind(GL_TEXTURE_2D, g_tex[g_frame_slot].id);
    /* hq and scale2x fetch texel centres (nearest is exact); sharp blends between texels itself (linear) */
    GLint filt = mode == SC_HQ || e ? GL_NEAREST : pr || mode == SC_SMOOTH ? GL_LINEAR : GL_NEAREST;
    real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
    real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
    float u1 = (float)fw / tw, v1 = (float)fh / th;
    if (!pr && filt == GL_LINEAR) {          /* keep plain bilinear inside the frame: half a texel in */
        u1 -= 0.5f / tw; v1 -= 0.5f / th;
    }
    float u0 = !pr && filt == GL_LINEAR ? 0.5f / tw : 0, v0 = !pr && filt == GL_LINEAR ? 0.5f / th : 0;
    float sx = (float)w / fw, sy = (float)hh / fh;
    BOOL crt = g_crt && sy >= 3.0f;
    const float ou0 = u0, ov0 = v0, ou1 = u1, ov1 = v1;
    GLint prev_fb = 0;
    if (k || e) glGetIntegerv(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &prev_fb);
    for (int rep = 0; rep < (g_force < 0 ? g_perf_repeat : 1); rep++) {   /* test runs: perf_repeat */
        u0 = ou0; v0 = ov0; u1 = ou1; v1 = ov1;
        real_bind(GL_TEXTURE_2D, g_tex[g_frame_slot].id);
        int last = -1;                       /* the FBO whose picture goes to the screen */
        if (k) {
            /* pass 1: xBR at k x the frame into the FBO (its bottom row is the frame's bottom, as on the screen) */
            use_prog(&g_hq, tw, th, fw, fh, (float)k, (float)k, crt, 1);
            fbo_draw(FB_HQ, u0, v0, u1, v1);
            last = FB_HQ;
        } else if (e) {
            /* Scale2x or Scale3x of the frame into FB_EPX1; for 4x Scale2x once more, into FB_EPX2 */
            use_prog(&g_epx, tw, th, fw, fh, e == 3 ? 3.0f : 2.0f, 0, FALSE, 1);
            fbo_draw(FB_EPX1, u0, v0, u1, v1);
            last = FB_EPX1;
            if (e == 4) {
                fbo_bind_tex(FB_EPX1, GL_NEAREST);
                use_prog(&g_epx, (float)g_fbo[FB_EPX1].w, (float)g_fbo[FB_EPX1].h, (float)g_fbo[FB_EPX1].w,
                         (float)g_fbo[FB_EPX1].h, 2.0f, 0, FALSE, 1);
                fbo_draw(FB_EPX2, 0, 1, 1, 0);
                last = FB_EPX2;
            }
        } else if (pr) {
            if (mode == SC_SMOOTH) use_prog(pr, tw, th, fw, fh, 1, 1, crt, 1);
            else use_prog(pr, tw, th, fw, fh, sx, sy, crt, 1);
        }
        if (last >= 0) {
            /* pass 2: that picture into the window with sharp-bilinear (scale >= 1: k, e never exceed the
             * rectangle); at whole multiples sharp-bilinear samples texel centres only: nearest, exact colours */
            int FW = g_fbo[last].w, FH = g_fbo[last].h;
            gl.BindFramebuffer(0x8D40, (GLuint)prev_fb);
            glViewport(0, 0, W, H);
            glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, W, 0, H, -1, 1); glMatrixMode(GL_MODELVIEW);
            fbo_bind_tex(last, e_int ? GL_NEAREST : GL_LINEAR);
            use_prog(&g_sharp, (float)FW, (float)FH, (float)FW, (float)FH, (float)w / FW, (float)hh / FH,
                     e ? crt : FALSE, e ? (float)e : 1.0f);
            u0 = 0; u1 = 1; v0 = 1; v1 = 0;
        }
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        quad((float)x, (float)y, (float)w, (float)hh, u0, v0, u1, v1);
    }
    if (pr) gl.UseProgram(0);
    perf_end();
    /* the game sets its filters again before its next draw; give it back the one it chose anyway */
    real_bind(GL_TEXTURE_2D, g_tex[g_frame_slot].id);
    if (g_tex[g_frame_slot].mag) {
        real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, g_tex[g_frame_slot].mag);
        real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, g_tex[g_frame_slot].mag);
    }
    real_bind(GL_TEXTURE_2D, g_bound);
    glMatrixMode(GL_TEXTURE); glPopMatrix();
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glPopAttrib();
}

/* test helper (dr-test-<pid>.compare): draw the current frame again with another scaling mode (NULL: the
 * normal one), in the same present, so pictures of several modes show exactly the same game frame */
void scale_redraw(const char *mode, int *cw, int *ch)
{
    g_force = mode ? parse_mode(mode, SC_HQ) : -1;
    scale_present(cw, ch);
    g_force = -1;
}

/* the frame's rectangle in the window at the last present (GL coordinates, from the bottom left) */
BOOL scale_dest(int *x, int *y, int *w, int *h)
{
    if (!g_dest.valid) return FALSE;
    *x = g_dest.x; *y = g_dest.y; *w = g_dest.w; *h = g_dest.h;
    return TRUE;
}

/* a point in the window's client area (SDL: from the top left) as a pixel of the frame on the screen
 * (640x480 menus, 320x200 races), clamped to the frame. FALSE when nothing was presented yet. */
BOOL scale_window_to_frame(int wx, int wy, int *fx, int *fy)
{
    if (!g_dest.valid || g_dest.w <= 0 || g_dest.h <= 0) return FALSE;
    int top = g_ch - (g_dest.y + g_dest.h);                    /* the frame's top edge, from the top */
    int x = (int)((double)(wx - g_dest.x) * g_dest.fw / g_dest.w);
    int y = (int)((double)(wy - top) * g_dest.fh / g_dest.h);
    if (wx < g_dest.x) x = 0;
    if (wy < top) y = 0;
    *fx = x < 0 ? 0 : x >= g_dest.fw ? g_dest.fw - 1 : x;
    *fy = y < 0 ? 0 : y >= g_dest.fh ? g_dest.fh - 1 : y;
    return TRUE;
}

/* SDL_PollEvent: mouse events carry frame coordinates instead of window ones (dr.exe itself reads no mouse
 * events; this keeps them right for anything that does, like our own menus later). SDL 1.2 layout: type at 0,
 * x and y (Uint16) at 4 and 6 in both SDL_MouseMotionEvent and SDL_MouseButtonEvent. */
void scale_mouse(SDL_Event *ev)
{
    uint8_t *b = (uint8_t *)ev;
    if (b[0] != SDL_MOUSEMOTION && b[0] != SDL_MOUSEBUTTONDOWN && b[0] != SDL_MOUSEBUTTONUP) return;
    uint16_t *xy = (uint16_t *)(b + 4);
    int fx, fy;
    if (scale_window_to_frame(xy[0], xy[1], &fx, &fy)) { xy[0] = (uint16_t)fx; xy[1] = (uint16_t)fy; }
}
