@echo off
rem Build the Smolder compiler with MinGW g++.
cd /d "%~dp0"
g++ -std=c++20 -O2 -Wall -Wextra -static -Wl,--stack,536870912 -o smolder.exe smolder.cpp
if errorlevel 1 exit /b 1
echo built smolder.exe
rem The small C DLL that tests\ffi.smd calls.
gcc -O2 -shared -o lib\ffi_test.dll tests\ffi\ffi_test.c
if errorlevel 1 exit /b 1
