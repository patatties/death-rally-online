Death Rally Online - a mod for Remedy's Death Rally (Windows version, free on Steam)

This zip holds only the mod (our SDL.dll and the installer). It contains no game files:
get the game itself for free on Steam as "Death Rally (Classic)".

INSTALL
 1. Install "Death Rally (Classic)" in Steam (free) and start it once.
 2. Unzip this zip anywhere (e.g. your Downloads folder).
 3. Double-click install.cmd. It finds the Steam game, renames Remedy's SDL.dll to
    SDL_remedy.dll and puts the mod's SDL.dll in its place. Nothing else is changed.
    (Not a Steam copy? Run in PowerShell:
     powershell -ExecutionPolicy Bypass -File install.ps1 -GameDir "C:\path\to\Death Rally")
 4. Start Death Rally as always. The mod version is shown small at the bottom right of the main menu.

WHAT IT DOES (version 0.3)
 - LAN multiplayer for 2 to 4 players (see PLAYING OVER LAN).
 - Settings and saved games go to %USERPROFILE%\Documents\My Games\Death Rally
   (per PC, not synced by OneDrive). Existing saves in the game folder are still loaded.
 - Borderless full screen instead of a display mode switch (alt-tab works); sharp on
   scaled (high-DPI) screens. settings.ini in that folder: display=borderless|fullscreen|window.
 - Any monitor (16:9, 21:9, 4K): the original 4:3 picture with black bars, smoothed by a
   pixel-art upscaler (xBR by Hyllian, MIT licence). settings.ini: scaling=hq|sharp|integer|
   smooth|stretch (scaling_race= / scaling_menu= for races or menus only), crt=on|off (light scanlines),
   window_size=auto or e.g. 1280x960 (the window can also be resized).
 - Updates itself at game start from the latest release on GitHub
   (settings.ini: update=off, or a file named no-update in that folder, turns it off).
 - Steam multiplayer (over the internet, with a lobby browser) is the goal of the next versions.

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

UNINSTALL
 Double-click uninstall.cmd (puts Remedy's SDL.dll back), or let Steam
 "Verify integrity of game files".

Source, issues: https://github.com/patatties/death-rally-online
Death Rally (c) 1996-2009 Remedy Entertainment Ltd. This mod is not made or endorsed by Remedy.
