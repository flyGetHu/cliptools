@echo off
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\build-installer.ps1" %*
set RC=%ERRORLEVEL%
exit /b %RC%
