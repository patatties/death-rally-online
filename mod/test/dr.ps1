# Test helper for Death Rally, modelled on GTA2's mod\test\gta2.ps1. Background by default: the game runs on an
# invisible desktop ("dr-test"), silent (-nosound plus volume 0 in the wrapper), and never touches the user's focus,
# mouse or keyboard (input is injected inside the process by our SDL.dll in test mode, DR_TEST=1).
#
#   dr.ps1 start [-Exe folder|single] [-GameArgs '...'] [-GameDir dir] [-SingleExe file] [-ProfileDir dir]
#                [-UpdateUrl http://127.0.0.1:port/releases.json] [-Visible]     prints the game's pid
#                [-Size 1920x1080] [-Settings 'scaling=integer;crt=on']   window size (virtual monitor) and settings.ini
#          updates are off in tests unless -UpdateUrl points at a test server (mod\test\update-test.ps1)
#          folder: <GameDir>\dr.exe (default dist\DeathRally, a folder install with our SDL.dll)
#          single: dist\DeathRally.exe (one-file build); its profile goes to dist\test-profile, run folder
#                  %TEMP%\DeathRally-test-run (never the user's own)
#   dr.ps1 list                         the desktop and the windows of the test processes
#   dr.ps1 shot  -Out file.png [-Id pid]  a frame from inside the game (our SDL.dll, glReadPixels / surface)
#   dr.ps1 wshot -Out file.png          PrintWindow of the game window (black for OpenGL on a hidden desktop)
#   dr.ps1 compare -Out prefix [-Modes 'sharp hq']   one game frame in several scaling modes: <prefix>-<mode>.png
#   dr.ps1 keys  -Keys 'enter down esc' [-Id pid] [-Hold ms] [-Pause ms]   keys injected into SDL_PollEvent
#   dr.ps1 stop
param(
    [Parameter(Position = 0, Mandatory)][ValidateSet('start', 'list', 'shot', 'frame', 'wshot', 'compare', 'keys', 'stop')][string]$Action,
    [ValidateSet('folder', 'single')][string]$Exe = 'folder',
    [string]$GameArgs = '',
    [string]$GameDir,
    [string]$Out,
    [string]$Keys, [int]$Hold = 120, [int]$Pause = 300,
    [int]$Id,
    [switch]$Visible,
    [string]$SingleExe,      # start -Exe single: another copy of DeathRally.exe (update tests)
    [string]$ProfileDir,      # start: the profile folder (default dist\test-profile)
    [string]$UpdateUrl,       # start: self-update test against this release JSON (http allowed); default: updates off
    [string]$Size,           # start: the test window's inside, e.g. 1920x1080 (a virtual monitor size for scaling tests; default 640x480)
    [string]$Settings,       # start: extra settings.ini lines for this run, e.g. "scaling=integer;crt=on" (written into the test profile)
    [string]$Modes = 'sharp hq'   # compare: scaling modes to draw the same frame in
)
$ErrorActionPreference = 'Stop'
# relative paths are relative to the PowerShell location (.NET's own current directory can differ)
function Get-FullPath([string]$p) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p) }
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
if (-not $GameDir) { $GameDir = Join-Path $repo 'dist\DeathRally' }
$GameDir = (Get-FullPath $GameDir)
$TestDir = Join-Path $repo 'dist\test'      # marker and request files (also for the one-file build)
New-Item -ItemType Directory -Force $TestDir | Out-Null
$Desk = 'dr-test'

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class DrDesk {
    [DllImport("user32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr CreateDesktopW(string name, IntPtr dev, IntPtr mode, int flags, uint access, IntPtr sa);
    [DllImport("user32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr OpenDesktopW(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError=true)] static extern bool SetThreadDesktop(IntPtr d);
    [DllImport("user32")] static extern IntPtr GetThreadDesktop(uint tid);
    [DllImport("kernel32")] static extern uint GetCurrentThreadId();
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr d, EnumProc cb, IntPtr l);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct STARTUPINFO {
        public int cb; public string reserved, desktop, title; public int x, y, w, h, xc, yc, fill, flags; public short show, r2; public IntPtr r3, i, o, e; }
    [StructLayout(LayoutKind.Sequential)] struct PROCINFO { public IntPtr hp, ht; public int pid, tid; }
    [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inh, int flags, IntPtr env, string dir, ref STARTUPINFO si, out PROCINFO pi);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32")] static extern bool GetExitCodeProcess(IntPtr h, out uint code);
    const uint DESKTOP_ALL = 0x01FF;

    public static int Start(string desk, string exe, string args, string dir) {
        var si = new STARTUPINFO(); si.cb = Marshal.SizeOf(si);
        if (desk != "Default") {
            IntPtr h = CreateDesktopW(desk, IntPtr.Zero, IntPtr.Zero, 0, DESKTOP_ALL | 0x000F0000, IntPtr.Zero);
            if (h == IntPtr.Zero) throw new Exception("CreateDesktop failed " + Marshal.GetLastWin32Error());
            si.desktop = "WinSta0\\" + desk;   // our handle stays open: the desktop lives while it is used
        } else { si.flags = 1; si.show = 4; }  // SW_SHOWNOACTIVATE
        PROCINFO pi;
        var cmd = new StringBuilder("\"" + exe + "\" " + args);
        if (!CreateProcessW(exe, cmd, IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, dir, ref si, out pi))
            throw new Exception("CreateProcess failed " + Marshal.GetLastWin32Error());
        CloseHandle(pi.ht);
        if (WaitForSingleObject(pi.hp, 1500) == 0) { uint code; GetExitCodeProcess(pi.hp, out code); CloseHandle(pi.hp); throw new Exception(String.Format("process exited at once, code 0x{0:X8}", code)); }
        CloseHandle(pi.hp);
        return pi.pid;
    }

    static T OnDesk<T>(string desk, Func<IntPtr, T> fn) {
        T result = default(T); Exception err = null;
        var t = new Thread(() => {
            try {
                IntPtr d;
                if (desk == "Default") d = GetThreadDesktop(GetCurrentThreadId());
                else {
                    d = OpenDesktopW(desk, 0, false, DESKTOP_ALL);
                    if (d == IntPtr.Zero) throw new Exception("test desktop not found (nothing started?)");
                    if (!SetThreadDesktop(d)) throw new Exception("SetThreadDesktop " + Marshal.GetLastWin32Error());
                }
                result = fn(d);
            } catch (Exception e) { err = e; }
        });
        t.Start(); t.Join();
        if (err != null) throw err;
        return result;
    }
    static string Txt(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
    static string Cls(IntPtr h) { var s = new StringBuilder(256); GetClassNameW(h, s, 256); return s.ToString(); }
    static List<IntPtr> Tops(IntPtr d, int[] pids) {
        var list = new List<IntPtr>();
        EnumDesktopWindows(d, (h, l) => { uint pid; GetWindowThreadProcessId(h, out pid);
            if (IsWindowVisible(h) && Array.IndexOf(pids, (int)pid) >= 0) list.Add(h); return true; }, IntPtr.Zero);
        return list;
    }
    public static string List(string desk, int[] pids) {
        return OnDesk(desk, d => { var sb = new StringBuilder();
            foreach (var h in Tops(d, pids)) { RECT r; GetWindowRect(h, out r); uint pid; GetWindowThreadProcessId(h, out pid);
                sb.AppendFormat("{0:X8} pid {1} [{2}] '{3}' {4}x{5}\n", h.ToInt64(), pid, Cls(h), Txt(h), r.R - r.L, r.B - r.T); }
            return sb.ToString(); });
    }
    public static void WShot(string desk, int[] pids, string file) {
        OnDesk(desk, d => { var l = Tops(d, pids); if (l.Count == 0) throw new Exception("no window");
            var w = l[0]; RECT r; GetWindowRect(w, out r);
            using (var bmp = new Bitmap(Math.Max(1, r.R - r.L), Math.Max(1, r.B - r.T))) {
                using (var g = Graphics.FromImage(bmp)) { IntPtr dc = g.GetHdc(); PrintWindow(w, dc, 2); g.ReleaseHdc(dc); }
                bmp.Save(file, ImageFormat.Png);
            }
            return 0; });
    }
}
'@

# SDL 1.2 key symbols (SDLK_*) and PC scancodes (set 1, what dr.exe reads) for -Keys
$sym = @{ esc = 27, 0x01; enter = 13, 0x1C; space = 32, 0x39; bksp = 8, 0x0E; tab = 9, 0x0F; up = 273, 0x48; down = 274, 0x50;
          right = 275, 0x4D; left = 276, 0x4B; f1 = 282, 0x3B; f2 = 283, 0x3C; f12 = 293, 0x58; ctrl = 306, 0x1D; alt = 308, 0x38;
          shift = 304, 0x2A }
$i = 2; foreach ($c in '1234567890'.ToCharArray()) { $sym["$c"] = [int]$c, $i++ }
$rows = @{ 0x10 = 'qwertyuiop'; 0x1E = 'asdfghjkl'; 0x2C = 'zxcvbnm' }
foreach ($k in $rows.Keys) { $i = $k; foreach ($c in $rows[$k].ToCharArray()) { $sym["$c"] = [int]$c, $i++ } }

function Get-TestPids {
    # only processes in test mode (our SDL.dll writes dr-test-<pid>.run into DR_TEST_DIR): the user's game is never touched
    @(Get-Process dr -ErrorAction SilentlyContinue | Where-Object { Test-Path (Join-Path $TestDir "dr-test-$($_.Id).run") } | ForEach-Object Id)
}
function Get-GamePid {
    if ($Id) { return $Id }
    $p = @(Get-TestPids)
    if ($p.Count -ne 1) { throw "$($p.Count) test games running: pass -Id" }
    $p[0]
}
$pids = [int[]]@(Get-TestPids)
if ($Action -ne 'start' -and $pids.Count) {
    $Desk = 'Default'
    try { if ([DrDesk]::List('Default', $pids) -notmatch '\S') { $Desk = 'dr-test' } } catch { $Desk = 'dr-test' }
}

switch ($Action) {
    'start' {
        $env:DR_TEST = '1'
        $env:DR_TEST_DIR = $TestDir
        if ($UpdateUrl) { $env:DR_UPDATE_URL = $UpdateUrl; Remove-Item env:DR_NOUPDATE -ErrorAction SilentlyContinue }
        else { $env:DR_NOUPDATE = '1'; Remove-Item env:DR_UPDATE_URL -ErrorAction SilentlyContinue }
        $Desk = if ($Visible) { 'Default' } else { 'dr-test' }
        $before = @(Get-TestPids)
        $env:DR_PROFILE = if ($ProfileDir) { (Get-FullPath $ProfileDir) } else { Join-Path $repo 'dist\test-profile' }
        if ($Size) { $env:DR_TEST_SIZE = $Size } else { Remove-Item env:DR_TEST_SIZE -ErrorAction SilentlyContinue }
        if ($PSBoundParameters.ContainsKey('Settings')) {
            New-Item -ItemType Directory -Force $env:DR_PROFILE | Out-Null
            Set-Content (Join-Path $env:DR_PROFILE 'settings.ini') (($Settings -split ';') + 'update=off') -Encoding ASCII
        }
        if ($Exe -eq 'single') {
            $file = if ($SingleExe) { (Get-FullPath $SingleExe) } else { Join-Path $repo 'dist\DeathRally.exe' }
            $dir = Split-Path $file
        } else {
            $file = Join-Path $GameDir 'dr.exe'
            $dir = $GameDir
        }
        $args2 = "-window $GameArgs"    # a window: the game sizes it itself (fullscreen asks for the desktop size); silence comes from FMOD's no-sound output (SDL.dll test mode); -nosound crashes the intro
        $p = [DrDesk]::Start($Desk, $file, $args2, $dir)
        for ($i = 0; $i -lt 100; $i++) {
            $new = @(Get-TestPids | Where-Object { $before -notcontains $_ })
            if ($new.Count) { $p = $new[0]; break }
            Start-Sleep -Milliseconds 100
        }
        if (-not $new.Count) { throw "no test game process within 10 s (started pid $p)" }
        "started $(Split-Path -Leaf $file) game pid $p ($(if ($Visible) { 'visible' } else { 'background: invisible desktop, no sound' }))"
    }
    'list' { "desktop: $Desk"; [DrDesk]::List($Desk, $pids) }
    'frame' {
        $gp = Get-GamePid
        $out = (Get-FullPath $Out)
        Remove-Item $out -ErrorAction SilentlyContinue
        $req = Join-Path $TestDir "dr-test-$gp.frame"
        Set-Content $req $out -Encoding ASCII
        for ($i = 0; $i -lt 50 -and (Test-Path $req); $i++) { Start-Sleep -Milliseconds 100 }
        if (-not (Test-Path $out)) { throw 'no frame saved' }
        "saved $Out (the game's own frame, BMP)"
    }
    'wshot' { [DrDesk]::WShot($Desk, $pids, (Get-FullPath $Out)); "saved $Out" }
    'shot' {
        $gp = Get-GamePid
        $out = (Get-FullPath $Out)
        $bmp = [IO.Path]::ChangeExtension($out, '.bmp')
        Remove-Item $bmp -ErrorAction SilentlyContinue
        $req = Join-Path $TestDir "dr-test-$gp.shot"
        Set-Content $req $bmp -Encoding ASCII
        for ($i = 0; $i -lt 50 -and (Test-Path $req); $i++) { Start-Sleep -Milliseconds 100 }
        if (Test-Path $req) { Remove-Item $req; throw 'no frame drawn within 5 s' }
        Add-Type -AssemblyName System.Drawing
        $img = [Drawing.Image]::FromFile($bmp); $img.Save($out, [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
        Remove-Item $bmp
        "saved $Out"
    }
    'compare' {
        $gp = Get-GamePid
        $prefix = [IO.Path]::GetFullPath($Out) -replace '\.png$', ''
        $list = @($Modes -split '\s+' | Where-Object { $_ })
        $bmps = foreach ($m in $list) { "$prefix-$m.bmp" }
        Remove-Item $bmps -ErrorAction SilentlyContinue
        $req = Join-Path $TestDir "dr-test-$gp.compare"
        $tmp = "$req.tmp"
        Set-Content $tmp $(for ($i = 0; $i -lt $list.Count; $i++) { "$($list[$i]) $($bmps[$i])" }) -Encoding ASCII
        Move-Item $tmp $req -Force
        for ($i = 0; $i -lt 50 -and (@($bmps | Where-Object { -not (Test-Path $_) }).Count -or (Test-Path $req)); $i++) { Start-Sleep -Milliseconds 100 }
        Start-Sleep -Milliseconds 200
        Add-Type -AssemblyName System.Drawing
        foreach ($b in $bmps) {
            if (-not (Test-Path $b)) { throw "no picture $b" }
            $img = [Drawing.Image]::FromFile($b); $img.Save([IO.Path]::ChangeExtension($b, '.png'), [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
            Remove-Item $b
            "saved $([IO.Path]::ChangeExtension($b, '.png'))"
        }
    }
    'keys' {
        $gp = Get-GamePid
        $lines = foreach ($k in ($Keys -split '\s+' | Where-Object { $_ })) {
            $name = $k.ToLower(); $h = $Hold
            if ($name -match '^(.+)\*(\d+)$') { $name = $Matches[1]; $h = [int]$Matches[2] }
            if (-not $sym.ContainsKey($name)) { throw "unknown key '$name'" }
            '{0} {1} {2} {3}' -f $sym[$name][0], $sym[$name][1], $h, $Pause
        }
        Set-Content (Join-Path $TestDir "dr-test-$gp.keys") $lines -Encoding ASCII
        "sent $(@($lines).Count) keys to pid $gp"
    }
    'stop' {
        foreach ($p in $pids) { Stop-Process -Id $p -Force -ErrorAction SilentlyContinue }
        # the one-file launcher of a test run (it waits for the game and cleans the run folder)
        Start-Sleep -Milliseconds 500
        Remove-Item (Join-Path $TestDir 'dr-test-*') -ErrorAction SilentlyContinue
        "stopped $($pids.Count) process(es)"
    }
}
