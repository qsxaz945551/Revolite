#include "hardware.hpp"
#include <setupapi.h>
#include <hidsdi.h>
#include <icm.h>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace revolite {

namespace {

constexpr wchar_t  kBoeIcmFileName[] = L"BOE0977_B025AA40B0CB.icm";
constexpr uint16_t kIteVendorId      = 0x048D;
constexpr uint16_t kIteLightbarPid   = 0x6008; // MEZone_Lighbar2 Front Coastline Lightbar!
constexpr uint16_t kIteUsagePageLb   = 0xFF03; // USAGE_PAGE_Ligbar

HANDLE OpenIteCoastlineLightbarHid() noexcept {
    GUID hidGuid = {};
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO hDevInfo = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hDevInfo == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;

    HANDLE hFound = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA ifData = {};
    ifData.cbSize = sizeof(ifData);

    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(hDevInfo, nullptr, &hidGuid, idx, &ifData); ++idx) {
        DWORD reqSz = 0;
        SetupDiGetDeviceInterfaceDetailW(hDevInfo, &ifData, nullptr, 0, &reqSz, nullptr);
        if (reqSz == 0 || reqSz > 4096) continue;

        std::vector<uint8_t> detailBuf(reqSz, 0);
        auto* pDetail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        pDetail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(hDevInfo, &ifData, pDetail, reqSz, nullptr, nullptr)) continue;

        HANDLE hDev = CreateFileW(pDetail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, 0, nullptr);
        if (hDev == INVALID_HANDLE_VALUE) continue;

        HIDD_ATTRIBUTES attr = {};
        attr.Size = sizeof(attr);
        bool match = false;
        if (HidD_GetAttributes(hDev, &attr) &&
            attr.VendorID == kIteVendorId && attr.ProductID == kIteLightbarPid) {
            PHIDP_PREPARSED_DATA pPrep = nullptr;
            if (HidD_GetPreparsedData(hDev, &pPrep) && pPrep) {
                HIDP_CAPS caps = {};
                if (HidP_GetCaps(pPrep, &caps) == HIDP_STATUS_SUCCESS &&
                    caps.UsagePage == kIteUsagePageLb && caps.FeatureReportByteLength == 9) {
                    match = true;
                }
                HidD_FreePreparsedData(pPrep);
            }
        }
        if (match) {
            hFound = hDev;
            break;
        }
        CloseHandle(hDev);
    }

    SetupDiDestroyDeviceInfoList(hDevInfo);
    return hFound;
}

bool SendHidFeature9(HANDLE hDev, const uint8_t pkt[9]) noexcept {
    uint8_t buf[9];
    std::memcpy(buf, pkt, 9);
    return HidD_SetFeature(hDev, buf, 9) != FALSE;
}

bool FindBoe0977DisplayInfo(std::wstring& outAdapterName, std::wstring& outMonitorKey) noexcept {
    outAdapterName.clear();
    outMonitorKey.clear();
    for (DWORD idx = 0; idx < 8; ++idx) {
        DISPLAY_DEVICEW dd = {};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(nullptr, idx, &dd, 0)) break;
        if ((dd.StateFlags & DISPLAY_DEVICE_ACTIVE) == 0) continue;

        DISPLAY_DEVICEW monIface = {};
        monIface.cb = sizeof(monIface);
        DISPLAY_DEVICEW monReg = {};
        monReg.cb = sizeof(monReg);
        EnumDisplayDevicesW(dd.DeviceName, 0, &monReg, 0);
        EnumDisplayDevicesW(dd.DeviceName, 0, &monIface, EDD_GET_DEVICE_INTERFACE_NAME);

        std::wstring idStr = monReg.DeviceID;
        std::wstring ifStr = monIface.DeviceID;
        if (idStr.find(L"BOE0977") != std::wstring::npos || ifStr.find(L"BOE0977") != std::wstring::npos) {
            outAdapterName = dd.DeviceName;
            outMonitorKey  = monReg.DeviceKey[0] ? monReg.DeviceKey : dd.DeviceName;
            return true;
        }
    }
    return false;
}

