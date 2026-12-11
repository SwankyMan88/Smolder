@echo off
rem Remove what register.bat added.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0unregister.ps1"
