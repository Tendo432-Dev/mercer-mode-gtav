#requires -Version 5.1
<#
.SYNOPSIS
    Orchestrates the dual-engine GTA V <-> Prototype pass-through bridge.

.DESCRIPTION
    Host/guest startup, mirroring the Universal Modder Minecraft x GTA V passthrough
    run sequence (GTA V host first, guest second):

    1. Validates the game install paths and the built artifacts.
    2. Deploys gta_bridge.asi into the GTA V root folder (next to dinput8.dll) and
       disables BattlEye for this offline story-mode session.
    3. Launches GTA V (the HOST; Steam AppID 271590) and waits for it to reach Story
       Mode and for the ASI/bridge to load.
    4. Launches Prototype 2009 (the GUEST; Steam AppID 10150) and injects
       prototype_headless.dll via classic Win32 remote-thread injection, after
       verifying the DLL/process architectures match.
    5. Polls ws://127.0.0.1:8080 until the injected server is accepting, then waits
       for the GTA client to connect.

    Robustness: the startup order is NOT a protocol dependency. GTA's ASI is a
    reconnecting WebSocket client and Prototype hosts the server, so either game may
    be started first and either may be restarted without restarting the other. When a
    game is already running, this script leaves it alone and just waits/connects.
    The host/guest roles and the real Prototype -> GTA state pipeline are unchanged.

.PARAMETER GtaPath
    GTA V install directory. gta_bridge.asi is copied here.

.PARAMETER PrototypePath
    Prototype install directory containing prototypef.exe.

.PARAMETER UseSteam
    Launch both games through Steam URIs instead of direct executables.

.PARAMETER Port
    IPC TCP port. Must match the compiled-in default (8080).

.PARAMETER GtaOnly
    Deploy, start GTA V and stop there: the GTA plugin starts Prototype and the bridge itself
    once story mode is up (gta_autostart.txt).

.PARAMETER NoDeploy
    Skip copying gta_bridge.asi into the GTA V folder.

.PARAMETER AutoLoadSave
    Best-effort: after injecting the background DLL, focus the Prototype window
    and send a keyboard sequence so the user does not have to load a save by
    hand. The default sequence is a single ENTER (Prototype's main menu selects
    "Continue" by default, which resumes the most recent save). Tune with
    -AutoLoadKeys / -AutoLoadDelaySec / -AutoLoadRepeat for other menus.

.PARAMETER AutoLoadKeys
    SendKeys sequence used by -AutoLoadSave. Examples: '{ENTER}', '{DOWN}{ENTER}',
    'c' (if the menu uses letter shortcuts).

.PARAMETER AutoLoadDelaySec
    Seconds to wait after injection before sending the keys, so the main menu has
    time to finish loading.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1 -AutoLoadSave
