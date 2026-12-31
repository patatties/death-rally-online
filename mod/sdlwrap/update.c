/* update.c - self-update of the mod installed in a player's own Death Rally folder (the Steam game).
 *
 * At start (SDL_Init), a background thread asks our signed update list, else GitHub (mod/common/updatelist.h), for the latest release of patatties/death-rally-online;
 * the game never waits for it. A newer death-rally-online-<version>.zip is downloaded and checked (mod/common/
 * updcore.c: GitHub's SHA-256 digest, every entry's CRC, and the marker "DRONLINE-VERSION=<version>" in its
 * SDL.dll). Then every file of the zip that differs from ours is written as <name>.dronline-new and swapped in:
 * a loaded DLL cannot be overwritten but can be renamed, so the current one becomes <name>.<pid>.dronline-old
 * (deleted at a later start). The new version runs from the next start on.
 *
 * Off: settings.ini "update=off" or a file "no-update" in the profile (Documents\My Games\Death Rally) or in
 * the game folder (folders built from source have one), DR_NOUPDATE=1, and test mode (DR_TEST=1) unless
 * DR_UPDATE_URL points at a test server. "dr.exe --update-only" runs the same check at once and exits with
 * 0 (up to date or updated), 1 (failed) or 2 (off), without a window. The one-file DeathRally.exe updates in its launcher instead
 * (mod/launcher/launcher.c), before the game starts.
 */
#include "dronline.h"
#include "updcore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WSTR2(x) L## #x
#define WSTR(x) WSTR2(x)

static void path_in_game(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s\\%s", g_game_dir, name); }

/* only the DLLs of a release zip go into the game folder (the installer scripts and readme stay in the zip),
 * never anything with a path or a name of Remedy's */
static BOOL installable(const char *name)
{
    if (strpbrk(name, "\\/:")) return FALSE;
    static const char *never[] = { "dr.exe", "SDL_remedy.dll", "fmod.dll", "msvcr71.dll" };
    for (size_t i = 0; i < sizeof never / sizeof never[0]; i++) if (!_stricmp(name, never[i])) return FALSE;
    const char *dot = strrchr(name, '.');
    return dot && !_stricmp(dot, ".dll");
}

static BOOL same_as_file(const char *path, const ZFile *f)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL same = FALSE;
    DWORD size = GetFileSize(h, NULL), got = 0;
    if (size == f->size) {
        BYTE *b = malloc(size ? size : 1);
        same = b && ReadFile(h, b, size, &got, NULL) && got == size && !memcmp(b, f->data, size);
        free(b);
    }
    CloseHandle(h);
    return same;
}

static BOOL write_file(const char *path, const BYTE *data, DWORD n)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data, n, &w, NULL) && w == n && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileA(path);
    return ok;
}

