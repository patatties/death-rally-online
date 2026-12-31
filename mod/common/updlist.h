/* updatelist.h (C++) for our launchers and DLLs in C: the signed update list first, GitHub second. The same file in every game that has it. */
#ifndef UPDLIST_H
#define UPDLIST_H
#include <windows.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*ul_log_fn)(const char *fmt, ...);
typedef void (*ul_progress_fn)(DWORD done, DWORD total);            /* total 0: not known */
typedef BOOL (*ul_put_fn)(void *ctx, const void *data, DWORD size);  /* FALSE stops */

/* A new look. dir: our own folder for the last list (made when needed). patient: no game waits for it (--update-only). */
void ul_start(const char *dir, ul_log_fn log, BOOL patient);
/* From here on a long download that the player sees, from a server that did answer: a hiccup or a slow line may cost more. */
void ul_patient(void);
/* The newest release (all: every release) as GitHub's API gives it: from the list, else from github_api. malloc'ed, a 0 behind it; NULL: no answer. */
char *ul_feed(const char *github_api, BOOL all, DWORD *size);
/* A file by its address at GitHub: from next to the list, else from GitHub. malloc'ed, a 0 behind it; NULL: failed. */
BYTE *ul_get(const char *url, DWORD *size, DWORD max, ul_progress_fn progress);
/* One plain GET, within the time one start may wait. range: NULL or "bytes=1-9" (then only 206 counts); whole: that file's size. */
BOOL ul_http(const char *url, const char *range, ul_put_fn put, void *ctx, DWORD *status, unsigned long long *whole);
/* The addresses of a file of GitHub for a caller that reads it in parts: first next to the list ("": not on it), second at GitHub. */
void ul_places(const char *url, char *list, char *github, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