#>
[CmdletBinding()]
param(
    [string]$GtaPath = 'C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto V',
    [string]$PrototypePath = 'C:\Program Files (x86)\Steam\steamapps\common\Prototype',
    [string]$GtaExe = 'GTA5.exe',
    [string]$PrototypeExe = 'prototypef.exe',
    [string]$PrototypeProcessName = 'prototypef',
    [string]$GtaProcessName = 'GTA5',
    [int]$Port = 8080,
    [int]$ConnectTimeoutSec = 90,
    [int]$ProcessWaitSec = 120,
    [int]$StoryModeTimeoutSec = 420,
    [int]$PeerTimeoutSec = 60,
    [switch]$UseSteam = $true,
    [switch]$NoDeploy,
    [switch]$NoStoryModeWait,
    [switch]$SkipGtaLaunch,
    [switch]$SkipPrototypeLaunch,
    [switch]$GtaOnly,
    [switch]$AutoLoadSave,
    [string]$AutoLoadKeys = '{ENTER}',
    [int]$AutoLoadDelaySec = 25,
    [int]$AutoLoadRepeat = 1,
    [int]$AutoLoadRepeatDelayMs = 3000,
    # Developer fallback: inject the DLL with injector32.exe instead of letting the ASI loader load it.
    [switch]$Inject
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot

# The game folders: as passed, else where Install.ps1 found them (install-manifest.json), else in Steam's libraries.
# GTA's own start of this script (gta_autostart.txt) passes none, and the defaults above are only Steam's first
# library - a game on another drive was "not found".
function Find-SteamGame([string]$folder, [string]$exe) {
    $steam = $null
    foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
        try { $steam = (Get-ItemProperty -Path $key -ErrorAction Stop).SteamPath; if ($steam) { break } } catch {}
        try { $steam = (Get-ItemProperty -Path $key -ErrorAction Stop).InstallPath; if ($steam) { break } } catch {}
    }
    $libraries = @()
    if ($steam) {
        $libraries += $steam
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) {
                $libraries += $m.Groups[1].Value -replace '\\\\', '\'
            }
        }
    }
    foreach ($library in ($libraries | Select-Object -Unique)) {
        $candidate = Join-Path $library ("steamapps\common\" + $folder)
        if (Test-Path -LiteralPath (Join-Path $candidate $exe)) { return $candidate }
    }
    return $null
}
$installed = $null
$manifestFile = Join-Path $root 'install-manifest.json'
if (Test-Path -LiteralPath $manifestFile) {
    try { $installed = Get-Content -LiteralPath $manifestFile -Raw | ConvertFrom-Json } catch { $installed = $null }
}
if (-not $PSBoundParameters.ContainsKey('GtaPath')) {
    if ($installed -and $installed.gtaPath -and (Test-Path -LiteralPath $installed.gtaPath)) { $GtaPath = $installed.gtaPath }
    elseif (-not (Test-Path -LiteralPath (Join-Path $GtaPath $GtaExe))) {
        $found = Find-SteamGame 'Grand Theft Auto V' $GtaExe
        if ($found) { $GtaPath = $found }
    }
}
if (-not $PSBoundParameters.ContainsKey('PrototypePath')) {
    if ($installed -and $installed.prototypePath -and (Test-Path -LiteralPath $installed.prototypePath)) { $PrototypePath = $installed.prototypePath }
    elseif (-not (Test-Path -LiteralPath (Join-Path $PrototypePath $PrototypeExe))) {
        $found = Find-SteamGame 'Prototype' $PrototypeExe
        if ($found) { $PrototypePath = $found }
    }
}
$distDir = Join-Path $root 'dist'
$dllPath = Join-Path $distDir 'prototype_headless.dll'
$asiPath = Join-Path $distDir 'gta_bridge.asi'
$loaderPath = Join-Path $root 'third_party\ultimate-asi-loader\winmm.dll'
$sessionMarker = 'prototype_bridge_session.txt'
$bridgeArgs = @('nofocus', 'NoSleepOnLostFocus', 'Level=empty_e3', 'NoFELoadingPrompt')

# The guest goes into Prototype's folder as an ASI plugin, with Ultimate ASI Loader as winmm.dll (Prototype's
# binkw32.dll may already be another mod's proxy). Copied only when it changed; Prototype must be closed.
function Deploy-Guest {
    if (-not (Test-Path -LiteralPath $dllPath)) { throw "Missing $dllPath. Build first: scripts\build.ps1 -Component Prototype" }
    $pairs = @(,@($dllPath, (Join-Path $PrototypePath 'prototype_headless.asi')))
    # An ASI loader already there (Prototype's community fixes ship Ultimate ASI Loader as binkw32.dll) loads ours
    # too: no second one is added.
    $existing = foreach ($name in 'binkw32.dll', 'winmm.dll', 'dinput8.dll', 'd3d9.dll', 'dsound.dll', 'version.dll') {
        $file = Join-Path $PrototypePath $name
        if ((Test-Path -LiteralPath $file) -and ((Get-Item -LiteralPath $file).VersionInfo.ProductName -like '*Ultimate-ASI-Loader*')) { $name }
    }
    $ours = Join-Path $PrototypePath 'winmm.dll'
    $oursIsOurs = (Test-Path -LiteralPath $ours) -and (Test-Path -LiteralPath $loaderPath) -and
                  ((Get-FileHash -LiteralPath $ours).Hash -eq (Get-FileHash -LiteralPath $loaderPath).Hash)
    if (@($existing | Where-Object { $_ -ne 'winmm.dll' -or -not $oursIsOurs }).Count -gt 0) {
        Write-Host ("  Prototype already has an ASI loader ({0}); using it." -f ($existing -join ', ')) -ForegroundColor DarkGray
    } elseif (Test-Path -LiteralPath $loaderPath) {
        $pairs += ,@($loaderPath, (Join-Path $PrototypePath 'winmm.dll'))
    } elseif (-not (Test-Path -LiteralPath (Join-Path $PrototypePath 'winmm.dll'))) {
        throw "Missing the ASI loader ($loaderPath). Run scripts\fetch-deps.ps1 first."
    }
    foreach ($pair in $pairs) {
        $from = $pair[0]; $to = $pair[1]
        if ((Test-Path -LiteralPath $to) -and ((Get-FileHash -LiteralPath $from).Hash -eq (Get-FileHash -LiteralPath $to).Hash)) { continue }
        if ($from -eq $loaderPath) {
            # A winmm.dll that is not the loader (another mod's, or yours) is kept as winmm.dll.bridge-backup and put
            # back by Uninstall.ps1; the loader goes into install-manifest.json, so only a winmm.dll the bridge put
            # there is removed at uninstall.
            $backup = "$to.bridge-backup"
            if (-not (Test-Path -LiteralPath $to)) {
                Register-GuestFile -Added $to
            } elseif (-not (Test-Path -LiteralPath $backup)) {
                Copy-Item -LiteralPath $to -Destination $backup -Force
                Write-Host "  backed up your $to" -ForegroundColor DarkGray
                Register-GuestFile -Original $to -Backup $backup
            }
        }
        Copy-Item -LiteralPath $from -Destination $to -Force
        Write-Host ("  {0} -> {1}" -f (Split-Path -Leaf $from), $to)
    }
}