bool ParseIcmVcgtGammaRamp(const std::vector<uint8_t>& icmBytes, WORD outRamp[3][256]) noexcept {
    if (icmBytes.size() < 132) return false;
    auto be32 = [&](size_t off) -> uint32_t {
        return (static_cast<uint32_t>(icmBytes[off]) << 24) |
               (static_cast<uint32_t>(icmBytes[off + 1]) << 16) |
               (static_cast<uint32_t>(icmBytes[off + 2]) << 8) |
               static_cast<uint32_t>(icmBytes[off + 3]);
    };
    auto be16 = [&](size_t off) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(icmBytes[off]) << 8) | icmBytes[off + 1]);
    };

    uint32_t tagCount = be32(128);
    if (tagCount > 128) return false;
    for (uint32_t i = 0; i < tagCount; ++i) {
        size_t p = 132 + static_cast<size_t>(i) * 12;
        if (p + 12 > icmBytes.size()) break;
        if (std::memcmp(icmBytes.data() + p, "vcgt", 4) == 0) {
            uint32_t tOff = be32(p + 4);
            uint32_t tSz  = be32(p + 8);
            if (tOff + tSz > icmBytes.size() || tSz < 18 + 3 * 256 * 2) return false;
            if (std::memcmp(icmBytes.data() + tOff, "vcgt", 4) != 0) return false;
            uint32_t gammaType = be32(tOff + 8);
            uint16_t channels  = be16(tOff + 12);
            uint16_t entries   = be16(tOff + 14);
            uint16_t entrySz   = be16(tOff + 16);
            if (gammaType != 0 || channels != 3 || entries != 256 || entrySz != 2) return false;

            size_t dataOff = tOff + 18;
            for (int c = 0; c < 3; ++c) {
                for (int k = 0; k < 256; ++k) {
                    outRamp[c][k] = be16(dataOff + static_cast<size_t>(c * 256 + k) * 2);
                }
            }
            return true;
        }
    }
    return false;
}

bool LoadFileBytes(const std::wstring& path, std::vector<uint8_t>& out) noexcept {
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(hf, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 1024 * 1024) {
        CloseHandle(hf);
        return false;
    }
    out.resize(sz);
    DWORD rd = 0;
    BOOL ok = ReadFile(hf, out.data(), sz, &rd, nullptr);
    CloseHandle(hf);
    return ok && rd == sz;
}

} // namespace

// ============================================================================
// FactoryColorController Implementation
// ============================================================================
bool FactoryColorController::EnsureFactoryIcmExtracted(const std::wstring& backupDir, std::wstring& outIcmPath) noexcept {
    (void)backupDir;
    std::wstring spoolPath = L"C:\\Windows\\System32\\spool\\drivers\\color\\";
    spoolPath += kBoeIcmFileName;
    if (GetFileAttributesW(spoolPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        outIcmPath = spoolPath;
        return true;
    }

    wchar_t tmpDir[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmpDir) > 0) {
        outIcmPath = std::wstring(tmpDir) + kBoeIcmFileName;
    } else {
        outIcmPath = kBoeIcmFileName;
    }
    if (GetFileAttributesW(outIcmPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(201), RT_RCDATA);
    if (hRes) {
        DWORD sz = SizeofResource(nullptr, hRes);
        HGLOBAL hGlob = LoadResource(nullptr, hRes);
        const void* pData = hGlob ? LockResource(hGlob) : nullptr;
        if (pData && sz > 512) {
            HANDLE hf = CreateFileW(outIcmPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                DWORD wr = 0;
                WriteFile(hf, pData, sz, &wr, nullptr);
                CloseHandle(hf);
                if (wr == sz) return true;
            }
        }
    }
    return false;
}

bool FactoryColorController::IsFactoryCalibrationActive() noexcept {
    std::wstring adp, monKey;
    if (!FindBoe0977DisplayInfo(adp, monKey)) return false;

    HMODULE hMscms = LoadLibraryW(L"mscms.dll");
    if (!hMscms) return false;

    constexpr DWORD kClassMonitor = 0x6D6E7472u; // CLASS_MONITOR ('mntr')
    bool isActive = false;
    using GetUserFn = BOOL (WINAPI*)(LPCWSTR, DWORD, BOOL*);
    using GetDefFn = BOOL (WINAPI*)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, COLORPROFILETYPE, COLORPROFILESUBTYPE, DWORD, DWORD, LPWSTR);
    auto fnGetUser = reinterpret_cast<GetUserFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsGetUsePerUserProfiles")));
    auto fnGetDef = reinterpret_cast<GetDefFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsGetDefaultColorProfile")));
    if (fnGetDef) {
        BOOL usePerUser = FALSE;
        const bool hasScope = (fnGetUser && fnGetUser(monKey.c_str(), kClassMonitor, &usePerUser));
        const WCS_PROFILE_MANAGEMENT_SCOPE activeScope =
            (hasScope && usePerUser != FALSE) ? WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER
                                              : WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE;
        wchar_t profName[MAX_PATH] = {};
        if (fnGetDef(activeScope, monKey.c_str(), CPT_ICC, CPST_NONE, 0, sizeof(profName), profName)) {
            if (wcsstr(profName, L"BOE0977") != nullptr) isActive = true;
        }
    }
    FreeLibrary(hMscms);
    return isActive;
}

