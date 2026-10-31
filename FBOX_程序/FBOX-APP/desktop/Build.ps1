param(
    [string]$CacheRoot = 'D:\Desktop\Project\Log-Cache',
    [string]$QtRoot = 'C:\Qt\6.12.0\msvc2022_64',
    [string]$VcVars = 'F:\VS Studio\Community\VC\Auxiliary\Build\vcvars64.bat',
    [string]$CMake = 'C:\Qt\Tools\CMake_64\bin\cmake.exe',
    [string]$Ninja = 'C:\Qt\Tools\Ninja\ninja.exe'
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $CacheRoot | Out-Null
$physicalCache=(Resolve-Path -LiteralPath $CacheRoot).Path.TrimEnd('\')
$createdMapping=$false
$env:TEMP=$CacheRoot; $env:TMP=$CacheRoot
# Reuse the stable short build path without leaving a temporary drive mounted.
if($physicalCache -ne 'Z:') {
    if(-not ('FboxBuildDrive' -as [type])) {
        Add-Type 'using System; using System.Text; using System.Runtime.InteropServices; public static class FboxBuildDrive { [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] public static extern uint QueryDosDevice(string name, StringBuilder target, int size); }'
    }
    $target=[Text.StringBuilder]::new(1024)
    [void][FboxBuildDrive]::QueryDosDevice('Z:', $target, $target.Capacity)
    if(!(Test-Path 'Z:\')) {
        & subst.exe Z: $physicalCache
        if($LASTEXITCODE -ne 0){throw 'Cannot map external build cache to Z:'}
        $createdMapping=$true
        $CacheRoot='Z:\'
    } elseif($target.ToString() -eq "\??\$physicalCache") {
        $CacheRoot='Z:\'
    } else {
        throw 'Z: is occupied by another volume. Pass an explicit unused build cache path after resolving the mapping.'
    }
}
try {
$env:TEMP=$CacheRoot; $env:TMP=$CacheRoot
$env:FBOX_SOURCE=$PSScriptRoot; $env:FBOX_BUILD=Join-Path $CacheRoot 'FBOX-qt-build'
$env:FBOX_QT=$QtRoot; $env:FBOX_VCVARS=$VcVars; $env:FBOX_CMAKE=$CMake; $env:FBOX_NINJA=$Ninja
# Environment arguments preserve Unicode paths through cmd and avoid command interpolation.
$helper=Join-Path $CacheRoot 'FBOX-build-desktop.cmd'
@'
@echo off
call "%FBOX_VCVARS%"
if errorlevel 1 exit /b 1
"%FBOX_CMAKE%" -S "%FBOX_SOURCE%" -B "%FBOX_BUILD%" -G Ninja "-DCMAKE_MAKE_PROGRAM=%FBOX_NINJA%" "-DCMAKE_PREFIX_PATH=%FBOX_QT%" -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
"%FBOX_CMAKE%" --build "%FBOX_BUILD%"
exit /b %errorlevel%
'@ | Set-Content -LiteralPath $helper -Encoding ascii
& cmd.exe /d /c "`"$helper`""
if($LASTEXITCODE -ne 0){throw 'Desktop build failed'}
$env:PATH="$QtRoot\bin;"+$env:PATH
& (Join-Path (Split-Path $CMake) 'ctest.exe') --test-dir $env:FBOX_BUILD --output-on-failure
if($LASTEXITCODE -ne 0){throw 'Protocol tests failed'}
} finally {
    if($createdMapping){ & subst.exe Z: /D }
}
