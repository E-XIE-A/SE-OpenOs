@echo off
rem Boots the generic ARM64 kernel in QEMU. Never touches a phone.
cd /d "%~dp0.."
where py >nul 2>nul || (echo Python is missing. Install it from python.org first. & pause & exit /b 2)
echo Type help at the openos prompt. Type off to shut down.
py -3 tests\run_kernel_qemu.py --interactive %*
pause
