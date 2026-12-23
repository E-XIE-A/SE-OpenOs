@echo off
rem Builds a program for SE OpenOS: sdk\build.bat PROGRAM.c [--install disk.img]
where py >nul 2>nul || (echo Python is missing. Install it from python.org first. & exit /b 2)
py -3 "%~dp0build.py" %*
