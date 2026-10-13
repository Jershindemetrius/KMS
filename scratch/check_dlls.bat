@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
echo === LIBPQ.DLL DEPENDENTS ===
dumpbin /dependents "C:\Program Files\PostgreSQL\16\bin\libpq.dll" | findstr /i ".dll"
