/* main.c - start of our SDL.dll: paths, log, settings, DPI awareness, the hooks into dr.exe. */
#include "dronline.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

char g_game_dir[MAX_PATH], g_profile[MAX_PATH];
BOOL g_test, g_single;

/* found by the updaters in a new SDL.dll before it is installed: proves the download is ours, of that version */
__attribute__((used)) const char g_version_marker[] = "DRONLINE-VERSION=" DR_VERSION;

BOOL env_is(const char *name, const char *val)
{
    char v[16]; DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n && n < sizeof v && !strcmp(v, val);
}

void dr_mkdirs(const char *path)               /* the parent folders of path */
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 3; *s; s++) if (*s == '\\' || *s == '/') { char c = *s; *s = 0; CreateDirectoryA(p, NULL); *s = c; }
}

static void mkdirs(const char *dir) { char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\", dir); dr_mkdirs(p); }

static char g_ini[4096];

/* settings.ini read again (the pre-launcher wrote it); extra: "key=value" lines added in memory only */
void settings_reload(const char *extra)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\settings.ini", g_profile);
    FILE *f = fopen(p, "rb");
    size_t n = 0;
    if (f) { n = fread(g_ini, 1, sizeof g_ini - 1, f); fclose(f); }
    g_ini[n] = 0;
    if (extra && *extra && n + strlen(extra) + 2 < sizeof g_ini) { strcat(g_ini, "\n"); strcat(g_ini, extra); }
}

/* settings.ini in the profile: plain "key=value" lines, '#' or ';' starts a comment */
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

/* key=value in the text of settings.ini: the last active line of that key gets the value, or a line is added */
void ini_put(char *buf, size_t cap, const char *key, const char *val)
{
    size_t kl = strlen(key);
    char *hit = NULL, *hit_end = NULL;
    for (char *l = buf; *l; ) {
        char *e = strchr(l, '\n'); char *next = e ? e + 1 : l + strlen(l);
        char *v = l; while (*v == ' ' || *v == '\t') v++;
        if (!_strnicmp(v, key, kl)) {
            char *q = v + kl; while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') { hit = l; hit_end = e ? (e > l && e[-1] == '\r' ? e - 1 : e) : next; }
        }
        l = next;
    }
    char line[MAX_PATH + 64]; snprintf(line, sizeof line, "%s=%s", key, val);
    size_t n = strlen(buf), ln = strlen(line);
    if (hit) {
        size_t old = (size_t)(hit_end - hit);
        if (n - old + ln + 1 > cap) return;
        memmove(hit + ln, hit_end, n - (size_t)(hit_end - buf) + 1);
        memcpy(hit, line, ln);
    } else {
        if (n + ln + 5 > cap) return;
        if (n && buf[n - 1] != '\n') { strcat(buf, "\r\n"); }
        strcat(buf, line); strcat(buf, "\r\n");
    }
}

/* one key of settings.ini written by the game itself (the multiplayer driver, lan.c), then the file read again */
BOOL setting_save(const char *key, const char *val)
{
    char path[MAX_PATH], tmp[MAX_PATH + 8];
    snprintf(path, sizeof path, "%s\\settings.ini", g_profile);
    static char buf[8192]; size_t n = 0;
    FILE *f = fopen(path, "rb");
    if (f) { n = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    buf[n] = 0;
    ini_put(buf, sizeof buf, key, val);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "wb");
    BOOL ok = f && fwrite(buf, 1, strlen(buf), f) == strlen(buf);
    if (f) ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); dr_log("settings: could not write %s", path); return FALSE; }
    settings_reload(NULL);
    if (DR_DEBUG_ON && !setting("perf_log", NULL)) settings_reload("perf_log=on");   /* as late_init has it */
    return TRUE;
}

/* the scaling lines of the settings.ini we write (a new file, and the migration below) */
#define SCALING_HELP \
    "# scaling: scale2x (4:3, default: the pixel art doubled the way it should look - Scale2x/EPX,\r\n" \
    "#          crisp pixels, only the game's own colours), sharp (4:3, sharp pixel blocks without blur),\r\n" \
    "#          integer (whole multiples only), hq (4:3, xBR: smooth, rounded edges), smooth (4:3, bilinear)\r\n" \
    "#          or stretch (the whole screen)\r\n" \
    "# scaling_race / scaling_menu: the same, only for races (320x200) or menus (640x480)\r\n"
#define SETTINGS_VERSION_LINES \
    "# settings_version: which defaults this file was written with (do not change)\r\n" \
    "settings_version=2\r\n"

/* settings.ini files written by older versions hold their default scaling as an explicit line. A file without
 * settings_version whose scaling comment is one of our old templates and whose value is still that template's
 * default (0.2.x: sharp, 0.3.1 to 0.5.0: hq) was never changed there by the player: it gets the new default
 * (scale2x) and the new comment. Any other value is the player's choice and stays. Either way
 * settings_version=2 is added, so later versions can tell an old default from a choice. */
