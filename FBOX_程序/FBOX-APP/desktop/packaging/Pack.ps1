param(
    [string]$BuildDir = 'D:\Desktop\Project\Log-Cache\FBOX-qt-build',
    [string]$CacheRoot = 'D:\Desktop\Project\Log-Cache',
    [string]$QtRoot = 'C:\Qt\6.12.0\msvc2022_64',
    [string]$VcVars = 'F:\VS Studio\Community\VC\Auxiliary\Build\vcvars64.bat'
)
$ErrorActionPreference='Stop'
$stage=Join-Path $CacheRoot 'FBOX-desktop-runtime'
$pack=Join-Path $CacheRoot 'FBOX-desktop-package'
New-Item -ItemType Directory -Force -Path $stage,$pack | Out-Null
Copy-Item -LiteralPath (Join-Path $BuildDir 'FboxConsole.exe') -Destination $stage -Force
& "$QtRoot\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --compiler-runtime "$stage\FboxConsole.exe"
if($LASTEXITCODE -ne 0){throw 'Qt deployment failed'}
# App-local CRT makes the extracted Qt application work without a VC installer.
$vcRoot=Split-Path (Split-Path (Split-Path $VcVars))
$crt=Get-ChildItem (Join-Path $vcRoot 'Redist\MSVC') -Filter 'Microsoft.VC*.CRT' -Directory -Recurse | Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
if(!$crt){throw 'MSVC x64 runtime directory was not found'}
Copy-Item -Path (Join-Path $crt.FullName '*.dll') -Destination $stage -Force
Copy-Item -LiteralPath "$QtRoot\plugins\platforms\qoffscreen.dll" -Destination "$stage\platforms" -Force
Copy-Item -LiteralPath "$PSScriptRoot\NOTICE.txt" -Destination $stage -Force
$licenses=Join-Path $stage 'licenses'
New-Item -ItemType Directory -Force -Path $licenses | Out-Null
foreach($license in @('LGPL-3.0-only.txt','GPL-3.0-only.txt','Qt-GPL-exception-1.0.txt')) {
    $local=Join-Path $CacheRoot $license
    if(!(Test-Path -LiteralPath $local)) {
        Invoke-WebRequest "https://raw.githubusercontent.com/qt/qtbase/v6.12.0/LICENSES/$license" -OutFile $local
    }
    Copy-Item -LiteralPath $local -Destination $licenses -Force
}
Copy-Item -Path "$QtRoot\sbom\qtbase-6.12.0*.json","$QtRoot\sbom\qtconnectivity-6.12.0*.json","$QtRoot\sbom\qtserialport-6.12.0*.json" -Destination $licenses -Force
# Store relative paths and original bytes. Launcher hashes cached files before executing.
$payload=Join-Path $pack 'payload.bin'
$stream=[IO.File]::Create($payload)
$writer=[IO.BinaryWriter]::new($stream)
try {
    $files=@(Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName)
    $writer.Write([uint32]$files.Count)
    foreach($file in $files){
        $relative=[IO.Path]::GetRelativePath($stage,$file.FullName).Replace('\','/')
        $name=[Text.Encoding]::UTF8.GetBytes($relative);$bytes=[IO.File]::ReadAllBytes($file.FullName)
        $writer.Write([uint32]$name.Length);$writer.Write([uint32]$bytes.Length);$writer.Write($name);$writer.Write($bytes)
    }
} finally {$writer.Dispose()}
# Use escaped absolute resource paths; build helper contains no interpolated shell commands.
$resourcePath=$payload.Replace('\','\\')
"101 RCDATA `"$resourcePath`"" | Set-Content -LiteralPath "$pack\payload.rc" -Encoding unicode
$env:FBOX_VCVARS=$VcVars;$env:FBOX_PACK=$pack;$env:FBOX_LAUNCHER="$PSScriptRoot\Launcher.cpp"
$env:TEMP=$CacheRoot;$env:TMP=$CacheRoot
@'
@echo off
call "%FBOX_VCVARS%"
if errorlevel 1 exit /b 1
rc /nologo /fo "%FBOX_PACK%\payload.res" "%FBOX_PACK%\payload.rc"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /MT /utf-8 "%FBOX_LAUNCHER%" "%FBOX_PACK%\payload.res" /Fo"%FBOX_PACK%\Launcher.obj" /Fe"%FBOX_PACK%\FBOX.exe" /link /SUBSYSTEM:WINDOWS
exit /b %errorlevel%
'@ | Set-Content -LiteralPath "$pack\build-launcher.cmd" -Encoding ascii
& cmd.exe /d /c "`"$pack\build-launcher.cmd`""
if($LASTEXITCODE -ne 0){throw 'Single EXE launcher build failed'}
Get-FileHash -LiteralPath "$pack\FBOX.exe" -Algorithm SHA256
