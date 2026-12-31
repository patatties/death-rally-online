/* lan.c - the multiplayer setup screens the 2009 port cut, rebuilt in the game's own style with dr.exe's own
 * menu, box, font and chat functions: "Multiplayer Race" in the main menu opens the network page again.
 *
 * Network page (menu 2):  Initialize A New Game   host a game: settings (menu 4), then the waiting room
 *                                                  (Steam: a public lobby; F2 opens Steam's invite dialog)
 *                         Join An Existing Game   LAN: the games found by broadcast; Steam: the lobby browser
 *                                                  (public games of this mod version, host, players, races,
 *                                                  ping and country); join, wait for the start
 *                         LAN Game / Leave LAN    name and face, then the LAN lobby (chat with F1)
 *                         Steam Game / Leave Steam   the same over Steam (greyed with the reason when Steam
 *                                                  is not running or steam_api.dll is missing)
 * In a netgame the first two rows become Continue Current Game / Abort Current Game, as in DOS.
 * An accepted Steam invite (overlay, or "Join game" in the friends list) takes the player from the network
 * page straight into that host's waiting room.
 *
 * Our own code; the DOS flow (dRally menu___1e888h, ___1d00ch, ___1c374h, ___198a0h, ___1b140h, ___1c6bch)
 * was only the reference for what the game expects. See docs/netcode.md.
 */
#include "dronline.h"
#include "drgame.h"
#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CASE_DONE 0x43a9b3                    /* main menu: after a case */
#define MAIN_MENU_CALL 0x43a929               /* main menu: call runMenu(0) (e8 rel32) */
#define SC_F2 0x3c

static BOOL connected(void) { return IS_MULTIPLAYER && CONNECTION_TYPE == 2; }

/* ---------------------------------------------------------------- drawing helpers */

static void chat_fit(void);

static void chat_bar(void)
{
    clearRect(0, 0x173, 0x27f, 0x6d);
    drawText(FONT_GREY, PROPS_SMALL, "press   to enter chat mode", 0x390a3);
    drawText(FONT_WHITE, PROPS_SMALL, "F1", 0x390d9);
    chat_fit();
    drawChat();
}

/* the network page; menu 4 (game settings) on top when settings is set; active = which one takes keys */
static void redraw(BOOL settings)
{
    memcpy(SCREEN_PTR + 0xd200, BACKGROUND_PTR + 0xd200, 0xb0e0 * 4);
    drawMenu(0, 0);
    drawMenu(2, !settings);
    if (settings) drawMenu(4, 1);
    if (IS_MULTIPLAYER) chat_bar();
}

static void chat_push(const char *s, int colour)
{
    memmove(CHAT_LINES, CHAT_LINES + 150, 21 * 150);
    memmove(CHAT_COLOURS, CHAT_COLOURS + 1, 21);
    snprintf(CHAT_LINES + 21 * 150, 150, "%s", s);
    CHAT_COLOURS[21] = (uint8_t)colour;
    chat_fit();
}

static void chat_show(void) { chat_fit(); drawChat(); presentBottom(); }

static void say(const char *line, int type)       /* a chat line here and to everybody (game message) */
{
    chat_push(line, 0);
    char buf[100] = "";
    snprintf(buf, sizeof buf, "%s", line);
    sendMessage(buf, (int)strlen(buf) + 1, type);
}

/* dr.exe's drawText has no limits: glyph = char - 32 (a char outside the font reads past it), and it draws
 * each glyph's whole cell at y * 640 + x, so a line wider than the screen goes on at the left of the next
 * row. Everything of ours goes through fit(): printable ASCII only (one '?' per UTF-8 character, e.g. Steam
 * names), cut with ".." at the box's right edge (ink: the advances) or before a glyph cell would pass the
 * screen's edge. props: [cell width, height, advance of ' ' .. '~'] */
static int advance(const uint8_t *props, char c) { return (unsigned char)c == 0xfa ? 1 : props[2 + (unsigned char)c - 32]; }   /* 0xfa: dr.exe's 1-pixel space */

static void fit(char *out, size_t cap, const char *in, const void *props_, int x, int right)
{
    const uint8_t *props = props_;
    size_t n = 0;
    for (const unsigned char *s = (const unsigned char *)in; *s && n + 1 < cap; s++) {
        if ((*s & 0xc0) == 0x80) continue;                 /* UTF-8 continuation: its lead byte gave the '?' */
        out[n++] = (*s >= 32 && *s <= 126) || *s == 0xfa ? (char)*s : '?';
    }
    out[n] = 0;
    int maxw = right - x, cellw = 640 - x - props[0];       /* ink up to right; every glyph cell on the row */
    #define FITS(w, c) ((w) + advance(props, c) <= maxw && (w) <= cellw)
    int w = 0; size_t i = 0;
    for (; out[i]; i++) {
        if (!FITS(w, out[i])) break;
        w += advance(props, out[i]);
    }
    if (!out[i]) return;
    int dot = advance(props, '.');                          /* cut: room for ".." */
    while (i > 0 && !FITS(w + dot, '.')) w -= advance(props, out[--i]);
    #undef FITS
    while (i > 0 && out[i - 1] == ' ') i--;
    if (i && i + 3 <= cap) { out[i++] = '.'; out[i++] = '.'; }
    out[i] = 0;
}

static int text_width(const void *props, const char *s) { int w = 0; for (; *s; s++) w += advance(props, *s); return w; }

static int g_right = 632;                                  /* right edge for text(): the box being drawn */
static void box(int x, int y, int w, int h) { drawBox(x, y, w, h, 1); g_right = x + w - 6; }

/* the chat lines (ours, and those the game took from the network) as drawChat draws them: x = 12 */
static void chat_fit(void)
{
    for (int i = 0; i < 22; i++) {
        char buf[150];
        fit(buf, sizeof buf, CHAT_LINES + i * 150, PROPS_SMALL, 12, 632);
        memcpy(CHAT_LINES + i * 150, buf, strlen(buf) + 1);
    }
}

