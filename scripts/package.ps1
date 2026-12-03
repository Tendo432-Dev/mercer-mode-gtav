#requires -Version 5.1
<#
.SYNOPSIS
    Builds the release zip (release\out\PrototypeGTA-Bridge-<version>.zip) from the built files.

.DESCRIPTION
    Run scripts\fetch-deps.ps1 and scripts\build.ps1 first. The zip mirrors the repo's layout, so the same
    scripts (Install, Uninstall, Start-Bridge) work from it unchanged. No game files are included.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$version = (Get-Content -LiteralPath (Join-Path $root 'VERSION')).Trim()
$name = "PrototypeGTA-Bridge-$version"
$stage = Join-Path $root "release\out\$name"
$zip = Join-Path $root "release\out\$name.zip"

$files = @(
    'dist\gta_bridge.asi', 'dist\ProtoCompositor.asi', 'dist\prototype_headless.dll',
    'gta_compositor\shaders\ProtoPassthrough.fx',
    'third_party\ReShade.fxh', 'third_party\ReShadeUI.fxh', 'third_party\ultimate-asi-loader\winmm.dll',
    'scripts\Start-Bridge.ps1', 'scripts\Install.ps1', 'scripts\Uninstall.ps1',
    'LICENSE', 'CHANGELOG.md', 'THIRD_PARTY_NOTICES.md', 'VERSION'
)
$files += Get-ChildItem -LiteralPath (Join-Path $root 'release\baseline') -Recurse -File |
          ForEach-Object { $_.FullName.Substring($root.Length + 1) }

# No shipped binary may carry a path from the build machine (a PDB path under C:\Users\<name>\ gives away the
# Windows user name): ASCII and UTF-16LE, any case. The build links with /PDBALTPATH:%_PDB% for this.
$latin1 = [System.Text.Encoding]::GetEncoding(28591)
$needles = @('\Users\', ((('\Users\').ToCharArray() | ForEach-Object { "$_`0" }) -join ''))
foreach ($file in $files | Where-Object { $_ -match '\.(asi|dll|exe)$' }) {
    $from = Join-Path $root $file
    if (-not (Test-Path -LiteralPath $from)) { continue }   # reported as missing below
    $text = $latin1.GetString([System.IO.File]::ReadAllBytes($from))
    foreach ($needle in $needles) {
        $at = $text.IndexOf($needle, [System.StringComparison]::OrdinalIgnoreCase)
        if ($at -ge 0) { throw "$file contains a path under \Users\ at byte $at (rebuild with scripts\build.ps1; see /PDBALTPATH in CMakeLists.txt)." }
    }
}

if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
foreach ($file in $files) {
    $from = Join-Path $root $file
    if (-not (Test-Path -LiteralPath $from)) { throw "Missing $file (fetch-deps / build first)." }
    $to = Join-Path $stage $file
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
    Copy-Item -LiteralPath $from -Destination $to
}
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination (Join-Path $stage 'README.md')
# Double-click wrappers.
Set-Content -LiteralPath (Join-Path $stage 'Install.cmd') -Encoding ASCII -Value `
    '@powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\Install.ps1" %*', '@pause'
Set-Content -LiteralPath (Join-Path $stage 'Uninstall.cmd') -Encoding ASCII -Value `
    '@powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\Uninstall.ps1" %*', '@pause'

if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
# Not Compress-Archive: on Windows PowerShell 5.1 it writes entry names with backslashes (release test, 12-02:
# `unzip` warned, and 7-Zip / Linux / macOS tools unpack them as flat files named "dist\gta_bridge.asi"). The zip
# spec wants forward slashes.
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$stageFull = (Resolve-Path -LiteralPath $stage).Path.TrimEnd('\')
$archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in Get-ChildItem -LiteralPath $stageFull -Recurse -File | Sort-Object FullName) {
        $entry = $file.FullName.Substring($stageFull.Length + 1).Replace('\', '/')
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry,
                                                                              [System.IO.Compression.CompressionLevel]::Optimal)
    }
} finally {
    $archive.Dispose()
}
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
Write-Host ("{0} ({1:N0} bytes) sha256 {2}" -f $zip, (Get-Item -LiteralPath $zip).Length, $hash) -ForegroundColor Green
