/* scale.c - how the game's frame reaches the screen: sharp scaling at any window size and aspect.
 *
 * dr.exe (OpenGL path, its present function at 0x43b580) converts its 8-bit frame to RGBA and uploads it with
 * glTexSubImage2D into one of two textures: 320x200 (races, intro) into a 512x256 texture, 640x480 (menus) into
 * a 1024x512 one. It then clears and draws one quad: in a window over the whole viewport, in fullscreen over a
 * 4:3 part of it. glViewport is only set when the video mode changes (to the size it asked SDL for).
 * Races use GL_NEAREST (GL_LINEAR after F12 / -smooth), menus always GL_LINEAR.
 *
 * We draw the frame again just before SDL_GL_SwapBuffers, over the game's own picture, into the real client
 * area of the window (whatever its size: borderless on a 4K or 21:9 monitor, a resized window):
 *   scaling=sharp    (default) 4:3, pillarboxed/letterboxed, sharp-bilinear: every source pixel stays a solid
 *                    block, only the one output pixel on a block edge is blended (no blur, no uneven pixels)
 *   scaling=integer  whole multiples only (largest that fits, per axis, as close to 4:3 as possible), nearest
 *   scaling=smooth   4:3, plain bilinear (soft)
 *   scaling=stretch  the whole window (ignores the aspect), sharp-bilinear
 *   crt=on           light scanlines (only where a source line covers 3 or more screen lines)
 * Both frame sizes are shown at 4:3: that is how a VGA monitor showed 320x200 (mode 13h, non-square pixels) and
 * 640x480, and how the 2009 port shows them. F12 in a race still switches to plain bilinear, as in the game.
 * The sharp filter needs a GLSL fragment shader (OpenGL 2.0); without one (Microsoft's GDI renderer) sharp,
 * integer and stretch fall back to nearest and crt is off.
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

enum { SC_SHARP, SC_INTEGER, SC_SMOOTH, SC_STRETCH };
static const char *const mode_names[] = { "sharp", "integer", "smooth", "stretch" };
static int g_mode = SC_SHARP;
static BOOL g_crt;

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

void scale_hook(void)
{
    const char *m = setting("scaling", "sharp");
    for (int i = 0; i < 4; i++) if (!_stricmp(m, mode_names[i])) g_mode = i;
    const char *c = setting("crt", "off");
    g_crt = !_stricmp(c, "on") || !_stricmp(c, "1") || !_stricmp(c, "light") || !_stricmp(c, "yes");
    dr_log("scale: scaling=%s crt=%s", mode_names[g_mode], g_crt ? "on" : "off");
    HMODULE exe = GetModuleHandleA(NULL);
    real_bind = (bind_fn)iat_patch(exe, "OPENGL32.dll", "glBindTexture", (void *)my_bind);
    if (!real_bind) real_bind = glBindTexture;
    real_teximage = (teximage_fn)iat_patch(exe, "OPENGL32.dll", "glTexImage2D", (void *)my_teximage);
    if (!real_teximage) real_teximage = glTexImage2D;
    real_texparam = (texparam_fn)iat_patch(exe, "OPENGL32.dll", "glTexParameteri", (void *)my_texparam);
    if (!real_texparam) real_texparam = glTexParameteri;
}

/* ---------------------------------------------------------------- the sharp-bilinear shader */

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
static struct {
    createshader_fn CreateShader; shadersource_fn ShaderSource; uint_fn CompileShader, LinkProgram, UseProgram;
    getiv_fn GetShaderiv, GetProgramiv; getlog_fn GetShaderInfoLog, GetProgramInfoLog; create_fn CreateProgram;
    attach_fn AttachShader; getloc_fn GetUniformLocation; uniform1i_fn Uniform1i; uniform1f_fn Uniform1f;
    uniform2f_fn Uniform2f;
} gl;

static HGLRC g_ctx;            /* the context the program below belongs to (the game may recreate it) */
static GLuint g_prog;
static GLint u_tex, u_tex_size, u_src_size, u_scale, u_crt;

static const char *const frag_src =
    "#version 110\n"
    "uniform sampler2D tex;\n"
    "uniform vec2 tex_size;\n"   /* the texture in texels (512x256, 1024x512) */
    "uniform vec2 src_size;\n"   /* the frame in it (320x200, 640x480) */
    "uniform vec2 scale;\n"      /* screen pixels per frame pixel (1: plain bilinear) */
    "uniform float crt;\n"
    "void main() {\n"
    "    vec2 texel = gl_TexCoord[0].xy * tex_size;\n"
    "    vec2 base = floor(texel);\n"
    "    vec2 d = fract(texel) - 0.5;\n"
    "    vec2 range = 0.5 - 0.5 / scale;\n"   /* inside it the pixel is solid; the rest blends over 1 screen pixel */
    "    vec2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    vec2 t = clamp(base + f, vec2(0.5), src_size - 0.5);\n"   /* never sample outside the frame */
    "    vec3 c = texture2D(tex, t / tex_size).rgb;\n"
    "    if (crt > 0.5) {\n"                  /* light scanlines: darker between the frame's lines */
    "        float y = abs(fract(texel.y) - 0.5) * 2.0;\n"
    "        c *= (1.0 - 0.42 * y * y) * 1.12;\n"
    "    }\n"
    "    gl_FragColor = vec4(c, 1.0);\n"
    "}\n";

