/* vfs.c - virtual filesystem: vanilla game files served straight from the repack DeathRally.exe.
 *
 * The one-file build (DR_PAK = path of DeathRally.exe) keeps the game data raw inside the exe in the
 * DRPAK002 format (common/pak.h): trailer + index with SHA-256 per file. The stub (launcher) extracts only
 * the loader subset (dr.exe + *.dll, about 2 MB) to %TEMP%\DeathRally-run; everything else (the *.BPA,
 * *.HAF, *.bmp data) stays in the exe and is served here.
 *
 * dr.exe itself imports no Win32 file APIs: it reads game data through SDL_RWFromFile (SDL_remedy.dll,
 * which uses CreateFileA/ReadFile/SetFilePointer/CloseHandle) and dr.cfg/saves through MSVCR71's fopen.
 * So the IAT hooks are installed on exactly those two DLLs (never on every loaded module: that crashes
 * some games). Virtual handles are real disk handles to the repack exe (GetFileType and CRT checks see a
 * file); all operations on them are served from the archive. A file that is physically present in the
 * game folder (the loader subset, or a mod file of a folder install) wins over the archive. Writes and
 * state under the game folder are sent to the profile (Documents\My Games\Death Rally), so the game
 * folder stays clean. Without DR_PAK (folder install / TwoFly mod path) the VFS is inactive and the game
 * reads the vanilla folder as always.
 */
#include "dronline.h"
#include "updcore.h"
#include "pak.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define MAX_ARCHIVE 1024
#define VFS_MAX_FILES 256
#define VFS_MAX_MAPS 64
#define VFS_MAX_VIEWS 64
#define VFS_MAX_FINDS 64
#define VFS_MAX_FIND_ITEMS 512

typedef struct {
    wchar_t path[260];    /* original case, relative */
    wchar_t lower[260];   /* lowercase relative */
    uint64_t off, size, mtime;
} arc_entry;

typedef struct { HANDLE h; int ent; uint64_t pos; int used; } vfile;
typedef struct { HANDLE h; int ent; int used; } vmap;
typedef struct { void *p; size_t size; int used; } vview;
typedef struct { HANDLE h; WIN32_FIND_DATAW *items; int n, idx; int used; } vfind;

static CRITICAL_SECTION g_cs;
static BOOL g_active;
static wchar_t g_root[1024];          /* the game folder (run folder), lowercase */
static size_t g_root_len;
static wchar_t g_arch_path[1024];     /* the repack exe */
static HANDLE g_arc = INVALID_HANDLE_VALUE;
static uint64_t g_data_off, g_data_size;
static arc_entry g_entries[MAX_ARCHIVE];
static int g_n;
static vfile g_files[VFS_MAX_FILES];
static vmap g_maps[VFS_MAX_MAPS];
static vview g_views[VFS_MAX_VIEWS];
static vfind g_finds[VFS_MAX_FINDS];
static long g_opens, g_misses;
static BOOL g_logged_init;
static wchar_t g_profile_w[MAX_PATH];

