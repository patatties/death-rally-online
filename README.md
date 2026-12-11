# Death Rally Online

A mod for Remedy's **Death Rally** (1996; the free 2009 Windows version, on Steam as
[Death Rally (Classic)](https://store.steampowered.com/app/358270/), free) that makes it run well on Windows 11
and brings back its multiplayer: over LAN and over the internet through Steam, with a lobby browser.

**This repository and its releases contain no game files.** Get the game for free on Steam.

## Install (on the normal Steam game)

1. Install **Death Rally (Classic)** in Steam (free) and start it once.
2. Download `death-rally-online-<version>.zip` from the
   [latest release](https://github.com/patatties/death-rally-online/releases/latest) and unzip it anywhere.
3. Double-click **install.cmd**. It finds your Steam game, renames Remedy's `SDL.dll` to `SDL_remedy.dll`,
   puts the mod's `SDL.dll` in its place and adds Valve's `steam_api.dll` (for Steam multiplayer). Nothing
   else is changed.
   Not a Steam copy? `powershell -ExecutionPolicy Bypass -File install.ps1 -GameDir "C:\path\to\Death Rally"`
4. Start Death Rally as always. First the **Death Rally Online** window opens (see below): press **Play**.
   The mod's version is shown small at the bottom right of the main menu.

To remove it: **uninstall.cmd**, or Steam's "Verify integrity of game files".

## What it does (0.4)

- **Multiplayer for 2 to 4 players, over LAN or over the internet through Steam** (see below), with a lobby
  browser of all public Steam games and Steam friend invites.
- Settings and saved games in `%USERPROFILE%\Documents\My Games\Death Rally` (per PC; the game folder stays
  clean). Existing saves in the game folder are still loaded.
- Borderless full screen instead of a display mode switch (alt-tab works), sharp on high-DPI screens.
- Any monitor (16:9, 21:9, 4K, high refresh): the picture is shown at its original 4:3 with black bars. By
  default the pixel art is doubled the way it should look (Scale2x/EPX: still crisp pixels, only the game's own
  colours, staircases filled in by exact rules) and then scaled to the screen; plain sharp pixels are one
  setting away. The window (`-window` or Alt+Enter) can be resized freely. A settings.ini still holding an
  old default as we wrote it (`scaling=hq` from 0.3.1 to 0.5.0, `scaling=sharp` from 0.2.x) moves to the new
  default once; a value you chose yourself stays.
- Updates itself at game start from the latest release here (`update=off` in settings.ini to stop that).

### Settings

`settings.ini` in the profile folder above (made at first start; read at start):

| Setting | Values |
| --- | --- |
| `display` | `borderless` (default: a window covering the monitor), `fullscreen` (the game's own display mode switch), `window` |
| `scaling` | `scale2x` (default, also `epx`: 4:3, Scale2x/EPX doubles the pixel art by exact rules - every new pixel is a copy of a neighbour, no blur, no new colours - then whole multiples or sharp-bilinear for the rest), `hq` (4:3, the xBR upscaler: smooth, rounded diagonals and curves), `sharp` (4:3, every game pixel a crisp block, edges smoothed by one screen pixel), `integer` (whole multiples only, crispest, smaller), `smooth` (4:3, bilinear, soft), `stretch` (fills the screen, wrong aspect) |
| `scaling_race`, `scaling_menu` | the same values for the races (320x200) or the menus (640x480) only, e.g. `scaling_menu=sharp` |
| `scale2x_max`, `scale2x_max_race`, `scale2x_max_menu` | the largest Scale2x step: `2` (default for races: one doubling), `3` (Scale3x), `4` (Scale2x twice; default for menus, which get 3x at 1440 lines: whole multiples, exact) |
| `hq_max_pixels` | `3700000` (default): above this picture size (4K, 5K) `hq` upscales in two steps, so it costs no more than at 1440p; lower it for a weak GPU |
| `crt` | `off` (default), `on`: light scanlines |
| `window_size` | `auto` (default: the largest multiple of 640x480 that fits) or e.g. `1280x960`: the window's inside at start |
| `update` | `on` (default), `off` |
| `multiplayer` | `on` (default), `off`: no Multiplayer Race menu |
| `lan_port` | UDP port for LAN games, default `20480` (the next 7 are used for more copies on one PC) |
| `steam_appid` | `480` (default, Valve's shared Spacewar app: see below); only change it if you know why |
| `log_level` | `normal` (default), `debug` (also every network, Steam, scaling and update step), `off` |
| `log_folder` | where `dr-online.log` goes; empty (default): the profile folder |
| `log_copy_to` | a folder the logs are copied to every 2 s while the game runs, in a subfolder per PC (`<folder>\<PC name>\`); empty (default): no copy |
| `launcher` | `on` (default): the settings window at every start; `off`: straight into the game |

F12 in a race still switches between the chosen scaling and plain bilinear, as in the original port.

### The settings window (0.5)

Before the game starts, a small **Death Rally Online** window shows the most useful settings on three tabs:

- **Game**: display mode (borderless, fullscreen, window), scaling, look for updates at start.
- **Multiplayer**: Multiplayer Race on/off, the LAN port, the Steam app id.
- **Logging**: log level (off, normal, debug), the log folder, and a folder to copy the logs to (for example a
  OneDrive folder, to collect the logs of several PCs in one place: each PC gets its own subfolder).

**Play** saves only what you changed into `settings.ini` (its comments and other lines stay) and starts the
game; **Quit** leaves without starting it. Untick "Show at every start" to go straight into the game; to get the
window back, **hold Shift** while the game starts, or start it with `-launcher` (in Steam: Properties, Launch
options). `-nolauncher` skips it once. A Steam invite (`+connect_lobby`) always starts straight away.
The logo in its header is the game's own: the first time the main menu is shown, its picture is kept in the
profile (`launcher-art.bmp`); until then the window shows the name in plain type.

Logs: `dr-online.log` (this start) and `dr-online-prev.log` (the start before), each at most 16 MB, with the
time on every line. The one-file `DeathRally.exe` also writes `update\update.log` in the profile.

## Playing over LAN

Every player needs the mod, **the same version** (games with another version are not listed).

1. Main menu: **Multiplayer Race**, then **LAN Game**. Enter your name (the arrows pick a face and the car's
   colour) and press Enter: you are in the LAN lobby (F1 to chat).
2. One player hosts: **Initialize A New Game**, choose the number of races, the starting money and weapons on or
   off, then **Initialize Game**. The waiting room shows who has joined; press **Enter** to start (it starts by
   itself at 4 players).
3. The others: **Join An Existing Game**. Games on your network show up by themselves (no IP addresses);
   pick one with the arrows and press Enter.
4. The game plays as the DOS original did: shop, underground market, race, results, for every race. Esc during
   a race leaves the netgame. If a player's game is gone, the others see "Multiplayer connection lost" and are
   back in the LAN menu.

The first time, Windows may ask to let Death Rally through the firewall: allow it on private networks.
The game uses UDP port 20480 (up to 20487 for more copies on one PC); `lan_port=` in settings.ini changes
that, `multiplayer=off` turns the menu off.

## Playing over Steam (the internet)

Every player needs the mod, **the same version**, and the **Steam client running** (logged in). No port
forwarding: all traffic goes through Steam's relay network.

1. Main menu: **Multiplayer Race**, then **Steam Game**. Enter your name (as for LAN) and press Enter. (Greyed
   out with a reason, e.g. *start Steam first*, when Steam is not running.)
2. One player hosts: **Initialize A New Game**, set races, money and weapons, then **Initialize Game**. This makes
   a **public game**: everybody with the same mod version sees it in their list. In the waiting room **F2**
   opens Steam's invite dialog to invite friends. Press **Enter** to start.
3. The others: **Join An Existing Game** is the **lobby browser**: every public game of this mod version, worldwide,
   with the host's name, players (x/4), races, money, weapons, the host's country and an estimated ping. Pick
   one and press Enter. Games that are already racing are shown greyed.
4. **Invites:** a friend who has chosen **Steam Game** can accept your invite in the Steam overlay (Shift+Tab)
   or use **Join game** on you in the Steam friends list: the game takes them straight into your waiting room.
   (Accept it with Death Rally already on the Multiplayer screen with Steam Game chosen; otherwise Steam tries
   to start Spacewar.)
5. The race works as over LAN; with internet latency the other cars are shown where their last update put
   them (Death Rally sends each car's position every frame). If a player's connection is lost, the others see
   "Multiplayer connection lost" and are back in the Steam menu.

## Command line (0.6; for launchers such as TwoFly)

These switches work on the one-file `DeathRally.exe` and on `dr.exe` of the Steam game with the mod installed
(the mod's SDL.dll reads them). With `+connect`, `+connect_lobby` or `-host` the settings window and the
intro are skipped and the game goes by itself through **Multiplayer Race** to the waiting room. If that fails
(no answer, Steam not running, a wrong password, Esc in the waiting room), you are on the normal multiplayer
screen and the reason is in `dr-online.log`.

| Switch | What it does |
|---|---|
| `+connect <ip or name>[:port]` | Join the LAN game hosted at that address (port default 20480). Sent straight to the host (UDP), no broadcast needed, so it also works over a VPN or across subnets. |
| `+connect_lobby <lobby id>` | Join a Steam game, as if its invite was accepted (also what Steam passes when an invite starts the game). |
| `-host lan` / `-host steam` | Host a LAN or Steam game; waits in the waiting room (Enter starts, as usual). |
| `-name <driver>` | The driver's name (up to 10 characters), no name dialog. Face and car colour are the last ones chosen in multiplayer. Without `-name` the name of the last multiplayer game is used; the very first time the name dialog is shown. |
| `-races <1-9>` | Host: number of races (default 3). |
| `-money <100-1000000>` | Host: start money (default: the game's multiplayer setting). |
| `-weapons on\|off` | Host: weapons (default on). |
| `-tracks <t1,t2,...>\|random` | Host: the tracks in order, by number 0-17 or name (`-tracks 3,7,1` or `-tracks "Rock Zone,Suburbia"`); the rest is random. |
| `-who all\|friends\|private` | Steam host: who can find the game: everybody (lobby browser, default), Steam friends only, or only people you invite (F2). Ignored for LAN. |
| `-password <pw>` | Host: the game needs this password (1-63 characters). Join: the password to send. The lobby browser and the LAN list mark such games with `[pw]`; Steam lobbies and LAN adverts carry `pw=1` / a locked flag. Passwords are never written to a log. |
| `--update-only` | Only update the mod, then exit: no game, no window, no message boxes. |

Examples:

    DeathRally.exe -host lan -name Max -races 4 -money 2000 -weapons off -tracks 3,7,1 -password secret
    DeathRally.exe +connect 192.168.1.20 -name Anna -password secret
    DeathRally.exe +connect myhost.example.net:20481
    dr.exe -host steam -name Max -who friends
    dr.exe +connect_lobby 109775241234567890
    DeathRally.exe --update-only

`--update-only` exit codes: **0** up to date or updated, **1** the check or download failed, **2** updates are
off (`update=off`, a `no-update` file, or `DR_NOUPDATE=1`). It adds one `update-only: ...` line to
`dr-online.log` (profile, or `log_folder=`). For the Steam mod, run `dr.exe --update-only` in the game folder
(SDL.dll updates itself in the game folder, as at a normal start); `DeathRally.exe --update-only` updates the
one-file exe (its new version is kept in `<profile>\update\<version>` when the exe cannot be rewritten, and
used at the next start). The version shown in the main menu, the profile and the update folder are as before.

Notes: dr.exe itself only looks at its first 9 arguments for its own switches (`-window` and so on): put those
first. Everyone in a game needs the same mod version (0.6 changed the LAN protocol for passwords).

## Build

Windows, PowerShell, [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (in `mod\tools\llvm-mingw` or
`$env:LLVM_MINGW`) and the Steam game installed (its files are read, never changed):

    .\mod\build.ps1

Tests run in the background (invisible desktop, no sound): `mod\test\dr.ps1`, `mod\test\update-test.ps1`,
`mod\test\scale-test.ps1`, `mod\test\lan2.ps1` (2-4 copies play a netgame on this PC, over LAN or with `-Steam`
over a fake Steam, optionally with lag, jitter and loss), `mod\test\steam-smoke.ps1` (the real Steam client:
create a lobby, find it, leave). How multiplayer works: [docs/netcode.md](docs/netcode.md).
See [docs/research.md](docs/research.md) for how the game works and the plan.

Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This project is not made or endorsed by Remedy.
Mod code: MIT licence (see LICENSE). `steam_api.dll` is Valve's Steamworks redistributable, under Valve's
terms (see THIRD-PARTY-NOTICES.md). The `hq` scaling is a port of Hyllian's xBR-lv2 shader (Copyright (C)
2011-2016 Hyllian, MIT licence, from the libretro glsl-shaders collection); see `mod\sdlwrap\scale.c`.
The `scale2x` scaling is our own code, written from the published rules of Eric Johnston's EPX and Andrea
Mazzoleni's Scale2x/Scale3x.
