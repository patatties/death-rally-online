/* log.c - the log of Death Rally Online (dr-online.log), for every module of our SDL.dll.
 *
 *   dr_log(fmt, ...)   a normal line: what happened (start, settings, network sessions, updates, errors)
 *   dr_dbg(fmt, ...)   a debug line, only at log_level=debug: the verbose traces (packets, Steam callbacks,
 *                      update steps, the scaler's per-frame timing); cheap to call when off (DR_DEBUG_ON first
 *                      where building the arguments costs something)
 *
 * settings.ini (the pre-launcher's Logging tab writes them; prelaunch.c):
 *   log_level   off | normal (default) | debug          (DR_LOG_LEVEL=off|normal|debug overrides it)
 *   log_folder  the folder dr-online.log is written to; empty: the profile (Documents\My Games\Death Rally)
 *   log_copy_to a folder the logs are copied to every 2 s while the game runs (and at exit), into a subfolder
 *               named after the PC (<log_copy_to>\<COMPUTERNAME>\), e.g. a OneDrive folder to collect the logs
 *               of several PCs in one place; empty: no copying
 * Lines carry the time (hh:mm:ss.mmm), the first line the date. Each start moves the last log to
 * dr-online-prev.log; a log that grows past 16 MB (debug on a long session) is moved there as well and
 * started again, so two files of at most 16 MB are kept.
 *
 * Lines written before the settings are read (the start of DllMain) wait in memory and go into the file once it
 * is opened (log_open). Test runs (DR_TEST=1) keep their log in the test profile and copy nothing, whatever the
 * settings say, unless DR_TEST_LOGFOLDER=1 (the test of this feature, mod\test\prelaunch-test.ps1).
 */
#include "dronline.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

#define LOG_NAME "dr-online.log"
#define LOG_PREV "dr-online-prev.log"
#define LOG_CAP  (16u << 20)

int g_log_level = LOG_NORMAL;
BOOL g_log_append;
static FILE *g_logf;
static CRITICAL_SECTION g_log_cs;
static BOOL g_cs_ready;
static char g_log_path[MAX_PATH], g_log_dir[MAX_PATH];
static unsigned g_log_size;
static char g_early[16384]; static size_t g_early_n;   /* lines before log_open */
static BOOL g_opened;                                   /* log_open ran (with level off the file stays closed) */

static char g_copy_dir[MAX_PATH];                       /* <log_copy_to>\<COMPUTERNAME>, "" = no copying */
static HANDLE g_copy_stop, g_copy_thread;

void log_init(void)
{
    InitializeCriticalSection(&g_log_cs);
    g_cs_ready = TRUE;
}

static void lock(void) { if (g_cs_ready) EnterCriticalSection(&g_log_cs); }
static void unlock(void) { if (g_cs_ready) LeaveCriticalSection(&g_log_cs); }

static void rotate(const char *dir)                     /* dr-online.log -> dr-online-prev.log */
{
    char cur[MAX_PATH], prev[MAX_PATH];
    snprintf(cur, sizeof cur, "%s\\" LOG_NAME, dir);
    snprintf(prev, sizeof prev, "%s\\" LOG_PREV, dir);
    if (GetFileAttributesA(cur) != INVALID_FILE_ATTRIBUTES) MoveFileExA(cur, prev, MOVEFILE_REPLACE_EXISTING);
}

static void vline(BOOL dbg, const char *fmt, va_list ap)
{
    SYSTEMTIME t; GetLocalTime(&t);
    char line[2048];
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d.%03d %s", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, dbg ? "[dbg] " : "");
    int m = vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
    n = m < 0 ? n : (n + m > (int)sizeof line - 3 ? (int)sizeof line - 3 : n + m);
    line[n++] = '\n'; line[n] = 0;
    lock();
    if (!g_opened) {
        if (g_early_n + n < sizeof g_early) { memcpy(g_early + g_early_n, line, n); g_early_n += n; }
    } else if (g_logf) {
        if (g_log_size + n > LOG_CAP) {                 /* the cap: this file becomes the previous one */
            fputs("(log continues in a new file: size limit)\n", g_logf);
            fclose(g_logf);
            rotate(g_log_dir);
            g_logf = fopen(g_log_path, "w");
            g_log_size = 0;
            if (g_logf) fprintf(g_logf, "(continued from " LOG_PREV ")\n");
        }
        if (g_logf) { fputs(line, g_logf); fflush(g_logf); g_log_size += n; }
    }
    unlock();
}

