# RevoLite v2.6 — 机械革命钛坦 Plus (GM7MG0M) 原生 C++20 极简硬件控制台

专为 **机械革命 钛坦 Plus (`MECHREVO Taitan Series GM7MG0M` · `i7-10875H` + `RTX 3060 Laptop` · `ProjectID = 0x0F` · BIOS `N.1.09MRO06` · EC `1.18` · 兼容跨刷 `GM7MG0P` `94.06.17.00.2b` 130W VBIOS)** 深度定制的纯原生单文件 Win32 C++20 独立控制台，**彻底替代并无需安装原厂电竞控制台全家桶**。

---

## 一、核心特性一览

1. **四档实测黄金预设（按整机峰值功耗由低到高排列，内置硅片压测最优锁压）**：
   - **1 · 静音轻娱 (`~140W`)**：静音风扇(`0xA0`) + CPU `40/45W (90°C墙)` + 开睿频 / 限频 `3800MHz` / `EPP 55%` + GPU `85+10W DB` (`+60MHz @ 875mV`)
   - **2 · 能效竞技 (`~169W`)**：均衡风扇(`0x00`) + CPU `52/56W (95°C墙)` + 开睿频 / 不限频 / `EPP 35%` + GPU `103+10W DB` (`+60MHz @ 900mV`)
   - **3 · 均衡甜点 (`~184W`, 默认主力)**：均衡风扇(`0x00`) + CPU `50/54W (95°C墙)` + 开睿频 / 不限频 / `EPP 35%` + GPU `115+15W DB` (`+60MHz @ 950mV`)
   - **4 · 狂暴满血 (`~192W`)**：CPU `58/62W (95°C墙)` + 狂暴风扇(`0x10`) / 开睿频 / 不限频 / `EPP 0%` + GPU `115+15W DB` (`+60MHz @ 950mV`)
2. **始终生效的显卡 127 点最高电压削平锁压 + Dynamic Boost 115W 实时联动**：
   - 直调 `nvapi64.dll` 私有 `ClockBoostTable` 自动抬升并水平削平指定最高电压（`750–1075 mV`），消除全局偏移双重叠加。
   - 勾选 `Dynamic Boost` 时基础目标瓦数自动锁定上限 `115W`，取消勾选自动放开至 `130W`。
3. **Windows 处理器电源策略 (`powrprof.dll`) & UEFI 固件降压守护 (`UniWillVariable`)**：
   - 随档位同步切换最高频率上限、睿频模式与 Speed Shift `EPP %`。
   - 直读并守护 UEFI `UniWillVariable`（自动保持 `ApExistFlag=1` 与 `MemOcSwitch=1`，硬件隔离不触碰 BIOS `SaSetup` 内存时序与 `CpuSetup` Loadline）。
4. **单区全彩 RGB 键盘 (`EC 0x078C/0x0769–6B`) + 前侧海岸线灯带 (`ITE 048D:6008` USB HID) 原生直控**：
   - 支持独立灯效、色盘选色、同方纯白白平衡校正、彻底断光消白光及离电自动灭灯省电。
5. **内屏 `165Hz ↔ 40Hz` 快捷切换 + `BOE0977` 出厂校色内嵌开关 + 免弹窗开机自启**：
   - 编译期内嵌本机专属 `BOE0977_B025AA40B0CB.icm` 出厂校色档，永不丢失。
   - 管理员下勾选自启注册 `/SC ONLOGON /RL HIGHEST` 免 UAC 弹窗任务（支持离电开机、探索器晚启动自动补挂托盘图标与双目录防误改保护）；隐藏至托盘时自动卸载遥测库，静置 CPU **`0.000%`**。

---

## 二、项目依赖与换盘/重装系统使用指南

`RevoLite.exe` 采用 `-static` 全静态链接编译，**零第三方运行库依赖**，仅使用 Windows 原生系统 DLL、NVIDIA 官方显卡驱动自带的 `nvapi64.dll` / `nvml.dll`，以及仓库内已随附的原厂微软签名 ACPI 驱动：

| 依赖项 | 位置 / 来源 | 说明 |
|---|---|---|
| **`UWACPIDriver.sys` (`.inf`/`.cat`)** | [`drivers/UWACPIDriver/`](./drivers/UWACPIDriver) | 原厂微软 WHQL 签名 EC 通信驱动（`\\.\ACPIDriver`），100% 兼容 `ACE-Tray` 等内核反作弊 |
| **`BOE0977_B025AA40B0CB.icm`** | [`src/`](./src)（已内嵌进 `RevoLite.exe`） | 笔记本内屏出厂硬件校色文件，单 `.exe` 即可自动释放启用 |
| **`nvapi64.dll` / `nvml.dll`** | NVIDIA 官方显卡驱动自带 | 安装标准 GeForce 驱动即自动就绪 |
| **内存 3200 CL18 恢复脚本（可选）** | [`tools/ram-tuning/`](./tools/ram-tuning) | 若更换主板电池重置了 BIOS，可临时配合官方 XTU 6.5.2.40 一键恢复 `DDR4-3200 CL18` 小参 |
| **底层硬件协议文档** | [`docs/GM7MG0M-Official-Protocol-and-Safe-Design.md`](./docs/GM7MG0M-Official-Protocol-and-Safe-Design.md) | 主板 EC 寄存器、NVAPI 与 UEFI 固件变量逆向真值表 |

### 换新硬盘 / 全新重装 Windows 后三步启用：
1. 安装标准 NVIDIA 显卡驱动；
2. 双击运行 [`drivers/UWACPIDriver/Install-UWACPIDriver.bat`](./drivers/UWACPIDriver/Install-UWACPIDriver.bat)（或直接以管理员身份打开 `RevoLite.exe`，程序检测到驱动未安装时会自动调用 `drivers/UWACPIDriver` 完成安装）；
3. 将 `RevoLite.exe`（可连同 `RevoLite.ini`）放到目标目录（如 `C:\Program Files\OEM\RevoLite`），打开后在「5. 屏幕与策略」勾选开机自动静默启动即可。

---

## 三、从源码编译与自动化自测

- **编译工具链**：[w64devkit](https://github.com/skeeto/w64devkit)（x64 MinGW-w64 GCC 13+，支持 C++20，`g++.exe` 与 `windres.exe` 加入 `PATH` 或设置环境变量 `W64DEVKIT_BIN`）。
- **一键编译**：运行 [`build.bat`](./build.bat) 生成单文件 [`RevoLite.exe`](./RevoLite.exe)。
- **回归自测**：运行 [`tests/run-all-tests.bat`](./tests/run-all-tests.bat)（需 Python 3 + `Pillow`），执行 6 项 C++20 安全不变量单测与多显示器 DPI 5 页几何/交互校验。
