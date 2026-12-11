/* steam.c - Steam for the multiplayer transport (net.c): lobbies, the lobby browser, invites, and datagrams
 * through Steam's relay (no port forwarding). The design follows the author's GTA2 Online project.
 *
 * steam_api.dll (Valve's 32-bit redistributable from the Steamworks SDK, flat API) is loaded at runtime from the
 * game folder, with manual callback dispatch; nothing links against it, so the game runs without it (LAN only).
 * Steam starts only when the player picks "Steam Game" (so single player never shows up as a Steam game).
 * App ID 480 (Spacewar, Valve's shared test app; Death Rally's own app 358270 has no Steamworks lobbies we could
 * use): set in the environment before SteamAPI_InitFlat, also when Steam itself started the game as 358270.
 * settings.ini steam_appid= overrides it.
 *
 *  - hosting: a public Steam lobby with data describing the game: game=death-rally-online and ver=<mod version>
 *    (app 480 is shared by many games: the browser filters on both), the host's name, players, races, money,
 *    weapons, open/racing, its Steam ID, country and ping location; plus rich presence ("connect"), so friends
 *    can use "Join game" in the Steam friends list and the host can invite through the overlay.
 *  - the lobby browser: RequestLobbyList with those filters (worldwide), every 3 s while the list is open;
 *    the ping comes from Steam's ping locations (no packets to the host needed).
 *  - traffic: ISteamNetworkingMessages, unreliable without Nagle delay; net.c's own reliable streams run on
 *    top, the same code as on LAN.
 *  - invites: GameLobbyJoinRequested_t (accepted overlay invite / "Join game" on a lobby) and
 *    GameRichPresenceJoinRequested_t ("Join game" through rich presence) take the player to that host's game.
 *
 * Tests (DR_TEST=1 and DR_FAKE_STEAM=<folder>): a fake Steam behind the same functions, so the background
 * tests run the Steam code path of net.c and lan.c with several instances on one PC: Steam IDs are loopback UDP
 * ports, messages are datagrams (optionally late, jittered and lost: DR_FAKE_LAG/_JITTER ms, DR_FAKE_LOSS %),
 * a hosted lobby is a file in the folder, rewritten every second, and the lobby list reads those files.
 * DR_FAKE_JOIN_REQUEST=1 makes a joiner act as if it accepted an invite to the first lobby it sees.
 */
#include "dronline.h"
#include "net.h"
#include <winsock2.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stddef.h>

#define SAPI __cdecl
#define GAME_KEY "death-rally-online"
#define MAX_LIST 16

typedef struct { int32_t user; int32_t id; uint8_t *param; int32_t size; } CallbackMsg;
typedef struct { int32_t type; int32_t size; union { uint64_t steamid; uint8_t buf[128]; } u; } NetIdentity;
/* SteamNetworkingMessage_t start; the 32-bit steam_api packs it to 4 bytes (GTA2 Online found this the hard way) */
#pragma pack(push, 4)
typedef struct { void *data; int32_t size; uint32_t conn; NetIdentity peer; } NetMessage;
#pragma pack(pop)
typedef struct { uint8_t data[512]; } PingLocation;   /* SteamNetworkPingLocation_t, opaque */
_Static_assert(sizeof(NetIdentity) == 136, "SteamNetworkingIdentity size");
_Static_assert(offsetof(NetMessage, peer) == 12, "SteamNetworkingMessage_t layout (32-bit)");

enum { CB_LOBBY_JOIN_REQ = 333, CB_RICH_JOIN_REQ = 337, CB_LOBBY_ENTER = 504, CB_LOBBY_MATCH_LIST = 510, CB_LOBBY_CREATED = 513, CB_CALL_DONE = 703,
       CB_MSG_SESSION_REQUEST = 1251, CB_MSG_SESSION_FAILED = 1252 };
#define ID_STEAMID 16                 /* k_ESteamNetworkingIdentityType_SteamID */
#define SEND_UNRELIABLE (1 | 32)      /* k_nSteamNetworkingSend_UnreliableNoNagle | AutoRestartBrokenSession */

