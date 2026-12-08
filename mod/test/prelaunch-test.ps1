# Background test of the pre-launcher (mod\sdlwrap\prelaunch.c) and the log (mod\sdlwrap\log.c), on the invisible
# test desktop (mod\test\dr.ps1), with its own profile (dist\test-prelaunch), never the user's.
#
#   1. skip:      a normal test run shows no window ("prelaunch: skipped (test run)"), reaches the main menu, and the
#                 main menu picture is saved for the window's header (launcher-art.bmp)
#   2. play:      DR_PRELAUNCH_SHOT: the window off-screen, every tab saved as a picture; DR_PRELAUNCH_SET changes
#                 log level (debug), log folder, copy folder, LAN port and display as a player would; Play.
#                 settings.ini then has exactly those keys changed (comments and the other lines as they were,
#                 no unchanged key added); the game starts with debug lines in the chosen log folder, and the copy
#                 folder gets <COMPUTERNAME>\dr-online.log (DR_TEST_LOGFOLDER=1: test runs ignore both otherwise)
#   3. quit:      the same window answered with Quit: the process ends by itself, before the game window, and
#                 settings.ini is unchanged
#   -Out file.png  the three tabs side by side (default dist\test\prelauncher.png)
#
#   .\mod\test\prelaunch-test.ps1 [-Out C:\path\prelauncher.png]
param([string]$Out)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$dr = Join-Path $repo 'mod\test\dr.ps1'
$work = Join-Path $repo 'dist\test-prelaunch'
$prof = Join-Path $work 'profile'
if (-not $Out) { $Out = Join-Path $repo 'dist\test\prelauncher.png' }
Add-Type -AssemblyName System.Drawing
$fails = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what" -ForegroundColor Red; $script:fails++ }
}
function Wait-Until([scriptblock]$cond, [int]$ms = 15000) {
    for ($t = 0; $t -lt $ms; $t += 200) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 200 }
    return $false
}
function Reset-Env {
    foreach ($v in 'DR_PRELAUNCH_SHOT', 'DR_PRELAUNCH_SHOT_ACTION', 'DR_PRELAUNCH_SET', 'DR_TEST_LOGFOLDER', 'DR_LOG_LEVEL') { Remove-Item "env:$v" -ErrorAction SilentlyContinue }
}
function Start-Game { & $dr start -ProfileDir $prof | Out-Host }
function Stop-Game { & $dr stop | Out-Null; Start-Sleep -Milliseconds 500 }

$seed = @'
# Death Rally Online settings (this file is only read at start)
# display: borderless (default), fullscreen or window
display=borderless
# a comment the window must keep
crt=off
update=off
'@ -replace "`r?`n", "`r`n"

& $dr stop | Out-Null
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $prof | Out-Null
Reset-Env

# ---- 1. a test run skips the window; the main menu picture is saved
Write-Host '1. test run: no window, main menu picture'
Set-Content (Join-Path $prof 'settings.ini') $seed -NoNewline -Encoding ASCII
Start-Game
$log = Join-Path $prof 'dr-online.log'
Check (Wait-Until { (Test-Path $log) -and (Select-String -Path $log -Pattern 'prelaunch: skipped \(test run\)' -Quiet) }) 'prelaunch skipped in a test run'
Start-Sleep -Seconds 3
& $dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 3
& $dr keys -Keys 'esc' | Out-Null
$art = Join-Path $prof 'launcher-art.bmp'
Check (Wait-Until { Test-Path $art } 15000) 'main menu picture saved (launcher-art.bmp)'
Stop-Game
Check (-not (Test-Path (Join-Path $prof 'dr-online-prev.log'))) 'no previous log yet'

