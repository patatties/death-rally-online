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
 * Self-update: before the game starts, the launcher asks our signed update list for the newest release of the public repo
 * patatties/death-rally-online, and GitHub when there is no list (mod/common/updatelist.h). A newer death-rally-online-<version>.zip is downloaded and checked (GitHub's
 * SHA-256 digest, CRCs, the version marker in its SDL.dll; mod/common/updcore.c) and its SDL.dll is kept in
 * <profile>\update\<version>. The newest kept version above our own is then written into this exe itself
 * (rewrite_exe: DeathRally.exe.dronline-new, swapped in by renaming), so DeathRally.exe is that version from then
 * on; where the exe cannot be changed, the file goes over the run folder's instead. Remedy's files never come
 * from the internet: they stay the ones inside this exe. A small window says so while a download runs; offline
 * or slow (about 10 s for the list and GitHub together), the game starts as it is. Off: settings.ini "update=off" or a file "no-update" in the profile,
 * DR_NOUPDATE=1, test mode (DR_TEST=1) unless DR_UPDATE_URL points at a test server.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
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
/* kept in the binary: the update validates a launcher stub asset by this marker and its PE header */
const char g_stub_marker[] = "DRONLINE-STUB-VERSION=" DR_VERSION;

static char g_self[MAX_PATH], g_run[MAX_PATH], g_profile[MAX_PATH];
static HANDLE g_pak;
static pak_trailer g_ft;
typedef struct { uint64_t off, size, mtime; uint8_t sha[32]; } pent;
static pent *g_ent;
static uint32_t g_count;
static char **g_name;
static char g_fill_file[MAX_PATH]; static DWORD g_fill_err;
static int g_loader_files; static uint64_t g_loader_bytes; static DWORD g_loader_ms;
static DWORD g_verify_ms; static int g_arc_files; static uint64_t g_arc_bytes;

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

/* ---- SHA-256 of a range of the archive (streamed with Cng) ---- */
static BOOL hash_range(uint64_t off, uint64_t len, BYTE out[32])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    BOOL ok = FALSE, made = FALSE;
    BYTE *buf = malloc(1u << 20);
    if (!buf) return FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0) {
        if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0) {
            made = TRUE;
            ok = TRUE;
            for (uint64_t done = 0; ok && done < len; ) {
                DWORD k = len - done > (1u << 20) ? (1u << 20) : (DWORD)(len - done);
                ok = read_at(off + done, buf, k) && BCryptHashData(h, buf, k, 0) == 0;
                done += k;
            }
            ok = ok && BCryptFinishHash(h, out, 32, 0) == 0;
        }
        if (made) BCryptDestroyHash(h);
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    free(buf);
    return ok;
}

static void hex_of(const BYTE *sha, char hex[65])
{
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", sha[i]);
    hex[64] = 0;
}

static BOOL read_entry(uint32_t i, uint64_t off, void *buf, DWORD n)
{
    if (off > g_ent[i].size || n > g_ent[i].size - off) return FALSE;
    return read_at(g_ft.data_off + g_ent[i].off + off, buf, n);
}

static void free_pak(void)
{
    if (g_name) for (uint32_t i = 0; i < g_count; i++) free(g_name[i]);
    free(g_name); free(g_ent);
    g_name = NULL; g_ent = NULL;
}

