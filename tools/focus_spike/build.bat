@echo off
rem Build the focus_spike spike (Windows-only, Media Foundation, no FFmpeg/vcpkg).
rem Requires the Visual Studio 2022 developer environment (vcvars64.bat).
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1

cd /d %~dp0
if not exist build mkdir build
cd build

set CMAKE="C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
%CMAKE% -G "NMake Makefiles" ..
if errorlevel 1 exit /b 1

nmake
if errorlevel 1 exit /b 1

echo.
echo Build complete.
echo.
echo Run:
echo   cd build
echo   focus_spike.exe