static struct {
    BOOL tried, ready, fake;
    HMODULE dll;
    uint64_t me; char persona[64]; char why[64];
    CRITICAL_SECTION lock;
    /* what net.c wants (under lock); the Steam thread makes it so */
    BOOL want_host, want_list; char kv[640]; char status[96]; BOOL status_dirty;
    char list_ver[32];                               /* the version the browser lists (the smoke test: its own) */
    BOOL smoke_seen;                                 /* the smoke test found its own lobby in the list */
    int who;                                         /* -who: WHO_ALL (public lobby), WHO_FRIENDS, WHO_PRIVATE */
    uint64_t join_lobby, join_call; BOOL join_pending; DWORD join_t0; char join_fail[96];   /* +connect_lobby */
    /* the Steam thread's state */
    uint64_t lobby, lobby_call, list_call; DWORD last_list; char kv_set[640]; BOOL loc_set;
    NetGame list[MAX_LIST]; int nlist;               /* last lobby list (for names) */
    /* real Steam */
    int32_t pipe; void *user, *friends, *mm, *nm, *utils, *nu;
    BOOL (SAPI *IsRunning)(void);
    int (SAPI *InitFlat)(char *);
    int32_t (SAPI *GetHSteamPipe)(void);
    void (SAPI *MDInit)(void);
    void (SAPI *MDRunFrame)(int32_t);
    bool (SAPI *MDNext)(int32_t, CallbackMsg *);
    void (SAPI *MDFree)(int32_t);
    bool (SAPI *MDCallResult)(int32_t, uint64_t, void *, int, int, bool *);
    void *(SAPI *User)(void);
    uint64_t (SAPI *GetSteamID)(void *);
    void *(SAPI *Friends)(void);
    const char *(SAPI *PersonaName)(void *);
    const char *(SAPI *FriendName)(void *, uint64_t);
    bool (SAPI *SetRichPresence)(void *, const char *, const char *);
    void (SAPI *ClearRichPresence)(void *);
    void (SAPI *InviteDialog)(void *, uint64_t);
    void *(SAPI *MM)(void);
    uint64_t (SAPI *CreateLobby)(void *, int, int);
    uint64_t (SAPI *JoinLobby)(void *, uint64_t);
    void (SAPI *LeaveLobby)(void *, uint64_t);
    bool (SAPI *SetLobbyData)(void *, uint64_t, const char *, const char *);
    bool (SAPI *SetLobbyJoinable)(void *, uint64_t, bool);
    void (SAPI *AddStringFilter)(void *, const char *, const char *, int);
    void (SAPI *AddDistanceFilter)(void *, int);
    void (SAPI *AddCountFilter)(void *, int);
    uint64_t (SAPI *RequestLobbyList)(void *);
    uint64_t (SAPI *GetLobbyByIndex)(void *, int);
    const char *(SAPI *GetLobbyData)(void *, uint64_t, const char *);
    void *(SAPI *NM)(void);
    int (SAPI *SendMessageToUser)(void *, const NetIdentity *, const void *, uint32_t, int, int);
    int (SAPI *ReceiveMessages)(void *, int, NetMessage **, int);
    bool (SAPI *AcceptSession)(void *, const NetIdentity *);
    bool (SAPI *CloseSession)(void *, const NetIdentity *);
    void (SAPI *Release)(NetMessage *);
    void *(SAPI *Utils)(void);
    uint32_t (SAPI *GetAppID)(void *);
    const char *(SAPI *GetIPCountry)(void *);
    void *(SAPI *NU)(void);
    void (SAPI *InitRelay)(void *);
    float (SAPI *GetLocalPing)(void *, PingLocation *);
    void (SAPI *PingToString)(void *, const PingLocation *, char *, int);
    bool (SAPI *ParsePing)(void *, const char *, PingLocation *);
    int (SAPI *EstimatePing)(void *, const PingLocation *);
    void (SAPI *SetDebugOutput)(void *, int, void (__cdecl *)(int, const char *));
    /* fake Steam */
    SOCKET sock; int port; char dir[MAX_PATH]; int lag, jitter, loss; BOOL join_request, join_done;
} st;

/* ---------------------------------------------------------------- helpers */

static void ascii(char *s)                    /* the game's font has ASCII only */
{
    for (; *s; s++) if ((unsigned char)*s < 32 || (unsigned char)*s > 126) *s = '?';
}

static NetIdentity identity(uint64_t sid)
{
    NetIdentity id; memset(&id, 0, sizeof id);
    id.type = ID_STEAMID; id.size = 8; id.u.steamid = sid;
    return id;
}

static int lobby_type(void) { return st.who == WHO_FRIENDS ? 1 : st.who == WHO_PRIVATE ? 0 : 2; }   /* k_ELobbyType */
static const char *who_name(void) { return st.who == WHO_FRIENDS ? "friends-only" : st.who == WHO_PRIVATE ? "private" : "public"; }

/* a lobby described by key lookups -> a game of the browser; FALSE: not ours / another version */
typedef const char *(*KeyFn)(void *ctx, const char *key);
static BOOL game_of(KeyFn get, void *ctx, uint64_t lobby, NetGame *g)
{
    const char *game = get(ctx, "game"), *ver = get(ctx, "ver");
    if (!game || strcmp(game, GAME_KEY) || !ver || strcmp(ver, st.list_ver)) return FALSE;   /* Steam filters too */
    const char *sid = get(ctx, "sid");
    memset(g, 0, sizeof *g);
    snprintf(g->version, sizeof g->version, "%s", DR_VERSION);         /* (lookups may reuse their buffers) */
    g->addr.kind = NET_STEAM; g->addr.sid = sid ? strtoull(sid, NULL, 10) : 0;
    if (!g->addr.sid) return FALSE;
    g->lobby = lobby;
    g->host_id = (uint32_t)strtoul(get(ctx, "hid") ? get(ctx, "hid") : "0", NULL, 16);
    snprintf(g->host, sizeof g->host, "%s", get(ctx, "host") ? get(ctx, "host") : "?");
    snprintf(g->persona, sizeof g->persona, "%s", get(ctx, "persona") ? get(ctx, "persona") : "");
    ascii(g->host); ascii(g->persona);
    g->players = (uint8_t)atoi(get(ctx, "players") ? get(ctx, "players") : "0");
    g->open = (uint8_t)atoi(get(ctx, "open") ? get(ctx, "open") : "0");
    g->races = (uint8_t)atoi(get(ctx, "races") ? get(ctx, "races") : "0");
    g->money = atoi(get(ctx, "money") ? get(ctx, "money") : "0");
    g->weapons = (uint8_t)atoi(get(ctx, "weapons") ? get(ctx, "weapons") : "0");
    g->racing = get(ctx, "state") && !strcmp(get(ctx, "state"), "racing");
    g->locked = get(ctx, "pw") && !strcmp(get(ctx, "pw"), "1");
    const char *cc = get(ctx, "cc");
    if (cc && strlen(cc) == 2) { g->cc[0] = cc[0]; g->cc[1] = cc[1]; }
    g->ping = -1;
    return TRUE;
}

/* ---------------------------------------------------------------- real Steam */

static void __cdecl steamnet_debug(int level, const char *msg)
{
    static int count;                    /* enough to see a failing connection, not a flood */
    if (count++ < 200) dr_log("steamnet[%d]: %s", level, msg);
    else dr_dbg("steamnet[%d]: %s", level, msg);   /* debug: all of them */
}

/* Valve's steam_api.dll is also inside our SDL.dll (mod/steam/steam_api.dll, built in with .incbin). Why: the
 * one-file DeathRally.exe of 0.3.x and older had no steam_api.dll, and its launcher (which an update never
 * replaces) only rewrites the files its archive already holds, so such an exe updated to 0.4+ never got one;
 * a folder install may also have lost it. When the file next to our SDL.dll is missing (or unusable), this copy
 * is written there, or, where that folder is not writable, to %TEMP%\DeathRally-steam-<version>. */
