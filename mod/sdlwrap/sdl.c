/* sdl.c - the SDL functions we change; every other one dr.exe imports is forwarded to SDL_remedy.dll (SDL.def).
 *
 * SDL_SetVideoMode: "display" in settings.ini. borderless (default): the game's fullscreen request becomes a
 *   frameless window covering the monitor, so there is no display mode switch (no black flashes, alt-tab works,
 *   overlays and screenshots work). fullscreen: as the game asks. window: always a window.
 *   Test mode: always a window (the hidden desktop has no monitor to switch).
 *   OpenGL windows get SDL_RESIZABLE; scale.c then sizes them (window_size=) and keeps a borderless one on
 *   its monitor.
 * SDL_GL_SwapBuffers: scale.c draws the frame into the whole window (scaling=, crt=) first.
 * SDL_GL_SwapBuffers / SDL_UpdateRect: the version in the main menu, test screenshots.
 * SDL_PollEvent: test keys. SDL_Init: the pre-launcher window and our hooks (main.c late_init), then the
 *   self-update check (folder install) in the background.
 */
#include "dronline.h"
#include <stdio.h>
#include <string.h>

static HMODULE g_real;
static void *real(const char *name)
{
    if (!g_real) {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\SDL_remedy.dll", g_game_dir);
        g_real = LoadLibraryA(p);
        if (!g_real) {
            MessageBoxA(NULL, "SDL_remedy.dll (Remedy's original SDL.dll) is missing next to dr.exe.\n"
                        "Install Death Rally Online again (install.cmd).", "Death Rally", MB_ICONERROR);
            ExitProcess(1);
        }
        vfs_hook_module(g_real);                  /* SDL_RWFromFile reads the game data: serve from the archive */
    }
    return (void *)GetProcAddress(g_real, name);
}
#define REAL(type, name) static __typeof__(type) r_; if (!r_) r_ = (__typeof__(type))real(name)

static int g_win_w, g_win_h;
static SDL_Surface *g_screen;
static BOOL g_gl;

__declspec(dllexport) int __cdecl SDL_Init(uint32_t flags)
{
    REAL(int (__cdecl *)(uint32_t), "SDL_Init");
    late_init();                                  /* the pre-launcher window (once), then our hooks */
    if (g_test) {
        /* never at a position on the user's screen; the hidden desktop has room anyway */
        SetEnvironmentVariableA("SDL_VIDEO_WINDOW_POS", "0,0");
    }
    int r = r_(flags);
    dr_log("SDL_Init(0x%x) = %d", flags, r);
    static BOOL once;
    if (!once) { once = TRUE; update_start(); steam_dll_check(); }
    return r;
}

static void monitor_size(int *w, int *h)
{
    POINT pt = { 0, 0 };
    HMONITOR m = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof mi };
    if (m && GetMonitorInfoA(m, &mi)) { *w = mi.rcMonitor.right - mi.rcMonitor.left; *h = mi.rcMonitor.bottom - mi.rcMonitor.top; }
    else { *w = GetSystemMetrics(SM_CXSCREEN); *h = GetSystemMetrics(SM_CYSCREEN); }
}

__declspec(dllexport) SDL_Surface *__cdecl SDL_SetVideoMode(int w, int h, int bpp, uint32_t flags)
{
    REAL(SDL_Surface *(__cdecl *)(int, int, int, uint32_t), "SDL_SetVideoMode");
    const char *disp = setting("display", "borderless");
    uint32_t f = flags;
    int ow = w, oh = h;
    BOOL borderless = FALSE;
    /* The game computes its viewport from the size it asks for (fullscreen: the desktop size), so the size
     * stays as asked; only the kind of window changes. */
    if (g_test || !_stricmp(disp, "window")) {
        f &= ~SDL_FULLSCREEN;
        if (f & SDL_OPENGL) f |= SDL_RESIZABLE;           /* scale.c sizes it; the user may resize it */
    } else if (_stricmp(disp, "fullscreen") && (f & SDL_FULLSCREEN)) {
        int mw, mh; monitor_size(&mw, &mh);
        f = (f & ~SDL_FULLSCREEN) | SDL_NOFRAME;
        borderless = TRUE;
        if (w != mw || h != mh) dr_log("borderless: the game asks for %dx%d, the monitor is %dx%d", w, h, mw, mh);
        SetEnvironmentVariableA("SDL_VIDEO_WINDOW_POS", "0,0");
        SetEnvironmentVariableA("SDL_VIDEO_CENTERED", NULL);
    } else if (!(f & SDL_FULLSCREEN) && !g_test) {
        SetEnvironmentVariableA("SDL_VIDEO_WINDOW_POS", NULL);
        SetEnvironmentVariableA("SDL_VIDEO_CENTERED", "1");
        if (f & SDL_OPENGL) f |= SDL_RESIZABLE;
    }
    SDL_Surface *s = r_(w, h, bpp, f);
    dr_log("SDL_SetVideoMode(%d, %d, %d, 0x%x) as (%d, %d, 0x%x) [display=%s] = %p %dx%d %dbpp",
           ow, oh, bpp, flags, w, h, f, disp, (void *)s, s ? s->w : 0, s ? s->h : 0, s && s->format ? s->format->BitsPerPixel : 0);
    if (s) { g_screen = s; g_win_w = s->w; g_win_h = s->h; g_gl = (f & SDL_OPENGL) != 0; }
    scale_video_mode(s, f, borderless);
    return s;
}

__declspec(dllexport) void __cdecl SDL_GL_SwapBuffers(void)
{
    REAL(void (__cdecl *)(void), "SDL_GL_SwapBuffers");
    int w = g_win_w, h = g_win_h;
    scale_present(&w, &h);                        /* the frame, scaled to the window as it is now */
    overlay_gl(w, h);
    prelaunch_art_capture();
    if (g_test) test_frame_gl(w, h);
    r_();
}

__declspec(dllexport) void __cdecl SDL_UpdateRect(SDL_Surface *s, int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    REAL(void (__cdecl *)(SDL_Surface *, int32_t, int32_t, uint32_t, uint32_t), "SDL_UpdateRect");
    if (s && s == g_screen && !g_gl) {
        overlay_surface(s);
        if (g_test) test_frame_surface(s);
    }
    r_(s, x, y, w, h);
}

__declspec(dllexport) int __cdecl SDL_PollEvent(SDL_Event *ev)
{
    REAL(int (__cdecl *)(SDL_Event *), "SDL_PollEvent");
    if (g_test) {
        /* the test desktop gets no real input anyway; scripted keys only */
        if (ev && test_poll(ev)) return 1;
    }
    if (ev && lan_inject(ev)) return 1;            /* an accepted Steam invite leaves the network page's menu */
    int r = r_(ev);
    if (r && ev) scale_mouse(ev);
    return r;
}

__declspec(dllexport) void __cdecl SDL_WM_SetCaption(const char *title, const char *icon)
{
    REAL(void (__cdecl *)(const char *, const char *), "SDL_WM_SetCaption");
    char t[256];
    snprintf(t, sizeof t, "%s - Death Rally Online %s", title ? title : "Death Rally", DR_VERSION);
    r_(t, icon);
}
