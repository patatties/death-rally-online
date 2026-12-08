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

## What it does (0.2)

- Settings and saved games in `%USERPROFILE%\Documents\My Games\Death Rally` (per PC; the game folder stays
  clean). Existing saves in the game folder are still loaded.
- Borderless full screen instead of a display mode switch (alt-tab works), sharp on high-DPI screens.
- Any monitor (16:9, 21:9, 4K, high refresh): the picture is shown at its original 4:3 with black bars, sharp
  and without blur. The window (`-window` or Alt+Enter) can be resized freely.
- Updates itself at game start from the latest release here (`update=off` in settings.ini to stop that).

### Settings

`settings.ini` in the profile folder above (made at first start; read at start):

| Setting | Values |
| --- | --- |
| `display` | `borderless` (default: a window covering the monitor), `fullscreen` (the game's own display mode switch), `window` |
| `scaling` | `sharp` (default: 4:3, every game pixel a crisp block, edges smoothed by one screen pixel), `integer` (whole multiples only, crispest, smaller), `smooth` (4:3, bilinear, soft), `stretch` (fills the screen, wrong aspect) |
| `crt` | `off` (default), `on`: light scanlines |
| `window_size` | `auto` (default: the largest multiple of 640x480 that fits) or e.g. `1280x960`: the window's inside at start |
| `update` | `on` (default), `off` |

F12 in a race still switches between the chosen scaling and plain bilinear, as in the original port.
- Coming: LAN and Steam multiplayer through the game's own "Multiplayer Race" menu, with a lobby browser.

## Building

Windows, PowerShell, [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (in `mod\tools\llvm-mingw` or
`$env:LLVM_MINGW`) and the Steam game installed (its files are read, never changed):

    .\mod\build.ps1

Tests run in the background (invisible desktop, no sound): `mod\test\dr.ps1`, `mod\test\update-test.ps1`.
See [docs/research.md](docs/research.md) for how the game works and the plan.

Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This project is not made or endorsed by Remedy.
Mod code: MIT licence (see LICENSE).