# Records a file the launcher adds to (or backs up in) Prototype's folder in Install.ps1's install-manifest.json, when
# there is one for this Prototype folder, so Uninstall.ps1 takes exactly that back.
function Register-GuestFile([string]$Added, [string]$Original, [string]$Backup) {
    if (-not $installed -or "$($installed.prototypePath)".TrimEnd('\') -ne $PrototypePath.TrimEnd('\')) { return }
    if ($Added -and -not (@($installed.added) -contains $Added)) {
        $installed.added = @($installed.added) + $Added
    }
    if ($Original -and @($installed.backups | Where-Object { $_.original -eq $Original }).Count -eq 0) {
        $installed.backups = @($installed.backups) + [pscustomobject]@{ original = $Original; backup = $Backup }
    }
    try {
        $installed | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $manifestFile -Encoding UTF8
    } catch {
        Write-Warning "Could not update install-manifest.json ($($_.Exception.Message)): Uninstall.ps1 may leave $Added$Original behind."
    }
}

# Prototype reads args.txt at start: the bridge's arguments (the empty level, keep running unfocused) are put
# there for this launch only, and the player's own args.txt is put back once the guest is up.
function Set-BridgeArgs {
    $argsFile = Join-Path $PrototypePath 'args.txt'
    $backup = Join-Path $PrototypePath 'args.txt.bridge-backup'
    if (-not (Test-Path -LiteralPath $backup)) {
        if (Test-Path -LiteralPath $argsFile) { Copy-Item -LiteralPath $argsFile -Destination $backup -Force }
        else { Set-Content -LiteralPath $backup -Value '' -Encoding ASCII }
    }
    Set-Content -LiteralPath $argsFile -Value $bridgeArgs -Encoding ASCII
    # The guest turns on only in a process started within 3 minutes of this marker.
    Set-Content -LiteralPath (Join-Path $PrototypePath $sessionMarker) -Value (Get-Date -Format o) -Encoding ASCII
}

function Restore-PlayerArgs {
    $argsFile = Join-Path $PrototypePath 'args.txt'
    $backup = Join-Path $PrototypePath 'args.txt.bridge-backup'
    if (-not (Test-Path -LiteralPath $backup)) { return }
    $saved = Get-Content -LiteralPath $backup -Raw
    if ([string]::IsNullOrWhiteSpace($saved)) { Remove-Item -LiteralPath $argsFile -Force -ErrorAction SilentlyContinue }
    else { Copy-Item -LiteralPath $backup -Destination $argsFile -Force }
    Remove-Item -LiteralPath $backup -Force
    Write-Host '  Your own args.txt is back in place.' -ForegroundColor DarkGray
}

# ===========================================================================
# Win32 interop (used only for target-architecture detection)
# ===========================================================================
if (-not ('BridgeInjector' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class BridgeInjector
{
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr OpenProcess(int access, bool inherit, int processId);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool IsWow64Process(IntPtr process, out bool wow64Process);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool CloseHandle(IntPtr handle);
}
'@
}

# ===========================================================================
# Helpers
# ===========================================================================
function Get-PEMachine {
    param([Parameter(Mandatory)][string]$Path)
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 0x40 -or $bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { return 'unknown' }
    $peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($peOffset -le 0 -or ($peOffset + 6) -ge $bytes.Length) { return 'unknown' }
    $machine = [BitConverter]::ToUInt16($bytes, $peOffset + 4)
    switch ($machine) {
        0x8664 { 'x64' }
        0x014C { 'x86' }
        default { 'unknown' }
    }
}

function Get-TargetArchitecture {
    param([Parameter(Mandatory)][int]$ProcessId)
    $handle = [BridgeInjector]::OpenProcess(0x0400, $false, $ProcessId)  # PROCESS_QUERY_INFORMATION
    if ($handle -eq [IntPtr]::Zero) {
        throw "OpenProcess failed for PID $ProcessId (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())). Try running elevated."
    }
    try {
        $wow64 = $false
        [void][BridgeInjector]::IsWow64Process($handle, [ref]$wow64)
        return $(if ($wow64) { 'x86' } else { 'x64' })
    }
    finally { [void][BridgeInjector]::CloseHandle($handle) }
}

function Invoke-DllInjection {
    param(
        [Parameter(Mandatory)][int]$ProcessId,
        [Parameter(Mandatory)][string]$DllPath
    )

    if (-not (Test-Path -LiteralPath $DllPath)) {
        throw "DLL not found: $DllPath"
    }

    # A same-bitness injector is required: a 64-bit injector cannot pass a valid
    # LoadLibraryA address into a 32-bit target.
    $dllArch = Get-PEMachine -Path $DllPath
    $targetArch = Get-TargetArchitecture -ProcessId $ProcessId
    Write-Host ("  Target PID {0} is {1}; DLL is {2}." -f $ProcessId, $targetArch, $dllArch)
    if ($dllArch -ne 'unknown' -and $dllArch -ne $targetArch) {
        $mismatch = ("Architecture mismatch: DLL is {0} but target is {1}. " +
                     "Rebuild with scripts\build.ps1.") -f $dllArch, $targetArch
        throw $mismatch
    }

    $injectorName = if ($targetArch -eq 'x86') { 'injector32.exe' } else { 'injector64.exe' }
    $injector = Join-Path $distDir $injectorName
    if (-not (Test-Path -LiteralPath $injector)) {
        throw "$injectorName not found in $distDir. Build first: scripts\build.ps1"
    }

    Write-Host ("  Running {0} ..." -f $injectorName)
    & $injector $ProcessId $DllPath
    if ($LASTEXITCODE -ne 0) {
        throw "Injection failed (injector exit code $LASTEXITCODE)."
    }
    Write-Host '  Injected successfully.' -ForegroundColor Green
}

function Deploy-Asi {
    if (-not (Test-Path -LiteralPath $asiPath)) {
        throw "Missing $asiPath. Build first: scripts\build.ps1 -Component GTA"
    }

    $target = Join-Path $GtaPath 'gta_bridge.asi'
    try {
        Copy-Item -LiteralPath $asiPath -Destination $target -Force -ErrorAction Stop
        Write-Host "Deployed gta_bridge.asi -> $target" -ForegroundColor Green
    } catch [System.IO.IOException] {
        # GTA V is running and has the ASI mapped; the already-deployed copy is fine.
        if (Test-Path -LiteralPath $target) {
            Write-Warning "gta_bridge.asi is currently loaded by a running GTA V; keeping the deployed copy."
        } else {
            throw
        }
    }

    # The ASI loader and ScriptHookV runtime must be present for the plugin to
    # load. dinput8.dll is the loader shipped with ScriptHookV.
    foreach ($dependency in @('dinput8.dll', 'ScriptHookV.dll')) {
        $depPath = Join-Path $GtaPath $dependency
        if (Test-Path -LiteralPath $depPath) {
            Write-Host ("  found {0}" -f $dependency) -ForegroundColor DarkGray
        } else {
            Write-Warning ("{0} is missing from {1}. Install ScriptHookV (which provides the ASI loader) or gta_bridge.asi will not load." -f $dependency, $GtaPath)
        }
    }
}

function Disable-GtaBattlEye {
    # Offline story-mode only. GTA V reads commandline.txt from its install folder.
    # We never automate the landing page (that could send input toward GTA Online).
    $commandline = Join-Path $GtaPath 'commandline.txt'
    $flag = '-nobattleye'
    try {
        if (Test-Path -LiteralPath $commandline) {
            $existing = Get-Content -LiteralPath $commandline -Raw
            if ($existing -notmatch 'nobattleye') {
                # On a line of its own: appended straight on it was glued to the last argument (no final newline).
                $prefix = if ($existing.Length -gt 0 -and -not $existing.EndsWith("`n")) { "`r`n" } else { '' }
                [System.IO.File]::AppendAllText($commandline, $prefix + $flag + "`r`n")
            }
        } else {
            Set-Content -LiteralPath $commandline -Value $flag -Encoding ASCII
        }
        Write-Host "BattlEye disabled for this offline story-mode launch (commandline.txt: $flag)" -ForegroundColor Green
    } catch {
        Write-Warning "Could not write commandline.txt ($($_.Exception.Message)); launch GTA with -nobattleye manually."
    }
}

function Test-TcpPort {
    param(
        [string]$TargetHost = '127.0.0.1',
        [Parameter(Mandatory)][int]$TargetPort,
        [int]$TimeoutMs = 750
    )
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $async = $client.BeginConnect($TargetHost, $TargetPort, $null, $null)
        if (-not $async.AsyncWaitHandle.WaitOne($TimeoutMs, $false)) { return $false }
        $client.EndConnect($async)
        return $true
    }
    catch { return $false }
    finally { $client.Close() }
}

function Wait-ForBridgePort {
    param([int]$TargetPort, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    Write-Host "Waiting for WebSocket server on 127.0.0.1:$TargetPort ..."
    while ((Get-Date) -lt $deadline) {
        if (Test-TcpPort -TargetPort $TargetPort) {
            Write-Host '  Port is active.' -ForegroundColor Green
            return $true
        }
        Start-Sleep -Milliseconds 500
    }
    return $false
}

function Wait-ForProcess {
    param([string]$Name, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $proc = Get-Process -Name $Name -ErrorAction SilentlyContinue |
                Sort-Object StartTime -Descending | Select-Object -First 1
        if ($proc) { return $proc }
        Start-Sleep -Milliseconds 500
    }
    return $null
}

function Start-GameBySteam {
    param([string]$AppId)
    Write-Host "Launching via Steam AppID $AppId ..."
    Start-Process "steam://rungameid/$AppId"
}

function Start-GameDirect {
    param([string]$Directory, [string]$Exe)
    $full = Join-Path $Directory $Exe
    if (-not (Test-Path -LiteralPath $full)) {
        throw "Executable not found: $full"
    }
    Write-Host "Launching $full ..."
    Start-Process -FilePath $full -WorkingDirectory $Directory
}

# Best-effort keyboard automation: focus Prototype, then send a key sequence so
# the main menu loads the most recent save without manual input. This is
# intentionally configurable because menu layouts/localisations vary.
function Invoke-AutoLoadSave {
    param(
        [Parameter(Mandatory)][int]$ProcessId,
        [int]$DelaySec,
        [string]$Keys,
        [int]$Repeat,
        [int]$RepeatDelayMs
    )

    Write-Host ''
    Write-Host ("Auto-load: waiting {0}s for the Prototype main menu to settle..." -f $DelaySec) -ForegroundColor Cyan
    Start-Sleep -Seconds $DelaySec

    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
    } catch {
        Write-Warning "System.Windows.Forms is unavailable; cannot send keys for auto-load."
        return
    }

    $wshell = New-Object -ComObject WScript.Shell
    $attempts = [Math]::Max(1, $Repeat)
    for ($i = 1; $i -le $attempts; $i++) {
        $activated = $false
        try { $activated = [bool]$wshell.AppActivate($ProcessId) } catch { $activated = $false }
        if (-not $activated) {
            Write-Warning ("Auto-load: could not focus Prototype (PID {0}). Is the window minimised?" -f $ProcessId)
            return
        }
        Start-Sleep -Milliseconds 500
        try {
            [System.Windows.Forms.SendKeys]::SendWait($Keys)
            Write-Host ("  sent keys '{0}' (attempt {1}/{2})" -f $Keys, $i, $attempts) -ForegroundColor Green
        } catch {
            Write-Warning ("Auto-load: SendKeys failed: {0}" -f $_.Exception.Message)
            return
        }
        if ($i -lt $attempts) { Start-Sleep -Milliseconds $RepeatDelayMs }
    }
}

# Reads a log file opened for shared read/write and returns the text appended after
# $FromLength once it matches $Pattern, or $null on timeout. Used to detect GTA
# Story Mode readiness without assuming startup order.
function Wait-ForLogPattern {
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string]$Pattern,
        [int]$TimeoutSec = 300,
        [long]$FromLength = 0
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if (Test-Path -LiteralPath $Path) {
            try {
                $len = (Get-Item -LiteralPath $Path).Length
                if ($len -gt $FromLength) {
                    $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open,
                                                 [System.IO.FileAccess]::Read,
                                                 [System.IO.FileShare]::ReadWrite)
                    try {
                        [void]$fs.Seek($FromLength, [System.IO.SeekOrigin]::Begin)
                        $count = [int]($fs.Length - $FromLength)
                        $buffer = New-Object byte[] $count
                        $read = $fs.Read($buffer, 0, $count)
                        $text = [System.Text.Encoding]::ASCII.GetString($buffer, 0, $read)
                        if ($text -match $Pattern) { return $text }
                    } finally { $fs.Close() }
                }
            } catch { }
        }
        Start-Sleep -Milliseconds 1000
    }
    return $null
}

