/* net.c - LAN multiplayer transport: dr.exe's own network game logic over UDP.
 *
 * dr.exe still has the DOS multiplayer logic (lobby chat, race state exchange, results); the 2009 port cut the
 * IPX layer under it into two empty stubs (0x43c720 "ret", 0x43c4b0 "return 0") and never allocated the
 * netpages (4 KB rings between the game logic and the driver). This file supplies that layer:
 *
 *  - netpages and our own "IPX address", allocated here;
 *  - the transport call sites of dr.exe redirected to our functions (every site checked against the
 *    original bytes first): flush (send what the game wrote into the out-page), poll (received bytes into
 *    the in-page, or into the per-player pages during a race), send one byte (the per-tick control byte),
 *    the barrier (all machines exchange a record and wait for each other) and the sort that hands the
 *    records out, reset/wait;
 *  - UDP underneath, run by a background thread (so a peer that is loading a track still acks and stays
 *    alive): LAN broadcast discovery of hosted games, a broadcast lobby for chat, and inside a netgame a
 *    reliable, ordered stream per peer (sequence numbers, cumulative acks, resend), so the byte stream each
 *    machine sees is exactly what the DOS game expected from IPX on a quiet LAN.
 *
 * The setup screens (host/join, the network page) are in lan.c. See docs/netcode.md.
 */
#include "dronline.h"
#include "drgame.h"
#include "net.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- protocol */

#define PROTO 1                         /* bump when the wire format changes: other versions are not listed */
enum { T_LOBBY = 1, T_ADVERT, T_JOIN, T_ROSTER, T_LEAVE, T_CLOSED, T_START, T_START_ACK, T_DATA, T_ACK };
enum { K_BYTES = 0, K_BARRIER = 1 };

#pragma pack(push, 1)
typedef struct { char magic[3]; uint8_t proto, type, pad[3]; uint32_t from, to; } Hdr;
typedef struct { Hdr h; uint32_t seq; uint8_t data[1]; } PktLobby;
typedef struct { Hdr h; char name[12]; uint8_t players, open, races, weapons; int32_t money; char version[16]; } PktAdvert;
typedef struct { Hdr h; char name[12]; } PktJoin;
typedef struct { Hdr h; uint8_t n, pad[3]; uint32_t ids[NET_MAXP]; char names[NET_MAXP][12]; } PktRoster;
typedef struct { uint32_t ip; uint16_t port; } WireAddr;
typedef struct { Hdr h; NetSettings s; uint8_t n, pad[3]; uint32_t ids[NET_MAXP]; char names[NET_MAXP][12]; WireAddr addr[NET_MAXP]; } PktStart;
typedef struct { Hdr h; uint32_t seq, ack; uint8_t kind; uint16_t len; uint8_t data[1]; } PktData;
typedef struct { Hdr h; uint32_t ack; } PktAck;
#pragma pack(pop)

#define MAXDATA 1200                    /* payload of one reliable packet */
#define TXWIN 1024                      /* unacked packets per peer */
#define RXWIN 256                       /* out-of-order packets kept per peer */
#define QSZ (256 * 1024)                /* delivered bytes per peer, waiting for the game */
#define RTO_MS 120
#define LOST_MS 10000
#define PRESTART_TIMEOUT_MS 6000

typedef struct { uint32_t seq; DWORD sent; uint16_t len; uint8_t kind; uint8_t data[MAXDATA]; } TxPkt;
typedef struct { uint32_t seq; uint16_t len; uint8_t kind; uint8_t data[MAXDATA]; } RxPkt;

typedef struct {
    uint32_t id;
    char name[12];
    struct sockaddr_in addr;
    BOOL lost, lost_reported;
    DWORD last_rx;
    uint32_t tx_next, tx_acked;         /* next seq to assign; all seq <= tx_acked are acked */
    TxPkt *tx;                          /* [TXWIN] by seq % TXWIN */
    uint32_t rx_next;                   /* next seq expected */
    RxPkt *rxo;                         /* [RXWIN] by seq % RXWIN */
    uint8_t *q; uint32_t q_r, q_w;      /* delivered netpage bytes */
} Peer;

/* a barrier instance: every machine sends one record, numbered by the count of barriers done before */
#define BAR_SLOTS 8
typedef struct { uint32_t seq; BOOL have[NET_MAXP]; uint16_t len[NET_MAXP]; uint8_t data[NET_MAXP][0x400]; } BarSlot;

static CRITICAL_SECTION g_cs;
static SOCKET g_sock = INVALID_SOCKET;
static volatile BOOL g_quit;
static int g_port_base = 20480, g_slot = -1;   /* 20480 = 0x5000, the DOS game's IPX socket */
static BOOL g_loopback_only;                    /* tests: bind 127.0.0.1, no broadcast (no firewall prompt) */
static uint32_t g_id;
static char g_name[12];

/* lobby: broadcast chat bytes, everybody on the LAN who chose "LAN Game" */
static BOOL g_lobby;
static uint32_t g_lobby_seq;
static struct { uint32_t id, seq; } g_lobby_seen[32];
static uint8_t *g_lobby_q; static uint32_t g_lobby_r, g_lobby_w;

/* hosting / joining (before the start) */
static int g_role;                              /* 0 none, 1 host, 2 joiner */
static NetSettings g_host_settings;
static NetMember g_members[NET_MAXP]; static int g_nmembers;   /* host: [0] = us; joiner: roster from host */
static uint32_t g_join_host; static struct sockaddr_in g_join_addr;
static int g_join_state;                        /* NJ_* */
static DWORD g_join_last;
static NetGame g_games[16]; static int g_ngames;
static PktStart g_start_pkt; static BOOL g_start_acked[NET_MAXP];

/* the netgame session */
static BOOL g_session;
static int g_my_slot, g_count;                  /* slots 0..count-1 in roster order (host = 0) */
static Peer g_peer[NET_MAXP];                   /* by slot; g_peer[g_my_slot] unused */
static NetSettings g_settings;
static BarSlot g_bar[BAR_SLOTS];
static uint32_t g_bar_seq;                      /* barriers completed */
static BOOL g_bar_active;
static int g_bar_done_slot = -1;                /* the slot of the last completed barrier (for the sort) */
static uint8_t g_last_rec[NET_MAXP][0x400]; static uint16_t g_last_len[NET_MAXP];   /* lost peers */

static uint32_t g_stat_tx, g_stat_rx, g_stat_resend;
static int g_race_tx, g_race_rx[4];                  /* race traffic, logged every 10 s */
static BOOL g_race_new;                              /* a race is about to start (GO barrier) */

/* ---------------------------------------------------------------- socket */

