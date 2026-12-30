# One release of Death Rally Online:
#   1. mod\build.ps1: SDL.dll, the launcher stub, dist\death-rally-online-<version>.zip and
#      dist\death-rally-repack-stub-<version>.exe (our files only) and dist\DeathRally.exe (launcher + the whole
#      game: Remedy's files inside)
#   2. DeathRally.exe to W:\Death Rally (LOCAL ONLY, for Peter: it contains Remedy's files, never GitHub)
#   3. staged release assets in work\release-<version>\: the mod zip, the repack stub, twofly.json,
#      checksums.txt (SHA-256 of every asset) and notes.txt
#   4. with -Publish: those assets become release v<version> of the PUBLIC repo patatties/death-rally-online
#      (created the first time, main and dev pushed). Every installed mod and every DeathRally.exe updates
#      itself from it at its next start. Raise mod\VERSION for every release that should reach players.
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
$stub = Join-Path $repo "dist\death-rally-repack-stub-$version.exe"
$exe = Join-Path $repo 'dist\DeathRally.exe'
$twofly = Join-Path $repo 'twofly.json'
$stage = Join-Path (Split-Path -Parent $repo) "work\release-$version"

if ($Publish) {
    if (git -C $repo status --porcelain) { throw 'Commit your changes first: the release is tagged on the commit' }
    $ErrorActionPreference = 'Continue'
    gh repo view $pub --json visibility 2>&1 | Out-Null
    $repoExists = $LASTEXITCODE -eq 0
    if ($repoExists) { gh release view "v$version" --repo $pub 2>&1 | Out-Null; $relExists = $LASTEXITCODE -eq 0 } else { $relExists = $false }
    $ErrorActionPreference = 'Stop'
    if ($relExists) { throw "v$version is published already: raise mod\VERSION" }
}

if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'build.ps1') -Sign }
foreach ($f in $zip, $stub, $exe, $twofly) { if (-not (Test-Path $f)) { throw "$f was not built or missing" } }

$tf = Get-Content $twofly -Raw | ConvertFrom-Json
if ($tf.version -ne $version) { throw "twofly.json says version $($tf.version), mod\VERSION is $version" }
$whatsNew = Join-Path $repo "docs\release-notes\$version.txt"
if (-not (Test-Path $whatsNew)) { throw "Write docs\release-notes\$version.txt first: what is new, changed and fixed for the player, one short line each, in English" }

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

# ---- staged release assets (our files only; never DeathRally.exe, never Remedy's files)
Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item $zip, $stub, $twofly $stage
$stageZip = Join-Path $stage (Split-Path -Leaf $zip)
$stageStub = Join-Path $stage (Split-Path -Leaf $stub)
$stageTwofly = Join-Path $stage (Split-Path -Leaf $twofly)
$stageSums = Join-Path $stage 'checksums.txt'
$lines = foreach ($f in $stageZip, $stageStub, $stageTwofly) {
    '{0}  {1}' -f (Get-FileHash $f -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path -Leaf $f)
}
[IO.File]::WriteAllText($stageSums, (($lines -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
function Get-GitHead([string]$r) {
    $ErrorActionPreference = 'Continue'
    $h = $null
    try { $h = & git -C $r rev-parse --short HEAD 2>$null } catch { $h = $null }
    if ($LASTEXITCODE -eq 0 -and $h) { return "$h".Trim() }
    # git.exe may not be runnable from here: read the ref directly
    try {
        $gd = Join-Path $r '.git'
        if (Test-Path -LiteralPath $gd -PathType Leaf) {
            $m = Select-String -LiteralPath $gd -Pattern '^gitdir:\s*(.+)$'
            if ($m) { $gd = Join-Path $r $m.Matches[0].Groups[1].Value.Trim() }
        }
        $line = (Get-Content -LiteralPath (Join-Path $gd 'HEAD') -Raw).Trim()
        if ($line -match '^ref:\s*(.+)$') {
            $ref = $Matches[1].Trim()
            $rp = Join-Path $gd $ref
            if (Test-Path -LiteralPath $rp) { return (Get-Content -LiteralPath $rp -Raw).Trim().Substring(0, 7) }
            $packed = Join-Path $gd 'packed-refs'
            if (Test-Path -LiteralPath $packed) {
                foreach ($l in Get-Content -LiteralPath $packed) {
                    if ($l -match '^([0-9a-f]{40})\s+(\S+)$' -and $Matches[2] -eq $ref) { return $Matches[1].Substring(0, 7) }
                }
            }
        } elseif ($line -match '^[0-9a-f]{40}$') { return $line.Substring(0, 7) }
    } catch {}
    return ''
}
$head = Get-GitHead $repo
$ErrorActionPreference = 'Stop'
$commit = if ($head) { $head } else { 'uncommitted' }
$notes = ((Get-Content $whatsNew -Raw -Encoding UTF8).Trim()) + "`n`n" +
    "Install: mod only, no game files. Get Death Rally (Classic) free on Steam, unzip this, run install.cmd (see the README). Installed mods and DeathRally.exe update themselves to it at their next start. Build $commit."
[IO.File]::WriteAllText((Join-Path $stage 'notes.txt'), $notes, (New-Object Text.UTF8Encoding $false))
"staged release assets in $stage"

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
    $notesFile = Join-Path $stage 'notes.txt'
    gh release create "v$version" $stageZip $stageStub $stageTwofly $stageSums --repo $pub --target $head --title "Death Rally Online $version" --notes-file $notesFile
    if ($LASTEXITCODE -ne 0) { throw 'publishing the release failed' }
    "published v$version on https://github.com/$pub"
}
