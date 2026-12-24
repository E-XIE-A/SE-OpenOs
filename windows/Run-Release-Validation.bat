@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0.."
if not exist TEST-RESULTS\LOCAL-WINDOWS mkdir TEST-RESULTS\LOCAL-WINDOWS
where py >nul 2>nul || (echo Python launcher 'py' is missing. Install Python 3.11+ first. & exit /b 2)
py -3 -m pytest --version >nul 2>nul || (echo pytest is missing. Run: py -3 -m pip install pytest & exit /b 2)
echo ========================================================
echo SE OpenOS Alpha 4.0 - offline release validation
echo No phone, USB, backup, personal-data, erase or flash operations.
echo ========================================================
for /L %%R in (1,1,5) do (
  echo.
  echo ===== Python regression run %%R / 5 =====
  py -3 -m pytest -q --disable-warnings > TEST-RESULTS\LOCAL-WINDOWS\pytest-%%R.txt 2>&1
  set RESULT=!errorlevel!
  type TEST-RESULTS\LOCAL-WINDOWS\pytest-%%R.txt
  if not "!RESULT!"=="0" (echo FAILED: regression run %%R & exit /b 1)
)
echo.
echo ===== Main installer simulation: 500,000 fault cases =====
for /L %%R in (1,1,5) do (
  set /a SEED=20261220+%%R
  py -3 simulator.py campaign 100000 !SEED! > TEST-RESULTS\LOCAL-WINDOWS\main-%%R.json
  if errorlevel 1 (echo FAILED: main campaign %%R & exit /b 1)
)
echo.
echo ===== Orchard simulation: 50,000 fault cases =====
for /L %%R in (1,1,5) do (
  set /a SEED=20261340+%%R
  py -3 orchard_simulator.py --campaign 10000 --seed !SEED! > TEST-RESULTS\LOCAL-WINDOWS\orchard-%%R.json
  if errorlevel 1 (echo FAILED: Orchard campaign %%R & exit /b 1)
)
echo.
echo All local software simulations completed. Inspect JSON reports under TEST-RESULTS\LOCAL-WINDOWS.
echo This does not test the physical iPhone or certify a no-brick installation.
echo For the generic ARM kernel, run windows\Run-Kernel-Tests.bat.
endlocal
