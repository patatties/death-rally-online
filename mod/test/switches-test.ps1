# Test of the command line switches for launchers (TwoFly; README "Command line"), all in the background
# (dr.ps1: invisible desktop, no sound, keys only inside the process), LAN on loopback only (no firewall prompt):
#   0. a name dialog saves name, face and colour; -host without -name uses them
#   1. -host lan with -name -races -money -weapons -tracks -password: straight into the waiting room
#   2. +connect 127.0.0.1:<port> with a wrong -password: refused, back on the network page (reason in the log)
#   3. +connect with the right -password: in the host's waiting room; the host starts: both run the netgame with
#      the host's settings; the password is in no log
#   4. +connect to an address where nobody hosts: "no answer", back on the network page (reason in the log)
#   5. -host steam -who friends and +connect_lobby <id> through the fake Steam (DR_FAKE_STEAM: one PC has one
#      Steam account; the real Steam path cannot be tested here); a wrong lobby id falls back with the reason
#   6. bad values are logged and ignored
# Needs .\mod\build.ps1 first.   .\mod\test\switches-test.ps1 [-Shots folder] [-Keep]
param([string]$Shots, [switch]$Keep)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$dr = Join-Path $repo 'mod\test\dr.ps1'
$port = 20720
$env:DR_LAN_LOOPBACK = '1'; $env:DR_LAN_PORT = "$port"
Remove-Item env:DR_LAN_TRACKS, env:DR_FAKE_STEAM, env:DR_FAKE_JOIN_REQUEST -ErrorAction SilentlyContinue
$lobbies = Join-Path $env:TEMP 'dr-test-switch-lobbies'           # the fake Steam's lobby files (outside OneDrive)
$secret = 'Sw0rdf1sh-' + (Get-Random -Maximum 99999)
$ok = $true
$started = @{}

function Prof([string]$n, [switch]$KeepSettings) {
    $p = Join-Path $repo "dist\test-sw-$n"; New-Item -ItemType Directory -Force $p | Out-Null
    Remove-Item "$p\dr-online.log" -ErrorAction SilentlyContinue
    if (-not $KeepSettings) { Remove-Item "$p\settings.ini" -ErrorAction SilentlyContinue }
    $p
}
function Start-Game([string]$n, [string]$gameArgs, [switch]$KeepSettings) {
    $line = & $dr start -ProfileDir (Prof $n -KeepSettings:$KeepSettings) -GameArgs $gameArgs
    if ($line -notmatch 'pid (\d+)') { throw "start $n failed: $line" }
    $started[$n] = [int]$Matches[1]
}
function Stop-Game([string]$n) {
    $id = $started[$n]
    if ($id -and (Test-Path (Join-Path $repo "dist\test\dr-test-$id.run"))) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    $started.Remove($n)
}
function Log([string]$n) { $f = Join-Path $repo "dist\test-sw-$n\dr-online.log"; if (Test-Path $f) { Get-Content $f } else { @() } }
function Wait-Log([string]$n, [string]$re, [int]$sec = 60) {
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt $sec) {
        if (Log $n | Select-String $re) { return }
        if (Log $n | Select-String 'CRASH') { throw "$n crashed" }
        Start-Sleep -Milliseconds 500
    }
    throw "$n`: no '$re' within $sec s"
}
function Check([bool]$c, [string]$what) { if ($c) { "PASS $what" } else { $script:ok = $false; "FAIL $what" } }
function Shot([string]$n, [string]$tag) {
    if (-not $Shots) { return }
    New-Item -ItemType Directory -Force $Shots | Out-Null
    try { & $dr shot -Id $started[$n] -Out (Join-Path $Shots "$tag.png") | Out-Null } catch { "  (no picture ${tag}: $_)" }
}
function Step([string]$s) { "{0:HH:mm:ss} {1}" -f (Get-Date), $s }

