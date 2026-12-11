/* DeathRally.exe - the whole game in one file (modelled on GTA2 Online's launcher).
 *
 * The game is inside this exe: an archive appended at the end (mod/common/pak.h). The launcher writes it to a
 * temporary run folder, %TEMP%\DeathRally-run, starts dr.exe there and removes the folder when the game has
 * exited. Why %TEMP% (as GTA2 does): the run folder is a disposable copy, so it must not be in the profile
 * (which only keeps state) nor in OneDrive-synced places; and always the same path, so Windows keeps its
 * per-program settings (firewall permission for network play later, volume) for dr.exe.
 * The game writes nothing there: our SDL.dll sends every file dr.exe writes (dr.cfg, the saved games DR.SG0-7)
 * to the profile, %USERPROFILE%\Documents\My Games\Death Rally (built from %USERPROFILE%, not the shell's
 * Documents folder, which OneDrive may redirect and sync between PCs). So the exe itself is stateless.
 *
 * Self-update: before the game starts, the launcher asks GitHub for the releases of the public repo
 * patatties/death-rally-online. A newer death-rally-online-<version>.zip is downloaded and checked (GitHub's
 * SHA-256 digest, CRCs, the version marker in its SDL.dll; mod/common/updcore.c) and its SDL.dll is kept in
 * <profile>\update\<version>. The newest kept version above our own is then written into this exe itself
 * (rewrite_exe: DeathRally.exe.dronline-new, swapped in by renaming), so DeathRally.exe is that version from then
 * on; where the exe cannot be changed, the file goes over the run folder's instead. Remedy's files never come
 * from the internet: they stay the ones inside this exe. A small window says so while a download runs; offline
 * or slow (4 s), the game starts as it is. Off: settings.ini "update=off" or a file "no-update" in the profile,
 * DR_NOUPDATE=1, test mode (DR_TEST=1) unless DR_UPDATE_URL points at a test server.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "pak.h"
#include "updcore.h"

#define STR2(x) #x
#define STR(x) STR2(x)
#ifndef DR_VERSION_RAW
#define DR_VERSION_RAW 0.0.0
#endif
#define DR_VERSION STR(DR_VERSION_RAW)
#define WSTR2(x) L## #x
#define WSTR(x) WSTR2(x)

static char g_self[MAX_PATH], g_run[MAX_PATH], g_profile[MAX_PATH];
static HANDLE g_pak;
static pak_footer g_ft;
static pak_entry *g_ent;
static char **g_name;
static char g_fill_file[MAX_PATH]; static DWORD g_fill_err;

static BOOL g_update_only;                       /* --update-only: update, then exit (0/1/2), never a message box */
static void game_log(const char *fmt, ...);

static void die(const char *fmt, ...)
{
    char msg[1024]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    if (g_update_only) { game_log("update-only (DeathRally.exe): %s: exit 1", msg); ExitProcess(1); }
    MessageBoxA(NULL, msg, "Death Rally", MB_ICONERROR | MB_OK);
    ExitProcess(1);
}

static int read_at(uint64_t off, void *buf, DWORD n)
{
    OVERLAPPED ov = { 0 }; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(g_pak, buf, n, &got, &ov) && got == n;
}

static void mkdirs(const char *path)            /* creates the parent folders of path */
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 3; *s; s++) if (*s == '\\') { *s = 0; CreateDirectoryA(p, NULL); *s = '\\'; }
}

static void delete_tree(const char *dir)
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(p);
            else { SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL); DeleteFileA(p); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}

/* name of the run folder in %TEMP%; test runs (DR_TEST=1) use their own, never the user's */
static const char *g_runname = "DeathRally-run";

