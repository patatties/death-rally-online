/* dronline.h - Death Rally Online: our SDL.dll, a thin wrapper around Remedy's SDL 1.2.13 (renamed
 * SDL_remedy.dll). dr.exe imports 27 SDL functions; most are forwarded unchanged (SDL.def), a few are ours
 * (sdl.c). From inside the process we also patch a few of dr.exe's imports (fopen for the profile folder,
 * glViewport/glTexSubImage2D to see the game's frame).
 */
#ifndef DRONLINE_H
#define DRONLINE_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>

#define STR2(x) #x
#define STR(x) STR2(x)
#ifndef DR_VERSION_RAW
#define DR_VERSION_RAW 0.0.0
#endif
#define DR_VERSION STR(DR_VERSION_RAW)

/* ---- SDL 1.2 types (only the parts we touch; layout of SDL 1.2.13, 32-bit) */
typedef struct {
    void *palette;
    uint8_t BitsPerPixel, BytesPerPixel;
    uint8_t Rloss, Gloss, Bloss, Aloss;
    uint8_t Rshift, Gshift, Bshift, Ashift;
    uint32_t Rmask, Gmask, Bmask, Amask;
} SDL_PixelFormat;

typedef struct {
    uint32_t flags;
    SDL_PixelFormat *format;
    int w, h;
    uint16_t pitch;
    void *pixels;
} SDL_Surface;

#define SDL_FULLSCREEN 0x80000000u
#define SDL_OPENGL     0x00000002u
#define SDL_NOFRAME    0x00000020u
#define SDL_RESIZABLE  0x00000010u

#define SDL_KEYDOWN 2
#define SDL_KEYUP   3
#define SDL_MOUSEMOTION     4
#define SDL_MOUSEBUTTONDOWN 5
#define SDL_MOUSEBUTTONUP   6
#define SDL_QUIT    12

typedef struct { uint8_t scancode; int sym; int mod; uint16_t unicode; } SDL_keysym;
typedef struct { uint8_t type, which, state; SDL_keysym keysym; } SDL_KeyboardEvent;
typedef union { uint8_t type; SDL_KeyboardEvent key; } SDL_Event;   /* 20 bytes, as in SDL 1.2: never write more */
_Static_assert(sizeof(SDL_Event) == 20, "SDL 1.2 event size");

/* ---- main.c */
extern char g_game_dir[MAX_PATH];   /* folder of dr.exe (the run folder for the one-file build) */
extern char g_profile[MAX_PATH];    /* %USERPROFILE%\Documents\My Games\Death Rally (DR_PROFILE in tests) */
extern BOOL g_test;                 /* DR_TEST=1: test helper mod\test\dr.ps1 */
extern BOOL g_single;               /* started by the one-file DeathRally.exe (DR_PAK set) */
BOOL env_is(const char *name, const char *val);
const char *setting(const char *key, const char *def);   /* settings.ini in the profile: key=value */
void settings_reload(const char *extra);       /* settings.ini read again (+ extra "key=value" lines, in memory only) */
void dr_mkdirs(const char *path);               /* creates the parent folders of path */
void late_init(void);                           /* SDL_Init: pre-launcher, then the hooks that read settings */

BOOL setting_save(const char *key, const char *val);   /* settings.ini: key=value written (in place) and read again */
void ini_put(char *buf, size_t cap, const char *key, const char *val);   /* key=value into the text of an ini file */

/* ---- args.c: command line switches (+connect, +connect_lobby, -host ..., --update-only; README) */
enum { ARG_NONE, ARG_CONNECT, ARG_LOBBY, ARG_HOST };
enum { WHO_ALL, WHO_FRIENDS, WHO_PRIVATE };
#define DR_NAME_MAX 10                  /* the game's name dialog takes 10 characters */
typedef struct {
    int action;                         /* ARG_* */
    BOOL host_steam;                    /* -host steam (else lan) */
    char target[64]; uint16_t port;     /* +connect */
    unsigned long long lobby;           /* +connect_lobby */
    char name[16];                      /* -name ("" not given) */
    int races, money, weapons;          /* -1: not given */
    uint8_t tracks[9]; int ntracks;     /* -tracks (0: random) */
    int who;                            /* WHO_* (Steam lobby type) */
    char password[64];                  /* -password ("" none); never logged */
    BOOL update_only;                   /* --update-only */
} DrArgs;
extern DrArgs g_args;
void args_parse(void);
void args_hook(void);                  /* lan.c: dr.exe keeps at most 10 arguments */

