# Multiplayer in dr.exe: feasibility spike (2026-12-08), LAN (0.3.0) and Steam (0.4.0)

Question: can Death Rally Online give the 2009 Windows port (`dr.exe`, SHA-256 `54FE789F...E58C`) its DOS
multiplayer back, first over LAN (UDP), later over Steam? Evidence: a full disassembly of dr.exe (llvm-objdump
from our llvm-mingw toolchain), urxp/dRally (decompiled DOS code: `__mp_*.c`, `network.c`, `netpage.c`,
`menu___1e888h.c`, `___race___44*.c`) and DreeRally (`multiplayer/multiplayer.c`, Hex-Rays output of the same
dr.exe functions). Implemented for LAN in 0.3.0 (section 3).

**Verdict: feasible.** The network *game logic* is still in dr.exe (lobby/chat, message framing, race state
exchange, results, "connection lost" handling). The port removed two layers: the **transport** (every function
that touched IPX/serial, plus the netpage allocation and the start-of-race barrier) became two shared empty
stubs, and the **setup UI** (the network page's runner and its Network Connection / Join / Initialize handlers)
was cut, with "Multiplayer Race" greyed and its menu case emptied. Both layers can be supplied by our DLL.

## 1. What is left in dr.exe, what was stubbed or removed

### Architecture of the DOS netcode (from dRally)

The game logic never talks to IPX. It writes bytes into **netpages**, 4 KB ring buffers
(`struct { u16 write_p, read_p; u8 data[0x1000]; }`, index `& 0xfff`):

| netpage | dRally | dr.exe pointer | role |
|---|---|---|---|
| out | `___24e4c0h` | `0x45e064` | everything this machine sends (broadcast to all) |
| in | `___24e4ach` | `0x45dc24` | everything received (lobby, chat, barrier) |
| per player [4] | `___24cee0h[4]` | `0x45dc30..0x45dc3c` | received, sorted by sender slot (race) |

A small transport layer (`__mp_*.c`) moves bytes between the pages and the IPX driver: `___6168ch` (poll IPX
into the in-page, then `___618c4h` flush the out-page as broadcast datagrams of at most driver-max bytes),
`___61518h` (poll into the per-player pages, slot found by the sender's IPX address), `___61cd0h` (allocate
pages, open socket `0x5000 + channel`, post 16 listen ECBs, make a random 32-bit machine id from the time),
`___623d4h` (close), `___63b20h` (game advertisement on the base socket), `___61418h` (send one byte),
`___60b60h` (barrier/handshake), `___611c0h` (sort peers by id, hand out per-player data), `___60a84h` (reset),
`___60a28h`/`___61278h` (waits). All datagrams are **broadcasts**; the IPX source address only identifies the
sender. This maps 1:1 onto UDP broadcast (LAN) or "send to every lobby member" (Steam).

### In dr.exe

**Transport: stubbed.** The port's linker folded all removed transport functions into two shared stubs, still
called from the original places:

- `0x43c720` = `ret` (102 call sites, most of them network: flush/poll/close/advertise/wait; also some
  unrelated DOS leftovers, so the stub itself must not be hooked - patch call sites).
- `0x43c4b0` = `xor eax,eax; ret` (7 call sites): `___61cd0h` init (`0x42a430`, so init "fails"), `___60b60h`
  barrier (`0x40397e`, `0x40398e`, `0x403aa8`, `0x432ec0`, `0x432f02`) and `___611c0h` (`0x403abe`).
  Because the barrier returns 0 instead of 0xFF, the race-start loop at `0x403a90` would spin forever.
- The netpage pointers (`0x45dc24`, `0x45e064`, `0x45dc30..3c`) are **never written** by dr.exe: the allocation
  went with `___61cd0h`. Every MP path would dereference NULL until we allocate them.

**Setup UI: removed.**

- Main menu (`0x43a7a0`, runs menu 0 through `runMenu 0x42e0b0`): jump table `0x43abd0`; **case 1
  (Multiplayer Race) points at `0x43a9b3`, the common "after a case" label = no-op.**
- "Multiplayer Race" is disabled by `menuActive[0][1]` (`0x4457f1`, static 0) and re-disabled by three stores
  `mov byte [0x4457f1], 0` at `0x42f4f1`, `0x439da0`, `0x43a7ae`.
- Nothing runs menu 2 (network page), 4 (game settings: tracks/money/violence) or 7 (COM options): no
  `push 2/4/7; call 0x42e0b0` exists. `CONNECTION_TYPE` (`0x45e0a8`) is only ever set to 0 (`0x4284c2`,
  `0x43ab4a`), never to 2. Gone: dRally `menu___1e888h` (page runner), `___1d00ch` connect half, `___1caf4h`
  (IPX connect + lobby join), `___1b140h` (join an existing netgame: game list), `___1c374h` + `___198a0h`
  (initialize a new game, menu 4), serial/modem handlers.
- **Still there**: menu 2's strings and layout (`0x4466ec..`, "Initialize A New Game", "Join An Existing
  Game", "Network Connection", ... flags `0x445802`, row `0x445740`), the MP error exit (`0x427fd0`, message by
  `MP_ERROR` `0x45e5e4` at `0x427ff9`, strings `0x443820..`), "IPX-driver not installed" etc.

