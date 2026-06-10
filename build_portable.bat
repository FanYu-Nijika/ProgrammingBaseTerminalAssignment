@echo off
setlocal
cd /d "%~dp0"

where gcc >nul 2>nul || (
    echo [ERROR] GCC was not found. Install MinGW-w64 and add its bin folder to PATH.
    exit /b 1
)

if not exist out mkdir out
if not exist release mkdir release

set COMMON=-std=c11 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -Iinclude -Wall -Wextra -Wpedantic

echo [1/7] Compiling core...
gcc %COMMON% -c src\core.c -o out\core.o || exit /b 1
echo [2/7] Compiling prediction model...
gcc %COMMON% -c src\mlp.c -o out\mlp.o || exit /b 1
echo [3/7] Compiling GUI...
gcc %COMMON% -c src\gui.c -o out\gui.o || exit /b 1
gcc %COMMON% -c src\main.c -o out\main.o || exit /b 1
echo [4/7] Compiling resources...
windres -DUNICODE -D_UNICODE -I. resources\app.rc -O coff -o out\app_res.o || exit /b 1
echo [5/7] Linking portable application...
gcc -static -static-libgcc -municode -mwindows -o "release\FactoryToolManager.exe" ^
    out\main.o out\gui.o out\core.o out\mlp.o out\app_res.o ^
    -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -lshell32 -luxtheme -lbcrypt -lshlwapi || exit /b 1
echo [6/7] Building tests...
gcc %COMMON% -c tests\test_core.c -o out\test_core.o || exit /b 1
gcc -static -static-libgcc -o out\tms_tests.exe ^
    out\test_core.o out\core.o out\mlp.o -lbcrypt -lshlwapi || exit /b 1
echo [7/7] Running tests...
out\tms_tests.exe || exit /b 1

echo.
echo Build succeeded: release\FactoryToolManager.exe
endlocal
