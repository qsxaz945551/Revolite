# MECHREVO GM7MG0M 硬件控制全链路真值表与原生 C++ 极简重构规范（v2 固件核验版）

- **更新日期**：2026-12-20
- **适用硬件**：MECHREVO Taitan Series `GM7MG0M`（`CML` / `ProjectID = 15 (0x0F)` / `BIOS_PROJECT_ID = IDM`）
- **固件基线**：
  - 主板 BIOS：`N.1.09MRO06`（2021-03-16，ROM 内嵌微码 `0xC8`，Windows `mcupdate_GenuineIntel.dll` 加载至 `0xE0`）
  - EC 固件：`1.18`（支持 `RamFan1.5`，`0x078E = 0x6C` bit6=1）
  - 显卡 VBIOS：`94.06.17.00.2b`（跨刷 `GM7MG0P_GN20-E3_STD_94.06.17.00.2B_PP.rom`，`SUBSYS 1D05:1116`，`Default = 80W` / `Max = 130W`）
  - 系统安全状态：`VBS = 0 (Off)`、`HVCI = 0 (Off)`、`HyperVisorPresent = False`；运行腾讯反作弊 `ACE-Tray.exe`。

---

## 一、本机当前激活档案与硬件实时生效核验结果

1. **当前激活档案**：[MainOption.json](<C:\Program Files\OEM\机械革命电竞控制台\UniwillService\MyControlCenter\UserPofiles\MainOption.json>) 中 `OperatingMode = 1`（平衡/游戏模式）、`GamingProfileIndex = 1`（0-based），实际指向 **[Mode1_Profile2.json](<C:\Program Files\OEM\机械革命电竞控制台\UniwillService\MyControlCenter\UserPofiles\Mode1_Profile2.json>)**（双烤 `< 190W` 调优档）。
2. **各项设置实时硬件核验对照**：
   - **CPU `PL1 = 45W / PL2 = 60W / PL4 = 165W`**：**【当下已生效】** 实测 EC `0x0783 = 45`、`0x0784 = 60`、`0x0785 = 165`（`SetUserProfile` 忽略 JSON 中的 `PL1_Enabled: false` 直接下发）。
   - **GPU `cTGP = 115W + Dynamic Boost = 15W (130W)`**：**【当下已生效】** 实测 EC `0x0743 = 0x07`、`0x0744 = 35`、`0x0745 = 0xFF`、`0x0746 = 15`；`nvml.dll` 实测 `EnforcedPowerLimit = 130,000 mW (130W)`。（CPU 45~60W + GPU 130W = 175~190W，与用户实测双烤 `<190W` 完全吻合）。
   - **GPU 核心/显存超频（`Mode1_Profile2`: `+30 / +200 MHz`；`Mode3_Profile1`: `+50 / +400 MHz`）**：**【当下已生效】** `SetUserProfile` 忽略 `OverClockingEnabled` 直接调用 NVAPI；`nvapi64.dll` (`NvAPI_GPU_GetPstates20`) 实测当前 P0 **`GRAPHICS freqDelta = +30.0 MHz`**、**`MEMORY freqDelta = +200.0 MHz`（`7201 MHz`）**。切换到狂暴模式 `Mode3_Profile1` 时则会立即生效 `+50 / +400 MHz` 及固定 `130W`（`0x0744 = 50, DB = 0`）。
   - **CPU 电压偏移（`-80 mV`）**：**【固件链路真实有效，存在两个原厂状态细节需管理员/HWiNFO 一眼复核】**
     - BIOS 静态反汇编证实 `N.1.09MRO06` 默认 `OverClocking Feature = 1`、`Overclocking Lock = 0`，PEI 阶段通过 Intel FSP-M 执行 `WRMSR 0x150` 下发负压，且不受 Win11 VBS 阻断、不覆盖手动 AC Loadline 与内存时序。
     - 唯一需在管理员权限下读取 `CpuSetup`（或用 HWiNFO64 / ThrottleStop 查看 `IA Voltage Offset`）做最终确认的点：检查 `CpuSetup[+0x1B7]` 是否仍为 `1`（若早年测试极限负压触发过一次开机失败恢复，BIOS `OemOcDxe` 会单向把 `CpuSetup[+0x1B7]` 置 `0` 导致跳过降压）。

---

## 二、反编译与 BIOS 固件反汇编提取的完整底层协议

### 2.1 EC 寄存器通道（`\\.\ACPIDriver`，免第三方驱动）
- 设备：`\\.\ACPIDriver`（原厂微软签名 `UWACPIDriver.sys`）
- 只用 3 个 IOCTL：
  - `0x9C40A488` (`IOCTL_EC_READ`)：入参 `u32 addr`，出参 `u32 val & 0xFF`
  - `0x9C40A48C` (`IOCTL_EC_WRITE`)：入参 `{ u32 addr, u32 val }`
  - `0x9C40A500` (`IOCTL_SMAPCTABLE`)：入参 `(index << 8) | 0xBB`（本机实测 9 字节真值：`PL1Max=120, PL2Max=120, PL4Max=165, DBMin=5, cTGPMaxOff=35, DBMax=15, TempMax=87, DefaultTGP=80`）