static void hdr(Hdr *h, int type, uint32_t to)
{
    memcpy(h->magic, "DRL", 3); h->proto = PROTO; h->type = (uint8_t)type;
    h->pad[0] = h->pad[1] = h->pad[2] = 0; h->from = g_id; h->to = to;
}

static void send_to(const struct sockaddr_in *a, const void *p, int n)
{
    if (g_sock != INVALID_SOCKET) sendto(g_sock, (const char *)p, n, 0, (const struct sockaddr *)a, sizeof *a);
}

/* to every instance on this PC (loopback, the 8 ports) and on the LAN (broadcast) */
static void send_all_ports(const void *p, int n)
{
    for (int i = 0; i < 8; i++) {
        if (i == g_slot) continue;
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port_base + i));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        send_to(&a, p, n);
        if (!g_loopback_only) { a.sin_addr.s_addr = htonl(INADDR_BROADCAST); send_to(&a, p, n); }
    }
}

static BOOL is_loopback(const struct sockaddr_in *a) { return (ntohl(a->sin_addr.s_addr) >> 24) == 127; }

static DWORD WINAPI net_thread(void *arg);

BOOL net_open(void)
{
    if (g_sock != INVALID_SOCKET) return TRUE;
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return FALSE;
    char v[16] = "";
    if (GetEnvironmentVariableA("DR_LAN_PORT", v, sizeof v) && atoi(v) > 1024) g_port_base = atoi(v);
    else if (atoi(setting("lan_port", "0")) > 1024) g_port_base = atoi(setting("lan_port", "0"));
    g_loopback_only = env_is("DR_LAN_LOOPBACK", "1");
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return FALSE;
    BOOL yes = TRUE; setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof yes);
    int buf = 1 << 20; setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&buf, sizeof buf);
    /* no WSAECONNRESET on a UDP socket after sending to a closed port (Windows reports ICMP that way) */
    DWORD off = FALSE, br = 0; WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, NULL, 0, &br, NULL, NULL);
    for (int i = 0; i < 8; i++) {
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port_base + i));
        a.sin_addr.s_addr = htonl(g_loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
        if (!bind(s, (struct sockaddr *)&a, sizeof a)) { g_slot = i; break; }
    }
    if (g_slot < 0) { closesocket(s); dr_log("net: no free UDP port in %d..%d", g_port_base, g_port_base + 7); return FALSE; }
    g_sock = s;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    g_id = (uint32_t)(t.QuadPart ^ (GetCurrentProcessId() << 16) ^ GetTickCount());
    if (!g_id) g_id = 1;
    if (!g_lobby_q) g_lobby_q = malloc(QSZ);
    g_quit = FALSE;
    HANDLE th = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    if (th) CloseHandle(th);
    dr_log("net: UDP port %d%s, id %08x", g_port_base + g_slot, g_loopback_only ? " (loopback only)" : "", g_id);
    return TRUE;
}

uint32_t net_id(void) { return g_id; }
void net_set_name(const char *name) { snprintf(g_name, sizeof g_name, "%s", name); }

/* ---------------------------------------------------------------- reliable streams (session) */

static void peer_free(Peer *p) { free(p->tx); free(p->rxo); free(p->q); memset(p, 0, sizeof *p); }

static void q_put(uint8_t *q, uint32_t *w, uint32_t r, const uint8_t *d, int n)
{
    for (int i = 0; i < n; i++) {
        if (*w - r >= QSZ) return;      /* full: the game has not read for minutes; drop */
        q[(*w)++ % QSZ] = d[i];
    }
}

static void send_ack(Peer *p)
{
    PktAck a; hdr(&a.h, T_ACK, p->id); a.ack = p->rx_next - 1;
    send_to(&p->addr, &a, sizeof a);
}

static void tx_send(Peer *p, TxPkt *t)
{
    uint8_t buf[sizeof(PktData) + MAXDATA];
    PktData *d = (PktData *)buf;
    hdr(&d->h, T_DATA, p->id);
    d->seq = t->seq; d->ack = p->rx_next - 1; d->kind = t->kind; d->len = t->len;
    memcpy(d->data, t->data, t->len);
    send_to(&p->addr, buf, (int)(offsetof(PktData, data) + t->len));
    t->sent = GetTickCount();
}

/* caller holds g_cs */
static void bar_store(int slot, const uint8_t *rec, int n);

static void deliver(Peer *p, int slot, int kind, const uint8_t *d, int n)
{
    if (kind == K_BYTES) q_put(p->q, &p->q_w, p->q_r, d, n);
    else if (kind == K_BARRIER) bar_store(slot, d, n);
    g_stat_rx++;
}

static void on_data(int slot, const PktData *d, int n)
{
    Peer *p = &g_peer[slot];
    if (n < (int)offsetof(PktData, data) || d->len > MAXDATA || (int)offsetof(PktData, data) + d->len > n) return;
    /* ack of our packets */
    if ((int32_t)(d->ack - p->tx_acked) > 0 && (int32_t)(d->ack - p->tx_next) < 0) p->tx_acked = d->ack;
    uint32_t s = d->seq;
    if ((int32_t)(s - p->rx_next) < 0) { send_ack(p); return; }          /* duplicate */
    if (s - p->rx_next >= RXWIN) return;                                 /* too far ahead */
    if (s == p->rx_next) {
        deliver(p, slot, d->kind, d->data, d->len);
        p->rx_next++;
        for (;;) {                                                      /* buffered successors */
            RxPkt *r = &p->rxo[p->rx_next % RXWIN];
            if (r->kind == 0xff || r->seq != p->rx_next) break;
            deliver(p, slot, r->kind, r->data, r->len);
            r->seq = 0; r->kind = 0xff;
            p->rx_next++;
        }
    } else {
        RxPkt *r = &p->rxo[s % RXWIN];
        r->seq = s; r->len = d->len; r->kind = d->kind; memcpy(r->data, d->data, d->len);
    }
    send_ack(p);
}

/* game thread: queue one reliable packet to one peer; waits (pumping) while its window is full */
static void rel_send(int slot, int kind, const uint8_t *data, int n)
{
    Peer *p = &g_peer[slot];
    DWORD t0 = GetTickCount();
    for (;;) {
        EnterCriticalSection(&g_cs);
        if (p->lost || !p->tx) { LeaveCriticalSection(&g_cs); return; }
        if (p->tx_next - p->tx_acked <= TXWIN - 1) break;
        LeaveCriticalSection(&g_cs);
        if (GetTickCount() - t0 > 3000) {
            EnterCriticalSection(&g_cs); p->lost = TRUE; LeaveCriticalSection(&g_cs);
            dr_log("net: %s does not take our data (window full): lost", p->name);
            return;
        }
        Sleep(1);
    }
    TxPkt *t = &p->tx[p->tx_next % TXWIN];
    t->seq = p->tx_next++; t->kind = (uint8_t)kind; t->len = (uint16_t)n; memcpy(t->data, data, n);
    tx_send(p, t);
    g_stat_tx++;
    LeaveCriticalSection(&g_cs);
}

