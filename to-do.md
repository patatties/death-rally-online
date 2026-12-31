# To do

The single list of open work (see CLAUDE.md). Newest decisions first within each section.

- [ ] 0.6.5: native F1 dispatch restored in custom menus. Before shipping verify -Chat on LAN and -Party with three players, including screenshots and a start during chat.

## From the tracker (patatties/gamesdev-tracker, label deathrally)

- [x] 0.6.3 (2026-12-17): release/updater hardening: optional launcher stub asset (death-rally-repack-stub-<ver>.exe)
  for the one-file exe (PE + version marker checked, used as new prefix), PE FileVersion/ProductVersion updated on
  update, checksums.txt verified and required (digest fallback), draft/prerelease releases ignored, release scripts
  stage/upload zip + stub + twofly.json + checksums.txt covering every asset.

- [x] 0.6.2 (2026-12-17): VFS-repack (AGENTS 7.1): DRPAK002 archive with raw data + SHA-256 index/trailer,
  VFS in SDL.dll serves the game data straight from DeathRally.exe (hooks on MSVCR71 and SDL_remedy only),
  stub extracts only the loader subset (6 files, 1.9 MB) to %TEMP% and cleans up; self-update rewrites the
  new format in place. Tested from another folder: VFS active, main menu reached, temp loader gone, profile
  small.

- [x] #4 (0.6.0) TwoFly: +connect <ip>[:port], +connect_lobby <id> at start, -host lan|steam with options (-name,
      -races, -money, -weapons, -tracks, -who, -password), --update-only with exit codes 0/1/2; document in README

- [x] #19 English release notes per release (What's new in TwoFly): docs/release-notes/<version>.txt, required by
      mod\release.ps1 -Publish; notes of v0.1.0 to v0.6.0 rewritten (text only)
- [x] 0.6.1 (2026-12-17): version info resource in DeathRally.exe, twofly.json in mod and repack, project moved to
      C:\DEV\GamesDev\death-rally (repack\dist), released from the new workplace

- [x] A party of TwoFly with 3 or 4 players: who reaches only the host (his address at the host is 127.x) is marked in the
      start packet, and the host passes the packets of such players on to each other. Test: mod\test\lan2.ps1 -Party.
      Needs a release: TwoFly offers the game in a party from 0.6.5.

## Waiting for Peter

- [ ] Go for the public repo `patatties/death-rally-online` and the first release v0.1.0
      (`mod\release.ps1 -Publish`, coordinator). Everything is prepared and tested locally (update test against a
      fake GitHub passes); nothing is pushed yet.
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
- [x] 0.5.0: a settings window before the game starts (mod\sdlwrap\prelaunch.c, in SDL.dll at the first
      SDL_Init, so both DeathRally.exe and the Steam install get it): Game / Multiplayer / Logging tabs, Play
      writes only changed keys to settings.ini, "show at every start" (Shift or -launcher brings it back),
      header art from the player's own main menu (launcher-art.bmp in the profile); background test
      mod\test\prelaunch-test.ps1 (pictures of every tab, settings round trip, Quit, test runs skip it)
- [x] 0.5.0: central log (mod\sdlwrap\log.c): log_level off/normal/debug (dr_dbg traces in net, steam, lan,
      update, settings; debug turns on the scaler's perf_log), log_folder, log_copy_to (<dir>\<COMPUTERNAME>,
      every 2 s and at exit), dr-online-prev.log, 16 MB cap
- [ ] Peter: try the settings window on his PCs (visible): Shift at start, the folder picker, log_copy_to into
      OneDrive from both PCs
- [ ] Settings window: a Dutch translation (Generals' pre-launcher has one); more settings (crt, window_size,
      scaling_race/menu) if wanted
- [ ] The update toggle of the settings window counts from the next start for DeathRally.exe (its launcher
      checks before dr.exe and the window run); show the launcher's update status in the window
