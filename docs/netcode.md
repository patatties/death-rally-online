# Multiplayer in dr.exe: feasibility spike (2026-12-08, branch `spike/net`)

Question: can Death Rally Online give the 2009 Windows port (`dr.exe`, SHA-256 `54FE789F...E58C`) its DOS
multiplayer back, first over LAN (UDP), later over Steam? Evidence: a full disassembly of dr.exe (llvm-objdump
from our llvm-mingw toolchain), urxp/dRally (decompiled DOS code: `__mp_*.c`, `network.c`, `netpage.c`,
`menu___1e888h.c`, `___race___44*.c`) and DreeRally (`multiplayer/multiplayer.c`, Hex-Rays output of the same
dr.exe functions). Plus a working proof in our SDL.dll (`mod/sdlwrap/net.c`, `mod/test/net-spike.ps1`).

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

## 3. Proof (works, background test)

`mod/sdlwrap/net.c`, active only with `DR_NETSPIKE=1` or `netspike=1` in settings.ini; every patch site is
checked against dr.exe's original bytes first:

1. `menuActive[0][1] = 1` and the three re-grey stores write 1: **"Multiplayer Race" is enabled**.
2. Jump table entry `0x43abd4` -> a thunk that runs our `net_menu()` (draws menu 2 with dr.exe's own
   `drawMenu 0x41a880`/`presentMenu 0x41a210`, runs it with `runMenu 0x42e0b0`): **the original network page
   opens** ("Initialize A New Game" / "Join An Existing Game" greyed, as in DOS before connecting).
3. "Network Connection": allocate the six netpages, open UDP (port 20480 + first free of 8, sending to all 8
   on loopback and as LAN broadcast, `DRN1 id seq` header against duplicates), patch the two transport stubs
   the message functions call (`0x41eb74 jmp` -> `net_flush`, `0x41eb90 call` -> `net_poll`), then send a
   chat line every 0.5 s with **dr.exe's own `0x41ea70`** and receive with **dr.exe's own `0x41eb80`** (with
   `IS_MULTIPLAYER` set only around the calls). The result is written into the page itself.

`mod/test/net-spike.ps1` starts two background instances (invisible desktop, no sound, own profiles), drives
both into the network page and runs the exchange:

```
test-profile:  hello test done: 1 peer(s), sent 16, received 16
test-profile2: hello test done: 1 peer(s), sent 16, received 15     (first line sent before the peer bound)
PASS: both instances received chat lines through dr.exe's own message code
```

The network page then shows "LAN: 1 peer(s), sent 16, got 15" / "hello 16 from 818a8448". No crash.
(Screenshots not committed: they contain Remedy's artwork.)

## 4. Plan and effort (agent-days, rough)

**(a) LAN via UDP - 2 to 3 weeks**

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

**(b) Steam (Spacewar 480) - +1.5 to 2.5 weeks after (a)**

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
