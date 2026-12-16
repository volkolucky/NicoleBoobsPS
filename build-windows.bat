@echo off
setlocal
cd /d "%~dp0"
where cmake >nul 2>nul || (echo Install CMake and Visual Studio 2022 with Desktop development with C++. & exit /b 1)
cmake -S . -B build -A x64
if errorlevel 1 exit /b 1
cmake --build build --config Release
if errorlevel 1 exit /b 1
copy /y "build\Release\nicoleboobsPS.exe" "nicoleboobsPS.exe" >nul
if errorlevel 1 exit /b 1
echo Build complete: nicoleboobsPS.exe
