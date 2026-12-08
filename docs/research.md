# Death Rally: research (phase 0, 2026-12-08)

What we know about the game we mod, and what it means for the plan. Sources at the end of each section.

## 1. The game we have

- Steam "Death Rally (Classic)", app 358270, free (permanently free since Remedy's 25th anniversary, 2020).
  The Steam depot is Remedy's **2009 free Windows port** ("Death Rally for Windows, version 1.0", port by Jari
  Komppa), not DOSBox: `dr.exe` (365,952 bytes, SHA-256 `54FE789F...E58C`, linked 2009-10-11), `SDL.dll` 1.2.13,
  `fmod.dll` 3.75, `msvcr71.dll`, data in `*.BPA` (archives), `*.HAF` (animations), `rmd.bmp`, `end.bmp`.
  The leftover `Death Rally.bat` in the Steam folder points at a `dosbox` folder that does not exist.
- Command line (readme): `-nogl` (software renderer), `-window` (Alt+Enter toggles), `-smooth` (bilinear in
  races, F12 toggles), `-nosound`. **`-nosound` crashes when a key skips the intro** (our finding: a NULL call;
  we avoid it, tests use FMOD's no-sound output instead).
- **State it writes** (found by hooking its `fopen`): `dr.cfg` (settings, keys, hall of fame; read at start,
  written at start and exit) and `DR.SG0`..`DR.SG7` (saved games; F2 quick save = `DR.SG7`), all with bare
  names in the current folder. Nothing else; no registry.

## 2. Source code, reimplementations, licence

- **No official source release.** Remedy declined to open-source it; Komppa ported the DOS code instead
  (article: https://solhsa.com/dr_gdm.html, Wikipedia "Death Rally").
- Community projects (none complete, none with multiplayer):
  - **urxp/dRally** (https://github.com/urxp/dRally): decompilation of the DOS version (files named after DOS
    addresses, Watcom shims), SDL2, Linux/BSD. Says MIT, which is doubtful for decompiled code. Has the
    decompiled multiplayer code (`__mp_*.c`, `netpage.c`, `network.c` mapping IPX to a DOSBox-style IPX tunnel)
    but "multiplayer is not available". Last push 2023. Fork BSzili/dRally (Amiga port).
  - **enriquesomolinos/DreeRally** (https://github.com/enriquesomolinos/DreeRally): reverse engineering of the
    *Windows* version (needs our SDL.dll/fmod.dll/msvcr71.dll), "Public Domain" + CC-BY file, active (2026-11).
    Multiplayer "not implemented". Useful as a map of dr.exe.
- **Licence of the free release** (`license.txt`, Remedy EULA): personal, non-commercial use; **no
  redistribution** ("will not ... distribute or transfer the Game"; linking to Remedy's download is allowed),
  **no reverse engineering or modification** (3.1). No later statement from Remedy that overrides it was found.
  The readme adds: commercial distribution forbidden.
  - Consequences: Remedy's files never go into git or any public release (the public zip has only our
    SDL.dll + scripts; players get the game free from Steam). The one-file `DeathRally.exe` contains Remedy's
    files: private only (Peter's own use, W:\). A mod that patches the game in memory is itself against EULA
    3.1, like every community fix for this game; low practical risk for a free, non-commercial mod that ships
    no Remedy files, but it is Peter's call (see "Decisions" below).

## 3. Windows 10/11 problems of the 2009 port

Searches found no documented fix collections (PCGamingWiki was not reachable from here). What we see and expect:

- **No DPI awareness** (no manifest): on scaled desktops (125 %/150 %) Windows stretches the already scaled image
  again (blurry) and reports a smaller desktop. **Fixed** in our SDL.dll (per-monitor-v2 DPI aware).
- **Fullscreen = SDL 1.2 mode switch** to the desktop size with an OpenGL context: black flashes, slow or broken
  alt-tab, overlays (Steam, Discord) and screen capture unreliable. **Fixed**: our SDL.dll turns the fullscreen
  request into a borderless window covering the monitor (settings.ini `display=borderless|fullscreen|window`).
- **Saves and settings in the game folder**: under Program Files that only works because Steam opens up its
  folder ACLs (Users: Full control here); on other installs it falls into VirtualStore. **Fixed**: everything goes
  to `%USERPROFILE%\Documents\My Games\Death Rally`.
- `-nosound` crash (above); `msvcr71.dll` and `fmod.dll` 3.75 load and work on Windows 11 (tested). SDL 1.2.13's
  window code is old (no raw input, no gamepad hot-plug: "the gamepad needs to be plugged in before launching").
- On an invisible desktop (our tests) the OpenGL path works (Microsoft's GDI renderer or the driver).

## 4. Multiplayer in the port

- The DOS original: IPX network for up to 4 players, serial/modem for 2.
- The port **dropped multiplayer** ("would have needed a full rewrite", readme). `dr.exe` imports **no network
  API at all** (only SDL, FMOD, OpenGL32, MSVCR71, KERNEL32; no winsock, no IPX). "Multiplayer Race" is greyed
  out in the main menu.
- But the DOS multiplayer code is still compiled in: strings for the network/serial/modem setup pages, the chat
  ("press F? to enter chat mode"), "completed the netgame", and the MP error exits (`IPX-driver not installed`,
  `Socket table is full`, `COM-PORT not detected`, error codes 100-104 at `0x45e5e4`, handler at `0x427ff9`).
  So the IPX layer was most likely stubbed out, with the game logic above it intact.
- DOS-era design (from the decompiled code): the IPX game sends player input/state packets every frame; whether
  it is strict lockstep still has to be read from `__mp_*.c` (urxp/dRally). Racing with 4 cars and AI is
  deterministic given the same inputs and random seed, which suits GTA2-style input lockstep.

## 5. Rendering

- The game draws into an 8-bit 640x480 software framebuffer (menus) or 320x200 (races, intro) with its own
  palette, converts it to RGBA and uploads it with `glTexSubImage2D` (we see 640x480 and 320x200, `GL_RGBA`,
  `GL_UNSIGNED_BYTE`), then draws one textured quad scaled to the window (`glViewport` keeps 4:3, point
  sampling; `-smooth` bilinear). `-nogl`: the same frame scaled by software into a 32-bit SDL surface.
  It already runs at the desktop resolution; the picture is the original 320x200/640x480 one, scaled.
- Realistic paths to "modern resolutions":
  1. **Better scaling** (cheap, low risk): integer or sharp-bilinear scaling, optional CRT/scanline shader,
     aspect choice, done in our SDL.dll at the `glTexSubImage2D`/quad step. **Done in 0.2.0** (5a below).
  2. **Seeing more of the track** (a wider race view): see 5b.

### 5a. How the frame reaches the screen (dr.exe, OpenGL path), and our scaler (0.2.0)

- Present function `0x43b580`: converts the 8-bit frame with the palette at `0x45e600` into the RGBA buffer
  `0x456c1c`; 320x200 frames go into texture 1 (512x256), 640x480 into texture 2 (1024x512, both made with
  `glTexImage2D` at video-mode setup `0x43b3e0`). Filter: races `GL_NEAREST`, `GL_LINEAR` when the F12 flag
  `0x456a20` is off; menus always `GL_LINEAR`. Then `glClear` and one quad (window: the whole viewport;
  fullscreen: a 4:3 part, half sizes in `0x456a38`/`0x456a3c`), then `SDL_GL_SwapBuffers`. `glViewport` is
  only set at video-mode setup (to the size asked of SDL). Alt+Enter (`0x43bcde`) calls the setup again.
- Events (`0x43bc77`): only key down/up and quit are read; **the game ignores the mouse entirely**.
- Aspect: both frames are shown at 4:3, which is authentic (VGA mode 13h stretched 320x200 over a 4:3 CRT:
  pixels 1.2x taller than wide; 640x480 has square pixels). So no 16:10 option for races.
- Our scaler (`mod\sdlwrap\scale.c`) watches `glBindTexture`/`glTexImage2D`/`glTexParameteri`/
  `glTexSubImage2D`, and just before the swap draws the frame again into the real client area: sharp-bilinear
  (GLSL fragment shader, the "sharp-bilinear-simple" formula: solid texel blocks, a one-pixel blend at block
  edges), integer, smooth, stretch, optional light scanlines; fallback without shaders: nearest/bilinear.
  Windows get a resizable frame; a borderless window follows its monitor. Timing is untouched (no extra
  swap, no swap-interval change). Tested by `mod\test\scale-test.ps1` (see the PR for numbers).
- 0.2.1: `scaling=hq` (default; `scaling_race=`/`scaling_menu=` per frame size): an edge-directed pixel-art
  upscaler, a GLSL 1.10 port of Hyllian's xBR-lv2 (MIT; libretro glsl-shaders `xbr/shaders/xbr-lv2.glsl`),
  evaluated per screen pixel with the edge anti-aliasing width following the real scale. Licences checked:
  xBRZ (GPL-3) and hqx (LGPL) were not usable in an MIT repo; xBR-lv2, Super-xBR and ScaleFX are MIT. It runs
  on the RGBA frame after the palette conversion and keeps no history, so palette fades/flashes are fine.
  Cost ~20x sharp per pixel; above `hq_max_pixels` (3.7 Mpx: 4K/5K) it renders xBR into an FBO at a whole
  multiple of the frame and finishes with sharp-bilinear. Pixels where no xBR rule can fire exit after 5
  fetches (exact). Test: `mod\test\upscale-test.ps1` (race + menu, `dr.ps1 compare` draws one game frame in
  several modes, perf lines from timer queries; `perf_repeat=N` in test runs for a loaded-GPU benchmark).
- 0.4.1: Peter's verdict on `hq` (2026-12-09): "swooshy", looks AI-upscaled; he wants the pixel art doubled
  with the extra pixels filled as they should be, still crisp. New default `scaling=scale2x` (alias `epx`):
  Scale2x/EPX (and Scale3x) as GLSL fragment shaders written from the public rule description (AdvanceMAME's
  code is GPL and was not used), rendered into FBOs at exactly 2x/3x with nearest sampling and exact colour
  compares, so every output pixel is a copy of a source colour. The last step to the 4:3 rectangle is nearest
  at whole multiples (menus at 1440 lines: Scale3x = 1920x1440, verified: zero pixels outside the frame's
  palette) or sharp-bilinear for the fractional rest. Races at 4:3 are never whole multiples on both axes
  (320x200 at 4:3 needs x:y scales of 5:6), so they always end in sharp-bilinear. Tested at 3440x1440 and
  4K: Scale3x and Scale2x-twice turn the race's dithered ground into worm-like blobs (the hq look again), so
  races default to one Scale2x pass (`scale2x_max_race=2`), menus up to 4x. Cost: ~0.05-0.2 ms GPU (RTX 4070
  laptop). Old settings.ini files hold the old default as an explicit line: a file without
  `settings_version` whose scaling comment matches one of our old templates and whose value is still that
  template's default (`hq`, or `sharp` from 0.2.x) moves to `scale2x` once; `settings_version=2` is added.

### 5b. A wider race view (more track visible, 16:9): assessment

What the race frame is (from urxp/dRally's decompiled `race_main.c`, `race___4ee9ch.c`, matched against dr.exe):
- Tracks are big pre-rendered bitmaps (`TRX_IMA`, `TRX_WIDTH` x `TRX_HEIGHT`). Each frame the camera
  (`race___4ee9ch`: car position + a speed-dependent look-ahead, clamped to `[0, TRX_WIDTH-VIEWPORT_W]`)
  picks a window, and 200 rows of `VIEWPORT_W` (320, or 256 with the TAB side panel) are copied into a
  BACKBUFFER with a **row stride of 512 and a 96-pixel left guard band** (`+0x60`) for sprite clipping.
- Cars, shadows, objects, particles, explosions and the HUD are drawn into that buffer with the 512 stride and
  320/200 bounds hard-coded (dr.exe has ~50 `0x200`, ~40 `0x140` and ~40 `0xc8` immediates, many of them here).
- The race's final copy in dr.exe is at `0x404790`: BACKBUFFER pointer `0x464f14` (+0x60, stride 0x200) to the
  320x200 screen at `0x456bf0` (stride 0x140), width from `0x456aa0`. The port's present then converts exactly
  320x200 (`0x3e800` bytes of RGBA, loop at `0x43b5d4`) into the 512x256 texture.

What a 16:9 view needs: at 200 lines and the same pixel shape, 16:9 is ~427 pixels wide (16:10 is 384).
1. A wider screen buffer and present: our DLL can take this over completely (texture 1 is already 512 wide).
2. The BACKBUFFER: 96 + 427 + right guard > 512, so the stride must grow (e.g. 768) and the buffer be
   re-allocated; **every** routine that writes into it with the 512 stride or clips at 320 must be found and
   patched (cars, shadows, smoke, mines, explosions, bullets, HUD, in-race messages, the drug/blur effect).
   A cheaper first step: 384 wide (16:10) inside the current stride, if the right-side clipping has the slack.
3. The camera clamp and centre (`VIEWPORT_W`, `VIEWPORT_CENTER_X`), the TAB side-panel width animation.
4. HUD anchoring (right-aligned elements), the race start/finish overlays.
5. Gameplay checks that use the screen (on-screen culling of objects/sounds, AI catch-up): must be checked so
   multiplayer stays deterministic (a wider view must stay purely visual).

Effort and risk: roughly 1-3 weeks of reverse engineering plus patching (code hooks, not just imports), most
of it finding every hard-coded 320/512/200; a missed one corrupts memory or draws garbage at the edges. It
also changes what players see in multiplayer (a fairness question if views differ). Recommendation: only
after multiplayer works, start with a 384-wide (16:10) proof in one track, with DreeRally/dRally as a map.

## 6. Recommended approach for phases 2-3

- **Keep Remedy's dr.exe and wrap it** (no reimplementation: there is no usable source, and the community
  decompilations are incomplete and of doubtful licence). Our `SDL.dll` (thin wrapper around Remedy's
  `SDL_remedy.dll`, done in phase 1) is loaded before the game runs, so it can patch `dr.exe` in memory (import
  table hooks now; code hooks next), like GTA2 Online's `dplayx.dll`.
- **Phase 2 (LAN)**: enable "Multiplayer Race" and give the game's own IPX/serial layer a working backend:
  find the stubbed IPX functions (cross-reference urxp/dRally's `network.c`/`__mp_*.c` and DreeRally against
  dr.exe), implement them in our DLL as packet send/receive over UDP (LAN broadcast discovery, no IP typing),
  keep the original network setup/chat screens. Prove determinism with a desync detector like GTA2's
  (`-Sync`), two background instances on one PC (test helper with `-LanPort`).
- **Phase 3 (Steam)**: the same packets over Steam (`ISteamNetworkingMessages`, relay, no port forwarding),
  lobbies + a lobby browser in the game's network page, Steam friends invites. App ID: see decisions.
- **Risks**: (a) the IPX code may be partly removed rather than stubbed: then the network game logic has to be
  rebuilt from the DOS decompilation (much bigger); a 1-2 day spike settles this first. (b) the DOS netcode was
  built for LAN latency (IPX, ~1 frame); over the internet lockstep at 70 Hz needs input delay/prediction
  (GTA2 needed rollback for comfort). (c) Floating-point or timer-based differences between PCs could desync;
  the game is mostly integer (Watcom era), which helps.

## Decisions for Peter

1. **Public repo** for the mod code (`patatties/death-rally-online`), knowing Remedy's EULA forbids
   modification/reverse engineering in principle (the repo and zip never hold Remedy's files)? Prepared, not
   yet created.
2. **Steam app ID**: Spacewar (480, works for everyone, no Steam overlay "playing Death Rally") vs. Death
   Rally's own 358270 (players own it for free, shows the right game, invites work natively, but we cannot add
   Steamworks lobbies to an app we do not control: lobbies under 358270 only work if Valve's matchmaking
   accepts the app ID without Steamworks config, which is unlikely). Recommendation: **480** for lobbies and
   networking, as in GTA2/Generals.
3. **Resolution**: better scaling first (sharp/integer, optional shader) vs. a wider race view (big patch work
   in dr.exe). Recommendation: scaling now, wider view later if wanted.
