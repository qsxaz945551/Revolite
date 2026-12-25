@echo off
chcp 65001 >nul
net session >nul 2>&1
if %errorlevel% neq 0 (
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
echo [RevoLite] 正在向系统安装微软 WHQL 数字签名的原厂 UWACPIDriver 内核驱动...
pnputil.exe /add-driver "%~dp0UWACPIDriver.inf" /install
sc.exe start UWACPIDriver >nul 2>&1
echo.
sc.exe query UWACPIDriver
echo.
echo [完成] 驱动已就绪，现在可直接运行 RevoLite.exe。
pause
