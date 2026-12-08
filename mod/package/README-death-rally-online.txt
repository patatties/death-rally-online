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
    (Shift+Tab) or use 
 Double-click uninstall.cmd (puts Remedy's SDL.dll back, removes steam_api.dll), or let Steam
 "Verify integrity of game files".

Source, issues: https://github.com/patatties/death-rally-online
Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This mod is not made or endorsed by Remedy.
steam_api.dll is Valve's Steamworks redistributable, under Valve's terms (THIRD-PARTY-NOTICES.md).
