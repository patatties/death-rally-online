/* net.c - multiplayer transport: dr.exe's own network game logic over LAN (UDP) or Steam (steam.c).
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
 *  - datagrams underneath, run by a background thread (so a peer that is loading a track still acks and stays
 *    alive): on LAN a UDP socket (broadcast discovery of hosted games, a broadcast lobby for chat), on Steam
 *    ISteamNetworkingMessages through the relay (steam.c; lobbies replace the broadcast). Inside a netgame
 *    each peer gets a reliable, ordered stream (sequence numbers, cumulative acks, resend with a timeout from
 *    the measured round trip), so the byte stream each machine sees is exactly what the DOS game expected
 *    from IPX on a quiet LAN. The same code runs over both links; only the address differs.
 *  - per frame batching: the race's control byte and state record of one tick go out in one datagram (the
 *    DOS game sent every byte on its own), and acks ride along with data.
 *  - internet comfort in the race: control bytes that piled up after a late burst are trimmed (the remote car
 *    would otherwise stay behind by that many ticks for the rest of the race), and a peer the transport
 *    declared lost is reported to the race at once (0xfd, dr.exe's own "connection lost").
 *
 * The setup screens (host/join, the network page, the Steam lobby browser) are in lan.c. See docs/netcode.md.
 */
#include "dronline.h"
#include "drgame.h"
#include "net.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- protocol */

#define PROTO 3                         /* bump when the wire format changes: other versions are not listed (3: password) */
enum { T_LOBBY = 1, T_ADVERT, T_JOIN, T_ROSTER, T_LEAVE, T_CLOSED, T_START, T_START_ACK, T_DATA, T_ACK };
enum { K_BYTES = 0, K_BARRIER = 1, K_ORDER = 2 };

#pragma pack(push, 1)
typedef struct { char magic[3]; uint8_t proto, type, pad[3]; uint32_t from, to; } Hdr;
typedef struct { Hdr h; uint32_t seq; uint8_t data[1]; } PktLobby;
typedef struct { Hdr h; char name[12]; uint8_t players, open, races, weapons; int32_t money; char version[16]; uint8_t locked, pad2[3]; } PktAdvert;
typedef struct { Hdr h; char name[12]; uint64_t pw; } PktJoin;   /* pw: hash of the -password, 0 none */
typedef struct { Hdr h; uint8_t n, pad[3]; uint32_t ids[NET_MAXP]; char names[NET_MAXP][12]; NetSettings s; } PktRoster;
typedef struct { uint32_t ip; uint16_t port; uint8_t kind, via_host; uint64_t sid; } WireAddr;   /* via_host: only the host can reach this player (0.6.5) */
typedef struct { Hdr h; NetSettings s; uint8_t n, pad[3]; uint32_t ids[NET_MAXP]; char names[NET_MAXP][12]; WireAddr addr[NET_MAXP]; } PktStart;
typedef struct { Hdr h; uint32_t seq, ack, sack; uint8_t kind; uint16_t len; uint8_t data[1]; } PktData;
typedef struct { Hdr h; uint32_t ack, sack; } PktAck;
#pragma pack(pop)

#define MAXDATA 1100                    /* payload of one reliable packet: one datagram, also on the Steam relay */
#define TXWIN 1024                      /* unacked packets per peer */
#define RXWIN 256                       /* out-of-order packets kept per peer */
#define QSZ (256 * 1024)                /* delivered bytes per peer, waiting for the game */
#define RTO_START 200                   /* resend timeout before the first round trip was measured */
#define RTO_MIN 60
#define RTO_MAX 2000
#define LOST_MS 10000
#define PRESTART_TIMEOUT_MS 6000
#define FLUSH_MS 20                     /* race: the state record waits for the tick's control byte, at most this long */
#define ACK_DELAY_MS 20                 /* an ack waits this long for data to ride on */
#define CTRL_KEEP 2                     /* race: queued control bytes of a peer beyond 4 are trimmed to this */

typedef struct { uint32_t seq; DWORD sent; uint16_t len; uint8_t kind, tries, sacked; uint8_t data[MAXDATA]; } TxPkt;
typedef struct { uint32_t seq; uint16_t len; uint8_t kind; uint8_t data[MAXDATA]; } RxPkt;

typedef struct {
    uint32_t id;
    char name[12];
    NetAddr addr;
    BOOL lost, lost_reported, fd_sent;
    DWORD last_rx;
    uint32_t tx_next, tx_acked;         /* next seq to assign; all seq <= tx_acked are acked */
    TxPkt *tx;                          /* [TXWIN] by seq % TXWIN */
    uint32_t rx_next;                   /* next seq expected */
    RxPkt *rxo;                         /* [RXWIN] by seq % RXWIN */
    uint8_t *q; uint32_t q_r, q_w;      /* delivered netpage bytes */
    uint8_t pend[MAXDATA]; int npend; DWORD pend_t;   /* bytes waiting to be batched into one packet */
    DWORD ack_due;                      /* a received packet not acked yet (0: none) */
    int srtt, rttvar;                   /* measured round trip (ms), 0: none yet */
} Peer;

/* a barrier instance: every machine sends one record, numbered by the count of barriers done before */
#define BAR_SLOTS 8
typedef struct { uint32_t seq; BOOL have[NET_MAXP]; uint16_t len[NET_MAXP]; uint8_t data[NET_MAXP][0x400]; } BarSlot;

static CRITICAL_SECTION g_cs;
static SOCKET g_sock = INVALID_SOCKET;
static BOOL g_started;
static int g_mode = NET_LAN;
static int g_port_base = 20480, g_slot = -1;   /* 20480 = 0x5000, the DOS game's IPX socket */
static BOOL g_loopback_only;                    /* tests: bind 127.0.0.1, no broadcast (no firewall prompt) */
static uint32_t g_id;
static char g_name[12];

/* lobby: chat bytes (LAN: broadcast to everybody who chose "LAN Game"; Steam: the members of our game) */
static BOOL g_lobby;
static uint32_t g_lobby_seq;
static struct { uint32_t id, seq; } g_lobby_seen[32];
static uint8_t *g_lobby_q; static uint32_t g_lobby_r, g_lobby_w;

/* hosting / joining (before the start) */
static int g_role;                              /* 0 none, 1 host, 2 joiner, 3 host starting */
static NetSettings g_host_settings, g_join_settings;
static NetMember g_members[NET_MAXP]; static int g_nmembers;   /* host: [0] = us; joiner: roster from host */
static uint32_t g_join_host; static NetAddr g_join_addr;
static int g_join_state;                        /* NJ_* */
static DWORD g_join_last;
static NetGame g_games[16]; static int g_ngames;          /* LAN adverts */
static NetGame g_sgames[16]; static int g_nsgames;        /* Steam lobby list */
static NetGame g_invite; static BOOL g_invite_new;        /* Steam: accepted invite */
static PktStart g_start_pkt; static BOOL g_start_acked[NET_MAXP];
static BOOL g_steam_hosting;
/* -password (args.c): only a hash goes over the wire (a lock for a game, not account security); 0 = none */
static uint64_t g_host_pw, g_join_pw;
static int g_join_refused;                      /* the host refused us: NJR_* */
static uint32_t g_refused_logged;               /* host: the last joiner refused (logged once) */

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
static uint32_t g_host_order[NET_MAXP]; static int g_host_norder; static BOOL g_host_order_new;

