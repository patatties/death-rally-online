/* updcore.c: what the two updaters share (taken from the GTA2 Online project, same author). mod/sdlwrap/update.c
 * (in our SDL.dll) updates the mod installed in a player's own Death Rally folder; mod/launcher/launcher.c updates
 * the one-file DeathRally.exe (its SDL.dll, from a cache in Documents\My Games\Death Rally\update). Both take
 * death-rally-online-<version>.zip from a release of the public repo patatties/death-rally-online and check it
 * the same way. */
#ifndef DR_UPDCORE_H
#define DR_UPDCORE_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>

#define UPD_REPO_API "https://api.github.com/repos/patatties/death-rally-online/releases"
#define UPD_DOWNLOAD_PREFIX "https://github.com/patatties/death-rally-online/releases/download/"
#define MAX_ZIP (32u << 20)
#define MAX_STUB (8u << 20)
#define MAX_FILES 16

typedef struct { char name[64]; BYTE *data; DWORD size; } ZFile;

extern void (*upd_log)(const char *fmt, ...);   /* set by the program (gl_log in the DLL) */
extern BOOL upd_allow_http;                      /* tests: a local http server instead of GitHub */
extern const WCHAR *upd_agent;                   /* User-Agent */

int upd_version_cmp(const char *a, const char *b);   /* "1.2.3", a leading 'v' is ignored */
BOOL upd_version_ok(const char *v);                    /* digits and dots only */
BYTE *upd_http_get(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max);
BYTE *upd_http_get_p(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max, void (*progress)(DWORD done, DWORD total));
BOOL upd_json_str(const char *from, const char *end, const char *key, char *out, size_t n);
BOOL upd_sha256(const BYTE *data, DWORD len, BYTE out[32]);
int upd_zip_read(const BYTE *z, DWORD n, ZFile *files);
BOOL upd_dll_ok(const ZFile *f, const char *version);
BOOL upd_dll_bytes_ok(const BYTE *p, DWORD size, const char *version);
BOOL upd_stub_bytes_ok(const BYTE *p, DWORD size, const char *version);
BOOL upd_checksum_lookup(const char *text, const char *name, char out[65]);

/* Results of upd_fetch */
enum { UPD_FAILED = -1, UPD_CURRENT = 0, UPD_GOT = 1, UPD_OFFLINE = -2, UPD_FOUND = 2 };

/* Asks `api` (one release object, or a list of them) for the newest non-draft, non-prerelease release above
 * `current` that has a death-rally-online-<version>.zip, downloads it (when `found` is given, it is called first
 * with the version, e.g. to show a window; FALSE from it: only look, UPD_FOUND with `version`), `progress`
 * follows the download. The SHA-256 must match checksums.txt in the same release and/or GitHub's asset digest
 * (at least one is required). Every zip entry's CRC and the marker in its SDL.dll are checked too. An optional
 * death-rally-repack-stub-<version>.exe asset is downloaded, checked the same way and validated as our 32-bit PE
 * stub of that version; `stub` then holds its bytes (.data, free it; name is "launcher.exe"), else .data is NULL.
 * UPD_GOT: `files` (*nf of them, free each .data), `stub` and `version` hold the release. */
int upd_fetch(const char *api, const char *current, char version[32], ZFile files[MAX_FILES], int *nf,
              ZFile *stub, DWORD api_timeout_ms, BOOL (*found)(const char *version), void (*progress)(DWORD done, DWORD total));

/* The one-file DeathRally.exe keeps downloaded versions in <root>\<version>\ (SDL.dll; steam_api.dll later),
 * root = %USERPROFILE%\Documents\My Games\Death Rally\update. store: written to a temporary folder, then renamed (never half there).
 * best: the newest stored version above `current` whose SDL.dll carries its version's marker. */
BOOL upd_cache_store(const char *root, const char *version, const ZFile *files, int nf, const ZFile *stub);
BOOL upd_cache_version_ok(const char *root, const char *version);
BOOL upd_cache_best(const char *root, const char *current, char version[32]);
#endif
