/* prelaunch.c - the Death Rally Online settings window, shown before the game starts (like Zero Hour Online's
 * pre-launcher and GTA2 Manager in Peter's other projects).
 *
 * Where: in our SDL.dll, at dr.exe's first SDL_Init (sdl.c -> main.c late_init), before the game opens its own
 * window. So one window serves both ways the game is started: the one-file DeathRally.exe (its launcher starts
 * dr.exe with our SDL.dll) and the mod installed into the Steam game (Steam starts dr.exe directly; there is no
 * exe of ours to put a launcher in). It updates itself with the mod (it is in SDL.dll), and the hooks that read
 * settings.ini run after it (late_init), so whatever is chosen here counts for this start.
 *
 * Tabs: GAME (display mode, scaling, look for updates at start), MULTIPLAYER (Multiplayer Race on/off, LAN
 * port, Steam app id), LOGGING (log level off/normal/debug, log folder, a folder the logs are copied to; log.c).
 * Everything is a key of settings.ini in the profile; Play writes only the keys that were changed here (in
 * place, comments and the rest of the file stay as they are). The scaling list comes from scale.c itself
 * (mod\build.ps1 reads mode_names and the default from it into scalemodes.h).
 *
 * Skipped (the settings still apply): "Show this window at every start" off (settings.ini launcher=off), the
 * command line has -nolauncher or +connect_lobby (a Steam invite starts straight away); shown anyway when Shift
 * is held at start or with -launcher. Test runs (DR_TEST=1) never show it, except DR_PRELAUNCH_SHOT=<file.bmp>:
 * the window is drawn off-screen without taking the focus, each tab saved as a picture (<file>.bmp,
 * <file>-multiplayer.bmp, <file>-logging.bmp), then answered with DR_PRELAUNCH_SHOT_ACTION (play or quit).
 * DR_PRELAUNCH_SET="key=value;..." (shot runs only) sets controls first, as a player would.
 *
 * The header shows the game's own main menu picture when there is one: the first time the main menu is drawn
 * it is saved to <profile>\launcher-art.bmp (from the player's own game; Remedy's art is never in our files).
 */
#include "dronline.h"
#include "scalemodes.h"
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- settings */

enum { K_DISPLAY, K_SCALING, K_UPDATE, K_MULTI, K_PORT, K_APPID, K_LEVEL, K_FOLDER, K_COPY, K_LAUNCHER, K_N };
static const char *const KEYS[K_N] = { "display", "scaling", "update", "multiplayer", "lan_port", "steam_appid",
                                       "log_level", "log_folder", "log_copy_to", "launcher" };
static const char *const DEFS[K_N] = { "borderless", SCALE_MODE_DEFAULT, "on", "on", "20480", "480",
                                       "normal", "", "", "on" };
static const char *const SCALE_NAMES[] = { SCALE_MODE_NAMES };
#define N_SCALE ((int)(sizeof SCALE_NAMES / sizeof SCALE_NAMES[0]))
static const char *const DISPLAY_VAL[3] = { "borderless", "fullscreen", "window" };
static const char *const LEVEL_VAL[3] = { "off", "normal", "debug" };

static char g_val[K_N][MAX_PATH], g_start[K_N][MAX_PATH];

static BOOL is_off(const char *v) { return !_stricmp(v, "off") || !strcmp(v, "0") || !_stricmp(v, "no") || !_stricmp(v, "false"); }

static void pl_load(void)
{
    for (int i = 0; i < K_N; i++) snprintf(g_val[i], MAX_PATH, "%s", setting(KEYS[i], DEFS[i]));
    /* the same words the modules use, so "unchanged" compares right */
    int lv = log_level_of(g_val[K_LEVEL]); snprintf(g_val[K_LEVEL], MAX_PATH, "%s", LEVEL_VAL[lv < 0 ? 1 : lv]);
    for (int k = 0; k < 3; k++) {
        int i = (int[]){ K_UPDATE, K_MULTI, K_LAUNCHER }[k];
        snprintf(g_val[i], MAX_PATH, "%s", is_off(g_val[i]) ? "off" : "on");
    }
    memcpy(g_start, g_val, sizeof g_val);
}

/* key=value in the text of settings.ini: the last active line of that key gets the value, or a line is added */
static void ini_put(char *buf, size_t cap, const char *key, const char *val)
{
    size_t kl = strlen(key);
    char *hit = NULL, *hit_end = NULL;
    for (char *l = buf; *l; ) {
        char *e = strchr(l, '\n'); char *next = e ? e + 1 : l + strlen(l);
        char *v = l; while (*v == ' ' || *v == '\t') v++;
        if (!_strnicmp(v, key, kl)) {
            char *q = v + kl; while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') { hit = l; hit_end = e ? (e > l && e[-1] == '\r' ? e - 1 : e) : next; }
        }
        l = next;
    }
    char line[MAX_PATH + 64]; snprintf(line, sizeof line, "%s=%s", key, val);
    size_t n = strlen(buf), ln = strlen(line);
    if (hit) {
        size_t old = (size_t)(hit_end - hit);
        if (n - old + ln + 1 > cap) return;
        memmove(hit + ln, hit_end, n - (size_t)(hit_end - buf) + 1);
        memcpy(hit, line, ln);
    } else {
        if (n + ln + 5 > cap) return;
        if (n && buf[n - 1] != '\n') { strcat(buf, "\r\n"); }
        strcat(buf, line); strcat(buf, "\r\n");
    }
}

