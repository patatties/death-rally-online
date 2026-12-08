/* overlay.c - the mod's version, small, in the bottom right corner of the main menu (troubleshooting/tests).
 *
 * The game draws its 640x480 frame (menus; races are 320x200 scaled into it) into one OpenGL texture
 * (glTexSubImage2D) and stretches it over the viewport (glViewport); the software renderer (-nogl) writes the
 * scaled frame into the SDL screen surface. We watch dr.exe's glViewport and glTexSubImage2D to know where the
 * frame is and which screen it shows, and draw the version on top just before the frame is presented.
 */
#include "dronline.h"
#include <GL/gl.h>
#include <string.h>
#include <stdlib.h>

BOOL g_in_menu;
static int vp_x, vp_y, vp_w, vp_h;

typedef void (WINAPI *viewport_fn)(GLint, GLint, GLsizei, GLsizei);
typedef void (WINAPI *texsub_fn)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static viewport_fn real_viewport;
static texsub_fn real_texsub;

static void WINAPI my_viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    vp_x = x; vp_y = y; vp_w = w; vp_h = h;
    real_viewport(x, y, w, h);
}

/* the main menu: recognised from the frame itself (menu_sample below) */
static BOOL frame_is_main_menu(const uint8_t *px, int w, int h, GLenum fmt, GLenum type);

static struct { const uint8_t *px; int w, h; GLenum fmt, type; } g_last;   /* the last whole frame */

static void WINAPI my_texsub(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *px)
{
    static int last_w, last_h; static GLenum last_fmt, last_type;
    if (w != last_w || h != last_h || fmt != last_fmt || type != last_type) {
        dr_log("frame: glTexSubImage2D %dx%d at %d,%d format 0x%x type 0x%x", w, h, x, y, fmt, type);
        last_w = w; last_h = h; last_fmt = fmt; last_type = type;
    }
    if (x == 0 && y == 0 && px) {
        g_in_menu = frame_is_main_menu(px, w, h, fmt, type);
        g_last.px = px; g_last.w = w; g_last.h = h; g_last.fmt = fmt; g_last.type = type;
        scale_frame(w, h);
    }
    real_texsub(target, level, x, y, w, h, fmt, type, px);
}

void overlay_hook(void)
{
    HMODULE exe = GetModuleHandleA(NULL);
    real_viewport = (viewport_fn)iat_patch(exe, "OPENGL32.dll", "glViewport", (void *)my_viewport);
    if (!real_viewport) real_viewport = glViewport;
    real_texsub = (texsub_fn)iat_patch(exe, "OPENGL32.dll", "glTexSubImage2D", (void *)my_texsub);
    if (!real_texsub) real_texsub = glTexSubImage2D;
}

/* ---------------------------------------------------------------- main menu detection */

/* The 24-bit pixel at (x, y) of a frame as 0xRRGGBB, or -1 when the format is not one we know. */
static long frame_px(const uint8_t *px, int w, int h, GLenum fmt, GLenum type, int x, int y)
{
    if (x >= w || y >= h) return -1;
    if (type == GL_UNSIGNED_BYTE && fmt == GL_RGB) { const uint8_t *p = px + (y * w + x) * 3; return p[0] << 16 | p[1] << 8 | p[2]; }
    if (type == GL_UNSIGNED_BYTE && fmt == GL_RGBA) { const uint8_t *p = px + (y * w + x) * 4; return p[0] << 16 | p[1] << 8 | p[2]; }
    if (type == GL_UNSIGNED_BYTE && fmt == 0x80E1 /* GL_BGRA */) { const uint8_t *p = px + (y * w + x) * 4; return p[2] << 16 | p[1] << 8 | p[0]; }
    if (type == GL_UNSIGNED_BYTE && fmt == 0x80E0 /* GL_BGR */) { const uint8_t *p = px + (y * w + x) * 3; return p[2] << 16 | p[1] << 8 | p[0]; }
    if (type == 0x8363 /* GL_UNSIGNED_SHORT_5_6_5 */) { unsigned v = ((const uint16_t *)px)[y * w + x]; return ((v >> 11) & 31) << 19 | ((v >> 5) & 63) << 10 | (v & 31) << 3; }
    return -1;
}

#include "menusig.h"

static BOOL frame_is_main_menu(const uint8_t *px, int w, int h, GLenum fmt, GLenum type)
{
    if (w != 640 || h != 480) return FALSE;
    int hit = 0;
    for (size_t i = 0; i < sizeof menu_sig / sizeof menu_sig[0]; i++) {
        long c = frame_px(px, w, h, fmt, type, menu_sig[i].x, menu_sig[i].y);
        if (c < 0) return FALSE;
        int lum = (int)((c >> 16) & 255) + (int)((c >> 8) & 255) + (int)(c & 255);
        if (menu_sig[i].bright ? lum > 380 : lum < 90) hit++;
    }
    return hit * 10 >= (int)(sizeof menu_sig / sizeof menu_sig[0]) * 9;   /* 90 % of the samples match */
}

