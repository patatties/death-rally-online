/* What the two updaters share (see updcore.h): HTTPS download, GitHub's release JSON, SHA-256, a small inflate
 * and zip reader, and the check that our SDL.dll is ours and of the expected version. */
#include "updcore.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>

static void log_none(const char *fmt, ...) { (void)fmt; }
void (*upd_log)(const char *fmt, ...) = log_none;
BOOL upd_allow_http;
const WCHAR *upd_agent = L"death-rally-online-updater";

int upd_version_cmp(const char *a, const char *b)   /* "1.2.3", a leading 'v' is ignored */
{
    if (*a == 'v') a++;
    if (*b == 'v') b++;
    for (int i = 0; i < 3; i++) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

BOOL upd_version_ok(const char *v)   /* digits and dots only: it goes into a file name */
{
    if (!*v || strlen(v) > 20) return FALSE;
    for (; *v; v++) if (!(*v >= '0' && *v <= '9') && *v != '.') return FALSE;
    return TRUE;
}

/* GET a URL (https; http only in tests); returns a malloc'ed body with a 0 after it, or NULL */
BYTE *upd_http_get(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max) { return upd_http_get_p(url8, size, timeout_ms, max, NULL); }

/* with `progress`: called with bytes so far and the total (0 when the server gives no length) */
BYTE *upd_http_get_p(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max, void (*progress)(DWORD done, DWORD total))
{
    WCHAR url[2048], host[256], path[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url8, -1, url, 2048)) return NULL;
    URL_COMPONENTSW uc = { sizeof uc };
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return NULL;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !upd_allow_http) return NULL;
    if (uc.dwExtraInfoLength && uc.lpszExtraInfo) wcsncat(path, uc.lpszExtraInfo, 2047 - wcslen(path));
    BYTE *body = NULL;
    DWORD len = 0, cap = 0;
    BOOL ok = FALSE;
    HINTERNET s = WinHttpOpen(upd_agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!s) s = WinHttpOpen(upd_agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);   /* before Windows 8.1 */
    if (!s) return NULL;
    WinHttpSetTimeouts(s, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0), r = NULL;
    if (c) r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    DWORD status = 0, sl = sizeof status;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, NULL, 0, 0, 0) &&
        WinHttpReceiveResponse(r, NULL) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &sl, NULL) && status == 200) {
        ok = TRUE;
        DWORD total = 0, tl = sizeof total;
        if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &total, &tl, NULL)) total = 0;
        if (progress) progress(0, total);
        for (;;) {
            DWORD avail = 0, got = 0;
            if (!WinHttpQueryDataAvailable(r, &avail)) { ok = FALSE; break; }
            if (!avail) break;
            if (len + avail > max) { ok = FALSE; break; }
            if (len + avail + 1 > cap) {
                cap = (len + avail + 1) * 2;
                BYTE *nb = realloc(body, cap);
                if (!nb) { ok = FALSE; break; }
                body = nb;
            }
            if (!WinHttpReadData(r, body + len, avail, &got) || !got) { ok = FALSE; break; }
            len += got;
            if (progress) progress(len, total);
        }
    } else if (status) upd_log("update: %s answered HTTP %lu", url8, status);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok || !body) { free(body); return NULL; }
    body[len] = 0;
    *size = len;
    return body;
}

/* "key": "value" in a JSON text, the first one in [from, end); FALSE when absent or not a string */
BOOL upd_json_str(const char *from, const char *end, const char *key, char *out, size_t n)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p || (end && p >= end)) return FALSE;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != ':') return FALSE;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != '"') return FALSE;
    size_t k = 0;
    while (*p && *p != '"' && *p != '\\' && k + 1 < n) out[k++] = *p++;
    out[k] = 0;
    return *p == '"';
}