/* only the keys changed in the window; TRUE when the file was written (or nothing had to be) */
static BOOL pl_save(void)
{
    int changed = 0;
    for (int i = 0; i < K_N; i++) if (_stricmp(g_val[i], g_start[i])) changed++;
    if (!changed) { dr_log("prelaunch: no settings changed"); return TRUE; }
    char path[MAX_PATH], tmp[MAX_PATH + 8];
    snprintf(path, sizeof path, "%s\\settings.ini", g_profile);
    static char buf[8192]; size_t n = 0;
    FILE *f = fopen(path, "rb");
    if (f) { n = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    buf[n] = 0;
    for (int i = 0; i < K_N; i++) {
        if (!_stricmp(g_val[i], g_start[i])) continue;
        ini_put(buf, sizeof buf, KEYS[i], g_val[i]);
        dr_log("prelaunch: %s=%s (was %s)", KEYS[i], g_val[i], g_start[i]);
    }
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "wb");
    BOOL ok = f && fwrite(buf, 1, strlen(buf), f) == strlen(buf);
    if (f) ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmp);
        dr_log("prelaunch: could not write %s (error %lu)", path, GetLastError());
        return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- look: Death Rally's menus (dark steel, rally red) */

#define C_BG      RGB(16, 10, 10)
#define C_PANEL   RGB(32, 28, 28)
#define C_BORDER  RGB(92, 78, 74)
#define C_RED     RGB(214, 40, 24)
#define C_RED_DK  RGB(130, 24, 14)
#define C_YELLOW  RGB(250, 196, 40)
#define C_TEXT    RGB(232, 226, 214)
#define C_DIM     RGB(146, 136, 128)

enum { ID_TAB = 100, ID_MODE = 110, ID_LEVEL = 115, ID_SCALING = 120, ID_UPDATE, ID_MULTI, ID_SHOW, ID_PORT, ID_APPID,
       ID_FOLDER, ID_FOLDER_PICK, ID_FOLDER_DEF, ID_COPY, ID_COPY_PICK, ID_OPENLOGS };
enum { TAB_GAME, TAB_MULTI, TAB_LOG, N_TABS };
static const char *const TAB_NAME[N_TABS] = { "GAME", "MULTIPLAYER", "LOGGING" };
static const char *const TAB_FILE[N_TABS] = { "", "-multiplayer", "-logging" };

static HWND g_wnd;
static HFONT g_f_title, g_f_sub, g_f_body, g_f_small, g_f_button, g_f_tab;
static HBRUSH g_b_bg, g_b_panel;
static HBITMAP g_art; static int g_art_w, g_art_h;
static int g_dpi = 96, g_tab, g_result, g_ch;
static char g_shot[MAX_PATH];
static BOOL g_shift_shown;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

typedef struct { int page; const char *s; int x, y, w; int kind; } pl_label;   /* kind 0 text, 1 heading, 2 hint */
static pl_label g_lab[40]; static int g_nlab;
static void label(int page, const char *s, int x, int y, int w, int kind)
{
    if (g_nlab < 40) { pl_label l = { page, s, x, y, w, kind }; g_lab[g_nlab++] = l; }
}
static char g_hint_folder[MAX_PATH + 64], g_hint_copy[MAX_PATH + 96];

static void fill(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    RECT r = { x, y, x + w, y + h }; HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b);
}
static void frame(HDC dc, const RECT *r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FrameRect(dc, r, b); DeleteObject(b); }
static void text(HDC dc, HFONT f, COLORREF c, int x, int y, const char *s, UINT fmt, int w, int h)
{
    SelectObject(dc, f); SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT);
    RECT r = { x, y, x + w, y + h };
    DrawTextA(dc, s, -1, &r, fmt | DT_NOPREFIX);
}

#define HEADER_H S(112)
#define TABS_Y   (HEADER_H + S(14))
#define PAGE_Y   (TABS_Y + S(44))