__asm__(".section .rdata,\"dr\"\n.balign 16\n.globl _steam_dll_blob\n_steam_dll_blob:\n.incbin \"steam_api.dll\"\n"
        ".globl _steam_dll_blob_end\n_steam_dll_blob_end:\n.text\n");
extern const unsigned char steam_dll_blob[], steam_dll_blob_end[];

static BOOL write_blob(const char *path)
{
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s.%lu.tmp", path, GetCurrentProcessId());
    HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD n = (DWORD)(steam_dll_blob_end - steam_dll_blob), w = 0;
    BOOL ok = WriteFile(h, steam_dll_blob, n, &w, NULL) && w == n;
    DWORD err = GetLastError();
    CloseHandle(h);
    if (ok && !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { ok = FALSE; err = GetLastError(); }
    if (!ok) { DeleteFileA(tmp); SetLastError(err); }
    return ok;
}

static HMODULE try_load(const char *path)
{
    HMODULE m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) { dr_log("steam: cannot load %s (error %lu)", path, GetLastError()); return NULL; }
    if (!GetProcAddress(m, "SteamAPI_InitFlat") || !GetProcAddress(m, "SteamAPI_IsSteamRunning")) {
        dr_log("steam: %s is too old (no SteamAPI_InitFlat)", path);
        FreeLibrary(m);
        return NULL;
    }
    return m;
}

static BOOL load_dll(void)
{
    static BOOL failed;
    if (st.dll) return TRUE;
    if (failed) return FALSE;                          /* logged once; the network page asks every redraw */
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\steam_api.dll", g_game_dir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        if (write_blob(path)) dr_log("steam: steam_api.dll was missing in %s: written from SDL.dll", g_game_dir);
        else dr_log("steam: steam_api.dll is missing in %s and cannot be written there (error %lu)", g_game_dir, GetLastError());
    }
    st.dll = try_load(path);
    if (!st.dll) {                                     /* not writable there, or a damaged / old file */
        char dir[MAX_PATH] = "";
        GetTempPathA(sizeof dir, dir);
        size_t n = strlen(dir);
        snprintf(dir + n, sizeof dir - n, "DeathRally-steam-%s", DR_VERSION);
        CreateDirectoryA(dir, NULL);
        snprintf(path, sizeof path, "%s\\steam_api.dll", dir);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES || write_blob(path)) st.dll = try_load(path);
        else dr_log("steam: cannot write %s (error %lu)", path, GetLastError());
        if (st.dll) dr_log("steam: using %s", path);
    }
    if (!st.dll) { failed = TRUE; return FALSE; }
    st.IsRunning = (void *)GetProcAddress(st.dll, "SteamAPI_IsSteamRunning");
    return TRUE;
}

/* at start: puts steam_api.dll next to our SDL.dll when it is missing (without loading it) */
void steam_dll_check(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\steam_api.dll", g_game_dir);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    if (write_blob(path)) dr_log("steam: steam_api.dll was missing in %s: written from SDL.dll", g_game_dir);
    else dr_log("steam: steam_api.dll is missing in %s and cannot be written there (error %lu)", g_game_dir, GetLastError());
}

static const char *ld(void *ctx, const char *key)     /* lobby data of a listed lobby */
{
    const char *v = st.GetLobbyData(st.mm, *(uint64_t *)ctx, key);
    return v && v[0] ? v : NULL;
}

