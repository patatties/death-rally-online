/* lan.c - the multiplayer setup screens the 2009 port cut, rebuilt in the game's own style with dr.exe's own
 * menu, box, font and chat functions: "Multiplayer Race" in the main menu opens the network page again.
 *
 * Network page (menu 2):  Initialize A New Game   host a LAN game: settings (menu 4), then the waiting room
 *                         Join An Existing Game   the games found on the LAN (broadcast), join, wait for the start
 *                         LAN Game / Leave LAN    name and face, then the LAN lobby (chat with F1)
 *                         Steam Game              later (phase 3b)
 * In a netgame the first two rows become Continue Current Game / Abort Current Game, as in DOS.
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

/* ---------------------------------------------------------------- drawing helpers */

static void chat_bar(void)
{
    clearRect(0, 0x173, 0x27f, 0x6d);
    drawText(FONT_GREY, PROPS_SMALL, "press   to enter chat mode", 0x390a3);
    drawText(FONT_WHITE, PROPS_SMALL, "F1", 0x390d9);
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
}

static void chat_show(void) { drawChat(); presentBottom(); }

static void say(const char *line, int type)       /* a chat line here and to everybody (game message) */
{
    chat_push(line, 0);
    char buf[100] = "";
    snprintf(buf, sizeof buf, "%s", line);
    sendMessage(buf, (int)strlen(buf) + 1, type);
}

static void text(BOOL white, int x, int y, const char *s) { drawText(white ? FONT_WHITE : FONT_GREY, PROPS_SMALL, s, AT(x, y)); }

static void flush_keys(void) { while (getScanCode()) {} while (getAscii()) {} }

static void message_box(const char *l1, const char *l2)
{
    redraw(FALSE);
    drawBox(0x46, 0xc6, 0x1e2, 0x58, 1);
    drawText(FONT_BIG, PROPS_BIG, l1, AT(81, 208));
    if (l2) drawText(FONT_BIG, PROPS_BIG, l2, AT(81, 240));
    presentScreen();
    flush_keys();
    DWORD t0 = GetTickCount();
    for (;;) { menuIdle(); int k = getScanCode(); if (k || GetTickCount() - t0 > 15000) break; }
    flush_keys();
}

/* ---------------------------------------------------------------- page state */

static void labels(void)
{
    BOOL connected = IS_MULTIPLAYER && CONNECTION_TYPE == 2;
    BOOL ingame = connected && net_in_session();
    strcpy(MENU_TEXT(2, 0), ingame ? "Continue Current Game" : "Initialize A New Game");
    strcpy(MENU_TEXT(2, 1), ingame ? "Abort Current Game" : "Join An Existing Game");
    strcpy(MENU_TEXT(2, 2), connected ? "Leave LAN" : "LAN Game");
    strcpy(MENU_TEXT(2, 3), "Steam Game (coming)");
    for (int i = 4; i < 7; i++) MENU_TEXT(2, i)[0] = 0;
    strcpy(MENU_TEXT(2, 7), "Previous Menu");
    MENU_ACTIVE(2, 0) = MENU_ACTIVE(2, 1) = (uint8_t)connected;
    MENU_ACTIVE(2, 2) = (uint8_t)!ingame;
    for (int i = 3; i < 7; i++) MENU_ACTIVE(2, i) = 0;
    MENU_ACTIVE(2, 7) = 1;
    int r = MENU_ROW(2);
    if (r < 0 || r > 7 || !MENU_ACTIVE(2, r)) MENU_ROW(2) = connected ? 0 : 2;
}

static void lan_connect(void)
{
    drawMenu(2, 0);
    int colour = RACERS[DRIVER_ID].color;
    if (!nameDialog(0)) return;
    initDrivers();
    RACERS[DRIVER_ID].color = colour;
    afterNameSetup();
    if (!net_init()) { message_box("No free network port!", "Press any key to continue."); return; }
    net_set_name(RACERS[DRIVER_ID].name);
    net_lobby(TRUE);
    IS_MULTIPLAYER = 1; CONNECTION_TYPE = 2; NET_CHANNEL = 0;
    redraw(FALSE);
    drawBox(0x4b, 0xc6, 0x1ae, 0x38, 1);
    drawText(FONT_BIG, PROPS_BIG, "Connection established!", AT(86, 208));
    presentScreen();
    chat_push("", 0);
    chat_push("-- Connecting to Death Rally multiplayer (LAN).", 0);
    char buf[128] = "";
    sendMessage(buf, 0, 7);                     /* who is there? (answered with type 8) */
    for (int i = 0; i < 30; i++) {
        menuIdle();
        memset(buf, 0, sizeof buf);
        if (recvMessage(buf, 8)) { buf[99] = 0; chat_push(buf, 0); }
    }
    snprintf(buf, sizeof buf, "-- %s has joined to Death Rally.", RACERS[DRIVER_ID].name);
    say(buf, 6);
    dr_log("lan: connected to the LAN lobby as '%s'", RACERS[DRIVER_ID].name);
    MENU_ROW(2) = 0;
    flush_keys();
}

