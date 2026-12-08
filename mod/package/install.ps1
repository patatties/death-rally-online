# Death Rally Online installer: adds the mod to YOUR OWN Death Rally folder (the free Steam game "Death Rally
# (Classic)", app 358270, or Remedy's 2009 Windows version).
#   install.cmd                      finds the Steam game by itself
#   install.ps1 -GameDir <folder>    any folder with dr.exe
#   install.ps1 -Uninstall           puts Remedy's SDL.dll back (uninstall.cmd)
# What it does, only inside the game folder (no registry, nothing else):
#   - checks that dr.exe is the 2009 Windows version the mod is made for
#   - renames Remedy's SDL.dll to SDL_remedy.dll and copies our SDL.dll (next to this script) in its place;
#     ours loads Remedy's one
#   - copies Valve's steam_api.dll (next to this script) for Steam multiplayer; the game runs without it (LAN only)
# From then on settings and saved games live in %USERPROFILE%\Documents\My Games\Death Rally (an existing
# dr.cfg and DR.SG* saves in the game folder are still read until the game saves again), and the mod updates
# itself from the latest GitHub release at game start (settings.ini there: update=off to stop that).
param([string]$GameDir, [switch]$Uninstall, [switch]$Force)
$ErrorActionPreference = 'Stop'
function Say($s) { Write-Host $s }
function Fail($s) { Write-Host ''; Write-Host "ERROR: $s" -ForegroundColor Red; exit 1 }
$here = $PSScriptRoot

function Find-SteamGame {
    $roots = @()
    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        $v = Get-ItemProperty $k -ErrorAction SilentlyContinue
        if ($v.SteamPath) { $roots += $v.SteamPath.Replace('/', '\') }
        if ($v.InstallPath) { $roots += $v.InstallPath }
    }
    $libs = @()
    foreach ($r in $roots | Select-Object -Unique) {
        $libs += $r
        $vdf = Join-Path $r 'steamapps\libraryfolders.vdf'
        if (Test-Path $vdf) { foreach ($m in [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"')) { $libs += $m.Groups[1].Value.Replace('\\', '\') } }
    }
    foreach ($l in $libs | Select-Object -Unique) {
        $d = Join-Path $l 'steamapps\common\Death Rally\Death Rally'
        if (Test-Path (Join-Path $d 'dr.exe')) { return $d }
    }
    return $null
}

if (-not $GameDir) {
    if (Test-Path (Join-Path $here 'dr.exe')) { $GameDir = $here }
    else { $GameDir = Find-SteamGame }
    if (-not $GameDir) { Fail 'Death Rally was not found. Install "Death Rally (Classic)" from Steam (it is free), or run: powershell -ExecutionPolicy Bypass -File install.ps1 -GameDir "<folder with dr.exe>"' }
}
$exe = Join-Path $GameDir 'dr.exe'
if (-not (Test-Path $exe)) { Fail "dr.exe is not in $GameDir." }
$sdl = Join-Path $GameDir 'SDL.dll'
$remedy = Join-Path $GameDir 'SDL_remedy.dll'
function Test-Ours($p) { (Test-Path $p) -and ([IO.File]::ReadAllText($p, [Text.Encoding]::GetEncoding(28591)) -match 'DRONLINE-VERSION=') }

Say "Death Rally folder: $GameDir"
$probe = Join-Path $GameDir 'dronline-write-test.tmp'
try { Set-Content $probe 'x' -ErrorAction Stop; Remove-Item $probe } catch {
    Fail "Cannot write to $GameDir. Run this as administrator, or copy the game folder somewhere you own."
}

if ($Uninstall) {
    if (Test-Path $remedy) {
        if (Test-Ours $sdl) { Remove-Item $sdl -Force }
        Move-Item $remedy $sdl -Force
        $steamdll = Join-Path $GameDir 'steam_api.dll'   # the game itself has none: ours
        if (Test-Path $steamdll) { Remove-Item $steamdll -Force -ErrorAction SilentlyContinue }
        Say '  Remedy''s SDL.dll is back'
    } else { Say '  the mod is not installed here' }
    Get-ChildItem $GameDir -Force -Filter '*.dronline-*' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    Say ''
    Say "Done. Your settings and saves stay in $env:USERPROFILE\Documents\My Games\Death Rally (copy dr.cfg and DR.SG* back into the game folder if you want them there)."
    exit 0
}

$ours = Join-Path $here 'SDL.dll'
if (-not (Test-Ours $ours)) { Fail 'The SDL.dll next to this script is not Death Rally Online''s: unzip the whole mod zip again.' }
$known = '54FE789FACA583D67B8E73E7C58908F3F1468C5C8F75942239A60483AE9BE58C'   # Remedy's dr.exe 1.0 (2009, as on Steam)
if ((Get-FileHash $exe -Algorithm SHA256).Hash -ne $known) {
    if (-not $Force) { Fail 'dr.exe is not the Death Rally Windows version 1.0 this mod is made for (install.ps1 -Force installs anyway).' }
    Say 'warning: unknown dr.exe, installing anyway (-Force)'
}

if (Test-Ours $sdl) {
    if (-not (Test-Path $remedy)) { Fail 'SDL_remedy.dll (Remedy''s SDL.dll) is missing: let Steam "Verify integrity of game files", then run install.cmd again.' }
    Say '  updating the mod that is installed already'
} else {
    if (-not (Test-Path $sdl)) { Fail 'SDL.dll is missing in the game folder: let Steam "Verify integrity of game files" first.' }
    # Remedy's SDL.dll (also after a Steam "verify files" put it back over ours)
    Move-Item $sdl $remedy -Force
    Say '  Remedy''s SDL.dll is now SDL_remedy.dll'
}
Copy-Item $ours $sdl -Force
$steamdll = Join-Path $here 'steam_api.dll'
if (Test-Path $steamdll) { Copy-Item $steamdll (Join-Path $GameDir 'steam_api.dll') -Force; Say '  steam_api.dll (Valve, for Steam multiplayer) in place' }
Say '  SDL.dll (Death Rally Online) in place'
Get-ChildItem $GameDir -Force -Filter '*.dronline-*' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $env:USERPROFILE 'Documents\My Games\Death Rally') | Out-Null
Say ''
Say 'Done. Start the game as always (Steam, or dr.exe). The mod version shows small in the main menu.'
Say "Settings and saves: $env:USERPROFILE\Documents\My Games\Death Rally (settings.ini: display mode, scaling, updates)."