static void open_pak(void)
{
    if (g_pak && g_pak != INVALID_HANDLE_VALUE) CloseHandle(g_pak);
    free_pak();
    g_pak = CreateFileA(g_self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (g_pak == INVALID_HANDLE_VALUE) die("Cannot read %s.", g_self);
    LARGE_INTEGER sz; GetFileSizeEx(g_pak, &sz);
    uint64_t exe_size = (uint64_t)sz.QuadPart;
    if (exe_size < PAK_TRAILER_SIZE || !read_at(exe_size - PAK_TRAILER_SIZE, &g_ft, sizeof g_ft) ||
        memcmp(g_ft.magic, PAK_MAGIC, 8) || memcmp(g_ft.end_magic, PAK_END, 8) || g_ft.format != PAK_FORMAT ||
        g_ft.trailer_size != PAK_TRAILER_SIZE || g_ft.exe_size != exe_size ||
        g_ft.data_off > g_ft.index_off || g_ft.index_off + g_ft.index_size + PAK_TRAILER_SIZE != exe_size ||
        g_ft.index_size < PAK_IDX_HDR_SIZE || g_ft.index_size > (16u << 20))
        die("DeathRally.exe is damaged (no game archive inside).");
    uint8_t *idx = malloc((size_t)g_ft.index_size);
    if (!idx || !read_at(g_ft.index_off, idx, (DWORD)g_ft.index_size)) die("DeathRally.exe is damaged (cannot read the index).");
    BYTE sha[32]; char hex[65], want[65];
    if (upd_sha256(idx, (DWORD)g_ft.index_size, sha)) hex_of(sha, hex); else hex[0] = 0;
    snprintf(want, sizeof want, "%s", g_ft.index_sha);
    if (strcmp(hex, want) || memcmp(idx, PAK_IDX_MAGIC, 8) || pak_get32(idx + 8) != PAK_FORMAT)
        die("DeathRally.exe is damaged (its file list does not match its hash).");
    uint32_t count = pak_get32(idx + 12);
    if (count > 4096) die("DeathRally.exe is damaged (bad file count).");
    g_ent = calloc(count ? count : 1, sizeof *g_ent);
    g_name = calloc(count ? count : 1, sizeof *g_name);
    if (!g_ent || !g_name) die("Out of memory.");
    g_count = count;
    size_t pos = PAK_IDX_HDR_SIZE;
    for (uint32_t i = 0; i < count; i++) {
        if (pos + 2 > g_ft.index_size) die("DeathRally.exe is damaged (index truncated).");
        uint32_t pl = idx[pos] | (idx[pos + 1] << 8);
        pos += 2;
        if (pl == 0 || pl > PAK_MAX_PATH || pos + pl + 8 + 8 + 8 + 32 > g_ft.index_size) die("DeathRally.exe is damaged (index truncated).");
        g_name[i] = malloc(pl + 1);
        if (!g_name[i]) die("Out of memory.");
        memcpy(g_name[i], idx + pos, pl); g_name[i][pl] = 0; pos += pl;
        const uint8_t *p = idx + pos;
        g_ent[i].off = pak_get64(p); p += 8;
        g_ent[i].size = pak_get64(p); p += 8;
        g_ent[i].mtime = pak_get64(p); p += 8;
        memcpy(g_ent[i].sha, p, 32);
        pos += 8 + 8 + 8 + 32;
        if (g_ent[i].off > g_ft.data_size || g_ent[i].size > g_ft.data_size - g_ent[i].off) die("DeathRally.exe is damaged (%s).", g_name[i]);
    }
    free(idx);
    if (pos != g_ft.index_size) die("DeathRally.exe is damaged (index size mismatch).");
    /* check every file's SHA-256 at start (part of the trailer/index check) */
    DWORD t0 = GetTickCount();
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; i++) {
        BYTE got[32];
        if (!hash_range(g_ft.data_off + g_ent[i].off, g_ent[i].size, got) || memcmp(got, g_ent[i].sha, 32) != 0)
            die("DeathRally.exe is damaged (SHA-256 mismatch for %s).", g_name[i]);
        total += g_ent[i].size;
    }
    g_verify_ms = GetTickCount() - t0;
    g_arc_files = (int)count;
    g_arc_bytes = total;
}