static void paint(HDC dc)
{
    RECT cr; GetClientRect(g_wnd, &cr);
    FillRect(dc, &cr, g_b_bg);
    int hh = HEADER_H;
    for (int i = 0; i < hh; i++) fill(dc, 0, i, cr.right, 1, RGB(6 + i / 6, 4 + i / 14, 4 + i / 14));
    if (g_art) {               /* the game's own logo banner, from its main menu (launcher-art.bmp) */
        HDC m = CreateCompatibleDC(dc); HGDIOBJ o = SelectObject(m, g_art);
        int bh = hh - S(26), bw = MulDiv(g_art_w, bh, g_art_h);
        if (bw > cr.right) { bw = cr.right; bh = MulDiv(g_art_h, bw, g_art_w); }
        SetStretchBltMode(dc, HALFTONE); SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, (cr.right - bw) / 2, 0, bw, bh, m, 0, 0, g_art_w, g_art_h, SRCCOPY);
        SelectObject(m, o); DeleteDC(m);
    } else {                   /* before the game ever showed its main menu: the name in type */
        text(dc, g_f_title, C_RED_DK, S(27), S(11), "DEATH RALLY", DT_LEFT | DT_SINGLELINE, cr.right, S(60));
        text(dc, g_f_title, C_RED, S(24), S(8), "DEATH RALLY", DT_LEFT | DT_SINGLELINE, cr.right, S(60));
    }
    text(dc, g_f_sub, C_YELLOW, S(24), hh - S(30), "ONLINE", DT_LEFT | DT_SINGLELINE, S(200), S(28));
    char v[64]; snprintf(v, sizeof v, "version %s", DR_VERSION);
    text(dc, g_f_small, C_DIM, 0, hh - S(25), v, DT_RIGHT | DT_SINGLELINE, cr.right - S(22), S(20));
    fill(dc, 0, hh, cr.right, S(3), C_RED);
    fill(dc, 0, hh + S(3), cr.right, S(1), C_RED_DK);
    /* the page: a panel under the tabs */
    RECT pr = { S(16), PAGE_Y - S(2), cr.right - S(16), g_ch - S(84) };
    fill(dc, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top, RGB(20, 18, 18));
    frame(dc, &pr, C_BORDER);
    for (int i = 0; i < g_nlab; i++) {
        pl_label *l = &g_lab[i];
        if (l->page >= 0 && l->page != g_tab) continue;
        if (l->kind == 1) {
            text(dc, g_f_tab, C_YELLOW, l->x, l->y, l->s, DT_LEFT | DT_SINGLELINE, l->w, S(24));
            SIZE sz; SelectObject(dc, g_f_tab); GetTextExtentPoint32A(dc, l->s, (int)strlen(l->s), &sz);
            fill(dc, l->x + sz.cx + S(10), l->y + S(10), l->w - sz.cx - S(10), S(1), C_BORDER);
        } else if (l->kind == 2) text(dc, g_f_small, C_DIM, l->x, l->y, l->s, DT_LEFT | DT_WORDBREAK, l->w, S(40));
        else text(dc, g_f_body, C_TEXT, l->x, l->y, l->s, DT_LEFT | DT_SINGLELINE, l->w, S(24));
    }
    if (g_shift_shown)
        text(dc, g_f_small, C_YELLOW, S(24), g_ch - S(30), "(shown because Shift was held or -launcher was given)", DT_LEFT | DT_SINGLELINE, S(420), S(20));
}

static BOOL seg_selected(int id)
{
    if (id >= ID_MODE && id < ID_MODE + 3) return !_stricmp(g_val[K_DISPLAY], DISPLAY_VAL[id - ID_MODE]);
    if (id >= ID_LEVEL && id < ID_LEVEL + 3) return !_stricmp(g_val[K_LEVEL], LEVEL_VAL[id - ID_LEVEL]);
    if (id >= ID_TAB && id < ID_TAB + N_TABS) return g_tab == id - ID_TAB;
    return FALSE;
}

static BOOL toggle_on(int id)
{
    if (id == ID_UPDATE) return !is_off(g_val[K_UPDATE]);
    if (id == ID_MULTI) return !is_off(g_val[K_MULTI]);
    if (id == ID_SHOW) return !is_off(g_val[K_LAUNCHER]);
    return FALSE;
}

