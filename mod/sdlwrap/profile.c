/* profile.c - everything dr.exe writes goes to the profile folder (Documents\My Games\Death Rally).
 *
 * dr.exe opens its files with msvcr71's fopen, always with a bare name relative to the game folder: the data
 * (*.BPA, *.HAF, read only), dr.cfg (settings, keys, hall of fame) and DR.SG0..DR.SG7 (saved games). Our fopen:
 *   - a write (mode with w, a or +): the file in the profile folder;
 *   - a read: the profile's file when it has one, else the game folder's (so an existing dr.cfg or save in a
 *     Steam folder still loads once; the next write puts it in the profile).
 * The game folder is never written to, so the one-file build is stateless and a Steam folder stays clean.
 */
#include "dronline.h"
#include <stdio.h>
#include <string.h>

typedef FILE *(__cdecl *fopen_fn)(const char *, const char *);
static fopen_fn real_fopen;

static BOOL is_data(const char *base)
{
    const char *dot = strrchr(base, '.');
    return dot && (!_stricmp(dot, ".bpa") || !_stricmp(dot, ".haf") || !_stricmp(dot, ".bmp"));
}

static FILE *__cdecl my_fopen(const char *name, const char *mode)
{
    if (!name || !mode) return real_fopen(name, mode);
    const char *base = name;
    for (const char *s = name; *s; s++) if (*s == '\\' || *s == '/' || *s == ':') base = s + 1;
    BOOL write = strpbrk(mode, "wa+") != NULL;
    if (is_data(base) && !write) return real_fopen(name, mode);
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s", g_profile, base);
    FILE *f;
    if (write) {
        f = real_fopen(p, mode);
        dr_log("fopen %s \"%s\" -> %s%s", name, mode, p, f ? "" : " (failed)");
        return f;
    }
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) {
        f = real_fopen(p, mode);
        dr_log("fopen %s \"%s\" -> %s%s", name, mode, p, f ? "" : " (failed)");
        return f;
    }
    f = real_fopen(name, mode);
    dr_log("fopen %s \"%s\" -> game folder%s", name, mode, f ? "" : " (not there)");
    return f;
}

void profile_hook(void)
{
    real_fopen = (fopen_fn)iat_patch(GetModuleHandleA(NULL), "MSVCR71.dll", "fopen", (void *)my_fopen);
    if (!real_fopen) dr_log("profile: dr.exe's fopen not found, files go to the game folder");
}
