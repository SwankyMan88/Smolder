@echo off
rem Give .smd files the Smolder icon and open them in VS Code (current user, no admin).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0register.ps1"