BOOL upd_sha256(const BYTE *data, DWORD len, BYTE out[32])
{
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
    BOOL ok = FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return FALSE;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0) {
        ok = BCryptHashData(h, (PUCHAR)data, len, 0) == 0 && BCryptFinishHash(h, out, 32, 0) == 0;
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static DWORD crc32(const BYTE *p, DWORD n)
{
    static DWORD table[256];
    if (!table[1])
        for (DWORD i = 0; i < 256; i++) {
            DWORD c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    DWORD c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---------------------------------------------------------------- inflate (RFC 1951, after zlib's puff.c) */

typedef struct {
    const BYTE *in; DWORD in_len, in_pos;
    BYTE *out; DWORD out_len, out_pos;
    DWORD bitbuf; int bitcnt;
    int err;
} Inf;
typedef struct { short count[16], symbol[288]; } Huff;

static int inf_bits(Inf *s, int need)
{
    DWORD v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) { s->err = 1; return 0; }
        v |= (DWORD)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int inf_decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= inf_bits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static int inf_build(Huff *h, const short *length, int n)   /* 0: ok (incomplete codes allowed) */
{
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return -1; }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h->count[len];
    for (int i = 0; i < n; i++) if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
    return 0;
}

static int inf_codes(Inf *s, const Huff *lit, const Huff *dist)
{
    static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    for (;;) {
        int sym = inf_decode(s, lit);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) {
            if (s->out_pos >= s->out_len) return -1;
            s->out[s->out_pos++] = (BYTE)sym;
        } else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = lbase[sym] + inf_bits(s, lext[sym]);
            int ds = inf_decode(s, dist);
            if (ds < 0 || ds >= 30 || s->err) return -1;
            DWORD d = (DWORD)(dbase[ds] + inf_bits(s, dext[ds]));
            if (s->err || d > s->out_pos || s->out_pos + len > s->out_len) return -1;
            for (; len; len--, s->out_pos++) s->out[s->out_pos] = s->out[s->out_pos - d];
        }
    }
}

static BOOL inflate_raw(const BYTE *in, DWORD in_len, BYTE *out, DWORD out_len)
{
    Inf s = { in, in_len, 0, out, out_len, 0, 0, 0, 0 };
    static const BYTE order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    Huff lit, dist;
    short len[320];
    int last;
    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (s.err) return FALSE;
        if (type == 0) {                                   /* stored */
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.in_pos + 4 > s.in_len) return FALSE;
            DWORD n = s.in[s.in_pos] | s.in[s.in_pos + 1] << 8;
            if ((n ^ (s.in[s.in_pos + 2] | s.in[s.in_pos + 3] << 8)) != 0xFFFF) return FALSE;
            s.in_pos += 4;
            if (s.in_pos + n > s.in_len || s.out_pos + n > s.out_len) return FALSE;
            memcpy(s.out + s.out_pos, s.in + s.in_pos, n);
            s.in_pos += n; s.out_pos += n;
            continue;
        }
        if (type == 1) {                                   /* fixed codes */
            int i = 0;
            for (; i < 144; i++) len[i] = 8;
            for (; i < 256; i++) len[i] = 9;
            for (; i < 280; i++) len[i] = 7;
            for (; i < 288; i++) len[i] = 8;
            inf_build(&lit, len, 288);
            for (i = 0; i < 30; i++) len[i] = 5;
            inf_build(&dist, len, 30);
        } else if (type == 2) {                            /* dynamic codes */
            int nlen = inf_bits(&s, 5) + 257, ndist = inf_bits(&s, 5) + 1, ncode = inf_bits(&s, 4) + 4;
            if (s.err || nlen > 286 || ndist > 30) return FALSE;
            memset(len, 0, sizeof len);
            for (int i = 0; i < ncode; i++) len[order[i]] = (short)inf_bits(&s, 3);
            if (s.err || inf_build(&lit, len, 19)) return FALSE;
            int i = 0;
            while (i < nlen + ndist) {
                int sym = inf_decode(&s, &lit);
                if (sym < 0 || s.err) return FALSE;
                if (sym < 16) { len[i++] = (short)sym; continue; }
                short v = 0;
                int rep;
                if (sym == 16) { if (!i) return FALSE; v = len[i - 1]; rep = 3 + inf_bits(&s, 2); }
                else if (sym == 17) rep = 3 + inf_bits(&s, 3);
                else rep = 11 + inf_bits(&s, 7);
                if (s.err || i + rep > nlen + ndist) return FALSE;
                while (rep--) len[i++] = v;
            }
            if (!len[256] || inf_build(&lit, len, nlen) || inf_build(&dist, len + nlen, ndist)) return FALSE;
        } else return FALSE;
        if (inf_codes(&s, &lit, &dist)) return FALSE;
    } while (!last);
    return s.out_pos == s.out_len;
}

