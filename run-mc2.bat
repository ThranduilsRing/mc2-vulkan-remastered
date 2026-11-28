@echo off
REM Launches the game.
REM If mc2.exe doesn't start, try run-with-log.bat instead — it captures errors.

REM background-launch: allow interactive user launcher; agent runs go through scripts/run_smoke.py (nofocus), never this file.

cd /d "%~dp0"
mc2.exe
