#requires -Version 5.1
<#
.SYNOPSIS
    Float GTA V's real window (grcWindow) on top, without activating it.

.DESCRIPTION
    Pragmatic workaround (option C) for the unfocused-input gate: Prototype only
    consumes injected input while its window is focused, so run Prototype focused and
    keep GTA visible on top. This is done from OUTSIDE the game process (FindWindow by
    class only, no cross-process messages), so it cannot hang the game the way an
    in-game EnumWindows/GetWindowText did.

    Run after GTA is up. Use -Off to restore normal z-order.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\Set-GtaTopmost.ps1
    powershell -ExecutionPolicy Bypass -File scripts\Set-GtaTopmost.ps1 -Off
#>
[CmdletBinding()]
param([switch]$Off)

$ErrorActionPreference = 'Stop'

if (-not ('GtaTopmost' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class GtaTopmost {
    public delegate bool EnumProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc lpEnumFunc, IntPtr lParam);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)]
    public static extern int GetClassNameA(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);
    [DllImport("user32.dll")]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter,
                                           int X, int Y, int cx, int cy, uint uFlags);
    // Enumerate by class only (NO GetWindowText: that sends cross-process messages and
    // can block). Returns the first top-level window whose class is 'grcWindow'.
    public static IntPtr FindByClass(string want) {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l) {
            StringBuilder sb = new StringBuilder(64);
            GetClassNameA(h, sb, sb.Capacity);
            if (string.Equals(sb.ToString(), want, StringComparison.OrdinalIgnoreCase)) {
                found = h;
                return false;
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
}

$hwnd = [GtaTopmost]::FindByClass('grcWindow')
if ($hwnd -eq [IntPtr]::Zero) {
    Write-Warning "GTA window (class 'grcWindow') not found. Is GTA V running?"
    exit 1
}

# HWND_TOPMOST = -1, HWND_NOTOPMOST = -2
$after = if ($Off) { [IntPtr](-2) } else { [IntPtr](-1) }
# SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE = 0x2|0x1|0x10 = 0x13
[void][GtaTopmost]::SetWindowPos($hwnd, $after, 0, 0, 0, 0, 0x13)

if ($Off) { Write-Host "GTA window topmost: OFF" -ForegroundColor Green }
else      { Write-Host "GTA window topmost: ON (Prototype can stay focused underneath)" -ForegroundColor Green }
