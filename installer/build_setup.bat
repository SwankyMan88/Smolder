@echo off
rem Build SmolderSetup.exe (needs MinGW g++ and windres). Run build.bat first.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_setup.ps1"
if errorlevel 1 exit /b 1