static uint32_t g_stat_tx, g_stat_rx, g_stat_resend, g_stat_dgram;
static int g_race_tx, g_race_rx[4], g_race_trim; static uint32_t g_race_dgram, g_race_pkts;   /* race traffic, logged every 10 s */
static BOOL g_race_new;                              /* a race is about to start (GO barrier) */

/* ---------------------------------------------------------------- addresses and the link */

static NetAddr addr_of(const struct sockaddr_in *s)
{
    NetAddr a; memset(&a, 0, sizeof a);
    a.kind = NET_LAN; a.ip = s->sin_addr.s_addr; a.port = s->sin_port;
    return a;
}

static NetAddr addr_steam(uint64_t sid) { NetAddr a; memset(&a, 0, sizeof a); a.kind = NET_STEAM; a.sid = sid; return a; }

static BOOL is_loopback(const NetAddr *a) { return a->kind == NET_LAN && (ntohl(a->ip) >> 24) == 127; }

static BOOL addr_eq(const NetAddr *a, const NetAddr *b)
{
    return a->kind == b->kind && (a->kind == NET_STEAM ? a->sid == b->sid : a->ip == b->ip && a->port == b->port);
}

static WireAddr wire_of(const NetAddr *a) { WireAddr w; memset(&w, 0, sizeof w); w.ip = a->ip; w.port = a->port; w.kind = a->kind; w.sid = a->sid; return w; }
static NetAddr addr_of_wire(const WireAddr *w) { NetAddr a; memset(&a, 0, sizeof a); a.ip = w->ip; a.port = w->port; a.kind = w->kind; a.sid = w->sid; return a; }

static void hdr(Hdr *h, int type, uint32_t to)
{
    memcpy(h->magic, "DRL", 3); h->proto = PROTO; h->type = (uint8_t)type;
    h->pad[0] = h->pad[1] = h->pad[2] = 0; h->from = g_id; h->to = to;
}

static void send_to(const NetAddr *a, const void *p, int n)
{
    g_stat_dgram++;
    if (a->kind == NET_STEAM) { steam_send(a->sid, p, n); return; }
    if (g_sock == INVALID_SOCKET) return;
    struct sockaddr_in s = { 0 };
    s.sin_family = AF_INET; s.sin_addr.s_addr = a->ip; s.sin_port = a->port;
    sendto(g_sock, (const char *)p, n, 0, (const struct sockaddr *)&s, sizeof s);
}

/* LAN: to every instance on this PC (loopback, the 8 ports) and on the LAN (broadcast) */
static void send_all_ports(const void *p, int n)
{
    for (int i = 0; i < 8; i++) {
        if (i == g_slot) continue;
        NetAddr a; memset(&a, 0, sizeof a);
        a.kind = NET_LAN; a.port = htons((u_short)(g_port_base + i));
        a.ip = htonl(INADDR_LOOPBACK);
        send_to(&a, p, n);
        if (!g_loopback_only) { a.ip = htonl(INADDR_BROADCAST); send_to(&a, p, n); }
    }
}

static DWORD WINAPI net_thread(void *arg);

static BOOL lan_socket(void)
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
    dr_log("net: UDP port %d%s", g_port_base + g_slot, g_loopback_only ? " (loopback only)" : "");
    return TRUE;
}

/* the transport for LAN or Steam; the thread, our id and the queues are made once */
BOOL net_open(int mode)
{
    if (mode == NET_LAN && !lan_socket()) return FALSE;
    if (mode == NET_STEAM && !steam_start()) return FALSE;
    g_mode = mode;
    if (g_started) return TRUE;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    g_id = (uint32_t)(t.QuadPart ^ (GetCurrentProcessId() << 16) ^ GetTickCount());
    if (!g_id) g_id = 1;
    if (!g_lobby_q) g_lobby_q = malloc(QSZ);
    g_started = TRUE;
    HANDLE th = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    if (th) CloseHandle(th);
    dr_log("net: transport started (%s), id %08x", mode == NET_STEAM ? "Steam" : "LAN", g_id);
    return TRUE;
}

static uint64_t pw_hash(const char *pw)        /* FNV-1a 64 of "dr-online:" + password */
{
    if (!pw || !pw[0]) return 0;
    uint64_t h = 0xcbf29ce484222325ull;
    for (const char *s = "dr-online:"; *s; s++) { h ^= (uint8_t)*s; h *= 0x100000001b3ull; }
    for (const char *s = pw; *s; s++) { h ^= (uint8_t)*s; h *= 0x100000001b3ull; }
    return h ? h : 1;
}

void net_host_password(const char *pw) { g_host_pw = pw_hash(pw); }
void net_join_password(const char *pw) { g_join_pw = pw_hash(pw); }
BOOL net_host_locked(void) { return g_host_pw != 0; }
int net_join_refused(void) { return g_join_refused; }

/* an IPv4 address or a host name (+connect); port in host order */
BOOL net_resolve(const char *host, uint16_t port, NetAddr *out)
{
    memset(out, 0, sizeof *out);
    out->kind = NET_LAN; out->port = htons(port);
    unsigned long ip = inet_addr(host);
    if (ip != INADDR_NONE) { out->ip = (uint32_t)ip; return TRUE; }
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return FALSE;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
    BOOL ok = !getaddrinfo(host, NULL, &hints, &res) && res;
    if (ok) out->ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    if (res) freeaddrinfo(res);
    return ok;
}

int net_mode(void) { return g_mode; }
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

/* the packets after the first missing one that did arrive: bit i = rx_next + 1 + i (selective ack) */
static uint32_t sack_bits(const Peer *p)
{
    uint32_t bits = 0;
    for (int i = 0; i < 32; i++) {
        uint32_t s = p->rx_next + 1 + i;
        const RxPkt *r = &p->rxo[s % RXWIN];
        if (r->kind != 0xff && r->seq == s) bits |= 1u << i;
    }
    return bits;
}

static void send_ack(Peer *p)
{
    PktAck a; hdr(&a.h, T_ACK, p->id); a.ack = p->rx_next - 1; a.sack = sack_bits(p);
    send_to(&p->addr, &a, sizeof a);
    p->ack_due = 0;
}

static int rto(const Peer *p);
static void tx_send(Peer *p, TxPkt *t)
{
    if (t->tries && DR_DEBUG_ON) dr_dbg("net: resend seq %u kind %u (%u bytes) to %s, try %u, rto %d ms", t->seq, t->kind, t->len, p->name, t->tries + 1, rto(p));
    uint8_t buf[sizeof(PktData) + MAXDATA];
    PktData *d = (PktData *)buf;
    hdr(&d->h, T_DATA, p->id);
    d->seq = t->seq; d->ack = p->rx_next - 1; d->sack = sack_bits(p); d->kind = t->kind; d->len = t->len;
    memcpy(d->data, t->data, t->len);
    send_to(&p->addr, buf, (int)(offsetof(PktData, data) + t->len));
    t->sent = GetTickCount();
    if (t->tries < 255) t->tries++;
    p->ack_due = 0;                     /* the ack rode along */
}