static void text(BOOL white, int x, int y, const char *s)
{
    char buf[160];
    fit(buf, sizeof buf, s, PROPS_SMALL, x, g_right);
    drawText(white ? FONT_WHITE : FONT_GREY, PROPS_SMALL, buf, AT(x, y));
}

static void big_text(const char *s, int x, int y, int right)
{
    char buf[100];
    fit(buf, sizeof buf, s, PROPS_BIG, x, right);
    drawText(FONT_BIG, PROPS_BIG, buf, AT(x, y));
}

static void flush_keys(void) { while (getScanCode()) {} while (getAscii()) {} }

static void message_box(const char *l1, const char *l2)
{
    redraw(FALSE);
    box(0x46, 0xc6, 0x1e2, 0x58);
    big_text(l1, 81, 208, g_right);
    if (l2) big_text(l2, 81, 240, g_right);
    presentScreen();
    flush_keys();
    DWORD t0 = GetTickCount();
    for (;;) { menuIdle(); int k = getScanCode(); if (k || GetTickCount() - t0 > 15000) break; }
    flush_keys();
}

/* ---------------------------------------------------------------- an invite while the menu runs */

static BOOL g_auto;                            /* a command line join/host (args.c) is still to be done */
static BOOL g_auto_name;                       /* this connect skips the name dialog */
static BOOL g_menu_reached;                    /* dr.exe asked for the main menu choice (the intro is over) */
static int intro_skip(SDL_Event *ev);
static BOOL g_on_page;                         /* runMenu(2) is running */
static BOOL g_guest_chat;                      /* guest inside the modal native editor */
static int g_inject;                           /* 1: Esc down due, 2: Esc up due */
static BOOL g_injected;                        /* the Esc was ours: the network page handles the invite */

/* SDL_PollEvent (sdl.c): an accepted invite while the network page waits in dr.exe's menu loop: an Esc of
 * ours ends that loop, then lan_menu takes the player to the host's game */
int lan_inject(void *sdl_event)
{
    SDL_Event *ev = sdl_event;
    if (g_auto && !g_menu_reached && intro_skip(ev)) return 1;
    if (!g_inject && g_on_page && !g_injected && net_has_invite() && !net_in_session()) { g_inject = 1; g_injected = TRUE; }
    /* The network worker can accept a start or a close while the guest is typing.
     * Let the native editor unwind once through its usual SDL Esc path. */
    if (!g_inject && g_guest_chat && net_join_state() != NJ_IN) {
        g_guest_chat = FALSE;
        g_inject = 1;
    }
    if (!g_inject) return 0;
    memset(ev, 0, sizeof *ev);
    ev->key.type = g_inject == 1 ? SDL_KEYDOWN : SDL_KEYUP; ev->key.state = g_inject == 1;
    ev->key.keysym.sym = 27; ev->key.keysym.scancode = SC_ESC;
    if (g_inject == 1) ev->key.keysym.unicode = 27;
    g_inject = g_inject == 1 ? 2 : 0;
    return 1;
}

/* ---------------------------------------------------------------- page state */

static void labels(void)
{
    BOOL conn = connected();
    BOOL ingame = conn && net_in_session();
    const char *why = steam_unavailable();
    strcpy(MENU_TEXT(2, 0), ingame ? "Continue Current Game" : "Initialize A New Game");
    strcpy(MENU_TEXT(2, 1), ingame ? "Abort Current Game" : "Join An Existing Game");
    strcpy(MENU_TEXT(2, 2), conn && net_mode() == NET_LAN ? "Leave LAN" : "LAN Game");
    if (conn && net_mode() == NET_STEAM) strcpy(MENU_TEXT(2, 3), "Leave Steam");
    else if (why) {
        /* greyed, with a short reason that fits the menu like the other rows (dr.exe's menu does not clip) */
        const char *r = strstr(why, "start Steam") ? "start Steam" : "no Steam";
        int maxw = MENU_W(2) - 32 - 6;                 /* drawMenu: text at x + 32; the box's edge */
        char l[50];
        snprintf(l, sizeof l, "Steam Game (%s)", r);
        if (text_width(PROPS_BIG, l) > maxw) snprintf(l, sizeof l, "Steam (%s)", r);
        if (text_width(PROPS_BIG, l) > maxw) snprintf(l, sizeof l, "Steam Game");
        strcpy(MENU_TEXT(2, 3), l);
        static char said[64];
        if (strcmp(said, why)) { snprintf(said, sizeof said, "%s", why); dr_log("lan: Steam Game greyed: %s", why); }
    }
    else strcpy(MENU_TEXT(2, 3), "Steam Game");
    for (int i = 4; i < 7; i++) MENU_TEXT(2, i)[0] = 0;
    strcpy(MENU_TEXT(2, 7), "Previous Menu");
    MENU_ACTIVE(2, 0) = MENU_ACTIVE(2, 1) = (uint8_t)conn;
    MENU_ACTIVE(2, 2) = (uint8_t)(!ingame && (!conn || net_mode() == NET_LAN));
    MENU_ACTIVE(2, 3) = (uint8_t)(!ingame && (conn ? net_mode() == NET_STEAM : !why));
    for (int i = 4; i < 7; i++) MENU_ACTIVE(2, i) = 0;
    MENU_ACTIVE(2, 7) = 1;
    int r = MENU_ROW(2);
    if (r < 0 || r > 7 || !MENU_ACTIVE(2, r)) MENU_ROW(2) = conn ? 0 : 2;
}

/* ---------------------------------------------------------------- the driver without the name dialog
 * A command line join/host (args.c) skips the game's name dialog: the name is -name, or the one used last time;
 * face and colour are the last ones used in multiplayer (settings.ini mp_name, mp_face, mp_colour, written after
 * each multiplayer name dialog). What the dialog itself does at its end is done here: the name with a capital
 * first letter, its width for the menus, and the palette of the chosen colour. */
#define NAME_WIDTH   (*(int *)0x45fa78)                 /* the name dialog's width of the name (glyph table 0x445892) */
#define NAME_GLYPHW  ((const uint8_t *)0x445892)
#define PALETTE_SRC  (*(const uint8_t **)0x45f018)      /* 3 bytes per colour */
#define setFaceColour ((void (__cdecl *)(float, float, float))0x4189c0)