- [ ] Settings in the game itself (display mode, updates) instead of only settings.ini (the pre-launcher window
      covers most of it since 0.5.0)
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
- [x] Peter judged `hq` (2026-12-09): he hates it - "swooshy", like AI-upscaled nonsense. No smoother
      variants (Super-xBR, ScaleFX) then; hq stays only as an option
- [x] 0.5.1: `scaling=scale2x` (Scale2x/EPX, Scale3x; exact, only source colours) as the new default; races one
      2x pass then sharp, menus up to 4x (1440: Scale3x, whole multiples); old default `scaling=hq`/`sharp`
      lines in settings.ini migrate once (`settings_version=2`)
- [ ] Peter: judge `scale2x` on his monitor; if races should be even plainer, `scaling_race=sharp`; if he
      wants more refinement, `scale2x_max_race=3` or `4`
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
- [x] 0.4.0: the host decides the finish order (sent when a car finishes; clients apply it)
- [x] 0.4.0: control bytes and state records batched per frame (one datagram per tick per peer), acks ride on
      data, selective acks + fast retransmit, adaptive resend timeout
- [ ] A player who leaves between races (not in a race) is reported only by our lobby line; check dr.exe's
      shop wait loop handles it as well as the race does
- [ ] Late input / input delay for comfort if needed (as GTA2's rollback work)

## Phase 3 - Steam (0.4.0)

- [x] steam_api.dll (Valve's redistributable, mod\steam) loaded on demand when Steam Game is chosen; app 480
      (Spacewar, setting `steam_appid`); "Steam Game (<why>)" greyed when Steam is not running
- [x] Packets over ISteamNetworkingMessages (relay), same reliable streams as LAN; jitter-tolerant race receive
      (backlog trimming, no stall), "connection lost" when a peer is declared lost
- [x] Public Steam lobbies tagged with game key + version; lobby browser in "Join An Existing Game" (host,
      players x/4, races, money, weapons, country, ping; racing games greyed)
- [x] Invites: F2 in the waiting room (overlay invite dialog), overlay accept and friends-list "Join game"
      (rich presence `connect`) while on the Steam Game screen
- [x] Fake Steam backend over UDP for tests (`lan2.ps1 -Steam`, with `-Lag -Jitter -Loss -Invite`) and a real
      Steam smoke test (`mod\test\steam-smoke.ps1`)
- [x] 0.5.2: "Steam Game (steam_api.dll missing)" on Peter's PC (and the label ran past the screen edge and
      wrapped to the left): DeathRally.exe of 0.3.x had no steam_api.dll and its launcher only rewrites files its
      archive has. Now SDL.dll carries steam_api.dll and writes it when missing (next to SDL.dll, else %TEMP%),
      the launcher adds missing mod files to the exe, short greyed labels sized to the menu box, and all our
      text (lobby rows, Steam names, chat lines) is ASCII-cleaned and clipped to its box (lan.c fit());
      update-test.ps1 builds a real 0.3.1 exe and updates it (-Steam: real-Steam smoke with that exe)
- [ ] Peter: start DeathRally.exe once (it updates itself to 0.5.2+), then check the network page shows
      "Steam Game" enabled; the log line `steam: steam_api.dll was missing ...: written from SDL.dll` confirms it
- [ ] Peter: the manual 2-PC Steam test (docs/netcode.md section 3c): lobby browser, race, invite, drop
- [ ] Steam overlay in the borderless OpenGL window: check on real hardware (Shift+Tab, invite dialog)
- [x] (0.6.0: `+connect_lobby <id>` on the command line joins the lobby) An invite accepted while Death Rally is not running (or not on the Steam Game screen) makes Steam start
      Spacewar: handle `+connect_lobby` on the command line / keep the invite until Steam Game is chosen
- [ ] Remote cars over the internet move in steps when records are late: interpolate between state records if
      Peter's test shows it
- [ ] Joining a game that is already racing (as spectator or next race)? Now greyed in the list

## Later / ideas

- [ ] Wider race view (patch the race renderer; big): assessment in docs/research.md 5b
- [ ] Gamepad hot-plug and modern controllers (SDL 1.2.13 only sees pads present at start)
