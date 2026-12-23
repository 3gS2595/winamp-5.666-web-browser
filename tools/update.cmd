@echo off
rem Double-click, with Winamp closed, to put this release's plugins into Winamp.
rem Runs update.ps1 with script execution allowed for this one run only.
if not exist "%~dp0update.ps1" (
    echo Unpack the whole zip first, then run update.cmd from the folder it was unpacked to.
    echo.
    pause
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0update.ps1" %*
echo.
pause
