/* main.c - start of our SDL.dll: paths, log, settings, DPI awareness, the hooks into dr.exe. */
#include "dronline.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

char g_game_dir[MAX_PATH], g_profile[MAX_PATH];
BOOL g_test, g_single;
static FILE *g_logf;
static CRITICAL_SECTION g_log_cs;

/* found by the updaters in a new SDL.dll before it is installed: proves the download is ours, of that version */
__attribute__((used)) const char g_version_marker[] = "DRONLINE-VERSION=" DR_VERSION;

BOOL env_is(const char *name, const char *val)
{
    char v[16]; DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n && n < sizeof v && !strcmp(v, val);
}

void dr_log(const char *fmt, ...)
{
    if (!g_logf) return;
    EnterCriticalSection(&g_log_cs);
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_logf, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(g_logf, fmt, ap); va_end(ap);
    fputc('\n', g_logf); fflush(g_logf);
    LeaveCriticalSection(&g_log_cs);
}

static void mkdirs(const char *dir)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\", dir);
    for (char *s = p + 3; *s; s++) if (*s == '\\') { *s = 0; CreateDirectoryA(p, NULL); *s = '\\'; }
}

/* settings.ini in the profile: plain "key=value" lines, '#' or ';' starts a comment */
static char g_ini[4096];
const char *setting(const char *key, const char *def)
{
    static char val[16][128]; static int slot;
    size_t kl = strlen(key);
    for (const char *l = g_ini; *l; ) {
        const char *e = strchr(l, '\n'); if (!e) e = l + strlen(l);
        while (l < e && (*l == ' ' || *l == '\t')) l++;
        if ((size_t)(e - l) > kl && !_strnicmp(l, key, kl)) {
            const char *v = l + kl;
            while (v < e && (*v == ' ' || *v == '\t')) v++;
            if (v < e && *v == '=') {
                v++; while (v < e && (*v == ' ' || *v == '\t')) v++;
                const char *ve = e; while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) ve--;
                char *o = val[slot++ & 15]; size_t n = (size_t)(ve - v); if (n > 127) n = 127;
                memcpy(o, v, n); o[n] = 0; return o;
            }
        }
        l = *e ? e + 1 : e;
    }
    return def;
}

static void load_settings(void)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\settings.ini", g_profile);
    FILE *f = fopen(p, "rb");
    if (!f) {
        f = fopen(p, "wb");
        if (f) {
            fputs("# Death Rally Online settings (this file is only read at start)\r\n"
                  "# display: borderless (fullscreen window on the desktop, default), fullscreen (the game's own\r\n"
                  "#          fullscreen mode) or window. Alt+Enter still switches between full screen and a window.\r\n"
                  "display=borderless\r\n"
                  "# scaling: hq (4:3, a pixel-art upscaler: smooth edges, crisp detail, default),\r\n"
                  "#          sharp (4:3, sharp pixel blocks without blur), integer (whole multiples only),\r\n"
                  "#          smooth (4:3, bilinear) or stretch (the whole screen)\r\n"
                  "# scaling_race / scaling_menu: the same, only for races (320x200) or menus (640x480)\r\n"
                  "scaling=hq\r\n"
                  "# crt: on (light scanlines) or off (default)\r\n"
                  "crt=off\r\n"
                  "# window_size: the window's inside at start, auto (largest multiple of 640x480 that fits) or e.g. 1280x960\r\n"
                  "window_size=auto\r\n"
                  "# update: on (look for a newer Death Rally Online at start, default) or off\r\n"
                  "update=on\r\n", f);
            fclose(f);
        }
        return;
    }
    size_t n = fread(g_ini, 1, sizeof g_ini - 1, f); g_ini[n] = 0; fclose(f);
}

static void set_dpi_aware(void)
{
    /* dr.exe has no manifest: on a scaled desktop (125%, 150%) Windows would stretch the game's output once
     * more (blurry) and report a smaller desktop. Per-monitor aware: the game draws at the real resolution. */
    HMODULE u = GetModuleHandleA("user32.dll");
    BOOL (WINAPI *ctx)(HANDLE) = u ? (void *)GetProcAddress(u, "SetProcessDpiAwarenessContext") : NULL;
    if (ctx && ctx((HANDLE)-4)) return;                       /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
    BOOL (WINAPI *old)(void) = u ? (void *)GetProcAddress(u, "SetProcessDPIAware") : NULL;
    if (old) old();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    InitializeCriticalSection(&g_log_cs);
    GetModuleFileNameA(inst, g_game_dir, sizeof g_game_dir);
    char *s = strrchr(g_game_dir, '\\'); if (s) *s = 0;
    g_test = env_is("DR_TEST", "1");
    g_single = GetEnvironmentVariableA("DR_PAK", NULL, 0) > 0;

    /* The profile is per PC: %USERPROFILE%\Documents\My Games\Death Rally, deliberately not the shell's
     * Documents folder, which OneDrive may redirect (and sync between PCs). DR_PROFILE: test runs. */
    char given[MAX_PATH] = "";
    if (GetEnvironmentVariableA("DR_PROFILE", given, sizeof given) && given[0]) snprintf(g_profile, sizeof g_profile, "%s", given);
    else {
        char up[MAX_PATH] = "";
        if (!GetEnvironmentVariableA("USERPROFILE", up, sizeof up) || !up[0]) snprintf(up, sizeof up, "%s", g_game_dir);
        snprintf(g_profile, sizeof g_profile, "%s\\Documents\\My Games\\Death Rally", up);
    }
    mkdirs(g_profile);
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\dr-online.log", g_profile);
    g_logf = fopen(p, "w");
    dr_log("Death Rally Online %s, game folder %s, profile %s%s%s", DR_VERSION, g_game_dir, g_profile,
           g_single ? ", one-file build" : "", g_test ? ", TEST MODE" : "");
    load_settings();
    set_dpi_aware();
    profile_hook();
    overlay_hook();
    scale_hook();
    lan_hook();
    if (g_test) test_init();
    return TRUE;
}
