<#
.SYNOPSIS
    Reproducible developer loop for ScreenInk: check, test, lint and build.

.DESCRIPTION
    Prepares the toolchain environment (Blood on PATH, BLOOD_CC, MSVC include/lib variables from
    vcvars64.bat) and then runs the selected tasks from the repository root. Blood's `ui` package
    compiles a Windows C shell, so test/build need the MSVC environment even for pure-logic tests.

    Toolchain discovery order:
      Blood:  -Blood parameter, $env:BLOOD_EXE, `blood` on PATH, $env:BLOOD_HOME\bin,
              %LOCALAPPDATA%\Programs\Blood\bin, %USERPROFILE%\.blood\bin
      Clang:  $env:BLOOD_CC, `clang.exe` on PATH, %ProgramFiles%\LLVM\bin, D:\soft\SDK\llvm_admin\LLVM\bin
      MSVC:   existing INCLUDE/LIB, vswhere, well-known Build Tools / Visual Studio paths

.PARAMETER Task
    all (default), check, test, lint, build, or run. `all` = check, test, lint, build.

.PARAMETER Dev
    Build with `--dev` (-O0, keeps dbg output). Applies to build/run.

.PARAMETER OutFile
    Output executable for build/run. Defaults to <repo>\screenink.exe.

.EXAMPLE
    pwsh -NoProfile -File scripts/build.ps1
    pwsh -NoProfile -File scripts/build.ps1 -Task test
#>
[CmdletBinding()]
param(
    [ValidateSet('all', 'check', 'test', 'lint', 'build', 'run')]
    [string]$Task = 'all',
    [string]$Blood = '',
    [string]$OutFile = '',
    [switch]$Dev
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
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
    $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin\blood.exe' }),
    $(if ($env:USERPROFILE) { Join-Path $env:USERPROFILE '.blood\bin\blood.exe' })
)
$bloodExe = Find-Executable -Candidates $bloodCandidates -Label 'blood.exe'
if (-not $bloodExe) {
    throw 'Blood was not found. Install Blood 0.0.22 and put its bin directory on PATH, or pass -Blood <path-to-blood.exe>.'
}
$bloodDir = Split-Path -Parent $bloodExe
if (($env:PATH -split ';') -notcontains $bloodDir) { $env:PATH = "$bloodDir;$env:PATH" }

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
if (-not ($env:INCLUDE -and $env:LIB)) {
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
    $vcEnvLines = & cmd.exe /c "call `"$vcvars`" >nul 2>&1 && set"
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
    # vcvars prepends its own PATH entries and can drop our tool directories; restore them.
    $prefix = @($bloodDir, $clangDir)
    $env:PATH = (($prefix + ($env:PATH -split ';') | Select-Object -Unique) -join ';')
}

# --- Task runner --------------------------------------------------------------------------------
function Invoke-Blood {
    param([string[]]$Arguments)
    Write-Host "> blood $($Arguments -join ' ')"
    & $bloodExe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "blood $($Arguments[0]) failed with exit code $LASTEXITCODE"
    }
}

function Invoke-ProjectLint {
    $files = Get-ChildItem -LiteralPath $repoRoot -Filter '*.blood' -File | Sort-Object Name | ForEach-Object { $_.Name }
    if ($files.Count -eq 0) { throw 'No .blood files found to lint.' }
    Invoke-Blood -Arguments (@('lint') + $files)
}

if (-not $OutFile) { $OutFile = Join-Path $repoRoot 'screenink.exe' }

$tasks = if ($Task -eq 'all') { @('check', 'test', 'lint', 'build') } else { @($Task) }
Write-Host "Blood: $bloodExe"
Write-Host "Clang: $clangExe"
Write-Host "Tasks: $($tasks -join ', ')"

# Fresh clones have no .blood package cache; package.lock requires provenance receipts, so
# fetch dependencies once before the first check/test/build.
if (-not (Test-Path -LiteralPath (Join-Path $repoRoot '.blood'))) {
    Invoke-Blood -Arguments @('pkg', 'fetch')
}

foreach ($t in $tasks) {
    switch ($t) {
        'check' { Invoke-Blood -Arguments @('check') }
        'test'  { Invoke-Blood -Arguments @('test') }
        'lint'  { Invoke-ProjectLint }
        'build' {
            $buildArgs = @('build', 'screenink.main', '-o', $OutFile)
            if ($Dev) { $buildArgs = @('build', 'screenink.main', '--dev', '-o', $OutFile) }
            Invoke-Blood -Arguments $buildArgs
        }
        'run' {
            $runArgs = @('run', 'screenink.main')
            if ($Dev) { $runArgs = @('run', 'screenink.main', '--dev') }
            Invoke-Blood -Arguments $runArgs
        }
    }
}

Write-Host "OK: $($tasks -join ', ')"
