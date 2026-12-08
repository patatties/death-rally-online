# Upscaler test (background, like dr.ps1): starts the game at a virtual monitor size, draws the same game frame
# in several scaling modes (dr.ps1 compare: the intro, a palette fade, the main menu and a real race), lets the
# race run and reads the scaler's perf lines (GPU time of our pass, time between presents) from the log.
#
#   mod\test\upscale-test.ps1 [-Size 3440x1440] [-Modes 'sharp hq'] [-Gpu default|igpu|dgpu] [-Out dir]
#                             [-RaceSeconds 25] [-Compose]
# -Gpu igpu/dgpu: NVIDIA Optimus laptops only (SHIM_MCCOMPAT for the game process): run on the integrated GPU
#     (a modest one) or the NVIDIA one.
# -Compose: also side-by-side pictures <Out>\compare-race.png / compare-menu.png (first mode left, last right,
#     with 1:1 details below). They show Remedy's artwork: keep them out of the repo.
param(
    [string]$Size = '3440x1440',
    [string]$Modes = 'sharp hq',
    [string]$Scaling = 'hq',                # the game's own setting (whose perf lines are logged)
    [string]$Extra = '',                   # more settings.ini lines, e.g. 'perf_repeat=20' (GPU benchmark: the pass drawn 20x)
    [ValidateSet('default', 'igpu', 'dgpu')][string]$Gpu = 'default',
    [string]$Out,
    [int]$RaceSeconds = 25,
    [switch]$Compose,
    [double[]]$RaceDetail = @(0.6, 0.45),   # -Compose: where the enlarged detail is (fractions of the picture)
    [double[]]$MenuDetail = @(0.45, 0.3)
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent (Split-Path -Parent $here)
$dr = Join-Path $here 'dr.ps1'
if (-not $Out) { $Out = Join-Path $repo "dist\test\upscale-$Size-$Gpu" }
New-Item -ItemType Directory -Force $Out | Out-Null
$log = Join-Path $repo 'dist\test-profile\dr-online.log'

function Invoke-Dr { & powershell -NoProfile -ExecutionPolicy Bypass -File $dr @args }
function Wait-S([double]$s) { Start-Sleep -Milliseconds ([int]($s * 1000)) }
function Compare-Now([string]$name) { Invoke-Dr compare -Out (Join-Path $Out $name) -Modes $Modes | Out-Null; "  $name" }

switch ($Gpu) {
    'igpu' { $env:SHIM_MCCOMPAT = '0x800000000' }
    'dgpu' { $env:SHIM_MCCOMPAT = '0x800000001' }
    default { Remove-Item env:SHIM_MCCOMPAT -ErrorAction SilentlyContinue }
}
Invoke-Dr stop | Out-Null
# the log starts anew with every game start
Invoke-Dr start -Size $Size -Settings "scaling=$Scaling;$Extra" | Out-Null
"pictures in $Out"
Wait-S 3;   Compare-Now 'intro'
Invoke-Dr keys -Keys 'esc' | Out-Null
Wait-S 1.5; Compare-Now 'logo'                       # the next logo (often mid palette fade)
Wait-S 1.5
Invoke-Dr keys -Keys 'esc' | Out-Null
Wait-S 8;   Compare-Now 'menu'
# Start Racing > Start a new game > nickname > weapons yes > difficulty > welcome > sign up for the easy race;
# then Enter until the race runs (a sponsor offer may come up first: Enter says yes)
foreach ($k in 'enter', 'enter', 't e s t enter', 'enter', 'enter', 'enter', 'enter') {
    Invoke-Dr keys -Keys $k | Out-Null; Wait-S 3
}
function Get-LastFrame { $l = @(Select-String -Path $log -Pattern 'scale: (\d+)x\d+ frame ->')[-1]; if ($l) { $l.Matches[0].Groups[1].Value } }
for ($i = 0; $i -lt 6 -and (Get-LastFrame) -ne '320'; $i++) { Invoke-Dr keys -Keys 'enter' | Out-Null; Wait-S 4 }
if ((Get-LastFrame) -ne '320') { Invoke-Dr stop | Out-Null; throw 'the race did not start' }
Wait-S 2;   Compare-Now 'race-info'                   # the race's info box over the dimmed track
Invoke-Dr keys -Keys 'enter' | Out-Null       # start the race (nobody steers the player's car)
Wait-S 2;   Compare-Now 'race-start'
Wait-S 6;   Compare-Now 'race'
Wait-S ([Math]::Max(0, $RaceSeconds - 10))
Invoke-Dr stop | Out-Null
Remove-Item env:SHIM_MCCOMPAT -ErrorAction SilentlyContinue

$lines = @(Get-Content $log)
''
'renderer: ' + (@($lines | Select-String 'scale: OpenGL')[0].Line -replace '^\S+ scale: OpenGL ', '')
$lines | Select-String 'scale: (\d+x\d+ frame ->|perf |.*shader)' | ForEach-Object { '  ' + ($_.Line -replace '^\S+ scale: ', '') }

if ($Compose) {
    Add-Type -AssemblyName System.Drawing
    $first, $last = ($Modes -split '\s+' | Where-Object { $_ })[0, -1]
    # left: the first mode, right: the last. Top: the 4:3 picture at 1:1; below: a detail around (cx, cy)
    # (fractions of the picture) enlarged 2x without smoothing, so the screen pixels can be seen.
    function New-Comparison([string]$name, [double]$cx, [double]$cy, [string]$target) {
        $a = [Drawing.Image]::FromFile((Join-Path $Out "$name-$first.png"))
        $b = [Drawing.Image]::FromFile((Join-Path $Out "$name-$last.png"))
        $H = $a.Height; $fullW = $a.Width; $w = [int]($H * 4 / 3); if ($w -gt $fullW) { $w = $fullW }; $x0 = [int](($fullW - $w) / 2)
        $dh = [int]($H / 2); $gap = 16; $bar = 56
        $sw = [int]($w / 2); $sh = [int]($dh / 2)                     # the detail's source: 2x enlarged
        $sx = [Math]::Max($x0, [Math]::Min($x0 + $w - $sw, [int]($x0 + $cx * $w - $sw / 2)))
        $sy = [Math]::Max(0, [Math]::Min($H - $sh, [int]($cy * $H - $sh / 2)))
        $img = New-Object Drawing.Bitmap (2 * $w + $gap), ($bar + $H + $gap + $dh)
        $g = [Drawing.Graphics]::FromImage($img)
        $g.Clear([Drawing.Color]::FromArgb(24, 24, 24))
        $g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
        $font = New-Object Drawing.Font 'Segoe UI', 26, ([Drawing.FontStyle]::Bold)
        $i = 0
        foreach ($p in @(@($a, "before: scaling=$first"), @($b, "after: scaling=$last"))) {
            $ox = $i * ($w + $gap)
            $g.DrawString($p[1] + "   ($fullW x $H, detail below 2x)", $font, [Drawing.Brushes]::White, $ox + 12, 8)
            $g.DrawImage($p[0], (New-Object Drawing.Rectangle $ox, $bar, $w, $H), (New-Object Drawing.Rectangle $x0, 0, $w, $H), 'Pixel')
            $g.DrawImage($p[0], (New-Object Drawing.Rectangle $ox, ($bar + $H + $gap), $w, $dh), (New-Object Drawing.Rectangle $sx, $sy, $sw, $sh), 'Pixel')
            $g.DrawRectangle((New-Object Drawing.Pen ([Drawing.Color]::Yellow), 3), $ox + $sx - $x0, $bar + $sy, $sw, $sh)
            $i++
        }
        $g.Dispose(); $a.Dispose(); $b.Dispose()
        $img.Save($target, [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
        "composed $target"
    }
    New-Comparison 'race' $RaceDetail[0] $RaceDetail[1] (Join-Path $Out 'compare-race.png')
    New-Comparison 'menu' $MenuDetail[0] $MenuDetail[1] (Join-Path $Out 'compare-menu.png')
}
