@echo off
rem Install Smolder for this user (no admin): the compiler on your PATH,
rem the .smd icon, and the VS Code extension. Undo with uninstall.bat.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1"
if errorlevel 1 pause
