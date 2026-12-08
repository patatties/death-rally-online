# Death Rally Online - goals

What this project is for. Every change should serve one of these goals; `to-do.md` lists the concrete work.

## Main goals

1. **Runs well on Windows 11, from one file.** `DeathRally.exe` holds the whole game; start it anywhere (USB
   stick, LAN party). It writes nothing next to itself: settings and saves live in
   `%USERPROFILE%\Documents\My Games\Death Rally`. Sharp on high-DPI screens, borderless full screen, alt-tab
   works.
2. **A mod for the normal Steam game.** Players with the free Steam "Death Rally (Classic)" install the public
   mod zip (`install.cmd`) and get the same improvements and, later, multiplayer. The mod updates itself from
   GitHub releases.
3. **Multiplayer again, through the game's own screens.** "Multiplayer Race" in the main menu works again:
   - **LAN:** games on the local network are found automatically, no IP addresses to type.
   - **Steam:** play with friends over the internet without port forwarding (Steam relay), invite/join via
     Steam, and a lobby browser to find running games.
4. **Plays like the original.** Same speed, image (scaled sharply to modern screens) and sound; network races
   without desync.

## Ground rules

- Remedy's files never go into git or a public release; the public mod is our files only. Players get the game
  free from Steam. The one-file exe with Remedy's files is private.
- The game folder is never written to by the game (everything it writes goes to the profile).
- Tests never disturb the user: invisible desktop, no sound, no input grab (`mod/test/dr.ps1`).

## How we get there (design decisions)

- Remedy's `dr.exe` stays as it is on disk. Our `SDL.dll` replaces Remedy's SDL 1.2.13 (renamed
  `SDL_remedy.dll`, which ours loads and forwards to). From inside the process it hooks dr.exe's imports
  (`fopen` for the profile, OpenGL calls to see the frame, FMOD for silent tests) and, for multiplayer, will
  hook the game's own (stubbed) IPX network layer. See `docs/research.md`.
- One-file build: launcher stub + appended archive (`DRPAK001`, as GTA2 Online's), extracted to
  `%TEMP%\DeathRally-run` per start and removed after; self-update rewrites the mod part of the exe.
- Toolchain: portable llvm-mingw, not in git.
