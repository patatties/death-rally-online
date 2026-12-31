# Instructions for Claude (Death Rally Online)

> **Workspace (2026-12-11): ALWAYS work from the project folder in OneDrive:**
> - laptop: `C:\Users\peter\OneDrive\Gamesdev\DeathRally`
> - Gaming-Pc: `C:\Users\patatties\OneDrive\gamesdev\DeathRally`
>
> Both are the same synced OneDrive folder (Windows ignores the case difference). Main repo in
> `...\Gamesdev\DeathRally\DeathRally`, worktrees as siblings `...\Gamesdev\DeathRally\DeathRally-<task>`,
> screenshots, logs and scratch files in subfolders of `...\Gamesdev\DeathRally\` (e.g. `screenshots\`).
> Never again put loose files in the OneDrive root or in `OneDrive\VSCode`, and never create files or folders
> anywhere else in OneDrive.
> Worktree links are relative (`worktree.useRelativePaths=true`, needs git 2.48+), so the shared `.git` works
> on both PCs. If a worktree shows as prunable, never `git worktree prune`: run
> `git worktree repair --relative-paths` from the main repo instead.

Remedy's Death Rally (1996; the free 2009 Windows port, on Steam as "Death Rally (Classic)", app 358270) for
modern Windows: one portable exe, settings in My Games, and LAN + Steam multiplayer. Remedy's EULA forbids
redistributing the game: never describe a build containing Remedy's files as freely redistributable.
The user (Peter) talks to you in Dutch. Answer in Dutch. Code, comments, commits and docs are in English.

**The repo is meant to be PUBLIC** (`patatties/death-rally-online`). Never commit Remedy's game files (dr.exe,
*.BPA, *.HAF, the bitmaps, SDL_remedy.dll/SDL.dll 1.2.13, fmod.dll, msvcr71.dll), the packed
`dist\DeathRally.exe`, or personal data (Steam IDs, names from logs or screenshots). The `.gitignore` is a
whitelist.

## The user's programming rules (2026-12-08, the base of this project)

1. **You are the coordinator.** You do not develop or investigate yourself, except very short, quick things.
   All bigger work is done by sub-agents (each in its own git worktree when they build or test, e.g.
   `..\DeathRally-<task>` on a branch from `dev`; you merge, test the whole and publish). You stay available
   to talk with the user while the sub-agents work.
2. **The mod's version number is shown small in the game's main menu**, for troubleshooting and testing
   (bottom right of the main menu; `mod\sdlwrap\overlay.c`).
3. **Mods and exes kept in public repos update themselves at start** (from the latest GitHub release, with an
   opt-out: `update=off` in settings.ini or a file `no-update` in the profile).
4. **A game repacked into one exe is stateless:** its settings and everything stateful go to the user's
   profile, `%USERPROFILE%\Documents\My Games\Death Rally`, built from `%USERPROFILE%` and NOT from the shell's
   Documents folder (OneDrive may redirect that and sync it between PCs; Peter wants saves per PC). Create it
   when missing. The same folder is used by the mod installed into the Steam game.
5. **Modern LAN and Steam multiplayer,** in an interface that fits how the game always was, but easy for
   people to play over the internet through Steam. For games that are not on Steam, hard to get there, or not
   Steam-native: use Spacewar (app ID 480). **Add a lobby browser,** so that if a game takes off, people can
   easily find running games.
6. **Test runs that don't involve the user run in the background:** invisible desktop, no sound, never
   grabbing mouse or keyboard, so the user can keep working on the development machine undisturbed.
   (Visible test windows only when the user is involved and asks for them.)
7. **On Peter's OneDrive, ALWAYS work from this project's own folder under `OneDrive\Gamesdev\`**
   (`OneDrive\Gamesdev\DeathRally`). Never create files or folders elsewhere in OneDrive.

## Tasks from the tracker (Peter, 2026-12-11)

Tasks for this game are GitHub issues in the private repo `patatties/gamesdev-tracker`, label `deathrally`
(other games have their own labels: cod2, cod4, generals, tab, gta2, fifa98). At the start of every session:
`gh issue list -R patatties/gamesdev-tracker -l deathrally --state open`, put each open issue in to-do.md (with
its number) and pick them up under the rules above (sub-agents, background tests). When an issue is done:
release through the release sub-agent (raise `mod\VERSION`, merge `dev` into `main`, `mod\release.ps1 -Publish`,
no approval needed), then close the issue with a short comment saying what can be done now: the exact switch
names / settings, an example command line, the version it shipped in, and any deviation from the request. Only
partly done: comment what works and what is missing, and leave it open. Never put personal data (Steam IDs,
names, passwords, paths with user names) in the tracker.
## Start of every session

Check the open tracker issues (label `deathrally`, see above) and add them to to-do.md. Read [goal.md](goal.md),
[to-do.md](to-do.md) and [docs/research.md](docs/research.md), then continue with the
first open item (through sub-agents).

## Working rules

- **to-do.md is the single list of open work.** Add every new problem or wish; mark finished items; update it
  in the same commit as the work.
- **Branches:** work happens on `dev`; `main` gets `dev` for releases.
- **Always publish (Peter, 2026-12-08):** every finished, tested change is merged and released (raise
  `mod\VERSION`, merge `dev` into `main`, `mod\release.ps1 -Publish`) without asking first; a dedicated
  release sub-agent may do this.
- **Release notes (Peter, 2026-12-13, tracker #19):** every release says in English what is new for the player.
  Before `mod\release.ps1 -Publish`, write `docs\release-notes\<version>.txt`: sections New / Changed / Fixed, one
  short line per change, plain text (TwoFly shows it under "What's new": no pictures, no links, no commit hashes).
  The script refuses to publish without it and adds the install text and build after it. Only the text of an
  existing release may be edited later; never touch its tag, assets or latest/pre-release state.
- **Update list:** After the release is on GitHub, never before it, put it on the signed update list as well:
  `python C:\DEV\GamesDev\_tools\r2\updates.py publish death-rally-online`. The game asks that list first and GitHub second.
  Test: `mod\test\update-list-test.py` (a server on this PC; its first lines say how).
- **Two deliverables:**
  - the public mod: `dist\death-rally-online-<version>.zip` (our SDL.dll + install/uninstall scripts + readme),
    installed by players into their own Steam game (`install.cmd`); released on GitHub by `mod\release.ps1 -Publish`
    (coordinator only, raise `mod\VERSION` first);
  - the private one-file game `dist\DeathRally.exe` (Remedy's files inside): only for Peter, copied to
    `W:\Death Rally\` by `mod\release.ps1` after every release build. Never on GitHub, never public.
    Never run or test anything from `W:\` (delivery only) or from the Steam folder (copy it instead).
- **Build:** `mod\build.ps1` (llvm-mingw: `mod\tools\llvm-mingw`, `$env:LLVM_MINGW`, or
  `C:\Users\peter\Downloads\FIFA 98\mod\tools\llvm-mingw`; game files read from the Steam install).
- **Git inside OneDrive:** `git config windows.appendAtomically false`; if git hangs, pin the folder
  (`attrib +P -U /S /D`).
- **Tests** with `mod\test\dr.ps1` (background by default: invisible desktop `dr-test`, FMOD no-sound output,
  scripted keys injected inside the process; `-Visible` only when the user asks; profile `dist\test-profile`,
  run folder `%TEMP%\DeathRally-test-run`, never the user's own). `dr.ps1 shot` takes a frame from inside the
  game. `mod\test\update-test.ps1` tests both self-updaters against a local fake GitHub.
  - Never test while the user plays; the helper only touches processes with a test marker (`dist\test\dr-test-<pid>.run`).
  - Never use the game's `-nosound` (it crashes when a key skips the intro).

## Every change: goal, test and proof

Applies to every change to this game, big or small (full text: `C:\DEV\GamesDev\AGENTS.md` §8b). Write it down before you start (in the sub-agent brief and `work\notes\<topic>.md` or the commit/PR body) and carry it out afterwards:

1. **Goal** — what observable result must demonstrably get better for the user or player (behaviour and feel, not "improve X"), and which goal of this session and of the game does it serve? State the metric that improves, what existing behaviour must not change, and what is out of scope. Add nothing the user did not ask for that cannot show why the game gets better: a new option, button or screen usually makes the game worse.
2. **Test** — the concrete check(s) with expected result (measurement, log line, screenshot, test command, exe/repack test, self-update proof or a real click sequence on the build), plus the regression test for the core the change can touch (startup, main menu, host/join, saves, updater, existing tests). "Works" or "looks good" without an observation is not a test.
3. **Proof** — run the test on the real product (not just a unit test or mock), record the result (before/after, commands, logs, screenshot paths) and judge honestly whether the game or UI got worse. Test failed or it got busier, slower or needlessly complex: do not ship — revert or redesign, and say so.

**Done = written goal + executed test + delivered proof.** Without those three a change is not done, even if it compiles and the tests are green.

## Performance: high fps, no stutter, low latency

Core requirement for every game, on Windows and on the Mac (full rule, limits and method: `C:\DEV\GamesDev\AGENTS.md` 5.5).

- Frame budget = 1000 / refresh rate of the display. p99 frame time stays inside it; no frame over 50 ms once loading is done; at most 1 picture queued.
- Never slower than the original or the previous release. When a change touches rendering, input, sound, loading, hooks or the runtime, measure before and after on the same fixed route: 1% low, p95, p99 and the longest frame, not only average fps.
- The mod picks the right settings itself; the player sets nothing. Measure the cause first, then fix it.
- Record the result in this game's `work\notes\prestaties.md`.