/* ---------------------------------------------------------------- zip */


static DWORD rd16(const BYTE *p) { return p[0] | p[1] << 8; }
static DWORD rd32(const BYTE *p) { return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24; }

/* files of the release that may replace ours: plain names in the game folder, never Rockstar's files,
 * dgVoodoo or the player's settings */
static BOOL name_allowed(const char *n)
{
    static const char *deny[] = { "ddraw.dll", "d3dimm.dll", "3dfx.dll", "d3dpoly.dll", "dmaglide.dll", "dmavideo.dll",
                                  "polygon.dll", "binkw32.dll", "d3ddll.dll", "mss32.dll", "readme.txt", "license.txt" };
    if (!*n || strpbrk(n, "/\\:") || strstr(n, "..") || n[0] == '.') return FALSE;
    for (size_t i = 0; i < sizeof deny / sizeof *deny; i++) if (!_stricmp(n, deny[i])) return FALSE;
    if (!_stricmp(n, "LICENSE")) return TRUE;
    const char *ext = strrchr(n, '.');
    return ext && (!_stricmp(ext, ".dll") || !_stricmp(ext, ".ps1") || !_stricmp(ext, ".cmd") || !_stricmp(ext, ".txt") || !_stricmp(ext, ".md"));
}

int upd_zip_read(const BYTE *z, DWORD n, ZFile *files)   /* allowed entries, CRC-checked; -1 on a bad zip */
{
    if (n < 22) return -1;
    DWORD e = n - 22;
    for (DWORD stop = n > 65557 ? n - 65557 : 0; e > stop && rd32(z + e) != 0x06054b50; e--) ;
    if (rd32(z + e) != 0x06054b50) return -1;
    DWORD count = rd16(z + e + 10), cd = rd32(z + e + 16);
    int nf = 0;
    for (DWORD i = 0; i < count; i++) {
        if (cd + 46 > n || rd32(z + cd) != 0x02014b50) return -1;
        const BYTE *h = z + cd;
        DWORD flags = rd16(h + 8), method = rd16(h + 10), crc = rd32(h + 16), csize = rd32(h + 20), usize = rd32(h + 24);
        DWORD nlen = rd16(h + 28), xlen = rd16(h + 30), clen = rd16(h + 32), loc = rd32(h + 42);
        if (cd + 46 + nlen > n) return -1;
        char name[64];
        BOOL fits = nlen < sizeof name;
        if (fits) { memcpy(name, h + 46, nlen); name[nlen] = 0; }
        cd += 46 + nlen + xlen + clen;
        if (!fits || !name_allowed(name)) continue;
        if ((flags & 1) || (method != 0 && method != 8) || usize > MAX_ZIP || nf >= MAX_FILES) return -1;
        if (loc + 30 > n || rd32(z + loc) != 0x04034b50) return -1;
        DWORD data = loc + 30 + rd16(z + loc + 26) + rd16(z + loc + 28);
        if (data > n || csize > n - data) return -1;
        BYTE *out = malloc(usize ? usize : 1);
        if (!out) return -1;
        BOOL ok = method == 0 ? (csize == usize && (memcpy(out, z + data, usize), TRUE)) : inflate_raw(z + data, csize, out, usize);
        if (!ok || crc32(out, usize) != crc) { free(out); upd_log("update: %s in the zip is damaged", name); return -1; }
        lstrcpynA(files[nf].name, name, sizeof files[nf].name);
        files[nf].data = out;
        files[nf].size = usize;
        nf++;
    }
    return nf;
}

