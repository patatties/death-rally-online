/* net.c - MULTIPLAYER FEASIBILITY SPIKE (branch spike/net, not for release). Off unless DR_NETSPIKE=1 or
 * settings.ini netspike=1. See docs/netcode.md.
 *
 * What it proves:
 *  1. "Multiplayer Race" in the main menu can be enabled again and opens the game's own network page (menu 2,
 *     whose strings and layout are still in dr.exe; only its runner was cut from the port).
 *  2. The game's own message code still works over a transport we supply: the netpages (4 KB ring buffers the
 *     DOS game used between its game logic and the IPX driver) are allocated here, the two transport stubs the
 *     chat message functions call are redirected to UDP, and two instances exchange chat lines written and
 *     parsed by dr.exe itself (0x41ea70 send, 0x41eb80 receive).
 *
 * dr.exe addresses (Steam "Death Rally (Classic)", dr.exe SHA-256 54FE789F...E58C); every patch site is
 * checked against the original bytes first, nothing is patched on another build.
 */
#include "dronline.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- dr.exe: data */
#define MENU_ACTIVE      ((uint8_t *)0x4457f0)        /* [9][9] menu item enabled flags; [0][1] = Multiplayer Race */
#define MENU2_ROW        (*(int *)0x445740)           /* menubox[2].row_i: selected row of the network page */
#define MENU_TEXT(m, i)  ((char *)0x446368 + ((m) * 9 + (i)) * 50)   /* [9][9][50] menu strings */
#define MENU_DRAWN       (*(int *)0x456b9c)
#define SCREEN_PTR       (*(uint8_t **)0x45f038)      /* 640x480 8-bit frame being drawn */
#define BACKGROUND_PTR   (*(uint8_t **)0x461eac)      /* the menu background */
#define IS_MULTIPLAYER   (*(int *)0x45ea04)           /* dRally ___19bd60h */
#define CONNECTION_TYPE  (*(int *)0x45e0a8)           /* 0 none, 1 serial, 2 IPX, 3/4 modem */
typedef struct { uint16_t write_p, read_p; uint8_t data[0x1000]; } NetPage;   /* dRally netpage.h */
#define PAGE_IN          (*(NetPage **)0x45dc24)      /* dRally ___24e4ach: everything received */
#define PAGE_OUT         (*(NetPage **)0x45e064)      /* dRally ___24e4c0h: everything to send */
#define PAGE_PLAYER      ((NetPage **)0x45dc30)       /* dRally ___24cee0h[4]: received, per player slot */

/* ---- dr.exe: functions (all cdecl) */
#define drawMenu     ((void (__cdecl *)(int menu, int active))0x41a880)
#define presentMenu  ((void (__cdecl *)(void))0x41a210)
#define runMenu      ((int (__cdecl *)(int menu))0x42e0b0)
#define menuLeave    ((void (__cdecl *)(void))0x4264e0)
#define sendMessage  ((void (__cdecl *)(const char *buf, int len, int type))0x41ea70)   /* dRally ___23488h */
#define recvMessage  ((int (__cdecl *)(char *buf, int type))0x41eb80)                   /* dRally ___23594h */

#define CASE_DONE 0x43a9b3                             /* main menu: after a case */

int __cdecl SDL_PollEvent(SDL_Event *ev);           /* ours, sdl.c */

static BOOL g_on;
static SOCKET g_sock = INVALID_SOCKET;
static int g_port_base = 0x5000, g_slot = -1;
static uint32_t g_id, g_seq;
static struct { uint32_t id, seq; } g_peers[8];
static int g_npeers;

/* ---------------------------------------------------------------- patching */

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

static void poke_rel32(uintptr_t at, uint8_t op, void *target)   /* E8 call / E9 jmp */
{
    uint8_t b[5]; b[0] = op;
    int32_t rel = (int32_t)((uintptr_t)target - (at + 5));
    memcpy(b + 1, &rel, 4);
    poke(at, b, 5);
}

/* ---------------------------------------------------------------- UDP transport (spike) */

/* One datagram = "DRN1" id seq payload. Peers on one PC: each instance binds the first free port of
 * base..base+7 and sends to all eight on loopback and as broadcast (LAN); duplicates are dropped by seq. */
#pragma pack(push, 1)
typedef struct { char magic[4]; uint32_t id, seq; } Hdr;
#pragma pack(pop)

