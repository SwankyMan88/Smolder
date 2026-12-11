@echo off
rem Install the Smolder extension into VS Code (no admin, no internet).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1"