static BOOL driver_preset(void)
{
    const char *nm = g_args.name[0] ? g_args.name : setting("mp_name", "");
    if (!nm[0]) { dr_log("lan: no -name and no driver from an earlier multiplayer game: the name dialog is shown"); return FALSE; }
    Racer *r = &RACERS[DRIVER_ID];
    memset(r->name, 0, sizeof r->name);
    for (int i = 0, k = 0; nm[i] && k < DR_NAME_MAX; i++) if (nm[i] >= 32 && nm[i] <= 126) r->name[k++] = nm[i];
    if (r->name[0] >= 'a' && r->name[0] <= 'z') r->name[0] -= 32;     /* as the dialog does */
    const char *f = setting("mp_face", NULL), *c = setting("mp_colour", NULL);
    if (f) r->face = atoi(f);
    if (c) r->color = atoi(c);                         /* as the dialog leaves it; lan_connect then restores it, as after the dialog */
    int w = 0; for (const char *s = r->name; *s; s++) w += NAME_GLYPHW[(uint8_t)*s];
    NAME_WIDTH = w;
    if (PALETTE_SRC && r->color >= 0 && r->color < 256) {
        const uint8_t *p = PALETTE_SRC + r->color * 3;
        setFaceColour((float)p[0], (float)p[1], (float)p[2]);
    }
    dr_log("lan: driver '%s' from the %s (face %d, colour %d): no name dialog", r->name, g_args.name[0] ? "command line" : "last game", r->face, r->color);
    return TRUE;
}

static void driver_save(void)          /* after the multiplayer name dialog: for the next command line join/host */
{
    const Racer *r = &RACERS[DRIVER_ID];
    char v[16];
    if (strcmp(setting("mp_name", ""), r->name)) setting_save("mp_name", r->name);
    snprintf(v, sizeof v, "%d", r->face); if (strcmp(setting("mp_face", ""), v)) setting_save("mp_face", v);
    snprintf(v, sizeof v, "%d", r->color); if (strcmp(setting("mp_colour", ""), v)) setting_save("mp_colour", v);
}

static BOOL lan_connect(int mode)
{
    drawMenu(2, 0);
    if (!net_open(mode)) {
        const char *why = mode == NET_STEAM ? steam_unavailable() : NULL;
        char line[64]; snprintf(line, sizeof line, "%s", why ? why : "No free network port!");
        dr_log("lan: cannot open %s: %s", mode == NET_STEAM ? "Steam" : "the LAN", why ? why : "no free network port");
        message_box(mode == NET_STEAM ? "Steam is not available:" : line, mode == NET_STEAM ? line : "Press any key to continue.");
        return FALSE;
    }
    int colour = RACERS[DRIVER_ID].color;
    BOOL preset = g_auto_name && driver_preset();
    if (!preset && !nameDialog(0)) return FALSE;
    if (!preset) driver_save();                         /* name, face and colour as the dialog left them */
    initDrivers();                                      /* keeps name, face and colour */
    RACERS[DRIVER_ID].color = colour;
    afterNameSetup();
    dr_dbg("lan: driver '%s' face %d colour %d", RACERS[DRIVER_ID].name, RACERS[DRIVER_ID].face, RACERS[DRIVER_ID].color);
    if (!net_init()) { message_box("No free network port!", "Press any key to continue."); return FALSE; }
    net_set_name(RACERS[DRIVER_ID].name);
    net_lobby(TRUE);
    IS_MULTIPLAYER = 1; CONNECTION_TYPE = 2; NET_CHANNEL = 0;
    redraw(FALSE);
    box(0x4b, 0xc6, 0x1ae, 0x38);
    big_text("Connection established!", 86, 208, g_right);
    presentScreen();
    chat_push("", 0);
    char buf[128] = "";
    if (mode == NET_STEAM) {
        chat_push("-- Connecting to Death Rally multiplayer (Steam).", 0);
        snprintf(buf, sizeof buf, "-- Signed in to Steam as %s.", steam_persona());
        chat_push(buf, 0);
        chat_push("-- Host: Initialize A New Game (public; F2 invites friends).", 0);
        chat_push("-- Join: Join An Existing Game (the Steam lobby browser).", 0);
        steam_status("In the Death Rally Online lobby");
    } else chat_push("-- Connecting to Death Rally multiplayer (LAN).", 0);
    sendMessage(buf, 0, 7);                     /* who is there? (answered with type 8) */
    for (int i = 0; i < 30; i++) {
        menuIdle();
        memset(buf, 0, sizeof buf);
        if (recvMessage(buf, 8)) { buf[99] = 0; chat_push(buf, 0); }
    }
    snprintf(buf, sizeof buf, "-- %s has joined to Death Rally.", RACERS[DRIVER_ID].name);
    say(buf, 6);
    dr_log("lan: connected to the %s lobby as '%s'", mode == NET_STEAM ? "Steam" : "LAN", RACERS[DRIVER_ID].name);
    MENU_ROW(2) = 0;
    flush_keys();
    return TRUE;
}

static void lan_leave(void)
{
    char buf[100];
    BOOL steam = net_mode() == NET_STEAM;
    snprintf(buf, sizeof buf, "-- %s has left from Death Rally.", RACERS[DRIVER_ID].name);
    say(buf, 6);
    net_close_all();
    if (steam) steam_status(NULL);
    IS_MULTIPLAYER = 0; CONNECTION_TYPE = 0;
    MENU_ROW(2) = steam ? 3 : 2;
    dr_log("lan: left the %s lobby", steam ? "Steam" : "LAN");
}

/* ---------------------------------------------------------------- the netgame start */

/* every machine: racer slots in roster order (host 0), our racer moved to our slot, fresh career, the racer
 * records exchanged; then the shop runs the netgame (dRally ___1c6bch is the reference) */