static int rto(const Peer *p)
{
    if (!p->srtt) return RTO_START;
    int r = p->srtt + 4 * p->rttvar + 10;
    return r < RTO_MIN ? RTO_MIN : r > RTO_MAX ? RTO_MAX : r;
}

/* an ack from the peer: everything up to ack arrived, and the packets in sack after the first missing one.
 * Those are not resent (no go-back-N after one lost datagram); the missing one is resent at once when two
 * later ones arrived (fast retransmit: a stall of one round trip, not a resend timeout). The round trip is
 * measured on packets sent once. */
static void on_ack(Peer *p, uint32_t ack, uint32_t sack)
{
    if ((int32_t)(ack - p->tx_acked) > 0 && (int32_t)(ack - p->tx_next) < 0) {
        TxPkt *t = &p->tx[ack % TXWIN];
        if (t->seq == ack && t->tries == 1) {
            int m = (int)(GetTickCount() - t->sent);
            if (!p->srtt) { p->srtt = m > 0 ? m : 1; p->rttvar = m / 2; }
            else { int e = m - p->srtt; p->srtt += e / 8; if (!p->srtt) p->srtt = 1; p->rttvar += ((e < 0 ? -e : e) - p->rttvar) / 4; }
        }
        p->tx_acked = ack;
    }
    if (!sack || ack != p->tx_acked) return;
    int later = 0;
    for (int i = 0; i < 32; i++) {
        if (!(sack & 1u << i)) continue;
        uint32_t s = ack + 2 + i;
        if ((int32_t)(s - p->tx_next) >= 0) break;
        TxPkt *t = &p->tx[s % TXWIN];
        if (t->seq == s) t->sacked = 1;
        later++;
    }
    TxPkt *miss = &p->tx[(ack + 1) % TXWIN];
    DWORD now = GetTickCount();
    if (later >= 2 && miss->seq == ack + 1 && (int32_t)(ack + 1 - p->tx_next) < 0 && !miss->sacked &&
        now - miss->sent > (DWORD)(p->srtt / 2 + 5)) { tx_send(p, miss); g_stat_resend++; }
}

/* caller holds g_cs */
static void bar_store(int slot, const uint8_t *rec, int n);

static void deliver(Peer *p, int slot, int kind, const uint8_t *d, int n)
{
    if (kind == K_BYTES) q_put(p->q, &p->q_w, p->q_r, d, n);
    else if (kind == K_BARRIER) bar_store(slot, d, n);
    else if (kind == K_ORDER && slot == 0) {
        g_host_norder = n / 4 > NET_MAXP ? NET_MAXP : n / 4;
        memcpy(g_host_order, d, g_host_norder * 4);
        g_host_order_new = TRUE;
    }
    g_stat_rx++;
}

static void on_data(int slot, const PktData *d, int n)
{
    Peer *p = &g_peer[slot];
    if (n < (int)offsetof(PktData, data) || d->len > MAXDATA || (int)offsetof(PktData, data) + d->len > n) return;
    on_ack(p, d->ack, d->sack);
    uint32_t s = d->seq;
    if ((int32_t)(s - p->rx_next) < 0) { send_ack(p); return; }         /* duplicate: our ack was lost */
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
        if (!p->ack_due) p->ack_due = GetTickCount();                   /* acked with our next data */
    } else {
        RxPkt *r = &p->rxo[s % RXWIN];
        r->seq = s; r->len = d->len; r->kind = d->kind; memcpy(r->data, d->data, d->len);
        if (!p->ack_due) p->ack_due = GetTickCount();                   /* the gap goes back in the next sack */
    }
}

/* caller holds g_cs: one reliable packet to one peer; FALSE when its window is full */
static BOOL rel_try(Peer *p, int kind, const uint8_t *data, int n)
{
    if (p->tx_next - p->tx_acked > TXWIN - 1) return FALSE;
    TxPkt *t = &p->tx[p->tx_next % TXWIN];
    t->seq = p->tx_next++; t->kind = (uint8_t)kind; t->len = (uint16_t)n; t->tries = 0; t->sacked = 0; memcpy(t->data, data, n);
    tx_send(p, t);
    g_stat_tx++;
    return TRUE;
}

/* game thread: one reliable packet to one peer; waits (pumping) while its window is full */
static void rel_send(int slot, int kind, const uint8_t *data, int n)
{
    Peer *p = &g_peer[slot];
    DWORD t0 = GetTickCount();
    for (;;) {
        EnterCriticalSection(&g_cs);
        if (p->lost || !p->tx) { LeaveCriticalSection(&g_cs); return; }
        BOOL ok = rel_try(p, kind, data, n);
        LeaveCriticalSection(&g_cs);
        if (ok) return;
        if (GetTickCount() - t0 > 3000) {
            EnterCriticalSection(&g_cs); p->lost = TRUE; LeaveCriticalSection(&g_cs);
            dr_log("net: %s does not take our data (window full): lost", p->name);
            return;
        }
        Sleep(1);
    }
}

/* game thread: the batched bytes of a peer go out now (in order, before anything sent after) */
static void pend_flush(int slot)
{
    uint8_t tmp[MAXDATA]; int n;
    EnterCriticalSection(&g_cs);
    Peer *p = &g_peer[slot];
    n = p->npend; if (n) memcpy(tmp, p->pend, n);
    p->npend = 0;
    LeaveCriticalSection(&g_cs);
    if (n) rel_send(slot, K_BYTES, tmp, n);
}

/* game thread: bytes to every peer, batched: they go out with the next flush (at the latest FLUSH_MS later) */
static void session_bytes(const uint8_t *data, int n, BOOL now)
{
    for (int s = 0; s < g_count; s++) {
        if (s == g_my_slot) continue;
        int off = 0;
        while (off < n) {
            EnterCriticalSection(&g_cs);
            Peer *p = &g_peer[s];
            if (p->lost || !p->tx) { LeaveCriticalSection(&g_cs); break; }
            int space = MAXDATA - p->npend;
            if (!space) { LeaveCriticalSection(&g_cs); pend_flush(s); continue; }
            int take = n - off < space ? n - off : space;
            if (!p->npend) p->pend_t = GetTickCount();
            memcpy(p->pend + p->npend, data + off, take);
            p->npend += take; off += take;
            LeaveCriticalSection(&g_cs);
        }
        if (now) pend_flush(s);
    }
}

/* game thread: a record (barrier, finish order) to every peer, after the bytes queued before it */
static void session_record(int kind, const uint8_t *data, int n)
{
    for (int s = 0; s < g_count; s++) if (s != g_my_slot) { pend_flush(s); rel_send(s, kind, data, n); }
}

