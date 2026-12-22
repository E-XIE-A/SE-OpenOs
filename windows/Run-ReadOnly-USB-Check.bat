@echo off
setlocal
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0ReadOnly-AppleUsbCheck.ps1"
echo.
echo This was a read-only Windows device-metadata check. No phone content was accessed.
pause
endlocal
