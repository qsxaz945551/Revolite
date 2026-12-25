@echo off
setlocal
if defined W64DEVKIT_BIN if exist "%W64DEVKIT_BIN%\g++.exe" set "PATH=%W64DEVKIT_BIN%;%PATH%" & goto :toolchain_ok
where g++.exe >nul 2>&1 && goto :toolchain_ok
if exist "%LOCALAPPDATA%\Temp\revo-build-tools\w64devkit\bin\g++.exe" set "PATH=%LOCALAPPDATA%\Temp\revo-build-tools\w64devkit\bin;%PATH%"
:toolchain_ok
pushd "%~dp0"
windres.exe src\app.rc -O coff -o src\app.res || exit /b 1
g++.exe -std=c++20 -O2 -Wall -Wextra -m64 -municode -mwindows ^
    -static -static-libgcc -static-libstdc++ ^
    -ffunction-sections -fdata-sections -Wl,--gc-sections -s ^
    src\main.cpp src\ui_theme.cpp src\ui_layout.cpp src\ui_cards.cpp src\hardware.cpp src\sys_power_display.cpp src\lighting_and_color.cpp src\config_and_cli.cpp src\app.res ^
    -o RevoLite.exe ^
    -lgdiplus -ldwmapi -lsetupapi -lhid -lmscms -lcomdlg32 -lpowrprof -luxtheme -lwbemuuid -lole32 -loleaut32 -luuid -ladvapi32 -lcomctl32 -lgdi32 -luser32 -lshell32 -lkernel32 || exit /b 1
del /q src\app.res >nul 2>&1
echo BUILD_SUCCESS: %~dp0RevoLite.exe
popd