static void session_send(int kind, const uint8_t *data, int n)
{
    for (int off = 0; off < n; off += MAXDATA) {
        int len = n - off > MAXDATA ? MAXDATA : n - off;
        for (int s = 0; s < g_count; s++) if (s != g_my_slot) rel_send(s, kind, data + off, len);
    }
}

static void my_address(int slot, uint32_t id, uint8_t out[10]);
static void session_begin(const PktStart *st, int my_slot, const struct sockaddr_in *host_addr)
{
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < NET_MAXP; i++) peer_free(&g_peer[i]);
    g_count = st->n; g_my_slot = my_slot; g_settings = st->s;
    memset(g_bar, 0, sizeof g_bar);
    for (int i = 0; i < BAR_SLOTS; i++) g_bar[i].seq = 0xffffffff;
    g_bar_seq = 0; g_bar_active = FALSE; g_bar_done_slot = -1;
    memset(g_last_len, 0, sizeof g_last_len);
    for (int i = 0; i < g_count; i++) {
        Peer *p = &g_peer[i];
        p->id = st->ids[i];
        memcpy(p->name, st->names[i], 11);
        if (i == my_slot) continue;
        p->addr.sin_family = AF_INET;
        p->addr.sin_addr.s_addr = st->addr[i].ip; p->addr.sin_port = st->addr[i].port;
        /* the host saw this member on loopback: it runs on the host's PC, which we reach at host_addr */
        if (host_addr && is_loopback(&p->addr) && !is_loopback(host_addr)) p->addr.sin_addr = host_addr->sin_addr;
        p->tx = calloc(TXWIN, sizeof(TxPkt)); p->rxo = calloc(RXWIN, sizeof(RxPkt)); p->q = malloc(QSZ);
        for (int k = 0; k < RXWIN; k++) p->rxo[k].kind = 0xff;
        p->tx_next = 1; p->tx_acked = 0; p->rx_next = 1;
        p->last_rx = GetTickCount();
    }
    g_session = TRUE;
    if (OWN_ADDR_PTR) my_address(my_slot, g_id, OWN_ADDR_PTR);   /* what the pre-race barrier sends */
    LeaveCriticalSection(&g_cs);
    dr_log("net: netgame session: %d players, we are slot %d", g_count, my_slot);
}

void net_session_end(void)
{
    if (!g_session) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].tx) { PktJoin l; hdr(&l.h, T_LEAVE, g_peer[i].id); memcpy(l.name, g_name, 12); send_to(&g_peer[i].addr, &l, sizeof l); }
    g_session = FALSE;
    for (int i = 0; i < NET_MAXP; i++) peer_free(&g_peer[i]);
    g_role = 0; g_nmembers = 0;
    g_lobby_r = g_lobby_w;                       /* lobby lines from during the netgame are old news */
    LeaveCriticalSection(&g_cs);
    dr_log("net: netgame session ended (sent %u, received %u packets, %u resends)", g_stat_tx, g_stat_rx, g_stat_resend);
}

BOOL net_in_session(void) { return g_session; }
int net_my_slot(void) { return g_my_slot; }
int net_count(void) { return g_count; }
const NetSettings *net_settings(void) { return &g_settings; }
const char *net_peer_name(int slot) { return slot >= 0 && slot < NET_MAXP ? g_peer[slot].name : ""; }

/* a peer that went silent: reported once to the game (chat line), counted as present at barriers */
int net_take_lost(void)
{
    int r = -1;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_count && r < 0; i++)
        if (i != g_my_slot && g_peer[i].lost && !g_peer[i].lost_reported) { g_peer[i].lost_reported = TRUE; r = i; }
    LeaveCriticalSection(&g_cs);
    return r;
}

/* ---------------------------------------------------------------- lobby, hosting, joining */

void net_lobby(BOOL on)
{
    if (on && !net_open()) return;
    g_lobby = on;
    if (!on) { EnterCriticalSection(&g_cs); g_lobby_r = g_lobby_w; LeaveCriticalSection(&g_cs); }
}

static int member_index(uint32_t id) { for (int i = 0; i < g_nmembers; i++) if (g_members[i].id == id) return i; return -1; }

BOOL net_host_open(const NetSettings *s)
{
    if (!net_open()) return FALSE;
    EnterCriticalSection(&g_cs);
    g_host_settings = *s;
    g_nmembers = 1;
    memset(g_members, 0, sizeof g_members);
    g_members[0].id = g_id; memcpy(g_members[0].name, g_name, 12);
    g_role = 1;
    LeaveCriticalSection(&g_cs);
    dr_log("net: hosting: %d races, money %d, weapons %d", s->races, s->money, s->weapons);
    return TRUE;
}

int net_members(NetMember *out)
{
    EnterCriticalSection(&g_cs);
    int n = g_nmembers;
    memcpy(out, g_members, sizeof g_members);
    LeaveCriticalSection(&g_cs);
    return n;
}

void net_host_close(void)
{
    EnterCriticalSection(&g_cs);
    for (int i = 1; i < g_nmembers; i++) { Hdr h; hdr(&h, T_CLOSED, g_members[i].id); for (int k = 0; k < 3; k++) send_to(&g_members[i].addr, &h, sizeof h); }
    g_role = 0; g_nmembers = 0;
    LeaveCriticalSection(&g_cs);
    dr_log("net: hosted game closed");
}

/* host: everybody in the roster gets the start (repeated until acked); then the session runs */
BOOL net_host_start(const NetSettings *s)
{
    EnterCriticalSection(&g_cs);
    PktStart *st = &g_start_pkt;
    memset(st, 0, sizeof *st);
    st->s = *s; st->n = (uint8_t)g_nmembers;
    for (int i = 0; i < g_nmembers; i++) {
        st->ids[i] = g_members[i].id; memcpy(st->names[i], g_members[i].name, 12);
        st->addr[i].ip = g_members[i].addr.sin_addr.s_addr; st->addr[i].port = g_members[i].addr.sin_port;
    }
    memset(g_start_acked, 0, sizeof g_start_acked);
    g_start_acked[0] = TRUE;
    g_role = 3;                          /* starting: the thread repeats the start */
    LeaveCriticalSection(&g_cs);
    DWORD t0 = GetTickCount();
    for (;;) {
        EnterCriticalSection(&g_cs);
        BOOL all = TRUE;
        for (int i = 1; i < st->n; i++) if (!g_start_acked[i]) all = FALSE;
        LeaveCriticalSection(&g_cs);
        if (all) break;
        if (GetTickCount() - t0 > 5000) { dr_log("net: not every player acked the start, going on"); break; }
        Sleep(10);
    }
    session_begin(st, 0, NULL);
    EnterCriticalSection(&g_cs); g_role = 0; LeaveCriticalSection(&g_cs);
    return TRUE;
}