# ---- 2. the window, pictures of every tab, changes, Play
Write-Host '2. window: pictures, changes, play'
Set-Content (Join-Path $prof 'settings.ini') $seed -NoNewline -Encoding ASCII
$logs = Join-Path $work 'logs'; $copy = Join-Path $work 'copy'
$shot = Join-Path $work 'prelaunch.bmp'
$env:DR_PRELAUNCH_SHOT = $shot
$env:DR_PRELAUNCH_SHOT_ACTION = 'play'
$env:DR_PRELAUNCH_SET = "log_level=debug;log_folder=$logs;log_copy_to=$copy;lan_port=20500;display=window"
$env:DR_TEST_LOGFOLDER = '1'
Start-Game
$bmps = @($shot, (Join-Path $work 'prelaunch-multiplayer.bmp'), (Join-Path $work 'prelaunch-logging.bmp'))
Check (Wait-Until { @($bmps | Where-Object { Test-Path $_ }).Count -eq 3 }) 'a picture of every tab'
$ini = Join-Path $prof 'settings.ini'
Check (Wait-Until { Select-String -Path $ini -Pattern '^log_level=debug' -Quiet }) 'settings.ini: log_level=debug written'
$text = Get-Content $ini -Raw
$kept = @(($seed -replace 'display=borderless', 'display=window') -split "`r`n" | Where-Object { $_ })
$added = @('lan_port=20500', 'log_level=debug', "log_folder=$logs", "log_copy_to=$copy")
$lines = @($text -split "`r`n" | Where-Object { $_ })
$inPlace = ($lines.Count -eq $kept.Count + $added.Count) -and ((@($lines[0..($kept.Count - 1)]) -join "`n") -eq ($kept -join "`n"))
$rest = if ($lines.Count -gt $kept.Count) { @($lines[$kept.Count..($lines.Count - 1)]) } else { @() }
Check ($inPlace -and $null -eq (Compare-Object ($rest | Sort-Object) ($added | Sort-Object))) 'settings.ini: only the changed keys, display in place, comments kept'
Check ($text -notmatch 'steam_appid|multiplayer=|scaling=|launcher=') 'settings.ini: unchanged keys not added'
$dlog = Join-Path $logs 'dr-online.log'
Check (Wait-Until { (Test-Path $dlog) -and (Select-String -Path $dlog -Pattern '\[dbg\]' -Quiet) }) 'debug lines in the chosen log folder'
$comp = $env:COMPUTERNAME
$clog = Join-Path $copy "$comp\dr-online.log"
Check (Wait-Until { Test-Path $clog } 8000) "log copied to copy\$comp\dr-online.log"
Check (Test-Path (Join-Path $copy "$comp\settings.ini")) 'settings.ini copied along'
$plog = Join-Path $prof "dr-online.log"
Check (-not (Test-Path $plog) -or ((Get-Content $plog -Raw) -match "log continues in .*logs")) "the log moved out of the profile (or says where it continues)"
Start-Sleep -Seconds 3
& $dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 3
Stop-Game
Check ((Get-Content $dlog -Raw) -match 'prelaunch: log_level=debug \(was normal\)') 'the change is in the log'

# ---- 3. Quit: the process ends, nothing written
Write-Host '3. window: quit'
$before = Get-Content $ini -Raw
$shot2 = Join-Path $work 'quit.bmp'
$env:DR_PRELAUNCH_SHOT = $shot2
$env:DR_PRELAUNCH_SHOT_ACTION = 'quit'
$env:DR_PRELAUNCH_SET = 'log_level=off;scaling=sharp'
$p0 = @(Get-Process dr -ErrorAction SilentlyContinue | ForEach-Object Id)
try { Start-Game } catch { Write-Host "  (start: $_)" }
Check (Wait-Until { Test-Path $shot2 }) 'quit run drew the window'
Check (Wait-Until { -not @(Get-Process dr -ErrorAction SilentlyContinue | Where-Object { $p0 -notcontains $_.Id }).Count } 10000) 'the game process ended by itself'
Check ((Get-Content $ini -Raw) -eq $before) 'settings.ini unchanged after Quit'
Reset-Env
& $dr stop | Out-Null

# ---- the picture: the three tabs side by side
$imgs = $bmps | ForEach-Object { [Drawing.Image]::FromFile($_) }
$gap = 16
$w = [int](($imgs | ForEach-Object Width | Measure-Object -Sum).Sum + $gap * ($imgs.Count - 1)); $h = [int](($imgs | ForEach-Object Height | Measure-Object -Maximum).Maximum)
$all = New-Object Drawing.Bitmap -ArgumentList $w, $h
$g = [Drawing.Graphics]::FromImage($all); $g.Clear([Drawing.Color]::FromArgb(40, 40, 40))
$x = 0; foreach ($i in $imgs) { $g.DrawImage($i, $x, 0, $i.Width, $i.Height); $x += $i.Width + $gap }
$g.Dispose(); foreach ($i in $imgs) { $i.Dispose() }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$all.Save($Out, [Drawing.Imaging.ImageFormat]::Png); $all.Dispose()
Write-Host "picture: $Out"
if ($fails) { Write-Host "$fails check(s) FAILED" -ForegroundColor Red; exit 1 }
Write-Host 'all checks passed'
