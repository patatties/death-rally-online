# Death Rally: research (phase 0, 2026-12-08)

What we know about the game we mod, and what it means for the plan. Sources at the end of each section.

## 1. The game we have

- Steam "Death Rally (Classic)", app 358270, free (permanently free since Remedy's 25th anniversary, 2020).
  The Steam depot is Remedy's **2009 free Windows port** ("Death Rally for Windows, version 1.0", port by Jari
  Komppa), not DOSBox: `dr.exe` (365,952 bytes, SHA-256 `54FE789F...E58C`, linked 2009-10-11), `SDL.dll` 1.2.13,
  `fmod.dll` 3.75, `msvcr71.dll`, data in `*.BPA` (archives), `*.HAF` (animations), `rmd.bmp`, `end.bmp`.
  The leftover `Death Rally.bat` in the Steam folder points at a `dosbox` folder that does not exist.
- Command line (readme): `-nogl` (software renderer), `-window` (Alt+Enter toggles), `-smooth` (bilinear in
  races, F12 toggles), `-nosound`. **`-nosound` crashes when a key skips the intro** (our finding: a NULL call;
  we avoid it, tests use FMOD's no-sound output instead).
- **State it writes** (found by hooking its `fopen`): `dr.cfg` (settings, keys, hall of fame; read at start,
  written at start and exit) and `DR.SG0`..`DR.SG7` (saved games; F2 quick save = `DR.SG7`), all with bare
  names in the current folder. Nothing else; no registry.

## 2. Source code, reimplementations, licence

- **No official source release.** Remedy declined to open-source it; Komppa ported the DOS code instead
  (article: https://solhsa.com/dr_gdm.html, Wikipedia "Death Rally").
- Community projects (none complete, none with multiplayer):
  - **urxp/dRally** (https://github.com/urxp/dRally): decompilation of the DOS version (files named after DOS
    addresses, Watcom shims), SDL2, Linux/BSD. Says MIT, which is doubtful for decompiled code. Has the
    decompiled multiplayer code (`__mp_*.c`, `netpage.c`, `network.c` mapping IPX to a DOSBox-style IPX tunnel)
    but "multiplayer is not available". Last push 2023. Fork BSzili/dRally (Amiga port).
  - **enriquesomolinos/DreeRally** (https://github.com/enriquesomolinos/DreeRally): reverse engineering of the
    *Windows* version (needs our SDL.dll/fmod.dll/msvcr71.dll), "Public Domain" + CC-BY file, active (2026-11).
    Multiplayer "not implemented". Useful as a map of dr.exe.
- **Licence of the free release** (`license.txt`, Remedy EULA): personal, non-commercial use; **no
  redistribution** ("will not ... distribute or transfer the Game"; linking to Remedy's download is allowed),
  **no reverse engineering or modification** (3.1). No later statement from Remedy that overrides it was found.
  The readme adds: commercial distribution forbidden.
  - Consequences: Remedy's files never go into git or any public release (the public zip has only our
    SDL.dll + scripts; players get the game free from Steam). The one-file `DeathRally.exe` contains Remedy's
    files: private only (Peter's own use, W:\). A mod that patches the game in memory is itself against EULA
    3.1, like every community fix for this game; low practical risk for a free, non-commercial mod that ships
    no Remedy files, but it is Peter's call (see "Decisions" below).

## 3. Windows 10/11 problems of the 2009 port

Searches found no documented fix collections (PCGamingWiki was not reachable from here). What we see and expect:

- **No DPI awareness** (no manifest): on scaled desktops (125 %/150 %) Windows stretches the already scaled image
  again (blurry) and reports a smaller desktop. **Fixed** in our SDL.dll (per-monitor-v2 DPI aware).
- **Fullscreen = SDL 1.2 mode switch** to the desktop size with an OpenGL context: black flashes, slow or broken
  alt-tab, overlays (Steam, Discord) and screen capture unreliable. **Fixed**: our SDL.dll turns the fullscreen
  request into a borderless window covering the monitor (settings.ini `display=borderless|fullscreen|window`).
- **Saves and settings in the game folder**: under Program Files that only works because Steam opens up its
  folder ACLs (Users: Full control here); on other installs it falls into VirtualStore. **Fixed**: everything goes
  to `%USERPROFILE%\Documents\My Games\Death Rally`.
- `-nosound` crash (above); `msvcr71.dll` and `fmod.dll` 3.75 load and work on Windows 11 (tested). SDL 1.2.13's
  window code is old (no raw input, no gamepad hot-plug: "the gamepad needs to be plugged in before launching").
- On an invisible desktop (our tests) the OpenGL path works (Microsoft's GDI renderer or the driver).

## 4. Multiplayer in the port

- The DOS original: IPX network for up to 4 players, serial/modem for 2.
- The port **dropped multiplayer** ("would have needed a full rewrite", readme). `dr.exe` imports **no network
  API at all** (only SDL, FMOD, OpenGL32, MSVCR71, KERNEL32; no winsock, no IPX). "Multiplayer Race" is greyed
  out in the main menu.
- But the DOS multiplayer code is still compiled in: strings for the network/serial/modem setup pages, the chat
  ("press F? to enter chat mode"), "completed the netgame", and the MP error exits (`IPX-driver not installed`,
  `Socket table is full`, `COM-PORT not detected`, error codes 100-104 at `0x45e5e4`, handler at `0x427ff9`).
  So the IPX layer was most likely stubbed out, with the game logic above it intact.
- DOS-era design (from the decompiled code): the IPX game sends player input/state packets every frame; whether
  it is strict lockstep still has to be read from `__mp_*.c` (urxp/dRally). Racing with 4 cars and AI is
  deterministic given the same inputs and random seed, which suits GTA2-style input lockstep.

## 5. Rendering

- The game draws into an 8-bit 640x480 software framebuffer (menus) or 320x200 (races, intro) with its own
  palette, converts it to RGBA and uploads it with `glTexSubImage2D` (we see 640x480 and 320x200, `GL_RGBA`,
  `GL_UNSIGNED_BYTE`), then draws one textured quad scaled to the window (`glViewport` keeps 4:3, point
  sampling; `-smooth` bilinear). `-nogl`: the same frame scaled by software into a 32-bit SDL surface.
  It already runs at the desktop resolution; the picture is the original 320x200/640x480 one, scaled.
- Realistic paths to "modern resolutions":
  1. **Better scaling** (cheap, low risk): integer or sharp-bilinear scaling, optional CRT/scanline shader,
     aspect choice, done in our SDL.dll at the `glTexSubImage2D`/quad step. Recommended first.
  2. **Seeing more of the track** (a wider race view): the race renderer draws a fixed 320x200 window around
     the car into a fixed-size buffer with hard-coded sizes. Widening it means patching the race renderer,
     HUD placement, scroll limits and the buffer allocations inside dr.exe: large reverse-engineering work with
     a high risk of subtle bugs. Only worth it after multiplayer, with DreeRally's map of dr.exe as a guide.

## 6. Recommended approach for phases 2-3

- **Keep Remedy's dr.exe and wrap it** (no reimplementation: there is no usable source, and the community
  decompilations are incomplete and of doubtful licence). Our `SDL.dll` (thin wrapper around Remedy's
  `SDL_remedy.dll`, done in phase 1) is loaded before the game runs, so it can patch `dr.exe` in memory (import
  table hooks now; code hooks next), like GTA2 Online's `dplayx.dll`.
- **Phase 2 (LAN)**: enable "Multiplayer Race" and give the game's own IPX/serial layer a working backend:
  find the stubbed IPX functions (cross-reference urxp/dRally's `network.c`/`__mp_*.c` and DreeRally against
  dr.exe), implement them in our DLL as packet send/receive over UDP (LAN broadcast discovery, no IP typing),
  keep the original network setup/chat screens. Prove determinism with a desync detector like GTA2's
  (`-Sync`), two background instances on one PC (test helper with `-LanPort`).
- **Phase 3 (Steam)**: the same packets over Steam (`ISteamNetworkingMessages`, relay, no port forwarding),
  lobbies + a lobby browser in the game's network page, Steam friends invites. App ID: see decisions.
- **Risks**: (a) the IPX code may be partly removed rather than stubbed: then the network game logic has to be
  rebuilt from the DOS decompilation (much bigger); a 1-2 day spike settles this first. (b) the DOS netcode was
  built for LAN latency (IPX, ~1 frame); over the internet lockstep at 70 Hz needs input delay/prediction
  (GTA2 needed rollback for comfort). (c) Floating-point or timer-based differences between PCs could desync;
  the game is mostly integer (Watcom era), which helps.

## Decisions for Peter

1. **Public repo** for the mod code (`patatties/death-rally-online`), knowing Remedy's EULA forbids
   modification/reverse engineering in principle (the repo and zip never hold Remedy's files)? Prepared, not
   yet created.
2. **Steam app ID**: Spacewar (480, works for everyone, no Steam overlay "playing Death Rally") vs. Death
   Rally's own 358270 (players own it for free, shows the right game, invites work natively, but we cannot add
   Steamworks lobbies to an app we do not control: lobbies under 358270 only work if Valve's matchmaking
   accepts the app ID without Steamworks config, which is unlikely). Recommendation: **480** for lobbies and
   networking, as in GTA2/Generals.
3. **Resolution**: better scaling first (sharp/integer, optional shader) vs. a wider race view (big patch work
   in dr.exe). Recommendation: scaling now, wider view later if wanted.
