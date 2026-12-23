@echo off
setlocal
cd /d "%~dp0.."
echo SE OpenOS offline Python test suite
echo No phone, USB, backup, erase, or network connection is used.
py -3 -m pytest -q
set RESULT=%ERRORLEVEL%
echo.
echo Test exit code: %RESULT%
pause
exit /b %RESULT%
