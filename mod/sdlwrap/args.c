/* args.c - the command line switches of Death Rally Online (for launchers such as TwoFly; README "Command line").
 *
 *   +connect <ip or name>[:port]      join that host's LAN game (UDP, unicast: no broadcast needed; VPN or a
 *                                     forwarded port work too); port default 20480
 *   +connect_lobby <steam lobby id>   join that Steam lobby (what Steam's "connect" rich presence holds)
 *   -host lan|steam                   host a game: straight into the waiting room
 *     -races <1-9> -money <n> -weapons on|off -tracks <t1,t2,..>|random -who all|friends|private (Steam)
 *     -password <pw>                  joiners need the same -password (the lobby / LAN advert says "locked")
 *   -name <driver>                    the driver's name for any of the above (the name dialog is skipped; face
 *                                     and colour: the last ones used in multiplayer)
 *   --update-only                     look for an update (the normal self-update), then exit: 0 up to date or
 *                                     updated, 1 failed, 2 updates are off
 * dr.exe's own switches (-window, -nogl, ...) are left alone; unknown ones are ignored, as dr.exe does.
 * A bad value is logged and that switch ignored. The password itself is never logged.
 */
#include "dronline.h"
#include "drgame.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DrArgs g_args;

static int track_of(const char *s)                    /* 0-17, or a track name of the game; -1 */
{
    char *e; long v = strtol(s, &e, 10);
    if (e != s && !*e) return v >= 0 && v < 18 ? (int)v : -1;
    for (int t = 0; t < 18; t++) if (!_stricmp(s, TRACK_NAME(t))) return t;
    return -1;
}

static BOOL num(const char *s, long lo, long hi, long *out)
{
    char *e; long v = strtol(s, &e, 10);
    if (e == s || *e || v < lo || v > hi) return FALSE;
    *out = v; return TRUE;
}

static void bad(const char *sw, const char *v, const char *why) { dr_log("args: %s %s ignored (%s)", sw, v ? v : "", why); }

