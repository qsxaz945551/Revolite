@echo off
setlocal
if defined W64DEVKIT_BIN if exist "%W64DEVKIT_BIN%\g++.exe" set "PATH=%W64DEVKIT_BIN%;%PATH%" & goto :gpp_ok
where g++.exe >nul 2>&1 && goto :gpp_ok
if exist "%LOCALAPPDATA%\Temp\revo-build-tools\w64devkit\bin\g++.exe" set "PATH=%LOCALAPPDATA%\Temp\revo-build-tools\w64devkit\bin;%PATH%"
:gpp_ok
set "PY=python.exe"
if exist "%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe" set "PY=%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe"
pushd "%~dp0.."

echo [Step 1/2] Compiling and running C++20 v2.5 safety and logic unit tests...
g++.exe -std=c++20 -O2 -Wall -Wextra -Werror -m64 ^
    -static -static-libgcc -static-libstdc++ ^
    tests\unit_tests.cpp src\hardware.cpp src\sys_power_display.cpp src\lighting_and_color.cpp src\config_and_cli.cpp ^
    -o tests\unit_tests.exe ^
    -lsetupapi -lhid -lmscms -lgdi32 -lpowrprof -lwbemuuid -lole32 -loleaut32 -luuid -ladvapi32 -luser32 -lkernel32 || exit /b 1
tests\unit_tests.exe || exit /b 1
del /q tests\unit_tests.exe >nul 2>&1

echo.
echo [Step 2/2] Running automated Dual-Monitor 5-Tab GUI geometry, screenshot, and live hardware invariance tests...
"%PY%" tests\ui_and_system_selftest.py || exit /b 1

popd
