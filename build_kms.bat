@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
set CMAKE_EXE=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
if not exist out\build\x64-release\build.ninja (
  echo [KMS] No existing configure output - configuring preset x64-release first...
  "%CMAKE_EXE%" --preset x64-release
  if errorlevel 1 exit /b 1
)
"%CMAKE_EXE%" --build out/build/x64-release --config Release -- -j 4
