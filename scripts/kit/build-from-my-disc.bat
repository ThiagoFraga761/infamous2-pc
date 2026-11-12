@echo off
rem inFAMOUS 2: build the game from your own disc dump. Double-click, pick the
rem folder of your dump (the one with PS3_GAME). Options go to the .ps1:
rem   build-from-my-disc.bat -Coop
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-from-my-disc.ps1" %*
echo.
pause