/* our 32-bit DLL of exactly this version */
BOOL upd_dll_bytes_ok(const BYTE *p, DWORD size, const char *version)
{
    if (size < 4096 || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = rd32(p + 0x3C);
    if (pe > size - 24 || rd32(p + pe) != 0x00004550 || rd16(p + pe + 4) != 0x14C || !(rd16(p + pe + 22) & 0x2000)) return FALSE;
    char marker[64];
    int ml = snprintf(marker, sizeof marker, "DRONLINE-VERSION=%s", version) + 1;   /* with its 0 */
    for (DWORD i = 0; i + ml <= size; i++)
        if (p[i] == 'D' && !memcmp(p + i, marker, ml)) return TRUE;
    return FALSE;
}

BOOL upd_dll_ok(const ZFile *f, const char *version) { return upd_dll_bytes_ok(f->data, f->size, version); }

/* our 32-bit launcher stub of exactly this version (a PE executable, not a DLL, with the version marker compiled in) */
BOOL upd_stub_bytes_ok(const BYTE *p, DWORD size, const char *version)
{
    if (size < 4096 || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = rd32(p + 0x3C);
    if (pe > size - 24 || rd32(p + pe) != 0x00004550 || rd16(p + pe + 4) != 0x14C) return FALSE;
    WORD chars = (WORD)rd16(p + pe + 22);
    if (!(chars & 0x0002) || (chars & 0x2000)) return FALSE;          /* executable, not a DLL */
    DWORD optsz = rd16(p + pe + 20);
    if (optsz < 2 || pe + 24 + optsz > size || rd16(p + pe + 24) != 0x10b) return FALSE;   /* PE32 */
    char marker[96];
    int ml = snprintf(marker, sizeof marker, "DRONLINE-STUB-VERSION=%s", version) + 1;
    for (DWORD i = 0; i + (DWORD)ml <= size; i++)
        if (p[i] == 'D' && !memcmp(p + i, marker, ml)) return TRUE;
    return FALSE;
}

/* SHA-256 line of `name` in a checksums.txt ("<64 hex>  <name>") */
BOOL upd_checksum_lookup(const char *text, const char *name, char out[65])
{
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        const char *ls = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        const char *le = p;
        if (le - ls < 64) continue;
        BOOL hex = TRUE;
        for (int i = 0; i < 64 && hex; i++) {
            char c = ls[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) hex = FALSE;
        }
        if (!hex) continue;
        const char *q = ls + 64;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        if (q < le && *q == '*') q++;
        const char *fe = le;
        while (fe > q && (fe[-1] == ' ' || fe[-1] == '\t')) fe--;
        size_t nl = strlen(name);
        if ((size_t)(fe - q) == nl && !_strnicmp(q, name, nl)) {
            for (int i = 0; i < 64; i++) out[i] = (char)(ls[i] >= 'A' && ls[i] <= 'F' ? ls[i] + 32 : ls[i]);
            out[64] = 0;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL json_true(const char *from, const char *end, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p || (end && p >= end)) return FALSE;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != ':') return FALSE;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return !strncmp(p, "true", 4);
}

static const char *base_name(const char *url)
{
    const char *s = strrchr(url, '/');
    return s ? s + 1 : url;
}

/* next top-level object of a JSON array starting at/after p; sets [os, oe) to the object, returns after it */
static const char *json_array_next_obj(const char *p, const char *end, const char **os, const char **oe)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
    if (p >= end || *p != '{') return NULL;
    *os = p;
    int depth = 0, str = 0;
    for (const char *q = p; q < end; q++) {
        char c = *q;
        if (str) {
            if (c == '\\' && q + 1 < end) q++;
            else if (c == '"') str = 0;
        } else if (c == '"') str = 1;
        else if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') {
            depth--;
            if (depth == 0) { *oe = q + 1; return q + 1; }
        }
    }
    return NULL;
}

/* ---------------------------------------------------------------- the whole check */