static void clean_old_runs(const char *temp)    /* run folders of crashed sessions (named <run>-<pid>) */
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s%s-*", temp, g_runname);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        DWORD pid = strtoul(fd.cFileName + strlen(g_runname) + 1, NULL, 10);
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (p) { DWORD alive = WaitForSingleObject(p, 0) == WAIT_TIMEOUT; CloseHandle(p); if (alive) continue; }
        char d[MAX_PATH]; snprintf(d, sizeof d, "%s%s", temp, fd.cFileName);
        delete_tree(d);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void open_pak(void)
{
    g_pak = CreateFileA(g_self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (g_pak == INVALID_HANDLE_VALUE) die("Cannot read %s.", g_self);
    LARGE_INTEGER sz; GetFileSizeEx(g_pak, &sz);
    if (!read_at(sz.QuadPart - sizeof g_ft, &g_ft, sizeof g_ft) || memcmp(g_ft.magic, PAK_MAGIC, 8))
        die("DeathRally.exe is damaged (no game archive inside).");
    g_ent = malloc(g_ft.count * sizeof *g_ent);
    g_name = malloc(g_ft.count * sizeof *g_name);
    if (!read_at(g_ft.entries, g_ent, g_ft.count * sizeof *g_ent)) die("DeathRally.exe is damaged.");
    for (uint32_t i = 0; i < g_ft.count; i++) {
        g_name[i] = calloc(1, g_ent[i].name_len + 1);
        read_at(g_ent[i].name_off, g_name[i], g_ent[i].name_len);
    }
}

static void close_pak(void)
{
    CloseHandle(g_pak);
    for (uint32_t i = 0; i < g_ft.count; i++) free(g_name[i]);
    free(g_name); free(g_ent);
    g_name = NULL; g_ent = NULL;
}

static BOOL extract(uint32_t i, const char *to)
{
    HANDLE f = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    const DWORD BUF = 1u << 20;
    uint8_t *b = malloc(BUF);
    BOOL ok = b != NULL;
    for (uint64_t done = 0; ok && done < g_ent[i].size; ) {
        DWORD k = g_ent[i].size - done > BUF ? BUF : (DWORD)(g_ent[i].size - done), w = 0;
        if (!read_at(g_ent[i].data_off + done, b, k)) die("DeathRally.exe is damaged (%s).", g_name[i]);
        ok = WriteFile(f, b, k, &w, NULL) && w == k;
        done += k;
    }
    free(b); CloseHandle(f);
    return ok;
}

/* a program still running from `dir`: such a folder must not be cleared and written again */
static DWORD running_from(const char *dir)
{
    char want[MAX_PATH];
    if (!GetLongPathNameA(dir, want, sizeof want)) snprintf(want, sizeof want, "%s", dir);
    size_t n = strlen(want);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof pe;
    DWORD found = 0;
    for (BOOL more = Process32First(snap, &pe); more && !found; more = Process32Next(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        char img[MAX_PATH]; DWORD len = sizeof img;
        if (QueryFullProcessImageNameA(h, 0, img, &len) && len > n && img[n] == '\\' && !_strnicmp(img, want, n)) found = pe.th32ProcessID;
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

/* clears `run` and writes the game into it; FALSE when a file cannot be written (in use) */
static BOOL fill_run(const char *run)
{
    delete_tree(run);
    CreateDirectoryA(run, NULL);
    for (uint32_t i = 0; i < g_ft.count; i++) {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", run, g_name[i]);
        mkdirs(p);
        if ((g_ent[i].flags & PAK_EXTRACT) && !extract(i, p)) { g_fill_err = GetLastError(); snprintf(g_fill_file, sizeof g_fill_file, "%s", p); return FALSE; }
    }
    return TRUE;
}

/* ---------------------------------------------------------------- settings.ini of the profile (shared with SDL.dll) */

static BOOL setting_get(const char *key, char *out, size_t cap)     /* the last line key=value; FALSE: none */
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\settings.ini", g_profile);
    FILE *f = fopen(p, "rb");
    if (!f) return FALSE;
    char line[512]; BOOL hit = FALSE; size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        char *l = line; while (*l == ' ' || *l == '\t') l++;
        if (_strnicmp(l, key, kl)) continue;
        l += kl; while (*l == ' ' || *l == '\t') l++;
        if (*l++ != '=') continue;
        while (*l == ' ' || *l == '\t') l++;
        char *e = l + strlen(l); while (e > l && (e[-1] == '\r' || e[-1] == '\n' || e[-1] == ' ')) *--e = 0;
        snprintf(out, cap, "%s", l); hit = TRUE;
    }
    fclose(f);
    return hit;
}

static BOOL setting_is(const char *key, const char *val)
{
    char v[MAX_PATH];
    return setting_get(key, v, sizeof v) && !_stricmp(v, val);
}

static BOOL env_is_test(void) { char v[4]; return GetEnvironmentVariableA("DR_TEST", v, sizeof v) == 1 && v[0] == '1'; }

/* a line in the game's own log, dr-online.log (log_folder of settings.ini, else the profile), added at its end */
static void game_log(const char *fmt, ...)
{
    if (!g_profile[0]) return;
    char dir[MAX_PATH], p[MAX_PATH + 32];
    if (!setting_get("log_folder", dir, sizeof dir) || !dir[0] || env_is_test()) snprintf(dir, sizeof dir, "%s", g_profile);
    snprintf(p, sizeof p, "%s\\dr-online.log", dir);
    FILE *f = fopen(p, "a");
    if (!f) { snprintf(p, sizeof p, "%s\\dr-online.log", g_profile); f = fopen(p, "a"); }
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

/* ---------------------------------------------------------------- self-update (see the top) */

static char g_upd_root[MAX_PATH], g_upd_status[96] = "Off";
static FILE *g_upd_logf;
static DWORD g_main_tid;
#define WM_UPD_FOUND (WM_APP + 1)
static char g_found_ver[32];

static void upd_file_log(const char *fmt, ...)
{
    if (!g_upd_logf) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_upd_logf, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list ap; va_start(ap, fmt); vfprintf(g_upd_logf, fmt, ap); va_end(ap);
    fputc('\n', g_upd_logf); fflush(g_upd_logf);
}

static BOOL env_is(const char *name, const char *val)
{
    char v[16]; DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n && n < sizeof v && !strcmp(v, val);
}

static BOOL on_found(const char *version)       /* worker thread: the main thread shows the window */
{
    lstrcpynA(g_found_ver, version, sizeof g_found_ver);
    PostThreadMessageA(g_main_tid, WM_UPD_FOUND, 0, 0);
    return TRUE;
}

/* the mod version inside this exe: the marker in its SDL.dll (an update rewrites that), else the launcher's own */
static char g_own_ver[32] = DR_VERSION;
static void own_version(void)
{
    for (uint32_t i = 0; i < g_ft.count; i++) {
        if (_stricmp(g_name[i], "SDL.dll") || g_ent[i].size > MAX_ZIP) continue;
        uint8_t *b = malloc(g_ent[i].size + 1);
        if (b && read_at(g_ent[i].data_off, b, g_ent[i].size)) {
            static const char key[] = "DRONLINE-VERSION=";
            for (uint32_t k = 0; k + sizeof key + 1 < g_ent[i].size; k++) {
                if (b[k] != 'D' || memcmp(b + k, key, sizeof key - 1)) continue;
                const char *v = (const char *)b + k + sizeof key - 1;
                size_t n = 0;
                while (n < 20 && k + sizeof key - 1 + n < g_ent[i].size && ((v[n] >= '0' && v[n] <= '9') || v[n] == '.')) n++;
                if (n && n < 20 && v[n] == 0) { memcpy(g_own_ver, v, n); g_own_ver[n] = 0; break; }
            }
        }
        free(b);
        break;
    }
}

static int g_fetch_result = UPD_FAILED;
static BOOL g_worker_alive;
static DWORD WINAPI fetch_thread(void *arg)
{
    (void)arg;
    char api[1024] = UPD_REPO_API "?per_page=20", version[32];
    if (upd_allow_http) GetEnvironmentVariableA("DR_UPDATE_URL", api, sizeof api);
    ZFile files[MAX_FILES]; int nf = 0;
    char have[32];                                /* a version kept already is not downloaded again */
    if (!upd_cache_best(g_upd_root, g_own_ver, have)) lstrcpynA(have, g_own_ver, sizeof have);
    g_fetch_result = upd_fetch(api, have, version, files, &nf, 4000, on_found, NULL);
    if (g_fetch_result == UPD_GOT) {
        if (!upd_cache_store(g_upd_root, version, files, nf)) g_fetch_result = UPD_FAILED;
        for (int i = 0; i < nf; i++) free(files[i].data);
    }
    return 0;
}

static HWND show_updating(const char *version)
{
    char text[128]; snprintf(text, sizeof text, "Updating Death Rally Online to %s ...", version);
    int w = 360, h = 70;
    HWND wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, "STATIC", text, WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE,
                               (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, NULL, NULL, NULL, NULL);
    if (wnd) {
        SendMessageA(wnd, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
        ShowWindow(wnd, SW_SHOWNOACTIVATE); UpdateWindow(wnd);
    }
    return wnd;
}

static void upd_clean(void)                      /* versions at or below ours, cut-off downloads */
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", g_upd_root);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        char d[MAX_PATH]; snprintf(d, sizeof d, "%s\\%s", g_upd_root, fd.cFileName);
        const char *tmp = strstr(fd.cFileName, ".tmp");
        if (tmp) {
            const char *dot = tmp;
            while (dot > fd.cFileName && dot[-1] != '.') dot--;
            DWORD pid = strtoul(dot, NULL, 10);
            HANDLE p = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
            BOOL alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
            if (p) CloseHandle(p);
            if (!alive) delete_tree(d);
        } else if (upd_version_ok(fd.cFileName) && upd_version_cmp(fd.cFileName, g_own_ver) <= 0) delete_tree(d);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

/* the check before the game starts; returns the version to apply from the cache, or "" */
static void self_update(char use[32])
{
    use[0] = 0;
    snprintf(g_upd_root, sizeof g_upd_root, "%s\\update", g_profile);
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\no-update", g_profile);
    BOOL test = env_is("DR_TEST", "1");
    if (env_is("DR_NOUPDATE", "1")) { lstrcpynA(g_upd_status, "Off (DR_NOUPDATE=1)", sizeof g_upd_status); return; }
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) { lstrcpynA(g_upd_status, "Off (no-update file)", sizeof g_upd_status); return; }
    if (setting_is("update", "off")) { lstrcpynA(g_upd_status, "Off (settings.ini)", sizeof g_upd_status); return; }
    if (test && !GetEnvironmentVariableA("DR_UPDATE_URL", NULL, 0)) { lstrcpynA(g_upd_status, "Off (test mode)", sizeof g_upd_status); return; }
    upd_allow_http = test;
    upd_agent = L"death-rally-online-launcher/" WSTR(DR_VERSION_RAW);
    CreateDirectoryA(g_upd_root, NULL);
    snprintf(p, sizeof p, "%s\\update.log", g_upd_root);
    g_upd_logf = fopen(p, "w");
    upd_log = upd_file_log;
    upd_file_log("DeathRally.exe %s (launcher %s), checking for updates", g_own_ver, DR_VERSION);

    upd_clean();

    g_main_tid = GetCurrentThreadId();
    MSG m; PeekMessageA(&m, NULL, 0, 0, PM_NOREMOVE);
    HANDLE t = CreateThread(NULL, 0, fetch_thread, NULL, 0, NULL);
    HWND wnd = NULL;
    if (t) {
        /* GitHub gets 4 s in all to answer; once a download runs (the window shows), up to 90 s */
        DWORD start = GetTickCount();
        BOOL late = FALSE;
        for (;;) {
            /* --update-only: no window, and the check is waited for (as long as the download takes) */
            DWORD spent = GetTickCount() - start, limit = g_update_only ? 300000 : wnd ? 90000 : 4000;
            if (spent >= limit) { late = TRUE; break; }
            DWORD r = MsgWaitForMultipleObjects(1, &t, FALSE, limit - spent, QS_ALLINPUT);
            if (r != WAIT_OBJECT_0 + 1) { late = r != WAIT_OBJECT_0; break; }
            while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
                if (m.message == WM_UPD_FOUND && !wnd && !g_update_only) wnd = show_updating(g_found_ver);
                TranslateMessage(&m); DispatchMessageA(&m);
            }
        }
        if (late && WaitForSingleObject(t, 0) == WAIT_TIMEOUT) {
            g_worker_alive = TRUE;                    /* it goes on while the game runs; what it keeps applies next start */
            if (wnd) { upd_file_log("update: download still running after 90 s, starting without it"); g_fetch_result = UPD_FAILED; }
            else { upd_file_log("update: no answer within 4 s, starting without waiting"); g_fetch_result = UPD_OFFLINE; }
        }
        else CloseHandle(t);
    }
    if (wnd) DestroyWindow(wnd);

    char best[32];
    if (upd_cache_best(g_upd_root, g_own_ver, best)) lstrcpynA(use, best, 32);
    if (use[0]) snprintf(g_upd_status, sizeof g_upd_status, "On (updated to %s)", use);
    else if (g_fetch_result == UPD_OFFLINE) lstrcpynA(g_upd_status, "On (no answer)", sizeof g_upd_status);
    else if (g_fetch_result == UPD_FAILED) lstrcpynA(g_upd_status, "On (update failed, see update.log)", sizeof g_upd_status);
    else lstrcpynA(g_upd_status, "On (up to date)", sizeof g_upd_status);
}

static const char *g_mod_files[] = { "SDL.dll", "steam_api.dll" };
#define N_MOD_FILES 2

/* Rewrites this exe with the kept version's mod files in its archive (written as DeathRally.exe.dronline-new,
 * then swapped in: a running exe can be renamed, this one becomes DeathRally.exe.<pid>.dronline-old, deleted at
 * a later start). The launcher part and Remedy's files are copied as they are. A mod file the archive does not
 * hold yet (steam_api.dll in an exe of 0.3.x) is added. FALSE: this exe is unchanged.
 * (Launchers before 0.5.2 only replaced the files they had, so their exes never got steam_api.dll; their
 * SDL.dll 0.5.2+ writes its own copy into the run folder, mod/sdlwrap/steam.c.) */
static BOOL rewrite_exe(const char *version)
{
    uint8_t *repl[N_MOD_FILES] = { 0 }; DWORD repl_size[N_MOD_FILES] = { 0 };
    for (int i = 0; i < N_MOD_FILES; i++) {
        char from[MAX_PATH]; snprintf(from, sizeof from, "%s\\%s\\%s", g_upd_root, version, g_mod_files[i]);
        HANDLE f = CreateFileA(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) continue;
        DWORD n = GetFileSize(f, NULL), got = 0;
        if (n != INVALID_FILE_SIZE && n <= MAX_ZIP && (repl[i] = malloc(n ? n : 1)) && ReadFile(f, repl[i], n, &got, NULL) && got == n) repl_size[i] = n;
        else { free(repl[i]); repl[i] = NULL; }
        CloseHandle(f);
    }
    if (!repl[0] || !upd_dll_bytes_ok(repl[0], repl_size[0], version)) { for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]); return FALSE; }

    char neu[MAX_PATH], old[MAX_PATH];
    snprintf(neu, sizeof neu, "%s.dronline-new", g_self);
    snprintf(old, sizeof old, "%s.%lu.dronline-old", g_self, GetCurrentProcessId());
    HANDLE out = CreateFileA(neu, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        upd_file_log("update: cannot write %s (error %lu): the update runs from the cache", neu, GetLastError());
        for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]);
        return FALSE;
    }
    BOOL ok = TRUE;
    uint64_t pos = 0, first = (uint64_t)-1;
    for (uint32_t i = 0; i < g_ft.count; i++) if (g_ent[i].data_off < first) first = g_ent[i].data_off;
    for (uint32_t i = 0; i < g_ft.count; i++) if (g_ent[i].name_off < first) first = g_ent[i].name_off;
    const DWORD BUF = 1u << 20;
    uint8_t *buf = malloc(BUF);
    #define PUT(p, n) do { DWORD w_ = 0; if (ok && !(WriteFile(out, (p), (n), &w_, NULL) && w_ == (n))) ok = FALSE; pos += (n); } while (0)
    #define COPY(off, n) do { uint64_t o_ = (off), left_ = (n); while (ok && left_) { DWORD k_ = left_ > BUF ? BUF : (DWORD)left_; \
        if (!read_at(o_, buf, k_)) { ok = FALSE; break; } PUT(buf, k_); o_ += k_; left_ -= k_; } } while (0)
    ok = buf != NULL;
    COPY(0, first);                                            /* the launcher */
    int add[N_MOD_FILES], nadd = 0;                           /* mod files new to the archive */
    for (int k = 0; k < N_MOD_FILES; k++) {
        BOOL have = FALSE;
        for (uint32_t i = 0; i < g_ft.count; i++) if (!_stricmp(g_name[i], g_mod_files[k])) have = TRUE;
        if (!have && repl[k]) add[nadd++] = k;
    }
    uint32_t total = g_ft.count + (uint32_t)nadd;
    pak_entry *ne = malloc(total * sizeof *ne);
    if (!ne) ok = FALSE;
    for (uint32_t i = 0; ok && i < g_ft.count; i++) {          /* the files, the mod's new */
        ne[i] = g_ent[i];
        ne[i].data_off = pos;
        int r = -1;
        for (int k = 0; k < N_MOD_FILES; k++) if (!_stricmp(g_name[i], g_mod_files[k])) r = k;
        if (r >= 0 && repl[r]) { PUT(repl[r], repl_size[r]); ne[i].data_size = ne[i].size = repl_size[r]; }
        else COPY(g_ent[i].data_off, g_ent[i].size);
    }
    for (int a = 0; ok && a < nadd; a++) {                     /* the added files */
        pak_entry *e = &ne[g_ft.count + a];
        memset(e, 0, sizeof *e);
        e->flags = PAK_EXTRACT; e->data_off = pos;
        e->name_len = (uint16_t)strlen(g_mod_files[add[a]]);
        e->data_size = e->size = repl_size[add[a]];
        PUT(repl[add[a]], repl_size[add[a]]);
        upd_file_log("update: %s added to the exe", g_mod_files[add[a]]);
    }
    for (uint32_t i = 0; ok && i < total; i++) {               /* names */
        ne[i].name_off = (uint32_t)pos;
        if (i < g_ft.count) PUT(g_name[i], g_ent[i].name_len);
        else PUT(g_mod_files[add[i - g_ft.count]], ne[i].name_len);
    }
    pak_footer ft = g_ft;
    ft.entries = pos; ft.count = total;
    if (ok) PUT(ne, total * sizeof *ne);
    if (ok) PUT(&ft, sizeof ft);
    #undef PUT
    #undef COPY
    if (ok && !FlushFileBuffers(out)) ok = FALSE;
    CloseHandle(out);
    free(buf); free(ne);
    for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]);
    if (ok) {                                                  /* read back: footer, table and the new SDL.dll */
        HANDLE in = CreateFileA(neu, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok = in != INVALID_HANDLE_VALUE;
        if (ok) {
            LARGE_INTEGER sz; pak_footer f2; DWORD got = 0;
            OVERLAPPED ov = { 0 };
            ok = GetFileSizeEx(in, &sz) && (uint64_t)sz.QuadPart == pos;
            uint64_t at = pos - sizeof f2; ov.Offset = (DWORD)at; ov.OffsetHigh = (DWORD)(at >> 32);
            ok = ok && ReadFile(in, &f2, sizeof f2, &got, &ov) && got == sizeof f2 && !memcmp(f2.magic, PAK_MAGIC, 8) && f2.count == total;
            pak_entry *e2 = ok ? malloc(f2.count * sizeof *e2) : NULL;
            ov.Offset = (DWORD)f2.entries; ov.OffsetHigh = (DWORD)(f2.entries >> 32);
            ok = ok && e2 && ReadFile(in, e2, f2.count * sizeof *e2, &got, &ov) && got == f2.count * sizeof *e2;
            for (uint32_t i = 0; ok && i < f2.count; i++) {
                if (e2[i].data_off + e2[i].size > f2.entries || (i < g_ft.count && e2[i].name_len != g_ent[i].name_len)) ok = FALSE;
                else if (i < g_ft.count && !_stricmp(g_name[i], "SDL.dll")) {
                    uint8_t *d = malloc(e2[i].size ? e2[i].size : 1);
                    ov.Offset = (DWORD)e2[i].data_off; ov.OffsetHigh = (DWORD)(e2[i].data_off >> 32);
                    ok = d && ReadFile(in, d, e2[i].size, &got, &ov) && got == e2[i].size && upd_dll_bytes_ok(d, e2[i].size, version);
                    free(d);
                }
            }
            free(e2);
            CloseHandle(in);
        }
        if (!ok) SetLastError(ERROR_INVALID_DATA);
    }
    if (!ok) { upd_file_log("update: writing %s failed (error %lu): the update runs from the cache", neu, GetLastError()); DeleteFileA(neu); return FALSE; }
    if (!MoveFileExA(g_self, old, 0)) {
        upd_file_log("update: cannot rename %s (error %lu): the update runs from the cache", g_self, GetLastError());
        DeleteFileA(neu); return FALSE;
    }
    if (!MoveFileExA(neu, g_self, 0)) {
        upd_file_log("update: cannot put the new exe in place (error %lu): the update runs from the cache", GetLastError());
        MoveFileExA(old, g_self, 0); DeleteFileA(neu); return FALSE;
    }
    SetFileAttributesA(old, FILE_ATTRIBUTE_HIDDEN);
    upd_file_log("update: %s is now death-rally-online %s", g_self, version);
    return TRUE;
}

