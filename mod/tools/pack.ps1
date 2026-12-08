# Builds DeathRally.exe: the launcher stub (mod/launcher) with the game folder appended as an archive
# (format: mod/common/pak.h). Every file is flagged for extraction to the run folder.
#   pack.ps1 -Stub DeathRally-launcher.exe -GameDir dist\DeathRally -Out dist\DeathRally.exe
# The result holds Remedy's files: it is PRIVATE (never into git, never into a public release).
param(
    [Parameter(Mandatory)][string]$Stub,
    [Parameter(Mandatory)][string]$GameDir,
    [Parameter(Mandatory)][string]$Out
)
$ErrorActionPreference = 'Stop'
$skip = 'no-update', 'dronline-update.lock'
$files = Get-ChildItem $GameDir -File | Where-Object { $skip -notcontains $_.Name -and $_.Name -notmatch '\.dronline-(new|old)$' } | ForEach-Object Name
foreach ($need in 'dr.exe', 'SDL.dll', 'SDL_remedy.dll') { if ($files -notcontains $need) { throw "$need missing in $GameDir" } }
$tmp = "$Out.tmp"
$fs = [IO.File]::Create($tmp)
try {
    $self = [IO.File]::ReadAllBytes($Stub)
    $fs.Write($self, 0, $self.Length)
    $entries = foreach ($rel in $files) {
        $in = [IO.File]::OpenRead((Join-Path $GameDir $rel))
        $off = $fs.Position
        $in.CopyTo($fs); $in.Dispose()
        [pscustomobject]@{ Name = $rel; Off = $off; Size = $fs.Position - $off }
    }
    $ascii = [Text.Encoding]::GetEncoding(1252)
    foreach ($e in $entries) {
        $e | Add-Member NameOff $fs.Position
        $b = $ascii.GetBytes($e.Name); $fs.Write($b, 0, $b.Length)
        $e | Add-Member NameLen $b.Length
    }
    $table = $fs.Position
    $w = New-Object IO.BinaryWriter($fs)
    foreach ($e in $entries) {
        $w.Write([uint32]$e.NameOff); $w.Write([uint16]$e.NameLen); $w.Write([byte]0); $w.Write([byte]1)
        $w.Write([uint64]$e.Off); $w.Write([uint32]$e.Size); $w.Write([uint32]$e.Size); $w.Write([uint32]0); $w.Write([uint32]0)
    }
    $w.Write($ascii.GetBytes('DRPAK001')); $w.Write([uint64]$table); $w.Write([uint32]@($entries).Count); $w.Write([uint32]0)
    $w.Flush()
} finally { $fs.Dispose() }
Move-Item $tmp $Out -Force
'{0}: {1} files, {2:N1} MB' -f $Out, @($entries).Count, ((Get-Item $Out).Length / 1MB)