**Game logic: present** (reads/writes the netpages, checks `IS_MULTIPLAYER` `0x45ea04` = dRally `___19bd60h`,
158 references, and `CONNECTION_TYPE`):

| dr.exe | dRally | what |
|---|---|---|
| `0x42a300` | `___1e4f8h` | reset network page after a game, reconnect on channel 0 (calls init stub, MP error exit on failure, sets `IS_MULTIPLAYER = 1`) |
| `0x428070` | `___1d00ch` (disconnect half) / `__dfr_1d4e8h` | "-- X has left from Death Rally.", disconnect |
| `0x42a480` | `___2ab50h` | menu idle: lobby messages "X is waiting for you to join the next race", "X is currently on Death Rally" |
| `0x41ea70` | `___23488h` | send a framed message: `[10t][10t+1] payload(len) [10t+2][10t+3]` into the out-page, flush (type 20 = chat line, 6 = left, 9, 19 ...) |
| `0x41eb80` | `___23594h` | receive a framed message of type t: poll, scan the in-page backwards, copy and erase it |
| `0x41e9a0` | `___23230h`-ish | draw the chat window; `0x42ccf0` chat input (F1 "press F1 to enter chat mode", 12 callers in shop/menus) |
| `0x4039d0` | `___44194h` | pre-race: exchange IPX addresses through the barrier, sort players (`0x45e080` = `___24cef0h` address table) |
| `0x403960` | `___44130h` | pre-race barrier for serial/modem |
| `0x415280` | `race___44304h` | race: send own car state record every tick |
| `0x404030`.. `0x403b30`, `0x403bb0` | `race___44a78h`, `___446ach` | race: read per-player pages, apply remote car state |
| `0x406be0` | `___47e90h` | race event byte, sent 10 times (horn/weapons) |
| `0x4069d0`, `0x406d30` | race event handling | |
| `0x433eca`, `0x43404d` | `___33010h` | results: "completed the netgame", "-- Multiplayer connection lost!" |
| `0x432ec0`/`0x432f02` | `___33010h` | barrier exchange of 0x6c-byte racer records (the driver struct is 0x6c bytes) |
| shop / underground (`0x436ff6`, `0x439a8d`, ...) | `shop_main`, `underground_main` | chat hints, "Game not found." |

## 2. How the original synchronises

Not lockstep, and not one master simulating everything: **each machine is authoritative for its own car** and
broadcasts it; remote cars are driven by what arrives.

- **Machine id and master**: at connect every machine makes a 32-bit id from the time of day (`___199fb8h`).
  The barrier `___60b60h(phase, n_players, data, len)` broadcasts `D3 phase n idx id32 data.. FF` until it has
  heard `n` distinct ids; the machine with the **lowest id is master** and, when everybody reports the full
  count, sends the go record `C5 phase .. FF`; others wait for it (5-tick timeouts resync the parser). Used
  before each race (address exchange, `0x4039d0`) and around results (racer records, 0x6c bytes).
