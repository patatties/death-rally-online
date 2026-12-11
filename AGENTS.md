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

## Hard limits

- Never commit Remedy's files (dr.exe, *.BPA, *.HAF, *.bmp, SDL_remedy.dll, fmod.dll, msvcr71.dll), the packed
  `dist\DeathRally.exe`, or personal data. The `.gitignore` is a whitelist; keep it that way.
- `dist\DeathRally.exe` is private: only to `W:\Death Rally\` (via `mod\release.ps1`). Never public.
- Never run or test from `W:\` or from the Steam folder; never use the game's `-nosound` switch.
- Only the coordinator publishes (`mod\release.ps1 -Publish`) and pushes to `main`.
- Update `to-do.md` in the same commit as the work.
