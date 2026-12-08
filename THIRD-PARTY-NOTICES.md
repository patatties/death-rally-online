# Third-party notices

- **Death Rally** (dr.exe, *.BPA, *.HAF, the bitmaps, and the bundled SDL.dll 1.2.13, fmod.dll 3.75 and
  msvcr71.dll) is (c) 1996-2009 Remedy Entertainment Ltd. and its licensors. None of these files are in this
  repository or in the mod's release zip; the mod works on the player's own copy (free on Steam,
  "Death Rally (Classic)", app 358270). Remedy's EULA forbids redistributing the game.
- `mod/common/updcore.c` (HTTPS download, GitHub release JSON, SHA-256 via Windows CNG, inflate and zip reader)
  comes from the GTA2 Online project by the same author, under the same MIT licence.
- Built with llvm-mingw (Apache-2.0 with LLVM exceptions; the mingw-w64 runtime is under permissive
  licences, see its COPYING files).
- `mod/steam/steam_api.dll` (also in the mod's release zip) is Valve Corporation's 32-bit Steamworks API
  library from the Steamworks SDK `redistributable_bin` folder, the same file the author's GTA2 Online project
  ships. It is Valve's binary, **not MIT**: its redistribution is governed by the
  [Steamworks SDK Access Agreement](https://partner.steamgames.com/documentation/sdk_access_agreement), which
  lets developers ship the redistributables with their application. Do not treat it as freely redistributable
  apart from those terms. Our SDL.dll loads it at runtime only when a player chooses "Steam Game".