- 核心 EC RAM 地址：
  - `0x0740`：`ProjectID`（必须 `== 0x0F`）
  - `0x0741`：`APExist`（bit0：软件接管热键；bit7：BIOS OC 看门狗标志，**严禁误写 bit7**）
  - `0x0751`：模式与强冷（平衡 `0x00`、办公 `0xA0`、狂暴 `0x10`；强冷 `| 0x40`）
  - `0x0783 / 0x0784 / 0x0785 / 0x0786`：CPU `PL1` / `PL2` / `PL4` / `TCC Offset`（启用 `offset | 0x80`，关闭 `0x00`；DC 电池下 PL 写 `0`）
  - `0x0743 / 0x0744 / 0x0745 / 0x0746`：GPU 功耗控制
    - 动态加速模式（如 `115W + 15W DB`）：`0x0743 = 0x07`（bit0 DB总控 + bit1 DB开 + bit2 cTGP开），`0x0744 = targetBase - 80`（`0..35`），`0x0745 = 0xFF`，`0x0746 = dbWatts`（`5..15`）。
    - 固定满血合入模式（原厂 `Mode3_Profile1` 逻辑，`DB=0`）：`0x0743 = 0x05`（bit0=1, bit1=0, bit2=1），`0x0744 = targetTotal - 80`（最高 `50` 即固定 `130W`），`0x0745 = 0x00`，`0x0746 = 0x00`。
  - `0x043E / 0x044F`：CPU / GPU 实时温度；`0x0464-65 / 0x046C-6D`：双风扇实时转速。

### 2.2 NVIDIA GPU 原生超频与温控通道（直调系统 `nvapi64.dll` + `nvml.dll`，零 OEM DLL 依赖）
通过 `nvapi_QueryInterface` 直接解析函数指针：
- `0x0150E828`：`NvAPI_Initialize`
- `0xE5AC921F`：`NvAPI_EnumPhysicalGPUs`
- `0x6FF81213`：`NvAPI_GPU_GetPstates20`（实时回读 P0 核心/显存 `freqDelta_kHz` 真值）
- `0x0F4DAE6B`：`NvAPI_GPU_SetPstates20`
  - 核心偏移：结构体 `version = 0x00021CF8` (V2)，`numPstates = 1, numClocks = 1, pstateId = 0 (P0), domainId = 0 (GRAPHICS), freqDelta_kHz = coreMHz * 1000`（原厂限幅 `0..250 MHz`）
  - 显存偏移：`pstateId = 0 (P0), domainId = 4 (MEMORY), freqDelta_kHz = memMHz * 1000`（原厂限幅 `-1000..+1000 MHz`）
- `0x0D258BB5` / `0xE9C425A1` / `0x34C0B13D`：`ClientThermalPoliciesGetInfo / GetStatus / SetStatus`（温度墙 `75..87 °C`，值 `tempC * 256`）
- `nvml.dll`：`nvmlDeviceGetEnforcedPowerLimit`（回读驱动最终生效功耗上限 mW）。

### 2.3 CPU 电压偏移固件通道（BIOS `OemOcDxe` -> `CpuSetup` -> `PlatformInitPreMem` `MSR 0x150`）
- **BIOS 内部真实流转**：
  1. `UniWillVariable`（GUID `{9f33f85c-13ca-4fd1-9c4a-96217722c593}`，长 `0xB4 = 180` 字节）：
     - `+0x3A` (`uint16`) 正偏移；`+0x64` (`uint16`) 负偏移绝对值（如 `80` 代表 `-80 mV`）；`+0x66` (`uint8`) `RangeType = 1`；`+0x5D` (`uint8`) `ApExistFlag = 1`；`+0x5C` (`uint8`) `OverClockRecoveryFlag`；`+0x62` (`uint8`) `OemDisplayMode`（`2`=独显直连，`4`=混合输出）。
  2. `CpuSetup`（GUID `{B08F97FF-E6E8-4193-A997-5E9E9B0ADB32}`，长 `0x2BB = 699` 字节）：
     - `+0xDA` (`uint8`) `Overclocking Lock`（默认 `0`）
     - `+0x10B/+0x10D/+0x111/+0x113`：`AC Loadline`（**新工具严禁修改这些偏移，100% 保留用户 BIOS 手改值**）
     - `+0x1B7` (`uint8`) `OverClocking Feature`（必须为 `1`，PEI 才执行降压；若曾触发看门狗恢复会被置 `0`）
     - `+0x1BD` (`uint16`) `Core Voltage Offset`（毫伏绝对值 `0..100`）
     - `+0x1BF` (`uint8`) `Offset Prefix`（`0 = +`, `1 = -`）
  3. **自研控制台升级优势**：
     - 读取并展示 `CpuSetup[+0x1B7/+0x1BD/+0x1BF]` 与 `UniWillVariable[+0x64/+0x5C]` 真实同步状态；
     - 用户确认修改 CPU 负压时（限幅 `0..-100 mV`），严格校验结构体长度后同步更新 `UniWillVariable` 与 `CpuSetup` 的对应 3 个字节（其余所有字节原样保留），彻底解决原厂“改完必须重启两次才生效”的时序倒挂缺陷，且保留主板 EC `0x0741 bit7` 看门狗防黑屏自愈能力。

---

## 三、技术栈定型：原生 C++ Win32 单文件程序（极致低开销 + 最高安全性）

- **单文件体积**：~150–250 KB（纯 Win32 API + GDI/UxTheme 现代深色高分屏 DPI 界面，零 .NET / WebView2 / CRT 动态库依赖）。
- **常驻内存**：**~1.5 – 3.0 MB Private RAM**（相比原厂 5 进程 261 MB 缩减 **99%**）。
- **后台 CPU**：**严格 0.000%**（界面关闭时停止所有传感器读取，仅挂系统消息泵响应睡眠唤醒 `WM_POWERBROADCAST` 重放与可选热键事件；亦可选择“应用后即退出”实现后台 0 进程）。
