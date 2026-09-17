@echo off
setlocal enabledelayedexpansion

echo ============================================================
echo   Karunya Monitoring System (KMS) - Windows Setup Builder
echo ============================================================
echo.

:: 1. Try finding Visual Studio via vswhere
set "VS_PATH="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VS_PATH=%%i"
    )
)

:: 2. Fallback to common Visual Studio paths if vswhere didn't resolve
if "!VS_PATH!"=="" (
    if exist "C:\Program Files\Microsoft Visual Studio\18\Community" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\18\Community"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Community" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Community"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Professional"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
)

:: 3. Initialize VS Developer Command Prompt Environment
if exist "!VS_PATH!\Common7\Tools\VsDevCmd.bat" (
    echo [*] Initializing Visual Studio Environment from: !VS_PATH!
    call "!VS_PATH!\Common7\Tools\VsDevCmd.bat" -arch=x64
) else if exist "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat" (
    echo [*] Initializing Visual C++ Environment from: !VS_PATH!
    call "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat"
) else (
    echo [WARN] Visual Studio environment script not found. Trying ambient PATH...
)

echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_installer.ps1" -BuildType Release

pause