void dr_log(const char *fmt, ...)
{
    if (g_opened && !g_logf) return;
    va_list ap; va_start(ap, fmt); vline(FALSE, fmt, ap); va_end(ap);
}

void dr_dbg(const char *fmt, ...)
{
    if (g_log_level < LOG_DEBUG || (g_opened && !g_logf)) return;
    va_list ap; va_start(ap, fmt); vline(TRUE, fmt, ap); va_end(ap);
}

int log_level_of(const char *v)
{
    if (!v) return -1;
    if (!_stricmp(v, "off") || !strcmp(v, "0")) return LOG_OFF;
    if (!_stricmp(v, "normal") || !strcmp(v, "1") || !_stricmp(v, "on")) return LOG_NORMAL;
    if (!_stricmp(v, "debug") || !strcmp(v, "2") || !_stricmp(v, "detailed") || !_stricmp(v, "verbose")) return LOG_DEBUG;
    return -1;
}

static BOOL test_logs_fixed(void) { return g_test && !env_is("DR_TEST_LOGFOLDER", "1"); }

/* the folder the log goes to: log_folder when it can be written, else the profile */
static void log_dir_wanted(char out[MAX_PATH])
{
    snprintf(out, MAX_PATH, "%s", g_profile);
    if (test_logs_fixed()) return;
    char want[MAX_PATH]; snprintf(want, sizeof want, "%s", setting("log_folder", ""));
    size_t n = strlen(want);
    while (n > 3 && (want[n - 1] == '\\' || want[n - 1] == '/')) want[--n] = 0;
    if (!n) return;
    char probe[MAX_PATH + 16]; snprintf(probe, sizeof probe, "%s\\x", want); dr_mkdirs(probe);
    snprintf(probe, sizeof probe, "%s\\dronline-write-test.tmp", want);
    HANDLE f = CreateFileA(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (f == INVALID_HANDLE_VALUE) { dr_log("log: the log folder %s cannot be written (error %lu), the log stays in the profile", want, GetLastError()); return; }
    CloseHandle(f);
    snprintf(out, MAX_PATH, "%s", want);
}

static void read_level(void)
{
    char env[16] = "";
    int lv = GetEnvironmentVariableA("DR_LOG_LEVEL", env, sizeof env) ? log_level_of(env) : -1;
    if (lv < 0) lv = log_level_of(setting("log_level", "normal"));
    g_log_level = lv < 0 ? LOG_NORMAL : lv;
}

static void write_header(void)
{
    SYSTEMTIME t; GetLocalTime(&t);
    char comp[MAX_COMPUTERNAME_LENGTH + 1] = "?"; DWORD cl = sizeof comp; GetComputerNameA(comp, &cl);
    static const char *names[] = { "off", "normal", "debug" };
    fprintf(g_logf, "Death Rally Online %s log, %04d-%02d-%02d %02d:%02d:%02d, PC %s, log level %s\n", DR_VERSION,
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, comp, names[g_log_level]);
}

/* after the settings are read (DllMain): opens the log where log_folder says, writes what waited in memory */
void log_open(void)
{
    read_level();
    lock();
    log_dir_wanted(g_log_dir);
    snprintf(g_log_path, sizeof g_log_path, "%s\\" LOG_NAME, g_log_dir);
    if (g_log_level > LOG_OFF) {
        if (!g_log_append) rotate(g_log_dir);           /* --update-only adds its lines to the last game's log */
        g_logf = fopen(g_log_path, g_log_append ? "a" : "w");
        g_log_size = 0;
        if (g_logf && g_log_append) { fseek(g_logf, 0, SEEK_END); g_log_size = (unsigned)ftell(g_logf); }
        if (g_logf) {
            if (!g_log_append) write_header();
            fwrite(g_early, 1, g_early_n, g_logf); fflush(g_logf);
            g_log_size += (unsigned)g_early_n;
        }
    }
    g_early_n = 0;
    g_opened = TRUE;
    unlock();
}

/* src to dst, reading with every share flag (src may be open for writing elsewhere) */
static BOOL copy_file_shared(const char *src, const char *dst)
{
    HANDLE in = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) return FALSE;
    HANDLE out = CreateFileA(dst, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ok = out != INVALID_HANDLE_VALUE;
    static char buf[65536]; DWORD got, put;
    while (ok && ReadFile(in, buf, sizeof buf, &got, NULL) && got) ok = WriteFile(out, buf, got, &put, NULL) && put == got;
    CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) DeleteFileA(dst);
    return ok;
}

