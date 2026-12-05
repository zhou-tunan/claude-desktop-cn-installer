$ErrorActionPreference = 'Stop'

# Use the official Claude app icon extracted from the official MSIX.
$pngPath = Join-Path $PSScriptRoot '..\res\claude-logo.png'
if (-not (Test-Path $pngPath)) {
    throw "Missing $pngPath (extract assets/Square44x44Logo.targetsize-256.png from the official MSIX)"
}
$png = [System.IO.File]::ReadAllBytes($pngPath)
if ($png.Length -lt 1000) { throw "Logo PNG too small" }

$out = Join-Path $PSScriptRoot '..\res\app.ico'
$fs = [System.IO.File]::Create($out)
$bw = New-Object System.IO.BinaryWriter $fs
# ICONDIR + one 256x256 32bpp PNG entry
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]1)
$bw.Write([Byte]0); $bw.Write([Byte]0); $bw.Write([Byte]0); $bw.Write([Byte]0)
$bw.Write([UInt16]1); $bw.Write([UInt16]32)
$bw.Write([UInt32]$png.Length); $bw.Write([UInt32]22)
$bw.Write($png)
$bw.Flush(); $bw.Close(); $fs.Close()
Write-Host "Wrote $out ($($png.Length) bytes official PNG payload)"