int upd_fetch(const char *api, const char *current, char version[32], ZFile files[MAX_FILES], int *nf,
              ZFile *stub, DWORD api_timeout_ms, BOOL (*found_cb)(const char *version), void (*progress)(DWORD done, DWORD total))
{
    *nf = 0;
    version[0] = 0;
    if (stub) { stub->name[0] = 0; stub->data = NULL; stub->size = 0; }
    DWORD n = 0;
    char *json = (char *)upd_http_get(api, &n, api_timeout_ms, 4u << 20);
    if (!json) { upd_log("update: no answer from %s (offline?)", api); return UPD_OFFLINE; }

    /* every release in the answer: from its "tag_name" to the next one (GitHub puts "draft", "prerelease"
     * and "assets" after "tag_name"); the newest non-draft, non-prerelease version above `current` with our
     * zip wins */
    char url[1024] = "", digest[96] = "", best_tag[32] = "", sumurl[1024] = "", sumdigest[96] = "";
    char stuburl[1024] = "", stubdigest[96] = "";
    for (const char *t = strstr(json, "\"tag_name\""); t; ) {
        const char *next = strstr(t + 1, "\"tag_name\"");
        char tag[32] = "", v[32];
        upd_json_str(t, next, "tag_name", tag, sizeof tag);
        lstrcpynA(v, tag[0] == 'v' ? tag + 1 : tag, sizeof v);
        BOOL skip = json_true(t, next, "draft") || json_true(t, next, "prerelease");
        if (!skip && upd_version_ok(v) && upd_version_cmp(v, current) > 0 && (!version[0] || upd_version_cmp(v, version) > 0)) {
            char zipname[64], stubname[64], zu[1024] = "", zd[96] = "", su[1024] = "", sd[96] = "", cu[1024] = "", cd[96] = "";
            snprintf(zipname, sizeof zipname, "death-rally-online-%s.zip", v);
            snprintf(stubname, sizeof stubname, "death-rally-repack-stub-%s.exe", v);
            /* every asset object of this release (field order does not matter) */
            const char *assets = strstr(t, "\"assets\"");
            if (assets && next && assets >= next) assets = NULL;
            if (assets) {
                const char *arr = strchr(assets, '[');
                if (arr && next && arr >= next) arr = NULL;
                if (arr) {
                    const char *aend = next ? next : json + strlen(json);
                    const char *os, *oe, *q = arr + 1;
                    while ((q = json_array_next_obj(q, aend, &os, &oe))) {
                        char nm[128] = "", u[1024] = "", d[96] = "";
                        upd_json_str(os, oe, "name", nm, sizeof nm);
                        BOOL gotu = upd_json_str(os, oe, "browser_download_url", u, sizeof u);
                        upd_json_str(os, oe, "digest", d, sizeof d);
                        if (gotu && nm[0]) {
                            if (!_stricmp(nm, zipname)) { lstrcpynA(zu, u, sizeof zu); lstrcpynA(zd, d, sizeof zd); }
                            else if (!_stricmp(nm, stubname)) { lstrcpynA(su, u, sizeof su); lstrcpynA(sd, d, sizeof sd); }
                            else if (!_stricmp(nm, "checksums.txt")) { lstrcpynA(cu, u, sizeof cu); lstrcpynA(cd, d, sizeof cd); }
                        }
                    }
                }
            }
            if (zu[0]) {
                lstrcpynA(version, v, 32);
                lstrcpynA(url, zu, sizeof url);
                lstrcpynA(digest, zd, sizeof digest);
                lstrcpynA(best_tag, tag, sizeof best_tag);
                lstrcpynA(sumurl, cu, sizeof sumurl);
                lstrcpynA(sumdigest, cd, sizeof sumdigest);
                lstrcpynA(stuburl, su, sizeof stuburl);
                lstrcpynA(stubdigest, sd, sizeof stubdigest);
            }
        }
        t = next;
    }
    free(json);
    if (!version[0]) { upd_log("update: up to date (%s)", current); return UPD_CURRENT; }
    if (!upd_allow_http) {
        size_t pl = strlen(UPD_DOWNLOAD_PREFIX);
        const char *urls[] = { url, sumurl, stuburl };
        for (int i = 0; i < 3; i++)
            if (urls[i][0] && strncmp(urls[i], UPD_DOWNLOAD_PREFIX, pl)) {
                upd_log("update: unexpected download address %s", urls[i]);
                return UPD_FAILED;
            }
    }
    if (found_cb && !found_cb(version)) { upd_log("update: %s -> %s (%s) found", current, version, best_tag); return UPD_FOUND; }
    upd_log("update: %s -> %s (%s), downloading %s", current, version, best_tag, url);

    char *sums = NULL;
    DWORD sumn = 0;
    if (sumurl[0]) {
        BYTE *sb = upd_http_get(sumurl, &sumn, 15000, 1u << 20);
        if (sb) {
            if (!_strnicmp(sumdigest, "sha256:", 7)) {
                BYTE h[32]; char hex[65];
                BOOL okh = upd_sha256(sb, sumn, h);
                if (okh) for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
                if (!okh || _stricmp(hex, sumdigest + 7)) {
                    upd_log("update: checksums.txt does not match its digest, not installed");
                    free(sb);
                    return UPD_FAILED;
                }
            }
            sums = (char *)sb;
        } else upd_log("update: checksums.txt could not be downloaded, using the asset digest");
    }

    BYTE *zip = upd_http_get_p(url, &n, 30000, MAX_ZIP, progress);
    if (!zip) { upd_log("update: download failed"); free(sums); return UPD_FAILED; }
    BYTE h[32]; char hex[65], expect[65];
    if (!upd_sha256(zip, n, h)) { upd_log("update: SHA-256 failed"); free(zip); free(sums); return UPD_FAILED; }
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
    BOOL have_sum = sums && upd_checksum_lookup(sums, base_name(url), expect);
    BOOL have_dig = !_strnicmp(digest, "sha256:", 7);
    if (!have_sum && !have_dig) {
        upd_log("update: %s has no SHA-256 in checksums.txt and no asset digest, not installed", base_name(url));
        free(zip); free(sums); return UPD_FAILED;
    }
    if (have_sum && _stricmp(hex, expect)) {
        upd_log("update: %s has SHA-256 %s, checksums.txt says %s, not installed", base_name(url), hex, expect);
        free(zip); free(sums); return UPD_FAILED;
    }
    if (have_dig && _stricmp(hex, digest + 7)) {
        upd_log("update: %s has SHA-256 %s, GitHub's digest says %s, not installed", base_name(url), hex, digest + 7);
        free(zip); free(sums); return UPD_FAILED;
    }
    upd_log("update: SHA-256 of %s matches %s", base_name(url), have_sum && have_dig ? "checksums.txt and GitHub's digest" : have_sum ? "checksums.txt" : "GitHub's digest");

    if (stub && stuburl[0]) {
        DWORD sn = 0;
        BYTE *sdata = upd_http_get(stuburl, &sn, 30000, MAX_STUB);
        if (!sdata) { upd_log("update: download of %s failed", base_name(stuburl)); free(zip); free(sums); return UPD_FAILED; }
        BYTE sh[32]; char shex[65], sexpect[65];
        if (!upd_sha256(sdata, sn, sh)) { upd_log("update: SHA-256 failed"); free(sdata); free(zip); free(sums); return UPD_FAILED; }
        for (int i = 0; i < 32; i++) snprintf(shex + i * 2, 3, "%02x", sh[i]);
        BOOL ssum = sums && upd_checksum_lookup(sums, base_name(stuburl), sexpect);
        BOOL sdig = !_strnicmp(stubdigest, "sha256:", 7);
        if (!ssum && !sdig) {
            upd_log("update: %s has no SHA-256 in checksums.txt and no asset digest, not installed", base_name(stuburl));
            free(sdata); free(zip); free(sums); return UPD_FAILED;
        }
        if ((ssum && _stricmp(shex, sexpect)) || (sdig && _stricmp(shex, stubdigest + 7))) {
            upd_log("update: SHA-256 of %s does not match, not installed", base_name(stuburl));
            free(sdata); free(zip); free(sums); return UPD_FAILED;
        }
        if (!upd_stub_bytes_ok(sdata, sn, version)) {
            upd_log("update: %s is not our 32-bit launcher stub of version %s, not installed", base_name(stuburl), version);
            free(sdata); free(zip); free(sums); return UPD_FAILED;
        }
        upd_log("update: SHA-256 and PE check of %s ok", base_name(stuburl));
        lstrcpynA(stub->name, "launcher.exe", sizeof stub->name);
        stub->data = sdata;
        stub->size = sn;
    }
    free(sums);

    int k = upd_zip_read(zip, n, files);
    free(zip);
    if (k < 0) { upd_log("update: the download is not a usable zip, not installed"); if (stub) { free(stub->data); stub->data = NULL; stub->size = 0; } return UPD_FAILED; }
    BOOL dll = FALSE;
    for (int i = 0; i < k; i++) if (!_stricmp(files[i].name, "SDL.dll")) dll = upd_dll_ok(&files[i], version);
    if (!dll) {
        upd_log("update: the zip has no SDL.dll of version %s, not installed", version);
        for (int i = 0; i < k; i++) free(files[i].data);
        if (stub) { free(stub->data); stub->data = NULL; stub->size = 0; }
        return UPD_FAILED;
    }
    *nf = k;
    return UPD_GOT;
}