static void real_callbacks(void)
{
    st.MDRunFrame(st.pipe);
    CallbackMsg cb;
    NetGame list[MAX_LIST]; int nlist = -1;
    uint64_t join_host = 0, join_lobby = 0, failed[8]; int nfailed = 0;
    while (st.MDNext(st.pipe, &cb)) {
        dr_dbg("steam: callback %d", (int)cb.id);
        if (cb.id == CB_CALL_DONE) {
            uint64_t call; memcpy(&call, cb.param, 8);
            if (call && call == st.lobby_call) {
                uint8_t res[16]; bool bad = true;
                st.lobby_call = 0;
                if (st.MDCallResult(st.pipe, call, res, sizeof res, CB_LOBBY_CREATED, &bad) && !bad && *(int32_t *)res == 1) {
                    memcpy(&st.lobby, res + 8, 8);
                    char v[64];
                    snprintf(v, sizeof v, "%llu", (unsigned long long)st.me);
                    st.SetLobbyData(st.mm, st.lobby, "sid", v);
                    st.SetLobbyData(st.mm, st.lobby, "persona", st.persona);
                    const char *cc = st.GetIPCountry ? st.GetIPCountry(st.utils) : NULL;
                    if (cc) st.SetLobbyData(st.mm, st.lobby, "cc", cc);
                    st.kv_set[0] = 0; st.loc_set = FALSE;
                    snprintf(v, sizeof v, "+connect_lobby %llu", (unsigned long long)st.lobby);
                    if (st.who != WHO_PRIVATE) st.SetRichPresence(st.friends, "connect", v);   /* private: invites only */
                    if (st.who == WHO_ALL) dr_log("steam: lobby created (public: in the lobby browser of everyone with version %s)", DR_VERSION);
                    else dr_log("steam: lobby created (%s: not in the lobby browser; %s)", who_name(),
                                st.who == WHO_FRIENDS ? "friends join through Steam's friends list or an invite" : "only by invite, F2");
                    if (!st.want_host) { st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; }
                } else dr_log("steam: creating the lobby failed");
            } else if (call && call == st.list_call) {
                uint32_t count = 0; bool bad = true;
                st.list_call = 0;
                if (st.MDCallResult(st.pipe, call, &count, sizeof count, CB_LOBBY_MATCH_LIST, &bad) && !bad) {
                    nlist = 0;
                    for (uint32_t i = 0; i < count && nlist < MAX_LIST; i++) {
                        uint64_t l = st.GetLobbyByIndex(st.mm, (int)i);
                        if (st.lobby && l == st.lobby) st.smoke_seen = TRUE;
                        if (!game_of(ld, &l, l, &list[nlist])) continue;
                        if (list[nlist].addr.sid == st.me) continue;       /* our own lobby */
                        const char *loc = ld(&l, "loc");
                        PingLocation pl;
                        if (loc && st.ParsePing && st.ParsePing(st.nu, loc, &pl)) list[nlist].ping = st.EstimatePing(st.nu, &pl);
                        nlist++;
                    }
                    static int last = -1;
                    if ((int)count != last) dr_log("steam: lobby list: %u lobbies of version %s, %d listed", (unsigned)(last = (int)count), DR_VERSION, nlist);
                } else dr_log("steam: lobby list request failed");
            } else if (call && call == st.join_call) {      /* +connect_lobby: entered the lobby (LobbyEnter_t) */
                uint8_t res[24]; bool bad = true;
                st.join_call = 0;
                uint32_t resp = 0;
                if (st.MDCallResult(st.pipe, call, res, sizeof res, CB_LOBBY_ENTER, &bad) && !bad) memcpy(&resp, res + 16, 4);
                uint64_t l = st.join_lobby;
                NetGame g;
                if (resp != 1) snprintf(st.join_fail, sizeof st.join_fail, "Steam did not let us into lobby %llu (response %u)", (unsigned long long)l, resp);
                else if (!game_of(ld, &l, l, &g)) {
                    const char *ver = ld(&l, "ver");
                    snprintf(st.join_fail, sizeof st.join_fail, ver ? "the lobby is a game of version %s (we are %s)" : "the lobby is not a Death Rally Online game", ver ? ver : "", DR_VERSION);
                } else { join_host = g.addr.sid; join_lobby = l; }
                st.LeaveLobby(st.mm, l);        /* our own handshake with the host does the rest (as for invites) */
                st.join_pending = FALSE;
                if (st.join_fail[0]) dr_log("steam: +connect_lobby: %s", st.join_fail);
                else dr_log("steam: +connect_lobby: lobby found, asking its host");
            }
        } else if (cb.id == CB_MSG_SESSION_REQUEST) {
            NetIdentity *id = (NetIdentity *)cb.param;
            bool ok = st.AcceptSession(st.nm, id);
            dr_log("steam: connection request from %s: %s", id->type == ID_STEAMID ? st.FriendName(st.friends, id->u.steamid) : "?",
                   ok ? "accepted" : "ACCEPT FAILED");
        } else if (cb.id == CB_MSG_SESSION_FAILED) {
            /* SteamNetConnectionInfo_t: identity (136) ... state at 176, end reason at 180, debug text at 184 */
            NetIdentity *id = (NetIdentity *)cb.param;
            int32_t state, reason; memcpy(&state, cb.param + 176, 4); memcpy(&reason, cb.param + 180, 4);
            char dbg[129]; memcpy(dbg, cb.param + 184, 128); dbg[128] = 0;
            dr_log("steam: connection to %s failed (state %d, reason %d: %s)", id->type == ID_STEAMID ? st.FriendName(st.friends, id->u.steamid) : "?", state, reason, dbg);
            if (id->type == ID_STEAMID && nfailed < 8) failed[nfailed++] = id->u.steamid;
        } else if (cb.id == CB_LOBBY_JOIN_REQ) {           /* accepted an invite / "Join game" on a lobby */
            memcpy(&join_lobby, cb.param, 8); memcpy(&join_host, cb.param + 8, 8);
        } else if (cb.id == CB_RICH_JOIN_REQ) {            /* "Join game" through rich presence */
            memcpy(&join_host, cb.param, 8);
            const char *c = (const char *)cb.param + 8, *l = strstr(c, "+connect_lobby ");
            join_lobby = l ? strtoull(l + 15, NULL, 10) : 0;
        }
        st.MDFree(st.pipe);
    }
    /* to net.c without our lock held (it takes its own) */
    LeaveCriticalSection(&st.lock);
    if (nlist >= 0) {
        net_steam_games(list, nlist);
        EnterCriticalSection(&st.lock); memcpy(st.list, list, sizeof list); st.nlist = nlist; LeaveCriticalSection(&st.lock);
    }
    if (join_host) net_steam_join_request(join_host, join_lobby);
    for (int i = 0; i < nfailed; i++) net_steam_failed(failed[i]);
    EnterCriticalSection(&st.lock);
}