static void game_start(void)
{
    const NetSettings *s = net_settings();
    int me = net_my_slot(), n = net_count();
    IS_MULTIPLAYER = 1; CONNECTION_TYPE = 2;
    MP_PLAYERS = n; MP_MONEY = s->money; USE_WEAPONS = s->weapons; MP_RACES = s->races; MP_RACE_INDEX = 0;
    for (int i = 0; i < 9; i++) MP_TRACKS[i] = s->tracks[i];
    NETGAME_LEAVE = 0; SHOP_FLAG_A = SHOP_FLAG_B = SHOP_FLAG_C = 0;
    labels();
    MENU_ROW(2) = 0;
    resetWeaponsAvail();
    if (me != DRIVER_ID) memcpy(&RACERS[me], &RACERS[DRIVER_ID], sizeof(Racer));
    DRIVER_ID = me;
    Racer *r = &RACERS[me];
    r->points = r->damage = r->engine = r->tires = r->armor = r->car = 0;
    r->money = s->money; r->rank = 1; r->refund = CAR0_PRICE;
    for (int i = 0; i < 4; i++) MP_SLOT_OF[i] = (uint8_t)i;
    uint8_t *vp[4];
    for (int i = 0; i < 4; i++) vp[i] = (uint8_t *)&RACERS[i];
    net_reset();
    for (int i = 0; net_barrier(1, n, r, sizeof(Racer)) != 0xff; i++) { menuIdle(); if (i > 3000) break; }
    net_sort(sizeof(Racer), vp);
    char line[150];
    snprintf(line, sizeof line, "-- Prepare for the first track, %s.", TRACK_NAME(MP_TRACKS[0]));
    chat_push(line, 0);
    chat_show();
    dr_log("lan: netgame started: %d players, slot %d, %d races, $%d, weapons %s, tracks %d %d %d ...",
           n, me, s->races, s->money, s->weapons ? "on" : "off", s->tracks[0], s->tracks[1], s->tracks[2]);
    shopMain();
    AFTER_SHOP = 1;
}

/* ---------------------------------------------------------------- host */

static const int g_money_steps[] = { 500, 1000, 2500, 5000, 10000, 25000, 50000, 100000 };

static void settings_labels(const NetSettings *s)
{
    snprintf(MENU_TEXT(4, 0), 50, "Races: %d", s->races);
    snprintf(MENU_TEXT(4, 1), 50, "Money: $%d", s->money);
    snprintf(MENU_TEXT(4, 2), 50, "Weapons %s", s->weapons ? "On" : "Off");
    strcpy(MENU_TEXT(4, 3), "Initialize Game");
    strcpy(MENU_TEXT(4, 4), "Previous Menu");
    for (int i = 0; i < 5; i++) MENU_ACTIVE(4, i) = 1;
}

static int g_who = WHO_ALL;                /* the Steam lobby of the game we host: -who */
static int g_fixed_tracks;                 /* a command line -host with -tracks: the first n are given */
static uint8_t g_fixed[9];

static void pick_tracks(NetSettings *s)
{
    char v[64] = "";
    if (GetEnvironmentVariableA("DR_LAN_TRACKS", v, sizeof v) && v[0]) {   /* tests: fixed tracks "3,7,1" */
        char *p = v;
        for (int i = 0; i < 9; i++) { s->tracks[i] = (uint8_t)(atoi(p) % 18); char *c = strchr(p, ','); if (c) p = c + 1; }
        return;
    }
    srand(GetTickCount());
    for (int i = 0; i < 9; i++) {              /* -tracks first (a track may repeat there), then random ones not used yet */
        if (i < g_fixed_tracks) { s->tracks[i] = g_fixed[i]; continue; }
        int t, again;
        do { t = rand() % 18; again = 0; for (int k = 0; k < i && k < 18; k++) if (s->tracks[k] == t) again = 1; } while (again);
        s->tracks[i] = (uint8_t)t;
    }
}

/* Like the original menu at 0x431294: menuIdle services incoming lines, but the
 * menu itself must dispatch F1. The native editor sends on Enter and stays open
 * until F1/Esc. Never leak that key into the surrounding menu. */
static int lobby_key(BOOL joining)
{
    int k = (uint8_t)getScanCode();   /* only AL is defined */
    if (k != SC_F1 || !connected()) return k;
    if (joining && net_join_state() != NJ_IN) return 0;
    g_guest_chat = joining;
    if (g_test && joining) dr_log("test: guest chat open");
    editChat();
    g_guest_chat = FALSE;
    flush_keys();
    return 0;
}

/* Check what drawChat actually reads, never log arbitrary player text. */
static void test_lobby_lines(void)
{
    static const char *const probes[] = { "<Two> ping", "<Host> pong" };
    static int seen[2];
    for (int p = 0; p < 2; p++) {
        int count = 0;
        for (int i = 0; i < 22; i++)
            if (!_strnicmp(CHAT_LINES + 150 * i, probes[p], strlen(probes[p]) + 1)) count++;
        if (count != seen[p] && count) dr_log("test: chat %s count=%d", p ? "Host pong" : "Two ping", count);
        seen[p] = count;
    }
}

