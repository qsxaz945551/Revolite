# RevoLite — 机械革命钛坦 Plus (GM7MG0M) 原生 C++20 极简硬件控制台

专为 **机械革命 钛坦 Plus (`MECHREVO Taitan Series GM7MG0M` · `i7-10875H` + `RTX 3060 Laptop` · `ProjectID = 0x0F` · BIOS `N.1.09MRO06` · EC `1.18` · 兼容跨刷 `GM7MG0P` `94.06.17.00.2b` 130W VBIOS)** 深度定制的纯原生单文件 Win32 C++20 独立硬件控制台。

无需安装百兆级原厂电竞控制台服务全家桶，不加载任何第三方未签名 Ring-0 驱动（100% 兼容 `ACE-Tray` 等内核级反作弊），单文件体积仅 `~405 KB`，隐藏至系统托盘时常驻内存 `~1.3 MB`、后台 CPU 占用严格 **`0.000%`**。

---

## 核心功能

1. **四档实测功耗与硅片锁压预设（支持逐瓦/逐级自定义微调）**
   - **1 · 静音办公 (`~115W`)**：CPU `35/35W (85°C墙)` + 关睿频(`2.3GHz`) / `EPP 80%` + GPU `80W` (`+0MHz @ 850mV`)
   - **2 · 轻度娱乐 (`~148W`)**：CPU `44/48W (92°C墙)` + 开睿频 / 限频 `3900MHz` / `EPP 50%` + GPU `90+10W DB` (`+60MHz @ 925mV`)
   - **3 · 均衡甜点 (`~182W`, 默认主力)**：CPU `48/52W (95°C墙)` + 开睿频 / 不限频 / `EPP 35%` + GPU `115+15W DB` (`+60MHz @ 950mV`)
   - **4 · 狂暴满血 (`~192W`)**：CPU `58/62W (95°C墙)` + 狂暴风扇(`0x10`) / 开睿频 / 不限频 / `EPP 0%` + GPU `115+15W DB` (`+60MHz @ 950mV`)
2. **NVIDIA 显卡 127 点 V/F 电压曲线水平削平锁压 + Dynamic Boost 联动**
   - 直调系统 `nvapi64.dll` 私有 `ClockBoostTable` 接口，按设定核心频率偏移抬升并严格削平最高电压上限（`750–1075 mV`），配合 `EC 0x0743–0x0746` 实现 `80–130W` 动态/固定功率分配。
3. **Windows 处理器电源策略 (`powrprof.dll`) & UEFI 固件降压守护 (`UniWillVariable`)**
   - 随档位同步切换处理器最高频率、睿频开关与 Speed Shift 能效偏向 (`EPP %`)。
   - 支持 BIOS PEI 阶段硬件核心负压（限幅 `-100 ~ 0 mV`）读写与状态核验，管理员启动自动守护 `ApExistFlag = 1` 与 `MemOcSwitch = 1`，物理隔离不触碰 BIOS `SaSetup` 内存时序与 `CpuSetup` Loadline。
4. **单区全彩 RGB 键盘背光 + 前侧海岸线灯带 (`ITE 048D:6008`) 原生直控**
   - 支持独立灯效、任意选色、同方白平衡校正、彻底断光消除残留白光及离电自动关灯省电。
5. **内屏 `165Hz ↔ 40Hz` 快捷切换 + `BOE0977` 出厂硬件校色内嵌管理**
   - 一键切换刷新率并支持拔电自动降 `40Hz` 省电；内嵌本机原厂 `BOE0977_B025AA40B0CB.icm` 校色曲线，重装系统永不丢失。
6. **八宫格硬件真值监控 + 偏离标红告警 + 免 UAC 弹窗开机自启**
   - 基于 `APERF/MPERF` 直读真实频率、RAPL 功耗、显卡实时电压/限频原因与电池电压；支持注册 `/SC ONLOGON /RL HIGHEST` 高权限静默托盘自启与机身实体模式切换键（Q-Key）异步屏显。

---

## 仓库目录结构

- [`RevoLite/`](./RevoLite) — 主程序、C++20 源码、随附官方签名驱动与自动化测试套件
  - [`RevoLite/RevoLite.exe`](./RevoLite/RevoLite.exe) — 静态编译单文件可执行程序 (`v2.5`)
  - [`RevoLite/drivers/UWACPIDriver/`](./RevoLite/drivers/UWACPIDriver) — 原厂微软 WHQL 数字签名 `UWACPIDriver.sys` 内核驱动与一键安装脚本
  - [`RevoLite/src/`](./RevoLite/src) — 纯 Win32 + GDI+ 原生 C++20 源码与内嵌 `.icm` 校色资源
  - [`RevoLite/tests/`](./RevoLite/tests) — C++20 安全不变量单元测试与多显示器高分屏 UI 自测脚本
  - [`RevoLite/tools/ram-tuning/`](./RevoLite/tools/ram-tuning) — 配合官方 Intel XTU SDK 一键恢复 `DDR4-3200 CL18` 内存时序的辅助脚本
- [`GM7MG0M-Official-Protocol-and-Safe-Design.md`](./GM7MG0M-Official-Protocol-and-Safe-Design.md) — `GM7MG0M` 主板 EC 寄存器、NVAPI 与 UEFI 固件协议逆向真值表文档

---

## 快速上手（换新硬盘 / 全新重装 Windows）

1. 安装标准 NVIDIA GeForce 官方显卡驱动；
2. 运行 [`RevoLite/drivers/UWACPIDriver/Install-UWACPIDriver.bat`](./RevoLite/drivers/UWACPIDriver/Install-UWACPIDriver.bat) 安装微软签名 EC 驱动（或直接以管理员身份打开 `RevoLite.exe`，程序检测到缺少驱动时会自动调用 `drivers/UWACPIDriver` 完成安装）；
3. 将 `RevoLite` 文件夹（或仅 `RevoLite.exe` + `RevoLite.ini`）放置到常用目录（如 `C:\Program Files\OEM\RevoLite`），打开后在 **「5. 屏幕与策略」** 页勾选 **「登录 Windows 时自动静默启动到系统托盘」** 即可。

详细编译与自测说明请参阅 [`RevoLite/README.md`](./RevoLite/README.md)。
