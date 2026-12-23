@echo off
setlocal
cd /d "%~dp0.."
where py >nul 2>nul || (echo Python launcher 'py' is missing. Install Python 3.11+ first. & exit /b 2)
if not exist TEST-RESULTS\LOCAL-WINDOWS mkdir TEST-RESULTS\LOCAL-WINDOWS
echo ========================================================
echo SE OpenOS PWA browser smoke test (5 repeats)
echo Browser automation tests only; no USB or phone access.
echo ========================================================
py -3 -m pip install -r requirements-browser.txt
if errorlevel 1 exit /b 1
py -3 -m playwright install chromium
if errorlevel 1 exit /b 1
py -3 tests\run_pwa_browser_smoke.py --repeat 5 --output TEST-RESULTS\LOCAL-WINDOWS\pwa-browser-smoke.json
if errorlevel 1 exit /b 1
py -3 tests\run_pwa_service_worker_smoke.py
if errorlevel 1 exit /b 1
echo Browser and service-worker integration tests passed.
endlocal
