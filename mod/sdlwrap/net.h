/* net.h - multiplayer transport (net.c) for the setup screens (lan.c), over LAN (UDP) or Steam (steam.c) */
#ifndef NET_H
#define NET_H
#include <winsock2.h>
#include <stdint.h>

#define NET_MAXP 4

enum { NET_LAN = 0, NET_STEAM = 1 };        /* how this machine plays: chosen on the network page */

#pragma pack(push, 1)
typedef struct { uint8_t races, weapons, pad[2]; int32_t money; uint8_t tracks[9], pad2[3]; } NetSettings;
#pragma pack(pop)

/* where a machine is reached: an IPv4 address and port (LAN) or a Steam ID (Steam, through the relay) */
typedef struct { uint8_t kind; uint16_t port; uint32_t ip; uint64_t sid; } NetAddr;

typedef struct { uint32_t id; char name[12]; NetAddr addr; DWORD seen; } NetMember;
typedef struct {
    uint32_t host_id; char host[12]; uint8_t players, open, races, weapons; int32_t money; char version[16];
    NetAddr addr; DWORD seen;
    /* Steam lobby browser */
    uint64_t lobby; int ping; char cc[3]; uint8_t racing, invite; char persona[32];
    uint8_t locked;                         /* the host set a -password */
} NetGame;

enum { NJ_NONE, NJ_ASKING, NJ_IN, NJ_STARTED, NJ_CLOSED };
enum { NJR_NONE, NJR_PASSWORD, NJR_SILENT };   /* net_join_refused: why NJ_CLOSED (silent: never heard from the host) */

BOOL net_open(int mode);                    /* NET_LAN or NET_STEAM; FALSE: not available */
int net_mode(void);
uint32_t net_id(void);
void net_set_name(const char *name);
BOOL net_patch(void);                       /* redirect dr.exe's transport sites; FALSE on another build */

void net_lobby(BOOL on);                    /* LAN: chat lobby (broadcast); Steam: chat with the game's members */
BOOL net_host_open(const NetSettings *s);
int net_members(NetMember out[NET_MAXP]);   /* host: us first; joiner: the roster the host sent */
void net_host_close(void);
BOOL net_host_start(const NetSettings *s);  /* sends the start to every member, then the session runs */
void net_search(BOOL on);
int net_games(NetGame *out, int max);       /* LAN: advertised in the last 2.5 s; Steam: the lobby list */
BOOL net_join(const NetGame *g);
int net_join_state(void);                   /* NJ_* */
const NetSettings *net_join_settings(void); /* joiner: the host's settings from its roster */
void net_join_leave(void);
BOOL net_take_invite(NetGame *g);           /* Steam: an accepted invite / "Join game" (once) */
BOOL net_has_invite(void);
void net_host_password(const char *pw);     /* -password: joiners must give the same (NULL/"": open) */
void net_join_password(const char *pw);     /* what we give when joining */
BOOL net_host_locked(void);
int net_join_refused(void);                 /* NJR_*: why the last join ended (NJ_CLOSED) */
BOOL net_resolve(const char *host, uint16_t port, NetAddr *out);   /* +connect: IPv4 or a host name */

BOOL net_in_session(void);
int net_my_slot(void);
int net_count(void);
const NetSettings *net_settings(void);
const char *net_peer_name(int slot);
int net_take_lost(void);                    /* a slot newly lost, or -1 */
void net_session_end(void);

/* dr.exe's transport functions (also called by lan.c) */
void __cdecl net_flush(void);
void __cdecl net_poll(void);
int __cdecl net_barrier(int phase, int n, const void *data, int len);
int __cdecl net_sort(int len, uint8_t **vp);
void __cdecl net_reset(void);
int __cdecl net_init(void);
void __cdecl net_close_all(void);

/* ---- steam.c: Steam (steam_api.dll, app 480) or, for tests, a fake Steam over loopback UDP
 * (DR_FAKE_STEAM=<folder>: lobbies are files in that folder, messages UDP datagrams) */
const char *steam_unavailable(void);        /* NULL: Steam can be used; else why not ("start Steam first") */
BOOL steam_start(void);                     /* init once (lazy: only when the player picks Steam Game) */
BOOL steam_ready(void);
uint64_t steam_me(void);
const char *steam_persona(void);
const char *steam_friend_name(uint64_t sid);
void steam_send(uint64_t to, const void *data, int n);   /* unreliable, no Nagle; net.c does the rest */
void steam_close(uint64_t to);
void steam_host(BOOL on);                   /* a lobby (+ rich presence) while hosting */
void steam_lobby_type(int who);             /* WHO_ALL (public, default), WHO_FRIENDS, WHO_PRIVATE (invites only) */
void steam_join_lobby(uint64_t lobby);      /* +connect_lobby: find its host; then net_steam_join_request */
const char *steam_join_lobby_failed(void);  /* why that did not work (NULL: not (yet) failed) */
void steam_lobby_data(const char *kv);      /* "key=value\n..." describing the hosted game */
void steam_list(BOOL on);                   /* refresh the lobby list every few seconds while on */
BOOL steam_invite_overlay(void);            /* Steam's invite dialog for our lobby */
void steam_smoke_start(void);                /* tests: DR_STEAM_SMOKE=1, mod/test/steam-smoke.ps1 */
void steam_status(const char *status);      /* rich presence line; NULL clears */
/* called by steam.c (its own thread) */
void net_steam_packet(uint64_t from, const uint8_t *data, int n);
void net_steam_games(const NetGame *g, int n);
void net_steam_join_request(uint64_t host, uint64_t lobby);
void net_steam_failed(uint64_t sid);

/* lan.c: a key the game reads as if pressed (an invite takes the player to the host's game) */
int lan_inject(void *sdl_event);
#endif
