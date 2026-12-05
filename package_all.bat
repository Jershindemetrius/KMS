@echo off
setlocal enabledelayedexpansion

echo ======================================================================
echo   Karunya Monitoring System (KMS) - Multi-Platform Packaging Tool
echo ======================================================================
echo.

:: 1. Dynamic Visual Studio Discovery via vswhere
set "VS_PATH="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VS_PATH=%%i"
    )
)

if "!VS_PATH!"=="" (
    if exist "C:\Program Files\Microsoft Visual Studio\18\Community" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\18\Community"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Community" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Community"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Professional"
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise" set "VS_PATH=C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
)

if exist "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat" (
    call "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat"
) else if exist "!VS_PATH!\Common7\Tools\VsDevCmd.bat" (
    call "!VS_PATH!\Common7\Tools\VsDevCmd.bat" -arch=x64
) else (
    echo [WARN] Visual Studio environment script not found. Using existing PATH.
)

set "CMAKE_BIN=!VS_PATH!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "NINJA_BIN=!VS_PATH!\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
if exist "!CMAKE_BIN!" set "PATH=!CMAKE_BIN!;!NINJA_BIN!;!PATH!"

set "ROOT_DIR=%~dp0"
cd /d "%ROOT_DIR%"

echo [1/4] Configuring KMS CMake Project (Standalone Release Mode with Static CRT)...
cmake.exe -B out/build/x64-release -G "Ninja" -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="%NINJA_BIN%\ninja.exe"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] CMake configuration failed!
    exit /b %ERRORLEVEL%
)

echo.
echo [2/4] Compiling Core Components, Server, Console, Agent, CertGen, and Uninstaller in Release mode...
cmake.exe --build out/build/x64-release --target kms-server kms-console kms-agent kms-certgen kms-uninstall kms_unit_tests
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Compilation of main targets failed!
    exit /b %ERRORLEVEL%
)

echo.
echo [3/4] Building Self-Contained Windows Setup Wizard with Embedded Payloads...
cmake.exe --build out/build/x64-release --target kms-setup
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Compilation of setup wizard failed!
    exit /b %ERRORLEVEL%
)

echo.
echo [4/4] Generating Output Installer Artifacts in out/installer/...
if not exist "out\installer" mkdir "out\installer"

copy /y "out\build\x64-release\apps\kms-tools\kms-setup.exe" "out\installer\KMS-Setup-1.0.0-Windows.exe" >nul

echo.
echo [*] Building Apple macOS DMG and Application Bundle (Apple Silicon ^& Universal)...
python installer\macos\build_dmg.py

echo.
echo [*] Building Linux Debian/Ubuntu (.deb) and Standalone (.run) Packages...
python installer\linux\build_deb.py

echo.
echo ======================================================================
echo   KMS Multi-Platform Installers Successfully Built:
echo     [Windows]       : out\installer\KMS-Setup-1.0.0-Windows.exe  (~5.0 MB Self-Contained)
echo     [macOS Silicon] : out\installer\KMS-Setup-1.0.0-macOS-AppleSilicon.dmg (Apple Disk Image)
echo     [macOS App]     : out\installer\KMS.app (Application Bundle)
echo     [Linux DEB]     : out\installer\KMS-1.0.0-Linux-x86_64.deb (Debian/Ubuntu)
echo     [Linux RUN]     : out\installer\KMS-Setup-1.0.0-Linux.run (Universal Script)
echo ======================================================================
echo.
exit /b 0
