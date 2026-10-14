@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >NUL 2>&1
set CMAKE_BIN=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
cd /d C:\Karunya\KITS\KMS
"%CMAKE_BIN%" --build build_phase11 --config Release --target kms-certgen
echo BUILD_EXIT:%ERRORLEVEL%
