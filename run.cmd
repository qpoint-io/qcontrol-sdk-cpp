@echo off
rem Windows entry point for the C++ SDK toolchain.
rem
rem PowerShell's default execution policy blocks a .ps1, so this .cmd is
rem the launcher. It runs the requested program inside the MSYS2 or Cygwin
rem environment installed by scripts\setup-windows-env.ps1. With no
rem arguments the program is make. A leading cmake or ctest runs that tool
rem instead of being passed to make.
rem
rem   .\run
rem   .\run cmake --version
rem   .\run ctest --version

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\setup-windows-env.ps1" -Exec %*
exit /b %ERRORLEVEL%