- **Players**: up to 4 (4 per-player pages, 4 address slots); serial/modem 2.
- **Race traffic**: every race tick (`0x503500`, the DOS 70 Hz timer counter; IPX every tick, serial every 2,
  modem every 3 - `0x415661..`) a 21-byte record per car: `FE car damage_lo damage_hi turbo weapons money
  lap<<4|finished<<3 zone Xhi Xlo Yhi Ylo (2 x 16-bit fields 0x14e/0x152 of the car) angle FF` (dr.exe
  `0x415280`, receive `0x403b30/0x403bb0`). Bytes `< 0x80` in a player's page are per-frame control/event bytes
  of that car (`Ctrls[16]`); event bytes are sent 10 times for robustness (`0x406be0`). The receive loop
  busy-waits (4 retraces, up to 16 tries) when a remote car's page is empty, and declares the connection lost
  after 700 ticks (10 s) without data. (Open point for the race phase: which code streams the per-frame
  control bytes in the port; the state record alone already moves remote cars.)
- **Chat/lobby**: framed messages in the in-page (types 6, 9, 19, 20 ...), F1 opens the chat line.
- Datagram payload: plain netpage bytes, at most driver max minus the 30-byte IPX header (`0x199fc0`, ~546).

Implications: LAN latency is no problem. Over the internet the state records tolerate latency (remote cars
lag ~RTT/2 behind), but the barrier and the blocking receive loop will stall on jitter/packet loss: the
transport should be reliable-ordered (Steam: `k_nSteamNetworkingSend_Reliable` or our own resend over UDP),
and the race receive wait may need a patch (no wait, keep last state) for comfort.

## 3. Implementation (0.3.0, LAN)

The spike's proof became the LAN mode of 0.3.0. Two files in our SDL.dll, the rest is dr.exe's own code:

- `mod/sdlwrap/net.c` - the transport. **All 31 transport call sites** (the 109 stub calls include many that
  only matter for serial/modem) are checked against their original bytes and redirected: message receive/send
  (`0x41eb74`, `0x41eb90`, `0x42a66f`), the race receive loop's per-player poll (7 sites, `___61518h`), the
  control byte / race event sends (`0x413c36`, `0x41755d`, `0x4177b4`), the state record and event flushes
  (`0x415646`, `0x406d1c`), the three barriers (shop -> race racer exchange `0x432ec0`, pre-race address
  exchange `0x403aa8`, GO `0x40397e`) with their resets and sorts, netgame end (`0x42a41f`, `0x42a430`) and
  disconnect (`0x4281ec`, `0x43ab3f`). A network thread owns one UDP socket (port 20480 + first free of 8):
  LAN adverts by broadcast, our own host/join handshake, and per peer a **reliable ordered stream** (sequence
  numbers, acks, resend after 120 ms, back-off when a peer is silent, "lost" after 10 s). Barriers are keyed by
  a sequence number (every barrier in dr.exe is phase 1). Routing: race bytes of a peer go to the page whose
  row in the address table `0x45e080` holds that peer's 10-byte address, which the pre-race exchange fills.
- `mod/sdlwrap/lan.c` - the cut setup UI, rebuilt with dr.exe's own menu, box, font and chat functions: the
  network page with **LAN Game** and **Steam Game (coming)** (connect = driver licence, then the lobby chat),
  **Initialize A New Game** (menu 4: races 1-9, starting money, weapons; then a waiting room, Enter starts),
  **Join An Existing Game** (games found by broadcast, no IP typing), Abort/Leave. The netgame start sets
  dr.exe's globals (players, races, tracks, money, weapons, slots), runs the racer exchange and enters the
  shop; from there everything (shop -> underground market -> race -> results -> next race -> end of netgame)
  is dr.exe's DOS flow.

Fix on top of the DOS logic: **places from the finish order.** Each machine runs its own car; the others'
progress arrives in periodic state records and their places are computed locally. A car whose last record
already says "finished" never gets its place updated, so machines could credit different winners (the test
found it; the DOS game has the same flaw). On each finish our receive hook gives finished cars places 1..k in
finish order; dr.exe's place sorting leaves finished cars alone.

