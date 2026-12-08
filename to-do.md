# To do

The single list of open work (see CLAUDE.md). Newest decisions first within each section.

## Waiting for Peter

- [ ] Go for the public repo `patatties/death-rally-online` and the first release v0.1.0
      (`mod\release.ps1 -Publish`, coordinator). Everything is prepared and tested locally (update test against a
      fake GitHub passes); nothing is pushed yet.
- [ ] Steam app ID for multiplayer: Spacewar 480 (recommended) or Death Rally's own 358270 (docs/research.md).
- [ ] Resolution: sharper scaling is done (0.2.0, branch feature/scaling); a wider race view on top of it?
      Assessment in docs/research.md 5b (1-3 weeks, risky; recommended only after multiplayer).

## Phase 1 - one-file game, profile, Windows 11 (done in 0.1.0)

- [x] Research (docs/research.md)
- [x] Repo, rules (CLAUDE.md, AGENTS.md), whitelist .gitignore, mod\VERSION
- [x] SDL.dll wrapper: profile redirect (dr.cfg, DR.SG0-7), DPI aware, borderless full screen, settings.ini
- [x] Version small in the main menu (only the main menu: pixel signature in mod\sdlwrap\menusig.h)
- [x] DeathRally.exe: launcher + pak, run folder in %TEMP%, stateless (tested: state only in the profile)
- [x] Self-update: folder install (SDL.dll, at start, background) and DeathRally.exe (launcher, rewrites
      itself); opt-out settings.ini `update=off` / `no-update` file; tested end to end (mod\test\update-test.ps1)
- [x] Public mod zip with install.cmd / uninstall.cmd (finds the Steam game) and README
- [x] Test helper mod\test\dr.ps1: invisible desktop, FMOD no-sound, keys inside the process, in-game screenshots
- [x] mod\release.ps1: delivers DeathRally.exe to W:\Death Rally; -Publish for the public release
- [ ] Try the mod on Peter's real Steam install once (visible, with Peter): Steam's launch of dr.exe, the
      borderless window on his monitor, sound, gamepad
- [ ] The version is not drawn with the software renderer (`-nogl`): detect the main menu from the surface too
- [ ] Settings in the game itself (display mode, updates) instead of only settings.ini
- [ ] Show "update installed, active at next start" in the main menu after a folder-install update
- [ ] `-nosound` crash of the 2009 port when a key skips the intro: fix it in our DLL (low priority)
- [ ] Launcher: an icon/version resource; a "DeathRally.exe --version"

## Modern resolutions (0.2.0)

- [x] Native resolution, any aspect: 4:3 pillarbox/letterbox, sharp-bilinear shader (settings.ini
      `scaling=sharp|integer|smooth|stretch`, `crt=on`, `window_size=`), resizable window, borderless window
      follows its monitor; version overlay and mouse coordinates follow the scaled frame
- [x] Background scaling test at several virtual sizes (mod\test\scale-test.ps1)
- [x] 0.2.1: less blocky by default: `scaling=hq` (xBR-lv2 pixel-art upscaler, MIT), `scaling_race=` /
      `scaling_menu=`, FBO step above 3.7 Mpx (4K), background test with a real race (mod\test\upscale-test.ps1)
- [ ] Peter: judge `hq` on his 3440x1440 monitor (race and menus); maybe `scaling_menu=sharp` if the menus
      look too smooth. A softer/stronger variant (Super-xBR or ScaleFX, both MIT) if wanted
- [ ] Measure `hq` on a modest GPU for real: the laptop's AMD 780M could not be forced for OpenGL
      (SHIM_MCCOMPAT ignored); the RTX 4070 numbers are in the PR
- [ ] Try it on Peter's monitor (visible): sharpness, alt-tab, a monitor change, F12 in a race
- [ ] Scaling for the software renderer (`-nogl`) too (now: the game's own scaling)
- [x] Scaling test in a real race (mod\test\upscale-test.ps1 starts a new game and signs up for a race)
- [ ] A stronger CRT option (mask, curvature) if wanted

## Phase 2 - LAN multiplayer (0.3.0)

- [x] Spike (branch `spike/net`, docs/netcode.md): feasible. Game logic (lobby, chat, race state, results) is in
      dr.exe; the transport became two shared stubs (0x43c720, 0x43c4b0) and the setup UI (network page runner,
      connect/join/initialize) was cut.
- [x] Transport (`mod\sdlwrap\net.c`): all 31 stub call sites redirected (original bytes verified first),
      netpages, reliable ordered UDP per peer (seq/ack/resend, back-off for a silent peer), own barrier keyed by
      sequence number, LAN broadcast discovery, own host/join handshake and netgame start
- [x] Setup UI rebuilt in our DLL (`mod\sdlwrap\lan.c`): "LAN Game" and "Steam Game (coming)" replace
      Network/Serial/Modem; host settings (races, money, weapons), waiting room, game list found by broadcast
- [x] Multiplayer Race on by default (`multiplayer=off` in settings.ini turns it off)
- [x] 2 to 4 players end to end: shop, underground market, race, results, every race of the netgame, back to the
      network page; a dropped player gives dr.exe's own "connection lost" and everybody gets back to the page
- [x] Places from the finish order (remote progress comes in periodic records: a car could arrive finished
      without its place being updated and the machines disagreed on the winner; the DOS game has the same flaw)
- [x] Background test `mod\test\lan2.ps1` (2-4 instances on loopback, scripted host/join, races finished by a
      test-only hook, finish order and standings compared between machines; `-Drop` kills a player mid-race)
- [ ] Try LAN between two real PCs with Peter (Windows firewall prompt on first host, broadcast on his network)
- [ ] Two cars crossing the line within a state-record period can still be ordered differently on two machines:
      let the host decide the finish order (send it at race end) if it shows up in play
- [ ] Control bytes go out one UDP packet each (~70/s per peer): batch per frame before Steam (relay budget)
- [ ] A player who leaves between races (not in a race) is reported only by our lobby line; check dr.exe's
      shop wait loop handles it as well as the race does
- [ ] Late input / input delay for comfort if needed (as GTA2's rollback work)

## Phase 3 - Steam

- [ ] steam_api.dll (Valve's redistributable) loaded by our DLL; Spacewar 480 unless Peter decides otherwise
- [ ] Packets over ISteamNetworkingMessages (relay), Steam lobbies, invites (join from the friends list)
- [ ] Lobby browser in the game's network page (fits the original UI)
- [ ] Steam overlay in the borderless OpenGL window

## Later / ideas

- [ ] Wider race view (patch the race renderer; big): assessment in docs/research.md 5b
- [ ] Gamepad hot-plug and modern controllers (SDL 1.2.13 only sees pads present at start)