int net_games(NetGame *out, int max)
{
    EnterCriticalSection(&g_cs);
    int n = 0;
    for (int i = 0; i < g_ngames; i++)
        if (GetTickCount() - g_games[i].seen < 2500 && n < max) out[n++] = g_games[i];
    LeaveCriticalSection(&g_cs);
    return n;
}

void net_search(BOOL on) { if (on) net_open(); }

BOOL net_join(uint32_t host)
{
    EnterCriticalSection(&g_cs);
    int k; for (k = 0; k < g_ngames && g_games[k].host_id != host; k++) {}
    if (k == g_ngames) { LeaveCriticalSection(&g_cs); return FALSE; }
    g_join_host = host; g_join_addr = g_games[k].addr;
    g_join_state = NJ_ASKING; g_join_last = GetTickCount();
    g_nmembers = 0;
    g_role = 2;
    PktJoin j; hdr(&j.h, T_JOIN, host); memcpy(j.name, g_name, 12);
    send_to(&g_join_addr, &j, sizeof j);
    LeaveCriticalSection(&g_cs);
    dr_log("net: asking to join %08x", host);
    return TRUE;
}

int net_join_state(void) { return g_join_state; }

void net_join_leave(void)
{
    EnterCriticalSection(&g_cs);
    if (g_role == 2) { PktJoin l; hdr(&l.h, T_LEAVE, g_join_host); memcpy(l.name, g_name, 12); for (int k = 0; k < 3; k++) send_to(&g_join_addr, &l, sizeof l); }
    g_role = 0; g_join_state = NJ_NONE; g_nmembers = 0;
    LeaveCriticalSection(&g_cs);
}

/* ---------------------------------------------------------------- the network thread */

static void on_packet(const uint8_t *buf, int n, const struct sockaddr_in *from)
{
    if (n < (int)sizeof(Hdr)) return;
    const Hdr *h = (const Hdr *)buf;
    if (memcmp(h->magic, "DRL", 3) || h->proto != PROTO || h->from == g_id) return;
    if (h->to && h->to != g_id) return;
    switch (h->type) {
    case T_LOBBY: {
        if (!g_lobby || g_session || n < (int)offsetof(PktLobby, data)) return;
        const PktLobby *l = (const PktLobby *)buf;
        int k, free_k = -1;
        for (k = 0; k < 32 && g_lobby_seen[k].id != h->from; k++) if (!g_lobby_seen[k].id && free_k < 0) free_k = k;
        if (k == 32) { k = free_k >= 0 ? free_k : (int)(h->from % 32); g_lobby_seen[k].id = h->from; g_lobby_seen[k].seq = 0; }
        if (l->seq <= g_lobby_seen[k].seq) return;       /* the loopback/broadcast twin */
        g_lobby_seen[k].seq = l->seq;
        q_put(g_lobby_q, &g_lobby_w, g_lobby_r, l->data, n - (int)offsetof(PktLobby, data));
        return;
    }
    case T_ADVERT: {
        if (n < (int)sizeof(PktAdvert)) return;
        const PktAdvert *a = (const PktAdvert *)buf;
        int k; for (k = 0; k < g_ngames && g_games[k].host_id != h->from; k++) {}
        if (k == g_ngames) {
            if (g_ngames == 16) { int old = 0; for (int i = 1; i < 16; i++) if (g_games[i].seen < g_games[old].seen) old = i; k = old; }
            else g_ngames++;
            memset(&g_games[k], 0, sizeof g_games[k]);
            g_games[k].addr = *from;
        }
        NetGame *g = &g_games[k];
        g->host_id = h->from; memcpy(g->host, a->name, 11); g->host[11] = 0;
        g->players = a->players; g->open = a->open; g->races = a->races; g->weapons = a->weapons; g->money = a->money;
        memcpy(g->version, a->version, 15); g->version[15] = 0;
        if (is_loopback(&g->addr) && !is_loopback(from)) {}   /* keep the loopback address: same PC */
        else if (!is_loopback(&g->addr) && is_loopback(from)) g->addr = *from;
        g->seen = GetTickCount();
        return;
    }
    case T_JOIN: {
        if (g_role != 1 || n < (int)sizeof(PktJoin)) return;
        const PktJoin *j = (const PktJoin *)buf;
        int k = member_index(h->from);
        if (k < 0) {
            if (g_nmembers >= NET_MAXP) return;
            k = g_nmembers++;
            memset(&g_members[k], 0, sizeof g_members[k]);
            g_members[k].id = h->from; g_members[k].addr = *from;
            memcpy(g_members[k].name, j->name, 11);
            dr_log("net: %s (%08x) joined our game", g_members[k].name, h->from);
        }
        if (!is_loopback(&g_members[k].addr) && is_loopback(from)) g_members[k].addr = *from;
        g_members[k].seen = GetTickCount();
        return;
    }
    case T_LEAVE: {
        if (g_role == 1) {
            int k = member_index(h->from);
            if (k > 0) { dr_log("net: %s left our game", g_members[k].name); memmove(&g_members[k], &g_members[k + 1], (g_nmembers - k - 1) * sizeof g_members[0]); g_nmembers--; }
        }
        if (g_session) for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].id == h->from && !g_peer[i].lost) {
            g_peer[i].lost = TRUE; dr_log("net: %s left the netgame", g_peer[i].name);
        }
        return;
    }
    case T_ROSTER: {
        if (g_role != 2 || h->from != g_join_host || n < (int)sizeof(PktRoster)) return;
        const PktRoster *r = (const PktRoster *)buf;
        g_nmembers = r->n > NET_MAXP ? NET_MAXP : r->n;
        BOOL in = FALSE;
        for (int i = 0; i < g_nmembers; i++) {
            g_members[i].id = r->ids[i]; memcpy(g_members[i].name, r->names[i], 11); g_members[i].name[11] = 0;
            if (r->ids[i] == g_id) in = TRUE;
        }
        if (g_join_state == NJ_ASKING || g_join_state == NJ_IN) g_join_state = in ? NJ_IN : NJ_ASKING;
        g_join_last = GetTickCount();
        return;
    }
    case T_CLOSED:
        if (g_role == 2 && h->from == g_join_host) { g_join_state = NJ_CLOSED; dr_log("net: the host closed the game"); }
        return;
    case T_START: {
        if (n < (int)sizeof(PktStart) || h->from != g_join_host) return;
        Hdr a; hdr(&a, T_START_ACK, h->from); send_to(from, &a, sizeof a);
        if (g_role != 2 || g_session) return;
        const PktStart *st = (const PktStart *)buf;
        int me = -1;
        for (int i = 0; i < st->n && i < NET_MAXP; i++) if (st->ids[i] == g_id) me = i;
        if (me < 0) return;
        g_start_pkt = *st;
        /* our own entry for the host: the address we reach it at */
        g_start_pkt.addr[0].ip = from->sin_addr.s_addr; g_start_pkt.addr[0].port = from->sin_port;
        session_begin(&g_start_pkt, me, from);   /* the lock is recursive */
        g_join_state = NJ_STARTED; g_role = 0;
        return;
    }
    case T_START_ACK:
        if (g_role == 3) for (int i = 1; i < g_start_pkt.n; i++) if (g_start_pkt.ids[i] == h->from) g_start_acked[i] = TRUE;
        return;
    case T_DATA: case T_ACK: {
        if (!g_session) return;
        for (int i = 0; i < g_count; i++) {
            if (i == g_my_slot || g_peer[i].id != h->from || !g_peer[i].tx) continue;
            Peer *p = &g_peer[i];
            p->last_rx = GetTickCount();
            if (!is_loopback(&p->addr) || is_loopback(from)) p->addr = *from;
            if (h->type == T_ACK) {
                const PktAck *a = (const PktAck *)buf;
                if (n >= (int)sizeof *a && (int32_t)(a->ack - p->tx_acked) > 0 && (int32_t)(a->ack - p->tx_next) < 0) p->tx_acked = a->ack;
            } else on_data(i, (const PktData *)buf, n);
            return;
        }
        return;
    }
    }
}