static void *glproc(const char *name)
{
    void *p = (void *)wglGetProcAddress(name);
    if (p == (void *)1 || p == (void *)2 || p == (void *)3 || p == (void *)-1) p = NULL;
    return p;
}

static void shader_init(void)
{
    g_prog = 0;
    dr_log("scale: OpenGL %s, %s, %s", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER),
           (const char *)glGetString(GL_VENDOR));
#define P(n) if (!(*(void **)&gl.n = glproc("gl" #n))) { dr_log("scale: no gl" #n ": no shaders, nearest/bilinear only"); return; }
    P(CreateShader) P(ShaderSource) P(CompileShader) P(LinkProgram) P(UseProgram) P(GetShaderiv) P(GetProgramiv)
    P(GetShaderInfoLog) P(GetProgramInfoLog) P(CreateProgram) P(AttachShader) P(GetUniformLocation) P(Uniform1i)
    P(Uniform1f) P(Uniform2f)
#undef P
    GLuint sh = gl.CreateShader(0x8B30 /* GL_FRAGMENT_SHADER */);
    gl.ShaderSource(sh, 1, &frag_src, NULL);
    gl.CompileShader(sh);
    GLint ok = 0; char msg[512] = "";
    gl.GetShaderiv(sh, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!ok) { gl.GetShaderInfoLog(sh, sizeof msg, NULL, msg); dr_log("scale: shader does not compile: %s", msg); return; }
    GLuint p = gl.CreateProgram();
    gl.AttachShader(p, sh);
    gl.LinkProgram(p);
    gl.GetProgramiv(p, 0x8B82 /* GL_LINK_STATUS */, &ok);
    if (!ok) { gl.GetProgramInfoLog(p, sizeof msg, NULL, msg); dr_log("scale: shader does not link: %s", msg); return; }
    u_tex = gl.GetUniformLocation(p, "tex");
    u_tex_size = gl.GetUniformLocation(p, "tex_size");
    u_src_size = gl.GetUniformLocation(p, "src_size");
    u_scale = gl.GetUniformLocation(p, "scale");
    u_crt = gl.GetUniformLocation(p, "crt");
    g_prog = p;
    dr_log("scale: sharp-bilinear shader ready");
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
    int mode = g_mode;
    if (fw == 320 && g_tex[g_frame_slot].mag == GL_LINEAR) mode = SC_SMOOTH;   /* F12 / -smooth in a race */
    int x, y, w, hh;
    mode = place(mode, W, H, fw, fh, &x, &y, &w, &hh);
    g_dest.x = x; g_dest.y = y; g_dest.w = w; g_dest.h = hh; g_dest.fw = fw; g_dest.fh = fh; g_dest.valid = TRUE;

    static int last_mode = -1, last_fw, lw, lh;
    if (mode != last_mode || fw != last_fw || w != lw || hh != lh) {
        dr_log("scale: %dx%d frame -> %dx%d at %d,%d in %dx%d (%s%s%s)", fw, fh, w, hh, x, y, W, H, mode_names[mode],
               g_prog ? "" : ", no shader", g_crt && g_prog ? ", crt" : "");
        last_mode = mode; last_fw = fw; lw = w; lh = hh;
    }

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glMatrixMode(GL_TEXTURE); glPushMatrix(); glLoadIdentity();
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_LIGHTING);
    glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    real_bind(GL_TEXTURE_2D, g_tex[g_frame_slot].id);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    GLint filt = g_prog || mode == SC_SMOOTH ? GL_LINEAR : GL_NEAREST;
    real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
    real_texparam(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
    float u1 = (float)fw / tw, v1 = (float)fh / th;
    if (!g_prog && filt == GL_LINEAR) {      /* keep plain bilinear inside the frame: half a texel in */
        u1 -= 0.5f / tw; v1 -= 0.5f / th;
    }
    float u0 = !g_prog && filt == GL_LINEAR ? 0.5f / tw : 0, v0 = !g_prog && filt == GL_LINEAR ? 0.5f / th : 0;
    if (g_prog) {
        gl.UseProgram(g_prog);
        gl.Uniform1i(u_tex, 0);
        gl.Uniform2f(u_tex_size, (float)tw, (float)th);
        gl.Uniform2f(u_src_size, (float)fw, (float)fh);
        if (mode == SC_SMOOTH) gl.Uniform2f(u_scale, 1, 1);
        else gl.Uniform2f(u_scale, (float)w / fw, (float)hh / fh);
        gl.Uniform1f(u_crt, g_crt && (float)hh / fh >= 3.0f ? 1.0f : 0.0f);
    }
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(u0, v1); glVertex2f((float)x, (float)y);
    glTexCoord2f(u1, v1); glVertex2f((float)(x + w), (float)y);
    glTexCoord2f(u1, v0); glVertex2f((float)(x + w), (float)(y + hh));
    glTexCoord2f(u0, v0); glVertex2f((float)x, (float)(y + hh));
    glEnd();
    if (g_prog) gl.UseProgram(0);
    /* the game sets its filters again before its next draw; give it back the one it chose anyway */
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
