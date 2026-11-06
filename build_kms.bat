@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
set OPENSSL_ROOT_DIR=C:\Karunya\KITS\KMS\vcpkg\installed\x64-windows
set PATH=C:\Karunya\KITS\KMS\vcpkg\installed\x64-windows\bin;%PATH%
cmake --build %~dp0build

