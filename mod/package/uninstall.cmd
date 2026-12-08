@echo off
rem Death Rally Online: removes the mod from your Death Rally folder (puts Remedy's SDL.dll back).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" -Uninstall %*
pause