/* the settings may have changed (the pre-launcher): level, folder (the log so far moves along) and copying */
void log_apply(void)
{
    int old_level = g_log_level;
    read_level();
    char dir[MAX_PATH]; log_dir_wanted(dir);
    lock();
    if (g_log_level == LOG_OFF) {
        if (g_logf) { fputs("(log level off)\n", g_logf); fclose(g_logf); g_logf = NULL; }
    } else if (!g_logf || _stricmp(dir, g_log_dir)) {
        char from[MAX_PATH]; snprintf(from, sizeof from, "%s", g_log_path);
        BOOL had = g_logf != NULL;
        if (g_logf) { fprintf(g_logf, "(log continues in %s\\" LOG_NAME ")\n", dir); fclose(g_logf); g_logf = NULL; }
        snprintf(g_log_dir, sizeof g_log_dir, "%s", dir);
        snprintf(g_log_path, sizeof g_log_path, "%s\\" LOG_NAME, dir);
        if (had && _stricmp(from, g_log_path)) {
            rotate(g_log_dir);
            /* the lines so far move along; a file something else holds open (a sync client, a virus scanner)
             * cannot be moved: then they are copied, and the old file goes when it can */
            BOOL moved = FALSE;
            for (int k = 0; k < 5 && !moved; k++) {
                moved = MoveFileExA(from, g_log_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
                if (!moved) Sleep(20);
            }
            if (!moved && copy_file_shared(from, g_log_path)) moved = TRUE, DeleteFileA(from);
            if (moved) g_logf = fopen(g_log_path, "a");
        } else if (had) g_logf = fopen(g_log_path, "a");
        if (!g_logf) {
            rotate(g_log_dir);
            g_logf = fopen(g_log_path, "w");
            if (g_logf) write_header();
        }
        if (g_logf) { fseek(g_logf, 0, SEEK_END); g_log_size = (unsigned)ftell(g_logf); }
    } else if (old_level != g_log_level) fprintf(g_logf, "(log level now %s)\n", g_log_level == LOG_DEBUG ? "debug" : "normal");
    unlock();
    if (g_logf) dr_log("log: %s, level %s", g_log_path, g_log_level == LOG_DEBUG ? "debug" : "normal");
    log_copy_start();
}

const char *log_path(void) { return g_log_path; }
const char *log_dir(void) { return g_log_dir; }

/* ---------------------------------------------------------------- copying the logs (log_copy_to) */

typedef struct { uint64_t size; FILETIME t; } seen_t;
static seen_t g_seen[8];

static void copy_one(const char *src, const char *leaf, int slot)
{
    char dst[MAX_PATH]; snprintf(dst, sizeof dst, "%s\\%s", g_copy_dir, leaf);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(src, GetFileExInfoStandard, &a)) return;
    uint64_t sz = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    seen_t *s = &g_seen[slot];
    if (s->size == sz && !CompareFileTime(&s->t, &a.ftLastWriteTime) && GetFileAttributesA(dst) != INVALID_FILE_ATTRIBUTES) return;
    /* the log is open for writing: read it with every share flag, write a .part and rename (never half a file) */
    HANDLE in = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) return;
    char tmp[MAX_PATH + 8]; snprintf(tmp, sizeof tmp, "%s.part", dst);
    HANDLE out = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ok = out != INVALID_HANDLE_VALUE;
    static char buf[65536]; DWORD got, put;
    while (ok && ReadFile(in, buf, sizeof buf, &got, NULL) && got) ok = WriteFile(out, buf, got, &put, NULL) && put == got;
    CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (ok) ok = MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING);
    if (!ok) { DeleteFileA(tmp); return; }
    s->size = sz; s->t = a.ftLastWriteTime;
}

