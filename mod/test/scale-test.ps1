# Scaling test (background, like dr.ps1): starts the game at several virtual monitor sizes and scaling modes,
# takes the presented picture and the game's own frame in the same present, and measures:
#   bars    the area outside the frame's rectangle is black
#   center  mean difference (0-255) between each game pixel and the screen pixel at the centre of its block
#           (0: every pixel lands where it belongs, in its own colour)
#   blend   share of screen pixels inside the rectangle that are not the colour of the game pixel they belong
#           to (sharp: only the one-pixel seams between unlike pixels; smooth: much more; integer: 0)
# The 320x200 frame is the intro (the race renderer's texture path), 640x480 the main menu.
# A last run resizes the window while the game runs and maps mouse points (dr-test-<pid>.size / .mouse).
#
#   mod\test\scale-test.ps1 [-Out dir] [-Quick]
param(
    [string]$Out,
    [switch]$Quick
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent (Split-Path -Parent $here)
$dr = Join-Path $here 'dr.ps1'
$TestDir = Join-Path $repo 'dist\test'
if (-not $Out) { $Out = Join-Path $TestDir 'scale' }
New-Item -ItemType Directory -Force $Out | Out-Null
$log = Join-Path $repo 'dist\test-profile\dr-online.log'

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class ScaleCheck {
    static int[] Load(string f, out int w, out int h) {
        using (var b = new Bitmap(f)) {
            w = b.Width; h = b.Height;
            var d = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppRgb);
            var a = new int[w * h];
            for (int y = 0; y < h; y++) Marshal.Copy(d.Scan0 + y * d.Stride, a, y * w, w);
            b.UnlockBits(d);
            return a;
        }
    }
    static int Diff(int a, int b) {
        return Math.Abs(((a >> 16) & 255) - ((b >> 16) & 255)) + Math.Abs(((a >> 8) & 255) - ((b >> 8) & 255)) + Math.Abs((a & 255) - (b & 255));
    }
    // dest rectangle x, y (from the top), w, h in the shot; returns "bars center blend"
    public static string Measure(string shot, string frame, int dx, int dy, int dw, int dh) {
        int W, H, fw, fh;
        var s = Load(shot, out W, out H);
        var f = Load(frame, out fw, out fh);
        long outside = 0, nonblack = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            if (x >= dx && x < dx + dw && y >= dy && y < dy + dh) continue;
            outside++; if ((s[y * W + x] & 0xFFFFFF) != 0) nonblack++;
        }
        double cerr = 0; long n = 0;
        for (int j = 0; j < fh; j++) for (int i = 0; i < fw; i++) {
            int x = dx + (int)((i + 0.5) * dw / fw), y = dy + (int)((j + 0.5) * dh / fh);
            if (x < 0 || y < 0 || x >= W || y >= H) continue;
            cerr += Diff(s[y * W + x], f[j * fw + i]) / 3.0; n++;
        }
        long blend = 0, inside = 0;
        for (int y = dy; y < dy + dh && y < H; y++) for (int x = dx; x < dx + dw && x < W; x++) {
            int i = (int)((x - dx + 0.5) * fw / dw), j = (int)((y - dy + 0.5) * fh / dh);
            if (i >= fw) i = fw - 1; if (j >= fh) j = fh - 1;
            inside++; if (Diff(s[y * W + x], f[j * fw + i]) > 12) blend++;
        }
        return String.Format("{0} {1:0.00} {2:0.0}", outside == 0 ? "none" : nonblack == 0 ? "black" : String.Format("{0}-not-black", nonblack),
            n > 0 ? cerr / n : -1, inside > 0 ? 100.0 * blend / inside : -1);
    }
}
'@

function Invoke-Dr { & powershell -NoProfile -ExecutionPolicy Bypass -File $dr @args }
function Get-Pid { @(Get-Process dr -ErrorAction SilentlyContinue | Where-Object { Test-Path (Join-Path $TestDir "dr-test-$($_.Id).run") })[0].Id }

# the presented picture and the game's frame of one present: both requests at once (the game reads them together)
function Get-Pair([string]$name) {
    $p = Get-Pid
    $shot = Join-Path $Out "$name.bmp"; $frame = Join-Path $Out "$name-frame.bmp"
    Remove-Item $shot, $frame -ErrorAction SilentlyContinue
    $tmp = Join-Path $TestDir "pair.tmp"
    Set-Content $tmp $frame -Encoding ASCII; Move-Item $tmp (Join-Path $TestDir "dr-test-$p.frame") -Force
    Set-Content $tmp $shot -Encoding ASCII; Move-Item $tmp (Join-Path $TestDir "dr-test-$p.shot") -Force
    # the game deletes a request file when its picture is written
    $reqs = (Join-Path $TestDir "dr-test-$p.frame"), (Join-Path $TestDir "dr-test-$p.shot")
    for ($i = 0; $i -lt 50 -and @($reqs | Where-Object { Test-Path $_ }).Count; $i++) { Start-Sleep -Milliseconds 100 }
    if (-not ((Test-Path $shot) -and (Test-Path $frame))) { throw "no picture for $name" }
    $shot, $frame
}

