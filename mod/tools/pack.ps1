# Builds DeathRally.exe: the launcher stub (mod/launcher) with the game files appended as a raw archive
# (DRPAK002 format: common/pak.h). Data is uncompressed, each file in one piece; the index has a SHA-256 per
# file and the trailer has the index SHA-256, build id and sizes (checked by the stub at start and served by
# the VFS in SDL.dll; only the loader subset is extracted to %TEMP%).
#   pack.ps1 -Stub DeathRally-launcher.exe -GameDir dist\DeathRally -Out dist\DeathRally.exe
# The result holds Remedy's files: it is PRIVATE (never into git, never into a public release).
param(
    [Parameter(Mandatory)][string]$Stub,
    [Parameter(Mandatory)][string]$GameDir,
    [Parameter(Mandatory)][string]$Out,
    [string]$Label = 'rem-358270'
)
$ErrorActionPreference = 'Stop'
$modRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$version = '0.0.0'
$vfile = Join-Path $modRoot 'VERSION'
if (Test-Path $vfile) { $version = (Get-Content $vfile -Raw).Trim() }
$skip = 'no-update', 'dronline-update.lock'
$files = Get-ChildItem $GameDir -File | Where-Object { $skip -notcontains $_.Name -and $_.Name -notmatch '\.dronline-(new|old)$' } | Sort-Object Name | ForEach-Object Name
foreach ($need in 'dr.exe', 'SDL.dll', 'SDL_remedy.dll') { if ($files -notcontains $need) { throw "$need missing in $GameDir" } }

function Get-Sha256Bytes([byte[]]$b) {
    $h = [Security.Cryptography.SHA256]::Create()
    try { return $h.ComputeHash($b) } finally { $h.Dispose() }
}
function Get-Sha256Stream([string]$path) {
    $h = [Security.Cryptography.SHA256]::Create()
    $s = [IO.File]::OpenRead($path)
    try { return $h.ComputeHash($s) } finally { $s.Dispose(); $h.Dispose() }
}
function Hex([byte[]]$b) { return ([BitConverter]::ToString($b) -replace '-', '').ToLowerInvariant() }

$ish = [Security.Cryptography.SHA256]::Create(); $ishDisp = $true
try {
    $tmp = "$Out.tmp"
    $fs = [IO.File]::Create($tmp)
    try {
        $self = [IO.File]::ReadAllBytes($Stub)
        $fs.Write($self, 0, $self.Length)
        $dataStart = $fs.Position
        $entries = @()
        foreach ($rel in $files) {
            $path = Join-Path $GameDir $rel
            $in = [IO.File]::OpenRead($path)
            $off = $fs.Position
            $in.CopyTo($fs); $in.Dispose()
            $size = $fs.Position - $off
            if ($size -gt 0x7FFFFFFF) { throw "$rel is larger than 2 GiB" }
            $mtime = [BitConverter]::ToUInt64([BitConverter]::GetBytes((Get-Item $path).LastWriteTimeUtc.ToFileTimeUtc()), 0)
            $entries += [pscustomobject]@{ Name = $rel; Off = [uint64]($off - $dataStart); Size = [uint64]$size; Mtime = [uint64]$mtime; Sha = (Get-Sha256Stream $path) }
        }
        $dataSize = [uint64]($fs.Position - $dataStart)

        # index: header "DRIDX002", format u32 2, count u32, then per file u16 len | name | u64 off | u64 size | u64 mtime | sha256[32]
        $ms = New-Object IO.MemoryStream
        $w = New-Object IO.BinaryWriter($ms)
        $ascii = [Text.Encoding]::GetEncoding(1252)
        $w.Write($ascii.GetBytes('DRIDX002'))
        $w.Write([uint32]2)
        $w.Write([uint32]$entries.Count)
        foreach ($e in $entries) {
            $b = $ascii.GetBytes($e.Name)
            if ($b.Length -gt 240) { throw "name too long: $($e.Name)" }
            $w.Write([uint16]$b.Length)
            $w.Write($b)
            $w.Write([uint64]$e.Off)
            $w.Write([uint64]$e.Size)
            $w.Write([uint64]$e.Mtime)
            $w.Write([byte[]]$e.Sha)
        }
        $w.Flush()
        $idx = $ms.ToArray()
        $indexOff = $fs.Position
        $fs.Write($idx, 0, $idx.Length)
        $indexSha = Get-Sha256Bytes $idx
        $exeSize = $fs.Position + 512

        # trailer 512 bytes (see common/pak.h)
        $t = New-Object byte[] 512
        $tm = New-Object IO.MemoryStream($t, $true)
        $tw = New-Object IO.BinaryWriter($tm)
        $tw.Write($ascii.GetBytes('DRPAK002'))
        $tw.Write([uint32]2)
        $tw.Write([uint32]512)
        $tw.Write([uint64]$dataStart)
        $tw.Write([uint64]$dataSize)
        $tw.Write([uint64]$indexOff)
        $tw.Write([uint64]$idx.Length)
        $hb = $ascii.GetBytes((Hex $indexSha))
        $tw.Write($hb); $tw.Write((New-Object byte[] (65 - $hb.Length)))
        # build id = first 16 bytes of SHA256(indexSha hex + version + ticks)
        $bid = Get-Sha256Bytes ($ascii.GetBytes((Hex $indexSha) + $version + [DateTime]::UtcNow.Ticks.ToString()))
        $tw.Write($bid, 0, 16)
        $tw.Write([uint64]$exeSize)
        $lb = $ascii.GetBytes($Label)
        $tw.Write($lb); $tw.Write((New-Object byte[] (64 - $lb.Length)))
        $vb = $ascii.GetBytes($version)
        $tw.Write($vb); $tw.Write((New-Object byte[] (48 - $vb.Length)))
        $tw.Write((New-Object byte[] 255))
        $tw.Write($ascii.GetBytes('DRPAKEND'))
        $tw.Flush()
        if ($t.Length -ne 512) { throw "trailer size $($t.Length)" }
        $fs.Write($t, 0, 512)
        $fs.Flush($true)
    } finally { $fs.Dispose() }
    Move-Item $tmp $Out -Force
    '{0}: {1} files, {2:N1} MB (data {3:N1} MB, index {4} bytes, version {5})' -f $Out, $entries.Count, ((Get-Item $Out).Length / 1MB), ($dataSize / 1MB), $idx.Length, $version
} finally { $ish.Dispose() }