Ending: Esc in a netgame race sends 0xfd (the others see "connection lost") and ends that player's netgame;
a machine that goes silent gives the others dr.exe's "connection lost" after its 700-tick timeout and the
netgame ends for everybody (as in DOS).

**Test** `mod/test/lan2.ps1`: 2-4 background instances (invisible desktop, no sound, own profiles
`dist\test-lan1..4`), loopback only (`DR_LAN_LOOPBACK=1`, no firewall prompt), fixed tracks
(`DR_LAN_TRACKS`), and a test-only hook (`DR_LAN_TEST_FINISH`, needs `DR_TEST=1`) that puts each car on the
last checkpoint of its last lap a few seconds after GO, slot 0 first. Every machine logs each finish by player
name, the standings before each race and at the end; the test compares them between machines (desync check).
`-Drop` kills a player in the first race.

```
.\mod\test\lan2.ps1 -Players 2 -Races 3      PASS: 2 players, 3 race(s), same finishes and standings
.\mod\test\lan2.ps1 -Players 4 -Races 2      PASS: 4 players, 2 race(s), same finishes and standings
.\mod\test\lan2.ps1 -Players 3 -Drop         PASS: the dropped player was reported on 2 machine(s)
```

## 3a. Players who only reach the host (0.6.5)

In a party of TwoFly every joiner has an address on his own PC that leads to the host, and the host sees him as `127.90.0.<n>`. The
other joiners cannot use that address. So the host marks members with a loopback address in `T_START` (`WireAddr.via_host`, a byte
that was padding: `PROTO` stays 3). Between two joiners of whom one is marked the packets go to the host, which sends them on by `Hdr.to`
(`pass_on`), only between two players of the running netgame and only from the address that belongs to the sender. On an ordinary
LAN nobody is marked and everybody sends straight to everybody, as before. When the host leaves, those joiners lose each other too.
Lobby packets also travel directly to the host and from there to the registered peers; duplicate sequences are ignored.
The custom waiting rooms and game list must dispatch scan 0x3b themselves, like the stock menu at 0x431294.
`menuIdle` receives lines but does not open the editor. The original editor (0x42ccf0) sends on Enter; F1/Esc closes it.
`lan2.ps1 -Chat` checks the native lines on every client and starts while a guest is still editing. Check the waiting-room
screenshots as well: receipt of an unrelated lobby datagram alone does not count.

## 3b. Steam (0.4.0)

Same transport, same dr.exe flow; only the datagram carrier and the game list change. `mod/sdlwrap/steam.c`
holds the Steam side, `net.c` the per-peer streams for both modes (`net_open(NET_LAN | NET_STEAM)`).