/* the waiting room: who has joined; Enter starts (2+ players), Esc closes. TRUE: the game started */
static BOOL host_wait(NetSettings *s)
{
    pick_tracks(s);
    if (!net_host_open(s)) return FALSE;
    BOOL steam = net_mode() == NET_STEAM;
    char line[150];
    snprintf(line, sizeof line, "-- %s has initialized a new netgame.", RACERS[DRIVER_ID].name);
    say(line, 6);
    NetMember m[NET_MAXP]; int last = -1, n = 0;
    flush_keys();
    BOOL started = FALSE;
    for (;;) {
        menuIdle();
        n = net_members(m);
        if (n != last) {
            last = n;
            redraw(FALSE);
            const int x = 100, y = 104;
            box(x, y, 440, 256);
            snprintf(line, sizeof line, "%s's game%s%s", RACERS[DRIVER_ID].name,
                     !steam ? "" : g_who == WHO_FRIENDS ? " (Steam, friends only)" : g_who == WHO_PRIVATE ? " (Steam, invites only)" : " (public Steam game)",
                     net_host_locked() ? ", password" : "");
            text(TRUE, x + 20, y + 16, line);
            snprintf(line, sizeof line, "%d race(s), money $%d, weapons %s", s->races, s->money, s->weapons ? "on" : "off");
            text(FALSE, x + 20, y + 36, line);
            text(FALSE, x + 20, y + 52, "Players:");
            for (int i = 0; i < NET_MAXP; i++) {
                snprintf(line, sizeof line, "%d. %s", i + 1, i < n ? m[i].name : "");
                text(i < n, x + 40, y + 72 + i * 18, line);
            }
            text(TRUE, x + 20, y + 160, "Press ENTER when all players have arrived");
            text(TRUE, x + 20, y + 176, "or press ESC to close your game.");
            if (steam) text(TRUE, x + 20, y + 192, "Press F2 to invite Steam friends.");
            text(FALSE, x + 20, y + 216, n >= 2 ? "Ready to start." : steam ? "Waiting for players (browser, invites)..." : "Waiting for players on the LAN...");
            presentScreen();
            dr_log("lan: waiting room: %d player(s)", n);
        }
        if (g_test) test_lobby_lines();
        int k = lobby_key(FALSE);
        if (k) dr_dbg("lan: waiting room: key 0x%02x, %d player(s)", k, n);
        if (k == SC_ESC) break;
        if (k == SC_F2 && steam) { if (!steam_invite_overlay()) dr_log("lan: no lobby yet for the invite dialog"); }
        if ((k == SC_ENTER || k == SC_KP_ENTER) && n >= 2) { started = TRUE; break; }
        if (n == NET_MAXP) { started = TRUE; break; }
    }
    flush_keys();
    if (!started) {
        net_host_close();
        snprintf(line, sizeof line, "-- %s closed the netgame.", RACERS[DRIVER_ID].name);
        say(line, 6);
        return FALSE;
    }
    snprintf(line, sizeof line, "-- %s's game started with %d players and %d track(s).", RACERS[DRIVER_ID].name, n, s->races);
    say(line, 6);
    net_flush();
    net_host_start(s);
    game_start();
    return TRUE;
}

static void host_game(void)
{
    static NetSettings s;
    if (!s.races) { s.races = 3; s.money = MP_MONEY >= 100 ? MP_MONEY : 1000; s.weapons = 1; }
    MENU_ROW(4) = 0;
    for (;;) {
        settings_labels(&s);
        redraw(TRUE);
        presentScreen();
        int r = runMenu(4);
        if (r == 0) s.races = (uint8_t)(s.races % 9 + 1);
        else if (r == 1) {
            int i = 0; while (i < 8 && g_money_steps[i] <= s.money) i++;
            s.money = g_money_steps[i % 8];
        } else if (r == 2) s.weapons = !s.weapons;
        else if (r == 3) { if (host_wait(&s)) return; }
        else break;
        if (NETGAME_LEAVE) break;
    }
}

/* ---------------------------------------------------------------- join */

static int compatible(const NetGame *g) { return g->invite || !strcmp(g->version, DR_VERSION); }
static const char *host_of(const NetGame *g) { return g->host[0] ? g->host : g->persona[0] ? g->persona : "?"; }

/* after asking: the roster until the host starts; TRUE: the game started */
static BOOL join_wait(const NetGame *g)
{
    net_join(g);
    char line[150]; NetMember m[NET_MAXP]; int last = -1;
    flush_keys();
    DWORD t0 = GetTickCount();
    DWORD ask = g->addr.kind == NET_STEAM ? 15000 : 8000;   /* a Steam relay connection takes a few seconds */
    for (;;) {
        menuIdle();
        int st = net_join_state();
        if (st == NJ_STARTED) break;
        if (st == NJ_CLOSED || (st == NJ_ASKING && GetTickCount() - t0 > ask)) {
            int why = st == NJ_CLOSED ? net_join_refused() : NJR_NONE;
            net_join_leave();
            const char *l1 = st == NJ_ASKING || why == NJR_SILENT ? "No answer from the host." : why == NJR_PASSWORD ? (g_args.password[0] ? "Wrong password." : "This game needs a password.") : "Game closed or full.";
            dr_log("lan: joining %s's game failed: %s%s", host_of(g), l1, why == NJR_PASSWORD ? " (start with -password <pw>)" : "");
            message_box(l1, "Press any key to continue.");
            return FALSE;
        }
        int n = net_members(m);
        const NetSettings *s = net_join_settings();
        int sig = st * 16 + n + s->races * 256;
        if (sig != last) {
            last = sig;
            redraw(FALSE);
            const int x = 100, y = 104;
            box(x, y, 440, 256);
            snprintf(line, sizeof line, "%s's game%s", n ? m[0].name : host_of(g), g->addr.kind == NET_STEAM ? " (Steam)" : ""); text(TRUE, x + 20, y + 16, line);
            if (s->races) snprintf(line, sizeof line, "%d race(s), money $%d, weapons %s", s->races, s->money, s->weapons ? "on" : "off");
            else snprintf(line, sizeof line, "connecting...");
            text(FALSE, x + 20, y + 36, line);
            text(FALSE, x + 20, y + 52, "Players:");
            for (int i = 0; i < NET_MAXP; i++) {
                snprintf(line, sizeof line, "%d. %s", i + 1, i < n ? m[i].name : "");
                text(i < n, x + 40, y + 72 + i * 18, line);
            }
            snprintf(line, sizeof line, st == NJ_IN ? "Waiting for %s to start the game." : "Asking %s to join...", n ? m[0].name : host_of(g));
            text(TRUE, x + 20, y + 160, line);
            text(TRUE, x + 20, y + 176, "Press ESC to leave.");
            presentScreen();
        }
        if (g_test) test_lobby_lines();
        if (lobby_key(TRUE) == SC_ESC) { net_join_leave(); flush_keys(); return FALSE; }
    }
    flush_keys();
    game_start();
    return TRUE;
}

/* one row of the game list, in columns (x = the box's left edge, inside 580 wide): each column is clipped on
 * its own, so a long host name or a high ping never pushes the rest out of the box */
static void col(BOOL white, int x, int y, int right, const char *s)
{
    int keep = g_right;
    if (right < g_right) g_right = right;
    text(white, x, y, s);
    g_right = keep;
}

