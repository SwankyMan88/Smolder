@echo off
rem Compile every test and example. Those with a .out file next to them
rem are also run (with the .in file as typed input, if there is one), and
rem their output (and exit code) must match it. A .err file next to one
rem holds the error text it must print as well.
rem
rem The programs in tests\fail must NOT compile: each one's .err file
rem holds the error the compiler has to give.
rem     tests\run.bat
rem     tests\run.bat --gc-test     (free strings far more often)
setlocal enabledelayedexpansion
set "opts=%*"
cd /d "%~dp0.."
set fail=0
set count=0
set "tmp=%TEMP%\smolder_test"
for %%f in (tests\*.smd examples\*.smd) do (
    set /a count+=1
    .\smolder.exe %opts% "%%f" -o "%tmp%.exe" > nul
    if errorlevel 1 (
        echo FAIL %%f: does not compile
        set fail=1
    ) else if not exist "%%~dpnf.out" (
        rem No .out file (an interactive game, say): compiling is the test.
        echo compiled %%f
    ) else (
        rem A .in file next to the test is its typed input.
        if exist "%%~dpnf.in" (
            "%tmp%.exe" < "%%~dpnf.in" > "%tmp%.txt" 2> "%tmp%.err"
        ) else (
            "%tmp%.exe" < nul > "%tmp%.txt" 2> "%tmp%.err"
        )
        echo exit !errorlevel!>> "%tmp%.txt"
        fc /b "%tmp%.txt" "%%~dpnf.out" > nul
        if errorlevel 1 (
            echo FAIL %%f: output differs from %%~nf.out
            set fail=1
        )
        if exist "%%~dpnf.err" (
            fc /b "%tmp%.err" "%%~dpnf.err" > nul
            if errorlevel 1 (
                echo FAIL %%f: error text differs from %%~nf.err
                set fail=1
            )
        )
    )
)
for %%f in (tests\fail\*.smd) do (
    set /a count+=1
    .\smolder.exe "%%f" -o "%tmp%.exe" > nul 2> "%tmp%.err"
    if not errorlevel 1 (
        echo FAIL %%f: compiles, but should not
        set fail=1
    ) else (
        fc /b "%tmp%.err" "%%~dpnf.err" > nul
        if errorlevel 1 (
            echo FAIL %%f: the error differs from %%~nf.err
            set fail=1
        )
    )
)
if %fail%==0 echo all %count% tests passed
exit /b %fail%
