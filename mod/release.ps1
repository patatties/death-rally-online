# One release of Death Rally Online:
#   1. mod\build.ps1: SDL.dll, the launcher, dist\death-rally-online-<version>.zip (our files only) and
#      dist\DeathRally.exe (launcher + the whole game: Remedy's files inside)
#   2. DeathRally.exe to W:\Death Rally (LOCAL ONLY, for Peter: it contains Remedy's files, never GitHub)
#   3. with -Publish: the zip as release v<version> of the PUBLIC repo patatties/death-rally-online (created
#      the first time, main and dev pushed). Every installed mod and every DeathRally.exe updates itself from it at
#      its next start. Raise mod\VERSION for every release that should reach players.
#
#   .\mod\release.ps1 [-NoBuild] [-Publish] [-Dest <folder>]
# Only the coordinator runs this with -Publish (after Peter agreed to publishing); other threads report
# "ready for release". Never test or run the game from W:\ (delivery only).
param(
    [switch]$NoBuild,
    [switch]$Publish,
    [string]$Dest = (Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))) 'repack\dist')
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$version = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
$pub = 'patatties/death-rally-online'
$zip = Join-Path $repo "dist\death-rally-online-$version.zip"
$exe = Join-Path $repo 'dist\DeathRally.exe'

if ($Publish) {
    if (git -C $repo status --porcelain) { throw 'Commit your changes first: the release is tagged on the commit' }
    $ErrorActionPreference = 'Continue'
    gh repo view $pub --json visibility 2>&1 | Out-Null
    $repoExists = $LASTEXITCODE -eq 0
    if ($repoExists) { gh release view "v$version" --repo $pub 2>&1 | Out-Null; $relExists = $LASTEXITCODE -eq 0 } else { $relExists = $false }
    $ErrorActionPreference = 'Stop'
    if ($relExists) { throw "v$version is published already: raise mod\VERSION" }
}

if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'build.ps1') }
foreach ($f in $zip, $exe) { if (-not (Test-Path $f)) { throw "$f was not built" } }

# ---- the private one-file game, for Peter only (a running exe cannot be overwritten, but it can be renamed)
if (Test-Path (Split-Path -Qualifier $Dest)) {
    New-Item -ItemType Directory -Force $Dest | Out-Null
    $target = Join-Path $Dest 'DeathRally.exe'
    Get-ChildItem $Dest -Filter 'DeathRally.exe.*.old' -Force -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    $tmp = "$target.copying"
    Copy-Item $exe $tmp -Force
    if (Test-Path $target) {
        try { Remove-Item $target -Force -ErrorAction Stop }
        catch {
            $old = "$target.$(Get-Date -Format yyyyMMddHHmmss).old"
            Move-Item $target $old
            (Get-Item $old -Force).Attributes = 'Hidden'
            'the old DeathRally.exe was in use: renamed (removed at the next release)'
        }
    }
    Move-Item $tmp $target
    "copied DeathRally.exe $version to $Dest"
} else { Write-Warning "$Dest is not reachable: DeathRally.exe not delivered" }

# ---- the public mod (our files only; never DeathRally.exe, never Remedy's files)
if ($Publish) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($e in $z.Entries) {
            if ($e.Name -match '\.(bpa|haf|bmp|exe)$' -or $e.Name -in 'SDL_remedy.dll', 'fmod.dll', 'msvcr71.dll', 'dr.exe') { throw "$($e.Name) must not be in the public zip" }
        }
    } finally { $z.Dispose() }
    if (-not $repoExists) {
        gh repo create $pub --public --description 'Death Rally (1996, Remedy) for modern Windows: one-file build, profile in My Games, LAN and Steam multiplayer (work in progress). Mod only: no game files.'
        if ($LASTEXITCODE -ne 0) { throw 'creating the repo failed' }
        $ErrorActionPreference = 'Continue'
        git -C $repo remote get-url origin 2>&1 | Out-Null
        $hasOrigin = $LASTEXITCODE -eq 0
        $ErrorActionPreference = 'Stop'
        if (-not $hasOrigin) { git -C $repo remote add origin "https://github.com/$pub.git" }
    }
    # git writes progress to stderr; under 'Stop' Windows PowerShell turns that into a terminating error
    $ErrorActionPreference = 'Continue'
    $devRef = git -C $repo show-ref --verify --quiet refs/heads/dev
    $devOffice = ($LASTEXITCODE -eq 0)
    $refs = @('main'); if ($devOffice) { $refs += 'dev' }
    git -C $repo push -u origin $refs 2>&1 | ForEach-Object { "$_" }
    $pushed = $LASTEXITCODE -eq 0
    $ErrorActionPreference = 'Stop'
    if (-not $pushed) { throw 'push failed' }
    $head = git -C $repo rev-parse HEAD
    git -C $repo merge-base --is-ancestor $head origin/main
    if ($LASTEXITCODE -ne 0) { throw 'Merge dev into main first: the release is tagged on main' }
    $commit = git -C $repo rev-parse --short HEAD
    # What changed for the player comes first (TwoFly shows these notes as plain text under "What's new")
    $whatsNew = Join-Path $repo "docs\release-notes\$version.txt"
    if (-not (Test-Path $whatsNew)) { throw "Write docs\release-notes\$version.txt first: what is new, changed and fixed for the player, one short line each, in English" }
    $notes = ((Get-Content $whatsNew -Raw -Encoding UTF8).Trim()) + "`n`n" +
        "Install: mod only, no game files. Get Death Rally (Classic) free on Steam, unzip this, run install.cmd (see the README). Installed mods and DeathRally.exe update themselves to it at their next start. Build $commit."
    $notesFile = Join-Path $env:TEMP "dr-release-notes-$version.txt"
    [IO.File]::WriteAllText($notesFile, $notes, (New-Object Text.UTF8Encoding $false))
    gh release create "v$version" $zip --repo $pub --target $head --title "Death Rally Online $version" --notes-file $notesFile
    if ($LASTEXITCODE -ne 0) { throw 'publishing the release failed' }
    "published v$version on https://github.com/$pub"
}
