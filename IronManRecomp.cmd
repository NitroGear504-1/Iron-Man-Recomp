@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "ROOT=%~dp0"
set "GAME="
set "DATA=%RECOMPLAUNCHER_DATA%"
set "PREPARE="
:args
if "%~1"=="" goto run
if /I "%~1"=="--prepare" set "PREPARE=-Prepare" & shift & goto args
if /I "%~1"=="--play" shift & goto args
if /I "%~1"=="--game" set "GAME=%~2" & shift & shift & goto args
if /I "%~1"=="--data" set "DATA=%~2" & shift & shift & goto args
if /I "%~1"=="--game=%~1" goto badargs
for /f "tokens=1,* delims==" %%A in ("%~1") do (
  if /I "%%A"=="--game" set "GAME=%%B"
  if /I "%%A"=="--data" set "DATA=%%B"
)
shift
goto args
:run
if not defined GAME (
  echo wrong-input game Choose your complete extracted Iron Man game folder.
  exit /b 2
)
if not defined DATA set "DATA=%LOCALAPPDATA%\IronManRecomp"
if defined PREPARE echo progress 0.01 Starting local preparation
where pwsh.exe >nul 2>nul
if errorlevel 1 (
  echo Missing PowerShell 7. Install it and retry.
  exit /b 3
)
pwsh.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%ROOT%scripts\Play.ps1" %PREPARE% -GameRoot "%GAME%" -DataRoot "%DATA%"
set "EXITCODE=%ERRORLEVEL%"
if defined PREPARE if not "%EXITCODE%"=="0" echo Preparation failed with code %EXITCODE%. See the log folder under "%DATA%\logs".
exit /b %EXITCODE%
:badargs
echo Invalid launcher arguments. Use --prepare or --play with --game=PATH and --data=PATH.
exit /b 2
