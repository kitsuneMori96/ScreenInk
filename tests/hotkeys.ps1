# Interactive Win32 integration test. Run with ScreenInk closed.
$ErrorActionPreference = 'Stop'
if (Get-Process screenink -ErrorAction Ignore) { throw 'Close ScreenInk first' }
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class InkKeys {
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h,int cmd);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls,IntPtr name);
    [DllImport("user32.dll", SetLastError=true)] public static extern bool RegisterHotKey(IntPtr h,int id,uint mods,uint vk);
    [DllImport("user32.dll")] public static extern bool UnregisterHotKey(IntPtr h,int id);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h,uint msg,int id,int data);
    [DllImport("user32.dll")] public static extern int GetWindowLongW(IntPtr h,int index);
    public static bool Taken(uint mods,uint vk) {
        if (RegisterHotKey(IntPtr.Zero,101,mods,vk)) {
            if (!UnregisterHotKey(IntPtr.Zero,101)) throw new Exception("probe cleanup");
            return false;
        }
        if (Marshal.GetLastWin32Error()!=1409) throw new Exception("probe failed");
        return true;
    }
}
'@
function CheckMode($drawing) {
    $p.Refresh()
    $h = $p.MainWindowHandle
    if (!$h -or (([InkKeys]::GetWindowLongW($h,-20) -band 32) -eq 0) -ne $drawing) { throw 'unexpected overlay style' }
    foreach ($vk in 65,66,69,27,49,50,51,52,53,54,219,221,90,89) {
        $mods = if ($vk -in 90,89) { 2 } else { 0 }
        if ([InkKeys]::Taken($mods,$vk) -ne $drawing) { throw "drawing=$drawing vk=$vk" }
    }
}
function SwitchMode($key,$drawing) {
    if (![InkKeys]::PostMessageW($p.MainWindowHandle,0x312,$key,0)) { throw 'post failed' }
    Start-Sleep -Milliseconds 300
    CheckMode $drawing
}
$exe = Join-Path $PSScriptRoot '../screenink.exe'
$p = Start-Process $exe -PassThru
try {
    Start-Sleep -Seconds 3
    CheckMode $false
    $second = Start-Process $exe -PassThru
    try {
        if (!$second.WaitForExit(2000) -or $second.ExitCode -ne 0) { throw 'duplicate launch' }
    } finally { if (!$second.HasExited) { $second.Kill() } }
    if (![InkKeys]::Taken(6,69) -or [InkKeys]::Taken(12,69)) { throw 'eraser modifiers' }
    SwitchMode 1 $true
    SwitchMode 23 $false
    SwitchMode 7 $true
    SwitchMode 7 $false
    SwitchMode 5 $true
    SwitchMode 1 $false
    $tray = [InkKeys]::FindWindowW('ScreenInkTrayWindowClass',0)
    if (!$tray -or ![InkKeys]::PostMessageW($tray,0x8051,1,0x202)) { throw 'tray toggle failed' }
    Start-Sleep -Milliseconds 300
    CheckMode $true
    $h = $p.MainWindowHandle
    if (![InkKeys]::ShowWindowAsync($h,0)) { throw 'hide failed' }
    Start-Sleep -Milliseconds 500
    if ([InkKeys]::Taken(0,65) -or [InkKeys]::Taken(0,27)) { throw 'hidden overlay captured keys' }
    if (![InkKeys]::ShowWindowAsync($h,4)) { throw 'show failed' }
    Start-Sleep -Milliseconds 300
    CheckMode $false
    if (![InkKeys]::RegisterHotKey(0,102,0,65)) { throw 'cannot reserve A' }
    try {
        SwitchMode 1 $true
    } finally { [void][InkKeys]::UnregisterHotKey(0,102) }
    if ([InkKeys]::Taken(0,65)) { throw 'unexpected retry before lifecycle event' }
    SwitchMode 23 $false
    SwitchMode 1 $true
    CheckMode $true
    SwitchMode 23 $false
    'hotkeys OK'
} finally { if (!$p.HasExited) { $p.Kill() } }
