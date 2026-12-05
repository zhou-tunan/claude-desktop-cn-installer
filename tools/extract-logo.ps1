param(
    [string]$MsixPath = ""
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

if (-not $MsixPath) {
    $candidates = @()
    $candidates += Get-ChildItem "$env:LOCALAPPDATA\ClaudeInstallerCN\cache\msix\*.msix" -ErrorAction SilentlyContinue
    $candidates += Get-ChildItem "$env:USERPROFILE\Downloads\*.msix" -ErrorAction SilentlyContinue
    $candidates += Get-ChildItem "$env:USERPROFILE\Desktop\*.msix" -ErrorAction SilentlyContinue
    $msix = $candidates | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $msix) {
        throw "No MSIX found. Pass -MsixPath <official Claude MSIX>."
    }
    $MsixPath = $msix.FullName
}
if (-not (Test-Path -LiteralPath $MsixPath)) {
    throw "MSIX not found: $MsixPath"
}

$res = Join-Path $PSScriptRoot '..\res'
New-Item -ItemType Directory -Force -Path $res | Out-Null
$out = Join-Path $res 'claude-logo.png'

$zip = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path $MsixPath))
try {
    $entry = $zip.Entries | Where-Object { $_.FullName -eq 'assets/Square44x44Logo.targetsize-256.png' } | Select-Object -First 1
    if (-not $entry) {
        $entry = $zip.Entries | Where-Object { $_.FullName -match 'Square44x44Logo.*256.*\.png$' } | Select-Object -First 1
    }
    if (-not $entry) { throw "Logo asset not found in MSIX" }
    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $out, $true)
} finally {
    $zip.Dispose()
}

Write-Host "Extracted $out"
Write-Host "Note: the Claude logo belongs to Anthropic; it is not covered by this repo's MIT license."
& (Join-Path $PSScriptRoot 'make-icon.ps1')