bool FactoryColorController::SetFactoryCalibration(bool enable, const std::wstring& backupDir, std::wstring& logMsg) noexcept {
    std::wstring adp, monKey;
    if (!FindBoe0977DisplayInfo(adp, monKey)) {
        logMsg = L"未检测到 BOE0977 笔记本内屏设备";
        return false;
    }

    std::wstring icmPath;
    if (!EnsureFactoryIcmExtracted(backupDir, icmPath)) {
        logMsg = L"提取内置 BOE0977 出厂校色文件失败";
        return false;
    }

    HMODULE hMscms = LoadLibraryW(L"mscms.dll");
    if (!hMscms) {
        logMsg = L"无法加载系统色彩管理库 mscms.dll";
        return false;
    }

    using InstallFn = BOOL (WINAPI*)(PCWSTR, PCWSTR);
    using SetUserFn = BOOL (WINAPI*)(PCWSTR, DWORD, BOOL);
    using AssocFn   = BOOL (WINAPI*)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, PCWSTR);
    using DisassFn  = BOOL (WINAPI*)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, PCWSTR);
    using SetDefFn  = BOOL (WINAPI*)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, COLORPROFILETYPE, COLORPROFILESUBTYPE, DWORD, LPCWSTR);
    using SetCalFn  = BOOL (WINAPI*)(BOOL);

    auto fnInstall = reinterpret_cast<InstallFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "InstallColorProfileW")));
    auto fnSetUser = reinterpret_cast<SetUserFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsSetUsePerUserProfiles")));
    auto fnAssoc   = reinterpret_cast<AssocFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsAssociateColorProfileWithDevice")));
    auto fnDisass  = reinterpret_cast<DisassFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsDisassociateColorProfileFromDevice")));
    auto fnSetDef  = reinterpret_cast<SetDefFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsSetDefaultColorProfile")));
    auto fnSetCal  = reinterpret_cast<SetCalFn>(reinterpret_cast<void*>(GetProcAddress(hMscms, "WcsSetCalibrationManagementState")));

    constexpr DWORD kClassMonitor = 0x6D6E7472u; // 'mntr'
    bool ok = false;

    if (enable) {
        std::wstring spoolIcm = L"C:\\Windows\\System32\\spool\\drivers\\color\\";
        spoolIcm += kBoeIcmFileName;
        if (GetFileAttributesW(spoolIcm.c_str()) == INVALID_FILE_ATTRIBUTES && fnInstall) {
            fnInstall(nullptr, icmPath.c_str());
        }
        if (fnSetUser) fnSetUser(monKey.c_str(), kClassMonitor, TRUE);
        if (fnAssoc) {
            if (!fnAssoc(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, kBoeIcmFileName, monKey.c_str())) {
                fnAssoc(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, icmPath.c_str(), monKey.c_str());
            }
        }
        if (fnSetDef)  ok = (fnSetDef(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, monKey.c_str(),
                                      CPT_ICC, CPST_NONE, 0, kBoeIcmFileName) != FALSE);
        if (fnSetCal)  fnSetCal(TRUE);

        std::vector<uint8_t> bytes;
        WORD ramp[3][256] = {};
        if (LoadFileBytes(icmPath, bytes) && ParseIcmVcgtGammaRamp(bytes, ramp)) {
            HDC hdc = CreateDCW(L"DISPLAY", adp.c_str(), nullptr, nullptr);
            if (hdc) {
                SetDeviceGammaRamp(hdc, ramp);
                DeleteDC(hdc);
            }
        }
        FreeLibrary(hMscms);
        ok = IsFactoryCalibrationActive();
        logMsg = ok ? L"已启用 BOE0977_B025AA40B0CB 出厂硬件校色并即时加载 LUT 曲线"
                    : L"关联出厂校色文件失败（建议在管理员模式下重试）";
        return ok;
    } else {
        if (fnSetUser) fnSetUser(monKey.c_str(), kClassMonitor, TRUE);
        if (fnDisass) {
            fnDisass(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, kBoeIcmFileName, monKey.c_str());
        }

        WORD linear[3][256] = {};
        for (int i = 0; i < 256; ++i) {
            WORD v = static_cast<WORD>(i * 257);
            linear[0][i] = linear[1][i] = linear[2][i] = v;
        }
        HDC hdc = CreateDCW(L"DISPLAY", adp.c_str(), nullptr, nullptr);
        if (hdc) {
            SetDeviceGammaRamp(hdc, linear);
            DeleteDC(hdc);
        }
        FreeLibrary(hMscms);
        ok = !IsFactoryCalibrationActive();
        logMsg = ok ? L"已关闭出厂硬件校色并恢复内屏原生线性色彩"
                    : L"关闭出厂硬件校色失败";
        return ok;
    }
}