void args_parse(void)
{
    memset(&g_args, 0, sizeof g_args);
    g_args.races = g_args.money = g_args.weapons = -1;
    int argc = 0;
    LPWSTR *wv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wv) return;
    static char store[32][160];
    char *av[32]; int n = 0;
    for (int i = 1; i < argc && n < 32; i++) {
        WideCharToMultiByte(CP_ACP, 0, wv[i], -1, store[n], sizeof store[n], NULL, NULL);
        av[n] = store[n]; n++;
    }
    LocalFree(wv);
    char shown[400] = ""; int o = 0;                    /* what is logged: the password replaced */
    for (int i = 0; i < n; i++) {
        const char *a = av[i], *v = i + 1 < n ? av[i + 1] : NULL;
        BOOL pw = i > 0 && !_stricmp(av[i - 1], "-password");
        o += snprintf(shown + o, sizeof shown - o, "%s%s", o ? " " : "", pw ? "***" : a);
        if (o >= (int)sizeof shown) o = (int)sizeof shown - 1;
        if (!_stricmp(a, "--update-only") || !_stricmp(a, "-update-only")) { g_args.update_only = TRUE; continue; }
        BOOL takes = !_stricmp(a, "+connect") || !_stricmp(a, "+connect_lobby") || !_stricmp(a, "-host") || !_stricmp(a, "-name") ||
                     !_stricmp(a, "-races") || !_stricmp(a, "-money") || !_stricmp(a, "-weapons") || !_stricmp(a, "-tracks") ||
                     !_stricmp(a, "-who") || !_stricmp(a, "-password");
        if (!takes) continue;
        if (!v) { bad(a, NULL, "no value"); continue; }
        i++;
        if (!_stricmp(a, "-password")) { o += snprintf(shown + o, sizeof shown - o, " ***"); if (o >= (int)sizeof shown) o = (int)sizeof shown - 1; }
        else { o += snprintf(shown + o, sizeof shown - o, " %s", v); if (o >= (int)sizeof shown) o = (int)sizeof shown - 1; }
        long x;
        if (!_stricmp(a, "+connect")) {
            char host[64]; snprintf(host, sizeof host, "%s", v);
            char *c = strrchr(host, ':'); long port = 20480;
            if (c) { *c = 0; if (!num(c + 1, 1, 65535, &port)) { bad(a, v, "port 1-65535"); continue; } }
            if (!host[0]) { bad(a, v, "no address"); continue; }
            g_args.action = ARG_CONNECT;
            snprintf(g_args.target, sizeof g_args.target, "%s", host);
            g_args.port = (uint16_t)port;
        } else if (!_stricmp(a, "+connect_lobby")) {
            char *e; unsigned long long id = strtoull(v, &e, 10);
            if (e == v || *e || !id) { bad(a, v, "a Steam lobby id (a number)"); continue; }
            g_args.action = ARG_LOBBY; g_args.lobby = id;
        } else if (!_stricmp(a, "-host")) {
            if (!_stricmp(v, "lan")) g_args.host_steam = FALSE;
            else if (!_stricmp(v, "steam")) g_args.host_steam = TRUE;
            else { bad(a, v, "lan or steam"); continue; }
            g_args.action = ARG_HOST;
        } else if (!_stricmp(a, "-name")) {
            char nm[16] = ""; int k = 0;
            for (const char *s = v; *s && k < DR_NAME_MAX; s++) if (*s >= 32 && *s <= 126) nm[k++] = *s;
            while (k && nm[k - 1] == ' ') nm[--k] = 0;
            if (!k) { bad(a, v, "printable ASCII"); continue; }
            snprintf(g_args.name, sizeof g_args.name, "%s", nm);
        } else if (!_stricmp(a, "-races")) {
            if (num(v, 1, 9, &x)) g_args.races = (int)x; else bad(a, v, "1-9");
        } else if (!_stricmp(a, "-money")) {
            if (num(v, 100, 1000000, &x)) g_args.money = (int)x; else bad(a, v, "100-1000000");
        } else if (!_stricmp(a, "-weapons")) {
            if (!_stricmp(v, "on")) g_args.weapons = 1; else if (!_stricmp(v, "off")) g_args.weapons = 0; else bad(a, v, "on or off");
        } else if (!_stricmp(a, "-tracks")) {
            if (!_stricmp(v, "random")) { g_args.ntracks = 0; continue; }
            char list[160]; snprintf(list, sizeof list, "%s", v);
            int k = 0; BOOL ok = TRUE;
            for (char *t = strtok(list, ","); t && ok; t = strtok(NULL, ",")) {
                while (*t == ' ') t++;
                int id = track_of(t);
                if (id < 0) { bad(a, v, "track 0-17 or a track name, comma-separated, or random"); ok = FALSE; }
                else if (k < 9) g_args.tracks[k++] = (uint8_t)id;
            }
            if (ok) g_args.ntracks = k;
        } else if (!_stricmp(a, "-who")) {
            if (!_stricmp(v, "all")) g_args.who = WHO_ALL;
            else if (!_stricmp(v, "friends")) g_args.who = WHO_FRIENDS;
            else if (!_stricmp(v, "private")) g_args.who = WHO_PRIVATE;
            else bad(a, v, "all, friends or private");
        } else if (!_stricmp(a, "-password")) {
            if (!v[0] || strlen(v) > 63) { bad(a, "***", "1-63 characters"); continue; }
            snprintf(g_args.password, sizeof g_args.password, "%s", v);
        }
    }
    if (o) dr_log("args: %s", shown);
    if (g_args.action == ARG_CONNECT) dr_log("args: join %s:%u (LAN)", g_args.target, g_args.port);
    else if (g_args.action == ARG_LOBBY) dr_log("args: join Steam lobby %llu", (unsigned long long)g_args.lobby);
    else if (g_args.action == ARG_HOST) dr_log("args: host a %s game", g_args.host_steam ? "Steam" : "LAN");
    if (g_args.update_only && g_args.action) { dr_log("args: --update-only: the join/host switches are ignored"); g_args.action = ARG_NONE; }
}
