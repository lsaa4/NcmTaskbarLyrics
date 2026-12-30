@echo off
chcp 65001 >nul
setlocal

echo [Build] Compiling NcmTaskbarLyrics.exe (Native C++20 / Direct2D / SMTC)...
g++ -O2 -std=c++20 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -municode -mwindows ^
    src/main.cpp src/smtc_client.cpp src/lyric_engine.cpp src/taskbar_ui.cpp ^
    -o NcmTaskbarLyrics.exe ^
    -static -static-libgcc -static-libstdc++ ^
    -ld2d1 -ldwrite -lwindowscodecs -lwinhttp -lole32 -lshell32 -luser32 -lgdi32 -ladvapi32 -luuid

if %errorlevel% neq 0 (
    echo [Build] FAILED!
    exit /b %errorlevel%
)

echo [Build] SUCCESS: NcmTaskbarLyrics.exe created.
endlocal