static void periodic(void)
{
    static DWORD last_ad, last_roster, last_join, last_ping, last_start;
    DWORD now = GetTickCount();
    if (g_role == 1 && now - last_ad >= 500) {                      /* host: advertise, roster to members */
        last_ad = now;
        PktAdvert a; memset(&a, 0, sizeof a); hdr(&a.h, T_ADVERT, 0);
        memcpy(a.name, g_name, 11); a.players = (uint8_t)g_nmembers; a.open = g_nmembers < NET_MAXP;
        a.races = g_host_settings.races; a.weapons = g_host_settings.weapons; a.money = g_host_settings.money;
        snprintf(a.version, sizeof a.version, "%s", DR_VERSION);
        send_all_ports(&a, sizeof a);
        for (int i = 1; i < g_nmembers; i++)
            if (now - g_members[i].seen > PRESTART_TIMEOUT_MS) {
                dr_log("net: %s went silent, removed from our game", g_members[i].name);
                memmove(&g_members[i], &g_members[i + 1], (g_nmembers - i - 1) * sizeof g_members[0]); g_nmembers--; i--;
            }
    }
    if (g_role == 1 && now - last_roster >= 300) {
        last_roster = now;
        PktRoster r; memset(&r, 0, sizeof r); hdr(&r.h, T_ROSTER, 0);
        r.n = (uint8_t)g_nmembers;
        for (int i = 0; i < g_nmembers; i++) { r.ids[i] = g_members[i].id; memcpy(r.names[i], g_members[i].name, 12); }
        for (int i = 1; i < g_nmembers; i++) { r.h.to = g_members[i].id; send_to(&g_members[i].addr, &r, sizeof r); }
    }
    if (g_role == 2 && (g_join_state == NJ_ASKING || g_join_state == NJ_IN)) {   /* joiner: keep asking / alive */
        if (now - last_join >= 500) {
            last_join = now;
            PktJoin j; hdr(&j.h, T_JOIN, g_join_host); memcpy(j.name, g_name, 12);
            send_to(&g_join_addr, &j, sizeof j);
        }
        if (now - g_join_last > PRESTART_TIMEOUT_MS) { g_join_state = NJ_CLOSED; dr_log("net: the host went silent"); }
    }
    if (g_role == 3 && now - last_start >= 150) {                   /* host: the start until acked */
        last_start = now;
        for (int i = 1; i < g_start_pkt.n; i++) {
            if (g_start_acked[i]) continue;
            struct sockaddr_in a = { 0 }; a.sin_family = AF_INET;
            a.sin_addr.s_addr = g_start_pkt.addr[i].ip; a.sin_port = g_start_pkt.addr[i].port;
            g_start_pkt.h.to = g_start_pkt.ids[i]; hdr(&g_start_pkt.h, T_START, g_start_pkt.ids[i]);
            send_to(&a, &g_start_pkt, sizeof g_start_pkt);
        }
    }
    if (g_session) {
        BOOL ping = now - last_ping >= 200;
        if (ping) last_ping = now;
        for (int i = 0; i < g_count; i++) {
            Peer *p = &g_peer[i];
            if (i == g_my_slot || !p->tx || p->lost) continue;
            if (now - p->last_rx > LOST_MS) { p->lost = TRUE; dr_log("net: %s silent for %d s: connection lost", p->name, LOST_MS / 1000); continue; }
            BOOL quiet = now - p->last_rx > 1000;        /* nothing heard for a second: back off */
            int budget = quiet ? 8 : 64; DWORD rto = quiet ? 1000 : RTO_MS;
            for (uint32_t s = p->tx_acked + 1; s != p->tx_next && budget; s++) {
                TxPkt *t = &p->tx[s % TXWIN];
                if (now - t->sent >= rto) { tx_send(p, t); g_stat_resend++; budget--; }
            }
            if (ping) send_ack(p);
        }
    }
}

static DWORD WINAPI net_thread(void *arg)
{
    (void)arg;
    static uint8_t buf[0x2000];
    while (!g_quit) {
        fd_set r; FD_ZERO(&r); FD_SET(g_sock, &r);
        struct timeval tv = { 0, 10000 };
        if (select(0, &r, NULL, NULL, &tv) > 0) {
            for (;;) {
                struct sockaddr_in from; int fl = sizeof from;
                int n = recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
                if (n == SOCKET_ERROR) { if (WSAGetLastError() == WSAEMSGSIZE || WSAGetLastError() == WSAECONNRESET) continue; break; }
                EnterCriticalSection(&g_cs);
                on_packet(buf, n, &from);
                LeaveCriticalSection(&g_cs);
                u_long avail = 0; ioctlsocket(g_sock, FIONREAD, &avail);
                if (!avail) break;
            }
        }
        EnterCriticalSection(&g_cs);
        periodic();
        LeaveCriticalSection(&g_cs);
    }
    return 0;
}

