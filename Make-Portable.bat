@echo off
setlocal
cd /d "%~dp0"
pwsh.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\Make-Portable.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