static void draw_item(const DRAWITEMSTRUCT *d)
{
    HDC dc = d->hDC; RECT r = d->rcItem; int id = (int)d->CtlID;
    BOOL dis = (d->itemState & ODS_DISABLED) != 0, focus = (d->itemState & ODS_FOCUS) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    int rh = r.bottom - r.top;
    if (d->CtlType == ODT_COMBOBOX) {
        if ((int)d->itemID < 0) { FillRect(dc, &r, g_b_panel); return; }
        char s[128] = ""; SendMessageA(d->hwndItem, CB_GETLBTEXT, d->itemID, (LPARAM)s);
        BOOL field = (d->itemState & ODS_COMBOBOXEDIT) != 0, sel = (d->itemState & ODS_SELECTED) != 0 && !field;
        fill(dc, r.left, r.top, r.right - r.left, rh, sel ? C_RED : C_PANEL);
        text(dc, g_f_body, sel ? RGB(255, 255, 255) : C_TEXT, r.left + S(6), r.top, s, DT_LEFT | DT_SINGLELINE | DT_VCENTER, r.right - r.left - S(8), rh);
        if (field && focus) frame(dc, &r, C_YELLOW);
        return;
    }
    char s[256]; GetWindowTextA(d->hwndItem, s, sizeof s);
    if (id >= ID_TAB && id < ID_TAB + N_TABS) {
        BOOL sel = seg_selected(id);
        fill(dc, r.left, r.top, r.right - r.left, rh, C_BG);
        if (sel) {
            fill(dc, r.left, r.top, r.right - r.left, rh, RGB(20, 18, 18));
            fill(dc, r.left, r.top, r.right - r.left, S(3), C_RED);
            RECT fr = r; fr.bottom += 2; frame(dc, &fr, C_BORDER);
            fill(dc, r.left + 1, r.bottom - 1, r.right - r.left - 2, 2, RGB(20, 18, 18));
        }
        text(dc, g_f_tab, sel ? C_YELLOW : (focus ? C_TEXT : C_DIM), r.left, r.top, s, DT_CENTER | DT_SINGLELINE | DT_VCENTER, r.right - r.left, rh);
        return;
    }
    fill(dc, r.left, r.top, r.right - r.left, rh, id == ID_SHOW ? C_BG : RGB(20, 18, 18));
    if (id == ID_UPDATE || id == ID_MULTI || id == ID_SHOW) {
        int b = S(16), y = r.top + (rh - b) / 2;
        RECT box = { r.left + S(4), y, r.left + S(4) + b, y + b };
        fill(dc, box.left, box.top, b, b, C_PANEL);
        frame(dc, &box, dis ? C_DIM : (focus ? C_YELLOW : C_BORDER));
        if (toggle_on(id) && !dis) fill(dc, box.left + S(4), box.top + S(4), b - S(8), b - S(8), C_RED);
        text(dc, g_f_body, dis ? C_DIM : C_TEXT, box.right + S(10), r.top, s, DT_LEFT | DT_SINGLELINE | DT_VCENTER, r.right - box.right, rh);
    } else if ((id >= ID_MODE && id < ID_MODE + 3) || (id >= ID_LEVEL && id < ID_LEVEL + 3)) {
        BOOL sel = seg_selected(id);
        fill(dc, r.left, r.top, r.right - r.left, rh, sel ? C_RED : C_PANEL);
        frame(dc, &r, focus ? C_YELLOW : (sel ? C_RED_DK : C_BORDER));
        text(dc, g_f_body, sel ? RGB(255, 255, 255) : C_TEXT, r.left, r.top, s, DT_CENTER | DT_SINGLELINE | DT_VCENTER, r.right - r.left, rh);
    } else {
        BOOL primary = id == IDOK, big = id == IDOK || id == IDCANCEL;
        COLORREF bg = primary ? (down ? C_RED_DK : C_RED) : (down ? C_BORDER : C_PANEL);
        if (big) fill(dc, r.left, r.top, r.right - r.left, rh, C_BG);
        fill(dc, r.left, r.top, r.right - r.left, rh, bg);
        frame(dc, &r, focus ? C_YELLOW : (primary ? C_RED_DK : C_BORDER));
        text(dc, big ? g_f_button : g_f_body, primary ? RGB(255, 255, 255) : C_TEXT, r.left, r.top, s, DT_CENTER | DT_SINGLELINE | DT_VCENTER, r.right - r.left, rh);
    }
}

/* controls and the page they are on (-1: always) */
typedef struct { HWND h; int page; } pl_ctl;
static pl_ctl g_ctl[48]; static int g_nctl;

static HWND add(int page, const char *cls, const char *t, DWORD style, int id, int x, int y, int w, int h)
{
    HWND c = CreateWindowExA(0, cls, t, WS_CHILD | WS_TABSTOP | style, x, y, w, h, g_wnd, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)g_f_body, FALSE);
    if (g_nctl < 48) { g_ctl[g_nctl].h = c; g_ctl[g_nctl].page = page; g_nctl++; }
    return c;
}
static HWND button(int page, int id, const char *t, int x, int y, int w, int h) { return add(page, "BUTTON", t, BS_OWNERDRAW, id, x, y, w, h); }
static HWND edit(int page, int id, const char *t, int x, int y, int w)
{
    HWND e = add(page, "EDIT", t, WS_BORDER | ES_AUTOHSCROLL, id, x, y, w, S(28));
    SendMessageA(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(6), S(6)));
    return e;
}

static void show_tab(int t)
{
    g_tab = t;
    for (int i = 0; i < g_nctl; i++) ShowWindow(g_ctl[i].h, g_ctl[i].page < 0 || g_ctl[i].page == t ? SW_SHOWNA : SW_HIDE);
    for (int i = 0; i < N_TABS; i++) InvalidateRect(GetDlgItem(g_wnd, ID_TAB + i), NULL, FALSE);
    InvalidateRect(g_wnd, NULL, FALSE);
}

static void hints_update(void)
{
    char t[MAX_PATH]; GetDlgItemTextA(g_wnd, ID_FOLDER, t, sizeof t);
    snprintf(g_hint_folder, sizeof g_hint_folder, t[0] ? "dr-online.log (and dr-online-prev.log, the start before) go here."
             : "Empty: the profile, %s", g_profile);
    char comp[MAX_COMPUTERNAME_LENGTH + 1] = "PC"; DWORD cl = sizeof comp; GetComputerNameA(comp, &cl);
    snprintf(g_hint_copy, sizeof g_hint_copy, "Copied every 2 s while the game runs, into a subfolder per PC (here: %s). "
             "Empty: no copy.", comp);
    RECT r; GetClientRect(g_wnd, &r); r.top = PAGE_Y; InvalidateRect(g_wnd, &r, FALSE);
}

static void pick_folder(int id, const char *title)
{
    char path[MAX_PATH] = "";
    BROWSEINFOA bi; memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_wnd; bi.lpszTitle = title; bi.pszDisplayName = path;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    LPITEMIDLIST il = SHBrowseForFolderA(&bi);
    if (il) {
        if (SHGetPathFromIDListA(il, path)) SetDlgItemTextA(g_wnd, id, path);
        CoTaskMemFree(il);
    }
}

