# End-to-end test of both self-updaters against a local fake GitHub (no internet, nothing published):
#   1. builds SDL.dll as a fake newer version (mod\VERSION + 0.0.1) and zips it like a release asset
#   2. serves a GitHub-style releases JSON and the zip on http://localhost:<port>/ (background job)
#   3. folder install: a copy of dist\DeathRally (without its no-update file) starts in test mode; its SDL.dll
#      must be replaced by the newer one (the old one renamed *.dronline-old)
#   4. one-file exe: a copy of dist\DeathRally.exe starts; it must rewrite itself to the newer version
# Everything runs in the background (dr.ps1: invisible desktop, no sound) in a scratch folder under dist\.
#   .\mod\test\update-test.ps1 [-Port 18765]
param([int]$Port = 18765)
$ErrorActionPreference = 'Stop'
$mod = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$repo = Split-Path -Parent $mod
$dr = Join-Path $mod 'test\dr.ps1'
$work = Join-Path $repo 'dist\update-test'
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$work\www", "$work\profile-folder", "$work\profile-single" | Out-Null

$cur = (Get-Content (Join-Path $mod 'VERSION') -Raw).Trim()
$p = $cur.Split('.'); $new = "$($p[0]).$($p[1]).$([int]$p[2] + 1)"
"current $cur, fake release $new"

# ---- 1. the newer SDL.dll and its zip
$cc = $null
foreach ($d in (Join-Path $mod 'tools\llvm-mingw'), $env:LLVM_MINGW, 'C:\Users\peter\Downloads\FIFA 98\mod\tools\llvm-mingw') {
    if ($d -and (Test-Path -LiteralPath "$d\bin\i686-w64-mingw32-clang.exe")) { $cc = Join-Path $d 'bin\i686-w64-mingw32-clang.exe'; break }
}
$src = @(Get-ChildItem (Join-Path $mod 'sdlwrap\*.c') | ForEach-Object FullName) + (Join-Path $mod 'common\updcore.c')
New-Item -ItemType Directory -Force "$work\pkg" | Out-Null
& $cc -O2 -shared -s -static "-DDR_VERSION_RAW=$new" "-I$(Join-Path $mod 'common')" -o "$work\pkg\SDL.dll" @src (Join-Path $mod 'sdlwrap\SDL.def') -lopengl32 -lwinhttp -lbcrypt
if ($LASTEXITCODE -ne 0) { throw 'build of the fake release failed' }
$zip = "$work\www\death-rally-online-$new.zip"
Compress-Archive "$work\pkg\SDL.dll" $zip
$sha = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
$base = "http://localhost:$Port"
$json = "[{`"tag_name`":`"v$new`",`"prerelease`":false,`"assets`":[{`"name`":`"death-rally-online-$new.zip`",`"digest`":`"sha256:$sha`",`"browser_download_url`":`"$base/death-rally-online-$new.zip`"}]}]"
Set-Content "$work\www\releases.json" $json -Encoding ASCII

# ---- 2. the server
$job = Start-Job -ArgumentList "$work\www", $Port -ScriptBlock {
    param($root, $port)
    $l = New-Object Net.HttpListener; $l.Prefixes.Add("http://localhost:$port/"); $l.Start()
    while ($l.IsListening) {
        $c = $l.GetContext()
        $f = Join-Path $root ($c.Request.Url.AbsolutePath.TrimStart('/'))
        if (Test-Path $f -PathType Leaf) { $b = [IO.File]::ReadAllBytes($f); $c.Response.ContentLength64 = $b.Length; $c.Response.OutputStream.Write($b, 0, $b.Length) }
        else { $c.Response.StatusCode = 404 }
        $c.Response.Close()
    }
}
Start-Sleep 2
$ok = $true
try {
    # ---- 3. folder install
    $game = "$work\game"
    Copy-Item -Recurse (Join-Path $repo 'dist\DeathRally') $game
    Remove-Item "$game\no-update"
    & $dr start -GameDir $game -ProfileDir "$work\profile-folder" -UpdateUrl "$base/releases.json" | Out-Null
    Start-Sleep 8
    & $dr stop | Out-Null
    $log = Get-Content "$work\profile-folder\dr-online.log" -Raw
    $marker = [IO.File]::ReadAllText("$game\SDL.dll", [Text.Encoding]::GetEncoding(28591)) -match "DRONLINE-VERSION=$([regex]::Escape($new))"
    $old = @(Get-ChildItem $game -Force -Filter 'SDL.dll.*.dronline-old')
    if ($marker -and $old.Count) { "PASS folder install: SDL.dll is $new, the old one kept as $($old[0].Name)" }
    else { $ok = $false; "FAIL folder install (marker $marker, old $($old.Count))"; $log }

    # ---- 4. the one-file exe
    $exe = "$work\single\DeathRally.exe"
    New-Item -ItemType Directory -Force (Split-Path $exe) | Out-Null
    Copy-Item (Join-Path $repo 'dist\DeathRally.exe') $exe
    & $dr start -Exe single -SingleExe $exe -ProfileDir "$work\profile-single" -UpdateUrl "$base/releases.json" | Out-Null
    Start-Sleep 6
    & $dr stop | Out-Null
    Start-Sleep 2
    $ulog = Get-Content "$work\profile-single\update\update.log" -Raw -ErrorAction SilentlyContinue
    $glog = Get-Content "$work\profile-single\dr-online.log" -Raw -ErrorAction SilentlyContinue
    if ($ulog -match "is now death-rally-online $([regex]::Escape($new))" -and $glog -match "Death Rally Online $([regex]::Escape($new))") {
        "PASS one-file exe: rewrote itself to $new and the game ran it"
    } else { $ok = $false; "FAIL one-file exe"; $ulog; $glog }
} finally {
    Stop-Job $job; Remove-Job $job -Force
}
if ($ok) { 'update test passed'; Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue } else { throw "update test failed (files in $work)" }