// ============================================================================
// LightingController Implementation:
//   - Keyboard: EC SingleZone RGB (0x078C + 0x0769..0x076B + 0x0767 + 0x07C5)
//   - Coastline Lightbar: ITE 048D:6008 (MEZone_Lighbar2 UsagePage=0xFF03)
// ============================================================================
bool LightingController::ReadState(const EcController& ec, LiveTelemetry& out) noexcept {
    HANDLE hLb = OpenIteCoastlineLightbarHid();
    if (hLb != INVALID_HANDLE_VALUE) {
        out.kbHidConnected = true;
        CloseHandle(hLb);
    } else {
        out.kbHidConnected = false;
    }
    ec.ReadByte(ec::kLightbarCtrl, out.ecLightbarCtrl);
    return ec.IsOpen() || out.kbHidConnected;
}

bool LightingController::ApplyKeyboard(const EcController& ec, const LightingConfig& inCfg,
                                       bool forceOff, std::wstring& logMsg) noexcept {
    if (!ec.IsOpen()) {
        logMsg = L"EC 通道未打开，无法控制键盘背光";
        return false;
    }
    LightingConfig cfg = inCfg;
    cfg.Sanitize();

    std::wstring err;
    uint8_t cur767 = 0, cur78C = 0, cur7C5 = 0;
    ec.ReadByte(ec::kLightTrigger,    cur767);
    ec.ReadByte(ec::kSingleKblEnable, cur78C);
    ec.ReadByte(ec::kRgbKbBreath,     cur7C5);

    if (forceOff || !cfg.kbEnabled) {
        // Stop Rainbow (0x0767 bit7=0) & Breathing (0x07C5 bits2..0=0), then set PowerDisable (0x078C bit1=1)
        ec.WriteWhitelistedByte(ec::kLightTrigger,    static_cast<uint8_t>(cur767 & 0x7Fu), &err);
        ec.WriteWhitelistedByte(ec::kRgbKbBreath,     static_cast<uint8_t>(cur7C5 & 0xF8u), &err);
        uint8_t off78C = static_cast<uint8_t>((cur78C & 0x0Fu) | 0x02u | 0x10u);
        if (!ec.WriteWhitelistedByte(ec::kSingleKblEnable, off78C, &err)) {
            logMsg = L"关闭键盘背光失败: " + err;
            return false;
        }
        logMsg = L"键盘背光已关闭";
        return true;
    }

    // 1. Enable Keyboard LED Power (clear bit 1) and set Brightness 1..4 (bit4=1 | level<<5)
    uint8_t on78C = static_cast<uint8_t>((cur78C & 0x0Du) | 0x10u | (static_cast<uint8_t>(cfg.kbBrightness & 0x07) << 5));
    if (!ec.WriteWhitelistedByte(ec::kSingleKblEnable, on78C, &err)) {
        logMsg = L"设置键盘背光亮度失败: " + err;
        return false;
    }

    if (cfg.kbEffect == 0) {
        // Static Custom RGB (0..50 PWM scale; OEM white balance for pure white = 50, 40, 40)
        ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>(cur767 & 0x7Fu), &err);
        ec.WriteWhitelistedByte(ec::kRgbKbBreath,  static_cast<uint8_t>(cur7C5 & 0xF8u), &err);

        uint8_t r8 = GetRValue(cfg.kbColor);
        uint8_t g8 = GetGValue(cfg.kbColor);
        uint8_t b8 = GetBValue(cfg.kbColor);
        uint8_t r50 = static_cast<uint8_t>((r8 * 50 + 127) / 255);
        uint8_t g50 = static_cast<uint8_t>((g8 * 50 + 127) / 255);
        uint8_t b50 = static_cast<uint8_t>((b8 * 50 + 127) / 255);
        if (r8 >= 245 && g8 >= 245 && b8 >= 245) {
            r50 = 50; g50 = 40; b50 = 40;
        }

        ec.WriteWhitelistedByte(ec::kRgbKbRed,   r50, &err);
        ec.WriteWhitelistedByte(ec::kRgbKbGreen, g50, &err);
        ec.WriteWhitelistedByte(ec::kRgbKbBlue,  b50, &err);

        uint8_t trig = 0;
        ec.ReadByte(ec::kLightTrigger, trig);
        ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>((trig & 0x7Fu) | 0x20u), &err);
        logMsg = L"键盘单区自定义 RGB 常亮已生效";
    } else if (cfg.kbEffect == 1) {
        // Rainbow Cycle (0x0769..6B=0, 0x0767 bit7=1)
        ec.WriteWhitelistedByte(ec::kRgbKbBreath,  static_cast<uint8_t>(cur7C5 & 0xF8u), &err);
        ec.WriteWhitelistedByte(ec::kRgbKbRed,   0, &err);
        ec.WriteWhitelistedByte(ec::kRgbKbGreen, 0, &err);
        ec.WriteWhitelistedByte(ec::kRgbKbBlue,  0, &err);

        uint8_t trig = 0;
        ec.ReadByte(ec::kLightTrigger, trig);
        ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>((trig & ~0x20u) | 0x80u), &err);
        logMsg = L"键盘七彩渐变循环已生效";
    } else {
        // Hardware Breathing Presets 1..4 (kbEffect 2..5 -> idx 1..4 on 0x07C5 bits 2..0)
        int idx = std::clamp(cfg.kbEffect - 1, 1, 4);
        ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>(cur767 & 0x7Fu), &err);
        ec.WriteWhitelistedByte(ec::kRgbKbBreath,  static_cast<uint8_t>((cur7C5 & 0xF8u) | static_cast<uint8_t>(idx)), &err);
        logMsg = L"键盘硬件呼吸灯效已生效";
    }
    return true;
}