/* the controls' values into g_val; FALSE (and a message) when one cannot be used */
static BOOL read_controls(BOOL ask)
{
    HWND sc = GetDlgItem(g_wnd, ID_SCALING);
    int si = (int)SendMessageA(sc, CB_GETCURSEL, 0, 0);
    if (si >= 0 && si < N_SCALE) snprintf(g_val[K_SCALING], MAX_PATH, "%s", SCALE_NAMES[si]);
    char t[MAX_PATH];
    GetDlgItemTextA(g_wnd, ID_PORT, t, sizeof t);
    int port = atoi(t);
    if (port < 1025 || port > 65000) {
        if (ask) { show_tab(TAB_MULTI); MessageBoxA(g_wnd, "The LAN port must be a number from 1025 to 65000 (default 20480).", "Death Rally Online", MB_ICONWARNING); }
        return FALSE;
    }
    snprintf(g_val[K_PORT], MAX_PATH, "%d", port);
    GetDlgItemTextA(g_wnd, ID_APPID, t, sizeof t);
    unsigned long app = strtoul(t, NULL, 10);
    if (!app) {
        if (ask) { show_tab(TAB_MULTI); MessageBoxA(g_wnd, "The Steam app id must be a number (default 480, Spacewar).", "Death Rally Online", MB_ICONWARNING); }
        return FALSE;
    }
    snprintf(g_val[K_APPID], MAX_PATH, "%lu", app);
    GetDlgItemTextA(g_wnd, ID_FOLDER, g_val[K_FOLDER], MAX_PATH);
    GetDlgItemTextA(g_wnd, ID_COPY, g_val[K_COPY], MAX_PATH);
    if (ask && g_val[K_COPY][0]) {
        char d[MAX_PATH], msg[MAX_PATH * 2];
        if (!log_copy_dir(g_val[K_COPY], d)) {
            snprintf(msg, sizeof msg, "The logs cannot be copied to %s (cannot write there).\n\nStart the game anyway?", g_val[K_COPY]);
            if (MessageBoxA(g_wnd, msg, "Death Rally Online", MB_YESNO | MB_ICONWARNING) != IDYES) { show_tab(TAB_LOG); return FALSE; }
        }
    }
    return TRUE;
}

