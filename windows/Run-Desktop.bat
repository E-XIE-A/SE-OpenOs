@echo off
rem Boots the generic ARM64 kernel in a QEMU window. Never touches a phone.
cd /d "%~dp0.."
where py >nul 2>nul || (echo Python is missing. Install it from python.org first. & pause & exit /b 2)
echo A window opens. Click in it and type help. Type off to shut down.
echo Typing here works too. If the window keeps the mouse, press Ctrl+Alt+G.
py -3 tests\run_kernel_qemu.py --screen %*
pause