# Waits for a TCP peer to be established on the bridge port (GTA client -> server).
function Wait-ForBridgePeer {
    param([int]$TargetPort, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $peer = Get-NetTCPConnection -LocalPort $TargetPort -State Established `
                    -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($peer) { return $true }
        Start-Sleep -Milliseconds 500
    }
    return $false
}

# ===========================================================================
# Main
# ===========================================================================
Write-Host '=== GTA V <-> Prototype bridge orchestrator ===' -ForegroundColor Cyan

# One start script at a time. The GTA plugin looks for this mutex before it starts a guest itself
# (gta_autostart.txt), so a run of this script and GTA's own start never both launch Prototype.
$startMutex = New-Object System.Threading.Mutex($false, 'Local\ProtoGtaBridgeStart')
Write-Host ("  GTA V     : {0}" -f $GtaPath)
Write-Host ("  Prototype : {0}" -f $PrototypePath)

# --- Validate build artifacts ---------------------------------------------
if (-not (Test-Path -LiteralPath $dllPath)) {
    throw "Missing $dllPath. Build first: scripts\build.ps1"
}
Write-Host ("  DLL arch  : {0} ({1})" -f (Get-PEMachine -Path $dllPath), $dllPath)

# --- Validate game paths ---------------------------------------------------
if (-not (Test-Path -LiteralPath $GtaPath)) {
    throw "GTA V directory not found: $GtaPath"
}
$gtaExeFull = Join-Path $GtaPath $GtaExe
if (-not (Test-Path -LiteralPath $gtaExeFull)) {
    throw "GTA V executable not found: $gtaExeFull"
}

if (-not (Test-Path -LiteralPath $PrototypePath)) {
    throw "Prototype directory not found: $PrototypePath"
}
$prototypeExeFull = Join-Path $PrototypePath $PrototypeExe
if (-not (Test-Path -LiteralPath $prototypeExeFull)) {
    # Retail Prototype ships prototypef.exe; fall back to any prototype*.exe.
    $candidate = Get-ChildItem -LiteralPath $PrototypePath -Filter 'prototype*.exe' -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -notmatch 'vcredist' } | Select-Object -First 1
    if (-not $candidate) {
        throw "Prototype executable not found in $PrototypePath (expected $PrototypeExe)."
    }
    $prototypeExeFull = $candidate.FullName
    $PrototypeExe = $candidate.Name
    $PrototypeProcessName = [System.IO.Path]::GetFileNameWithoutExtension($candidate.Name)
    Write-Host ("  resolved Prototype executable -> {0} (process '{1}')" -f $PrototypeExe, $PrototypeProcessName) -ForegroundColor DarkGray
}
Write-Host ("  prototype : {0}" -f $prototypeExeFull)

# --- Pre-flight: is an injected bridge server already up? ------------------
# Not fatal: an already-running server means the bridge is (or is about to be)
# live, so we join it instead of launching a second copy.
$portAlreadyUp = Test-TcpPort -TargetPort $Port
if ($portAlreadyUp) {
    # Only Prototype listening there is the bridge: another program on the port would take GTA's connection and
    # keep the bridge's server from opening.
    $owners = @(Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue |
                Select-Object -ExpandProperty OwningProcess -Unique)
    $others = @(foreach ($owner in $owners) {
        $proc = Get-Process -Id $owner -ErrorAction SilentlyContinue
        if (-not $proc) { "PID $owner" } elseif ($proc.ProcessName -ne $PrototypeProcessName) { "{0} (PID {1})" -f $proc.ProcessName, $owner }
    })
    if ($others.Count -gt 0) {
        $taken = "Port $Port on this PC is taken by another program: $($others -join ', '). The bridge needs it; close that program and run this again."
        Write-Warning $taken
        throw $taken
    }
    Write-Warning (("Port {0} is already in use - an injected Prototype bridge server is already running; " +
                    "skipping Prototype launch/injection and joining it.") -f $Port)
}

# --- 1. Deploy the ASI into the GTA V root + keep BattlEye off -------------
if (-not $NoDeploy) {
    Deploy-Asi
} else {
    Write-Host 'Skipping ASI deployment (-NoDeploy).' -ForegroundColor DarkGray
}
Disable-GtaBattlEye

# Starting GTA starts the rest: the plugin runs this script (for Prototype and the bridge only) once
# story mode is up. It finds the script through gta_autostart.txt. Written once; a file holding
# "0" is the user's "no" and is left alone.
$autostartFile = Join-Path $GtaPath 'gta_autostart.txt'
try {
    $autostartNow = if (Test-Path -LiteralPath $autostartFile) { "$(Get-Content -LiteralPath $autostartFile -Raw -Encoding UTF8)".Trim() } else { $null }
    if ($autostartNow -eq '0') {
        Write-Host 'GTA does not start Prototype by itself (gta_autostart.txt is 0).' -ForegroundColor DarkGray
    } elseif ($autostartNow -ne $PSCommandPath) {
        [System.IO.File]::WriteAllText($autostartFile, $PSCommandPath, (New-Object System.Text.UTF8Encoding($false)))
        Write-Host "GTA now starts Prototype and the bridge by itself in story mode (gta_autostart.txt -> $PSCommandPath)" -ForegroundColor Green
    }
} catch {
    Write-Warning "Could not write gta_autostart.txt ($($_.Exception.Message))."
}

$gtaLogPath = Join-Path $GtaPath 'gta_bridge.log'

# ===========================================================================
# 2. Launch GTA V (HOST) first
# ===========================================================================
$gtaLogFrom = 0
$gta = Get-Process -Name $GtaProcessName -ErrorAction SilentlyContinue |
       Sort-Object StartTime -Descending | Select-Object -First 1

if ($SkipGtaLaunch) {
    Write-Host 'Skipping GTA V launch (-SkipGtaLaunch).' -ForegroundColor DarkGray
} elseif ($gta) {
    Write-Host ("GTA V already running (PID {0}); joining it." -f $gta.Id) -ForegroundColor DarkGray
} else {
    # Only match readiness logged AFTER this point, so stale log lines don't pass.
    if (Test-Path -LiteralPath $gtaLogPath) {
        $gtaLogFrom = (Get-Item -LiteralPath $gtaLogPath).Length
    }
    if ($UseSteam) {
        Start-GameBySteam -AppId '271590'
    } else {
        Start-GameDirect -Directory $GtaPath -Exe $GtaExe
    }
    Write-Host 'Waiting for GTA V process...'
    $gta = Wait-ForProcess -Name $GtaProcessName -TimeoutSec $ProcessWaitSec
    if (-not $gta) {
        throw "GTA V process '$GtaProcessName' did not appear within $ProcessWaitSec s."
    }
    Write-Host ("  Found {0} (PID {1})." -f $gta.ProcessName, $gta.Id) -ForegroundColor Green
}

if ($GtaOnly) {
    Write-Host 'GTA V is starting. Pick Story Mode; the plugin starts Prototype and the bridge by itself (-GtaOnly).' -ForegroundColor Cyan
    return
}

# ===========================================================================
# 3. Wait for GTA Story Mode + bridge ASI ready
# ===========================================================================
if ($NoStoryModeWait) {
    Write-Host 'Skipping Story Mode wait (-NoStoryModeWait).' -ForegroundColor DarkGray
} else {
    Write-Host 'Waiting for GTA V Story Mode (pick Story Mode on the landing page)...' -ForegroundColor Cyan
    $hit = Wait-ForLogPattern -Path $gtaLogPath -Pattern 'story mode detected' `
        -TimeoutSec $StoryModeTimeoutSec -FromLength $gtaLogFrom
    if ($hit) {
        Write-Host '  GTA V is in Story Mode and the bridge ASI is live.' -ForegroundColor Green
    } else {
        Write-Warning (("Story Mode not detected within {0}s; continuing anyway " +
                        "(the bridge reconnects when it is ready).") -f $StoryModeTimeoutSec)
    }
}

# ===========================================================================
# 4. Launch Prototype (GUEST) second + inject the bridge server
# ===========================================================================
$prototype = Get-Process -Name $PrototypeProcessName -ErrorAction SilentlyContinue |
             Sort-Object StartTime -Descending | Select-Object -First 1

if ($portAlreadyUp) {
    Write-Host 'Prototype bridge server already running; skipping launch/injection.' -ForegroundColor DarkGray
} elseif ($SkipPrototypeLaunch) {
    Write-Host 'Skipping Prototype launch (-SkipPrototypeLaunch).' -ForegroundColor DarkGray
} elseif ($prototype -and -not $Inject) {
    throw ("Prototype is already running (PID {0}) without the bridge. Close it and run this again " +
           "(the bridge loads with Prototype at its start).") -f $prototype.Id
} elseif ($prototype) {
    Write-Host ("Prototype already running (PID {0}); injecting the bridge DLL." -f $prototype.Id) -ForegroundColor DarkGray
    Start-Sleep -Seconds 3
    Set-Content -LiteralPath (Join-Path $PrototypePath $sessionMarker) -Value (Get-Date -Format o) -Encoding ASCII
    Invoke-DllInjection -ProcessId $prototype.Id -DllPath $dllPath
    if ($AutoLoadSave) {
        Invoke-AutoLoadSave -ProcessId $prototype.Id -DelaySec $AutoLoadDelaySec `
            -Keys $AutoLoadKeys -Repeat $AutoLoadRepeat -RepeatDelayMs $AutoLoadRepeatDelayMs
    }
} else {
    if (-not $Inject) {
        Write-Host 'Preparing Prototype (the ASI loader loads the bridge) ...'
        Deploy-Guest
    }
    Set-BridgeArgs
    # Whatever fails from here on, the player's own args.txt goes back (else a later plain Prototype start would load
    # the bridge's empty level).
    trap { Restore-PlayerArgs; break }
    if ($UseSteam) {
        Start-GameBySteam -AppId '10150'
    } else {
        Start-GameDirect -Directory $PrototypePath -Exe $PrototypeExe
    }
    Write-Host 'Waiting for Prototype process...'
    $prototype = Wait-ForProcess -Name $PrototypeProcessName -TimeoutSec $ProcessWaitSec
    if (-not $prototype) {
        throw "Prototype process '$PrototypeProcessName' did not appear within $ProcessWaitSec s."
    }
    Write-Host ("  Found {0} (PID {1})." -f $prototype.ProcessName, $prototype.Id) -ForegroundColor Green

    if ($Inject) {
        # Give the engine a moment to finish initialising before injecting.
        Start-Sleep -Seconds 5
        Write-Host 'Injecting prototype_headless.dll ...'
        Invoke-DllInjection -ProcessId $prototype.Id -DllPath $dllPath
    }

    # Optionally load the most recent save automatically (best-effort).
    if ($AutoLoadSave) {
        Invoke-AutoLoadSave -ProcessId $prototype.Id -DelaySec $AutoLoadDelaySec `
            -Keys $AutoLoadKeys -Repeat $AutoLoadRepeat -RepeatDelayMs $AutoLoadRepeatDelayMs
    } else {
        Write-Host 'Auto-load disabled (pass -AutoLoadSave to drive the main menu).' -ForegroundColor DarkGray
    }
}

# ===========================================================================
# 5. Establish the bridge: wait for the server, then for the GTA client
# ===========================================================================
if (-not $portAlreadyUp) {
    $up = Wait-ForBridgePort -TargetPort $Port -TimeoutSec $ConnectTimeoutSec
    Restore-PlayerArgs
    if (-not $up) {
        throw "IPC port $Port never opened. Check prototype_headless.log in the game directory."
    }
}

if (Wait-ForBridgePeer -TargetPort $Port -TimeoutSec $PeerTimeoutSec) {
    Write-Host 'GTA V client connected to the Prototype bridge.' -ForegroundColor Green
} else {
    Write-Warning (("No GTA client connected within {0}s. Is GTA in Story Mode? " +
                    "It keeps reconnecting, so the link will come up when it is.") -f $PeerTimeoutSec)
}

Write-Host ''
Write-Host 'Bridge is live (GTA V host <-> Prototype guest). Real Mercer state flows while in gameplay.' -ForegroundColor Cyan
