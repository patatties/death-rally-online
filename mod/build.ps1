# Builds Death Rally Online:
#   mod\build\SDL.dll              our SDL wrapper (mod\sdlwrap)
#   mod\build\DeathRally-launcher.exe   the one-file launcher stub (mod\launcher)
#   dist\DeathRally\               a game folder with the mod installed (for tests), from Remedy's files
#   dist\death-rally-online-<version>.zip   the public mod release (our files only, no Remedy files)
#   dist\DeathRally.exe            the whole game in one exe (launcher + pak): PRIVATE, never published
#
#   .\mod\build.ps1 [-GameSource <folder with dr.exe>] [-Fresh]
# GameSource defaults to the Steam install of "Death Rally (Classic)" (app 358270). It is only read.
param(
    [string]$GameSource = 'C:\Program Files (x86)\Steam\steamapps\common\Death Rally\Death Rally',
    [switch]$Fresh,
    [switch]$NoExe
)
$ErrorActionPreference = 'Stop'
$mod = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent $mod
$build = Join-Path $mod 'build'
$dist = Join-Path $repo 'dist'
$game = Join-Path $dist 'DeathRally'
New-Item -ItemType Directory -Force $build, $dist | Out-Null
$version = (Get-Content (Join-Path $mod 'VERSION') -Raw).Trim()

# ---- toolchain: portable llvm-mingw (not in git)
$cc = $null
foreach ($d in (Join-Path $mod 'tools\llvm-mingw'), $env:LLVM_MINGW, 'C:\Users\peter\Downloads\FIFA 98\mod\tools\llvm-mingw') {
    if ($d -and (Test-Path -LiteralPath "$d\bin\i686-w64-mingw32-clang.exe")) { $cc = Join-Path $d 'bin\i686-w64-mingw32-clang.exe'; break }
}
if (-not $cc) { throw 'llvm-mingw not found: unpack an llvm-mingw ucrt-x86_64 release to mod\tools\llvm-mingw or set LLVM_MINGW' }
$windres = Join-Path (Split-Path $cc) 'i686-w64-mingw32-windres.exe'

function Invoke-CC([string]$what, [string[]]$ccArgs) {
    $ErrorActionPreference = 'Continue'   # warnings go to stderr
    & $cc @ccArgs 2>&1 | ForEach-Object { Write-Host "$_" }
    $ok = $LASTEXITCODE -eq 0
    $ErrorActionPreference = 'Stop'
    if (-not $ok) { throw "$what build failed" }
}
$cflags = '-O2', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-missing-field-initializers', '-static', '-s', "-DDR_VERSION_RAW=$version"

# ---- 1. SDL.dll (our wrapper; Remedy's SDL.dll becomes SDL_remedy.dll)
$sdl = Join-Path $build 'SDL.dll'
$src = @(Get-ChildItem (Join-Path $mod 'sdlwrap\*.c') | ForEach-Object FullName) + (Join-Path $mod 'common\updcore.c')
Invoke-CC 'SDL.dll' ($cflags + @('-shared', "-I$(Join-Path $mod 'common')", '-o', $sdl) + $src + @((Join-Path $mod 'sdlwrap\SDL.def'), '-lopengl32', '-lwinhttp', '-lbcrypt', '-lshell32', '-lws2_32', '-lwinmm'))
Write-Host "built SDL.dll $version"

# ---- 2. the one-file launcher stub
$ico = Join-Path $build 'launcher.ico'
Copy-Item (Join-Path $GameSource 'DR.ICO') $ico -Force -ErrorAction SilentlyContinue
$rc = Join-Path $build 'launcher.rc'
if (Test-Path $ico) { Set-Content $rc '1 ICON "launcher.ico"' -Encoding ASCII } else { Set-Content $rc '' -Encoding ASCII }
$res = Join-Path $build 'launcher-res.o'
Push-Location $build
& $windres $rc -O coff -o $res
Pop-Location
if ($LASTEXITCODE -ne 0) { throw 'windres failed' }
$stub = Join-Path $build 'DeathRally-launcher.exe'
Invoke-CC 'launcher' ($cflags + @('-mwindows', "-I$(Join-Path $mod 'common')", '-o', $stub, (Join-Path $mod 'launcher\launcher.c'), (Join-Path $mod 'common\updcore.c'), $res, '-lshell32', '-lwinhttp', '-lbcrypt'))
Write-Host 'built DeathRally-launcher.exe'

# ---- 3. the test game folder: Remedy's files + our SDL.dll
$remedy = 'dr.exe', 'SDL.dll', 'fmod.dll', 'msvcr71.dll', 'DR.ICO', 'license.txt', 'rmd.bmp', 'end.bmp', 'ENDANI.haf', 'ENDANI0.HAF',
          'SANIM.haf', 'ENGINE.BPA', 'IBFILES.BPA', 'MENU.BPA', 'MUSICS.BPA', 'TR0.BPA', 'TR1.BPA', 'TR2.BPA', 'TR3.BPA', 'TR4.BPA',
          'TR5.BPA', 'TR6.BPA', 'TR7.BPA', 'TR8.BPA', 'TR9.BPA'
if ($Fresh -or -not (Test-Path (Join-Path $game 'dr.exe'))) {
    if (-not (Test-Path (Join-Path $GameSource 'dr.exe'))) { throw "No dr.exe in $GameSource (install Death Rally (Classic) from Steam, it is free)" }
    Remove-Item -Recurse -Force $game -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $game | Out-Null
    foreach ($f in $remedy) { Copy-Item (Join-Path $GameSource $f) (Join-Path $game $f) }
    Move-Item (Join-Path $game 'SDL.dll') (Join-Path $game 'SDL_remedy.dll')
    Write-Host "game files copied to $game"
}
try { Copy-Item $sdl (Join-Path $game 'SDL.dll') -Force -ErrorAction Stop } catch { Write-Warning "$game\SDL.dll in use (game running?), not updated" }
# Valve's steam_api.dll (Steamworks SDK redistributable, 32-bit): Steam multiplayer, loaded only when chosen
$steamdll = Join-Path $mod 'steam\steam_api.dll'
try { Copy-Item $steamdll (Join-Path $game 'steam_api.dll') -Force -ErrorAction Stop } catch { Write-Warning "$game\steam_api.dll in use, not updated" }
$nu = Join-Path $game 'no-update'
if (-not (Test-Path $nu)) { Set-Content $nu 'Built from source: no self-update from GitHub releases (delete this file to allow it).' -Encoding ASCII }

# ---- 4. the public mod zip: our files only
$pkg = Join-Path $build 'package'
Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $pkg | Out-Null
Copy-Item $sdl, $steamdll $pkg
Copy-Item (Join-Path $mod 'package\*') $pkg
Copy-Item (Join-Path $repo 'LICENSE'), (Join-Path $repo 'THIRD-PARTY-NOTICES.md') $pkg
$zip = Join-Path $dist "death-rally-online-$version.zip"
Remove-Item $zip -ErrorAction SilentlyContinue
Compress-Archive -Path (Join-Path $pkg '*') -DestinationPath $zip
Write-Host "mod zip: $zip"

# ---- 5. the one-file game (private)
if (-not $NoExe) {
    & (Join-Path $mod 'tools\pack.ps1') -Stub $stub -GameDir $game -Out (Join-Path $dist 'DeathRally.exe')
}