try {
    Step '0. the multiplayer name dialog saves the driver; -host without -name uses it'
    Start-Game face ''
    Start-Sleep 4
    for ($k = 0; $k -lt 5; $k++) { & $dr keys -Id $started['face'] -Keys 'esc' | Out-Null; Start-Sleep 2 }
    & $dr keys -Id $started['face'] -Keys 'up up up up enter' | Out-Null; Start-Sleep 3     # Multiplayer Race
    & $dr keys -Id $started['face'] -Keys 'enter' | Out-Null; Start-Sleep 3                 # LAN Game: name dialog
    & $dr keys -Id $started['face'] -Keys 'right right right down down f a c e enter' | Out-Null   # face, colour, name
    Wait-Log face "lan: connected to the LAN lobby as 'Face'" 30
    Stop-Game face
    $ini = Get-Content (Join-Path $repo 'dist\test-sw-face\settings.ini')
    Check (($ini -contains 'mp_name=Face') -and ($ini -contains 'mp_face=2') -and [bool]($ini -match '^mp_colour=[1-9]')) 'the name dialog saved mp_name, mp_face, mp_colour'
    Start-Game face '-host lan' -KeepSettings
    Wait-Log face 'lan: waiting room: 1 player' 90
    Check ([bool](Log face | Select-String "lan: driver 'Face' from the last game \(face 2, colour [1-9]")) '-host without -name: the last driver (name, face, colour), no name dialog'
    Shot face 'host-last-driver'
    Stop-Game face

    Step '1. -host lan (password, 2 races, $5000, weapons off, tracks 3,7)'
    Start-Game host "-host lan -name Hosty -races 2 -money 5000 -weapons off -tracks 3,7 -password $secret -races 12"
    Wait-Log host 'lan: waiting room: 1 player' 90
    Shot host 'host-waiting-room'
    $h = Log host
    Check ([bool]($h | Select-String 'prelaunch: skipped \(command line\)')) 'host: the settings window is skipped'
    Check ([bool]($h | Select-String 'lan: command line host: Multiplayer Race')) 'host: the main menu chose Multiplayer Race by itself'
    Check ([bool]($h | Select-String "lan: driver 'Hosty' from the command line")) 'host: -name, no name dialog'
    Check ([bool]($h | Select-String 'lan: -host lan: 2 race\(s\), \$5000, weapons off, tracks given, password set')) 'host: -races -money -weapons -tracks -password applied'
    Check ([bool]($h | Select-String 'args: -races 12 ignored \(1-9\)')) 'a bad value (-races 12) is logged and ignored'

    Step '2. +connect with a wrong password'
    Start-Game wrong "+connect 127.0.0.1:$port -name Wrongo -password nope"
    Wait-Log wrong 'lan: \+connect 127\.0\.0\.1:\d+: not joined; the network page instead' 90
    $w = Log wrong
    Check ([bool]($w | Select-String 'Wrong password')) 'wrong -password: refused, reason in the log, back to the network page'
    Check ([bool](Log host | Select-String 'Wrongo \(\w+\) refused: wrong password')) 'host: the refused joiner is logged'
    Wait-Log wrong 'lan: Multiplayer Race -> network page|network page' 30
    Stop-Game wrong

    Step '3. +connect with the right password; the host starts'
    Start-Game join "+connect 127.0.0.1:$port -name Joiny -password $secret"
    Wait-Log host 'lan: waiting room: 2 player' 90
    Check $true 'joiner: +connect reached the host''s waiting room (unicast, no list)'
    Start-Sleep 2
    Shot join 'join-waiting-room'
    & $dr keys -Id $started['host'] -Keys 'enter' | Out-Null
    Wait-Log host 'lan: netgame started' 30
    Wait-Log join 'lan: netgame started' 30
    $re = 'netgame started: 2 players, slot \d, 2 races, \$5000, weapons off, tracks 3 7 '
    Check ([bool](Log host | Select-String $re) -and [bool](Log join | Select-String $re)) 'both run the netgame with the host''s settings (2 races, $5000, weapons off, tracks 3 7)'
    Start-Sleep 3
    Shot join 'join-shop'

    Step '4. +connect where nobody hosts'
    Start-Game lone "+connect 127.0.0.1:$($port + 7) -name Lonely"
    Wait-Log lone 'not joined; the network page instead' 90
    Check ([bool](Log lone | Select-String 'No answer from the host')) 'unreachable +connect: "No answer from the host", back to the network page'
    Stop-Game lone; Stop-Game host; Stop-Game join

    Step '5. -host steam -who friends, +connect_lobby (fake Steam)'
    Remove-Item -Recurse -Force $lobbies -ErrorAction SilentlyContinue; New-Item -ItemType Directory -Force $lobbies | Out-Null
    $env:DR_FAKE_STEAM = $lobbies
    $env:DR_FAKE_STEAM_NAME = 'Fake-host'
    Start-Game shost '-host steam -name Steamy -who friends -races 1'
    Wait-Log shost 'lan: waiting room: 1 player' 90
    Check ([bool](Log shost | Select-String 'lan: -host steam: 1 race\(s\).*friends only')) 'steam host: -who friends applied'
    $file = @(Get-ChildItem $lobbies -Filter 'lobby-*.txt')
    if (-not $file.Count) { throw 'no fake lobby file' }
    $lobby = [Convert]::ToUInt64(($file[0].BaseName -replace '^lobby-', ''), 16)
    Check ((Get-Content $file[0].FullName) -contains 'who=1') 'steam host: the lobby is friends-only (not in the lobby browser)'
    $env:DR_FAKE_STEAM_NAME = 'Fake-join'
    Start-Game sjoin "+connect_lobby $lobby -name Lobbyist"
    Wait-Log shost 'lan: waiting room: 2 player' 90
    Check ([bool](Log sjoin | Select-String '\+connect_lobby: lobby found')) '+connect_lobby: the lobby''s host was found and joined (waiting room: 2 players)'
    Shot sjoin 'steam-join-waiting-room'
    $env:DR_FAKE_STEAM_NAME = 'Fake-bad'
    Start-Game sbad "+connect_lobby 12345 -name Nobody"
    Wait-Log sbad '\+connect_lobby 12345: .*; the network page instead' 60
    Check $true '+connect_lobby with a wrong id: back to the network page, reason in the log'
} catch { $ok = $false; "FAIL: $_" } finally {
    Step 'logs'
    foreach ($n in 'face', 'host', 'wrong', 'join', 'lone', 'shost', 'sjoin', 'sbad') {
        $l = Log $n
        if ($l | Select-String -SimpleMatch $secret) { $ok = $false; "FAIL the password is in the log of $n" }
        if ($l | Select-String 'CRASH') { $ok = $false; "FAIL $n crashed" }
    }
    if (-not $Keep) { foreach ($n in @($started.Keys)) { Stop-Game $n } }
    'DR_LAN_LOOPBACK', 'DR_LAN_PORT', 'DR_FAKE_STEAM', 'DR_FAKE_STEAM_NAME' | ForEach-Object { Remove-Item "env:$_" -ErrorAction SilentlyContinue }
}
if ($ok) { 'PASS: command line switches' } else { 'FAIL' }