/* ---- log.c: dr-online.log (log_level, log_folder, log_copy_to in settings.ini) */
enum { LOG_OFF, LOG_NORMAL, LOG_DEBUG };
extern int g_log_level;
#define DR_DEBUG_ON (g_log_level >= LOG_DEBUG)
void dr_log(const char *fmt, ...);              /* a normal line */
void dr_dbg(const char *fmt, ...);              /* a debug line (log_level=debug only) */
void log_init(void);                            /* DllMain, first */
void log_open(void);                            /* DllMain, after the settings: lines so far go into the file */
void log_apply(void);                           /* after the pre-launcher: level, folder and copying again */
void log_copy_start(void);
void log_close(BOOL process_exit);              /* DLL_PROCESS_DETACH: last lines, last copy */
extern BOOL g_log_append;                       /* --update-only: add to dr-online.log, do not start a new one */
int log_level_of(const char *v);                /* "off"/"normal"/"debug" (0/1/2) -> LOG_*, -1 unknown */
BOOL log_copy_dir(const char *dir, char out[MAX_PATH]);   /* <dir>\<COMPUTERNAME>, FALSE: cannot write there */
const char *log_path(void);
const char *log_dir(void);

/* ---- prelaunch.c: the settings window before the game starts (SDL_Init) */
void prelaunch_run(void);                       /* shows it unless skipped; Quit ends the process */
void prelaunch_art_capture(void);               /* SDL_GL_SwapBuffers: the main menu picture for its header */

/* ---- profile.c: dr.exe's fopen goes to the profile folder for everything it writes */
void profile_hook(void);

/* ---- vfs.c: vanilla files read straight from the repack DeathRally.exe (DRPAK002), no unpack */
void vfs_init(void);
void vfs_hook_module(HMODULE m);
void vfs_shutdown(void);

/* ---- iat.c */
void *iat_patch(HMODULE mod, const char *dll, const char *func, void *repl);

/* ---- overlay.c: the version, small, in the main menu */
void overlay_hook(void);                        /* glViewport / glTexSubImage2D of dr.exe */
void overlay_gl(int win_w, int win_h);          /* before SDL_GL_SwapBuffers */
void overlay_surface(SDL_Surface *s);           /* before SDL_UpdateRect (software renderer, -nogl) */
BOOL overlay_save_frame(const char *path);     /* test helper: the raw 640x480 frame */
extern BOOL g_in_menu;                          /* the last frame was the main menu */

/* ---- scale.c: the frame on the screen at any window size (settings.ini scaling=, crt=, window_size=) */
void scale_hook(void);                          /* glBindTexture / glTexImage2D / glTexParameteri of dr.exe */
void scale_frame(int w, int h);                 /* a whole frame was uploaded into the bound texture */
void scale_video_mode(SDL_Surface *s, uint32_t flags, BOOL borderless);   /* after SDL_SetVideoMode */
void scale_present(int *cw, int *ch);           /* before SDL_GL_SwapBuffers; the client size */
BOOL scale_dest(int *x, int *y, int *w, int *h);    /* the frame in the window (GL, from the bottom) */
BOOL scale_window_to_frame(int wx, int wy, int *fx, int *fy);
void scale_mouse(SDL_Event *ev);                /* mouse events: window -> frame coordinates */
void scale_resize_client(int cw, int ch);       /* test helper: resize the window's inside */
void scale_redraw(const char *mode, int *cw, int *ch);   /* test helper: the frame again in another scaling mode (NULL: normal) */
/* ---- testmode.c */
void test_init(void);
void test_frame_gl(int w, int h);
void test_frame_surface(SDL_Surface *s);
int test_poll(SDL_Event *ev);                   /* 1: a scripted key event was put in *ev */

/* ---- lan.c (setup screens) + net.c (transport): LAN multiplayer, on unless settings.ini multiplayer=off */
void lan_hook(void);
int lan_inject(void *sdl_event);                /* a key of ours (an accepted Steam invite), 1: put in *ev */

/* ---- update.c: self-update of a folder install */
void update_start(void);
int update_only(void);                          /* --update-only: the check now, 0 current/updated, 1 failed, 2 off */
void steam_dll_check(void);
#endif
