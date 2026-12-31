# Multiplayer test: 2 (or up to 4) background instances on loopback play a scripted netgame end to end:
# lobby -> host sets up a game -> the others find it and join -> shop -> race -> results, for every race of the
# netgame, then back to the network page. Background only (invisible desktop, no sound).
# LAN (default): the instances bind 127.0.0.1 only (DR_LAN_LOOPBACK=1: no firewall prompt) on their own port
# range and find the game by broadcast.
# -Steam: the "Steam Game" path through a fake Steam (DR_FAKE_STEAM, mod/sdlwrap/steam.c): one PC cannot run two
# Steam accounts, so Steam IDs are loopback ports, the host's lobby is a file and the joiners pick it in the
# lobby browser (-Invite: they accept a fake invite instead, from the network page). -Lag/-Jitter (ms) and
# -Loss (%) make the fake relay late, uneven and lossy, as the internet is.
# All: fixed tracks (DR_LAN_TRACKS), each race finished by a test-only hook (DR_LAN_TEST_FINISH, test mode only:
# every car is put on the last checkpoint of its last lap a few seconds after GO, slot 0 first).
# Desync check: every machine logs each finish ("net: finish <player> ...") and the standings ("net: sync racers"
# before every race, "net: final racers" at the end); these must be the same on all machines.
# -Drop: the last player's game is killed during the first race; the others must report the lost connection
# (dr.exe's own "connection lost" in the race) and get back to the network page, without hanging.
# -Party: as in a party of TwoFly: every joiner only has an address on his own PC that leads to the host (party-tunnel.py, which gives
# each of them an address 127.90.0.<n> of his own at the host), hears no broadcast, and cannot reach the other joiners.
# -Chat: verify guest and host F1 lines, no duplicate, and starting while a guest edits (automatic for 2-3 in -Party).
# Needs .\mod\build.ps1 first.
#   .\mod\test\lan2.ps1 [-Players 2..4] [-Races 1..9] [-Drop] [-Party] [-Chat] [-Steam [-Invite] [-Lag ms] [-Jitter ms] [-Loss %]] [-Shots folder] [-Keep]
param([ValidateRange(2, 4)][int]$Players = 2, [ValidateRange(1, 9)][int]$Races = 2, [switch]$Drop, [string]$Shots, [switch]$Keep,
      [switch]$Party, [switch]$Chat, [switch]$Steam, [switch]$Invite, [int]$Lag = 0, [int]$Jitter = 0, [int]$Loss = 0)
$ErrorActionPreference = 'Stop'
if ($Party -and $Players -lt 4) { $Chat = $true }
if ($Chat -and $Players -eq 4) { throw 'Use 2 or 3 for -Chat: a full room starts automatically.' }
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$dr = Join-Path $repo 'mod\test\dr.ps1'
$names = 'host', 'two', 'three', 'four'
$profiles = 1..$Players | ForEach-Object { Join-Path $repo "dist\test-lan$_" }
$live = $Players                                                    # players still in the game (-Drop)
$env:DR_LAN_LOOPBACK = '1'; $env:DR_LAN_PORT = '20700'; $env:DR_LAN_TRACKS = '0,1,2,3,4,5,6,7,8'; $env:DR_LAN_TEST_FINISH = $(if ($Drop) { '40' } else { '6' })
$lobbies = Join-Path $env:TEMP 'dr-test-steam-lobbies'           # the fake Steam's lobby files (outside OneDrive)
if ($Steam) {
    Remove-Item -Recurse -Force $lobbies -ErrorAction SilentlyContinue; New-Item -ItemType Directory -Force $lobbies | Out-Null
    $env:DR_FAKE_STEAM = $lobbies; $env:DR_FAKE_LAG = "$Lag"; $env:DR_FAKE_JITTER = "$Jitter"; $env:DR_FAKE_LOSS = "$Loss"
}
$kind = $(if ($Steam) { 'Steam' } else { 'LAN' })

function Log([int]$i) { $f = Join-Path $profiles[$i] 'dr-online.log'; if (Test-Path $f) { Get-Content $f } else { @() } }
function Wait-Log([int]$i, [string]$re, [int]$count = 1, [int]$sec = 60) {
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt $sec) {
        if (@(Log $i | Select-String $re).Count -ge $count) { return }
        if (Log $i | Select-String 'CRASH') { throw "$($names[$i]): crashed" }
        Start-Sleep -Milliseconds 500
    }
    throw "$($names[$i]): no '$re' (x$count) within $sec s"
}
function Keys([int]$i, [string]$k) {
    # the game takes a new key file only when the previous keys are done: wait for that, so none are lost
    $f = Join-Path $repo "dist\test\dr-test-$($ids[$i]).keys"
    for ($w = 0; $w -lt 100 -and (Test-Path $f); $w++) { Start-Sleep -Milliseconds 100 }
    & $dr keys -Id $ids[$i] -Keys $k | Out-Null
}
function Shot([string]$tag) {
    if (-not $Shots) { return }
    New-Item -ItemType Directory -Force $Shots | Out-Null
    for ($i = 0; $i -lt $live; $i++) { try { & $dr shot -Id $ids[$i] -Out (Join-Path $Shots "$tag-$($names[$i]).png") | Out-Null } catch {} }
}
function Step([string]$s) { "{0:HH:mm:ss} {1}" -f (Get-Date), $s }