/* real kernel32 entry points, resolved before the hooks are installed */
static HANDLE (WINAPI *pCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE (WINAPI *pCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL (WINAPI *pReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL (WINAPI *pSetFilePointerEx)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
static BOOL (WINAPI *pCloseHandle)(HANDLE);
static DWORD (WINAPI *pGetFileAttributesW)(LPCWSTR);
static BOOL (WINAPI *pCreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES);
static HANDLE (WINAPI *pFindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW);
static BOOL (WINAPI *pFindClose)(HANDLE);

static void load_real_fns(void)
{
    HMODULE k;
    if (pCreateFileW) return;
    k = GetModuleHandleW(L"kernel32.dll");
#define G(n) p##n = (void *)GetProcAddress(k, #n)
    G(CreateFileW); G(CreateFileA); G(ReadFile); G(SetFilePointerEx); G(CloseHandle);
    G(GetFileAttributesW); G(CreateDirectoryW); G(FindFirstFileW);
    G(FindClose);
#undef G
}

/* ---- helpers ---- */

static void lower_w(wchar_t *s)
{
    for (; *s; s++) *s = (wchar_t)towlower(*s);
}

static int starts_i(const wchar_t *s, const wchar_t *p, size_t n)
{
    return _wcsnicmp(s, p, n) == 0;
}

static int full_path(const wchar_t *in, wchar_t *out, size_t cap)
{
    DWORD n;
    if (!in || !*in) return 0;
    n = GetFullPathNameW(in, (DWORD)cap, out, NULL);
    if (!n || n >= (DWORD)cap) return 0;
    if (out[0] == L'\\' && out[1] == L'\\' && (out[2] == L'?' || out[2] == L'.') && out[3] == L'\\') {
        size_t l = wcslen(out + 4) + 1;
        if (l <= cap) memmove(out, out + 4, l * sizeof(wchar_t));
    }
    return 1;
}

static void strip_trail(wchar_t *s)
{
    size_t n = wcslen(s);
    while (n > 3 && (s[n - 1] == L'\\' || s[n - 1] == L'/')) s[--n] = 0;
}

/* full path -> lowercase relative path without the root; 0 if outside the root. */
static int rel_of(const wchar_t *full, wchar_t *rel, size_t cap)
{
    size_t i;
    if (!g_root_len || _wcsnicmp(full, g_root, g_root_len) != 0) return 0;
    if (full[g_root_len] != L'\\' && full[g_root_len] != 0) return 0;
    if (full[g_root_len] == 0) { rel[0] = 0; return 1; }
    for (i = 0; full[g_root_len + 1 + i]; i++) {
        if (i + 1 >= cap) return 0;
        rel[i] = (wchar_t)towlower(full[g_root_len + 1 + i] == L'/' ? L'\\' : full[g_root_len + 1 + i]);
    }
    rel[i] = 0;
    return 1;
}

/* rc: 1 under root (rel filled), 0 outside root, -1 path error */
static int rel_of_any(const wchar_t *path, wchar_t *full_out, size_t fcap, wchar_t *rel, size_t rcap)
{
    wchar_t full[1024];
    if (!full_path(path, full, 1024)) return -1;
    strip_trail(full);
    if (full_out) wcsncpy(full_out, full, fcap - 1), full_out[fcap - 1] = 0;
    if (!rel_of(full, rel, rcap)) return 0;
    return 1;
}

static int find_entry(const wchar_t *lower_rel)
{
    int i;
    for (i = 0; i < g_n; i++) if (wcscmp(g_entries[i].lower, lower_rel) == 0) return i;
    return -1;
}

static int is_dir_rel(const wchar_t *lower_rel)
{
    size_t plen = wcslen(lower_rel);
    wchar_t prefix[520];
    int i;
    if (!*lower_rel) return 1;
    if (plen + 2 >= 520) return 0;
    wcscpy(prefix, lower_rel);
    wcscat(prefix, L"\\");
    plen++;
    for (i = 0; i < g_n; i++)
        if (starts_i(g_entries[i].lower, prefix, plen)) return 1;
    return 0;
}

static int archive_read(const arc_entry *e, uint64_t off, void *buf, size_t n)
{
    unsigned char *p = (unsigned char *)buf;
    size_t done = 0;
    if (!g_arc || g_arc == INVALID_HANDLE_VALUE) return 0;
    if (off > e->size || n > e->size - off) return 0;
    EnterCriticalSection(&g_cs);
    while (done < n) {
        LARGE_INTEGER li;
        DWORD got = 0, k = (DWORD)((n - done) > (1u << 30) ? (1u << 30) : (n - done));
        li.QuadPart = (LONGLONG)(g_data_off + e->off + off + done);
        if (!pSetFilePointerEx(g_arc, li, NULL, FILE_BEGIN) || !pReadFile(g_arc, p + done, k, &got, NULL) || !got) {
            LeaveCriticalSection(&g_cs);
            return 0;
        }
        done += got;
    }
    LeaveCriticalSection(&g_cs);
    return 1;
}

static HANDLE make_fake(void)
{
    return pCreateFileW(g_arch_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, 0, NULL);
}

static int phys_exists(const wchar_t *p)
{
    DWORD a = pGetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES;
}

static int phys_file_exists(const wchar_t *p)
{
    DWORD a = pGetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int ensure_dir_chain(const wchar_t *dir)
{
    wchar_t tmp[1024];
    DWORD a;
    wchar_t *s;
    if (!*dir) return 1;
    a = pGetFileAttributesW(dir);
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    wcscpy(tmp, dir);
    s = wcsrchr(tmp, L'\\');
    if (s && s > tmp + 2) { *s = 0; ensure_dir_chain(tmp); *s = L'\\'; }
    pCreateDirectoryW(dir, NULL);
    return 1;
}

static int wild_match(const wchar_t *pat, const wchar_t *name)
{
    if (!*pat) return !*name;
    if (*pat == L'*') {
        for (;;) {
            if (wild_match(pat + 1, name)) return 1;
            if (!*name) return 0;
            name++;
        }
    }
    if (!*name) return 0;
    if (*pat == L'?' || towlower(*pat) == towlower(*name)) return wild_match(pat + 1, name + 1);
    return 0;
}

/* maps a write path under the game folder to the profile: returns 1 and fills out (wide). */
static int map_write_path(const wchar_t *full, wchar_t *out, size_t cap)
{
    wchar_t rel[1024];
    if (!rel_of(full, rel, 1024) || !*rel) return 0;
    if (!g_profile_w[0]) return 0;
    _snwprintf(out, cap, L"%ls\\%ls", g_profile_w, rel);
    out[cap - 1] = 0;
    {
        wchar_t dir[1024];
        wchar_t *sl;
        wcscpy(dir, out);
        sl = wcsrchr(dir, L'\\');
        if (sl) { *sl = 0; ensure_dir_chain(dir); }
    }
    return 1;
}

/* ---- init ---- */

static int read_at(HANDLE f, uint64_t off, void *buf, DWORD n)
{
    LARGE_INTEGER li;
    DWORD got = 0;
    li.QuadPart = (LONGLONG)off;
    return pSetFilePointerEx(f, li, NULL, FILE_BEGIN) && pReadFile(f, buf, n, &got, NULL) && got == n;
}

static BOOL WINAPI FindNextFileW_real(HANDLE h, LPWIN32_FIND_DATAW d);

static void vfs_parse(void)
{
    char env[MAX_PATH];
    wchar_t wpath[MAX_PATH];
    HANDLE f;
    LARGE_INTEGER sz;
    uint8_t tb[PAK_TRAILER_SIZE];
    pak_trailer t;
    unsigned char *idx = NULL;
    uint8_t sha[32];
    char hex[65];
    uint32_t count = 0, i;
    size_t pos = PAK_IDX_HDR_SIZE;
    if (g_active) return;
    load_real_fns();
    if (!pCreateFileW || !pReadFile || !pSetFilePointerEx || !pCloseHandle) return;
    InitializeCriticalSection(&g_cs);
    {
        wchar_t rootw[1024];
        if (!MultiByteToWideChar(CP_ACP, 0, g_game_dir, -1, rootw, 1024)) return;
        if (!full_path(rootw, g_root, 1024)) return;
    }
    strip_trail(g_root);
    lower_w(g_root);
    g_root_len = wcslen(g_root);
    if (g_profile[0]) MultiByteToWideChar(CP_ACP, 0, g_profile, -1, g_profile_w, MAX_PATH);
    if (!GetEnvironmentVariableA("DR_PAK", env, sizeof env) || !env[0]) {
        dr_dbg("vfs: no DR_PAK (folder install): vanilla read from disk");
        return;
    }
    if (!MultiByteToWideChar(CP_ACP, 0, env, -1, wpath, MAX_PATH)) return;
    if (!full_path(wpath, g_arch_path, 1024)) return;
    f = pCreateFileW(g_arch_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { dr_log("vfs: cannot open repack exe %ls (vanilla must be on disk)", g_arch_path); return; }
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < PAK_TRAILER_SIZE) { pCloseHandle(f); return; }
    if (!read_at(f, (uint64_t)sz.QuadPart - PAK_TRAILER_SIZE, tb, sizeof tb) ||
        memcmp(tb, PAK_MAGIC, 8) != 0 || memcmp(tb + PAK_TRAILER_SIZE - 8, PAK_END, 8) != 0) {
        pCloseHandle(f);
        dr_log("vfs: no DRPAK002 trailer in %ls (old repack or vanilla on disk)", g_arch_path);
        return;
    }
    memcpy(&t, tb, sizeof t);
    if (t.format != PAK_FORMAT || t.trailer_size != PAK_TRAILER_SIZE ||
        t.exe_size != (uint64_t)sz.QuadPart || t.data_off > t.index_off ||
        t.index_off + t.index_size + PAK_TRAILER_SIZE != t.exe_size ||
        t.index_size < PAK_IDX_HDR_SIZE || t.index_size > (16u << 20)) {
        pCloseHandle(f);
        dr_log("vfs: repack trailer inconsistent");
        return;
    }
    idx = (unsigned char *)malloc((size_t)t.index_size);
    if (!idx || !read_at(f, t.index_off, idx, (DWORD)t.index_size)) { free(idx); pCloseHandle(f); return; }
    pCloseHandle(f);
    upd_sha256(idx, (DWORD)t.index_size, sha);
    {
        int k;
        for (k = 0; k < 32; k++) sprintf(hex + 2 * k, "%02x", sha[k]);
        hex[64] = 0;
    }
    if (strcmp(hex, t.index_sha) != 0 || memcmp(idx, PAK_IDX_MAGIC, 8) != 0 ||
        pak_get32(idx + 8) != PAK_FORMAT) {
        free(idx);
        dr_log("vfs: index hash or header mismatch");
        return;
    }
    count = pak_get32(idx + 12);
    if (count > MAX_ARCHIVE) { free(idx); dr_log("vfs: too many entries (%u)", count); return; }
    for (i = 0; i < count; i++) {
        uint16_t pl;
        const uint8_t *p;
        char name[PAK_MAX_PATH + 1];
        wchar_t wn[PAK_MAX_PATH + 2];
        if (pos + 2 > t.index_size) { free(idx); return; }
        pl = (uint16_t)(idx[pos] | (idx[pos + 1] << 8));
        pos += 2;
        if (pl == 0 || pl > PAK_MAX_PATH || pos + pl + 8 + 8 + 8 + 32 > t.index_size) { free(idx); dr_log("vfs: index truncated"); return; }
        memcpy(name, idx + pos, pl); name[pl] = 0; pos += pl;
        p = idx + pos;
        g_entries[i].off = pak_get64(p); p += 8;
        g_entries[i].size = pak_get64(p); p += 8;
        g_entries[i].mtime = pak_get64(p); p += 8;
        pos += 8 + 8 + 8 + 32;
        if (g_entries[i].off > t.data_size || g_entries[i].size > t.data_size - g_entries[i].off) { free(idx); dr_log("vfs: bad entry %u", i); return; }
        if (MultiByteToWideChar(CP_ACP, 0, name, -1, wn, PAK_MAX_PATH + 2) <= 1) { free(idx); return; }
        wcscpy(g_entries[i].path, wn);
        wcscpy(g_entries[i].lower, wn);
        lower_w(g_entries[i].lower);
    }
    free(idx);
    g_n = (int)count;
    g_data_off = t.data_off;
    g_data_size = t.data_size;
    g_arc = pCreateFileW(g_arch_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (g_arc == INVALID_HANDLE_VALUE) { dr_log("vfs: cannot keep the repack exe open"); return; }
    g_active = TRUE;
    dr_log("vfs: active: %d files, %llu bytes in archive %ls (mod %s, label %s); loader files from %ls, rest from the exe",
           g_n, (unsigned long long)g_data_size, g_arch_path, t.mod_version, t.label, g_root);
}

/* ---- the archive handle layer ---- */

static vfile *file_slot(HANDLE h)
{
    int i;
    for (i = 0; i < VFS_MAX_FILES; i++) if (g_files[i].used && g_files[i].h == h) return &g_files[i];
    return NULL;
}
static vmap *map_slot(HANDLE h)
{
    int i;
    for (i = 0; i < VFS_MAX_MAPS; i++) if (g_maps[i].used && g_maps[i].h == h) return &g_maps[i];
    return NULL;
}
static vfind *find_slot(HANDLE h)
{
    int i;
    for (i = 0; i < VFS_MAX_FINDS; i++) if (g_finds[i].used && g_finds[i].h == h) return &g_finds[i];
    return NULL;
}
static int is_handle(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = file_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}
static int is_find(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = find_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}
static int is_map(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = map_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}

static int vfs_open_full(const wchar_t *full, wchar_t *rel, HANDLE *out)
{
    int ent, i;
    HANDLE h;
    (void)full;
    EnterCriticalSection(&g_cs);
    ent = find_entry(rel);
    if (ent < 0) { g_misses++; LeaveCriticalSection(&g_cs); return 0; }
    for (i = 0; i < VFS_MAX_FILES && g_files[i].used; i++) {}
    if (i == VFS_MAX_FILES) { LeaveCriticalSection(&g_cs); return 0; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { LeaveCriticalSection(&g_cs); return 0; }
    g_files[i].used = 1;
    g_files[i].h = h;
    g_files[i].ent = ent;
    g_files[i].pos = 0;
    g_opens++;
    LeaveCriticalSection(&g_cs);
    if (g_opens <= 40) dr_log("vfs: open %ls (%llu bytes)", g_entries[ent].path, (unsigned long long)g_entries[ent].size);
    else if (g_opens % 200 == 0) dr_log("vfs: %ld virtual opens", g_opens);
    *out = h;
    return 1;
}

static int vfs_read(HANDLE h, void *buf, DWORD n, DWORD *got)
{
    vfile *f;
    uint64_t avail, pos;
    DWORD k;
    int ent, ok;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    ent = f->ent;
    pos = f->pos;
    avail = pos < g_entries[ent].size ? g_entries[ent].size - pos : 0;
    k = (DWORD)(n < avail ? n : avail);
    if (k == 0) ok = 1;
    else { LeaveCriticalSection(&g_cs); ok = archive_read(&g_entries[ent], pos, buf, k); EnterCriticalSection(&g_cs); f = file_slot(h); }
    if (f) { if (ok) f->pos = pos + k; }
    LeaveCriticalSection(&g_cs);
    if (!ok) { SetLastError(ERROR_READ_FAULT); if (got) *got = 0; return 0; }
    if (got) *got = k;
    return 1;
}

static int vfs_seek(HANDLE h, int64_t dist, DWORD method, int64_t *new_pos)
{
    vfile *f;
    int64_t base, np;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    base = method == FILE_BEGIN ? 0 : (method == FILE_CURRENT ? (int64_t)f->pos : (int64_t)g_entries[f->ent].size);
    np = base + dist;
    if (np < 0) { LeaveCriticalSection(&g_cs); SetLastError(ERROR_NEGATIVE_SEEK); return 0; }
    f->pos = (uint64_t)np;
    LeaveCriticalSection(&g_cs);
    if (new_pos) *new_pos = np;
    return 1;
}

static int vfs_size(HANDLE h, uint64_t *size)
{
    vfile *f;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    *size = g_entries[f->ent].size;
    LeaveCriticalSection(&g_cs);
    return 1;
}

static int vfs_info(HANDLE h, BY_HANDLE_FILE_INFORMATION *info)
{
    vfile *f;
    arc_entry *e;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    e = &g_entries[f->ent];
    memset(info, 0, sizeof *info);
    info->dwFileAttributes = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
    info->ftLastWriteTime.dwLowDateTime = (DWORD)e->mtime;
    info->ftLastWriteTime.dwHighDateTime = (DWORD)(e->mtime >> 32);
    info->nFileSizeHigh = (DWORD)(e->size >> 32);
    info->nFileSizeLow = (DWORD)e->size;
    info->nNumberOfLinks = 1;
    info->nFileIndexHigh = 0x4452;   /* "DR" */
    info->nFileIndexLow = (DWORD)f->ent;
    LeaveCriticalSection(&g_cs);
    return 1;
}

static int vfs_close(HANDLE h)
{
    vfile *f;
    vmap *m;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    if ((f = file_slot(h)) != NULL) { f->used = 0; pCloseHandle(h); LeaveCriticalSection(&g_cs); return 1; }
    if ((m = map_slot(h)) != NULL) { m->used = 0; pCloseHandle(h); LeaveCriticalSection(&g_cs); return 1; }
    LeaveCriticalSection(&g_cs);
    return 0;
}

static int vfs_create_map(HANDLE h_file, HANDLE *out_map)
{
    vfile *f;
    vmap *m;
    HANDLE h;
    int i;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h_file);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    for (i = 0; i < VFS_MAX_MAPS && g_maps[i].used; i++) {}
    if (i == VFS_MAX_MAPS) { LeaveCriticalSection(&g_cs); return 0; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { LeaveCriticalSection(&g_cs); return 0; }
    m = &g_maps[i];
    m->used = 1;
    m->h = h;
    m->ent = f->ent;
    LeaveCriticalSection(&g_cs);
    *out_map = h;
    return 1;
}

static int vfs_map_view(HANDLE h_map, uint64_t off, uint64_t bytes, void **out_ptr)
{
    vmap *m;
    int ent, i;
    uint64_t avail, n;
    void *p;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    m = map_slot(h_map);
    if (!m) { LeaveCriticalSection(&g_cs); return 0; }
    ent = m->ent;
    if (off > g_entries[ent].size) { LeaveCriticalSection(&g_cs); return 0; }
    avail = g_entries[ent].size - off;
    n = (bytes == 0 || bytes > avail) ? avail : bytes;
    for (i = 0; i < VFS_MAX_VIEWS && g_views[i].used; i++) {}
    if (i == VFS_MAX_VIEWS) { LeaveCriticalSection(&g_cs); return 0; }
    LeaveCriticalSection(&g_cs);
    p = VirtualAlloc(NULL, (SIZE_T)(n ? n : 1), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return 0;
    if (n && !archive_read(&g_entries[ent], off, p, (size_t)n)) { VirtualFree(p, 0, MEM_RELEASE); return 0; }
    EnterCriticalSection(&g_cs);
    g_views[i].used = 1;
    g_views[i].p = p;
    g_views[i].size = (size_t)n;
    LeaveCriticalSection(&g_cs);
    *out_ptr = p;
    return 1;
}

static int vfs_unmap(void *ptr)
{
    int i;
    if (!g_active || !ptr) return 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < VFS_MAX_VIEWS; i++) {
        if (g_views[i].used && g_views[i].p == ptr) {
            void *p = g_views[i].p;
            g_views[i].used = 0;
            g_views[i].p = NULL;
            LeaveCriticalSection(&g_cs);
            VirtualFree(p, 0, MEM_RELEASE);
            return 1;
        }
    }
    LeaveCriticalSection(&g_cs);
    return 0;
}

/* attributes of a path under the root from the archive (fills attrs/size/mtime). */
static int attr_archive(const wchar_t *full_in, DWORD *attrs, uint64_t *size, FILETIME *mtime)
{
    wchar_t full[1024], rel[1024];
    int ent;
    if (!g_active || !full_in || !*full_in) return 0;
    if (!full_path(full_in, full, 1024)) return 0;
    strip_trail(full);
    {
        size_t l = wcslen(full);
        if (l == g_root_len && _wcsnicmp(full, g_root, g_root_len) == 0) {
            if (attrs) *attrs = FILE_ATTRIBUTE_DIRECTORY;
            if (size) *size = 0;
            if (mtime) memset(mtime, 0, sizeof *mtime);
            return 1;
        }
    }
    if (!rel_of(full, rel, 1024) || !*rel) return 0;
    EnterCriticalSection(&g_cs);
    ent = find_entry(rel);
    if (ent >= 0) {
        arc_entry *e = &g_entries[ent];
        if (attrs) *attrs = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
        if (size) *size = e->size;
        if (mtime) {
            mtime->dwLowDateTime = (DWORD)e->mtime;
            mtime->dwHighDateTime = (DWORD)(e->mtime >> 32);
        }
        LeaveCriticalSection(&g_cs);
        return 1;
    }
    LeaveCriticalSection(&g_cs);
    if (is_dir_rel(rel)) {
        if (attrs) *attrs = FILE_ATTRIBUTE_DIRECTORY;
        if (size) *size = 0;
        if (mtime) memset(mtime, 0, sizeof *mtime);
        return 1;
    }
    return 0;
}

static void add_item(WIN32_FIND_DATAW *items, int *n, int max, const wchar_t *name, int is_dir, uint64_t size, uint64_t mtime)
{
    int i;
    for (i = 0; i < *n; i++) if (_wcsicmp(items[i].cFileName, name) == 0) return;
    if (*n >= max) return;
    memset(&items[*n], 0, sizeof items[*n]);
    items[*n].dwFileAttributes = is_dir ? FILE_ATTRIBUTE_DIRECTORY : (FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY);
    items[*n].nFileSizeHigh = (DWORD)(size >> 32);
    items[*n].nFileSizeLow = (DWORD)size;
    items[*n].ftLastWriteTime.dwLowDateTime = (DWORD)mtime;
    items[*n].ftLastWriteTime.dwHighDateTime = (DWORD)(mtime >> 32);
    wcsncpy(items[*n].cFileName, name, MAX_PATH - 1);
    items[*n].cFileName[MAX_PATH - 1] = 0;
    (*n)++;
}

/* merged find: physical entries of the loader dir + archive entries under the root. */
static HANDLE vfs_find_first(const wchar_t *pattern_in, WIN32_FIND_DATAW *out)
{
    wchar_t full[1024], dir[1024], pat[260], rel_dir[1024];
    size_t sl, l;
    WIN32_FIND_DATAW *items;
    int n = 0, i;
    HANDLE h;
    if (!g_active || !pattern_in || !out) return INVALID_HANDLE_VALUE;
    if (!full_path(pattern_in, full, 1024)) return INVALID_HANDLE_VALUE;
    l = wcslen(full);
    sl = l;
    while (sl > 0 && full[sl - 1] != L'\\') sl--;
    if (sl == 0) return INVALID_HANDLE_VALUE;
    wcsncpy(dir, full, sl);
    dir[sl] = 0;
    strip_trail(dir);
    if (wcslen(full + sl) >= 260) return INVALID_HANDLE_VALUE;
    wcscpy(pat, full + sl);
    if (!rel_of(dir, rel_dir, 1024)) return INVALID_HANDLE_VALUE;
    if (!is_dir_rel(rel_dir)) return INVALID_HANDLE_VALUE;
    items = (WIN32_FIND_DATAW *)calloc(VFS_MAX_FIND_ITEMS, sizeof *items);
    if (!items) return INVALID_HANDLE_VALUE;
    /* physical loader files */
    {
        WIN32_FIND_DATAW fd;
        HANDLE rh = pFindFirstFileW(full, &fd);
        if (rh != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L".."))
                    add_item(items, &n, VFS_MAX_FIND_ITEMS, fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                             ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
            } while (FindNextFileW_real(rh, &fd));
            pFindClose(rh);
        }
    }
    /* archive entries */
    {
        wchar_t prefix[1024];
        size_t pref_len;
        if (*rel_dir) { wcscpy(prefix, rel_dir); wcscat(prefix, L"\\"); }
        else prefix[0] = 0;
        pref_len = wcslen(prefix);
        EnterCriticalSection(&g_cs);
        for (i = 0; i < g_n; i++) {
            arc_entry *e = &g_entries[i];
            const wchar_t *rest;
            if (pref_len && !starts_i(e->lower, prefix, pref_len)) continue;
            rest = e->lower + pref_len;
            if (!*rest) continue;
            {
                const wchar_t *bs = wcschr(rest, L'\\');
                if (bs) {
                    wchar_t dname[260];
                    size_t dl = (size_t)(bs - rest);
                    if (dl >= 260) continue;
                    wmemcpy(dname, rest, dl);
                    dname[dl] = 0;
                    if (wild_match(pat, dname)) add_item(items, &n, VFS_MAX_FIND_ITEMS, dname, 1, 0, 0);
                } else if (wild_match(pat, rest)) {
                    const wchar_t *base = wcsrchr(e->path, L'\\');
                    add_item(items, &n, VFS_MAX_FIND_ITEMS, base ? base + 1 : e->path, 0, e->size, e->mtime);
                }
            }
        }
        LeaveCriticalSection(&g_cs);
    }
    if (n == 0) { free(items); SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    for (i = 0; i < VFS_MAX_FINDS && g_finds[i].used; i++) {}
    if (i == VFS_MAX_FINDS) { free(items); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return INVALID_HANDLE_VALUE; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { free(items); return INVALID_HANDLE_VALUE; }
    *out = items[0];
    EnterCriticalSection(&g_cs);
    g_finds[i].used = 1;
    g_finds[i].h = h;
    g_finds[i].items = items;
    g_finds[i].n = n;
    g_finds[i].idx = 0;
    LeaveCriticalSection(&g_cs);
    return h;
}

static BOOL find_next(HANDLE h, WIN32_FIND_DATAW *out)
{
    vfind *f;
    int idx;
    if (!g_active) return FALSE;
    EnterCriticalSection(&g_cs);
    f = find_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return FALSE; }
    idx = ++f->idx;
    if (idx >= f->n) { LeaveCriticalSection(&g_cs); SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    *out = f->items[idx];
    LeaveCriticalSection(&g_cs);
    return TRUE;
}

static BOOL find_close(HANDLE h)
{
    vfind *f;
    if (!g_active) return FALSE;
    EnterCriticalSection(&g_cs);
    f = find_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return FALSE; }
    pCloseHandle(h);
    free(f->items);
    f->used = 0;
    f->items = NULL;
    LeaveCriticalSection(&g_cs);
    return TRUE;
}

/* ---- hooked Win32 file API ---- */

static int create_writes(DWORD access, DWORD disp)
{
    return (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) != 0 ||
           disp == CREATE_ALWAYS || disp == CREATE_NEW || disp == TRUNCATE_EXISTING;
}

static HANDLE open_path_w(const wchar_t *p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    wchar_t full[1024], rel[1024];
    int write = create_writes(a, d);
    if (g_active && rel_of_any(p, full, 1024, rel, 1024) == 1) {
        if (write) {
            wchar_t mapped[1024];
            if (map_write_path(full, mapped, 1024)) return pCreateFileW(mapped, a, s, sa, d, f, t);
        } else if ((d == OPEN_EXISTING || d == OPEN_ALWAYS) && !phys_file_exists(full)) {
            if (*rel) {
                HANDLE vh;
                if (vfs_open_full(full, rel, &vh)) return vh;
            }
        }
    }
    return pCreateFileW(p, a, s, sa, d, f, t);
}

static HANDLE WINAPI my_CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    if (!g_active || !p) return CreateFileW(p, a, s, sa, d, f, t);
    return open_path_w(p, a, s, sa, d, f, t);
}
static HANDLE WINAPI my_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    wchar_t w[1024];
    if (!g_active || !p || !MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return pCreateFileA(p, a, s, sa, d, f, t);
    return open_path_w(w, a, s, sa, d, f, t);
}
static BOOL WINAPI my_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)
{
    if (is_handle(h)) {
        DWORD g = 0;
        BOOL ok = vfs_read(h, buf, n, &g) ? TRUE : FALSE;
        if (got) *got = g;
        return ok;
    }
    return ReadFile(h, buf, n, got, ov);
}
static DWORD WINAPI my_SetFilePointer(HANDLE h, LONG dist, PLONG high, DWORD method)
{
    if (is_handle(h)) {
        int64_t d = (int64_t)dist, np = 0;
        if (high) d |= ((int64_t)*high << 32);
        if (!vfs_seek(h, d, method, &np)) return INVALID_SET_FILE_POINTER;
        if (high) *high = (LONG)((uint64_t)np >> 32);
        return (DWORD)((uint64_t)np & 0xFFFFFFFFu);
    }
    return SetFilePointer(h, dist, high, method);
}
static BOOL WINAPI my_SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER np, DWORD method)
{
    if (is_handle(h)) {
        int64_t r = 0;
        if (!vfs_seek(h, dist.QuadPart, method, &r)) return FALSE;
        if (np) np->QuadPart = r;
        return TRUE;
    }
    return SetFilePointerEx(h, dist, np, method);
}
static DWORD WINAPI my_GetFileSize(HANDLE h, LPDWORD high)
{
    if (is_handle(h)) {
        uint64_t sz = 0;
        if (!vfs_size(h, &sz)) return INVALID_FILE_SIZE;
        if (high) *high = (DWORD)(sz >> 32);
        return (DWORD)(sz & 0xFFFFFFFFu);
    }
    return GetFileSize(h, high);
}
static BOOL WINAPI my_GetFileSizeEx(HANDLE h, PLARGE_INTEGER sz)
{
    if (is_handle(h)) {
        uint64_t s = 0;
        if (!vfs_size(h, &s)) return FALSE;
        sz->QuadPart = (LONGLONG)s;
        return TRUE;
    }
    return GetFileSizeEx(h, sz);
}
static BOOL WINAPI my_GetFileInformationByHandle(HANDLE h, LPBY_HANDLE_FILE_INFORMATION info)
{
    if (is_handle(h)) return vfs_info(h, info) ? TRUE : FALSE;
    return GetFileInformationByHandle(h, info);
}
static BOOL WINAPI my_CloseHandle(HANDLE h)
{
    if (vfs_close(h)) return TRUE;
    return CloseHandle(h);
}
static HANDLE WINAPI my_CreateFileMappingA(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD prot, DWORD hi, DWORD lo, LPCSTR name)
{
    if (is_handle(f)) {
        HANDLE m = NULL;
        if (vfs_create_map(f, &m)) return m;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return CreateFileMappingA(f, sa, prot, hi, lo, name);
}
static HANDLE WINAPI my_CreateFileMappingW(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD prot, DWORD hi, DWORD lo, LPCWSTR name)
{
    if (is_handle(f)) {
        HANDLE m = NULL;
        if (vfs_create_map(f, &m)) return m;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return CreateFileMappingW(f, sa, prot, hi, lo, name);
}
static LPVOID WINAPI my_MapViewOfFile(HANDLE hMap, DWORD access, DWORD hi, DWORD lo, SIZE_T n)
{
    if (is_map(hMap)) {
        uint64_t off = ((uint64_t)hi << 32) | lo;
        void *p = NULL;
        if (vfs_map_view(hMap, off, n, &p)) return p;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return MapViewOfFile(hMap, access, hi, lo, n);
}
static LPVOID WINAPI my_MapViewOfFileEx(HANDLE hMap, DWORD access, DWORD hi, DWORD lo, SIZE_T n, LPVOID base)
{
    if (is_map(hMap)) {
        uint64_t off = ((uint64_t)hi << 32) | lo;
        void *p = NULL;
        if (vfs_map_view(hMap, off, n, &p)) return p;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return MapViewOfFileEx(hMap, access, hi, lo, n, base);
}
static BOOL WINAPI my_UnmapViewOfFile(LPCVOID p)
{
    if (vfs_unmap((void *)p)) return TRUE;
    return UnmapViewOfFile(p);
}
static DWORD WINAPI my_GetFileAttributesW(LPCWSTR p)
{
    wchar_t full[1024], rel[1024];
    if (g_active && rel_of_any(p, full, 1024, rel, 1024) == 1 && !phys_exists(full)) {
        DWORD a; uint64_t sz; FILETIME ft;
        if (attr_archive(full, &a, &sz, &ft)) return a;
    }
    return GetFileAttributesW(p);
}
static DWORD WINAPI my_GetFileAttributesA(LPCSTR p)
{
    wchar_t w[1024];
    if (g_active && p && MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return my_GetFileAttributesW(w);
    return GetFileAttributesA(p);
}
static BOOL ex_w(const wchar_t *p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    wchar_t full[1024], rel[1024];
    if (g_active && rel_of_any(p, full, 1024, rel, 1024) == 1 && !phys_exists(full) && l == GetFileExInfoStandard) {
        DWORD a; uint64_t sz; FILETIME ft;
        if (attr_archive(full, &a, &sz, &ft)) {
            WIN32_FILE_ATTRIBUTE_DATA *d = (WIN32_FILE_ATTRIBUTE_DATA *)i;
            memset(d, 0, sizeof *d);
            d->dwFileAttributes = a;
            d->ftLastWriteTime = ft;
            d->nFileSizeHigh = (DWORD)(sz >> 32);
            d->nFileSizeLow = (DWORD)sz;
            return TRUE;
        }
    }
    return GetFileAttributesExW(p, l, i);
}
static BOOL WINAPI my_GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    return ex_w(p, l, i);
}
static BOOL WINAPI my_GetFileAttributesExA(LPCSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    wchar_t w[1024];
    if (g_active && p && MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return ex_w(w, l, i);
    return GetFileAttributesExA(p, l, i);
}

static void conv_find(const WIN32_FIND_DATAW *w, WIN32_FIND_DATAA *a)
{
    memset(a, 0, sizeof *a);
    a->dwFileAttributes = w->dwFileAttributes;
    a->ftCreationTime = w->ftCreationTime;
    a->ftLastAccessTime = w->ftLastAccessTime;
    a->ftLastWriteTime = w->ftLastWriteTime;
    a->nFileSizeHigh = w->nFileSizeHigh;
    a->nFileSizeLow = w->nFileSizeLow;
    WideCharToMultiByte(CP_ACP, 0, w->cFileName, -1, a->cFileName, MAX_PATH, NULL, NULL);
    WideCharToMultiByte(CP_ACP, 0, w->cAlternateFileName, -1, a->cAlternateFileName, 14, NULL, NULL);
}

static HANDLE WINAPI my_FindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW d)
{
    HANDLE h = vfs_find_first(p, d);
    if (h != INVALID_HANDLE_VALUE) return h;
    return FindFirstFileW(p, d);
}
static HANDLE WINAPI my_FindFirstFileA(LPCSTR p, LPWIN32_FIND_DATAA d)
{
    wchar_t w[1024];
    WIN32_FIND_DATAW wd;
    if (g_active && p && MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) {
        HANDLE h = vfs_find_first(w, &wd);
        if (h != INVALID_HANDLE_VALUE) { conv_find(&wd, d); return h; }
    }
    return FindFirstFileA(p, d);
}
static HANDLE WINAPI my_FindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS s, LPVOID f, DWORD fl)
{
    if (g_active) {
        WIN32_FIND_DATAW wd;
        HANDLE h = vfs_find_first(p, &wd);
        if (h != INVALID_HANDLE_VALUE) {
            if (d && (l == FindExInfoStandard || l == FindExInfoBasic)) memcpy(d, &wd, sizeof wd);
            return h;
        }
    }
    return FindFirstFileExW(p, l, d, s, f, fl);
}
static HANDLE WINAPI my_FindFirstFileExA(LPCSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS s, LPVOID f, DWORD fl)
{
    wchar_t w[1024];
    if (g_active && p && MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) {
        WIN32_FIND_DATAW wd;
        HANDLE h = vfs_find_first(w, &wd);
        if (h != INVALID_HANDLE_VALUE) {
            if (d && l == FindExInfoStandard) conv_find(&wd, (LPWIN32_FIND_DATAA)d);
            return h;
        }
    }
    return FindFirstFileExA(p, l, d, s, f, fl);
}
static BOOL WINAPI my_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW d)
{
    if (is_find(h)) return find_next(h, d);
    return FindNextFileW(h, d);
}
static BOOL WINAPI my_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA d)
{
    if (is_find(h)) {
        WIN32_FIND_DATAW wd;
        if (!find_next(h, &wd)) return FALSE;
        conv_find(&wd, d);
        return TRUE;
    }
    return FindNextFileA(h, d);
}
static BOOL WINAPI my_FindClose(HANDLE h)
{
    if (find_close(h)) return TRUE;
    return FindClose(h);
}
static BOOL WINAPI my_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa)
{
    wchar_t full[1024], rel[1024];
    if (g_active && rel_of_any(p, full, 1024, rel, 1024) == 1) {
        if (!*rel) { SetLastError(ERROR_ALREADY_EXISTS); return FALSE; }
        if (phys_exists(full)) { SetLastError(ERROR_ALREADY_EXISTS); return FALSE; }
        {
            wchar_t mapped[1024];
            if (map_write_path(full, mapped, 1024)) return CreateDirectoryW(mapped, sa);
        }
    }
    return CreateDirectoryW(p, sa);
}
static BOOL WINAPI my_CreateDirectoryA(LPCSTR p, LPSECURITY_ATTRIBUTES sa)
{
    wchar_t w[1024];
    if (g_active && p && MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return my_CreateDirectoryW(w, sa);
    return CreateDirectoryA(p, sa);
}

/* ---- hook installation ---- */

static const struct { const char *dll; const char *name; void *repl; } g_hooks[] = {
    { "KERNEL32.dll", "CreateFileW", (void *)my_CreateFileW },
    { "KERNEL32.dll", "CreateFileA", (void *)my_CreateFileA },
    { "KERNEL32.dll", "ReadFile", (void *)my_ReadFile },
    { "KERNEL32.dll", "SetFilePointer", (void *)my_SetFilePointer },
    { "KERNEL32.dll", "SetFilePointerEx", (void *)my_SetFilePointerEx },
    { "KERNEL32.dll", "GetFileSize", (void *)my_GetFileSize },
    { "KERNEL32.dll", "GetFileSizeEx", (void *)my_GetFileSizeEx },
    { "KERNEL32.dll", "GetFileInformationByHandle", (void *)my_GetFileInformationByHandle },
    { "KERNEL32.dll", "CloseHandle", (void *)my_CloseHandle },
    { "KERNEL32.dll", "CreateFileMappingA", (void *)my_CreateFileMappingA },
    { "KERNEL32.dll", "CreateFileMappingW", (void *)my_CreateFileMappingW },
    { "KERNEL32.dll", "MapViewOfFile", (void *)my_MapViewOfFile },
    { "KERNEL32.dll", "MapViewOfFileEx", (void *)my_MapViewOfFileEx },
    { "KERNEL32.dll", "UnmapViewOfFile", (void *)my_UnmapViewOfFile },
    { "KERNEL32.dll", "GetFileAttributesA", (void *)my_GetFileAttributesA },
    { "KERNEL32.dll", "GetFileAttributesW", (void *)my_GetFileAttributesW },
    { "KERNEL32.dll", "GetFileAttributesExA", (void *)my_GetFileAttributesExA },
    { "KERNEL32.dll", "GetFileAttributesExW", (void *)my_GetFileAttributesExW },
    { "KERNEL32.dll", "FindFirstFileA", (void *)my_FindFirstFileA },
    { "KERNEL32.dll", "FindFirstFileW", (void *)my_FindFirstFileW },
    { "KERNEL32.dll", "FindFirstFileExA", (void *)my_FindFirstFileExA },
    { "KERNEL32.dll", "FindFirstFileExW", (void *)my_FindFirstFileExW },
    { "KERNEL32.dll", "FindNextFileA", (void *)my_FindNextFileA },
    { "KERNEL32.dll", "FindNextFileW", (void *)my_FindNextFileW },
    { "KERNEL32.dll", "FindClose", (void *)my_FindClose },
    { "KERNEL32.dll", "CreateDirectoryA", (void *)my_CreateDirectoryA },
    { "KERNEL32.dll", "CreateDirectoryW", (void *)my_CreateDirectoryW }
};

/* The hook bodies call the real kernel32 functions through their normal imports; we must not call
 * FindNextFileW on a handle that is ours. Used by vfs_find_first for the physical listing only. */
static BOOL WINAPI FindNextFileW_real(HANDLE h, LPWIN32_FIND_DATAW d)
{
    return FindNextFileW(h, d);
}

void vfs_hook_module(HMODULE m)
{
    size_t i;
    int n = 0;
    if (!g_active || !m) return;
    for (i = 0; i < sizeof g_hooks / sizeof g_hooks[0]; i++) {
        if (iat_patch(m, g_hooks[i].dll, g_hooks[i].name, g_hooks[i].repl)) n++;
    }
    if (n) {
        char name[MAX_PATH];
        if (GetModuleFileNameA(m, name, sizeof name)) {
            char *s = strrchr(name, '\\');
            dr_log("vfs: %d file-API hooks in %s", n, s ? s + 1 : name);
        }
    }
}

void vfs_init(void)
{
    HMODULE crt;
    vfs_parse();
    if (!g_active) return;
    crt = GetModuleHandleA("MSVCR71.dll");
    if (crt) vfs_hook_module(crt);
    else dr_log("vfs: MSVCR71.dll not loaded, its imports not hooked");
    g_logged_init = TRUE;
}

void vfs_shutdown(void)
{
    if (g_active && g_logged_init)
        dr_log("vfs: %ld virtual opens, %ld archive misses", g_opens, g_misses);
}