static void lan_leave(void)
{
    char buf[100];
    snprintf(buf, sizeof buf, "-- %s has left from Death Rally.", RACERS[DRIVER_ID].name);
    say(buf, 6);
    net_close_all();
    IS_MULTIPLAYER = 0; CONNECTION_TYPE = 0;
    MENU_ROW(2) = 2;
    dr_log("lan: left the LAN lobby");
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

static void pick_tracks(NetSettings *s)
{
    char v[64] = "";
    if (GetEnvironmentVariableA("DR_LAN_TRACKS", v, sizeof v) && v[0]) {   /* tests: fixed tracks "3,7,1" */
        char *p = v;
        for (int i = 0; i < 9; i++) { s->tracks[i] = (uint8_t)(atoi(p) % 18); char *c = strchr(p, ','); if (c) p = c + 1; }
        return;
    }
    srand(GetTickCount());
    for (int i = 0; i < 9; i++) {
        int t, again;
        do { t = rand() % 18; again = 0; for (int k = 0; k < i && k < 18; k++) if (s->tracks[k] == t) again = 1; } while (again);
        s->tracks[i] = (uint8_t)t;
    }
}

/* the waiting room: who has joined; Enter starts (2+ players), Esc closes. TRUE: the game started */
static BOOL host_wait(NetSettings *s)
{
    pick_tracks(s);
    if (!net_host_open(s)) return FALSE;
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
            drawBox(x, y, 440, 256, 1);
            snprintf(line, sizeof line, "%s's game", RACERS[DRIVER_ID].name); text(TRUE, x + 20, y + 16, line);
            snprintf(line, sizeof line, "%d race(s), money $%d, weapons %s", s->races, s->money, s->weapons ? "on" : "off");
            text(FALSE, x + 20, y + 36, line);
            text(FALSE, x + 20, y + 52, "Players:");
            for (int i = 0; i < NET_MAXP; i++) {
                snprintf(line, sizeof line, "%d. %s", i + 1, i < n ? m[i].name : "");
                text(i < n, x + 40, y + 72 + i * 18, line);
            }
            text(TRUE, x + 20, y + 160, "Press ENTER when all players have arrived");
            text(TRUE, x + 20, y + 176, "or press ESC to close your game.");
            text(FALSE, x + 20, y + 200, n < 2 ? "Waiting for players on the LAN..." : "Ready to start.");
            presentScreen();
            dr_log("lan: waiting room: %d player(s)", n);
        }
        int k = getScanCode();
        if (k == SC_ESC) break;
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

static int compatible(const NetGame *g) { return !strcmp(g->version, DR_VERSION); }

/* after asking: the roster until the host starts; TRUE: the game started */
static BOOL join_wait(const NetGame *g)
{
    net_join(g->host_id);
    char line[150]; NetMember m[NET_MAXP]; int last = -1;
    flush_keys();
    DWORD t0 = GetTickCount();
    for (;;) {
        menuIdle();
        int st = net_join_state();
        if (st == NJ_STARTED) break;
        if (st == NJ_CLOSED || (st == NJ_ASKING && GetTickCount() - t0 > 8000)) {
            net_join_leave();
            message_box("The game was closed or is full.", "Press any key to continue.");
            return FALSE;
        }
        int n = net_members(m);
        int sig = st * 16 + n;
        if (sig != last) {
            last = sig;
            redraw(FALSE);
            const int x = 100, y = 104;
            drawBox(x, y, 440, 256, 1);
            snprintf(line, sizeof line, "%s's game", g->host); text(TRUE, x + 20, y + 16, line);
            snprintf(line, sizeof line, "%d race(s), money $%d, weapons %s", g->races, g->money, g->weapons ? "on" : "off");
            text(FALSE, x + 20, y + 36, line);
            text(FALSE, x + 20, y + 52, "Players:");
            for (int i = 0; i < NET_MAXP; i++) {
                snprintf(line, sizeof line, "%d. %s", i + 1, i < n ? m[i].name : "");
                text(i < n, x + 40, y + 72 + i * 18, line);
            }
            snprintf(line, sizeof line, st == NJ_IN ? "Waiting for %s to start the game." : "Asking %s to join...", g->host);
            text(TRUE, x + 20, y + 160, line);
            text(TRUE, x + 20, y + 176, "Press ESC to leave.");
            presentScreen();
        }
        if (getScanCode() == SC_ESC) { net_join_leave(); flush_keys(); return FALSE; }
    }
    flush_keys();
    game_start();
    return TRUE;
}

static void join_game(void)
{
    net_search(TRUE);
    int sel = 0;
    char line[150], sig[600], last[600] = "x";
    flush_keys();
    for (;;) {
        menuIdle();
        NetGame all[16], g[4]; int na = net_games(all, 16), n = 0;
        for (int i = 0; i < na && n < 4; i++) if (all[i].open && compatible(&all[i])) g[n++] = all[i];
        if (sel >= n) sel = n ? n - 1 : 0;
        int o = snprintf(sig, sizeof sig, "%d", sel);
        for (int i = 0; i < n; i++) o += snprintf(sig + o, sizeof sig - o, "|%08x%d", g[i].host_id, g[i].players);
        if (strcmp(sig, last)) {
            strcpy(last, sig);
            redraw(FALSE);
            const int x = 40, y = 96;
            drawBox(x, y, 560, 264, 1);
            text(TRUE, x + 20, y + 14, "Looking for LAN games, press ENTER to join...");
            for (int i = 0; i < 4; i++) {
                if (i < n) snprintf(line, sizeof line, "%s%d. %s's game  %d/4 players, %d race%s, $%d, weapons %s",
                                    i == sel ? "> " : "  ", i + 1, g[i].host, g[i].players, g[i].races, g[i].races == 1 ? "" : "s",
                                    g[i].money, g[i].weapons ? "on" : "off");
                else snprintf(line, sizeof line, "  %d. -", i + 1);
                text(i == sel && i < n, x + 20, y + 44 + i * 22, line);
            }
            text(FALSE, x + 20, y + 150, "Games are found automatically on your local network.");
            text(FALSE, x + 20, y + 166, "Arrows choose, ENTER joins, ESC goes back.");
            presentScreen();
        }
        int k = getScanCode();
        if (k == SC_ESC) break;
        if (k == SC_UP && sel > 0) sel--;
        if (k == SC_DOWN && sel + 1 < n) sel++;
        if ((k == SC_ENTER || k == SC_KP_ENTER) && n) {
            dr_log("lan: joining %s's game (%08x)", g[sel].host, g[sel].host_id);
            if (join_wait(&g[sel])) return;
            strcpy(last, "x");
        }
    }
    flush_keys();
}

/* ---------------------------------------------------------------- the network page */

static void abort_game(void)
{
    redraw(FALSE);
    drawBox(0xaa, 0xdc, 0x12c, 0x50, 1);
    drawText(FONT_BIG, PROPS_BIG, "Abort current game?", AT(0xb4, 0xe8));
    drawText(FONT_GREY, PROPS_SMALL, "ENTER aborts, ESC cancels.", AT(0xb4, 0x10e));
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

void __cdecl lan_menu(void)
{
    dr_log("lan: Multiplayer Race -> network page");
    for (;;) {
        NETGAME_LEAVE = 0;
        labels();
        lost_check();
        redraw(FALSE);
        presentScreen();
        int r = runMenu(2);
        dr_log("lan: network page choice %d", r);
        if (NETGAME_LEAVE) continue;             /* the netgame ended or was aborted by someone */
        BOOL ingame = IS_MULTIPLAYER && net_in_session();
        if (r == 0) { if (ingame) { shopMain(); AFTER_SHOP = 1; } else host_game(); }
        else if (r == 1) { if (ingame) abort_game(); else join_game(); }
        else if (r == 2) { if (IS_MULTIPLAYER) lan_leave(); else lan_connect(); }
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
    if (!strcmp(setting("multiplayer", "on"), "off")) { dr_log("lan: multiplayer off (settings.ini)"); return; }
    if (!bytes_are(0x42f4f1, "c6 05 f1 57 44 00 00") || !bytes_are(0x439da0, "c6 05 f1 57 44 00 00") ||
        !bytes_are(0x43a7ae, "c6 05 f1 57 44 00 00") || !bytes_are(0x43abd4, "b3 a9 43 00")) {
        dr_log("lan: dr.exe is not the expected build, multiplayer off");
        return;
    }
    if (!net_patch()) return;
    uint8_t one = 1;
    poke((uintptr_t)&MENU_ACTIVE(0, 1), &one, 1);       /* Multiplayer Race enabled ... */
    poke(0x42f4f1 + 6, &one, 1);                         /* ... and the three places that grey it again */
    poke(0x439da0 + 6, &one, 1);
    poke(0x43a7ae + 6, &one, 1);
    uint32_t c = (uint32_t)(uintptr_t)case_multiplayer;
    poke(0x43abd4, &c, 4);                               /* main menu jump table, case 1 */
    dr_log("lan: Multiplayer Race enabled (LAN)");
}