static void delete_old_exes(void)                /* DeathRally.exe.<pid>.dronline-old of earlier updates */
{
    char pat[MAX_PATH], dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%s", g_self);
    char *slash = strrchr(dir, '\\'); if (!slash) return; *slash = 0;
    snprintf(pat, sizeof pat, "%s.*.dronline-old", g_self);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileA(p)) SetFileAttributesA(p, FILE_ATTRIBUTE_HIDDEN);
        } while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    char neu[MAX_PATH]; snprintf(neu, sizeof neu, "%s.dronline-new", g_self); DeleteFileA(neu);
}

/* puts the kept version's files over the run folder's; FALSE leaves (or puts back) the exe's own */
static BOOL apply_update(const char *version)
{
    for (int i = 0; i < N_MOD_FILES; i++) {
        char from[MAX_PATH], to[MAX_PATH];
        snprintf(from, sizeof from, "%s\\%s\\%s", g_upd_root, version, g_mod_files[i]);
        snprintf(to, sizeof to, "%s\\%s", g_run, g_mod_files[i]);
        if (GetFileAttributesA(from) == INVALID_FILE_ATTRIBUTES) continue;
        if (!CopyFileA(from, to, FALSE)) {
            upd_file_log("update: cannot copy %s into %s (error %lu)", from, g_run, GetLastError());
            for (uint32_t k = 0; k < g_ft.count; k++)
                for (int j = 0; j < N_MOD_FILES; j++)
                    if (!_stricmp(g_name[k], g_mod_files[j])) { char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", g_run, g_name[k]); extract(k, p); }
            return FALSE;
        }
    }
    upd_file_log("update: running death-rally-online %s (this exe has %s)", version, g_own_ver);
    return TRUE;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)inst; (void)prev; (void)show;
    GetModuleFileNameA(NULL, g_self, sizeof g_self);
    /* --update-only (TwoFly's update button): the normal self-update, then exit; no game, no window, no box */
    for (const char *p = cmd; p && (p = strstr(p, "-update-only")) != NULL; p++)
        if ((p == cmd || p[-1] == ' ' || p[-1] == '-' || p[-1] == '"') && (!p[12] || p[12] == ' ' || p[12] == '"')) g_update_only = TRUE;

    /* the profile: per PC, from %USERPROFILE% (never the OneDrive-redirected Documents folder) */
    char given[MAX_PATH] = "";
    if (GetEnvironmentVariableA("DR_PROFILE", given, sizeof given) && given[0]) snprintf(g_profile, sizeof g_profile, "%s", given);
    else {
        char up[MAX_PATH] = "";
        if (!GetEnvironmentVariableA("USERPROFILE", up, sizeof up) || !up[0]) die("USERPROFILE is not set.");
        snprintf(g_profile, sizeof g_profile, "%s\\Documents\\My Games\\Death Rally", up);
    }
    char probe[MAX_PATH]; snprintf(probe, sizeof probe, "%s\\x", g_profile); mkdirs(probe);
    open_pak();

    own_version();
    delete_old_exes();
    char use[32];
    self_update(use);
    BOOL off = !strncmp(g_upd_status, "Off", 3);
    if (use[0]) {                               /* DeathRally.exe itself becomes the new version */
        HWND wnd = g_update_only ? NULL : show_updating(use);
        MSG m; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        BOOL done = !env_is("DR_UPDATE_INPLACE", "0") && rewrite_exe(use);
        if (wnd) DestroyWindow(wnd);
        if (done) { close_pak(); open_pak(); own_version(); use[0] = 0; }
    }
    if (g_update_only) {
        /* 0: up to date or updated (the exe rewritten, or the new version kept in <profile>\update\<version> for
         * the next start where the exe cannot be written), 1: the check or the download failed, 2: updates are off */
        int code = off ? 2 : (g_fetch_result == UPD_CURRENT || g_fetch_result == UPD_GOT) ? 0 : 1;
        game_log("update-only (DeathRally.exe %s): %s: exit %d", g_own_ver,
                 code == 2 ? g_upd_status : code == 1 ? (g_fetch_result == UPD_OFFLINE ? "no answer from GitHub (offline?)" : "the update failed, see update\\update.log")
                 : use[0] ? "updated (the new version is used from the next start)" : g_fetch_result == UPD_GOT ? "updated" : "up to date", code);
        if (g_upd_logf) { upd_file_log("update-only: exit %d", code); fclose(g_upd_logf); g_upd_logf = NULL; }
        CloseHandle(g_pak);
        return code;
    }

    char temp[MAX_PATH]; GetTempPathA(sizeof temp, temp);
    if (env_is("DR_TEST", "1")) g_runname = "DeathRally-test-run";
    clean_old_runs(temp);
    /* always the same folder (see the top); a second game at the same time, or a folder something still
     * holds, gets <run>-<pid> */
    char lock[MAX_PATH]; snprintf(lock, sizeof lock, "%s%s.lock", temp, g_runname);
    HANDLE held = CreateFileA(lock, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    char fixed[MAX_PATH]; snprintf(fixed, sizeof fixed, "%s%s", temp, g_runname);
    BOOL ok = FALSE;
    if (held != INVALID_HANDLE_VALUE && !running_from(fixed)) {
        snprintf(g_run, sizeof g_run, "%s", fixed);
        ok = fill_run(g_run);
    }
    if (!ok) {
        snprintf(g_run, sizeof g_run, "%s%s-%lu", temp, g_runname, GetCurrentProcessId());
        if (!fill_run(g_run)) { delete_tree(g_run); die("Cannot write %s (error %lu).", g_fill_file, g_fill_err); }
    }
    if (use[0] && !apply_update(use)) snprintf(g_upd_status, sizeof g_upd_status, "On (could not apply %s)", use);
    CloseHandle(g_pak);
    if (g_upd_logf && !g_worker_alive) { fclose(g_upd_logf); g_upd_logf = NULL; }

    SetEnvironmentVariableA("DR_PAK", g_self);                 /* SDL.dll: the one-file build (no folder update) */
    SetEnvironmentVariableA("DR_UPDATE_STATUS", g_upd_status);
    SetEnvironmentVariableA("DR_PROFILE", g_profile);

    while (cmd && *cmd == ' ') cmd++;
    char exe[MAX_PATH], line[MAX_PATH * 2];
    snprintf(exe, sizeof exe, "%s\\dr.exe", g_run);
    snprintf(line, sizeof line, "\"%s\" %s", exe, cmd ? cmd : "");

    /* ending this launcher ends the game with it (job), so nothing is left running from the run folder */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    BOOL use_job = job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);

    STARTUPINFOA si; GetStartupInfoA(&si);       /* keeps the desktop and show state the launcher was started with */
    si.cb = sizeof si; si.lpReserved = NULL; si.lpTitle = NULL; si.cbReserved2 = 0; si.lpReserved2 = NULL;
    si.dwFlags &= STARTF_USESHOWWINDOW;
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, g_run, &si, &pi)) {
        DWORD err = GetLastError(); delete_tree(g_run);
        die("Could not start the game (error %lu).", err);
    }
    if (use_job && !AssignProcessToJobObject(job, pi.hProcess)) use_job = FALSE;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    for (int k = 0; k < 20; k++) {              /* files may stay locked for a moment after exit */
        delete_tree(g_run);
        if (GetFileAttributesA(g_run) == INVALID_FILE_ATTRIBUTES) break;
        Sleep(250);
    }
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    return 0;
}
