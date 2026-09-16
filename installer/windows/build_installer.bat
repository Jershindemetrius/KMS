@echo off
setlocal enabledelayedexpansion

echo ============================================================
echo   Karunya Monitoring System (KMS) - Windows Setup Builder
echo ============================================================

set "VS_DEVCMD=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat"
if exist "%VS_DEVCMD%" (
    call "%VS_DEVCMD%" -arch=x64
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_installer.ps1" -BuildType Release

pause