/* ---------------------------------------------------------------- the one-file DeathRally.exe's cache */

static BOOL write_whole(const char *path, const BYTE *data, DWORD n)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data, n, &w, NULL) && w == n && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileA(path);
    return ok;
}

BOOL upd_cache_store(const char *root, const char *version, const ZFile *files, int nf, const ZFile *stub)
{
    char tmp[MAX_PATH], dst[MAX_PATH], p[MAX_PATH];
    CreateDirectoryA(root, NULL);
    snprintf(dst, sizeof dst, "%s\\%s", root, version);
    if (upd_cache_version_ok(root, version)) return TRUE;          /* another start got it already */
    snprintf(tmp, sizeof tmp, "%s\\%s.%lu.tmp", root, version, GetCurrentProcessId());
    CreateDirectoryA(tmp, NULL);
    BOOL ok = TRUE;
    for (int i = 0; i < nf && ok; i++) {
        if (_stricmp(files[i].name, "SDL.dll") && _stricmp(files[i].name, "steam_api.dll")) continue;
        snprintf(p, sizeof p, "%s\\%s", tmp, files[i].name);
        ok = write_whole(p, files[i].data, files[i].size);
    }
    if (ok && stub && stub->data) {
        snprintf(p, sizeof p, "%s\\launcher.exe", tmp);
        ok = write_whole(p, stub->data, stub->size);
    }
    if (ok) {
        /* a damaged folder of that version (no usable SDL.dll) makes way */
        snprintf(p, sizeof p, "%s\\SDL.dll", dst); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\steam_api.dll", dst); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\launcher.exe", dst); DeleteFileA(p);
        RemoveDirectoryA(dst);
        ok = MoveFileExA(tmp, dst, 0);
    }
    if (!ok) {
        upd_log("update: cannot store version %s in %s (error %lu)", version, root, GetLastError());
        snprintf(p, sizeof p, "%s\\SDL.dll", tmp); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\steam_api.dll", tmp); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\launcher.exe", tmp); DeleteFileA(p);
        RemoveDirectoryA(tmp);
        return upd_cache_version_ok(root, version);
    }
    upd_log("update: version %s stored in %s", version, dst);
    return TRUE;
}

BOOL upd_cache_version_ok(const char *root, const char *version)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s\\SDL.dll", root, version);
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD size = GetFileSize(h, NULL), got = 0;
    BOOL ok = FALSE;
    if (size != INVALID_FILE_SIZE && size <= MAX_ZIP) {
        BYTE *b = malloc(size ? size : 1);
        ok = b && ReadFile(h, b, size, &got, NULL) && got == size && upd_dll_bytes_ok(b, size, version);
        free(b);
    }
    CloseHandle(h);
    return ok;
}

BOOL upd_cache_best(const char *root, const char *current, char version[32])
{
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", root);
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(pat, &fd);
    version[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !upd_version_ok(fd.cFileName)) continue;
        if (upd_version_cmp(fd.cFileName, current) <= 0) continue;
        if (version[0] && upd_version_cmp(fd.cFileName, version) <= 0) continue;
        if (upd_cache_version_ok(root, fd.cFileName)) lstrcpynA(version, fd.cFileName, 32);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    return version[0] != 0;
}
