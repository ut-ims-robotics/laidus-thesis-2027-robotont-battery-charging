@echo off
setlocal
title Robotont charger log launcher

set "PORT_NAME="
set /p "PORT_NAME=Sisesta Nano COM-port (naiteks COM8): "
if not defined PORT_NAME set "PORT_NAME=COM8"

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0open-charger-log.ps1" -Port "%PORT_NAME%"

echo.
echo Logija sulgus. Vajuta suvalist klahvi.
pause >nul