# the frame's rectangle from the log: "scale: 320x200 frame -> 1440x1080 at 240,0 in 1920x1080 (sharp)" (GL: y from the bottom)
function Get-Dest([int]$fw) {
    $l = @(Select-String -Path $log -Pattern "scale: ${fw}x\d+ frame -> (\d+)x(\d+) at (\d+),(\d+) in (\d+)x(\d+) \((\w+)")[-1]
    if (-not $l) { throw "no scale line for a ${fw}-wide frame" }
    $m = $l.Matches[0].Groups
    $w = [int]$m[1].Value; $h = [int]$m[2].Value; $x = [int]$m[3].Value; $yb = [int]$m[4].Value; $winH = [int]$m[6].Value
    @{ x = $x; y = $winH - $yb - $h; w = $w; h = $h; mode = $m[7].Value; text = "${w}x$h at $x,$($winH - $yb - $h)" }
}

function Measure-Pair([string]$name, [int]$fw, [string]$size, [string]$settings) {
    $s, $f = Get-Pair $name
    $d = Get-Dest $fw
    $r = [ScaleCheck]::Measure($s, $f, $d.x, $d.y, $d.w, $d.h) -split ' '
    Add-Type -AssemblyName System.Drawing
    $img = [Drawing.Image]::FromFile($s); $img.Save([IO.Path]::ChangeExtension($s, '.png'), [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
    Remove-Item $s
    [pscustomobject]@{ size = $size; settings = $settings; frame = "${fw}"; mode = $d.mode; rect = $d.text; bars = $r[0]; center = $r[1]; 'blend%' = $r[2] }
}

$runs = @(
    @('1920x1080', 'scaling=sharp'), @('2560x1080', 'scaling=sharp'), @('3840x2160', 'scaling=sharp'),
    @('1280x1024', 'scaling=sharp'), @('1366x768', 'scaling=sharp'),
    @('1920x1080', 'scaling=integer'), @('3840x2160', 'scaling=integer'),
    @('1920x1080', 'scaling=smooth'), @('3840x2160', 'scaling=smooth'),
    @('1920x1080', 'scaling=stretch'), @('2560x1080', 'scaling=stretch'),
    @('1920x1080', 'scaling=sharp;crt=on'), @('3840x2160', 'scaling=sharp;crt=on'),
    @('1920x1080', 'scaling=hq'), @('3440x1440', 'scaling=hq'), @('3840x2160', 'scaling=hq'),
    @('640x480', 'scaling=scale2x'), @('1920x1080', 'scaling=scale2x'), @('3440x1440', 'scaling=scale2x'),
    @('3840x2160', 'scaling=scale2x'), @('3840x2160', 'scaling=scale2x;crt=on')
)
if ($Quick) { $runs = $runs[0, 5, 7, 9, 11] }
Invoke-Dr stop | Out-Null
$results = foreach ($r in $runs) {
    $size, $set = $r
    $tag = "$size-" + ($set -replace 'scaling=', '' -replace ';crt=on', '-crt')
    Invoke-Dr start -Size $size -Settings $set | Out-Null
    Start-Sleep -Seconds 3
    Measure-Pair "$tag-320x200" 320 $size $set
    Invoke-Dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 3
    Invoke-Dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 4
    Measure-Pair "$tag-640x480" 640 $size $set
    Invoke-Dr stop | Out-Null
    Start-Sleep -Milliseconds 500
}
$results | Format-Table -AutoSize | Out-String -Width 200

# ---- a window resized while the game runs, and mouse points (client coordinates -> frame pixels)
Invoke-Dr start -Size 1920x1080 -Settings 'scaling=sharp' | Out-Null
Start-Sleep -Seconds 3
Invoke-Dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 3
Invoke-Dr keys -Keys 'esc' | Out-Null; Start-Sleep -Seconds 4
$p = Get-Pid
Set-Content (Join-Path $TestDir "dr-test-$p.mouse") '240 0', '1679 1079', '960 540', '0 0', '1919 1079' -Encoding ASCII
Start-Sleep -Seconds 1
Set-Content (Join-Path $TestDir "dr-test-$p.size") '1000x1000' -Encoding ASCII
Start-Sleep -Seconds 1
$after = Measure-Pair 'resized-1000x1000-640x480' 640 '1000x1000 (resized)' 'scaling=sharp'
Set-Content (Join-Path $TestDir "dr-test-$p.mouse") '0 125', '999 874', '500 500', '500 0' -Encoding ASCII
Start-Sleep -Seconds 1
Invoke-Dr stop | Out-Null
$after | Format-Table -AutoSize | Out-String -Width 200
'mouse (window client -> frame pixel):'
Select-String -Path $log -Pattern 'test: mouse|window resized|client area' | ForEach-Object { '  ' + ($_.Line -replace '^\S+ ', '') }
"pictures: $Out"