/* a picture of the client area, the children included (WM_PRINT: also on the tests' invisible desktop) */
static void save_shot(const char *file)
{
    RECT r; GetClientRect(g_wnd, &r);
    HDC wdc = GetDC(g_wnd), mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, r.right, r.bottom);
    HGDIOBJ old = SelectObject(mdc, bmp);
    paint(mdc);
    for (HWND c = GetWindow(g_wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        if (!IsWindowVisible(c)) continue;
        RECT cr; GetWindowRect(c, &cr); MapWindowPoints(NULL, g_wnd, (POINT *)&cr, 2);
        POINT o; SetViewportOrgEx(mdc, cr.left, cr.top, &o);
        SendMessageA(c, WM_PRINT, (WPARAM)mdc, PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        SetViewportOrgEx(mdc, o.x, o.y, NULL);
    }
    BITMAPINFOHEADER bi; memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi; bi.biWidth = r.right; bi.biHeight = r.bottom; bi.biPlanes = 1; bi.biBitCount = 24;
    DWORD stride = ((r.right * 3) + 3) & ~3u, bytes = stride * r.bottom;
    uint8_t *px = malloc(bytes);
    SelectObject(mdc, old);
    if (px && GetDIBits(mdc, bmp, 0, r.bottom, px, (BITMAPINFO *)&bi, DIB_RGB_COLORS)) {
        BITMAPFILEHEADER fh; memset(&fh, 0, sizeof fh);
        fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi; fh.bfSize = fh.bfOffBits + bytes;
        FILE *f = fopen(file, "wb");
        if (f) { fwrite(&fh, sizeof fh, 1, f); fwrite(&bi, sizeof bi, 1, f); fwrite(px, 1, bytes, f); fclose(f); }
        dr_log("prelaunch: test picture %s", file);
    }
    free(px); DeleteObject(bmp); DeleteDC(mdc); ReleaseDC(g_wnd, wdc);
}

static void finish(int result)
{
    if (result == 1 && !read_controls(!g_shot[0])) return;
    g_result = result;
    DestroyWindow(g_wnd);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); paint(dc); EndPaint(h, &ps); return 0; }
    case WM_PRINTCLIENT: paint((HDC)w); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DRAWITEM: draw_item((const DRAWITEMSTRUCT *)l); return TRUE;
    case WM_MEASUREITEM: ((MEASUREITEMSTRUCT *)l)->itemHeight = S(24); return TRUE;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)w, C_TEXT); SetBkColor((HDC)w, C_PANEL); return (LRESULT)g_b_panel;
    case WM_COMMAND: {
        int id = LOWORD(w), code = HIWORD(w);
        if ((id == ID_FOLDER || id == ID_COPY) && code == EN_CHANGE) { hints_update(); return 0; }
        if (id == ID_SCALING) break;
        if (code != BN_CLICKED) break;
        if (id >= ID_TAB && id < ID_TAB + N_TABS) show_tab(id - ID_TAB);
        else if (id >= ID_MODE && id < ID_MODE + 3) {
            snprintf(g_val[K_DISPLAY], MAX_PATH, "%s", DISPLAY_VAL[id - ID_MODE]);
            for (int i = 0; i < 3; i++) InvalidateRect(GetDlgItem(h, ID_MODE + i), NULL, FALSE);
        } else if (id >= ID_LEVEL && id < ID_LEVEL + 3) {
            snprintf(g_val[K_LEVEL], MAX_PATH, "%s", LEVEL_VAL[id - ID_LEVEL]);
            for (int i = 0; i < 3; i++) InvalidateRect(GetDlgItem(h, ID_LEVEL + i), NULL, FALSE);
        } else if (id == ID_UPDATE || id == ID_MULTI || id == ID_SHOW) {
            int k = id == ID_UPDATE ? K_UPDATE : id == ID_MULTI ? K_MULTI : K_LAUNCHER;
            snprintf(g_val[k], MAX_PATH, "%s", is_off(g_val[k]) ? "on" : "off");
            InvalidateRect((HWND)l, NULL, FALSE);
        } else if (id == ID_FOLDER_PICK) pick_folder(ID_FOLDER, "Folder for dr-online.log");
        else if (id == ID_FOLDER_DEF) SetDlgItemTextA(h, ID_FOLDER, "");
        else if (id == ID_COPY_PICK) pick_folder(ID_COPY, "Copy the logs to (each PC gets its own subfolder)");
        else if (id == ID_OPENLOGS) {
            char d[MAX_PATH]; GetDlgItemTextA(h, ID_FOLDER, d, sizeof d);
            if (!d[0]) snprintf(d, sizeof d, "%s", log_dir()[0] ? log_dir() : g_profile);
            ShellExecuteA(h, "open", d, NULL, NULL, SW_SHOWNORMAL);
        }
        else if (id == IDOK) finish(1);
        else if (id == IDCANCEL) finish(0);
        return 0;
    }
    case WM_TIMER:
        if (w == 1 && g_shot[0]) {          /* test: every tab as a picture, then the chosen answer */
            KillTimer(h, 1);
            char base[MAX_PATH]; snprintf(base, sizeof base, "%s", g_shot);
            char *dot = strrchr(base, '.'); if (dot && !strchr(dot, '\\')) *dot = 0;
            for (int t = 0; t < N_TABS; t++) {
                show_tab(t);
                RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
                char f[MAX_PATH + 32]; snprintf(f, sizeof f, "%s%s.bmp", base, TAB_FILE[t]);
                save_shot(f);
            }
            show_tab(TAB_GAME);
            char act[16] = ""; GetEnvironmentVariableA("DR_PRELAUNCH_SHOT_ACTION", act, sizeof act);
            finish(!_stricmp(act, "play") ? 1 : 0);
        }
        return 0;
    case WM_CLOSE: finish(0); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static HFONT font(const char *face, int px, int weight, BOOL italic)
{
    return CreateFontA(-S(px), 0, 0, 0, weight, italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

/* the logo part of the main menu picture the game saved (prelaunch_art_capture) */
#define ART_X 0
#define ART_Y 0
#define ART_W 640
#define ART_H 70
static void load_art(void)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\launcher-art.bmp", g_profile);
    HBITMAP full = (HBITMAP)LoadImageA(NULL, p, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
    if (!full) return;
    BITMAP b; GetObject(full, sizeof b, &b);
    if (b.bmWidth != 640 || b.bmHeight != 480) { DeleteObject(full); return; }
    HDC s = GetDC(NULL), a = CreateCompatibleDC(s), c = CreateCompatibleDC(s);
    g_art = CreateCompatibleBitmap(s, ART_W, ART_H);
    HGDIOBJ oa = SelectObject(a, full), oc = SelectObject(c, g_art);
    BitBlt(c, 0, 0, ART_W, ART_H, a, ART_X, ART_Y, SRCCOPY);
    SelectObject(a, oa); SelectObject(c, oc); DeleteDC(a); DeleteDC(c); ReleaseDC(NULL, s);
    DeleteObject(full);
    g_art_w = ART_W; g_art_h = ART_H;
}

static void apply_test_set(void)       /* DR_PRELAUNCH_SET="key=value;key=value" (shot runs) */
{
    char s[2048] = "";
    if (!GetEnvironmentVariableA("DR_PRELAUNCH_SET", s, sizeof s)) return;
    for (char *t = strtok(s, ";"); t; t = strtok(NULL, ";")) {
        char *eq = strchr(t, '='); if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < K_N; i++) if (!_stricmp(t, KEYS[i])) snprintf(g_val[i], MAX_PATH, "%s", eq + 1);
    }
}

/* TRUE: play */
static BOOL pl_window(void)
{
    HMODULE u = GetModuleHandleA("user32.dll");
    UINT (WINAPI *sysdpi)(void) = u ? (void *)GetProcAddress(u, "GetDpiForSystem") : NULL;
    if (sysdpi) g_dpi = (int)sysdpi();
    else { HDC sdc = GetDC(NULL); g_dpi = GetDeviceCaps(sdc, LOGPIXELSY); ReleaseDC(NULL, sdc); }
    if (g_dpi < 96) g_dpi = 96;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    g_f_title = font("Arial Black", 40, FW_BLACK, TRUE);
    g_f_sub = font("Arial Black", 20, FW_BLACK, TRUE);
    g_f_body = font("Segoe UI", 15, FW_NORMAL, FALSE);
    g_f_small = font("Segoe UI", 13, FW_NORMAL, FALSE);
    g_f_button = font("Arial Black", 17, FW_BLACK, TRUE);
    g_f_tab = font("Arial", 15, FW_BOLD, FALSE);
    g_b_bg = CreateSolidBrush(C_BG); g_b_panel = CreateSolidBrush(C_PANEL);
    load_art();

    HINSTANCE inst = GetModuleHandleA(NULL);
    WNDCLASSA wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc; wc.hInstance = inst; wc.lpszClassName = "DrOnlinePrelaunch";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = g_b_bg;
    char ico[MAX_PATH]; snprintf(ico, sizeof ico, "%s\\DR.ICO", g_game_dir);     /* the game's own icon */
    wc.hIcon = (HICON)LoadImageA(NULL, ico, IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    RegisterClassA(&wc);

    int cw = S(720), lx = S(40), lw = S(150), cx = lx + lw, crw = cw - cx - S(40), row = S(40);
    g_ch = PAGE_Y + S(300) + S(84);
    RECT wr = { 0, 0, cw, g_ch };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    char title[96]; snprintf(title, sizeof title, "Death Rally Online %s", DR_VERSION);
    g_wnd = CreateWindowExA(WS_EX_APPWINDOW, wc.lpszClassName, title, style,
                            (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh,
                            NULL, NULL, inst, NULL);
    if (!g_wnd) { dr_log("prelaunch: cannot create the window (error %lu)", GetLastError()); return TRUE; }

    /* tabs */
    for (int t = 0; t < N_TABS; t++) button(-1, ID_TAB + t, TAB_NAME[t], S(24) + t * S(150), TABS_Y, S(146), S(42) - S(2));
    g_nlab = 0;
    int y0 = PAGE_Y + S(18), y;

    /* GAME */
    y = y0;
    label(TAB_GAME, "Display", lx, y + S(5), lw, 0);
    static const char *md[3] = { "Borderless", "Fullscreen", "Window" };
    int sw = crw / 3;
    for (int i = 0; i < 3; i++) button(TAB_GAME, ID_MODE + i, md[i], cx + i * (sw - 1), y, i == 2 ? crw - 2 * (sw - 1) : sw, S(30));
    y += row;
    label(TAB_GAME, "Borderless: a window covering the screen (alt-tab and overlays work). Alt+Enter switches to a window.", cx, y - S(4), crw, 2);
    y += S(34);
    label(TAB_GAME, "Scaling", lx, y + S(5), lw, 0);
    HWND sc = add(TAB_GAME, "COMBOBOX", "", WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, ID_SCALING, cx, y, crw, S(300));
    int sel = -1;
    for (int i = 0; i < N_SCALE; i++) {
        char item[64]; snprintf(item, sizeof item, "%s%s", SCALE_NAMES[i], !_stricmp(SCALE_NAMES[i], SCALE_MODE_DEFAULT) ? "  (default)" : "");
        SendMessageA(sc, CB_ADDSTRING, 0, (LPARAM)item);
        if (!_stricmp(SCALE_NAMES[i], g_val[K_SCALING])) sel = i;
    }
    if (sel < 0) {                       /* a value of another version (xbr, epx ...): kept as it is */
        sel = (int)SendMessageA(sc, CB_ADDSTRING, 0, (LPARAM)g_val[K_SCALING]);
    }
    SendMessageA(sc, CB_SETCURSEL, sel, 0);
    y += row;
    label(TAB_GAME, "How the 640x480 menus and 320x200 races fill the screen (4:3). More in settings.ini.", cx, y - S(4), crw, 2);
    y += S(40);
    label(TAB_GAME, "UPDATES", lx, y, cw - 2 * lx, 1); y += S(30);
    button(TAB_GAME, ID_UPDATE, "Look for a newer Death Rally Online at start (GitHub)", lx, y, cw - 2 * lx, S(26));

    /* MULTIPLAYER */
    y = y0;
    button(TAB_MULTI, ID_MULTI, "Multiplayer Race in the main menu (LAN and Steam)", lx, y, cw - 2 * lx, S(26));
    y += row;
    label(TAB_MULTI, "LAN port", lx, y + S(5), lw, 0);
    edit(TAB_MULTI, ID_PORT, g_val[K_PORT], cx, y, S(110));
    label(TAB_MULTI, "UDP; every game on the network must use the same one (default 20480).", cx + S(124), y + S(1), crw - S(124), 2);
    y += row + S(8);
    label(TAB_MULTI, "Steam app id", lx, y + S(5), lw, 0);
    edit(TAB_MULTI, ID_APPID, g_val[K_APPID], cx, y, S(110));
    label(TAB_MULTI, "480 (Spacewar) for everyone, unless all players agree on another.", cx + S(124), y + S(1), crw - S(124), 2);
    y += row + S(8);
    label(TAB_MULTI, "Steam Game needs Steam running. Games are found in the lobby browser; F2 in the waiting room invites friends.", lx, y, cw - 2 * lx, 2);

    /* LOGGING */
    y = y0;
    label(TAB_LOG, "Log level", lx, y + S(5), lw, 0);
    static const char *lv[3] = { "Off", "Normal", "Debug" };
    for (int i = 0; i < 3; i++) button(TAB_LOG, ID_LEVEL + i, lv[i], cx + i * (sw - 1), y, i == 2 ? crw - 2 * (sw - 1) : sw, S(30));
    y += row;
    label(TAB_LOG, "Debug: every network, Steam, scaling and update step (bigger logs).", cx, y - S(4), crw, 2);
    y += S(30);
    label(TAB_LOG, "Log folder", lx, y + S(5), lw, 0);
    edit(TAB_LOG, ID_FOLDER, g_val[K_FOLDER], cx, y, crw - S(48) - S(86));
    button(TAB_LOG, ID_FOLDER_PICK, "...", cx + crw - S(42) - S(86), y, S(42), S(28));
    button(TAB_LOG, ID_FOLDER_DEF, "Default", cx + crw - S(80), y, S(80), S(28));
    y += S(32);
    label(TAB_LOG, g_hint_folder, cx, y, crw, 2);
    y += S(32);
    label(TAB_LOG, "Copy logs to", lx, y + S(5), lw, 0);
    edit(TAB_LOG, ID_COPY, g_val[K_COPY], cx, y, crw - S(48));
    button(TAB_LOG, ID_COPY_PICK, "...", cx + crw - S(42), y, S(42), S(28));
    y += S(32);
    label(TAB_LOG, g_hint_copy, cx, y, crw, 2);
    y += S(40);
    button(TAB_LOG, ID_OPENLOGS, "Open log folder", cx, y, S(150), S(28));

    /* footer */
    int by = g_ch - S(66);
    button(-1, ID_SHOW, "Show at every start (hold Shift to see it anyway)", S(20), by + S(8), S(360), S(26));
    button(-1, IDCANCEL, "QUIT", cw - S(24) - S(170) - S(12) - S(120), by, S(120), S(44));
    HWND play = button(-1, IDOK, "PLAY", cw - S(24) - S(170), by, S(170), S(44));
    hints_update();
    show_tab(TAB_GAME);

    if (g_shot[0]) {          /* test: off-screen, never the focus */
        SetWindowPos(g_wnd, NULL, -10000 - ww, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
        SetTimer(g_wnd, 1, 800, NULL);
    } else {
        ShowWindow(g_wnd, SW_SHOWNORMAL);
        SetForegroundWindow(g_wnd);
        SetFocus(play);
    }
    g_result = 0;
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {   /* Enter plays, except in a list */
            HWND f = GetFocus(); char cls[16] = ""; if (f) GetClassNameA(f, cls, sizeof cls);
            if (_stricmp(cls, "ComboBox") && (!f || GetDlgCtrlID(f) != IDCANCEL)) { finish(1); continue; }
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { finish(0); continue; }
        if (!IsDialogMessageA(g_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    }
    g_wnd = NULL;
    HFONT fonts[] = { g_f_title, g_f_sub, g_f_body, g_f_small, g_f_button, g_f_tab };
    for (int i = 0; i < 6; i++) DeleteObject(fonts[i]);
    DeleteObject(g_b_bg); DeleteObject(g_b_panel);
    if (g_art) DeleteObject(g_art);
    UnregisterClassA(wc.lpszClassName, inst);
    if (SUCCEEDED(co)) CoUninitialize();
    return g_result == 1;
}

/* ---------------------------------------------------------------- the API */

static BOOL arg_has(const char *cmd, const char *a)
{
    size_t n = strlen(a);
    for (const char *p = cmd; p && (p = strstr(p, a)) != NULL; p += n)
        if ((p == cmd || p[-1] == ' ' || p[-1] == '"') && (p[n] == 0 || p[n] == ' ' || p[n] == '"')) return TRUE;
    return FALSE;
}

void prelaunch_run(void)
{
    const char *cmd = GetCommandLineA();
    GetEnvironmentVariableA("DR_PRELAUNCH_SHOT", g_shot, sizeof g_shot);
    pl_load();
    if (!g_shot[0]) {
        if (g_test) { dr_log("prelaunch: skipped (test run)"); return; }
        BOOL shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0, forced = arg_has(cmd, "-launcher");
        if (arg_has(cmd, "-nolauncher") || strstr(cmd, "+connect_lobby")) { dr_log("prelaunch: skipped (command line)"); return; }
        if (is_off(g_val[K_LAUNCHER]) && !shift && !forced) { dr_log("prelaunch: skipped (launcher=off; hold Shift at start or use -launcher to see it)"); return; }
        g_shift_shown = is_off(g_val[K_LAUNCHER]) && (shift || forced);
    } else apply_test_set();
    dr_log("prelaunch: window shown%s", g_shot[0] ? " (test picture)" : "");
    if (!pl_window()) {
        dr_log("prelaunch: the player chose Quit");
        log_close(FALSE);
        ExitProcess(0);
    }
    pl_save();
}

/* the main menu, once: its picture for the window's header (only when there is none yet) */
void prelaunch_art_capture(void)
{
    static BOOL done;
    if (done || !g_in_menu) return;
    done = TRUE;
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\launcher-art.bmp", g_profile);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return;
    if (overlay_save_frame(p)) dr_log("prelaunch: main menu picture saved for the launcher (%s)", p);
}