static void game_row(int x, int y, const NetGame *g, int i, BOOL sel, BOOL steam, BOOL white)
{
    char s[64];
    snprintf(s, sizeof s, "%s%d.", sel ? "> " : "  ", i + 1);
    col(white, x + 20, y, x + 54, s);
    char hn[48]; snprintf(hn, sizeof hn, "%s%s", g->locked ? "[pw] " : "", host_of(g));   /* a -password game */
    col(white, x + 56, y, x + 168, hn);
    char where[24] = "";
    if (g->invite) snprintf(where, sizeof where, "(invite)");
    else if (g->cc[0] && g->ping >= 0) snprintf(where, sizeof where, "%s %d ms", g->cc, g->ping);
    else if (g->ping >= 0) snprintf(where, sizeof where, "%d ms", g->ping);
    else if (g->cc[0]) snprintf(where, sizeof where, "%s", g->cc);
    if (steam) col(white, x + 482, y, x + 574, where);
    if (g->invite && !g->races) return;
    if (g->racing) { snprintf(s, sizeof s, "racing, %d players", g->players); col(white, x + 174, y, x + 476, s); return; }
    snprintf(s, sizeof s, "%d/4", g->players);                         col(white, x + 174, y, x + 210, s);
    snprintf(s, sizeof s, "%d race%s", g->races, g->races == 1 ? "" : "s"); col(white, x + 212, y, x + 284, s);
    snprintf(s, sizeof s, "$%d", g->money);                            col(white, x + 288, y, x + 362, s);
    col(white, x + 366, y, x + 478, g->weapons ? "weapons on" : "weapons off");
}

/* LAN: the games found by broadcast. Steam: the lobby browser (public games of this mod version, an accepted
 * invite on top); auto: join the invite at once */
static void join_game(BOOL auto_invite)
{
    BOOL steam = net_mode() == NET_STEAM;
    NetGame inv;
    if (auto_invite && steam && net_take_invite(&inv)) {
        dr_log("lan: joining %s's game (Steam invite)", host_of(&inv));
        if (join_wait(&inv)) return;
    }
    net_search(TRUE);
    int sel = 0, top = 0;
    const int rows = steam ? 7 : 4;
    char line[150], sig[1200], last[1200] = "x";
    flush_keys();
    for (;;) {
        menuIdle();
        if (steam && net_has_invite() && net_take_invite(&inv)) {      /* accepted an invite meanwhile */
            dr_log("lan: joining %s's game (Steam invite)", host_of(&inv));
            if (join_wait(&inv)) { net_search(FALSE); return; }
            strcpy(last, "x");
        }
        NetGame all[16], g[16]; int na = net_games(all, 16), n = 0;
        for (int i = 0; i < na; i++) if ((all[i].open || all[i].racing || all[i].invite) && compatible(&all[i])) g[n++] = all[i];
        if (sel >= n) sel = n ? n - 1 : 0;
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        int o = snprintf(sig, sizeof sig, "%d", sel);
        for (int i = 0; i < n; i++) o += snprintf(sig + o, sizeof sig - o, "|%08x%d%d%d%d", g[i].host_id, g[i].players, g[i].racing, g[i].ping / 10, g[i].races);
        if (strcmp(sig, last)) {
            strcpy(last, sig);
            redraw(FALSE);
            const int x = 30, y = 96;
            box(x, y, 580, 264);
            if (steam) snprintf(line, sizeof line, "Public Steam games (version %s), press ENTER to join...", DR_VERSION);
            else snprintf(line, sizeof line, "Looking for LAN games, press ENTER to join...");
            text(TRUE, x + 20, y + 14, line);
            for (int r = 0; r < rows; r++) {
                int i = top + r;
                int ry = y + 40 + r * (steam ? 20 : 22);
                if (i < n) game_row(x, ry, &g[i], i, i == sel, steam, i == sel && !g[i].racing);
                else { snprintf(line, sizeof line, "  %d. -", i + 1); text(FALSE, x + 20, ry, line); }
            }
            if (steam && !n) {
                text(FALSE, x + 20, y + 186, "No games yet: host one with Initialize A New Game,");
                text(FALSE, x + 20, y + 202, "or have a Steam friend invite you (Shift+Tab, Invite).");
            } else if (steam) {
                text(FALSE, x + 20, y + 186, "Games of everybody with this mod version, worldwide.");
                text(FALSE, x + 20, y + 202, "Racing games cannot be joined; the list refreshes itself.");
            } else text(FALSE, x + 20, y + 150, "Games are found automatically on your local network.");
            text(FALSE, x + 20, steam ? y + 222 : y + 166, "Arrows choose, ENTER joins, ESC goes back.");
            presentScreen();
        }
        int k = lobby_key(FALSE);
        if (k == SC_ESC) break;
        if (k == SC_UP && sel > 0) sel--;
        if (k == SC_DOWN && sel + 1 < n) sel++;
        if ((k == SC_ENTER || k == SC_KP_ENTER) && n && !g[sel].racing) {
            dr_log("lan: joining %s's game (%08x)", host_of(&g[sel]), g[sel].host_id);
            if (join_wait(&g[sel])) { net_search(FALSE); return; }
            strcpy(last, "x");
        }
    }
    net_search(FALSE);
    flush_keys();
}

/* ---------------------------------------------------------------- the network page */

static void abort_game(void)
{
    redraw(FALSE);
    box(0xaa, 0xdc, 0x17c, 0x50);                      /* wide enough for the big line */
    big_text("Abort current game?", 0xb4, 0xe8, g_right);
    text(FALSE, 0xb4, 0x10e, "ENTER aborts, ESC cancels.");
    presentScreen();
    flush_keys();
    int k;
    do { menuIdle(); k = getScanCode(); } while (k != SC_ENTER && k != SC_KP_ENTER && k != SC_ESC);
    flush_keys();
    if (k == SC_ESC) return;
    char line[150];
    snprintf(line, sizeof line, "-- %s aborted current netgame.", RACERS[DRIVER_ID].name);
    say(line, 20);                              /* type 20: the others end the netgame too */
    net_flush();
    netgameEnded();
    NETGAME_LEAVE = 0;
    initDrivers();
}

