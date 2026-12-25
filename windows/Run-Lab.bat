@echo off
rem Runs SE OpenOS on many virtual machines, loads it and breaks its virtual hardware on purpose. Never touches a phone.
cd /d "%~dp0.."
where py >nul 2>nul || (echo Python is missing. Install it from python.org first. & pause & exit /b 2)
echo This takes about five minutes. Every line is one test. The report opens at the end.
py -3 lab\run.py quick --open %*
if errorlevel 2 (echo THE LAB COULD NOT START) else if errorlevel 1 (echo THE LAB FOUND A PROBLEM: see the report) else (echo THE LAB FOUND NOTHING WRONG. The report also shows what it could not check.)
pause