bool LightingController::ApplyLightbar(const EcController& ec, const LightingConfig& inCfg,
                                       bool forceOff, std::wstring& logMsg) noexcept {
    LightingConfig cfg = inCfg;
    cfg.Sanitize();

    HANDLE hLb = OpenIteCoastlineLightbarHid();
    if (hLb == INVALID_HANDLE_VALUE) {
        logMsg = L"未找到 ITE 048D:6008 前侧海岸线灯带控制器";
        return false;
    }

    std::wstring err;
    uint8_t cur748 = 0x81u;
    if (ec.IsOpen()) ec.ReadByte(ec::kLightbarCtrl, cur748);

    if (forceOff || !cfg.lbEnabled) {
        for (uint8_t slot = 1; slot <= 9; ++slot) {
            const uint8_t blk[9] = { 0x00, 0x14, 0x00, slot, 0, 0, 0, 0, 0 };
            SendHidFeature9(hLb, blk);
        }
        const uint8_t brZero[9] = { 0x00, 0x09, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        const uint8_t off5[9]   = { 0x00, 0x08, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        const uint8_t off1[9]   = { 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        const uint8_t off6[9]   = { 0x00, 0x08, 0x06, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00 };
        SendHidFeature9(hLb, brZero);
        Sleep(10);
        SendHidFeature9(hLb, off5);
        Sleep(10);
        SendHidFeature9(hLb, off1);
        Sleep(10);
        bool ok = SendHidFeature9(hLb, off6);
        CloseHandle(hLb);
        if (ec.IsOpen()) {
            ec.WriteWhitelistedByte(ec::kLightbarRed,   0, &err);
            ec.WriteWhitelistedByte(ec::kLightbarGreen, 0, &err);
            ec.WriteWhitelistedByte(ec::kLightbarBlue,  0, &err);
            uint8_t off748 = static_cast<uint8_t>((cur748 & 0x73u) | 0x0Cu | 0x01u);
            ec.WriteWhitelistedByte(ec::kLightbarCtrl, off748, &err);
            uint8_t trig = 0;
            ec.ReadByte(ec::kLightTrigger, trig);
            ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>(trig | 0x02u), &err);
        }
        logMsg = L"海岸线灯带已关闭";
        return ok;
    }

    if (ec.IsOpen()) {
        uint8_t on748 = static_cast<uint8_t>((cur748 & ~0x06u) | 0x81u);
        ec.WriteWhitelistedByte(ec::kLightbarCtrl, on748, &err);
        uint8_t trig = 0;
        ec.ReadByte(ec::kLightTrigger, trig);
        ec.WriteWhitelistedByte(ec::kLightTrigger, static_cast<uint8_t>(trig | 0x02u), &err);
    }

    const uint8_t wake6[9] = { 0x00, 0x08, 0x06, 0x00, 0x01, 0x64, 0x00, 0x00, 0x00 };
    SendHidFeature9(hLb, wake6);
    Sleep(12);
    // Reset ITE 8291 state machine before programming palette slots so static mode never flashes Slot 1 Red
    const uint8_t stop1[9] = { 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    SendHidFeature9(hLb, stop1);
    Sleep(12);

    constexpr uint8_t kBrightMap[5] = { 0, 8, 22, 36, 50 };
    constexpr uint8_t kSpeedMap[5]  = { 10, 7, 5, 3, 1 };
    const uint8_t light = kBrightMap[cfg.lbBrightness];
    const uint8_t speed = kSpeedMap[cfg.lbSpeed];

    constexpr uint8_t kSpectrum7[7][3] = {
        { 255, 0, 0 }, { 255, 165, 0 }, { 255, 255, 0 }, { 0, 255, 0 },
        { 0, 0, 255 }, { 0, 255, 255 }, { 139, 0, 255 }
    };

    uint8_t hwEffect = 0x03;
    uint8_t colorIdx = 0x00;
    uint8_t hwDir    = 0x00;
    uint8_t hwSpeed  = speed;

    if (cfg.lbEffect == 0 || cfg.lbEffect == 1) {
        // 0 = Static Single Color (0x01), 1 = Breathing Single Color (0x02)
        hwEffect = (cfg.lbEffect == 0) ? 0x01 : 0x02;
        colorIdx = 0x08; // MEZone_Lighbar2 uses 9 color blocks (slots 1..9) with ColorIndex=8!
        COLORREF c = cfg.lbColor;
        for (uint8_t slot = 1; slot <= 9; ++slot) {
            const uint8_t pkt[9] = {
                0x00, 0x14, 0x00, slot, GetRValue(c), GetGValue(c), GetBValue(c), 0x00, 0x00
            };
            SendHidFeature9(hLb, pkt);
            Sleep(8);
        }
    } else if (cfg.lbEffect == 2) {
        // 2 = Rainbow Wave (0x03): ITE 8291 fw 18.02 strictly requires ColorIndex = 0x00 and Direction = 0x01..0x04!
        hwEffect = 0x03;
        colorIdx = 0x00;
        hwDir    = 0x01;
    } else if (cfg.lbEffect == 3) {
        // 3 = Rainbow Cycle (0x05): ITE 8291 fw 18.02 built-in HSV loop (Speed=0, ColorIndex=0, Dir=0)
        hwEffect = 0x05;
        hwSpeed  = 0x00;
        colorIdx = 0x00;
        hwDir    = 0x00;
    } else {
        // 4 = Raindrop Sparkle Flash (0x0A, continuous keyless flash!), 5 = Colorful Mix (0x13)
        hwEffect = (cfg.lbEffect == 4) ? 0x0A : 0x13;
        colorIdx = 0x08;
        hwDir    = 0x00;
        for (uint8_t i = 0; i < 7; ++i) {
            const uint8_t pkt[9] = {
                0x00, 0x14, 0x00, static_cast<uint8_t>(i + 1),
                kSpectrum7[i][0], kSpectrum7[i][1], kSpectrum7[i][2], 0x00, 0x00
            };
            SendHidFeature9(hLb, pkt);
            Sleep(8);
        }
    }

    Sleep(18);
    const uint8_t effPkt[9] = { 0x00, 0x08, 0x02, hwEffect, hwSpeed, light, colorIdx, hwDir, 0x00 };
    bool ok = SendHidFeature9(hLb, effPkt);
    CloseHandle(hLb);
    logMsg = ok ? L"前侧海岸线灯带设置已生效" : L"写入海岸线灯带 HID 失败";
    return ok;
}

bool LightingController::ApplyAll(const EcController& ec, const LightingConfig& cfg, bool acOnline, std::wstring& logMsg) noexcept {
    const bool forceOff = (!acOnline && cfg.autoOffOnDc);
    std::wstring kbMsg, lbMsg;
    bool okKb = ApplyKeyboard(ec, cfg, forceOff, kbMsg);
    bool okLb = ApplyLightbar(ec, cfg, forceOff, lbMsg);
    logMsg = kbMsg + L" | " + lbMsg;
    return okKb && okLb;
}

} // namespace revolite