static void my_address(int slot, uint32_t id, uint8_t out[10]);
static void session_begin(const PktStart *st, int my_slot, const NetAddr *host_addr)
{
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < NET_MAXP; i++) peer_free(&g_peer[i]);
    g_count = st->n; g_my_slot = my_slot; g_settings = st->s;
    memset(g_bar, 0, sizeof g_bar);
    for (int i = 0; i < BAR_SLOTS; i++) g_bar[i].seq = 0xffffffff;
    g_bar_seq = 0; g_bar_active = FALSE; g_bar_done_slot = -1;
    memset(g_last_len, 0, sizeof g_last_len);
    g_host_norder = 0; g_host_order_new = FALSE;
    int via = 0;
    for (int i = 0; i < g_count; i++) {
        Peer *p = &g_peer[i];
        p->id = st->ids[i];
        memcpy(p->name, st->names[i], 11);
        if (i == my_slot) continue;
        p->addr = addr_of_wire(&st->addr[i]);
        /* a player in a party reaches the host only, and the others reach him only through the host */
        if (host_addr && host_addr->kind == NET_LAN && i && (st->addr[i].via_host || st->addr[my_slot].via_host)) { p->addr = *host_addr; via++; }
        else
        /* the host saw this member on loopback: it runs on the host's PC, which we reach at host_addr */
        if (host_addr && is_loopback(&p->addr) && host_addr->kind == NET_LAN && !is_loopback(host_addr)) p->addr.ip = host_addr->ip;
        p->tx = calloc(TXWIN, sizeof(TxPkt)); p->rxo = calloc(RXWIN, sizeof(RxPkt)); p->q = malloc(QSZ);
        for (int k = 0; k < RXWIN; k++) p->rxo[k].kind = 0xff;
        p->tx_next = 1; p->tx_acked = 0; p->rx_next = 1;
        p->last_rx = GetTickCount();
    }
    g_session = TRUE;
    if (OWN_ADDR_PTR) my_address(my_slot, g_id, OWN_ADDR_PTR);   /* what the pre-race barrier sends */
    LeaveCriticalSection(&g_cs);
    dr_log("net: netgame session (%s): %d players, we are slot %d", g_mode == NET_STEAM ? "Steam" : "LAN", g_count, my_slot);
    if (via) dr_log("net: %d player(s) through the host", via);
}

void net_session_end(void)
{
    if (!g_session) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].tx) { PktJoin l; memset(&l, 0, sizeof l); hdr(&l.h, T_LEAVE, g_peer[i].id); memcpy(l.name, g_name, 12); send_to(&g_peer[i].addr, &l, sizeof l); }
    g_session = FALSE;
    char rtt[80] = ""; int o = 0;
    for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].tx) o += snprintf(rtt + o, sizeof rtt - o, " %s %d ms", g_peer[i].name, g_peer[i].srtt);
    for (int i = 0; i < NET_MAXP; i++) peer_free(&g_peer[i]);
    g_role = 0; g_nmembers = 0;
    g_lobby_r = g_lobby_w;                       /* lobby lines from during the netgame are old news */
    LeaveCriticalSection(&g_cs);
    if (g_steam_hosting) { g_steam_hosting = FALSE; steam_host(FALSE); }
    if (g_mode == NET_STEAM) steam_status("In the Death Rally Online lobby");
    dr_log("net: netgame session ended (sent %u, received %u packets, %u resends, %u datagrams; round trip%s)",
           g_stat_tx, g_stat_rx, g_stat_resend, g_stat_dgram, rtt);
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
    if (on && !net_open(g_mode)) return;
    g_lobby = on;
    if (!on) { EnterCriticalSection(&g_cs); g_lobby_r = g_lobby_w; LeaveCriticalSection(&g_cs); }
}

static int member_index(uint32_t id) { for (int i = 0; i < g_nmembers; i++) if (g_members[i].id == id) return i; return -1; }

BOOL net_host_open(const NetSettings *s)
{
    if (!net_open(g_mode)) return FALSE;
    EnterCriticalSection(&g_cs);
    g_host_settings = *s;
    g_nmembers = 1;
    memset(g_members, 0, sizeof g_members);
    g_members[0].id = g_id; memcpy(g_members[0].name, g_name, 12);
    g_role = 1;
    LeaveCriticalSection(&g_cs);
    if (g_mode == NET_STEAM) { g_steam_hosting = TRUE; steam_host(TRUE); steam_status("Hosting a Death Rally Online game"); }
    dr_log("net: hosting (%s): %d races, money %d, weapons %d", g_mode == NET_STEAM ? "Steam lobby" : "LAN", s->races, s->money, s->weapons);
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
    if (g_steam_hosting) { g_steam_hosting = FALSE; steam_host(FALSE); steam_status("In the Death Rally Online lobby"); }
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
        st->addr[i] = wire_of(&g_members[i].addr);
        st->addr[i].via_host = i && is_loopback(&g_members[i].addr);   /* another program on this PC brings him (TwoFly's party): the others do not have it */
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
        if (GetTickCount() - t0 > 8000) { dr_log("net: not every player acked the start, going on"); break; }
        Sleep(10);
    }
    session_begin(st, 0, NULL);
    EnterCriticalSection(&g_cs); g_role = 0; LeaveCriticalSection(&g_cs);
    if (g_mode == NET_STEAM) steam_status("Racing in Death Rally Online");
    return TRUE;
}

int net_games(NetGame *out, int max)
{
    EnterCriticalSection(&g_cs);
    int n = 0;
    DWORD now = GetTickCount();
    if (g_mode == NET_STEAM) {
        if (g_invite.invite && n < max) out[n++] = g_invite;       /* an invite first */
        for (int i = 0; i < g_nsgames && n < max; i++) {
            if (g_invite.invite && g_sgames[i].addr.sid == g_invite.addr.sid) { out[0].lobby = g_sgames[i].lobby; continue; }
            if (now - g_sgames[i].seen < 20000) out[n++] = g_sgames[i];
        }
    } else
        for (int i = 0; i < g_ngames; i++)
            if (now - g_games[i].seen < 2500 && n < max) out[n++] = g_games[i];
    LeaveCriticalSection(&g_cs);
    return n;
}

void net_search(BOOL on)
{
    if (on) net_open(g_mode);
    if (g_mode == NET_STEAM) steam_list(on);
}

BOOL net_join(const NetGame *g)
{
    EnterCriticalSection(&g_cs);
    g_join_host = g->host_id; g_join_addr = g->addr;
    memset(&g_join_settings, 0, sizeof g_join_settings);
    g_join_settings.races = g->races; g_join_settings.money = g->money; g_join_settings.weapons = g->weapons;
    g_join_state = NJ_ASKING; g_join_last = GetTickCount(); g_join_refused = NJR_NONE;
    g_nmembers = 0;
    g_role = 2;
    PktJoin j; memset(&j, 0, sizeof j); hdr(&j.h, T_JOIN, g->host_id); memcpy(j.name, g_name, 12); j.pw = g_join_pw;
    send_to(&g_join_addr, &j, sizeof j);
    if (g->invite) { g_invite.invite = 0; }
    LeaveCriticalSection(&g_cs);
    dr_log("net: asking to join %s's game (%08x%s)", g->host[0] ? g->host : g->persona, g->host_id, g->addr.kind == NET_STEAM ? ", Steam" : "");
    return TRUE;
}

int net_join_state(void) { return g_join_state; }
const NetSettings *net_join_settings(void) { return &g_join_settings; }

void net_join_leave(void)
{
    EnterCriticalSection(&g_cs);
    if (g_role == 2) { PktJoin l; memset(&l, 0, sizeof l); hdr(&l.h, T_LEAVE, g_join_host); memcpy(l.name, g_name, 12); for (int k = 0; k < 3; k++) send_to(&g_join_addr, &l, sizeof l); }
    g_role = 0; g_join_state = NJ_NONE; g_nmembers = 0;
    LeaveCriticalSection(&g_cs);
    if (g_join_addr.kind == NET_STEAM) steam_close(g_join_addr.sid);
}

