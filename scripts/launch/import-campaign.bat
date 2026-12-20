@echo off
REM background-launch: allow interactive owner launcher; agents use scripts/run_smoke.py
py -3 "%~dp0import-campaign.py" %*
set "result=%errorlevel%"
pause
exit /b %result%
