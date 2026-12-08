@echo off
rem Death Rally Online: installs the mod into your Death Rally folder (Steam "Death Rally (Classic)").
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
pause