$owned = @()
$ids = @()
$ok = $true
$tunnel = $null
if ($Party -and !$env:DR_TEST_EXTERNAL_TUNNEL) {
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.FileName = if ($env:DR_TEST_PYTHON) { $env:DR_TEST_PYTHON } else { 'python.exe' }
    $start.Arguments = "`"$repo\mod\test\party-tunnel.py`" 20700 20800 $($Players - 1)"
    $tunnel = [System.Diagnostics.Process]::Start($start)
    if ($tunnel.WaitForExit(350)) { throw 'party tunnel exited before the game started' }
}
try {
    foreach ($p in $profiles) {
        New-Item -ItemType Directory -Force $p | Out-Null
        Remove-Item (Join-Path $p 'dr-online.log') -ErrorAction SilentlyContinue
        $i = $ids.Count
        if ($Steam) { $env:DR_FAKE_STEAM_NAME = "Fake-$($names[$i])"; $env:DR_FAKE_JOIN_REQUEST = $(if ($Invite -and $i -gt 0) { '1' } else { '0' }) }
        $more = ''
        if ($Party) {
            $env:DR_LAN_PORT = "$(20700 + 10 * $i)"                   # a joiner looks on other ports than the host: he does not hear him
            $more = $(if ($i) { "+connect 127.0.0.1:$(20800 + $i) -name $($names[$i])" } else { "-host lan -name host -races $Races" })
        }
        if (Get-Process dr,DeathRally,iw3mp,iw3sp,hl,hl2,CoD2MP_s,TwoFly,swat4,ut2004,generals,flatout2,gta2 -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $ids }) { throw 'another game is running' }
        $line = & $dr start -ProfileDir $p -GameArgs $more
        if ($line -notmatch 'pid (\d+)') { throw "start failed: $line" }
        $ids += [int]$Matches[1]
        $proc = Get-Process -Id $ids[-1]
        $null = $proc.Handle
        $owned += $proc
    }
    if (-not $Party) {
    Start-Sleep 3
    for ($k = 0; $k -lt 5; $k++) { for ($i = 0; $i -lt $live; $i++) { Keys $i 'esc' }; Start-Sleep 3 }
    Step "main menu -> Multiplayer Race -> $kind Game -> driver licence"
    for ($i = 0; $i -lt $live; $i++) { Keys $i 'up up up up enter' }; Start-Sleep 3
    for ($i = 0; $i -lt $live; $i++) { Keys $i $(if ($Steam) { 'down enter' } else { 'enter' }) }; Start-Sleep 3
    for ($i = 0; $i -lt $live; $i++) { Keys $i ((($names[$i]).ToCharArray() -join ' ') + ' enter') }
    for ($i = 0; $i -lt $live; $i++) { Wait-Log $i "lan: connected to the $kind lobby" }
    Step "host sets up $Races race(s)"
    Keys 0 'enter'; Start-Sleep 2                                    # Initialize A New Game -> game settings
    $n = ($Races - 3 + 9) % 9                                        # Races starts at 3 and cycles 1..9
    if ($n) { Keys 0 ((1..$n | ForEach-Object { 'enter' }) -join ' ') }
    Keys 0 'down down down enter'                                    # Initialize Game -> waiting room
    Wait-Log 0 'net: hosting'
    Step 'the others join'
    for ($i = 1; $i -lt $live; $i++) { Keys $i 'down enter' }      # Join An Existing Game -> game list
    Start-Sleep 3
    Shot 'join-list'
    for ($i = 1; $i -lt $live; $i++) { Keys $i 'enter' }
    }
    Wait-Log 0 "lan: waiting room: $Players player"
    if ($Chat) {
        # Enter sends, F1 closes the original editor. Check the actual lines used by drawChat,
        # not just injected keys or receipt of an unrelated lobby datagram.
        Start-Sleep 2
        Keys 1 'f1 p i n g enter f1'
        for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'test: chat Two ping count=1' 1 10 }
        Keys 0 'f1 p o n g enter f1'
        for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'test: chat Host pong count=1' 1 10 }
        for ($i = 0; $i -lt $live; $i++) {
            if (Log $i | Select-String 'test: chat .* count=(?!1$)|netgame started') { throw 'duplicate chat or chat Enter started the race' }
        }
    }
    Shot 'waiting-room'
    if ($Chat) {
        Keys 1 'f1'   # deliberately still editing when the host starts
        Wait-Log 1 'test: guest chat open' 2 5
    }
    Keys 0 'enter'                                                   # start
    for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'lan: netgame started' }
    for ($r = 1; $r -le $Races; $r++) {
        Step "race $r`: shop -> underground market -> race"
        Start-Sleep 4
        if ($r -eq 1) { Shot 'shop' }
        # shop: Continue, underground market: Continue (and whatever screen is in between): Enter until the
        # machine reaches the pre-race address exchange (the 10-byte barrier)
        for ($k = 0; $k -lt 12; $k++) {
            $todo = @(0..($live - 1) | Where-Object { @(Log $_ | Select-String 'barrier \d+ \(phase 1, 10 bytes\)').Count -lt $r })
            if (-not $todo.Count) { break }
            foreach ($i in $todo) { Keys $i 'enter' }
            Start-Sleep 3
        }
        if ($Drop) {
            for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'net: race cars' 1 30 }
            $last = $live - 1
            Step "race 1: killing $($names[$last])'s game"
            $owned[$last].Kill()
            $live = $last                                  # the others go on
            for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'connection lost' 1 30 }
            Start-Sleep 4
            Shot 'drop-race'
            for ($k = 0; $k -lt 6; $k++) {                           # "connection lost": Enter, the results: any key
                $todo = @(0..($live - 1) | Where-Object { -not (Log $_ | Select-String 'netgame session ended') })
                if (-not $todo.Count) { break }
                foreach ($i in $todo) { Keys $i 'enter' }
                Start-Sleep 4
            }
            for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'netgame session ended' 1 20 }
            Start-Sleep 3
            Shot 'drop-end'
            break
        }
        for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'net: finish .*, ours\)' $r 90 }
        Shot "race$r"
        Step "race $r`: finished, results"
        for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'net: finish ' ($live * $r) 60 }
        Start-Sleep 8
        for ($i = 0; $i -lt $live; $i++) { Keys $i 'enter' }                    # "race over": Enter
        Start-Sleep 5
        Shot "results$r"
        for ($i = 0; $i -lt $live; $i++) { Keys $i 'enter' }                    # ranking: any key
    }
    Step 'netgame over: final standings'
    if (-not $Drop) { for ($i = 0; $i -lt $live; $i++) { Wait-Log $i 'net: final racers' 1 30 } }
    Start-Sleep 3
    Shot 'end'
} catch { $ok = $false; "FAIL: $_" } finally {
    Step 'logs'
    $ref = $null
    for ($i = 0; $i -lt $live; $i++) {
        $l = Log $i
        $fin = @($l | Select-String 'net: finish (\S+) \(car' | ForEach-Object { $_.Matches[0].Groups[1].Value })
        $syn = @($l | Select-String 'net: (sync|final) racers (.*)' | ForEach-Object { $_.Matches[0].Groups[2].Value })
        $lost = @($l | Select-String 'connection lost|went silent|not every player').Count
        $sig = "finish order $($fin -join ' ') | standings $($syn[-1])"
        "{0,-6} {1}{2}" -f $names[$i], $sig, $(if ($lost) { " | $lost lost connection line(s)" } else { '' })
        if ($null -eq $ref) { $ref = $sig } elseif ($sig -ne $ref) { $ok = $false; "  ^ DESYNC: differs from $($names[0])" }
        if ([bool]$lost -ne [bool]$Drop) { $ok = $false; $(if ($Drop) { "  ^ the lost player was not reported" } else { "  ^ lost connection" }) }
        if ($l | Select-String 'CRASH') { $ok = $false; "  ^ CRASH" }
    }
    if (-not $Keep) { foreach ($proc in $owned) { if (-not $proc.HasExited) { $proc.Kill(); $null = $proc.WaitForExit(3000) } } }
    if ($tunnel -and -not $tunnel.HasExited) { $tunnel.Kill(); $null = $tunnel.WaitForExit(3000) }
    'DR_LAN_LOOPBACK', 'DR_LAN_PORT', 'DR_LAN_TRACKS', 'DR_LAN_TEST_FINISH', 'DR_FAKE_STEAM', 'DR_FAKE_LAG', 'DR_FAKE_JITTER', 'DR_FAKE_LOSS', 'DR_FAKE_STEAM_NAME', 'DR_FAKE_JOIN_REQUEST' | ForEach-Object { Remove-Item "env:$_" -ErrorAction SilentlyContinue }
}
if (-not $ok) { throw 'FAIL' }
elseif ($Drop) { "PASS: the dropped player was reported on $live machine(s), all back on the network page" }
else { "PASS: $Players players, $Races race(s) over $kind$(if ($Party) { ' through a party tunnel' })$(if ($Steam) { " (fake, lag $Lag ms, jitter $Jitter ms, loss $Loss%$(if ($Invite) { ', joined by invite' }))" }), same finishes and standings on every machine" }