static void real_step(void)
{
    real_callbacks();
    DWORD now = GetTickCount();
    if (st.want_host && !st.lobby && !st.lobby_call) {
        st.lobby_call = st.CreateLobby(st.mm, lobby_type(), 4);
        dr_log("steam: creating a %s lobby", who_name());
    }
    if (st.join_pending && !st.join_call) {               /* +connect_lobby: enter it to read who hosts it */
        if (!st.JoinLobby) { snprintf(st.join_fail, sizeof st.join_fail, "this steam_api.dll cannot join lobbies"); st.join_pending = FALSE; }
        else { st.join_call = st.JoinLobby(st.mm, st.join_lobby); st.join_t0 = now; dr_log("steam: +connect_lobby: looking up lobby %llu", (unsigned long long)st.join_lobby); }
    }
    if (st.join_pending && st.join_call && now - st.join_t0 > 15000) {
        st.join_call = 0; st.join_pending = FALSE;
        snprintf(st.join_fail, sizeof st.join_fail, "no answer from Steam about lobby %llu", (unsigned long long)st.join_lobby);
        dr_log("steam: +connect_lobby: %s", st.join_fail);
    }
    if (!st.want_host && st.lobby) {
        st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; st.kv_set[0] = 0;
        st.SetRichPresence(st.friends, "connect", "");
        dr_log("steam: left our lobby");
    }
    if (st.lobby && strcmp(st.kv, st.kv_set)) {
        strcpy(st.kv_set, st.kv);
        char tmp[sizeof st.kv]; strcpy(tmp, st.kv);
        for (char *line = strtok(tmp, "\n"); line; line = strtok(NULL, "\n")) {
            char *eq = strchr(line, '=');
            if (eq) { *eq = 0; st.SetLobbyData(st.mm, st.lobby, line, eq + 1); }
        }
        st.SetLobbyJoinable(st.mm, st.lobby, strstr(st.kv, "\nopen=1") != NULL);
    }
    static DWORD last_loc;
    if (st.lobby && !st.loc_set && st.GetLocalPing && now - last_loc > 2000) {
        last_loc = now;
        PingLocation pl; char s[1024];
        if (st.GetLocalPing(st.nu, &pl) >= 0) { st.PingToString(st.nu, &pl, s, sizeof s); st.SetLobbyData(st.mm, st.lobby, "loc", s); st.loc_set = TRUE; }
    }
    if (st.list_call && now - st.last_list > 15000) st.list_call = 0;        /* no answer: ask again */
    if (st.want_list && !st.list_call && now - st.last_list >= 3000) {
        st.last_list = now;
        st.AddStringFilter(st.mm, "game", GAME_KEY, 0 /* k_ELobbyComparisonEqual */);
        st.AddStringFilter(st.mm, "ver", st.list_ver, 0);
        st.AddDistanceFilter(st.mm, 3 /* k_ELobbyDistanceFilterWorldwide */);
        if (st.AddCountFilter) st.AddCountFilter(st.mm, 50);
        st.list_call = st.RequestLobbyList(st.mm);
    }
    if (st.status_dirty) {
        st.status_dirty = FALSE;
        if (st.status[0]) st.SetRichPresence(st.friends, "status", st.status);
        else st.ClearRichPresence(st.friends);
    }
    NetMessage *msgs[64];
    int n = st.ReceiveMessages(st.nm, 0, msgs, 64);
    LeaveCriticalSection(&st.lock);
    for (int i = 0; i < n; i++) {
        NetMessage *m = msgs[i];
        if (m->peer.type == ID_STEAMID && m->size > 0) net_steam_packet(m->peer.u.steamid, m->data, m->size);
        st.Release(m);
    }
    EnterCriticalSection(&st.lock);
}