/* test helper: the last frame as the game drew it (before scaling), as a 24-bit BMP */
BOOL overlay_save_frame(const char *path)
{
    if (!g_last.px || g_last.w <= 0 || g_last.h <= 0 || frame_px(g_last.px, g_last.w, g_last.h, g_last.fmt, g_last.type, 0, 0) < 0) return FALSE;
    int w = g_last.w, h = g_last.h, stride = (w * 3 + 3) & ~3;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    BITMAPFILEHEADER bf = { 0x4D42, (DWORD)(sizeof bf + sizeof(BITMAPINFOHEADER) + stride * h), 0, 0, sizeof bf + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER bi = { sizeof bi, w, h, 1, 24, BI_RGB, 0, 0, 0, 0, 0 };
    DWORD wr; WriteFile(f, &bf, sizeof bf, &wr, NULL); WriteFile(f, &bi, sizeof bi, &wr, NULL);
    uint8_t *row = calloc(1, stride);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            long c = frame_px(g_last.px, w, h, g_last.fmt, g_last.type, x, y);
            row[x * 3] = (uint8_t)c; row[x * 3 + 1] = (uint8_t)(c >> 8); row[x * 3 + 2] = (uint8_t)(c >> 16);
        }
        WriteFile(f, row, stride, &wr, NULL);
    }
    free(row); CloseHandle(f);
    return TRUE;
}

/* ---------------------------------------------------------------- the text */

/* 3x5 glyphs, rows top to bottom, 3 bits each (bit 2 = left column) */
static const uint8_t *glyph(char c)
{
    static const uint8_t digits[10][5] = {
        {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
        {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,1,1}, {7,5,7,5,7}, {7,5,7,1,7} };
    static const uint8_t dot[5] = {0,0,0,0,2}, vee[5] = {0,0,5,5,2};
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c == '.') return dot;
    if (c == 'v') return vee;
    return NULL;
}

static const char g_text[] = "v" DR_VERSION;

/* calls put(x, y, shade) for every pixel of the text in 640x480 frame coordinates (shade 0: shadow, 1: text) */
static void text_pixels(void (*put)(int x, int y, int shade, void *ctx), void *ctx)
{
    int n = (int)strlen(g_text);
    int x0 = 640 - 4 - n * 4, y0 = 459;          /* right of the "Use arrow keys ..." line, above the bottom bar */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            const uint8_t *g = glyph(g_text[i]); if (!g) continue;
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 3; c++)
                    if (g[r] & (4 >> c)) put(x0 + i * 4 + c + (pass ? 0 : 1), y0 + r + (pass ? 0 : 1), pass, ctx);
        }
}

/* ---- OpenGL */

static void gl_put(int x, int y, int shade, void *ctx)
{
    (void)ctx;
    if (shade) glColor3ub(200, 200, 200); else glColor3ub(0, 0, 0);
    glVertex2f((GLfloat)x, (GLfloat)y); glVertex2f((GLfloat)x + 1, (GLfloat)y);
    glVertex2f((GLfloat)x + 1, (GLfloat)y + 1); glVertex2f((GLfloat)x, (GLfloat)y + 1);
}

void overlay_gl(int win_w, int win_h)
{
    if (!g_in_menu) return;
    int x = vp_x, y = vp_y, w = vp_w, h = vp_h;
    if (!scale_dest(&x, &y, &w, &h) && (w <= 0 || h <= 0)) { x = 0; y = 0; w = win_w; h = win_h; }   /* scale.c drew the frame there */
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glOrtho(0, 640, 480, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glViewport(x, y, w, h);
    glDisable(GL_TEXTURE_2D); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glBegin(GL_QUADS);
    text_pixels(gl_put, NULL);
    glEnd();
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glPopAttrib();
}

/* ---- software renderer: straight into the screen surface (the frame is scaled to fit, centred) */

typedef struct { SDL_Surface *s; int ox, oy; double sc; } surf_ctx;

static void surf_put(int x, int y, int shade, void *vctx)
{
    surf_ctx *c = vctx;
    SDL_PixelFormat *f = c->s->format;
    uint8_t v = shade ? 200 : 0;
    uint32_t col = ((uint32_t)(v >> f->Rloss) << f->Rshift) | ((uint32_t)(v >> f->Gloss) << f->Gshift) | ((uint32_t)(v >> f->Bloss) << f->Bshift);
    int x0 = c->ox + (int)(x * c->sc), x1 = c->ox + (int)((x + 1) * c->sc);
    int y0 = c->oy + (int)(y * c->sc), y1 = c->oy + (int)((y + 1) * c->sc);
    for (int yy = y0; yy < y1 && yy < c->s->h; yy++)
        for (int xx = x0; xx < x1 && xx < c->s->w; xx++) {
            uint8_t *p = (uint8_t *)c->s->pixels + yy * c->s->pitch + xx * f->BytesPerPixel;
            switch (f->BytesPerPixel) {
            case 2: *(uint16_t *)p = (uint16_t)col; break;
            case 3: p[0] = (uint8_t)col; p[1] = (uint8_t)(col >> 8); p[2] = (uint8_t)(col >> 16); break;
            case 4: *(uint32_t *)p = col; break;
            }
        }
}

void overlay_surface(SDL_Surface *s)
{
    if (!g_in_menu || !s->pixels || !s->format || s->format->BytesPerPixel < 2) return;
    surf_ctx c = { s, 0, 0, 1.0 };
    double sx = s->w / 640.0, sy = s->h / 480.0;
    c.sc = sx < sy ? sx : sy;
    c.ox = (int)((s->w - 640 * c.sc) / 2); c.oy = (int)((s->h - 480 * c.sc) / 2);
    text_pixels(surf_put, &c);
}
