/* See updlist.h. */
#include "updatelist.h"
#include "updlist.h"

static std::wstring g_dir;
static void none(const char *, ...) {}
static ul_log_fn g_say = none;

static std::wstring wide(const char *s, UINT cp)
{
    int n = MultiByteToWideChar(cp, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n : 1, 0);
    if (n > 0) MultiByteToWideChar(cp, 0, s, -1, &w[0], n);
    w.resize(wcslen(w.c_str()));
    return w;
}
static char *copy(const std::string &s, DWORD *size)
{
    char *p = (char *)malloc(s.size() + 1);
    if (!p) return nullptr;
    memcpy(p, s.data(), s.size()); p[s.size()] = 0;
    *size = (DWORD)s.size();
    return p;
}

void ul_start(const char *dir, ul_log_fn log, BOOL patient)
{
    g_dir = wide(dir, CP_ACP);
    g_say = log ? log : none;
    updatelist::Again(patient != 0);
}

void ul_patient(void) { updatelist::Patient(); }

char *ul_feed(const char *github_api, BOOL all, DWORD *size)
{
    const std::wstring api = wide(github_api, CP_UTF8);
    const updatelist::GetFn get = updatelist::Getter();
    std::string body;
    *size = 0;
    if (!updatelist::Feed(g_dir, all != 0, "", get, g_say, [&](std::string &b) { return get(api, 8u << 20, b); }, body)) return nullptr;
    return copy(body, size);
}

BYTE *ul_get(const char *url, DWORD *size, DWORD max, ul_progress_fn progress)
{
    updatelist::ProgressFn p;
    if (progress) { progress(0, 0); p = [progress](uint64_t done, uint64_t total) { progress((DWORD)done, (DWORD)total); }; }
    std::string body;
    *size = 0;
    if (!updatelist::Get(wide(url, CP_UTF8), max, updatelist::Getter(nullptr, p), g_say, body)) return nullptr;
    return (BYTE *)copy(body, size);
}

BOOL ul_http(const char *url, const char *range, ul_put_fn put, void *ctx, DWORD *status, unsigned long long *whole)
{
    updatelist::Answer a;
    const std::wstring head = range ? L"Accept: application/octet-stream\r\nRange: " + wide(range, CP_UTF8) + L"\r\n"
                                    : std::wstring(L"Accept: application/vnd.github+json, application/octet-stream\r\n");
    const bool ok = updatelist::Http(wide(url, CP_UTF8), head, [&](const char *p, size_t n, const updatelist::Answer &) { return put(ctx, p, (DWORD)n) != 0; }, &a);
    if (status) *status = a.status;
    if (whole) *whole = a.whole;
    return ok;
}

void ul_places(const char *url, char *list, char *github, size_t cap)
{
    const std::wstring u = wide(url, CP_UTF8), at[2] = { updatelist::Place(u), updatelist::AtGitHub(u) };   /* ASCII */
    char *out[2] = { list, github };
    for (int i = 0; i < 2; i++) {
        std::string s;
        for (wchar_t c : at[i]) s += (char)c;
        snprintf(out[i], cap, "%s", s.c_str());
    }
}