static BOOL real_start(void)
{
    if (!load_dll()) { snprintf(st.why, sizeof st.why, "steam_api.dll missing"); return FALSE; }
#define SF(field, name) if (!(*(FARPROC *)&st.field = GetProcAddress(st.dll, name))) { dr_log("steam: %s missing", name); snprintf(st.why, sizeof st.why, "old steam_api.dll"); return FALSE; }
    SF(InitFlat, "SteamAPI_InitFlat") SF(GetHSteamPipe, "SteamAPI_GetHSteamPipe")
    SF(MDInit, "SteamAPI_ManualDispatch_Init") SF(MDRunFrame, "SteamAPI_ManualDispatch_RunFrame")
    SF(MDNext, "SteamAPI_ManualDispatch_GetNextCallback") SF(MDFree, "SteamAPI_ManualDispatch_FreeLastCallback")
    SF(MDCallResult, "SteamAPI_ManualDispatch_GetAPICallResult")
    SF(User, "SteamAPI_SteamUser_v023") SF(GetSteamID, "SteamAPI_ISteamUser_GetSteamID")
    SF(Friends, "SteamAPI_SteamFriends_v017") SF(PersonaName, "SteamAPI_ISteamFriends_GetPersonaName")
    SF(FriendName, "SteamAPI_ISteamFriends_GetFriendPersonaName")
    SF(SetRichPresence, "SteamAPI_ISteamFriends_SetRichPresence") SF(ClearRichPresence, "SteamAPI_ISteamFriends_ClearRichPresence")
    SF(InviteDialog, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog")
    SF(MM, "SteamAPI_SteamMatchmaking_v009") SF(CreateLobby, "SteamAPI_ISteamMatchmaking_CreateLobby")
    SF(LeaveLobby, "SteamAPI_ISteamMatchmaking_LeaveLobby") SF(SetLobbyData, "SteamAPI_ISteamMatchmaking_SetLobbyData")
    SF(SetLobbyJoinable, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable")
    SF(AddStringFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter")
    SF(AddDistanceFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter")
    SF(RequestLobbyList, "SteamAPI_ISteamMatchmaking_RequestLobbyList")
    SF(GetLobbyByIndex, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex") SF(GetLobbyData, "SteamAPI_ISteamMatchmaking_GetLobbyData")
    SF(NM, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002")
    SF(SendMessageToUser, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser")
    SF(ReceiveMessages, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel")
    SF(AcceptSession, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser")
    SF(CloseSession, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser")
    SF(Release, "SteamAPI_SteamNetworkingMessage_t_Release")
    SF(Utils, "SteamAPI_SteamUtils_v010") SF(GetAppID, "SteamAPI_ISteamUtils_GetAppID")
    SF(NU, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004") SF(InitRelay, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess")
#undef SF
    /* optional */
    st.AddCountFilter = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter");
    st.JoinLobby = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamMatchmaking_JoinLobby");
    st.GetIPCountry = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamUtils_GetIPCountry");
    st.GetLocalPing = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_GetLocalPingLocation");
    st.PingToString = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString");
    st.ParsePing = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_ParsePingLocationString");
    st.EstimatePing = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_EstimatePingTimeFromLocalHost");
    if (!st.GetLocalPing || !st.PingToString || !st.ParsePing || !st.EstimatePing) st.GetLocalPing = NULL, st.ParsePing = NULL;
    st.SetDebugOutput = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction");
    if (!st.IsRunning || !st.IsRunning()) { snprintf(st.why, sizeof st.why, "start Steam first"); return FALSE; }
    /* app 480 also when Steam started the game as Death Rally (358270): its lobbies are where the others are */
    const char *app = setting("steam_appid", "480");
    SetEnvironmentVariableA("SteamAppId", app);
    SetEnvironmentVariableA("SteamGameId", app);
    char err[1024] = "";
    int r = st.InitFlat(err);
    if (r != 0) { dr_log("steam: not available (%d: %s)", r, err); snprintf(st.why, sizeof st.why, "Steam did not start"); return FALSE; }
    st.MDInit();
    st.pipe = st.GetHSteamPipe();
    st.user = st.User(); st.friends = st.Friends(); st.mm = st.MM(); st.nm = st.NM(); st.utils = st.Utils(); st.nu = st.NU();
    st.me = st.GetSteamID(st.user);
    snprintf(st.persona, sizeof st.persona, "%s", st.PersonaName(st.friends));
    if (st.SetDebugOutput) st.SetDebugOutput(st.nu, DR_DEBUG_ON ? 5 : 4 /* Msg (debug log) : Warning */, steamnet_debug);
    st.InitRelay(st.nu);
    dr_log("steam: ready, app %u", st.GetAppID(st.utils));   /* no account name or ID in the log */
    return TRUE;
}

/* ---------------------------------------------------------------- fake Steam (tests) */

#define FAKE_PORT 27900
#define FAKE_ID(port) (0x0110000100000000ull | (uint64_t)(port))

typedef struct { DWORD due; uint64_t to; int n; uint8_t data[1400]; } Delayed;
static Delayed g_delayed[2048]; static int g_ndelayed;

static void fake_raw_send(uint64_t to, const void *p, int n)
{
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((u_short)(to & 0xffff));
    sendto(st.sock, (const char *)p, n, 0, (struct sockaddr *)&a, sizeof a);
}

static void fake_lobby_path(char *out, size_t cap, uint64_t sid) { snprintf(out, cap, "%s\\lobby-%llx.txt", st.dir, (unsigned long long)sid); }

typedef struct { char kv[1024]; } KvCtx;
static const char *kv_get(void *ctx, const char *key)
{
    static char val[8][160]; static int slot;
    const char *s = ((KvCtx *)ctx)->kv; size_t kl = strlen(key);
    for (const char *l = s; *l; ) {
        const char *e = strchr(l, '\n'); if (!e) e = l + strlen(l);
        if ((size_t)(e - l) > kl && !strncmp(l, key, kl) && l[kl] == '=') {
            char *o = val[slot++ & 7]; size_t n = (size_t)(e - l - kl - 1); if (n > 159) n = 159;
            memcpy(o, l + kl + 1, n); o[n] = 0; if (n && o[n - 1] == '\r') o[n - 1] = 0;
            return o[0] ? o : NULL;
        }
        l = *e ? e + 1 : e;
    }
    return NULL;
}

static void fake_step(void)
{
    DWORD now = GetTickCount();
    static DWORD last_write, last_scan;
    char path[MAX_PATH];
    fake_lobby_path(path, sizeof path, st.me);
    if (st.want_host && now - last_write >= 1000) {           /* our lobby: rewritten every second */
        last_write = now;
        if (!st.lobby) { st.lobby = st.me; dr_log("steam(fake): lobby created"); }
        char tmp[MAX_PATH]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            fprintf(f, "%ssid=%llu\npersona=%s\ncc=NL\nwho=%d\n", st.kv, (unsigned long long)st.me, st.persona, st.who);
            fclose(f);
            MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
        }
    }
    if (!st.want_host && st.lobby) { DeleteFileA(path); st.lobby = 0; dr_log("steam(fake): left our lobby"); }
    if ((st.want_list || (st.join_request && !st.join_done)) && now - last_scan >= 1500) {
        last_scan = now;
        NetGame list[MAX_LIST]; int n = 0;
        char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\lobby-*.txt", st.dir);
        WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
        FILETIME ft; GetSystemTimeAsFileTime(&ft);
        ULONGLONG t_now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
                if (t_now - t > 5ull * 10000000ull || n >= MAX_LIST) continue;       /* older than 5 s: gone */
                char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", st.dir, fd.cFileName);
                KvCtx c; memset(&c, 0, sizeof c);
                FILE *f = fopen(p, "rb");
                if (!f) continue;
                fread(c.kv, 1, sizeof c.kv - 1, f); fclose(f);
                NetGame g;
                if (!game_of(kv_get, &c, 0, &g) || g.addr.sid == st.me) continue;
                if (kv_get(&c, "who") && atoi(kv_get(&c, "who")) != WHO_ALL) continue;   /* friends-only / private: not listed */
                g.lobby = g.addr.sid;
                g.ping = st.lag ? 2 * st.lag + st.jitter : 1;
                list[n++] = g;
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        { static int last = -1; if (n != last) dr_log("steam(fake): lobby list: %d game(s)", last = n); }
        memcpy(st.list, list, sizeof list); st.nlist = n;
        LeaveCriticalSection(&st.lock);
        if (st.want_list) net_steam_games(list, n);
        if (st.join_request && !st.join_done && n) {
            st.join_done = TRUE;
            dr_log("steam(fake): acting on a join request for %s's game", list[0].host);
            net_steam_join_request(list[0].addr.sid, list[0].lobby);
        }
        EnterCriticalSection(&st.lock);
    }
    if (st.join_pending) {                                    /* +connect_lobby: a fake lobby id is its host's id */
        st.join_pending = FALSE;
        char p[MAX_PATH]; fake_lobby_path(p, sizeof p, st.join_lobby);
        KvCtx c; memset(&c, 0, sizeof c);
        FILE *f = fopen(p, "rb");
        if (f) { fread(c.kv, 1, sizeof c.kv - 1, f); fclose(f); }
        NetGame g;
        if (!f) snprintf(st.join_fail, sizeof st.join_fail, "no lobby %llu (gone, or a wrong id)", (unsigned long long)st.join_lobby);
        else if (!game_of(kv_get, &c, 0, &g)) snprintf(st.join_fail, sizeof st.join_fail, "the lobby is a game of version %s (we are %s)", kv_get(&c, "ver") ? kv_get(&c, "ver") : "?", DR_VERSION);
        if (st.join_fail[0]) dr_log("steam(fake): +connect_lobby: %s", st.join_fail);
        else {
            dr_log("steam(fake): +connect_lobby: lobby found, asking its host");
            LeaveCriticalSection(&st.lock);
            net_steam_join_request(g.addr.sid, st.join_lobby);
            EnterCriticalSection(&st.lock);
        }
    }
    if (st.status_dirty) { st.status_dirty = FALSE; dr_log("steam(fake): rich presence '%s'", st.status); }
    /* late datagrams that are due */
    for (int i = 0; i < g_ndelayed; ) {
        if ((int32_t)(now - g_delayed[i].due) >= 0) { fake_raw_send(g_delayed[i].to, g_delayed[i].data, g_delayed[i].n); g_delayed[i] = g_delayed[--g_ndelayed]; }
        else i++;
    }
    LeaveCriticalSection(&st.lock);
    static uint8_t buf[0x2000];
    for (;;) {
        u_long avail = 0; ioctlsocket(st.sock, FIONREAD, &avail);
        if (!avail) break;
        struct sockaddr_in from; int fl = sizeof from;
        int n = recvfrom(st.sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) continue;
        net_steam_packet(FAKE_ID(ntohs(from.sin_port)), buf, n);
    }
    EnterCriticalSection(&st.lock);
}

static BOOL fake_start(void)
{
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return FALSE;
    st.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    DWORD off = FALSE, br = 0; WSAIoctl(st.sock, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, NULL, 0, &br, NULL, NULL);
    int buf = 1 << 20; setsockopt(st.sock, SOL_SOCKET, SO_RCVBUF, (char *)&buf, sizeof buf);
    for (int i = 0; i < 16 && !st.port; i++) {
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET; a.sin_port = htons((u_short)(FAKE_PORT + i)); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (!bind(st.sock, (struct sockaddr *)&a, sizeof a)) st.port = FAKE_PORT + i;
    }
    if (!st.port) { snprintf(st.why, sizeof st.why, "fake Steam: no port"); return FALSE; }
    u_long nb = 1; ioctlsocket(st.sock, FIONBIO, &nb);
    st.me = FAKE_ID(st.port);
    char v[64] = "";
    if (!GetEnvironmentVariableA("DR_FAKE_STEAM_NAME", st.persona, sizeof st.persona)) snprintf(st.persona, sizeof st.persona, "Fake%d", st.port - FAKE_PORT);
    st.lag = GetEnvironmentVariableA("DR_FAKE_LAG", v, sizeof v) ? atoi(v) : 0;
    st.jitter = GetEnvironmentVariableA("DR_FAKE_JITTER", v, sizeof v) ? atoi(v) : 0;
    st.loss = GetEnvironmentVariableA("DR_FAKE_LOSS", v, sizeof v) ? atoi(v) : 0;
    st.join_request = env_is("DR_FAKE_JOIN_REQUEST", "1");
    srand(GetTickCount() ^ GetCurrentProcessId());
    dr_log("steam(fake): ready as %s on port %d, lag %d ms, jitter %d ms, loss %d%%", st.persona, st.port, st.lag, st.jitter, st.loss);
    return TRUE;
}

/* ---------------------------------------------------------------- the Steam thread and net.c's functions */

static DWORD WINAPI steam_thread(void *arg)
{
    (void)arg;
    timeBeginPeriod(1);
    EnterCriticalSection(&st.lock);
    for (;;) {
        if (st.fake) fake_step(); else real_step();
        LeaveCriticalSection(&st.lock);
        Sleep(1);
        EnterCriticalSection(&st.lock);
    }
    return 0;
}

static void fake_config(void)
{
    static BOOL done;
    if (done) return;
    done = TRUE;
    st.fake = g_test && GetEnvironmentVariableA("DR_FAKE_STEAM", st.dir, sizeof st.dir) && st.dir[0];
    snprintf(st.list_ver, sizeof st.list_ver, "%s", DR_VERSION);
}

const char *steam_unavailable(void)
{
    fake_config();
    if (st.fake) return st.tried && !st.ready ? st.why : NULL;
    if (st.ready) return NULL;
    if (st.tried) return st.why[0] ? st.why : "Steam did not start";
    if (!load_dll()) return "steam_api.dll missing";
    if (!st.IsRunning) return "old steam_api.dll";
    if (!st.IsRunning()) return "start Steam first";
    return NULL;
}

BOOL steam_start(void)
{
    if (st.ready) return TRUE;
    fake_config();
    if (!st.tried) InitializeCriticalSection(&st.lock);
    else if (!st.fake && st.why[0] && strcmp(st.why, "start Steam first")) return FALSE;   /* only "not running" is retried */
    st.tried = TRUE; st.why[0] = 0;
    if (!(st.fake ? fake_start() : real_start())) { dr_log("steam: not available (%s)", st.why); return FALSE; }
    st.ready = TRUE;
    HANDLE t = CreateThread(NULL, 0, steam_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    return TRUE;
}

BOOL steam_ready(void) { return st.ready; }
uint64_t steam_me(void) { return st.me; }
const char *steam_persona(void) { return st.persona; }

const char *steam_friend_name(uint64_t sid)
{
    static char name[8][64]; static int slot;
    char *o = name[slot++ & 7];
    snprintf(o, 64, "?");
    if (!st.ready) return o;
    if (!st.fake) snprintf(o, 64, "%s", st.FriendName(st.friends, sid));
    else {
        EnterCriticalSection(&st.lock);
        for (int i = 0; i < st.nlist; i++) if (st.list[i].addr.sid == sid) snprintf(o, 64, "%s", st.list[i].persona);
        LeaveCriticalSection(&st.lock);
    }
    ascii(o);
    return o;
}

void steam_send(uint64_t to, const void *data, int n)
{
    if (!st.ready || n <= 0) return;
    if (!st.fake) {
        NetIdentity id = identity(to);
        int r = st.SendMessageToUser(st.nm, &id, data, (uint32_t)n, SEND_UNRELIABLE, 0);
        static int logged;
        if (r != 1 && logged++ < 20) dr_log("steam: send of %d bytes refused (result %d)", n, r);
        else if (r != 1) dr_dbg("steam: send of %d bytes refused (result %d)", n, r);
        return;
    }
    if (st.loss && rand() % 100 < st.loss) return;
    if (!st.lag && !st.jitter) { fake_raw_send(to, data, n); return; }
    EnterCriticalSection(&st.lock);
    if (g_ndelayed < 2048 && n <= 1400) {
        Delayed *d = &g_delayed[g_ndelayed++];
        d->due = GetTickCount() + st.lag + (st.jitter ? rand() % (st.jitter + 1) : 0);
        d->to = to; d->n = n; memcpy(d->data, data, n);
    }
    LeaveCriticalSection(&st.lock);
}

void steam_close(uint64_t to)
{
    if (!st.ready || st.fake) return;
    NetIdentity id = identity(to);
    st.CloseSession(st.nm, &id);
}

void steam_host(BOOL on)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    st.want_host = on;
    if (!on) st.kv[0] = 0;
    LeaveCriticalSection(&st.lock);
}

void steam_lobby_type(int who)
{
    fake_config();
    st.who = who == WHO_FRIENDS || who == WHO_PRIVATE ? who : WHO_ALL;
}

void steam_join_lobby(uint64_t lobby)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    st.join_lobby = lobby; st.join_fail[0] = 0; st.join_call = 0; st.join_pending = TRUE;
    LeaveCriticalSection(&st.lock);
}

const char *steam_join_lobby_failed(void)
{
    static char why[96];
    if (!st.ready) return "Steam is not running";
    EnterCriticalSection(&st.lock);
    snprintf(why, sizeof why, "%s", st.join_fail);
    LeaveCriticalSection(&st.lock);
    return why[0] ? why : NULL;
}

void steam_lobby_data(const char *kv)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    snprintf(st.kv, sizeof st.kv, "%s", kv);
    LeaveCriticalSection(&st.lock);
}

void steam_list(BOOL on)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    if (on && !st.want_list) st.last_list = GetTickCount() - 10000;   /* ask at once */
    st.want_list = on;
    LeaveCriticalSection(&st.lock);
}

BOOL steam_invite_overlay(void)
{
    if (!st.ready) return FALSE;
    EnterCriticalSection(&st.lock);
    uint64_t lobby = st.lobby;
    LeaveCriticalSection(&st.lock);
    if (!lobby) return FALSE;
    if (st.fake) { dr_log("steam(fake): invite dialog"); return TRUE; }
    st.InviteDialog(st.friends, lobby);
    dr_log("steam: invite dialog opened");
    return TRUE;
}

void steam_status(const char *status)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    snprintf(st.status, sizeof st.status, "%s", status ? status : "");
    st.status_dirty = TRUE;
    LeaveCriticalSection(&st.lock);
}

/* ---------------------------------------------------------------- real-Steam smoke test (mod/test/steam-smoke.ps1)
 * DR_TEST=1 and DR_STEAM_SMOKE=1: the real Steam client on this PC: init (app 480), create a public lobby, find
 * it in the lobby list, leave it. The lobby says version "<ver>-smoke", so no player's browser lists it. */
static DWORD WINAPI smoke_thread(void *arg)
{
    (void)arg;
    Sleep(3000);
    fake_config();
    snprintf(st.list_ver, sizeof st.list_ver, "%s-smoke", DR_VERSION);
    BOOL ok = FALSE;
    const char *step = "init";
    if (st.fake) { dr_log("steam smoke: FAIL (DR_FAKE_STEAM is set: this test is for the real Steam)"); return 0; }
    if (steam_start()) {
        uint32_t app = st.GetAppID(st.utils);
        dr_log("steam smoke: init ok, app %u", app);
        step = "app 480";
        if (app == 480 || strcmp(setting("steam_appid", "480"), "480")) {
            char kv[256];
            snprintf(kv, sizeof kv, "game=%s\nver=%s\nhost=smoke\nplayers=1\nopen=1\nstate=open\n", GAME_KEY, st.list_ver);
            steam_lobby_data(kv);
            steam_host(TRUE);
            step = "create lobby";
            DWORD t0 = GetTickCount();
            while (!st.lobby && GetTickCount() - t0 < 20000) Sleep(100);
            if (st.lobby) {
                dr_log("steam smoke: lobby created");
                Sleep(1500);                                 /* the lobby data reaches Steam's servers */
                step = "find the lobby in the list";
                steam_list(TRUE);
                t0 = GetTickCount();
                while (!st.smoke_seen && GetTickCount() - t0 < 30000) Sleep(100);
                steam_list(FALSE);
                if (st.smoke_seen) {
                    dr_log("steam smoke: own lobby found in the lobby list");
                    step = "leave";
                    steam_host(FALSE);
                    t0 = GetTickCount();
                    while (st.lobby && GetTickCount() - t0 < 5000) Sleep(50);
                    ok = !st.lobby;
                }
            }
            steam_host(FALSE);
        }
    }
    if (ok) dr_log("steam smoke: PASS (init, create lobby, list it, leave)");
    else dr_log("steam smoke: FAIL at '%s'%s%s", step, st.why[0] ? ": " : "", st.why);
    return 0;
}

void steam_smoke_start(void)
{
    if (!g_test || !env_is("DR_STEAM_SMOKE", "1")) return;
    HANDLE t = CreateThread(NULL, 0, smoke_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
