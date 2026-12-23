@echo off
setlocal
cd /d "%~dp0.."
set COUNT=100000
set SEED=20261220
if not "%~1"=="" set COUNT=%~1
if not "%~2"=="" set SEED=%~2
py -3 simulator.py campaign %COUNT% %SEED%
pause
endlocal
