@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "ROOT=%~dp0"
set "IRONMAN_LAUNCHER_GAME="
set "IRONMAN_LAUNCHER_DATA=%RECOMPLAUNCHER_DATA%"
set "MODE="
:args
if "%~1"=="" goto run
if /I "%~1"=="--prepare" goto prepare
if /I "%~1"=="--play" goto play
if /I "%~1"=="--game" goto game
if /I "%~1"=="--data" goto data
for /f "tokens=1,* delims==" %%A in ("%~1") do (
  if /I "%%A"=="--game" (
    set "IRONMAN_LAUNCHER_GAME=%%B"
    goto next
  )
  if /I "%%A"=="--data" (
    set "IRONMAN_LAUNCHER_DATA=%%B"
    goto next
  )
)
goto badargs
:prepare
set "MODE=-Prepare"
goto next
:play
set "MODE="
goto next
:game
if "%~2"=="" goto badargs
set "IRONMAN_LAUNCHER_GAME=%~2"
shift
goto next
:data
if "%~2"=="" goto badargs
set "IRONMAN_LAUNCHER_DATA=%~2"
shift
:next
shift
goto args
:run
where pwsh.exe >nul 2>nul
if errorlevel 1 (
  echo Missing PowerShell 7. Install x64 PowerShell 7.4+, add it to PATH and retry.
  exit /b 3
)
pwsh.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%ROOT%scripts\Play.ps1" -FromLauncher %MODE%
exit /b %ERRORLEVEL%
:badargs
echo Invalid launcher arguments. Use --prepare --game=PATH or --play, with optional --data=PATH.
exit /b 2