**steam_api.dll** (Valve's redistributable, `mod/steam/`, installed next to dr.exe) is loaded on demand,
only when the player picks **Steam Game**: single player and LAN never touch Steam. Flat API only
(`SteamAPI_InitFlat`, versioned accessors `SteamMatchmaking v009`, `SteamNetworkingMessages v002`,
`SteamFriends v017`, `SteamUser v023`, `SteamUtils v010`, `SteamNetworkingUtils v004`) and manual callback
dispatch, on our own steam thread (as GTA2's `mod/dplay/steam.c`). App id: setting `steam_appid`, default
**480 (Spacewar)**; `SteamAppId`/`SteamGameId` are forced in the environment, because Steam starts dr.exe as
358270, which has no lobbies we can use. If Steam is not running, the client is not logged in, or the DLL is
missing, the menu row reads "Steam Game (no Steam)" or "Steam (start Steam)" greyed (sized to the menu box;
the full reason goes to the log: `lan: Steam Game greyed: ...`, and `steam: cannot load <path> (error n)`).
Since 0.5.2 our SDL.dll also carries steam_api.dll inside (`.incbin` in steam.c): when the file next to SDL.dll
is missing it is written there (else to `%TEMP%\DeathRally-steam-<version>`). Reason: DeathRally.exe builds of
0.3.x had no steam_api.dll, and their launcher (never replaced by an update) only rewrites files its archive
already holds, so they never got one; the 0.5.2 launcher adds missing mod files to the exe as well.

**Transport.** Datagrams go through `ISteamNetworkingMessages` (`SendMessageToUser`, flags
UnreliableNoNagle | AutoRestart; Steam's relay network, no port forwarding; datagrams from players outside
our game other than a join request are ignored). Reliability stays ours, identical for LAN and Steam:

- **Batching:** per peer a pending buffer; the race's state record (19 bytes) waits for that tick's control
  byte (at most `FLUSH_MS` 20 ms), then one datagram carries both. Messages and barriers flush at once. About
  72 data datagrams per second per peer (0.3: ~130 plus as many bare acks).
- **Acks** ride on data; a bare ack only after `ACK_DELAY_MS` 20 ms without data. Ack = next expected
  sequence + a 32-bit **selective ack** bitmap of what arrived beyond it.
- **Resend:** adaptive timeout (srtt + 4 rttvar + 10 ms, 60..2000 ms, Karn: no samples from resends); a
  packet that is not acked while two later ones are is resent at once (fast retransmit); acked-by-bitmap
  packets are never resent (no go-back-N after one lost datagram). A peer silent for 1 s gets one probe a
  second; `LOST_MS` 10 s of silence = lost.
- **Jitter-tolerant race receive:** dr.exe's race loop consumes up to `ticks` control bytes per remote car per
  frame and does not wait for missing ones (an empty page is not a stall). After a burst (a late datagram, a
  resend) our receive hook trims a backlog of more than 4 queued control bytes to the newest 2, so a remote
  car never plays back stale input slowly; the state records keep its position authoritative (at 40 ms
  jitter about 4% of the remote control bytes are trimmed, without jitter almost none). A peer the
  transport declares lost gets an injected `0xfd`: dr.exe's own "Multiplayer connection lost".
- **Host-decided finish order:** the host sends its finish order (record kind 2) when a car finishes; clients
  apply it, so two cars crossing the line within one record period cannot be ordered differently.

**Lobbies.** Hosting creates a **public** Steam lobby (4 members) with data `game=death-rally-online`,
`ver`, `proto`, `host` (name), `players`, `races`, `money`, `weapons`, `open`, `state` (open/racing), the host's
ping location (`loc`) and country (`cc`); updated every 500 ms while hosting. The member list stays the Steam
lobby, the game roster (names, faces, slots, settings) is ours, sent by the host over the transport. Joining =
`JoinLobby` + our handshake to the lobby owner. "Join An Existing Game" is the **lobby browser**:
`RequestLobbyList` filtered on `game` and `ver` (worldwide distance), shown in the game's own box: host,
players x/4, races, money, weapons, country and an estimated ping (`EstimatePingTimeFromLocalHost` on the
host's ping location); games that are racing are greyed. **Invites:** rich presence `connect` + F2 in the
waiting room opens Steam's invite overlay; `GameLobbyJoinRequested_t` (overlay accept) and
`GameRichPresenceJoinRequested_t` (friends list "Join game") put an invite entry at the top of the list and,
when the player is on the Steam lobby screen, join it directly (an Esc injected into dr.exe's menu loop).

**Command line (0.6, `args.c`).** `+connect <host>[:port]` sends the LAN `T_JOIN` straight to that address (no
advert needed; the roster is accepted by address while the host's id is unknown). `+connect_lobby <id>` enters
the Steam lobby (`JoinLobby`, `LobbyEnter_t`), reads the host from its data and leaves it again, then does the
normal handshake as for an accepted invite. `-host` uses the same host path as the menu; `-who` picks the lobby
type (public / friends only / private; only public lobbies are in the browser, a private game sets no rich
presence `connect`). `-password`: the host keeps a 64-bit FNV-1a hash of it; `T_JOIN`
carries the joiner's hash (PROTO 3), a wrong or missing one gets `T_CLOSED` with reason "password". Lobby data
`pw=1` and the LAN advert's `locked` byte mark such games (`[pw]` in the lists). The main menu's
`runMenu(0)` call (0x43a929) is redirected once to answer "Multiplayer Race"; until then an Esc every 600 ms
skips the intro. dr.exe's `main` keeps only 10 `argv` entries but all of `argc`: `argc` is cut to 10 (0x43ace0).

**Fake Steam for tests** (`DR_TEST=1` + `DR_FAKE_STEAM=<dir>`): the same `steam.c` interface over UDP loopback
(ports 27900+, Steam id `0x01100001000000xx|port`); a lobby is a file `lobby-<id>.txt` in that folder,
rewritten every second (stale after 5 s); `DR_FAKE_LAG`, `DR_FAKE_JITTER`, `DR_FAKE_LOSS` (ms, ms, %) shape
every datagram; `DR_FAKE_JOIN_REQUEST=1` fires an invite for the first lobby seen. `lan2.ps1 -Steam` runs the
whole netgame test through it (menus, lobby list, join, races, standings).

**Real Steam smoke test** `mod/test/steam-smoke.ps1` (skips when Steam is not running): one background
instance with `DR_STEAM_SMOKE=1` inits Steam (app 480), creates a lobby tagged `ver=<ver>-smoke` (so players
never see it), lists until it finds itself, leaves, and logs `steam smoke: PASS`.

```
.\mod\test\lan2.ps1 -Players 2 -Races 2 -Steam -Lag 60 -Jitter 40 -Loss 3   PASS (round trip ~200 ms; 114 resends
                                                   of 1485 packets, was 485 without selective acks)
.\mod\test\lan2.ps1 -Players 4 -Races 1 -Steam -Invite -Lag 40 -Jitter 20 -Loss 2   PASS (joined by invite)
.\mod\test\lan2.ps1 -Players 4 -Races 2 -Steam     PASS
.\mod\test\lan2.ps1 -Players 3 -Drop -Steam -Lag 50 -Jitter 20   PASS (dropped player reported, all back)
.\mod\test\lan2.ps1 -Players 2 -Races 3            PASS (LAN)
.\mod\test\lan2.ps1 -Players 3 -Drop               PASS (LAN)
.\mod\test\steam-smoke.ps1                         PASS: real Steam: init (app 480), create a public lobby, list it, leave
```

## 3c. Manual test with two PCs (Peter)

Laptop = the joiner (its own Steam account), the other PC hosts. Both: Steam running and logged in, mod 0.4.0
installed (`install.cmd`) in the Steam game, the same version in the main menu.

1. **Host (other PC):** Multiplayer Race -> **Steam Game** -> name -> Enter. The chat shows "connected to the
   Steam lobby". Initialize A New Game -> 3 races -> Initialize Game. Shift+Tab: the Steam overlay must appear
   over the borderless window (note if it does not).
2. **Joiner (laptop):** Multiplayer Race -> Steam Game -> Join An Existing Game. The host's game must be listed
   with name, 1/4, races, country and a ping. Enter -> the host's waiting room shows the joiner; host presses
   Enter. Play all 3 races: cars smooth, no "connection lost", same finish order and standings on both PCs.
3. **Invite:** host again; F2 in the waiting room -> invite the laptop's account. On the laptop (on the Steam
   Game screen) accept in the overlay -> straight into the waiting room. Repeat with "Join game" from the
   laptop's friends list on the host.
4. **Drop:** in a race, close the game on the laptop (Alt+F4): the host must see "Multiplayer connection lost"
   within ~10 s and get back to the network page.
5. **No Steam:** quit Steam on the laptop, start the game: "Steam Game (...)" greyed with a reason; LAN still
   works.

Send both `%USERPROFILE%\Documents\My Games\Death Rally\dr-online.log` files (they contain your Steam names;
do not commit them). The log has a line every 10 s of the race with bytes, datagrams, trimmed control bytes
and the round trip.

## 4. Plan and effort (agent-days, rough)

**(a) LAN via UDP - 2 to 3 weeks** (done in 0.3.0, section 3)

1. Transport (2-3 d): all transport call sites patched to our functions (table of `0x43c720`/`0x43c4b0` sites,
   each mapped to its dRally function), netpages allocated, UDP broadcast + per-sender slot routing
   (`___61518h`), our own `___60b60h` barrier and `___611c0h` sort in C, `MP_ERROR` paths.
   Reliable delivery (seq/ack/resend) so the barrier never hangs on a lost datagram.
2. Setup UI (4-6 d): re-implement the cut flow in our DLL with dr.exe's own drawing/menu functions: page
   runner, "Network Connection" renamed **LAN** (later **Steam**), name/driver selection, game advertisement +
   "Join An Existing Game" list (LAN discovery by broadcast, no IP typing), "Initialize A New Game" with menu 4
   (tracks, money, violence), disconnect. Written from our own understanding; dRally is only the reference
   (its decompiled code's licence is doubtful, see research.md - do not copy it into the public repo).
3. Two-player race end to end (3-7 d): background 2-instance test through shop -> race -> results; fix what
   the port broke in MP paths it never ran (the per-frame control stream, timers, `CONNECTION_TYPE` checks),
   race receive stall patch, desync/"connection lost" diagnostics in the log, 3-4 player test.

**(b) Steam (Spacewar 480) - +1.5 to 2.5 weeks after (a)** (done in 0.4.0, section 3b)

`steam_api.dll` loaded by our DLL; the same transport sends to every lobby member through
`ISteamNetworkingMessages` (relay, reliable channel); `ISteamMatchmaking` lobbies replace the broadcast
advertisement; the **lobby browser is the game's own "Join An Existing Game" list**, filled from
`RequestLobbyList` (filter by a key like `game=deathrally-online` + version); invites/join from the friends
list map to "join this lobby". Internet comfort: input/stall tuning from real tests (the GTA2 rollback lesson:
budget a few days).

**(c) Fallback if the logic had been removed** - not needed: the race, lobby, chat and results code is
present. Only the setup UI (~1,500 decompiled lines in dRally) has to be rebuilt, already counted in (a).

**Risks**

- Paths of the port never exercised in MP may hide bugs (Komppa ported with MP off); the race phase in (a)
  is where surprises are likely. Medium.
- The open point about the per-frame control byte stream (section 2). Medium, settled in step (a)3.
- Floating point: the port converts some car fields with x87 (`fild`/`fmul`), DOS was integer; harmless with
  authoritative state per car, would matter only for lockstep. Low.
- Internet stalls in the blocking receive loop; needs a small patch. Medium for (b).
- EULA 3.1 (modification) as for the whole mod; no Remedy files in the repo. Peter's call, as before.

## Key addresses (dr.exe)

```
stubs        0x43c720 ret (102 sites)        0x43c4b0 return 0 (7 sites)
MP error     0x427fd0 exit, 0x427ff9 message by MP_ERROR 0x45e5e4 (100..104), strings 0x443820..0x443908
flags        IS_MULTIPLAYER 0x45ea04   CONNECTION_TYPE 0x45e0a8   channel 0x45dc20
netpages     in 0x45dc24   out 0x45e064   per player 0x45dc30[4]   peer addresses 0x45e080[4][10]
menus        active 0x4457f0[9][9]  text 0x446368[9][9][50]  boxes 0x4456f0[9] (0x1c each)
             drawMenu 0x41a880(menu, active)  runMenu 0x42e0b0(menu)  present 0x41a210
main menu    0x43a7a0, jump table 0x43abd0 (case 1 = 0x43abd4 -> 0x43a9b3 no-op)
greying      0x42f4f1, 0x439da0, 0x43a7ae  (mov byte [0x4457f1], 0)
messages     send 0x41ea70(buf, len, type)  receive 0x41eb80(buf, type)  chat draw 0x41e9a0  chat input 0x42ccf0
race         state send 0x415280  receive 0x404030/0x403b30/0x403bb0  pre-race 0x4039d0 / 0x403960
lobby        0x42a300 (reset/reconnect)  0x428070 (disconnect)  0x42a480 (menu idle)  0x42bd10 (after race)
tick         race tick counter 0x503500, next-send tick 0x4a8d2c
```