/* ---------------------------------------------------------------- dr.exe's transport layer */

static void my_address(int slot, uint32_t id, uint8_t out[10])
{
    out[0] = 'D'; out[1] = 'R'; out[2] = 'L'; out[3] = (uint8_t)slot; memcpy(out + 4, &id, 4); out[8] = out[9] = 0;
}

static BOOL pages_alloc(void)
{
    if (PAGE_IN) return TRUE;
    NetPage *p[6];
    for (int i = 0; i < 6; i++) if (!(p[i] = calloc(1, sizeof(NetPage)))) return FALSE;
    PAGE_IN = p[0]; PAGE_OUT = p[1];
    for (int i = 0; i < 4; i++) PAGE_PLAYER[i] = p[2 + i];
    if (!OWN_ADDR_PTR) OWN_ADDR_PTR = calloc(1, 16);
    return TRUE;
}

/* [___618c4h] send what the game wrote into its out-page: to the netgame, or the lobby when there is none */
void __cdecl net_flush(void)
{
    NetPage *o = PAGE_OUT;
    if (!o || o->read_p == o->write_p) return;
    static uint8_t tmp[sizeof(PktLobby) + 0x1000];
    int n = 0;
    while (o->read_p != o->write_p && n < 0x1000) tmp[sizeof(PktLobby) + n++] = o->data[o->read_p++ & 0xfff];
    if (g_session) session_send(K_BYTES, tmp + sizeof(PktLobby), n);
    else if (g_lobby && g_sock != INVALID_SOCKET) {
        PktLobby *l = (PktLobby *)(tmp + sizeof(PktLobby) - offsetof(PktLobby, data));
        hdr(&l->h, T_LOBBY, 0); l->seq = ++g_lobby_seq;
        send_all_ports(l, (int)offsetof(PktLobby, data) + n);
    }
}

/* [___6168ch] everything received into the in-page, then flush */
void __cdecl net_poll(void)
{
    if (!PAGE_IN) return;
    EnterCriticalSection(&g_cs);
    if (g_session) {
        for (int i = 0; i < g_count; i++) {
            Peer *p = &g_peer[i];
            if (i == g_my_slot || !p->q) continue;
            while (p->q_r != p->q_w) PAGE_IN->data[PAGE_IN->write_p++ & 0xfff] = p->q[p->q_r++ % QSZ];
        }
    } else if (g_lobby_q) {
        while (g_lobby_r != g_lobby_w) PAGE_IN->data[PAGE_IN->write_p++ & 0xfff] = g_lobby_q[g_lobby_r++ % QSZ];
    }
    LeaveCriticalSection(&g_cs);
    net_flush();
}

/* the player of a race car: ours, or the peer whose address the pre-race exchange put in the car's table row */
static const char *car_player(int car)
{
    if (car == MY_CAR) return g_name;
    for (int i = 0; i < g_count; i++) {
        if (i == g_my_slot) continue;
        uint8_t a[10]; my_address(i, g_peer[i].id, a);
        if (!memcmp(PEER_ADDR_TABLE + car * 10, a, 10)) return g_peer[i].name;
    }
    return "?";
}

/* Places from the finish order: a remote car's progress comes in periodic state records, so a car that
 * overtakes just before the line can arrive finished while its place was never updated, and the machines then
 * disagree on the result (the DOS game has the same flaw). Finished cars get places 1..k in finish order, the
 * others follow in their current order; the game's own place sorting leaves finished cars alone. */
static void places_by_finish(const int *order, int nfin, int n)
{
    int rest[4], nrest = 0;
    for (int i = 0; i < n; i++) {
        BOOL fin = FALSE;
        for (int k = 0; k < nfin; k++) if (order[k] == i) fin = TRUE;
        if (!fin) rest[nrest++] = i;
    }
    for (int a = 0; a < nrest; a++)
        for (int b = a + 1; b < nrest; b++)
            if (CAR_PLACE(rest[b]) < CAR_PLACE(rest[a])) { int t = rest[a]; rest[a] = rest[b]; rest[b] = t; }
    for (int k = 0; k < nfin; k++) CAR_PLACE(order[k]) = (uint8_t)(k + 1);
    for (int a = 0; a < nrest; a++) CAR_PLACE(rest[a]) = (uint8_t)(nfin + a + 1);
}

/* The race, watched from its receive loop: every finish is logged with the player's name (the tests compare
 * the finish order between machines), plus the traffic every 10 s. Test mode only: DR_LAN_TEST_FINISH=<s> puts
 * our car on the last checkpoint of its last lap <s> seconds (+1 s per slot) after GO, so a scripted race
 * finishes, in slot order. */
static void race_watch(void)
{
    static int finished, running, order[4], nfin; static DWORD go, last; static int test_finish = -1;
    if (g_race_new) { g_race_new = FALSE; running = 0; }
    if (test_finish < 0) { const char *e = getenv("DR_LAN_TEST_FINISH"); test_finish = g_test && e ? atoi(e) : 0; }
    if (!RACE_RUNNING) { running = 0; return; }
    if (!running) { running = 1; finished = 0; nfin = 0; go = last = GetTickCount(); }
    int n = NUM_OF_CARS > 4 ? 4 : NUM_OF_CARS;
    if (GetTickCount() - last >= 10000) {
        last = GetTickCount();
        char line[200]; int o = 0;
        for (int i = 0; i < n; i++)
            o += snprintf(line + o, sizeof line - o, " [%s %d,%d lap %d]", car_player(i), (int)CAR_X(i), (int)CAR_Y(i), CAR_LAP(i));
        dr_log("net: race cars%s; 10 s: sent %d bytes, received %d %d %d %d", line, g_race_tx, g_race_rx[0], g_race_rx[1],
               g_race_rx[2], g_race_rx[3]);
        g_race_tx = 0; memset(g_race_rx, 0, sizeof g_race_rx);
    }
    for (int i = 0; i < n; i++)
        if (CAR_FINISHED(i) && !(finished & 1 << i)) {
            finished |= 1 << i;
            order[nfin++] = i;
            places_by_finish(order, nfin, n);
            dr_log("net: finish %s (car %d%s) place %d", car_player(i), i, i == MY_CAR ? ", ours" : "", CAR_PLACE(i));
        }
    if (test_finish && !(finished & 1 << MY_CAR) && GetTickCount() - go > (DWORD)(test_finish + g_my_slot) * 1000)
        { CAR_LAP(MY_CAR) = (uint8_t)NUM_OF_LAPS; CAR_CHECKPOINT(MY_CAR) = NUM_CHECKPOINTS; }
}

