@echo off
rem Opens the SE OpenOS app. It downloads and installs nothing, and never touches a phone.
setlocal
title SE OpenOS
if not exist "%~dp0..\app\__main__.py" goto unzip
rem Do not let the Python launcher download a Python by itself.
set "PYTHON_MANAGER_AUTOMATIC_INSTALL=false"
set "PY=py -3"
set "PYW=pyw -3"
%PY% -c "import sys" >nul 2>nul
if not errorlevel 1 goto found
set "PY=python"
set "PYW=pythonw"
%PY% -c "import sys" >nul 2>nul
if not errorlevel 1 goto found
echo.
echo   Python is missing. SE OpenOS needs it.
echo.
echo   1. Open https://www.python.org/downloads/windows/
echo   2. Download the newest 64-bit installer and run it.
echo   3. Tick "Add python.exe to PATH" if you see it, then choose Install.
echo   4. Double-click SE-OpenOS.bat again.
echo.
pause
exit /b 2

:unzip
echo.
echo   The rest of SE OpenOS is not next to this file.
echo   If you opened it inside the ZIP: right-click the ZIP, choose Extract All,
echo   then double-click SE-OpenOS.bat in the new folder.
echo.
pause
exit /b 2

:found
%PY% "%~dp0..\app\__main__.py" --check
if errorlevel 1 goto unready
start "" %PYW% "%~dp0..\app\__main__.py"
exit /b 0

:unready
echo.
pause
exit /b 2