static void delete_matching(const char *pattern)   /* in the game folder; files in use stay */
{
    char p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    path_in_game(p, sizeof p, pattern);
    HANDLE f = FindFirstFileA(p, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        path_in_game(p, sizeof p, fd.cFileName);
        if (DeleteFileA(p)) dr_log("update: removed %s", fd.cFileName);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

/* writes all changed files as .dronline-new, then swaps them in; on any failure everything is put back */
static BOOL install(ZFile *files, int nf)
{
    char target[MAX_PATH], neu[MAX_PATH], old[MAX_PATH];
    int todo[MAX_FILES], nt = 0, done = 0;
    BOOL had[MAX_FILES] = { 0 };
    for (int i = 0; i < nf; i++) {
        if (!installable(files[i].name)) { dr_log("update: %s in the zip is skipped", files[i].name); continue; }
        path_in_game(target, sizeof target, files[i].name);
        if (same_as_file(target, &files[i])) continue;
        snprintf(neu, sizeof neu, "%s.dronline-new", target);
        if (!write_file(neu, files[i].data, files[i].size)) {
            dr_log("update: cannot write %s (error %lu)", neu, GetLastError());
            for (int k = 0; k < nt; k++) { path_in_game(target, sizeof target, files[todo[k]].name); snprintf(neu, sizeof neu, "%s.dronline-new", target); DeleteFileA(neu); }
            return FALSE;
        }
        todo[nt++] = i;
    }
    for (; done < nt; done++) {
        ZFile *f = &files[todo[done]];
        path_in_game(target, sizeof target, f->name);
        snprintf(neu, sizeof neu, "%s.dronline-new", target);
        snprintf(old, sizeof old, "%s.%lu.dronline-old", target, GetCurrentProcessId());
        had[done] = GetFileAttributesA(target) != INVALID_FILE_ATTRIBUTES;
        if (had[done] && !MoveFileExA(target, old, MOVEFILE_REPLACE_EXISTING)) break;
        if (!MoveFileExA(neu, target, MOVEFILE_REPLACE_EXISTING)) {
            if (had[done]) MoveFileExA(old, target, MOVEFILE_REPLACE_EXISTING);
            break;
        }
        if (had[done]) SetFileAttributesA(old, FILE_ATTRIBUTE_HIDDEN);
        dr_log("update: replaced %s", f->name);
    }
    if (done == nt) return TRUE;
    dr_log("update: could not swap in %s (error %lu), putting everything back", files[todo[done]].name, GetLastError());
    for (int k = done - 1; k >= 0; k--) {
        path_in_game(target, sizeof target, files[todo[k]].name);
        snprintf(old, sizeof old, "%s.%lu.dronline-old", target, GetCurrentProcessId());
        if (had[k]) MoveFileExA(old, target, MOVEFILE_REPLACE_EXISTING); else DeleteFileA(target);
    }
    for (int k = 0; k < nt; k++) { path_in_game(target, sizeof target, files[todo[k]].name); snprintf(neu, sizeof neu, "%s.dronline-new", target); DeleteFileA(neu); }
    return FALSE;
}

/* the check and the install: 0 up to date or installed, 1 failed (offline, a bad download, cannot write) */
static int check_and_install(BOOL patient)
{
    char lockp[MAX_PATH];
    path_in_game(lockp, sizeof lockp, "dronline-update.lock");
    HANDLE lock = CreateFileA(lockp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        dr_log(e == ERROR_SHARING_VIOLATION ? "update: another process is checking" : "update: cannot write in the game folder (error %lu), no update", e);
        return 1;
    }
    delete_matching("*.dronline-new");     /* left by an update that was cut off */
    delete_matching("*.dronline-old");     /* the files an earlier update replaced (no longer loaded) */

    char api[1024] = UPD_REPO_API "/latest", version[32];
    if (g_test) GetEnvironmentVariableA("DR_UPDATE_URL", api, sizeof api);
    dr_dbg("update: asking %s (we are %s)", api, DR_VERSION);
    upd_log = dr_log;
    upd_allow_http = g_test;
    snprintf(upd_list_dir, sizeof upd_list_dir, "%s\\update", g_profile);
    ZFile files[MAX_FILES];
    int nf = 0, r = upd_fetch(api, DR_VERSION, version, files, &nf, NULL, patient, NULL, NULL), code = 1;
    dr_dbg("update: result %d%s%s, %d file(s)", r, r == UPD_GOT ? ", version " : "", r == UPD_GOT ? version : "", nf);
    if (r == UPD_CURRENT) code = 0;
    if (r == UPD_GOT) {
        if (install(files, nf)) { dr_log("update: version %s installed, it runs from the next start", version); code = 0; }
        for (int i = 0; i < nf; i++) free(files[i].data);
    }
    CloseHandle(lock);
    return code;
}

static DWORD WINAPI update_thread(void *arg)
{
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    check_and_install(FALSE);
    return 0;
}

/* why updates are off for this start, or NULL */
static const char *off_reason(void)
{
    char p[MAX_PATH];
    if (env_is("DR_NOUPDATE", "1")) return "DR_NOUPDATE=1";
    if (g_test && !GetEnvironmentVariableA("DR_UPDATE_URL", NULL, 0)) return "test mode";
    if (!_stricmp(setting("update", "on"), "off")) return "settings.ini";
    snprintf(p, sizeof p, "%s\\no-update", g_profile);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return "no-update in the profile";
    path_in_game(p, sizeof p, "no-update");
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return "no-update in the game folder";
    return NULL;
}

void update_start(void)
{
    if (g_single) return;                                   /* the launcher of DeathRally.exe did it */
    const char *off = off_reason();
    if (off) { dr_log("update: off (%s)", off); return; }
    HANDLE t = CreateThread(NULL, 0, update_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

/* --update-only (args.c) on dr.exe of a folder install (the Steam game): the same check as at a normal start,
 * now, waiting for it; no window. Exit code: 0 up to date or updated, 1 failed, 2 updates are off. */
int update_only(void)
{
    int code;
    const char *off = off_reason();
    if (g_single) { dr_log("update-only: dr.exe of the one-file build: DeathRally.exe --update-only updates it"); code = 1; }
    else if (off) { dr_log("update-only: updates are off (%s): exit 2", off); code = 2; }
    else {
        code = check_and_install(TRUE);
        dr_log("update-only: %s: exit %d", code ? "the update failed" : "up to date or updated", code);
    }
    return code;
}