/* [___61518h] race: received bytes into the page of the sender's racer slot (the slot whose address in the
 * table 0x45e080, filled by the pre-race barrier, is the sender's) */
void __cdecl net_poll_players(void)
{
    if (!g_session || !PAGE_PLAYER[0]) return;
    race_watch();
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_count; i++) {
        Peer *p = &g_peer[i];
        if (i == g_my_slot || !p->q || p->q_r == p->q_w) continue;
        uint8_t a[10]; my_address(i, p->id, a);
        int k; for (k = 0; k < 4 && memcmp(PEER_ADDR_TABLE + k * 10, a, 10); k++) {}
        if (k == 4) continue;            /* not routable yet (before the pre-race barrier): keep it */
        NetPage *pg = PAGE_PLAYER[k];
        while (p->q_r != p->q_w) { pg->data[pg->write_p++ & 0xfff] = p->q[p->q_r++ % QSZ]; g_race_rx[k]++; }
    }
    LeaveCriticalSection(&g_cs);
}

/* [___61418h] one byte straight to everybody (the per-tick control byte, 0xfd/0xfc race events) */
void __cdecl net_send_byte(int b)
{
    uint8_t c = (uint8_t)b;
    if (g_session) { session_send(K_BYTES, &c, 1); g_race_tx++; }
}

/* [___60a84h] before a barrier: empty pages */
void __cdecl net_reset(void)
{
    if (!PAGE_IN) return;
    PAGE_OUT->write_p = PAGE_OUT->read_p = 0;
    PAGE_IN->write_p = PAGE_IN->read_p = 0;
}

/* [___60a28h] wait n DOS timer ticks; keep the window responsive */
void __cdecl net_wait(int ticks)
{
    static void (__cdecl *pump)(void);
    if (!pump) { HMODULE m = GetModuleHandleA("SDL_remedy.dll"); pump = m ? (void *)GetProcAddress(m, "SDL_PumpEvents") : NULL; }
    if (pump) pump();
    Sleep(ticks > 0 && ticks < 20 ? ticks * 5 : 10);
}

static void bar_store(int slot, const uint8_t *rec, int n)
{
    if (n < 7) return;
    uint32_t seq; memcpy(&seq, rec, 4);
    uint16_t len; memcpy(&len, rec + 5, 2);
    if (len > 0x400 || 7 + len > n || slot < 0 || slot >= NET_MAXP) return;
    BarSlot *b = &g_bar[seq % BAR_SLOTS];
    if (b->seq != seq) { if (b->seq != 0xffffffff && (int32_t)(seq - b->seq) < 0) return; memset(b, 0, sizeof *b); b->seq = seq; }
    b->have[slot] = TRUE; b->len[slot] = len; memcpy(b->data[slot], rec + 7, len);
    memcpy(g_last_rec[slot], rec + 7, len); g_last_len[slot] = len;
}

/* [___60b60h] barrier: send our record once, then 0xff when every machine of the netgame has sent theirs
 * (a lost machine counts as present, with its last record: the race code then reports the lost connection) */
int __cdecl net_barrier(int phase, int n, const void *data, int len)
{
    if (!g_session) return 0xff;
    if (len < 0 || len > 0x400) len = 0;
    if (!g_bar_active) {
        uint8_t rec[7 + 0x400];
        uint32_t seq = g_bar_seq;
        memcpy(rec, &seq, 4); rec[4] = (uint8_t)phase; uint16_t l = (uint16_t)len; memcpy(rec + 5, &l, 2);
        if (len && data) memcpy(rec + 7, data, len);
        EnterCriticalSection(&g_cs);
        bar_store(g_my_slot, rec, 7 + len);
        LeaveCriticalSection(&g_cs);
        g_bar_active = TRUE;
        session_send(K_BARRIER, rec, 7 + len);
        dr_log("net: barrier %u (phase %d, %d bytes): waiting for %d machines", seq, phase, len, n);
    }
    EnterCriticalSection(&g_cs);
    BarSlot *b = &g_bar[g_bar_seq % BAR_SLOTS];
    int have = 0;
    for (int i = 0; i < g_count; i++) if ((b->seq == g_bar_seq && b->have[i]) || (i != g_my_slot && g_peer[i].lost)) have++;
    LeaveCriticalSection(&g_cs);
    if (have < (n < g_count ? n : g_count)) return 0;
    g_bar_done_slot = (int)(g_bar_seq % BAR_SLOTS);
    dr_log("net: barrier %u complete", g_bar_seq);
    g_bar_seq++; g_bar_active = FALSE;
    return 0xff;
}

/* [___60b48h] the GO barrier of a race */
int __cdecl net_barrier2(int phase, int n) { g_race_new = TRUE; return net_barrier(phase, n, NULL, 0); }

/* [___611c0h] hand out the records of the last barrier: machine n (sorted by id; ours = slot order) to
 * vp[n], except our own; empties the in-page; returns our index */
int __cdecl net_sort(int len, uint8_t **vp)
{
    if (!g_session) return 0;
    EnterCriticalSection(&g_cs);
    BarSlot *b = g_bar_done_slot >= 0 ? &g_bar[g_bar_done_slot] : NULL;
    for (int i = 0; i < g_count && vp && len > 0; i++) {
        if (i == g_my_slot || !vp[i]) continue;
        if (b && b->have[i]) memcpy(vp[i], b->data[i], len < b->len[i] ? len : b->len[i]);
        else if (len == 10) my_address(i, g_peer[i].id, vp[i]);          /* lost before this barrier */
        else if (g_last_len[i] >= len) memcpy(vp[i], g_last_rec[i], len);
    }
    LeaveCriticalSection(&g_cs);
    if (PAGE_IN) PAGE_IN->write_p = PAGE_IN->read_p = 0;
    if (len == 10) {                                 /* pre-race address exchange: what is still queued is old */
        EnterCriticalSection(&g_cs);
        for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].q) g_peer[i].q_r = g_peer[i].q_w;
        LeaveCriticalSection(&g_cs);
        for (int k = 0; k < 4; k++) if (PAGE_PLAYER[k]) PAGE_PLAYER[k]->write_p = PAGE_PLAYER[k]->read_p = 0;
    }
    if (len == 0x6c && vp) {                         /* racer records after a race: the desync check of the tests */
        char line[400]; int o = 0;
        for (int i = 0; i < g_count; i++) {
            const Racer *r = (const Racer *)(i == g_my_slot ? (uint8_t *)&RACERS[DRIVER_ID] : vp[i]);
            o += snprintf(line + o, sizeof line - o, " [%s pts %d wins %d races %d]", r->name, r->points, r->wins, r->races);
        }
        dr_log("net: sync racers%s", line);
    }
    return g_my_slot;
}

