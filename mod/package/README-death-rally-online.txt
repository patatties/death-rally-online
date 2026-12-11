Death Rally Online - a mod for Remedy's Death Rally (Windows version, free on Steam)

This zip holds only the mod (our SDL.dll, Valve's steam_api.dll and the installer). It contains no game files:
get the game itself for free on Steam as "Death Rally (Classic)".

INSTALL
 1. Install "Death Rally (Classic)" in Steam (free) and start it once.
 2. Unzip this zip anywhere (e.g. your Downloads folder).
 3. Double-click install.cmd. It finds the Steam game, renames Remedy's SDL.dll to
    SDL_remedy.dll, puts the mod's SDL.dll in its place and adds steam_api.dll (Steam
    multiplayer). Nothing else is changed.
    (Not a Steam copy? Run in PowerShell:
     powershell -ExecutionPolicy Bypass -File install.ps1 -GameDir "C:\path\to\Death Rally")
 4. Start Death Rally as always. First the Death Rally Online window opens: press Play.
    The mod version is shown small at the bottom right of the main menu.

THE SETTINGS WINDOW (version 0.5)
 Before the game starts: display mode, scaling, updates (Game tab), Multiplayer Race on/off,
 LAN port, Steam app id (Multiplayer tab), log level off/normal/debug, the log folder and a
 folder to copy the logs to, one subfolder per PC (Logging tab). Play saves only what you
 changed into settings.ini. Untick "Show at every start" to skip it; hold Shift while the game
 starts (or launch option -launcher) to get it back.

WHAT IT DOES (version 0.5)
 - Multiplayer for 2 to 4 players over LAN or over the internet through Steam, with a lobby
   browser and Steam friend invites (see PLAYING OVER LAN / PLAYING OVER STEAM).
 - Settings and saved games go to %USERPROFILE%\Documents\My Games\Death Rally
   (per PC, not synced by OneDrive). Existing saves in the game folder are still loaded.
 - Borderless full screen instead of a display mode switch (alt-tab works); sharp on
   scaled (high-DPI) screens. settings.ini in that folder: display=borderless|fullscreen|window.
 - Any monitor (16:9, 21:9, 4K): the original 4:3 picture with black bars, the pixel art
   doubled the way it should look (Scale2x/EPX: crisp pixels, only the game's own colours).
   settings.ini: scaling=scale2x|hq|sharp|integer|smooth|stretch (hq: the xBR upscaler by
   Hyllian, MIT licence, smoother and rounder), scaling_race= / scaling_menu= for races or
   menus only, crt=on|off (light scanlines),
   window_size=auto or e.g. 1280x960 (the window can also be resized).
   An older settings.ini that still has the old default (scaling=hq or scaling=sharp as we
   wrote it) moves to scale2x once; a value you changed yourself is kept.
 - Updates itself at game start from the latest release on GitHub
   (settings.ini: update=off, or a file named no-update in that folder, turns it off).

PLAYING OVER LAN
 Every player needs this mod, the same version.
 1. Main menu: Multiplayer Race, then LAN Game. Type your name (arrows: face and car colour),
    Enter. You are in the LAN lobby (F1 to chat).
 2. One player hosts: Initialize A New Game, set races, money and weapons, then Initialize
    Game. Press Enter in the waiting room when everybody has joined.
 3. The others: Join An Existing Game. Games on your network appear by themselves; pick one,
    press Enter.
 4. Shop, underground market, race and results as in the DOS original. Esc in a race leaves
    the netgame; if a player's game is gone the others see "connection lost".
 Windows may ask to let Death Rally through the firewall the first time: allow private networks.
 UDP port 20480 (to 20487); settings.ini: lan_port=<port>, multiplayer=off.

PLAYING OVER STEAM
 Every player needs this mod, the same version, and the Steam client running. No port forwarding.
 1. Main menu: Multiplayer Race, then Steam Game (greyed with a reason when Steam is not running).
    Type your name, Enter.
 2. One player hosts: Initialize A New Game, then Initialize Game. The game is public: everybody
    with this mod version sees it. F2 in the waiting room invites Steam friends. Enter starts.
 3. The others: Join An Existing Game lists every public game (host, players, races, money,
    weapons, country, ping). Pick one, press Enter.
 4. A friend on the Steam Game screen can also accept your invite in the Steam overlay
    (Shift+Tab) or use Join game on you in the Steam friends list.

COMMAND LINE (for launchers such as TwoFly; on dr.exe and DeathRally.exe)
 With +connect, +connect_lobby or -host the game skips the settings window and the intro and goes
 straight to the waiting room. If that fails, you are on the normal multiplayer screen and the
 reason is in dr-online.log.
  +connect <ip or name>[:port]   join that LAN game (port 20480 by default; direct, no broadcast)
  +connect_lobby <lobby id>      join that Steam game (as an accepted invite)
  -host lan | -host steam        host a game; Enter in the waiting room starts it
  -name <driver>                 driver name (max 10), no name dialog; face and colour as last time
  -races <1-9>  -money <100-1000000>  -weapons on|off            host settings
  -tracks 3,7,1 | -tracks random  host: tracks in order (0-17 or names), the rest random
  -who all|friends|private       Steam host: lobby browser, friends only, or invite only
  -password <pw>                 host: the game needs it; join: the password to send ([pw] in lists)
  --update-only                  only update the mod, then exit: 0 up to date/updated, 1 failed,
                                 2 updates off. One "update-only:" line in dr-online.log.
 Examples:
  dr.exe -host lan -name Max -races 4 -money 2000 -weapons off -tracks 3,7,1 -password secret
  dr.exe +connect 192.168.1.20 -name Anna -password secret
  dr.exe -host steam -who friends
  dr.exe --update-only
 dr.exe reads its own switches (-window ...) only among the first 9 arguments: put them first.

UNINSTALL
 Double-click uninstall.cmd (puts Remedy's SDL.dll back, removes steam_api.dll), or let Steam
 "Verify integrity of game files".

Source, issues: https://github.com/patatties/death-rally-online
Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This mod is not made or endorsed by Remedy.
steam_api.dll is Valve's Steamworks redistributable, under Valve's terms (THIRD-PARTY-NOTICES.md).