static void lost_check(void)
{
    int s;
    while ((s = net_take_lost()) >= 0) {
        char line[150];
        snprintf(line, sizeof line, "-- Connection to %s lost.", net_peer_name(s));
        chat_push(line, 0);
    }
}

/* an accepted Steam invite on the network page (outside a netgame): connected to Steam, into that game */
static void invite_check(void)
{
    if (!net_has_invite() || (connected() && net_in_session())) return;
    NetGame g;
    if (connected() && net_mode() != NET_STEAM) {                /* in the LAN lobby: not now */
        net_take_invite(&g);
        chat_push("-- Steam invite: leave LAN and choose Steam Game first.", 0);
        return;
    }
    if (!connected() && !lan_connect(NET_STEAM)) { net_take_invite(&g); return; }
    join_game(TRUE);
}

/* ---------------------------------------------------------------- the command line: join or host at start
 * (+connect, +connect_lobby, -host; args.c). The main menu picks Multiplayer Race by itself (main_run_menu), then
 * this does what the player would do on the network page. Whatever fails (no answer, no Steam, a wrong password,
 * Esc in the waiting room) ends on the normal network page, with the reason in the log. */

static void auto_host(void)
{
    BOOL steam = g_args.host_steam;
    if (!lan_connect(steam ? NET_STEAM : NET_LAN)) { dr_log("lan: -host %s: not connected; the network page instead", steam ? "steam" : "lan"); return; }
    NetSettings s; memset(&s, 0, sizeof s);
    s.races = (uint8_t)(g_args.races > 0 ? g_args.races : 3);
    s.money = g_args.money > 0 ? g_args.money : MP_MONEY >= 100 ? MP_MONEY : 1000;
    s.weapons = (uint8_t)(g_args.weapons >= 0 ? g_args.weapons : 1);
    g_fixed_tracks = g_args.ntracks; memcpy(g_fixed, g_args.tracks, sizeof g_fixed);
    g_who = steam ? g_args.who : WHO_ALL;
    if (!steam && g_args.who != WHO_ALL) dr_log("lan: -who is for Steam games, ignored for a LAN game");
    if (steam) steam_lobby_type(g_who);
    net_host_password(g_args.password);
    dr_log("lan: -host %s: %d race(s), $%d, weapons %s, tracks %s%s%s", steam ? "steam" : "lan", s.races, s.money, s.weapons ? "on" : "off",
           g_fixed_tracks ? "given" : "random", steam ? (g_who == WHO_FRIENDS ? ", friends only" : g_who == WHO_PRIVATE ? ", private" : ", public") : "",
           g_args.password[0] ? ", password set" : "");
    if (!host_wait(&s)) dr_log("lan: -host: the waiting room was closed; the network page instead");
    g_fixed_tracks = 0; g_who = WHO_ALL;
    if (steam) steam_lobby_type(WHO_ALL);
    net_host_password(NULL);                     /* games hosted later from the menu are open again */
}

static void auto_connect(void)
{
    if (!lan_connect(NET_LAN)) { dr_log("lan: +connect: not connected to the LAN; the network page instead"); return; }
    NetGame g; memset(&g, 0, sizeof g);
    if (!net_resolve(g_args.target, g_args.port, &g.addr)) {
        dr_log("lan: +connect %s: the address cannot be resolved; the network page instead", g_args.target);
        message_box("Host not found:", g_args.target);
        return;
    }
    g.open = 1; g.ping = -1;
    snprintf(g.persona, sizeof g.persona, "%s", g_args.target);
    snprintf(g.version, sizeof g.version, "%s", DR_VERSION);
    dr_log("lan: +connect: asking %s:%u (UDP, direct)", g_args.target, g_args.port);
    if (!join_wait(&g)) dr_log("lan: +connect %s:%u: not joined; the network page instead", g_args.target, g_args.port);
}

static void auto_lobby(void)
{
    if (!lan_connect(NET_STEAM)) { dr_log("lan: +connect_lobby: Steam is not available; the network page instead"); return; }
    steam_join_lobby(g_args.lobby);
    redraw(FALSE);
    box(0x46, 0xc6, 0x1e2, 0x58);
    big_text("Looking up the Steam game...", 81, 208, g_right);
    text(FALSE, 81, 244, "ESC cancels.");
    presentScreen();
    flush_keys();
    DWORD t0 = GetTickCount();
    const char *why = NULL;
    for (;;) {
        menuIdle();
        if (net_has_invite()) break;
        if ((why = steam_join_lobby_failed()) != NULL) break;
        if (GetTickCount() - t0 > 20000) { why = "no answer from Steam"; break; }
        if (getScanCode() == SC_ESC) { why = "cancelled (Esc)"; break; }
    }
    flush_keys();
    if (!net_has_invite()) {
        dr_log("lan: +connect_lobby %llu: %s; the network page instead", (unsigned long long)g_args.lobby, why);
        message_box("Steam game not found.", "Press any key to continue.");
        return;
    }
    join_game(TRUE);                             /* the game, else the lobby browser */
}

static void auto_run(void)
{
    g_auto = FALSE;
    g_auto_name = TRUE;
    if (g_args.action == ARG_HOST) auto_host();
    else if (g_args.action == ARG_CONNECT) auto_connect();
    else if (g_args.action == ARG_LOBBY) auto_lobby();
    g_auto_name = FALSE;
}

/* dr.exe's main menu asks runMenu(0) for the player's choice (call at 0x43a929): with a join/host on the command
 * line the first answer is Multiplayer Race (1), without showing the menu */
static int __cdecl main_run_menu(int menu)
{
    static BOOL once;
    g_menu_reached = TRUE;
    if (g_auto && !once) {
        once = TRUE;
        dr_log("lan: command line %s: Multiplayer Race", g_args.action == ARG_HOST ? "host" : "join");
        return 1;
    }
    return runMenu(menu);
}

