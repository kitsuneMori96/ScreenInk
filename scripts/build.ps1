<#
.SYNOPSIS
    Reproducible developer loop for ScreenInk: check, test, lint and build.

.DESCRIPTION
    Prepares the toolchain environment (Blood on PATH, BLOOD_CC, MSVC include/lib variables from
    installed x64 tools or vcvars64.bat) and then runs the selected tasks from the repository root. Blood's `ui` package
    compiles a Windows C shell, so test/build need the MSVC environment even for pure-logic tests.

    Toolchain discovery order:
      Blood:  -Blood parameter, $env:BLOOD_EXE, `blood` on PATH, $env:BLOOD_HOME\bin,
              D:\soft\SDK\blood\bin, %LOCALAPPDATA%\Programs\Blood\bin, %USERPROFILE%\.blood\bin
      Clang:  $env:BLOOD_CC, `clang.exe` on PATH, %ProgramFiles%\LLVM\bin, D:\soft\SDK\llvm_admin\LLVM\bin
      MSVC:   existing INCLUDE/LIB, vswhere, well-known Build Tools / Visual Studio paths

.PARAMETER Task
    all (default), check, test, pen, lint, build, or run. `all` = check, test, lint, build.
    pen compiles and runs only the native pen regression with Clang.
    quick builds a dev executable without GUI subsystem or icon processing.

.PARAMETER Dev
    Build with `--dev` (-O0, keeps dbg output). Applies to build/run.

.PARAMETER OutFile
    Build output. The quick task defaults to a separate executable in the system temp directory.

.PARAMETER TestFilter
    Blood test name substring. Only valid with -Task test.

.EXAMPLE
    pwsh -NoProfile -File scripts/build.ps1
    pwsh -NoProfile -File scripts/build.ps1 -Task test