BOOL net_has_invite(void) { return g_invite_new; }

BOOL net_take_invite(NetGame *g)
{
    EnterCriticalSection(&g_cs);
    BOOL r = g_invite_new && g_invite.invite;
    if (r) *g = g_invite;
    g_invite_new = FALSE;
    LeaveCriticalSection(&g_cs);
    return r;
}

/* ---------------------------------------------------------------- Steam (steam.c's thread) */

static void on_packet(const uint8_t *buf, int n, const NetAddr *from);

void net_steam_packet(uint64_t from, const uint8_t *data, int n)
{
    if (!g_started) return;
    NetAddr a = addr_steam(from);
    EnterCriticalSection(&g_cs);
    on_packet(data, n, &a);
    LeaveCriticalSection(&g_cs);
}

void net_steam_games(const NetGame *g, int n)
{
    EnterCriticalSection(&g_cs);
    g_nsgames = n > 16 ? 16 : n;
    memcpy(g_sgames, g, g_nsgames * sizeof *g);
    for (int i = 0; i < g_nsgames; i++) g_sgames[i].seen = GetTickCount();
    LeaveCriticalSection(&g_cs);
}

void net_steam_join_request(uint64_t host, uint64_t lobby)
{
    if (!host || host == steam_me()) return;
    EnterCriticalSection(&g_cs);
    memset(&g_invite, 0, sizeof g_invite);
    g_invite.addr = addr_steam(host); g_invite.lobby = lobby;
    g_invite.invite = 1; g_invite.open = 1; g_invite.ping = -1;
    snprintf(g_invite.persona, sizeof g_invite.persona, "%s", steam_friend_name(host));
    snprintf(g_invite.version, sizeof g_invite.version, "%s", DR_VERSION);
    for (int i = 0; i < g_nsgames; i++)          /* listed already: take its details */
        if (g_sgames[i].addr.sid == host) { g_invite = g_sgames[i]; g_invite.invite = 1; }
    g_invite.seen = GetTickCount();
    g_invite_new = TRUE;
    LeaveCriticalSection(&g_cs);
    dr_log("net: Steam invite / join request: %s's game", g_invite.persona);
}

void net_steam_failed(uint64_t sid)
{
    EnterCriticalSection(&g_cs);
    if (g_session)
        for (int i = 0; i < g_count; i++)
            if (i != g_my_slot && g_peer[i].addr.kind == NET_STEAM && g_peer[i].addr.sid == sid && !g_peer[i].lost) {
                g_peer[i].lost = TRUE; dr_log("net: Steam connection to %s failed: lost", g_peer[i].name);
            }
    if (g_role == 2 && g_join_addr.kind == NET_STEAM && g_join_addr.sid == sid && g_join_state != NJ_STARTED) {
        g_join_state = NJ_CLOSED; dr_log("net: Steam connection to the host failed");
    }
    LeaveCriticalSection(&g_cs);
}

/* host: the lobby data the Steam lobby browser shows (steam.c sends only changes) */
static void steam_advert(void)
{
    char kv[512];
    const NetSettings *s = g_session ? &g_settings : &g_host_settings;
    int players = g_session ? g_count : g_nmembers;
    snprintf(kv, sizeof kv, "game=death-rally-online\nver=%s\nproto=%d\nhid=%08x\nhost=%s\nplayers=%d\nopen=%d\nraces=%d\nmoney=%d\n"
             "weapons=%d\nstate=%s\nrace=%d\npw=%d\n", DR_VERSION, PROTO, g_id, g_name, players, !g_session && players < NET_MAXP,
             s->races, s->money, s->weapons, g_session ? "racing" : "open", g_session ? MP_RACE_INDEX + 1 : 0, g_host_pw != 0);
    steam_lobby_data(kv);
}

/* ---------------------------------------------------------------- the network thread */

static void lobby_bytes(const uint8_t *d, int n) { q_put(g_lobby_q, &g_lobby_w, g_lobby_r, d, n); }

/* debug: the rare packet types one by one, the frequent ones (data, acks, lobby, adverts) counted, every 5 s */
static uint32_t g_dbg_count[T_ACK + 1];
static void dbg_packet(const Hdr *h, int n, const NetAddr *from)
{
    static const char *names[] = { "?", "lobby", "advert", "join", "roster", "leave", "closed", "start", "start-ack", "data", "ack" };
    int t = h->type <= T_ACK ? h->type : 0;
    g_dbg_count[t]++;
    if (t == T_DATA || t == T_ACK || t == T_LOBBY || t == T_ADVERT) return;
    dr_dbg("net: got %s (%d bytes) from %08x via %s", names[t], n, h->from, from->kind == NET_STEAM ? "Steam" : "UDP");
}

static void dbg_summary(void)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (!DR_DEBUG_ON || now - last < 5000) return;
    last = now;
    if (!g_dbg_count[T_DATA] && !g_dbg_count[T_ACK] && !g_dbg_count[T_LOBBY] && !g_dbg_count[T_ADVERT]) return;
    char rtt[128] = ""; int k = 0;
    for (int i = 0; g_session && i < g_count && k < (int)sizeof rtt - 32; i++)
        if (i != g_my_slot) k += snprintf(rtt + k, sizeof rtt - k, " %s %d ms (rto %d)", g_peer[i].name, g_peer[i].srtt, rto(&g_peer[i]));
    dr_dbg("net: last 5 s received data %u, ack %u, lobby %u, advert %u; since the start %u datagrams sent, %u resends%s%s", g_dbg_count[T_DATA],
           g_dbg_count[T_ACK], g_dbg_count[T_LOBBY], g_dbg_count[T_ADVERT], g_stat_dgram, g_stat_resend, k ? "; round trip" : "", rtt);
    memset(g_dbg_count, 0, sizeof g_dbg_count);
}

/* host of a LAN netgame: a packet of one player for another, who cannot reach each other (WireAddr.via_host) */
static void pass_on(const Hdr *h, const uint8_t *buf, int n, const NetAddr *from)
{
    if (!g_session || g_my_slot || g_mode != NET_LAN) return;
    const Peer *a = NULL, *b = NULL;
    for (int i = 1; i < g_count; i++) {
        if (g_peer[i].id == h->from) a = &g_peer[i];
        if (g_peer[i].id == h->to) b = &g_peer[i];
    }
    if (h->type != T_DATA && h->type != T_ACK && h->type != T_LEAVE) return;
    if (a && b && a != b && !a->lost && !b->lost && addr_eq(&a->addr, from) &&
        (is_loopback(&a->addr) || is_loopback(&b->addr))) send_to(&b->addr, buf, n);
}

