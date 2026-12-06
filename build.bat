@echo off
setlocal
if not exist "build" mkdir "build"
g++ -std=c++17 -O2 -Wall -Wextra -municode -mwindows -static ^
    src/main.cpp src/timer_api.cpp ^
    -o build/TimerResolution.exe ^
    -lgdi32 -lgdiplus -luser32 -lshell32 -lcomctl32 -ldwmapi -ladvapi32 -lole32

if %ERRORLEVEL% neq 0 (
    echo Build failed!
    exit /b %ERRORLEVEL%
)
echo Build succeeded: build\TimerResolution.exe