static BOOL net_open(void)
{
    if (g_sock != INVALID_SOCKET) return TRUE;
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return FALSE;
    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET) return FALSE;
    BOOL yes = TRUE; setsockopt(g_sock, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof yes);
    u_long nb = 1; ioctlsocket(g_sock, FIONBIO, &nb);
    for (int i = 0; i < 8; i++) {
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port_base + i)); a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (!bind(g_sock, (struct sockaddr *)&a, sizeof a)) { g_slot = i; break; }
    }
    if (g_slot < 0) { closesocket(g_sock); g_sock = INVALID_SOCKET; return FALSE; }
    g_id = GetCurrentProcessId() ^ (GetTickCount() << 16);
    dr_log("net: UDP port %d (slot %d), id %08x", g_port_base + g_slot, g_slot, g_id);
    return TRUE;
}

static void net_send(const uint8_t *data, int n)
{
    if (g_sock == INVALID_SOCKET || n <= 0) return;
    uint8_t pkt[sizeof(Hdr) + 0x1000];
    Hdr h = { { 'D', 'R', 'N', '1' }, g_id, ++g_seq };
    memcpy(pkt, &h, sizeof h); memcpy(pkt + sizeof h, data, (size_t)n);
    for (int i = 0; i < 8; i++) {
        if (i == g_slot) continue;
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port_base + i));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sendto(g_sock, (char *)pkt, (int)sizeof h + n, 0, (struct sockaddr *)&a, sizeof a);
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendto(g_sock, (char *)pkt, (int)sizeof h + n, 0, (struct sockaddr *)&a, sizeof a);
    }
}

static void page_write(NetPage *p, uint8_t b) { p->data[p->write_p++ & 0xfff] = b; }

/* receive everything waiting into the game's in-page (the job of dRally ___6168ch's receive half) */
static void __cdecl net_poll(void)
{
    if (g_sock == INVALID_SOCKET || !PAGE_IN) return;
    uint8_t buf[2048];
    for (;;) {
        int n = recv(g_sock, (char *)buf, sizeof buf, 0);
        if (n < (int)sizeof(Hdr)) { if (n == SOCKET_ERROR && WSAGetLastError() != WSAEMSGSIZE) break; continue; }
        Hdr h; memcpy(&h, buf, sizeof h);
        if (memcmp(h.magic, "DRN1", 4) || h.id == g_id) continue;
        int k; for (k = 0; k < g_npeers && g_peers[k].id != h.id; k++) {}
        if (k == g_npeers) {
            if (g_npeers == 8) continue;
            g_peers[g_npeers].id = h.id; g_peers[g_npeers].seq = 0; g_npeers++;
            dr_log("net: new peer %08x", h.id);
        }
        if (h.seq <= g_peers[k].seq) continue;           /* loopback + broadcast copy */
        g_peers[k].seq = h.seq;
        for (int i = sizeof h; i < n; i++) page_write(PAGE_IN, buf[i]);
    }
}

/* send what the game wrote into its out-page, then receive (dRally ___6168ch / ___618c4h) */
static void __cdecl net_flush(void)
{
    NetPage *o = PAGE_OUT;
    if (o && o->read_p != o->write_p) {
        uint8_t tmp[0x1000]; int n = 0;
        while (o->read_p != o->write_p && n < (int)sizeof tmp) tmp[n++] = o->data[o->read_p++ & 0xfff];
        net_send(tmp, n);
    }
    net_poll();
}

static BOOL pages_alloc(void)
{
    if (PAGE_IN) return TRUE;
    NetPage *p[6];
    for (int i = 0; i < 6; i++) if (!(p[i] = calloc(1, sizeof(NetPage)))) return FALSE;
    PAGE_IN = p[0]; PAGE_OUT = p[1];
    for (int i = 0; i < 4; i++) PAGE_PLAYER[i] = p[2 + i];
    return TRUE;
}

/* ---------------------------------------------------------------- the network page */

static void redraw_page(void)
{
    memcpy(SCREEN_PTR + 0xd200, BACKGROUND_PTR + 0xd200, 0xb0e0 * 4);
    drawMenu(0, 0);
    drawMenu(2, 1);
    presentMenu();
}

/* "Network Connection" in the spike: open UDP, then for a few seconds send and receive chat lines through
 * dr.exe's own message code, and show the result in the page itself (rows 3 and 4). */