static void copy_all(void)
{
    if (!g_copy_dir[0]) return;
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\" LOG_NAME, g_log_dir); copy_one(p, LOG_NAME, 0);
    snprintf(p, sizeof p, "%s\\" LOG_PREV, g_log_dir); copy_one(p, LOG_PREV, 1);
    snprintf(p, sizeof p, "%s\\settings.ini", g_profile); copy_one(p, "settings.ini", 2);
    snprintf(p, sizeof p, "%s\\update\\update.log", g_profile); copy_one(p, "update.log", 3);   /* DeathRally.exe's updater */
}

static DWORD WINAPI copy_thread(void *arg)
{
    (void)arg;
    do copy_all(); while (WaitForSingleObject(g_copy_stop, 2000) == WAIT_TIMEOUT);
    return 0;
}

/* <dir>\<COMPUTERNAME>, created; FALSE when it cannot be written */
BOOL log_copy_dir(const char *dir, char out[MAX_PATH])
{
    out[0] = 0;
    if (!dir || !dir[0]) return FALSE;
    char comp[MAX_COMPUTERNAME_LENGTH + 1] = "pc"; DWORD cl = sizeof comp; GetComputerNameA(comp, &cl);
    size_t n = strlen(dir);
    snprintf(out, MAX_PATH, "%s%s%s", dir, (n && (dir[n - 1] == '\\' || dir[n - 1] == '/')) ? "" : "\\", comp);
    char probe[MAX_PATH + 32]; snprintf(probe, sizeof probe, "%s\\x", out); dr_mkdirs(probe);
    snprintf(probe, sizeof probe, "%s\\dronline-write-test.tmp", out);
    HANDLE f = CreateFileA(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    CloseHandle(f);
    return TRUE;
}

void log_copy_start(void)
{
    if (g_copy_thread) {                                     /* settings changed: start over */
        SetEvent(g_copy_stop); WaitForSingleObject(g_copy_thread, 5000);
        CloseHandle(g_copy_thread); CloseHandle(g_copy_stop); g_copy_thread = NULL;
    }
    g_copy_dir[0] = 0;
    const char *to = setting("log_copy_to", "");
    if (!to[0]) return;
    if (test_logs_fixed()) { dr_log("log: not copying the logs (test run)"); return; }
    char d[MAX_PATH];
    if (!log_copy_dir(to, d)) { dr_log("log: cannot write %s, the logs are not copied", d[0] ? d : to); return; }
    snprintf(g_copy_dir, sizeof g_copy_dir, "%s", d);
    memset(g_seen, 0, sizeof g_seen);
    dr_log("log: copied to %s every 2 s", g_copy_dir);
    g_copy_stop = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_copy_thread = g_copy_stop ? CreateThread(NULL, 0, copy_thread, NULL, 0, NULL) : NULL;
}

/* DLL_PROCESS_DETACH: the last lines and the last copy. Other threads are gone at process exit (one may have
 * died holding the lock: then no lock, the file is ours alone by now). */
void log_close(BOOL process_exit)
{
    BOOL locked = g_cs_ready && TryEnterCriticalSection(&g_log_cs);
    if (g_logf) { fputs("(end)\n", g_logf); fclose(g_logf); g_logf = NULL; }
    if (locked) LeaveCriticalSection(&g_log_cs);
    if (!process_exit && g_copy_thread) { SetEvent(g_copy_stop); WaitForSingleObject(g_copy_thread, 5000); }
    copy_all();
}
