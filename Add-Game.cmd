@echo off
rem Drag a game folder, its ZIP or its data.win onto this file.
if "%~1"=="" (echo Drag a game folder, its ZIP or its data.win onto this file.& pause & exit /b 1)
setlocal
cd /d "%~dp0"
for /f "delims=" %%i in ('wsl.exe --exec wslpath -a "%~1"') do set "GAME=%%i"
if not defined GAME (echo WSL Ubuntu is needed.& pause & exit /b 1)
wsl.exe --exec python3 tools/addgame.py "%GAME%" %2 %3 %4 %5 %6 %7
pause
