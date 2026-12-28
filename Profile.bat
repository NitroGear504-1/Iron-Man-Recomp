@echo off
rem Plays the game and notes in captures what it does while it is slow.
set IRONMAN_SLOW_FRAMES=2
call "%~dp0Play.bat" %*