static void lan_hello(void)
{
    if (!pages_alloc() || !net_open()) { snprintf(MENU_TEXT(2, 3), 50, "LAN: no UDP port"); redraw_page(); return; }
    char line[100], got[100] = "";
    int sent = 0, received = 0;
    snprintf(MENU_TEXT(2, 3), 50, "LAN: port %d, listening...", g_port_base + g_slot);
    redraw_page();
    DWORD end = GetTickCount() + 8000, next = 0;
    while ((int)(GetTickCount() - end) < 0) {
        int was = IS_MULTIPLAYER; IS_MULTIPLAYER = 1;   /* the message functions only work in a netgame */
        if ((int)(GetTickCount() - next) >= 0) {
            memset(line, 0, sizeof line);
            snprintf(line, sizeof line, "hello %d from %08x", ++sent, g_id);
            sendMessage(line, 100, 20);                   /* type 20: a chat line; ends in net_flush */
            next = GetTickCount() + 500;
        }
        char buf[128] = "";
        while (recvMessage(buf, 20)) {                    /* polls (net_poll) and parses the in-page */
            buf[99] = 0;
            received++;
            snprintf(got, sizeof got, "%s", buf);
            dr_log("net: chat line received by dr.exe's own parser: '%s'", buf);
            memset(buf, 0, sizeof buf);
        }
        IS_MULTIPLAYER = was;
        snprintf(MENU_TEXT(2, 3), 50, "LAN: %d peer(s), sent %d, got %d", g_npeers, sent, received);
        snprintf(MENU_TEXT(2, 4), 50, "%s", received ? got : "(nothing received yet)");
        redraw_page();
        SDL_Event ev; while (SDL_PollEvent(&ev)) {}       /* keep the window alive */
        Sleep(30);
    }
    dr_log("net: hello test done: %d peer(s), sent %d, received %d", g_npeers, sent, received);
}

/* main menu case 1, "Multiplayer Race": the network page (dRally menu___1e888h, which the port dropped) */
void __cdecl net_menu(void)
{
    dr_log("net: Multiplayer Race -> network page");
    for (;;) {
        if (!MENU_DRAWN) redraw_page();
        int r = runMenu(2);
        dr_log("net: network page choice %d", r);
        if (r == 2) { lan_hello(); continue; }            /* Network Connection */
        if (r == 7 || r == -1) break;                     /* Previous Menu / Esc */
    }
    MENU2_ROW = 2;
    menuLeave();
}

__attribute__((naked)) static void case_multiplayer(void)
{
    __asm__ volatile("call _net_menu\n\t"
                     "movl $" STR(CASE_DONE) ", %eax\n\t"
                     "jmp *%eax");
}

void net_hook(void)
{
    char v[8] = "";
    g_on = (GetEnvironmentVariableA("DR_NETSPIKE", v, sizeof v) && v[0] == '1') || !strcmp(setting("netspike", "0"), "1");
    if (!g_on) return;
    if (!bytes_are(0x42f4f1, "c6 05 f1 57 44 00 00") || !bytes_are(0x439da0, "c6 05 f1 57 44 00 00") ||
        !bytes_are(0x43a7ae, "c6 05 f1 57 44 00 00") || !bytes_are(0x41eb74, "e9 a7 db 01 00") ||
        !bytes_are(0x41eb90, "e8 8b db 01 00") || !bytes_are(0x43abd4, "b3 a9 43 00")) {
        dr_log("net: dr.exe is not the expected build, network spike off");
        return;
    }
    uint8_t one = 1;
    poke((uintptr_t)&MENU_ACTIVE[1], &one, 1);           /* Multiplayer Race enabled ... */
    poke(0x42f4f1 + 6, &one, 1);                          /* ... and the three places that grey it again */
    poke(0x439da0 + 6, &one, 1);
    poke(0x43a7ae + 6, &one, 1);
    uint32_t c = (uint32_t)(uintptr_t)case_multiplayer;
    poke(0x43abd4, &c, 4);                                /* main menu jump table, case 1 */
    poke_rel32(0x41eb74, 0xE9, (void *)net_flush);        /* send message: flush (was: jmp ret-stub) */
    poke_rel32(0x41eb90, 0xE8, (void *)net_poll);         /* receive message: poll (was: call ret-stub) */
    dr_log("net: SPIKE on: Multiplayer Race enabled, message transport over UDP");
}