/* [___61cd0h] "open the network": pages, socket, our address; 1 = ok */
int __cdecl net_init(void)
{
    if (!pages_alloc() || !net_open()) { MP_ERROR = 0x65; return 0; }
    my_address(g_session ? g_my_slot : 0, g_id, OWN_ADDR_PTR);
    return 1;
}

/* [___623d4h] at the end of a netgame (0x42a300 then reopens): log the final standings (the tests compare
 * them between machines), back to the lobby */
void __cdecl net_close_game(void)
{
    if (g_session) {
        char line[400]; int o = 0;
        for (int i = 0; i < g_count && i < 4; i++) {
            const Racer *r = &RACERS[MP_SLOT_OF[i]];
            o += snprintf(line + o, sizeof line - o, " [%s pts %d wins %d races %d]", r->name, r->points, r->wins, r->races);
        }
        dr_log("net: final racers%s", line);
    }
    net_session_end();
}

/* [___623d4h] leaving multiplayer (0x428070, quitting the game) */
void __cdecl net_close_all(void) { net_flush(); net_session_end(); net_lobby(FALSE); }

/* ---------------------------------------------------------------- patching dr.exe */

static void poke(uintptr_t at, const void *src, size_t n)
{
    DWORD old;
    VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, src, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

static BOOL is_branch(uintptr_t at, uint8_t op, uintptr_t target)
{
    const uint8_t *p = (const uint8_t *)at;
    int32_t rel; memcpy(&rel, p + 1, 4);
    return p[0] == op && at + 5 + rel == target;
}

static void branch(uintptr_t at, uint8_t op, void *target)
{
    uint8_t b[5]; b[0] = op;
    int32_t rel = (int32_t)((uintptr_t)target - (at + 5));
    memcpy(b + 1, &rel, 4);
    poke(at, b, 5);
}

#define RET_STUB 0x43c720
#define ZERO_STUB 0x43c4b0

/* every transport call site of dr.exe we take over: site, call (E8) or jmp (E9), stub it called, ours */
static const struct { uintptr_t at; uint8_t op; uintptr_t stub; void *fn; } g_sites[] = {
    { 0x41eb74, 0xE9, RET_STUB, (void *)net_poll },          /* send message: poll + flush [___6168ch] */
    { 0x41eb90, 0xE8, RET_STUB, (void *)net_poll },          /* receive message [___6168ch] */
    { 0x42a66f, 0xE8, RET_STUB, (void *)net_poll },          /* menu idle: lobby messages [___6168ch] */
    { 0x403961, 0xE8, RET_STUB, (void *)net_reset },         /* race start "go" barrier [___44130h] */
    { 0x403972, 0xE8, RET_STUB, (void *)net_wait },
    { 0x40397e, 0xE8, ZERO_STUB, (void *)net_barrier2 },
    { 0x40398e, 0xE8, ZERO_STUB, (void *)net_sort },
    { 0x403a87, 0xE8, RET_STUB, (void *)net_reset },         /* pre-race address exchange [___44194h] */
    { 0x403a92, 0xE8, RET_STUB, (void *)net_wait },
    { 0x403aa8, 0xE8, ZERO_STUB, (void *)net_barrier },
    { 0x403abe, 0xE8, ZERO_STUB, (void *)net_sort },
    { 0x403f26, 0xE8, RET_STUB, (void *)net_poll_players },  /* race receive loop [___61518h] */
    { 0x403fc4, 0xE8, RET_STUB, (void *)net_poll_players },
    { 0x40409c, 0xE8, RET_STUB, (void *)net_poll_players },
    { 0x4042b9, 0xE8, RET_STUB, (void *)net_poll_players },
    { 0x404425, 0xE8, RET_STUB, (void *)net_poll_players },
    { 0x4069e4, 0xE8, RET_STUB, (void *)net_poll_players },  /* race event scan */
    { 0x413c47, 0xE8, RET_STUB, (void *)net_poll_players },  /* race tick */
    { 0x413c36, 0xE8, RET_STUB, (void *)net_send_byte },     /* race tick: our control byte [___61418h] */
    { 0x41755d, 0xE8, RET_STUB, (void *)net_send_byte },     /* 0xfd */
    { 0x4177b4, 0xE8, RET_STUB, (void *)net_send_byte },     /* 0xfc */
    { 0x406d1c, 0xE9, RET_STUB, (void *)net_flush },         /* race event bytes [___618c4h] */
    { 0x415646, 0xE8, RET_STUB, (void *)net_flush },         /* race state record [___618c4h] */
    { 0x42a41f, 0xE8, RET_STUB, (void *)net_close_game },    /* netgame ended: close [___623d4h] */
    { 0x42a430, 0xE8, ZERO_STUB, (void *)net_init },         /* ... and reopen [___61cd0h] */
    { 0x4281ec, 0xE8, RET_STUB, (void *)net_close_all },     /* leave multiplayer [___623d4h] */
    { 0x432e73, 0xE8, RET_STUB, (void *)net_reset },         /* before a race: racer records [___33010h] */
    { 0x432ec0, 0xE8, ZERO_STUB, (void *)net_barrier },
    { 0x432f02, 0xE8, ZERO_STUB, (void *)net_sort },
    { 0x43ab3a, 0xE8, RET_STUB, (void *)net_flush },         /* quit: "has left" goes out */
    { 0x43ab3f, 0xE8, RET_STUB, (void *)net_close_all },
};

BOOL net_patch(void)
{
    InitializeCriticalSection(&g_cs);
    for (size_t i = 0; i < sizeof g_sites / sizeof g_sites[0]; i++)
        if (!is_branch(g_sites[i].at, g_sites[i].op, g_sites[i].stub)) {
            dr_log("net: dr.exe is not the expected build (site %08x), multiplayer off", (unsigned)g_sites[i].at);
            return FALSE;
        }
    for (size_t i = 0; i < sizeof g_sites / sizeof g_sites[0]; i++) branch(g_sites[i].at, g_sites[i].op, g_sites[i].fn);
    if (!pages_alloc()) return FALSE;
    dr_log("net: %d transport sites of dr.exe redirected", (int)(sizeof g_sites / sizeof g_sites[0]));
    return TRUE;
}
