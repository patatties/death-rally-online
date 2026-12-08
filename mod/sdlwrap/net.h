/* net.h - LAN transport (net.c) for the setup screens (lan.c) */
#ifndef NET_H
#define NET_H
#include <winsock2.h>
#include <stdint.h>

#define NET_MAXP 4

#pragma pack(push, 1)
typedef struct { uint8_t races, weapons, pad[2]; int32_t money; uint8_t tracks[9], pad2[3]; } NetSettings;
#pragma pack(pop)

typedef struct { uint32_t id; char name[12]; struct sockaddr_in addr; DWORD seen; } NetMember;
typedef struct {
    uint32_t host_id; char host[12]; uint8_t players, open, races, weapons; int32_t money; char version[16];
    struct sockaddr_in addr; DWORD seen;
} NetGame;

enum { NJ_NONE, NJ_ASKING, NJ_IN, NJ_STARTED, NJ_CLOSED };

BOOL net_open(void);
uint32_t net_id(void);
void net_set_name(const char *name);
BOOL net_patch(void);                       /* redirect dr.exe's transport sites; FALSE on another build */

void net_lobby(BOOL on);                    /* LAN chat lobby (broadcast) */
BOOL net_host_open(const NetSettings *s);
int net_members(NetMember out[NET_MAXP]);   /* host: us first; joiner: the roster the host sent */
void net_host_close(void);
BOOL net_host_start(const NetSettings *s);  /* sends the start to every member, then the session runs */
void net_search(BOOL on);
int net_games(NetGame *out, int max);       /* games advertised in the last 2.5 s */
BOOL net_join(uint32_t host_id);
int net_join_state(void);                   /* NJ_* */
void net_join_leave(void);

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
#endif
