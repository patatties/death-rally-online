# Instructions for agents (Death Rally Online)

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

The same rules as [CLAUDE.md](CLAUDE.md); this file is for agents that read AGENTS.md. Read both
[goal.md](goal.md) and [to-do.md](to-do.md) before you start, and [docs/research.md](docs/research.md) for
what we know about dr.exe.

Remedy's Death Rally (the free 2009 Windows port, Steam "Death Rally (Classic)", app 358270) for modern Windows.
The user (Peter) talks Dutch; code, comments, commits and docs are in English.

## The user's programming rules (2026-12-08)

1. **The main Claude is the coordinator;** bigger work is done by sub-agents, each in its own git worktree
   (`..\DeathRally-<task>` on a branch from `dev`). The coordinator merges, tests the whole and publishes.
2. **The mod's version number is shown small in the game's main menu.**
3. **Mods and exes kept in public repos update themselves at start** (latest GitHub release, with an opt-out).
4. **A game repacked into one exe is stateless:** settings and all state go to
   `%USERPROFILE%\Documents\My Games\Death Rally` (built from `%USERPROFILE%`, never the shell's Documents
   folder, which OneDrive may redirect and sync; per PC). Created when missing. Also for the mod in the Steam game.
5. **Modern LAN and Steam multiplayer** in an interface that fits the original game, easy internet play via
   Steam; Spacewar (app ID 480) for games that are not Steam-native; **a lobby browser**.
6. **Test runs that don't involve the user run in the background:** invisible desktop, no sound, never grabbing
   mouse or keyboard (`mod\test\dr.ps1`; visible only when the user asks).
7. **On Peter's OneDrive, ALWAYS work from `OneDrive\Gamesdev\DeathRally`;** never create files or folders
   elsewhere in OneDrive.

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
- **Release notes (Peter, 2026-12-13, tracker #19):** every release says in English what is new for the player.
  Before `mod\release.ps1 -Publish`, write `docs\release-notes\<version>.txt`: sections New / Changed / Fixed, one
  short line per change, plain text (TwoFly shows it under "What's new": no pictures, no links, no commit hashes).
  The script refuses to publish without it and adds the install text and build after it. Only the text of an
  existing release may be edited later; never touch its tag, assets or latest/pre-release state.
- **Update list:** After the release is on GitHub, never before it, put it on the signed update list as well:
  `python C:\DEV\GamesDev\_tools\r2\updates.py publish death-rally-online`. The game asks that list first and GitHub second.
  Test: `mod\test\update-list-test.py` (a server on this PC; its first lines say how).
## Hard limits

- Never commit Remedy's files (dr.exe, *.BPA, *.HAF, *.bmp, SDL_remedy.dll, fmod.dll, msvcr71.dll), the packed
  `dist\DeathRally.exe`, or personal data. The `.gitignore` is a whitelist; keep it that way.
- `dist\DeathRally.exe` is private: only to `W:\Death Rally\` (via `mod\release.ps1`). Never public.
- Never run or test from `W:\` or from the Steam folder; never use the game's `-nosound` switch.
- Only the coordinator publishes (`mod\release.ps1 -Publish`) and pushes to `main`.
- Update `to-do.md` in the same commit as the work.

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
