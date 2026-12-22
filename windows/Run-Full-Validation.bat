@echo off
setlocal EnableExtensions
cd /d "%~dp0.."
echo ========================================================
echo SE OpenOS - offline full validation
echo No phone connection, backup, data access, erase or flash.
echo ========================================================
where py >nul 2>nul || (echo Python launcher 'py' is missing. Install Python 3.11+ first. & pause & exit /b 2)
py -3 -m pytest --version >nul 2>nul || (echo pytest is missing. Run: py -3 -m pip install pytest & pause & exit /b 2)
for /L %%R in (1,1,5) do (
  echo.
  echo ===== Python regression pass %%R of 5 =====
  py -3 -m pytest -q
  if errorlevel 1 (echo FAILED: regression pass %%R & pause & exit /b 1)
)
echo.
echo ===== 500,000 deterministic fault cases =====
py -3 simulator.py campaign 100000 20261230
if errorlevel 1 exit /b 1
py -3 simulator.py campaign 100000 20261231
if errorlevel 1 exit /b 1
py -3 simulator.py campaign 100000 20270101
if errorlevel 1 exit /b 1
py -3 simulator.py campaign 100000 20270102
if errorlevel 1 exit /b 1
py -3 simulator.py campaign 100000 20270103
if errorlevel 1 exit /b 1
echo.
echo ===== 500,000 Orchard D79 transaction fault cases =====
py -3 orchard_simulator.py --campaign 100000 --seed 20261220
if errorlevel 1 exit /b 1
py -3 orchard_simulator.py --campaign 100000 --seed 20261221
if errorlevel 1 exit /b 1
py -3 orchard_simulator.py --campaign 100000 --seed 20261222
if errorlevel 1 exit /b 1
py -3 orchard_simulator.py --campaign 100000 --seed 20261223
if errorlevel 1 exit /b 1
py -3 orchard_simulator.py --campaign 100000 --seed 20261224
if errorlevel 1 exit /b 1
echo.
echo Python validation completed. Open safety-lab.html and device-readiness.html for the browser suites.
echo This validates only the mock models, not the physical iPhone.
pause
endlocal
