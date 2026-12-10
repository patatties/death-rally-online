# Real-Steam smoke test, in the background (invisible desktop, no sound): one game instance uses the Steam client
# running on this PC (app 480, Spacewar): init, create a public lobby, find it in the lobby list, leave it.
# The lobby is tagged with version "<mod version>-smoke", so no player's lobby browser shows it. Friends may see
# this account "playing Spacewar" for a few seconds. The two-account test is manual: docs/netcode.md, section 5.
# Needs Steam running and logged in, and .\mod\build.ps1 first (dist\DeathRally has steam_api.dll).
# -SingleExe: run that one-file DeathRally.exe instead (update-test.ps1 -Steam: an exe updated from 0.3.1).
#   .\mod\test\steam-smoke.ps1 [-SingleExe file]
param([string]$SingleExe)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$dr = Join-Path $repo 'mod\test\dr.ps1'
$profile = Join-Path $repo 'dist\test-steam-smoke'
if (-not (Get-Process steam -ErrorAction SilentlyContinue)) { 'SKIP: Steam is not running'; exit 0 }
if (-not $SingleExe -and -not (Test-Path (Join-Path $repo 'dist\DeathRally\steam_api.dll'))) { throw 'dist\DeathRally\steam_api.dll missing: run mod\build.ps1' }
New-Item -ItemType Directory -Force $profile | Out-Null
$log = Join-Path $profile 'dr-online.log'
Remove-Item $log -ErrorAction SilentlyContinue
$env:DR_STEAM_SMOKE = '1'
$result = $null
try {
    $line = if ($SingleExe) { & $dr start -Exe single -SingleExe $SingleExe -ProfileDir $profile } else { & $dr start -ProfileDir $profile }
    if ($line -notmatch 'pid (\d+)') { throw "start failed: $line" }
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt 90 -and -not $result) {
        Start-Sleep 1
        if (Test-Path $log) { $result = Get-Content $log | Select-String 'steam smoke: (PASS|FAIL).*' | Select-Object -First 1 }
    }
} finally {
    & $dr stop | Out-Null
    Remove-Item env:DR_STEAM_SMOKE -ErrorAction SilentlyContinue
}
if (Test-Path $log) { Get-Content $log | Select-String 'steam(net)?\b|steam smoke' | ForEach-Object { "  $_" } }
if (-not $result) { 'FAIL: no result within 90 s'; exit 1 }
if ($result.Matches[0].Groups[1].Value -eq 'PASS') { 'PASS: real Steam: init (app 480), create a public lobby, list it, leave'; exit 0 }
"FAIL: $($result.Line)"; exit 1