static void migrate_settings(const char *path)
{
    if (setting("settings_version", NULL)) return;
    static const struct { const char *fingerprint, *value; } old[] = {
        { "# scaling: hq (4:3, a pixel-art upscaler: smooth edges, crisp detail, default),", "hq" },          /* 0.3.1 - 0.5.0 */
        { "# scaling: sharp (4:3, sharp pixels without blur, default), integer (whole multiples only),", "sharp" }, /* 0.2.x */
    };
    const char *cur = setting("scaling", NULL), *was = NULL;
    for (size_t i = 0; i < sizeof old / sizeof *old; i++)
        if (strstr(g_ini, old[i].fingerprint) && cur && !_stricmp(cur, old[i].value)) was = old[i].value;
    static char out[sizeof g_ini + 1024];
    size_t n = 0;
    BOOL in_help = FALSE, help_done = FALSE;
    for (const char *l = g_ini; *l; ) {
        const char *e = strchr(l, '\n'); e = e ? e + 1 : l + strlen(l);
        const char *add = l; size_t alen = (size_t)(e - l);
        const char *v = l; while (*v == ' ' || *v == '\t') v++;
        if (was && (!strncmp(l, "# scaling", 9) || (in_help && !strncmp(l, "#          ", 11)))) {
            in_help = TRUE;                                       /* the old scaling comment: the new one instead */
            if (!help_done) { add = SCALING_HELP; alen = strlen(add); help_done = TRUE; } else alen = 0;
        } else {
            in_help = FALSE;
            if (was && !_strnicmp(v, "scaling", 7)) {
                const char *q = v + 7; while (*q == ' ' || *q == '\t') q++;
                if (*q == '=') { add = "scaling=scale2x\r\n"; alen = strlen(add); }
            }
        }
        if (n + alen < sizeof out) { memcpy(out + n, add, alen); n += alen; }
        l = e;
    }
    if (n && out[n - 1] != '\n') { out[n++] = '\r'; out[n++] = '\n'; }
    const char *ver = SETTINGS_VERSION_LINES;
    size_t vl = strlen(ver);
    if (n + vl >= sizeof g_ini) { dr_log("settings: settings.ini too long to update"); return; }
    memcpy(out + n, ver, vl); n += vl;
    char tmp[MAX_PATH]; snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    BOOL ok = fwrite(out, 1, n, f) == n;
    ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); dr_log("settings: could not update %s", path); return; }
    memcpy(g_ini, out, n); g_ini[n] = 0;
    if (was) dr_log("settings: scaling=%s was an older version's default: now scaling=scale2x (settings_version=2)", was);
    else dr_log("settings: settings_version=2 added, scaling=%s kept", cur ? cur : "(not set)");
}

static void load_settings(void)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\settings.ini", g_profile);
    FILE *f = fopen(p, "rb");
    if (!f) {
        static const char def[] =
            "# Death Rally Online settings (this file is only read at start)\r\n"
            "# display: borderless (fullscreen window on the desktop, default), fullscreen (the game's own\r\n"
            "#          fullscreen mode) or window. Alt+Enter still switches between full screen and a window.\r\n"
            "display=borderless\r\n"
            SCALING_HELP
            "scaling=scale2x\r\n"
            "# crt: on (light scanlines) or off (default)\r\n"
            "crt=off\r\n"
            "# window_size: the window's inside at start, auto (largest multiple of 640x480 that fits) or e.g. 1280x960\r\n"
            "window_size=auto\r\n"
            "# update: on (look for a newer Death Rally Online at start, default) or off\r\n"
            "update=on\r\n"
            SETTINGS_VERSION_LINES;
        f = fopen(p, "wb");
        if (f) { fputs(def, f); fclose(f); }
        snprintf(g_ini, sizeof g_ini, "%s", def);
        return;
    }
    size_t n = fread(g_ini, 1, sizeof g_ini - 1, f); g_ini[n] = 0; fclose(f);
    migrate_settings(p);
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
    if (reason == DLL_PROCESS_DETACH) { vfs_shutdown(); log_close(res != NULL); return TRUE; }
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    log_init();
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
    dr_log("Death Rally Online %s, game folder %s, profile %s%s%s", DR_VERSION, g_game_dir, g_profile,
           g_single ? ", one-file build" : "", g_test ? ", TEST MODE" : "");
    load_settings();
    args_parse();                   /* the command line switches (args.c) */
    g_log_append = g_args.update_only;
    log_open();                     /* log_level / log_folder from settings.ini; the lines above go in first */
    set_dpi_aware();
    vfs_init();                     /* repack archive (DR_PAK): hooks on MSVCR71 before dr.exe reads anything */
    profile_hook();                 /* now: dr.exe may read dr.cfg before SDL_Init */
    if (g_test) test_init();
    /* the other hooks read settings the pre-launcher may change: SDL_Init, after its window (late_init) */
    return TRUE;
}

/* SDL_Init, the first time: the pre-launcher (it may change settings.ini), then the hooks that read it. dr.exe
 * draws nothing and touches no OpenGL before SDL_Init. */
void late_init(void)
{
    static BOOL done;
    if (done) return;
    done = TRUE;
    if (g_args.update_only) {       /* --update-only: the folder install's self-update now, then exit (no window) */
        int code = update_only();
        log_close(FALSE);
        ExitProcess((UINT)code);
    }
    prelaunch_run();
    settings_reload(NULL);
    log_apply();
    /* debug logging includes the scaler's timing (perf_log) unless settings.ini says otherwise */
    if (DR_DEBUG_ON && !setting("perf_log", NULL)) settings_reload("perf_log=on");
    if (DR_DEBUG_ON) {                                   /* the settings this start runs with */
        for (const char *l = g_ini; *l; ) {
            const char *e = strchr(l, '\n'); size_t n = e ? (size_t)(e - l) : strlen(l);
            while (n && (l[n - 1] == '\r' || l[n - 1] == ' ')) n--;
            if (n && *l != '#' && *l != ';') dr_dbg("settings: %.*s", (int)n, l);
            l = e ? e + 1 : l + strlen(l);
        }
    }
    overlay_hook();
    scale_hook();
    args_hook();
    lan_hook();
}