static void close_pak(void)
{
    if (g_pak && g_pak != INVALID_HANDLE_VALUE) CloseHandle(g_pak);
    g_pak = NULL;
    free_pak();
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
        if (!read_entry(i, done, b, k)) die("DeathRally.exe is damaged (%s).", g_name[i]);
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

/* the loader subset: what Windows needs on real disk before the game starts (dr.exe and the DLLs);
 * all game data stays in the exe and is served by the VFS in SDL.dll (AGENTS 7.1) */
static BOOL has_ext_ci(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !_stricmp(name + n - e, ext);
}
static BOOL is_loader_file(const char *name)
{
    if (strchr(name, '\\') || strchr(name, '/')) return FALSE;
    return has_ext_ci(name, ".exe") || has_ext_ci(name, ".dll");
}

/* clears `run` and writes the loader subset into it; FALSE when a file cannot be written (in use) */
static BOOL fill_run(const char *run)
{
    DWORD t0 = GetTickCount();
    delete_tree(run);
    CreateDirectoryA(run, NULL);
    g_loader_files = 0; g_loader_bytes = 0;
    for (uint32_t i = 0; i < g_count; i++) {
        if (!is_loader_file(g_name[i])) continue;
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", run, g_name[i]);
        mkdirs(p);
        if (!extract(i, p)) { g_fill_err = GetLastError(); snprintf(g_fill_file, sizeof g_fill_file, "%s", p); return FALSE; }
        g_loader_files++;
        g_loader_bytes += g_ent[i].size;
    }
    g_loader_ms = GetTickCount() - t0;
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
    for (uint32_t i = 0; i < g_count; i++) {
        if (_stricmp(g_name[i], "SDL.dll") || g_ent[i].size > MAX_ZIP) continue;
        uint8_t *b = malloc(g_ent[i].size + 1);
        if (b && read_entry(i, 0, b, g_ent[i].size)) {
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
    char api[1024] = UPD_REPO_API "/latest", version[32];
    if (upd_allow_http) GetEnvironmentVariableA("DR_UPDATE_URL", api, sizeof api);
    ZFile files[MAX_FILES], stub; int nf = 0;
    char have[32];                                /* a version kept already is not downloaded again */
    if (!upd_cache_best(g_upd_root, g_own_ver, have)) lstrcpynA(have, g_own_ver, sizeof have);
    g_fetch_result = upd_fetch(api, have, version, files, &nf, &stub, g_update_only, on_found, NULL);
    if (g_fetch_result == UPD_GOT) {
        if (!upd_cache_store(g_upd_root, version, files, nf, &stub)) g_fetch_result = UPD_FAILED;
        for (int i = 0; i < nf; i++) free(files[i].data);
        free(stub.data);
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
    lstrcpynA(upd_list_dir, g_upd_root, sizeof upd_list_dir);
    CreateDirectoryA(g_upd_root, NULL);
    snprintf(p, sizeof p, "%s\\update.log", g_upd_root);
    g_upd_logf = fopen(p, "w");
    upd_log = upd_file_log;
    upd_file_log("DeathRally.exe %s (launcher %s), checking for updates", g_own_ver, DR_VERSION);
    upd_file_log("%s", g_stub_marker);

    upd_clean();

    g_main_tid = GetCurrentThreadId();
    MSG m; PeekMessageA(&m, NULL, 0, 0, PM_NOREMOVE);
    HANDLE t = CreateThread(NULL, 0, fetch_thread, NULL, 0, NULL);
    HWND wnd = NULL;
    if (t) {
        /* the update list and GitHub together get about 10 s when they are silent or slow (updatelist.h, Http);
         * once a download runs (the window shows), up to 90 s */
        DWORD start = GetTickCount();
        BOOL late = FALSE;
        for (;;) {
            /* --update-only: no window, and the check is waited for (as long as the download takes) */
            DWORD spent = GetTickCount() - start, limit = g_update_only ? 300000 : wnd ? 90000 : 12000;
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
            else { upd_file_log("update: no answer within 12 s, starting without waiting"); g_fetch_result = UPD_OFFLINE; }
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
 * a later start). The stub (launcher) and Remedy's files are copied as they are; the data is written raw again
 * with the DRPAK002 index/trailer and fresh SHA-256 hashes. A mod file the archive does not hold yet
 * (steam_api.dll in an exe of 0.3.x) is added. FALSE: this exe is unchanged. */
static int find_entry_name(const char *name)
{
    for (uint32_t i = 0; i < g_count; i++) if (!_stricmp(g_name[i], name)) return (int)i;
    return -1;
}

static BOOL verify_new_exe(const char *path, uint64_t expect_size, const char *version)
{
    HANDLE in = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BOOL ok = in != INVALID_HANDLE_VALUE;
    LARGE_INTEGER sz, li; DWORD got = 0;
    pak_trailer t;
    uint8_t *idx = NULL;
    if (!ok) return FALSE;
    ok = GetFileSizeEx(in, &sz) && (uint64_t)sz.QuadPart == expect_size && expect_size >= PAK_TRAILER_SIZE;
    if (ok) {
        li.QuadPart = (LONGLONG)(expect_size - PAK_TRAILER_SIZE);
        ok = SetFilePointerEx(in, li, NULL, FILE_BEGIN) && ReadFile(in, &t, sizeof t, &got, NULL) && got == sizeof t &&
             !memcmp(t.magic, PAK_MAGIC, 8) && !memcmp(t.end_magic, PAK_END, 8) && t.format == PAK_FORMAT && t.exe_size == expect_size;
    }
    if (ok) {
        idx = malloc((size_t)t.index_size);
        ok = idx && t.index_size >= PAK_IDX_HDR_SIZE &&
             SetFilePointerEx(in, (LARGE_INTEGER){ (LONGLONG)t.index_off }, NULL, FILE_BEGIN) &&
             ReadFile(in, idx, (DWORD)t.index_size, &got, NULL) && got == (DWORD)t.index_size;
        if (ok) {
            BYTE sha[32]; char hex[65];
            ok = upd_sha256(idx, (DWORD)t.index_size, sha);
            if (ok) { hex_of(sha, hex); ok = !strcmp(hex, t.index_sha) && !memcmp(idx, PAK_IDX_MAGIC, 8) && pak_get32(idx + 8) == PAK_FORMAT; }
        }
    }
    if (ok) {                                            /* the new SDL.dll, with its version marker */
        size_t pos = PAK_IDX_HDR_SIZE; uint32_t count = pak_get32(idx + 12); int found = 0;
        for (uint32_t i = 0; i < count && ok; i++) {
            char nm[PAK_MAX_PATH + 1];
            uint32_t pl;
            uint64_t off, size;
            if (pos + 2 > t.index_size) { ok = FALSE; break; }
            pl = idx[pos] | (idx[pos + 1] << 8); pos += 2;
            if (pl == 0 || pl > PAK_MAX_PATH || pos + pl + 56 > t.index_size) { ok = FALSE; break; }
            memcpy(nm, idx + pos, pl); nm[pl] = 0; pos += pl;
            off = pak_get64(idx + pos); size = pak_get64(idx + pos + 8);
            pos += 56;
            if (!_stricmp(nm, "SDL.dll")) {
                uint8_t *d = malloc(size ? (size_t)size : 1);
                ok = d && SetFilePointerEx(in, (LARGE_INTEGER){ (LONGLONG)(t.data_off + off) }, NULL, FILE_BEGIN) &&
                     ReadFile(in, d, (DWORD)size, &got, NULL) && got == (DWORD)size && upd_dll_bytes_ok(d, (DWORD)size, version);
                free(d);
                found = 1;
            }
        }
        if (ok && !found) ok = FALSE;
    }
    free(idx);
    CloseHandle(in);
    if (!ok) SetLastError(ERROR_INVALID_DATA);
    return ok;
}

/* ---------------------------------------------------------------- PE version resource (for an exe updated without a stub asset) */

static DWORD p16(const BYTE *p) { return p[0] | p[1] << 8; }
static DWORD p32(const BYTE *p) { return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24; }
static void pput32(BYTE *p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24); }

static void parse_version4(const char *v, DWORD out[4])
{
    for (int i = 0; i < 4; i++) out[i] = 0;
    for (int i = 0; i < 4 && *v; i++) {
        out[i] = (DWORD)strtoul(v, (char **)&v, 10);
        if (*v == '.') v++;
    }
}

/* overwrites the labels of one version block ("FileVersion", "ProductVersion"); only same length or shorter */
static BOOL patch_version_strings(BYTE *blob, DWORD n, const char *version)
{
    BOOL found = FALSE;
    size_t nl = strlen(version);
    for (const char *key = "FileVersion"; key; key = key[0] == 'F' ? "ProductVersion" : NULL) {
        size_t kl = strlen(key);
        for (DWORD i = 0; i + 2 * kl + 4 <= n; i += 2) {
            BOOL match = TRUE;
            for (size_t k = 0; k < kl && match; k++) {
                if (blob[i + 2 * k] != (BYTE)key[k] || blob[i + 2 * k + 1] != 0) match = FALSE;
            }
            if (!match || i < 6 || blob[i + 2 * kl] != 0 || blob[i + 2 * kl + 1] != 0) continue;
            /* child block: wLength, wValueLength, wType (6 bytes), key, padding to a DWORD from the block start */
            DWORD v = (i - 6) + ((6 + 2 * kl + 2 + 3) & ~3u);
            if (v + 2 * nl + 2 > n) continue;
            size_t old = 0;
            for (DWORD q = v; q + 1 < n && (blob[q] || blob[q + 1]); q += 2) old++;
            if (!old || old > 20 || nl > old) continue;
            BOOL looks = TRUE;
            for (size_t q = 0; q < old; q++)
                if (!((blob[v + 2 * q] >= '0' && blob[v + 2 * q] <= '9') || blob[v + 2 * q] == '.')) looks = FALSE;
            if (!looks) continue;
            for (size_t q = 0; q < nl; q++) { blob[v + 2 * q] = (BYTE)version[q]; blob[v + 2 * q + 1] = 0; }
            for (size_t q = nl; q < old; q++) { blob[v + 2 * q] = 0; blob[v + 2 * q + 1] = 0; }
            blob[v + 2 * nl] = 0; blob[v + 2 * nl + 1] = 0;
            found = TRUE;
        }
    }
    return found;
}

/* patches FileVersion/ProductVersion (fixed info + strings) inside the PE of a stub prefix; FALSE when no resource */
static BOOL patch_pe_version(BYTE *p, DWORD n, const char *version)
{
    if (n < 0x40 || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = p32(p + 0x3C);
    if (pe > n - 24 || p32(p + pe) != 0x00004550) return FALSE;
    DWORD nsec = p16(p + pe + 6), optsz = p16(p + pe + 20), opt = pe + 24;
    if (optsz < 98 || opt + optsz > n || p16(p + opt) != 0x10b) return FALSE;
    DWORD rsrc_rva = p32(p + opt + 96 + 16), rsrc_sz = p32(p + opt + 96 + 20);
    if (!rsrc_rva || !rsrc_sz) return FALSE;
    DWORD secs = opt + optsz;
    if (secs + nsec * 40 > n) return FALSE;
    /* RVA -> file offset */
    DWORD rsrc = 0;
    for (DWORD i = 0; i < nsec; i++) {
        const BYTE *s = p + secs + i * 40;
        DWORD va = p32(s + 12), vs = p32(s + 8), rs = p32(s + 16), raw = p32(s + 20);
        if (rsrc_rva >= va && rsrc_rva < va + (vs > rs ? vs : rs)) { rsrc = rsrc_rva - va + raw; break; }
    }
    if (!rsrc || rsrc >= n) return FALSE;
    #define DIRN(d) ((DWORD)p16(p + (d) + 12) + (DWORD)p16(p + (d) + 14))
    #define DIRENT(d, i) (p + (d) + 16 + (i) * 8)
    if (rsrc + 16 > n) return FALSE;
    DWORD nd = DIRN(rsrc);
    BOOL patched = FALSE;
    DWORD v4[4]; parse_version4(version, v4);
    for (DWORD a = 0; a < nd; a++) {
        const BYTE *ea = DIRENT(rsrc, a);
        if (rsrc + 16 + a * 8 + 8 > n) break;
        DWORD id = p32(ea);
        if (id & 0x80000000) continue;
        if (id != 16) continue;                         /* RT_VERSION */
        DWORD d2 = rsrc + (p32(ea + 4) & 0x7fffffff);
        if (d2 + 16 > n) continue;
        DWORD nd2 = DIRN(d2);
        for (DWORD b = 0; b < nd2; b++) {
            if (d2 + 16 + b * 8 + 8 > n) break;
            const BYTE *eb = DIRENT(d2, b);
            DWORD d3 = rsrc + (p32(eb + 4) & 0x7fffffff);
            if (d3 + 16 > n) continue;
            DWORD nd3 = DIRN(d3);
            for (DWORD c = 0; c < nd3; c++) {
                if (d3 + 16 + c * 8 + 8 > n) break;
                const BYTE *ec = DIRENT(d3, c);
                DWORD de = rsrc + (p32(ec + 4) & 0x7fffffff);
                if (de + 16 > n) continue;
                DWORD drva = p32(p + de), dsz = p32(p + de + 4);
                DWORD doff = 0;
                for (DWORD i = 0; i < nsec; i++) {
                    const BYTE *s = p + secs + i * 40;
                    DWORD va = p32(s + 12), vs = p32(s + 8), rs = p32(s + 16), raw = p32(s + 20);
                    if (drva >= va && drva < va + (vs > rs ? vs : rs)) { doff = drva - va + raw; break; }
                }
                if (!doff || doff + dsz > n || dsz < 64) continue;
                BYTE *blob = p + doff;
                /* VS_FIXEDFILEINFO starts after the root key "VS_VERSION_INFO" */
                DWORD fixed = (6 + 2 * 16 + 3) & ~3u;
                if (fixed + 24 <= dsz && p32(blob + fixed) == 0xFEEF04BDu) {
                    pput32(blob + fixed + 8, (v4[0] << 16) | v4[1]);
                    pput32(blob + fixed + 12, (v4[2] << 16) | v4[3]);
                    pput32(blob + fixed + 16, (v4[0] << 16) | v4[1]);
                    pput32(blob + fixed + 20, (v4[2] << 16) | v4[3]);
                    patched = TRUE;
                }
                patch_version_strings(blob, dsz, version);
            }
        }
    }
    #undef DIRN
    #undef DIRENT
    return patched;
}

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

    /* the launcher prefix: the release's stub asset when there is one, else our current stub with its PE
     * version resource updated to the new version */
    BYTE *prefix = NULL; DWORD prefix_len = 0;
    {
        char from[MAX_PATH]; snprintf(from, sizeof from, "%s\\%s\\launcher.exe", g_upd_root, version);
        HANDLE f = CreateFileA(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD pn = GetFileSize(f, NULL), got = 0;
            if (pn != INVALID_FILE_SIZE && pn >= 4096 && pn <= MAX_STUB) {
                BYTE *b = malloc(pn);
                if (b && ReadFile(f, b, pn, &got, NULL) && got == pn && upd_stub_bytes_ok(b, pn, version)) {
                    prefix = b; prefix_len = pn;
                    upd_file_log("update: using launcher stub from the release (%lu bytes)", pn);
                } else {
                    free(b);
                    upd_file_log("update: launcher stub in the cache is not valid, keeping the current launcher");
                }
            }
            CloseHandle(f);
        }
    }
    if (!prefix && g_ft.data_off <= (16u << 20)) {
        DWORD pn = (DWORD)g_ft.data_off;
        BYTE *b = malloc(pn ? pn : 1);
        if (b && read_at(0, b, pn)) {
            prefix = b; prefix_len = pn;
            if (!patch_pe_version(prefix, prefix_len, version))
                upd_file_log("update: could not update the PE version resource, keeping the current launcher");
        } else free(b);
    }
    if (!prefix) {
        upd_file_log("update: cannot read the launcher stub");
        for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]);
        return FALSE;
    }

    char neu[MAX_PATH], old[MAX_PATH];
    snprintf(neu, sizeof neu, "%s.dronline-new", g_self);
    snprintf(old, sizeof old, "%s.%lu.dronline-old", g_self, GetCurrentProcessId());
    HANDLE out = CreateFileA(neu, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        upd_file_log("update: cannot write %s (error %lu): the update runs from the cache", neu, GetLastError());
        for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]);
        free(prefix);
        return FALSE;
    }
    BOOL ok = TRUE;
    uint64_t pos = 0;
    const DWORD BUF = 1u << 20;
    uint8_t *buf = malloc(BUF);
    ok = buf != NULL;
    #define PUT(p, n) do { DWORD w_ = 0; if (ok && !(WriteFile(out, (p), (n), &w_, NULL) && w_ == (n))) ok = FALSE; pos += (n); } while (0)
    #define COPY(off, n) do { uint64_t o_ = (off), left_ = (n); while (ok && left_) { DWORD k_ = left_ > BUF ? BUF : (DWORD)left_; \
        if (!read_at(o_, buf, k_)) { ok = FALSE; break; } PUT(buf, k_); o_ += k_; left_ -= k_; } } while (0)
    PUT(prefix, prefix_len);                                  /* the stub (launcher) */
    uint64_t data_start = pos;
    int add[N_MOD_FILES], nadd = 0;                           /* mod files new to the archive */
    for (int k = 0; k < N_MOD_FILES; k++) {
        BOOL have = find_entry_name(g_mod_files[k]) >= 0;
        if (!have && repl[k]) add[nadd++] = k;
    }
    uint32_t total = g_count + (uint32_t)nadd;
    pent *ne = calloc(total ? total : 1, sizeof *ne);
    char **nname = calloc(total ? total : 1, sizeof *nname);
    if (!ne || !nname) ok = FALSE;
    for (uint32_t i = 0; ok && i < g_count; i++) {          /* the files, the mod's new */
        int r = -1;
        for (int k = 0; k < N_MOD_FILES; k++) if (!_stricmp(g_name[i], g_mod_files[k])) r = k;
        ne[i].off = pos - data_start;
        ne[i].mtime = g_ent[i].mtime;
        if (r >= 0 && repl[r]) {
            PUT(repl[r], repl_size[r]);
            ne[i].size = repl_size[r];
            if (!upd_sha256(repl[r], repl_size[r], ne[i].sha)) ok = FALSE;
        } else {
            COPY(g_ft.data_off + g_ent[i].off, g_ent[i].size);
            ne[i].size = g_ent[i].size;
            memcpy(ne[i].sha, g_ent[i].sha, 32);
        }
        nname[i] = _strdup(g_name[i]);
        if (!nname[i]) ok = FALSE;
    }
    for (int a = 0; ok && a < nadd; a++) {                     /* the added files */
        pent *e = &ne[g_count + a];
        e->off = pos - data_start;
        e->mtime = 0;
        e->size = repl_size[add[a]];
        PUT(repl[add[a]], repl_size[add[a]]);
        if (!upd_sha256(repl[add[a]], repl_size[add[a]], e->sha)) ok = FALSE;
        nname[g_count + a] = _strdup(g_mod_files[add[a]]);
        if (!nname[g_count + a]) ok = FALSE;
        upd_file_log("update: %s added to the exe", g_mod_files[add[a]]);
    }
    size_t idx_cap = PAK_IDX_HDR_SIZE;
    for (uint32_t i = 0; ok && i < total; i++) idx_cap += 2 + strlen(nname[i]) + 58;
    uint8_t *idx = ok ? malloc(idx_cap) : NULL;
    size_t ip = PAK_IDX_HDR_SIZE;
    pak_trailer ft = g_ft;
    if (ok && idx) {
        memcpy(idx, PAK_IDX_MAGIC, 8); pak_put32(idx + 8, PAK_FORMAT); pak_put32(idx + 12, total);
        for (uint32_t i = 0; i < total; i++) {
            size_t nl = strlen(nname[i]);
            idx[ip++] = (uint8_t)nl; idx[ip++] = (uint8_t)(nl >> 8);
            memcpy(idx + ip, nname[i], nl); ip += nl;
            pak_put64(idx + ip, ne[i].off); ip += 8;
            pak_put64(idx + ip, ne[i].size); ip += 8;
            pak_put64(idx + ip, ne[i].mtime); ip += 8;
            memcpy(idx + ip, ne[i].sha, 32); ip += 32;
        }
        BYTE sha[32];
        if (upd_sha256(idx, (DWORD)ip, sha)) {
            hex_of(sha, ft.index_sha);
            memcpy(ft.build_id, sha, 16);
        } else ok = FALSE;
        ft.data_off = data_start;
        ft.data_size = pos - data_start;
        ft.index_off = pos;
        ft.index_size = ip;
        snprintf(ft.mod_version, sizeof ft.mod_version, "%s", version);
        ft.exe_size = pos + ip + PAK_TRAILER_SIZE;
        PUT(idx, ip);
        PUT(&ft, sizeof ft);
    } else ok = FALSE;
    #undef PUT
    #undef COPY
    if (ok && !FlushFileBuffers(out)) ok = FALSE;
    CloseHandle(out);
    free(buf); free(idx); free(ne); free(prefix);
    if (nname) for (uint32_t i = 0; i < total; i++) free(nname[i]);
    free(nname);
    for (int i = 0; i < N_MOD_FILES; i++) free(repl[i]);
    if (ok) ok = verify_new_exe(neu, ft.exe_size, version);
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
            for (uint32_t k = 0; k < g_count; k++)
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
        close_pak();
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
    close_pak();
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
    game_log("DeathRally.exe: archive %d files, %.1f MB, SHA-256 verified in %lu ms; loader subset %d files, %.1f KB to %%TEMP%% in %lu ms; game data served from the exe by the VFS (no unpack), temp loader dir removed",
             g_arc_files, (double)g_arc_bytes / 1048576.0, (unsigned long)g_verify_ms, g_loader_files,
             (double)g_loader_bytes / 1024.0, (unsigned long)g_loader_ms);
    return 0;
}
