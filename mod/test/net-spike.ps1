# Multiplayer spike test (branch spike/net, docs/netcode.md): two background instances with DR_NETSPIKE=1 open
# "Multiplayer Race" -> "Network Connection" and exchange chat lines written and parsed by dr.exe's own message
# code over our UDP transport. Background only (invisible desktop, no sound). Needs .\mod\build.ps1 first.
#   .\mod\test\net-spike.ps1 [-Shots folder]
param([string]$Shots)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$dr = Join-Path $repo 'mod\test\dr.ps1'
$profiles = (Join-Path $repo 'dist\test-profile'), (Join-Path $repo 'dist\test-profile2')
$env:DR_NETSPIKE = '1'
$ids = @()
try {
    foreach ($p in $profiles) {
        $line = & $dr start -ProfileDir $p
        if ($line -notmatch 'pid (\d+)') { throw "start failed: $line" }
        $ids += [int]$Matches[1]
    }
    Start-Sleep 3
    for ($i = 0; $i -lt 5; $i++) { foreach ($id in $ids) { & $dr keys -Id $id -Keys 'esc' | Out-Null }; Start-Sleep 3 }
    # main menu (cursor on Exit To OS after the escapes) -> Multiplayer Race -> network page
    foreach ($id in $ids) { & $dr keys -Id $id -Keys 'up up up up enter' | Out-Null }
    Start-Sleep 4
    foreach ($id in $ids) { & $dr keys -Id $id -Keys 'enter' | Out-Null }   # Network Connection: 8 s hello test
    Start-Sleep 6
    if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; foreach ($id in $ids) { & $dr shot -Id $id -Out (Join-Path $Shots "net-$id.png") | Out-Null } }
    Start-Sleep 5
    $ok = $true
    foreach ($p in $profiles) {
        $done = Select-String -Path (Join-Path $p 'dr-online.log') -Pattern 'net: hello test done: .*received (\d+)' | Select-Object -Last 1
        $crash = Select-String -Path (Join-Path $p 'dr-online.log') -Pattern 'CRASH'
        "{0}: {1}{2}" -f (Split-Path -Leaf $p), $(if ($done) { $done.Line.Substring(13) } else { 'no hello test result' }), $(if ($crash) { ' CRASH' } else { '' })
        if (-not $done -or [int]$done.Matches[0].Groups[1].Value -lt 1 -or $crash) { $ok = $false }
    }
    if ($ok) { 'PASS: both instances received chat lines through dr.exe''s own message code' } else { 'FAIL' }
} finally {
    & $dr stop | Out-Null
    Remove-Item env:DR_NETSPIKE -ErrorAction SilentlyContinue
}
