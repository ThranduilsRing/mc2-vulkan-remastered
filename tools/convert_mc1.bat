@echo off
rem Makes a campaign for this game out of your own copy of the old game. See README-CONVERT.md.
py -3 "%~dp0convert_game.py" mc1 %*
if errorlevel 9009 echo Python was not found. Install Python 3.14 or newer from python.org, then start me again.
echo.
pause
