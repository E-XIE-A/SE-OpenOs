@echo off
rem Runs every kernel scenario in QEMU using the included kernel.elf.
cd /d "%~dp0.."
where py >nul 2>nul || (echo Python is missing. Install it from python.org first. & pause & exit /b 2)
py -3 tests\run_kernel_qemu.py
if errorlevel 1 (echo KERNEL TESTS FAILED) else (echo ALL KERNEL TESTS PASSED)
pause
