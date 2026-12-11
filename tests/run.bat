@echo off
rem Compile every test and example. Those with a .out file next to them
rem are also run (with the .in file as typed input, if there is one), and
rem their output (and exit code) must match it:
rem     tests\run.bat
setlocal enabledelayedexpansion
cd /d "%~dp0.."
set fail=0
set count=0
for %%f in (tests\*.smd examples\*.smd) do (
    set /a count+=1
    .\smolder.exe "%%f" -o "%TEMP%\smolder_test.exe" > nul
    if errorlevel 1 (
        echo FAIL %%f: does not compile
        set fail=1
    ) else if not exist "%%~dpnf.out" (
        rem No .out file (an interactive game, say): compiling is the test.
        echo compiled %%f
    ) else (
        rem A .in file next to the test is its typed input.
        if exist "%%~dpnf.in" (
            "%TEMP%\smolder_test.exe" < "%%~dpnf.in" > "%TEMP%\smolder_test.txt"
        ) else (
            "%TEMP%\smolder_test.exe" < nul > "%TEMP%\smolder_test.txt"
        )
        echo exit !errorlevel!>> "%TEMP%\smolder_test.txt"
        fc /b "%TEMP%\smolder_test.txt" "%%~dpnf.out" > nul
        if errorlevel 1 (
            echo FAIL %%f: output differs from %%~nf.out
            set fail=1
        )
    )
)
if %fail%==0 echo all %count% tests passed
exit /b %fail%