/* the intro, while a command line join/host waits for the main menu: an Esc now and then skips it */
static int intro_skip(SDL_Event *ev)
{
    static DWORD first, last; static int phase;
    DWORD now = GetTickCount();
    if (!first) first = now;
    if (phase == 0 && (now - first < 1000 || now - last < 600)) return 0;
    memset(ev, 0, sizeof *ev);
    ev->key.type = phase == 0 ? SDL_KEYDOWN : SDL_KEYUP; ev->key.state = phase == 0;
    ev->key.keysym.sym = 27; ev->key.keysym.scancode = SC_ESC;
    if (phase == 0) { ev->key.keysym.unicode = 27; phase = 1; } else { phase = 0; last = now; }
    return 1;
}

void __cdecl lan_menu(void)
{
    dr_log("lan: Multiplayer Race -> network page");
    if (g_auto) auto_run();
    for (;;) {
        NETGAME_LEAVE = 0;
        invite_check();
        labels();
        lost_check();
        redraw(FALSE);
        presentScreen();
        g_on_page = TRUE; g_injected = FALSE;
        int r = runMenu(2);
        g_on_page = FALSE;
        dr_log("lan: network page choice %d", r);
        if (NETGAME_LEAVE) continue;             /* the netgame ended or was aborted by someone */
        if (g_injected) { g_injected = FALSE; flush_keys(); continue; }   /* our Esc: an invite (invite_check) */
        BOOL ingame = IS_MULTIPLAYER && net_in_session();
        if (r == 0) { if (ingame) { shopMain(); AFTER_SHOP = 1; } else host_game(); }
        else if (r == 1) { if (ingame) abort_game(); else join_game(FALSE); }
        else if (r == 2) { if (IS_MULTIPLAYER) lan_leave(); else lan_connect(NET_LAN); }
        else if (r == 3) { if (IS_MULTIPLAYER) lan_leave(); else lan_connect(NET_STEAM); }
        else if (r == 7 || r == -1) {
            if (IS_MULTIPLAYER && !ingame) lan_leave();
            break;
        }
    }
    MENU_ROW(2) = 2;
    menuLeave();
}

__attribute__((naked)) static void case_multiplayer(void)
{
    __asm__ volatile("call _lan_menu\n\t"
                     "movl $" STR(CASE_DONE) ", %eax\n\t"
                     "jmp *%eax");
}

static BOOL bytes_are(uintptr_t at, const char *hex)
{
    const uint8_t *p = (const uint8_t *)at;
    char *e;
    for (int i = 0; *hex; i++, hex = e) {
        unsigned long v = strtoul(hex, &e, 16);
        if (e == hex) break;
        if (p[i] != v) return FALSE;
    }
    return TRUE;
}

static void poke(uintptr_t at, const void *src, size_t n)
{
    DWORD old;
    VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, src, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

/* multiplayer is on unless settings.ini says multiplayer=off */
void lan_hook(void)
{
    if (!strcmp(setting("multiplayer", "on"), "off")) {
        dr_log("lan: multiplayer off (settings.ini)%s", g_args.action ? ": the command line join/host is ignored" : "");
        return;
    }
    if (!bytes_are(0x42ccf0, "81 ec 44 01 00 00 53 55 56") ||
        !bytes_are(0x42f4f1, "c6 05 f1 57 44 00 00") || !bytes_are(0x439da0, "c6 05 f1 57 44 00 00") ||
        !bytes_are(0x43a7ae, "c6 05 f1 57 44 00 00") || !bytes_are(0x43abd4, "b3 a9 43 00")) {
        dr_log("lan: dr.exe is not the expected build, multiplayer off");
        return;
    }
    if (!net_patch()) return;
    steam_smoke_start();
    uint8_t one = 1;
    poke((uintptr_t)&MENU_ACTIVE(0, 1), &one, 1);       /* Multiplayer Race enabled ... */
    poke(0x42f4f1 + 6, &one, 1);                         /* ... and the three places that grey it again */
    poke(0x439da0 + 6, &one, 1);
    poke(0x43a7ae + 6, &one, 1);
    uint32_t c = (uint32_t)(uintptr_t)case_multiplayer;
    poke(0x43abd4, &c, 4);                               /* main menu jump table, case 1 */
    dr_log("lan: Multiplayer Race enabled (LAN and Steam)");
    net_join_password(g_args.password);                  /* -password: for every join of this run */
    if (g_args.action) {                                 /* +connect / +connect_lobby / -host: the main menu's choice */
        const uint8_t *p = (const uint8_t *)MAIN_MENU_CALL;
        if (p[0] != 0xe8 || MAIN_MENU_CALL + 5 + *(const int32_t *)(p + 1) != (uintptr_t)runMenu) {
            dr_log("lan: the main menu's runMenu call is not where expected: the command line join/host is ignored");
            return;
        }
        uint8_t call[5] = { 0xe8 };
        int32_t rel = (int32_t)((uintptr_t)main_run_menu - (MAIN_MENU_CALL + 5));
        memcpy(call + 1, &rel, 4);
        poke(MAIN_MENU_CALL, call, 5);
        g_auto = TRUE;
    }
}

/* dr.exe's main(argc, argv) keeps only argv[0..9] (0x45ea20) but all of argc (0x45ea0c): its own switch lookup
 * (0x43abf0) then reads past the copy and crashes when there are more than 9 arguments, which a launcher's
 * command line (+connect, -host ... -password ...) easily has. argc is cut to 10 there: dr.exe's own switches
 * (-window and so on) count only among the first 9 arguments; ours (args.c) are read from the full line. */
static void __attribute__((naked)) main_argc(void)
{
    __asm__ volatile(
        "movl 8(%esp), %eax\n\t"           /* main's argc (above our return address and main's) */
        "cmpl $10, %eax\n\t"
        "jle 1f\n\t"
        "movl $10, %eax\n"
        "1:\n\t"
        "movl %eax, 0x45ea0c\n\t"
        "ret");
}

void args_hook(void)
{
    if (!bytes_are(0x43ace0, "8b 44 24 04 a3 0c ea 45 00")) { dr_log("args: dr.exe is not the expected build, argc not limited"); return; }
    uint8_t c[9] = { 0xe8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90 };
    int32_t rel = (int32_t)((uintptr_t)main_argc - (0x43ace0 + 5));
    memcpy(c + 1, &rel, 4);
    poke(0x43ace0, c, sizeof c);
}