static void on_packet(const uint8_t *buf, int n, const NetAddr *from)
{
    if (n < (int)sizeof(Hdr)) return;
    const Hdr *h = (const Hdr *)buf;
    if (memcmp(h->magic, "DRL", 3) || h->proto != PROTO || h->from == g_id) return;
    if (h->to && h->to != g_id) { pass_on(h, buf, n, from); return; }
    if (DR_DEBUG_ON) dbg_packet(h, n, from);
    switch (h->type) {
    case T_LOBBY: {
        if (!g_lobby || g_session || n < (int)offsetof(PktLobby, data)) return;
        const PktLobby *l = (const PktLobby *)buf;
        int k, free_k = -1;
        for (k = 0; k < 32 && g_lobby_seen[k].id != h->from; k++) if (!g_lobby_seen[k].id && free_k < 0) free_k = k;
        if (k == 32) { k = free_k >= 0 ? free_k : (int)(h->from % 32); g_lobby_seen[k].id = h->from; g_lobby_seen[k].seq = 0; }
        if (l->seq <= g_lobby_seen[k].seq) return;       /* the loopback/broadcast twin */
        g_lobby_seen[k].seq = l->seq;
        if (g_test) dr_log("test: lobby message from %08x seq %u", h->from, l->seq);
        lobby_bytes(l->data, n - (int)offsetof(PktLobby, data));
        /* Only forward chat from a known member at its registered endpoint.
         * LAN broadcasts and these directed copies share the sequence above. */
        int sender = member_index(h->from);
        if ((g_role == 1 || g_role == 3) && sender > 0 && addr_eq(&g_members[sender].addr, from))
            for (int i = 1; i < g_nmembers; i++) if (g_members[i].id != h->from) send_to(&g_members[i].addr, buf, n);
        return;
    }
    case T_ADVERT: {
        if (n < (int)sizeof(PktAdvert) || from->kind != NET_LAN) return;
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
        g->locked = a->locked;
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
        if (k < 0 && g_host_pw && j->pw != g_host_pw) {         /* a locked game: the wrong (or no) -password */
            Hdr c; hdr(&c, T_CLOSED, h->from); c.pad[0] = NJR_PASSWORD;
            send_to(from, &c, sizeof c);
            if (g_refused_logged != h->from) {
                g_refused_logged = h->from;
                char nm[12]; memcpy(nm, j->name, 11); nm[11] = 0;
                dr_log("net: %s (%08x) refused: %s password", nm, h->from, j->pw ? "wrong" : "no");
            }
            return;
        }
        if (k < 0) {
            if (g_nmembers >= NET_MAXP) return;
            k = g_nmembers++;
            memset(&g_members[k], 0, sizeof g_members[k]);
            g_members[k].id = h->from; g_members[k].addr = *from;
            memcpy(g_members[k].name, j->name, 11);
            dr_log("net: %s (%08x) joined our game%s", g_members[k].name, h->from, from->kind == NET_STEAM ? " through Steam" : "");
        }
        if (!addr_eq(&g_members[k].addr, from)) return;
        g_members[k].seen = GetTickCount();
        return;
    }
    case T_LEAVE: {
        if (g_role == 1) {
            int k = member_index(h->from);
            if (k > 0 && addr_eq(&g_members[k].addr, from)) { dr_log("net: %s left our game", g_members[k].name); memmove(&g_members[k], &g_members[k + 1], (g_nmembers - k - 1) * sizeof g_members[0]); g_nmembers--; }
        }
        if (g_session) for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].id == h->from && !g_peer[i].lost && addr_eq(&g_peer[i].addr, from)) {
            g_peer[i].lost = TRUE; dr_log("net: %s left the netgame", g_peer[i].name);
        }
        return;
    }
    case T_ROSTER: {
        if (g_role != 2 || n < (int)sizeof(PktRoster)) return;
        if (g_join_host ? h->from != g_join_host : !addr_eq(from, &g_join_addr)) return;
        g_join_host = h->from;                           /* known now when we came by an invite */
        const PktRoster *r = (const PktRoster *)buf;
        g_nmembers = r->n > NET_MAXP ? NET_MAXP : r->n;
        BOOL in = FALSE;
        for (int i = 0; i < g_nmembers; i++) {
            g_members[i].id = r->ids[i]; memcpy(g_members[i].name, r->names[i], 11); g_members[i].name[11] = 0;
            if (r->ids[i] == g_id) in = TRUE;
        }
        g_join_settings = r->s;
        if (g_join_state == NJ_ASKING || g_join_state == NJ_IN) g_join_state = in ? NJ_IN : NJ_ASKING;
        g_join_last = GetTickCount();
        return;
    }
    case T_CLOSED:
        /* by address while the host's id is not known yet (+connect, an invite) */
        if (g_role == 2 && g_join_state != NJ_CLOSED && (g_join_host ? h->from == g_join_host : addr_eq(from, &g_join_addr))) {
            g_join_state = NJ_CLOSED;
            g_join_refused = h->pad[0] == NJR_PASSWORD ? NJR_PASSWORD : NJR_NONE;
            dr_log(g_join_refused == NJR_PASSWORD ? "net: the host refused us: the game is locked and our -password is %s" : "net: the host closed the game%s",
                   g_join_refused == NJR_PASSWORD ? (g_join_pw ? "wrong" : "missing") : "");
        }
        return;
    case T_START: {
        if (n < (int)sizeof(PktStart) || h->from != g_join_host || !addr_eq(from, &g_join_addr)) return;
        Hdr a; hdr(&a, T_START_ACK, h->from); send_to(from, &a, sizeof a);
        if (g_role != 2 || g_session) return;
        const PktStart *st = (const PktStart *)buf;
        int me = -1;
        for (int i = 0; i < st->n && i < NET_MAXP; i++) if (st->ids[i] == g_id) me = i;
        if (me <= 0 || st->n > NET_MAXP) return;
        g_start_pkt = *st;
        /* our own entry for the host: the address we reach it at */
        g_start_pkt.addr[0] = wire_of(from);
        session_begin(&g_start_pkt, me, from);   /* the lock is recursive */
        g_join_state = NJ_STARTED; g_role = 0;
        if (g_mode == NET_STEAM) steam_status("Racing in Death Rally Online");
        return;
    }
    case T_START_ACK:
        if (g_role == 3) for (int i = 1; i < g_start_pkt.n; i++) if (g_start_pkt.ids[i] == h->from && addr_eq(&g_members[i].addr, from)) g_start_acked[i] = TRUE;
        return;
    case T_DATA: case T_ACK: {
        if (!g_session) return;
        for (int i = 0; i < g_count; i++) {
            if (i == g_my_slot || g_peer[i].id != h->from || !g_peer[i].tx) continue;
            Peer *p = &g_peer[i];
            if (g_mode == NET_LAN && !addr_eq(&p->addr, from)) return;
            p->last_rx = GetTickCount();
            if (h->type == T_ACK) {
                const PktAck *a = (const PktAck *)buf;
                if (n >= (int)sizeof *a) on_ack(p, a->ack, a->sack);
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
    dbg_summary();
    if ((g_role == 1 || (g_session && g_steam_hosting)) && now - last_ad >= 500) {   /* host: advertise */
        last_ad = now;
        if (g_mode == NET_STEAM) steam_advert();
        else if (g_role == 1) {
            PktAdvert a; memset(&a, 0, sizeof a); hdr(&a.h, T_ADVERT, 0);
            memcpy(a.name, g_name, 11); a.players = (uint8_t)g_nmembers; a.open = g_nmembers < NET_MAXP;
            a.races = g_host_settings.races; a.weapons = g_host_settings.weapons; a.money = g_host_settings.money;
            a.locked = g_host_pw != 0;
            snprintf(a.version, sizeof a.version, "%s", DR_VERSION);
            send_all_ports(&a, sizeof a);
        }
        if (g_role == 1)
            for (int i = 1; i < g_nmembers; i++)
                if (now - g_members[i].seen > PRESTART_TIMEOUT_MS) {
                    dr_log("net: %s went silent, removed from our game", g_members[i].name);
                    memmove(&g_members[i], &g_members[i + 1], (g_nmembers - i - 1) * sizeof g_members[0]); g_nmembers--; i--;
                }
    }
    if (g_role == 1 && now - last_roster >= 300) {                  /* host: the roster to the members */
        last_roster = now;
        PktRoster r; memset(&r, 0, sizeof r); hdr(&r.h, T_ROSTER, 0);
        r.n = (uint8_t)g_nmembers; r.s = g_host_settings;
        for (int i = 0; i < g_nmembers; i++) { r.ids[i] = g_members[i].id; memcpy(r.names[i], g_members[i].name, 12); }
        for (int i = 1; i < g_nmembers; i++) { r.h.to = g_members[i].id; send_to(&g_members[i].addr, &r, sizeof r); }
    }
    if (g_role == 2 && (g_join_state == NJ_ASKING || g_join_state == NJ_IN)) {   /* joiner: keep asking / alive */
        if (now - last_join >= 500) {
            last_join = now;
            PktJoin j; memset(&j, 0, sizeof j); hdr(&j.h, T_JOIN, g_join_host); memcpy(j.name, g_name, 12); j.pw = g_join_pw;
            send_to(&g_join_addr, &j, sizeof j);
        }
        DWORD limit = g_join_addr.kind == NET_STEAM && g_join_state == NJ_ASKING ? 15000 : PRESTART_TIMEOUT_MS;
        if (now - g_join_last > limit) { g_join_refused = g_join_state == NJ_ASKING ? NJR_SILENT : NJR_NONE; g_join_state = NJ_CLOSED; dr_log("net: the host went silent"); }
    }
    if (g_role == 3 && now - last_start >= 150) {                   /* host: the start until acked */
        last_start = now;
        for (int i = 1; i < g_start_pkt.n; i++) {
            if (g_start_acked[i]) continue;
            NetAddr a = addr_of_wire(&g_start_pkt.addr[i]);
            hdr(&g_start_pkt.h, T_START, g_start_pkt.ids[i]);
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
            /* batched bytes the game did not flush itself (a control byte on its own) */
            if (p->npend && now - p->pend_t >= FLUSH_MS && rel_try(p, K_BYTES, p->pend, p->npend)) p->npend = 0;
            /* nothing heard for a second: back off to one probe (the oldest unacked packet) per second */
            BOOL quiet = now - p->last_rx > 1000;
            int budget = quiet ? 1 : 64; DWORD to = quiet ? 1000 : (DWORD)rto(p);
            for (uint32_t s = p->tx_acked + 1; s != p->tx_next && budget; s++) {
                TxPkt *t = &p->tx[s % TXWIN];
                if (!t->sacked && now - t->sent >= to) { tx_send(p, t); g_stat_resend++; budget--; }
                if (quiet && !t->sacked) break;
            }
            if (p->ack_due && now - p->ack_due >= ACK_DELAY_MS) send_ack(p);
            else if (ping) send_ack(p);
        }
    }
}

static DWORD WINAPI net_thread(void *arg)
{
    (void)arg;
    static uint8_t buf[0x2000];
    timeBeginPeriod(1);                  /* the batching and ack timers want ~1 ms sleeps */
    for (;;) {
        int wait_ms = g_session ? 2 : 10;
        if (g_sock != INVALID_SOCKET) {
            fd_set r; FD_ZERO(&r); FD_SET(g_sock, &r);
            struct timeval tv = { 0, wait_ms * 1000 };
            if (select(0, &r, NULL, NULL, &tv) > 0) {
                for (;;) {
                    struct sockaddr_in from; int fl = sizeof from;
                    int n = recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
                    if (n == SOCKET_ERROR) { if (WSAGetLastError() == WSAEMSGSIZE || WSAGetLastError() == WSAECONNRESET) continue; break; }
                    NetAddr a = addr_of(&from);
                    EnterCriticalSection(&g_cs);
                    if (g_mode == NET_LAN) on_packet(buf, n, &a);
                    LeaveCriticalSection(&g_cs);
                    u_long avail = 0; ioctlsocket(g_sock, FIONREAD, &avail);
                    if (!avail) break;
                }
            }
        } else Sleep(wait_ms);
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

/* the lobby bytes outside a netgame: LAN broadcast; Steam: to the members of the game we host or joined */
static void lobby_send(PktLobby *l, int n)
{
    if (g_mode == NET_LAN && g_sock != INVALID_SOCKET) send_all_ports(l, n);
    EnterCriticalSection(&g_cs);
    if (g_role == 1 || g_role == 3) for (int i = 1; i < g_nmembers; i++) send_to(&g_members[i].addr, l, n);
    else if (g_role == 2) send_to(&g_join_addr, l, n);
    LeaveCriticalSection(&g_cs);
}

/* [___618c4h] send what the game wrote into its out-page: to the netgame, or the lobby when there is none */
void __cdecl net_flush(void)
{
    NetPage *o = PAGE_OUT;
    if (!o) return;
    static uint8_t tmp[sizeof(PktLobby) + 0x1000];
    int n = 0;
    while (o->read_p != o->write_p && n < 0x1000) tmp[sizeof(PktLobby) + n++] = o->data[o->read_p++ & 0xfff];
    if (g_session) { session_bytes(tmp + sizeof(PktLobby), n, !RACE_RUNNING); g_race_tx += n; }
    else if (n && g_lobby) {
        PktLobby *l = (PktLobby *)(tmp + sizeof(PktLobby) - offsetof(PktLobby, data));
        hdr(&l->h, T_LOBBY, 0); l->seq = ++g_lobby_seq;
        lobby_send(l, (int)offsetof(PktLobby, data) + n);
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

/* the slot of the player of a race car (ours, or the peer whose address the pre-race exchange put in the car's
 * table row), -1 when unknown */
static int car_slot(int car)
{
    if (car == MY_CAR) return g_my_slot;
    for (int i = 0; i < g_count; i++) {
        if (i == g_my_slot) continue;
        uint8_t a[10]; my_address(i, g_peer[i].id, a);
        if (!memcmp(PEER_ADDR_TABLE + car * 10, a, 10)) return i;
    }
    return -1;
}

static const char *car_player(int car)
{
    int s = car_slot(car);
    return s == g_my_slot ? g_name : s >= 0 ? g_peer[s].name : "?";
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

/* The host decides the finish order: two cars crossing the line within one state-record period can arrive in
 * either order on another machine. The host sends its order at every finish; the others put the cars the host
 * has seen finish first, in the host's order, then their own later finishes. */
static void apply_host_order(int *order, int nfin, int n)
{
    int merged[4], m = 0;
    for (int k = 0; k < g_host_norder; k++)
        for (int f = 0; f < nfin; f++) {
            int s = car_slot(order[f]);
            if (s >= 0 && g_peer[s].id == g_host_order[k]) merged[m++] = order[f];
            else if (s == g_my_slot && g_id == g_host_order[k]) merged[m++] = order[f];
        }
    for (int f = 0; f < nfin; f++) {
        BOOL in = FALSE;
        for (int k = 0; k < m; k++) if (merged[k] == order[f]) in = TRUE;
        if (!in) merged[m++] = order[f];
    }
    if (memcmp(merged, order, nfin * sizeof *order)) {
        char line[160]; int o = 0;
        for (int k = 0; k < m; k++) o += snprintf(line + o, sizeof line - o, " %s", car_player(merged[k]));
        dr_log("net: the host's finish order:%s", line);
    }
    memcpy(order, merged, nfin * sizeof *order);
    places_by_finish(order, nfin, n);
}

/* control bytes of a peer that piled up in its page (a late burst after a gap) are trimmed to CTRL_KEEP: the
 * race takes one per tick, so a backlog would keep the remote car's input that many ticks late for good. The
 * state records (authoritative position) stay. Only known tokens are parsed; anything else ends the scan. */
static void trim_controls(NetPage *pg)
{
    uint8_t tok[0x1000]; int ntok = 0, nctrl = 0, avail = (uint16_t)(pg->write_p - pg->read_p) & 0xfff;
    for (int i = 0; i < avail; ) {
        uint8_t b = pg->data[(pg->read_p + i) & 0xfff];
        int len = b < 0x80 ? 1 : b == 0xfe ? 19 : (b == 0xd3 || b == 0xc5) ? 8 : (b == 0xfd || b == 0xfc) ? 1 : 0;
        if (!len || i + len > avail) break;
        if (b < 0x80) nctrl++;
        i += len;
    }
    if (nctrl <= 4) return;
    int drop = nctrl - CTRL_KEEP;
    for (int i = 0; i < avail; ) {
        uint8_t b = pg->data[(pg->read_p + i) & 0xfff];
        int len = b < 0x80 ? 1 : b == 0xfe ? 19 : (b == 0xd3 || b == 0xc5) ? 8 : (b == 0xfd || b == 0xfc) ? 1 : 0;
        if (!len || i + len > avail) len = avail - i;               /* the rest as it is */
        if (b < 0x80 && drop > 0 && len == 1) { drop--; i++; continue; }
        for (int k = 0; k < len; k++) tok[ntok++] = pg->data[(pg->read_p + i + k) & 0xfff];
        i += len;
    }
    g_race_trim += avail - ntok;
    for (int k = 0; k < ntok; k++) pg->data[(pg->read_p + k) & 0xfff] = tok[k];
    for (int k = ntok; k < avail; k++) pg->data[(pg->read_p + k) & 0xfff] = 0;
    pg->write_p = (uint16_t)(pg->read_p + ntok);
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
    if (!running) {
        running = 1; finished = 0; nfin = 0; go = last = GetTickCount();
        EnterCriticalSection(&g_cs); g_host_norder = 0; g_host_order_new = FALSE; LeaveCriticalSection(&g_cs);
        g_race_dgram = g_stat_dgram; g_race_pkts = g_stat_tx;
    }
    int n = NUM_OF_CARS > 4 ? 4 : NUM_OF_CARS;
    if (GetTickCount() - last >= 10000) {
        last = GetTickCount();
        char line[200]; int o = 0;
        for (int i = 0; i < n; i++)
            o += snprintf(line + o, sizeof line - o, " [%s %d,%d lap %d]", car_player(i), (int)CAR_X(i), (int)CAR_Y(i), CAR_LAP(i));
        int rtt = 0;
        for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].srtt > rtt) rtt = g_peer[i].srtt;
        dr_log("net: race cars%s; 10 s: sent %d bytes in %u data packets, %u datagrams with acks, received %d %d %d %d, %d control bytes trimmed, round trip %d ms",
               line, g_race_tx, g_stat_tx - g_race_pkts, g_stat_dgram - g_race_dgram, g_race_rx[0], g_race_rx[1], g_race_rx[2], g_race_rx[3], g_race_trim, rtt);
        g_race_tx = 0; memset(g_race_rx, 0, sizeof g_race_rx); g_race_trim = 0; g_race_dgram = g_stat_dgram; g_race_pkts = g_stat_tx;
    }
    BOOL changed = FALSE;
    for (int i = 0; i < n; i++)
        if (CAR_FINISHED(i) && !(finished & 1 << i)) {
            finished |= 1 << i;
            order[nfin++] = i;
            changed = TRUE;
            places_by_finish(order, nfin, n);
            dr_log("net: finish %s (car %d%s) place %d", car_player(i), i, i == MY_CAR ? ", ours" : "", CAR_PLACE(i));
        }
    if (g_my_slot == 0 && changed && g_count > 1) {                  /* host: our order to everybody */
        uint32_t ids[4];
        for (int k = 0; k < nfin; k++) { int s = car_slot(order[k]); ids[k] = s == g_my_slot ? g_id : s >= 0 ? g_peer[s].id : 0; }
        session_record(K_ORDER, (const uint8_t *)ids, nfin * 4);
    }
    EnterCriticalSection(&g_cs);
    BOOL host_new = g_host_order_new; g_host_order_new = FALSE;
    LeaveCriticalSection(&g_cs);
    if (g_my_slot != 0 && (host_new || (changed && g_host_norder))) apply_host_order(order, nfin, n);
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
        if (i == g_my_slot || !p->q) continue;
        uint8_t a[10]; my_address(i, p->id, a);
        int k; for (k = 0; k < 4 && memcmp(PEER_ADDR_TABLE + k * 10, a, 10); k++) {}
        if (k == 4) continue;            /* not routable yet (before the pre-race barrier): keep it */
        NetPage *pg = PAGE_PLAYER[k];
        while (p->q_r != p->q_w) { pg->data[pg->write_p++ & 0xfff] = p->q[p->q_r++ % QSZ]; g_race_rx[k]++; }
        if (RACE_RUNNING) {
            trim_controls(pg);
            /* lost by the transport (silence, Steam session failure, left): dr.exe's "connection lost" now */
            if (p->lost && !p->fd_sent) { p->fd_sent = TRUE; pg->data[pg->write_p++ & 0xfff] = 0xfd; dr_log("net: %s lost: told the race", p->name); }
        }
    }
    LeaveCriticalSection(&g_cs);
}

/* [___61418h] one byte to everybody (the per-tick control byte, 0xfd/0xfc race events): it ends the tick, so
 * it goes out at once, together with the state record the race queued before it (one datagram per tick) */
void __cdecl net_send_byte(int b)
{
    uint8_t c = (uint8_t)b;
    if (g_session) { session_bytes(&c, 1, TRUE); g_race_tx++; }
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
        session_record(K_BARRIER, rec, 7 + len);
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
        for (int i = 0; i < g_count; i++) if (i != g_my_slot && g_peer[i].q) { g_peer[i].q_r = g_peer[i].q_w; g_peer[i].fd_sent = FALSE; }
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

/* [___61cd0h] "open the network": pages, transport, our address; 1 = ok */
int __cdecl net_init(void)
{
    if (!pages_alloc() || !net_open(g_mode)) { MP_ERROR = 0x65; return 0; }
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
