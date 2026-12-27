@echo off
setlocal
cd /d "%~dp0"
where pwsh.exe >nul 2>nul
if errorlevel 1 (
  echo PowerShell 7 is needed. Install it with:  winget install Microsoft.PowerShell
  pause
  exit /b 3
)
pwsh.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\Build-All.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
