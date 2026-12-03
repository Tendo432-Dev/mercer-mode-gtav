#requires -Version 5.1
<#
.SYNOPSIS
    Reproducibly fetches the third-party dependencies for the bridge:
      * nlohmann/json (single header)
      * ScriptHookV SDK (headers + ScriptHookV.lib)

.DESCRIPTION
    Downloads into third_party/. Existing files are overwritten with -Force.
    The ScriptHookV download requires a browser-like Referer header; the
    endpoint returns an HTML error page otherwise.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\fetch-deps.ps1
#>
[CmdletBinding()]
param(
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$root = Split-Path -Parent $PSScriptRoot
$thirdParty = Join-Path $root 'third_party'
$jsonDir = Join-Path $thirdParty 'nlohmann'
$jsonOut = Join-Path $jsonDir 'json.hpp'

New-Item -ItemType Directory -Force -Path $jsonDir | Out-Null

# --- nlohmann/json ---------------------------------------------------------
$jsonUrl = 'https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp'
$jsonSha256 = '9BEA4C8066EF4A1C206B2BE5A36302F8926F7FDC6087AF5D20B417D0CF103EA6'   # v3.11.3 single_include/json.hpp
if ($Force -or -not (Test-Path -LiteralPath $jsonOut)) {
    Write-Host "Downloading nlohmann/json -> $jsonOut"
    $jsonTmp = Join-Path $env:TEMP 'nlohmann-json.hpp'
    Invoke-WebRequest -Uri $jsonUrl -OutFile $jsonTmp -UseBasicParsing
    $got = (Get-FileHash -LiteralPath $jsonTmp -Algorithm SHA256).Hash
    if ($got -ne $jsonSha256) { Remove-Item -LiteralPath $jsonTmp -Force; throw "nlohmann/json hash mismatch: $got (expected $jsonSha256)." }
    Move-Item -LiteralPath $jsonTmp -Destination $jsonOut -Force
} else {
    Write-Host "nlohmann/json already present (use -Force to refresh)."
}
Write-Host ("  json.hpp: {0:N0} bytes" -f (Get-Item -LiteralPath $jsonOut).Length)

# --- ScriptHookV SDK -------------------------------------------------------
$sdkUrl = 'https://www.dev-c.com/files/ScriptHookV_SDK_1.0.617.1a.zip'
$sdkDir = Join-Path $thirdParty 'sdk'
$zipPath = Join-Path $env:TEMP 'ScriptHookV_SDK.zip'
# Pinned: the files of SDK 1.0.617.1a the build uses (the zip itself was not kept, so its own hash is not known).
# Checked after extracting, before anything is copied into third_party\sdk.
$sdkSha256 = [ordered]@{
    'inc\enums.h'         = '4E61B13B6F7B20B4ACFF3B66DAACC4BD620781B639F03ECCF0BE8F029B9786BB'
    'inc\main.h'          = '724ED65803A07E7BA8D49E34684EC1F8C15B72BB63707A1396D1E29E5B60893E'
    'inc\nativeCaller.h'  = 'DD192A996BAB0F0C13B714CED42EE38FEE230815C19CFAB4A05E245CD48340FB'
    'inc\natives.h'       = '9C59D0D369E87EB5C390621516E37008FBD40C3D78ED6F735694F79DDD523088'
    'inc\types.h'         = '3AFC0E24A3D1B45BDAF61F21AD67E37BC46234320C006A2BB5AB7E7EB0AC404C'
    'lib\ScriptHookV.lib' = '51D120A4E3ED62839E6F33EDEBBD1DBA95DCEB5BB70E9B03EB6492BC8E452F92'
}

if ($Force -or -not (Test-Path -LiteralPath (Join-Path $sdkDir 'lib\ScriptHookV.lib'))) {
    Write-Host 'Downloading ScriptHookV SDK...'
    $headers = @{
        'Referer'    = 'https://www.dev-c.com/gtav/scripthookv/'
        'User-Agent' = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36'
        'Accept'     = 'application/zip,application/octet-stream,*/*'
    }
    Invoke-WebRequest -Uri $sdkUrl -OutFile $zipPath -Headers $headers -UseBasicParsing

    $bytes = [System.IO.File]::ReadAllBytes($zipPath)
    if ($bytes.Length -lt 5 -or $bytes[0] -ne 0x50 -or $bytes[1] -ne 0x4B) {
        throw "ScriptHookV SDK download was not a ZIP (got $($bytes.Length) bytes). The endpoint may have changed."
    }

    $extractDir = Join-Path $env:TEMP 'ScriptHookV_SDK_extract'
    if (Test-Path -LiteralPath $extractDir) { Remove-Item -LiteralPath $extractDir -Recurse -Force }
    Expand-Archive -LiteralPath $zipPath -DestinationPath $extractDir -Force
    foreach ($file in $sdkSha256.Keys) {
        $path = Join-Path $extractDir $file
        $got = if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash } else { 'missing' }
        if ($got -ne $sdkSha256[$file]) { throw "ScriptHookV SDK $file hash mismatch: $got (expected $($sdkSha256[$file]))." }
    }

    if (Test-Path -LiteralPath $sdkDir) { Remove-Item -LiteralPath $sdkDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $sdkDir | Out-Null
    Copy-Item -Path (Join-Path $extractDir 'inc') -Destination (Join-Path $sdkDir 'inc') -Recurse
    Copy-Item -Path (Join-Path $extractDir 'lib') -Destination (Join-Path $sdkDir 'lib') -Recurse
    Write-Host "  SDK installed -> $sdkDir"
} else {
    Write-Host 'ScriptHookV SDK already present (use -Force to refresh).'
}

# --- Ultimate ASI Loader (x86), Prototype's loader for the guest -------------
# Pinned: v10.0.2 (2026-10-27), MIT, github.com/ThirteenAG/Ultimate-ASI-Loader. Its universal proxy goes into
# Prototype's folder as winmm.dll (Prototype's own binkw32.dll may already be another mod's proxy) and loads
# prototype_headless.asi there.
$ualUrl = 'https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/download/v10.0.2/Ultimate-ASI-Loader-NoPDB.zip'
$ualSha256 = 'C8CB367641DE962CB10BE44786359A23BE013C4F96962EB8120FF237F1561139'
$ualDir = Join-Path $thirdParty 'ultimate-asi-loader'
$ualOut = Join-Path $ualDir 'winmm.dll'
if ($Force -or -not (Test-Path -LiteralPath $ualOut)) {
    Write-Host 'Downloading Ultimate ASI Loader v10.0.2 (x86)...'
    $ualZip = Join-Path $env:TEMP 'Ultimate-ASI-Loader-NoPDB.zip'
    Invoke-WebRequest -Uri $ualUrl -OutFile $ualZip -UseBasicParsing
    $got = (Get-FileHash -LiteralPath $ualZip -Algorithm SHA256).Hash
    if ($got -ne $ualSha256) { throw "Ultimate ASI Loader zip hash mismatch: $got (expected $ualSha256)." }
    $ualExtract = Join-Path $env:TEMP 'Ultimate-ASI-Loader-extract'
    if (Test-Path -LiteralPath $ualExtract) { Remove-Item -LiteralPath $ualExtract -Recurse -Force }
    Expand-Archive -LiteralPath $ualZip -DestinationPath $ualExtract -Force
    New-Item -ItemType Directory -Force -Path $ualDir | Out-Null
    Copy-Item -LiteralPath (Join-Path $ualExtract 'dinput8.dll') -Destination $ualOut -Force
    Write-Host "  loader installed -> $ualOut"
} else {
    Write-Host 'Ultimate ASI Loader already present (use -Force to refresh).'
}

Write-Host 'Dependencies ready.'