#>
[CmdletBinding()]
param(
    [ValidateSet('all', 'check', 'test', 'pen', 'lint', 'build', 'quick', 'run')]
    [string]$Task = 'all',
    [string]$Blood = '',
    [string]$OutFile = '',
    [switch]$Dev,
    [ValidateNotNullOrEmpty()][string]$TestFilter
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$clock = [Diagnostics.Stopwatch]::StartNew()
if ($TestFilter -and $Task -ne 'test') { throw '-TestFilter requires -Task test' }
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot

function Find-Executable {
    param([string[]]$Candidates, [string]$Label)
    foreach ($c in $Candidates) {
        if ([string]::IsNullOrWhiteSpace($c)) { continue }
        if (Test-Path -LiteralPath $c -PathType Leaf) { return (Resolve-Path -LiteralPath $c).Path }
    }
    $cmd = Get-Command $Label -ErrorAction SilentlyContinue
    if ($null -ne $cmd) { return $cmd.Source }
    return $null
}

# --- Blood -------------------------------------------------------------------------------------
$bloodCandidates = @(
    $Blood,
    $env:BLOOD_EXE,
    $(if ($env:BLOOD_HOME) { Join-Path $env:BLOOD_HOME 'bin\blood.exe' }),
    'D:\soft\SDK\blood\bin\blood.exe',
    $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin\blood.exe' }),
    $(if ($env:USERPROFILE) { Join-Path $env:USERPROFILE '.blood\bin\blood.exe' })
)
$bloodExe = Find-Executable -Candidates $bloodCandidates -Label 'blood.exe'
if (-not $bloodExe -and $Task -ne 'pen') {
    throw 'Blood was not found. Install Blood 0.0.25 and put its bin directory on PATH, or pass -Blood <path-to-blood.exe>.'
}
if ($bloodExe) {
    $bloodDir = Split-Path -Parent $bloodExe
    if (($env:PATH -split ';') -notcontains $bloodDir) { $env:PATH = "$bloodDir;$env:PATH" }
}

# --- Clang (BLOOD_CC) ---------------------------------------------------------------------------
$clangCandidates = @(
    $env:BLOOD_CC,
    $(if (${env:ProgramFiles}) { Join-Path ${env:ProgramFiles} 'LLVM\bin\clang.exe' }),
    'D:\soft\SDK\llvm_admin\LLVM\bin\clang.exe'
)
$clangExe = Find-Executable -Candidates $clangCandidates -Label 'clang.exe'
if (-not $clangExe) {
    throw 'clang.exe was not found. Install LLVM/Clang and set BLOOD_CC to clang.exe (or put clang on PATH).'
}
$clangDir = Split-Path -Parent $clangExe
$env:BLOOD_CC = $clangExe
if (($env:PATH -split ';') -notcontains $clangDir) { $env:PATH = "$clangDir;$env:PATH" }

# --- MSVC environment (needed when linking the ui package C shell) -------------------------------
function Initialize-X64Tools([string]$vcvars) {
    # Only use the unambiguous stock layout. Leave custom SDK selection to vcvars.
    if ($env:WindowsSDKVersion -or $env:WindowsSdkDir -or $env:VCToolsVersion -or
        $env:VCToolsInstallDir -or $env:INCLUDE -or $env:LIB -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { return $false }
    $aux = Split-Path -Parent $vcvars
    $vc = Split-Path -Parent (Split-Path -Parent $aux)
    $versionFile = Join-Path $aux 'Microsoft.VCToolsVersion.default.txt'
    $sdk = Get-ItemPropertyValue 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' KitsRoot10 -ErrorAction SilentlyContinue
    if (!$sdk -or !(Test-Path -LiteralPath $versionFile)) { return $false }
    $versions = @(Get-ChildItem -LiteralPath "$sdk\Include" -Directory -ErrorAction SilentlyContinue | Where-Object Name -Match '^10\.0\.\d+\.\d+$')
    if ($versions.Count -ne 1) { return $false }
    $ver = $versions[0].Name
    $toolVer = [IO.File]::ReadAllText($versionFile).Trim()
    $tools = "$vc\Tools\MSVC\$toolVer"
    $bin = "$tools\bin\Hostx64\x64"
    $sdkBin = "$sdk\bin\$ver\x64"
    $inc = $versions[0].FullName
    $lib = "$sdk\Lib\$ver"
    foreach ($file in "$bin\link.exe", "$sdkBin\rc.exe", "$tools\include\vcruntime.h", "$tools\lib\x64\libcmt.lib",
        "$inc\um\windows.h", "$inc\shared\winapifamily.h", "$inc\ucrt\stdio.h", "$lib\um\x64\kernel32.lib", "$lib\ucrt\x64\ucrt.lib") {
        if (![IO.File]::Exists($file)) { return $false }
    }
    $env:VCINSTALLDIR = "$vc\"
    $env:VCToolsInstallDir = "$tools\"
    $env:VCToolsVersion = $toolVer
    $env:WindowsSdkDir = $sdk
    $env:WindowsSDKVersion = "$ver\"
    $env:UCRTVersion = $ver
    $env:INCLUDE = "$tools\include;$inc\ucrt;$inc\um;$inc\shared;$inc\winrt;$inc\cppwinrt"
    $env:LIB = "$tools\lib\x64;$lib\ucrt\x64;$lib\um\x64"
    $env:PATH = "$bin;$sdkBin;$env:PATH"
    return $true
}

function Import-VcVars([string]$vcvars) {
    $vcEnvLines = & cmd.exe /d /c "call `"$vcvars`" >nul 2>&1 && set"
    if ($LASTEXITCODE -ne 0) { throw "Failed to load the MSVC environment from $vcvars" }
    $keep = @('INCLUDE', 'LIB', 'LIBPATH', 'PATH', 'WindowsSdkDir', 'WindowsSDKVersion', 'VCToolsInstallDir', 'VCToolsVersion', 'UCRTVersion', 'VCINSTALLDIR')
    foreach ($line in $vcEnvLines) {
        $eq = $line.IndexOf('=')
        if ($eq -le 0) { continue }
        $name = $line.Substring(0, $eq)
        if ($keep -contains $name) {
            Set-Item -Path "env:$name" -Value $line.Substring($eq + 1)
        }
    }
}

if ($Task -notin 'check','lint','pen' -and -not ($env:INCLUDE -and $env:LIB)) {
    $msvcTimer = [Diagnostics.Stopwatch]::StartNew()
    $vcvarsCandidates = New-Object System.Collections.Generic.List[string]
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
        if ($installPath) {
            $vcvarsCandidates.Add((Join-Path $installPath 'VC\Auxiliary\Build\vcvars64.bat'))
        }
    }
    $vcvarsCandidates.Add('D:\soft\BuildTools\VC\Auxiliary\Build\vcvars64.bat')
    foreach ($edition in 'Enterprise', 'Professional', 'Community', 'BuildTools') {
        $vcvarsCandidates.Add("C:\Program Files\Microsoft Visual Studio\2022\$edition\VC\Auxiliary\Build\vcvars64.bat")
        $vcvarsCandidates.Add("C:\Program Files (x86)\Microsoft Visual Studio\2022\$edition\VC\Auxiliary\Build\vcvars64.bat")
    }
    $vcvars = $vcvarsCandidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if (-not $vcvars) {
        throw 'vcvars64.bat was not found. Install Visual Studio Build Tools with the C++ workload, or run this script from a Developer PowerShell where INCLUDE and LIB are already set.'
    }
    if (Initialize-X64Tools $vcvars) {
        $method = 'x64'
    } else {
        Import-VcVars $vcvars
        $method = 'vcvars64'
    }
    Write-Host ('[time] MSVC ({0}, included in setup): {1:N3}s' -f $method, $msvcTimer.Elapsed.TotalSeconds)
    # vcvars prepends its own PATH entries and can drop our tool directories; restore them.
    $prefix = @($bloodDir, $clangDir)
    $env:PATH = (($prefix + ($env:PATH -split ';') | Select-Object -Unique) -join ';')
}

# --- Task runner --------------------------------------------------------------------------------
function Invoke-Blood {
    param([string[]]$Arguments)
    Write-Host "> blood $($Arguments -join ' ')"
    $timer = [Diagnostics.Stopwatch]::StartNew()
    & $bloodExe @Arguments
    Write-Host ('[time] {0}: {1:N3}s' -f $Arguments[0], $timer.Elapsed.TotalSeconds)
    if ($LASTEXITCODE -ne 0) {
        throw "blood $($Arguments[0]) failed with exit code $LASTEXITCODE"
    }
}

function Invoke-ProjectLint {
    $files = @(Get-ChildItem -LiteralPath $repoRoot,"$repoRoot/core" -Filter '*.blood' -File |
        ForEach-Object { [IO.Path]::GetRelativePath($repoRoot, $_.FullName).Replace('\', '/') } | Sort-Object)
    if ($files.Count -eq 0) { throw 'No .blood files found to lint.' }
    Invoke-Blood -Arguments (@('lint') + $files)
}

# --- Windows exe icon ---------------------------------------------------------------------------
# Blood has no manifest field for a Windows icon resource, so after linking we embed
# `assets/screenink.ico` with the Win32 resource-update API: each image becomes RT_ICON
# (id 1..N) and the directory becomes RT_GROUP_ICON (id 101, the id `win/icon_win.c` loads).
if ($Task -in 'all','build' -and -not ('ScreenInkExeIcon' -as [type])) {
    $iconSource = @'
using System;
using System.IO;
using System.Runtime.InteropServices;

public static class ScreenInkExeIcon {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr BeginUpdateResourceW(string fileName, bool deleteExisting);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr type, IntPtr name, ushort language, byte[] data, uint size);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EndUpdateResourceW(IntPtr hUpdate, bool discard);

    const int RT_ICON = 3;
    const int RT_GROUP_ICON = 14;
    const ushort LANG = 0x0409;
    const int GROUP_ICON_ID = 101;

    static byte[] Slice(byte[] src, int offset, int count) {
        byte[] dst = new byte[count];
        Buffer.BlockCopy(src, offset, dst, 0, count);
        return dst;
    }

    public static void Embed(string exePath, string icoPath) {
        byte[] ico = File.ReadAllBytes(icoPath);
        if (ico.Length < 6) throw new InvalidDataException("ico too small");
        int reserved = BitConverter.ToUInt16(ico, 0);
        int type = BitConverter.ToUInt16(ico, 2);
        int count = BitConverter.ToUInt16(ico, 4);
        if (reserved != 0 || type != 1 || count <= 0) throw new InvalidDataException("not an .ico file");
        if (6 + count * 16 > ico.Length) throw new InvalidDataException("truncated ico directory");

        byte[] group = new byte[6 + count * 14];
        Buffer.BlockCopy(ico, 0, group, 0, 6);
        IntPtr h = BeginUpdateResourceW(exePath, false);
        if (h == IntPtr.Zero) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error(), "BeginUpdateResource failed");
        bool ok = true;
        try {
            for (int i = 0; i < count; i++) {
                int e = 6 + i * 16;
                byte w = ico[e], hgt = ico[e + 1], colors = ico[e + 2];
                ushort planes = BitConverter.ToUInt16(ico, e + 4);
                ushort bits = BitConverter.ToUInt16(ico, e + 6);
                int bytesInRes = BitConverter.ToInt32(ico, e + 8);
                int offset = BitConverter.ToInt32(ico, e + 12);
                if (offset < 0 || bytesInRes < 0 || offset + bytesInRes > ico.Length) throw new InvalidDataException("bad ico entry");
                byte[] image = Slice(ico, offset, bytesInRes);
                ushort id = (ushort)(i + 1);
                if (!UpdateResourceW(h, new IntPtr(RT_ICON), new IntPtr(id), LANG, image, (uint)image.Length)) {
                    throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error(), "UpdateResource RT_ICON failed");
                }
                int g = 6 + i * 14;
                group[g] = w; group[g + 1] = hgt; group[g + 2] = colors; group[g + 3] = 0;
                BitConverter.GetBytes(planes).CopyTo(group, g + 4);
                BitConverter.GetBytes(bits).CopyTo(group, g + 6);
                BitConverter.GetBytes(bytesInRes).CopyTo(group, g + 8);
                BitConverter.GetBytes(id).CopyTo(group, g + 12);
            }
            if (!UpdateResourceW(h, new IntPtr(RT_GROUP_ICON), new IntPtr(GROUP_ICON_ID), LANG, group, (uint)group.Length)) {
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error(), "UpdateResource RT_GROUP_ICON failed");
            }
        } catch {
            ok = false;
            throw;
        } finally {
            if (!EndUpdateResourceW(h, !ok)) {
                if (ok) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error(), "EndUpdateResource failed");
            }
        }
    }
}
'@
    # Roslyn compilation costs ~0.5s per run, so reuse an assembly keyed by the C# source hash.
    $iconHash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($iconSource))).Substring(0, 16)
    $iconDll = Join-Path ([IO.Path]::GetTempPath()) "ScreenInkExeIcon-$iconHash.dll"
    $loaded = $false
    if (Test-Path -LiteralPath $iconDll -PathType Leaf) {
        try {
            Add-Type -Path $iconDll
            $loaded = $true
        } catch {
            # Missing or corrupt cache entry: rebuild below.
        }
    }
    if (-not $loaded) {
        $tempDll = "$iconDll.$PID.tmp.dll"
        try {
            Add-Type -TypeDefinition $iconSource -OutputAssembly $tempDll -OutputType Library
            Move-Item -LiteralPath $tempDll -Destination $iconDll -Force
            Add-Type -Path $iconDll
        } catch {
            Remove-Item -LiteralPath $tempDll -ErrorAction SilentlyContinue
            # Cache directory is read-only or raced by another build: compile in memory.
            Add-Type -TypeDefinition $iconSource
        }
    }
}

function Set-ExeIcon {
    param([string]$ExePath, [string]$IcoPath)
    [ScreenInkExeIcon]::Embed($ExePath, $IcoPath)
    Write-Host "> embedded icon $([System.IO.Path]::GetFileName($IcoPath)) -> $([System.IO.Path]::GetFileName($ExePath))"
}

# Blood 0.0.25 links a console-subsystem PE (`Subsystem = 3`), which spawns a console window
# when screenink.exe is started outside a terminal. That would steal focus from the page the
# overlay annotates (and break page binding). Flip the PE optional-header Subsystem field to
# Windows GUI (`2`) after linking; the CRT entry point still calls `main`.
function Set-GuiSubsystem {
    param([string]$ExePath)
    $fs = [System.IO.File]::Open($ExePath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite)
    try {
        $br = New-Object System.IO.BinaryReader($fs)
        $fs.Position = 0x3C
        $peOff = $br.ReadInt32()
        $fs.Position = $peOff
        $sig = $br.ReadUInt32()
        if ($sig -ne 0x00004550) { throw "not a PE file: $ExePath" }
        $optOff = $peOff + 4 + 20
        $fs.Position = $optOff
        $magic = $br.ReadUInt16()
        if ($magic -ne 0x10B -and $magic -ne 0x20B) { throw "unknown PE optional header magic 0x$($magic.ToString('X'))" }
        $subOff = $optOff + 68
        $fs.Position = $subOff
        $sub = $br.ReadUInt16()
        if ($sub -ne 2) {
            $fs.Position = $subOff
            $bw = New-Object System.IO.BinaryWriter($fs)
            $bw.Write([uint16]2)
            $bw.Flush()
            Write-Host "> PE subsystem $sub -> 2 (Windows GUI)"
        }
    } finally { $fs.Dispose() }
}

if ($Task -eq 'quick') {
    $Dev = $true
    if (-not $OutFile) { $OutFile = Join-Path ([IO.Path]::GetTempPath()) 'ScreenInk-dev.exe' }
}
if (-not $OutFile) { $OutFile = Join-Path $repoRoot 'screenink.exe' }

# Blood's default x64 output uses AVX, unavailable on the Surface Go 4415Y.
if (-not $env:BLOOD_CPU) { $env:BLOOD_CPU = 'generic' }
Write-Host "Blood CPU: $env:BLOOD_CPU"
$tasks = if ($Task -eq 'all') { @('check', 'test', 'lint', 'build') } elseif ($Task -eq 'quick') { 'build' } else { $Task }
Write-Host "Blood: $bloodExe"
Write-Host "Clang: $clangExe"
Write-Host "Tasks: $($tasks -join ', ')"
Write-Host ('[time] setup: {0:N3}s' -f $clock.Elapsed.TotalSeconds)

if ($Task -eq 'pen') {
    # Clang discovers the Windows SDK directly for this standalone C test.
    $tmp = [IO.Directory]::CreateTempSubdirectory('ScreenInk-')
    Push-Location -LiteralPath $tmp.FullName
    try {
        & $clangExe -std=c11 (Join-Path $repoRoot 'tests/pen_drag.c') -o ScreenInk-pen-test.exe -luser32 -lgdi32
        if ($LASTEXITCODE) { throw "pen compile failed: $LASTEXITCODE" }
        & .\ScreenInk-pen-test.exe
        if ($LASTEXITCODE) { throw "pen regression failed: $LASTEXITCODE" }
        & $clangExe -std=c11 -DNOMINMAX (Join-Path $repoRoot 'tests/ink_tiles.c') -o ScreenInk-tile-test.exe -luser32
        if ($LASTEXITCODE) { throw "tile compile failed: $LASTEXITCODE" }
        & .\ScreenInk-tile-test.exe
        if ($LASTEXITCODE) { throw "tile regression failed: $LASTEXITCODE" }
    } finally {
        Remove-Item -LiteralPath '.\ScreenInk-tile-test.exe' -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath '.\ScreenInk-pen-test.exe' -ErrorAction SilentlyContinue
        Pop-Location
        $tmp.Delete()
    }
    Write-Host ('OK: pen ({0:N3}s)' -f $clock.Elapsed.TotalSeconds)
    return
}

# Fresh clones have no .blood package cache; package.lock requires provenance receipts, so
# fetch dependencies once before the first check/test/build.
if (-not (Test-Path -LiteralPath (Join-Path $repoRoot '.blood'))) {
    Invoke-Blood -Arguments @('pkg', 'fetch')
}

foreach ($t in $tasks) {
    switch ($t) {
        'check' { Invoke-Blood -Arguments @('check') }
        'test'  {
            $testArgs = @('test')
            if ($TestFilter) { $testArgs += @('-k', $TestFilter) }
            Invoke-Blood -Arguments $testArgs
        }
        'lint'  { Invoke-ProjectLint }
        'build' {
            $buildArgs = @('build', 'screenink.main', '-o', $OutFile)
            if ($Dev) { $buildArgs = @('build', 'screenink.main', '--dev', '-o', $OutFile) }
            Invoke-Blood -Arguments $buildArgs
            if ($Task -eq 'quick') { continue }
            Set-GuiSubsystem -ExePath $OutFile
            $ico = Join-Path $repoRoot 'assets\screenink.ico'
            if (Test-Path -LiteralPath $ico -PathType Leaf) {
                Set-ExeIcon -ExePath $OutFile -IcoPath $ico
            }
        }
        'run' {
            $runArgs = @('run', 'screenink.main')
            if ($Dev) { $runArgs = @('run', 'screenink.main', '--dev') }
            Invoke-Blood -Arguments $runArgs
        }
    }
}

Write-Host ('[time] total: {0:N3}s' -f $clock.Elapsed.TotalSeconds)
Write-Host "OK: $($tasks -join ', ')"
