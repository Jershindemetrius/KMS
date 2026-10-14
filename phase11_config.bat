@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >NUL 2>&1
set CMAKE_BIN=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
cd /d C:\Karunya\KITS\KMS
"%CMAKE_BIN%" -S . -B build_phase11 -G Ninja -DCMAKE_BUILD_TYPE=Release
echo CONFIG_EXIT:%ERRORLEVEL%
