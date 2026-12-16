@echo off
setlocal
cd /d "%~dp0"
if not exist "nicoleboobsPS.exe" (
  echo nicoleboobsPS.exe not found. Run build-windows.bat first.
  pause
  exit /b 1
)
set "BUNDLE=%~1"
if not defined BUNDLE set /p "BUNDLE=Full path to versions.bundle: "
set "BUNDLE=%BUNDLE:"=%"
if not exist "%BUNDLE%" (
  echo versions.bundle not found.
  pause
  exit /b 1
)
"%~dp0nicoleboobsPS.exe" "%~dp0world.json" "%BUNDLE%"
echo Server stopped.
pause
