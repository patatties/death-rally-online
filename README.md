# Death Rally Online

A mod for Remedy's **Death Rally** (1996; the free 2009 Windows version, on Steam as
[Death Rally (Classic)](https://store.steampowered.com/app/358270/), free) that makes it run well on Windows 11
and, step by step, brings back multiplayer over LAN and Steam.

**This repository and its releases contain no game files.** Get the game for free on Steam.

## Install (on the normal Steam game)

1. Install **Death Rally (Classic)** in Steam (free) and start it once.
2. Download `death-rally-online-<version>.zip` from the
   [latest release](https://github.com/patatties/death-rally-online/releases/latest) and unzip it anywhere.
3. Double-click **install.cmd**. It finds your Steam game, renames Remedy's `SDL.dll` to `SDL_remedy.dll` and
   puts the mod's `SDL.dll` in its place. Nothing else is changed.
   Not a Steam copy? `powershell -ExecutionPolicy Bypass -File install.ps1 -GameDir "C:\path\to\Death Rally"`
4. Start Death Rally as always. The mod's version is shown small at the bottom right of the main menu.

To remove it: **uninstall.cmd**, or Steam's "Verify integrity of game files".

## What it does (0.3)

- **LAN multiplayer, 2 to 4 players** (see below).
- Settings and saved games in `%USERPROFILE%\Documents\My Games\Death Rally` (per PC; the game folder stays
  clean). Existing saves in the game folder are still loaded.
- Borderless full screen instead of a display mode switch (alt-tab works), sharp on high-DPI screens.
- Any monitor (16:9, 21:9, 4K, high refresh): the picture is shown at its original 4:3 with black bars. By
  default a pixel-art upscaler (xBR) smooths the blocky staircases of the 320x200 races and the 640x480 menus
  while flat areas stay crisp; the classic sharp pixels are one setting away. The window (`-window` or
  Alt+Enter) can be resized freely.
- Updates itself at game start from the latest release here (`update=off` in settings.ini to stop that).
- Coming: Steam multiplayer (play over the internet, lobby browser) in the same menu.

### Settings

`settings.ini` in the profile folder above (made at first start; read at start):

| Setting | Values |
| --- | --- |
| `display` | `borderless` (default: a window covering the monitor), `fullscreen` (the game's own display mode switch), `window` |
| `scaling` | `hq` (default: 4:3, the xBR pixel-art upscaler: smooth diagonals and curves, crisp flat areas), `sharp` (4:3, every game pixel a crisp block, edges smoothed by one screen pixel), `integer` (whole multiples only, crispest, smaller), `smooth` (4:3, bilinear, soft), `stretch` (fills the screen, wrong aspect) |
| `scaling_race`, `scaling_menu` | the same values for the races (320x200) or the menus (640x480) only, e.g. `scaling_menu=sharp` |
| `hq_max_pixels` | `3700000` (default): above this picture size (4K, 5K) `hq` upscales in two steps, so it costs no more than at 1440p; lower it for a weak GPU |
| `crt` | `off` (default), `on`: light scanlines |
| `window_size` | `auto` (default: the largest multiple of 640x480 that fits) or e.g. `1280x960`: the window's inside at start |
| `update` | `on` (default), `off` |
| `multiplayer` | `on` (default), `off`: no Multiplayer Race menu |
| `lan_port` | UDP port for LAN games, default `20480` (the next 7 are used for more copies on one PC) |

F12 in a race still switches between the chosen scaling and plain bilinear, as in the original port.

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

## Building

Windows, PowerShell, [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (in `mod\tools\llvm-mingw` or
`$env:LLVM_MINGW`) and the Steam game installed (its files are read, never changed):

    .\mod\build.ps1

Tests run in the background (invisible desktop, no sound): `mod\test\dr.ps1`, `mod\test\update-test.ps1`,
`mod\test\scale-test.ps1`, `mod\test\lan2.ps1` (2-4 copies play a LAN netgame on this PC). How multiplayer works: [docs/netcode.md](docs/netcode.md).
See [docs/research.md](docs/research.md) for how the game works and the plan.

Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This project is not made or endorsed by Remedy.
Mod code: MIT licence (see LICENSE). The `hq` scaling is a port of Hyllian's xBR-lv2 shader (Copyright (C)
2011-2016 Hyllian, MIT licence, from the libretro glsl-shaders collection); see `mod\sdlwrap\scale.c`.
