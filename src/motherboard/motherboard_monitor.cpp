#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <cfgmgr32.h>
#include <powrprof.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <cmath>
#include <cstdio>
#include <vector>

namespace ironsight {

namespace {

/* Standard Windows SecurityDevices (TPM) Device Setup Class GUID */
static const GUID kGuidDevClassSecurityDevices = {
    0xd94ee5d8, 0xd189, 0x4994, { 0x83, 0xd2, 0xf6, 0x8d, 0x7d, 0x41, 0xb0, 0xe6 }
};

std::string query_os_string(std::string& out_build) {
    std::string product = "Windows";
    std::string disp_ver;
    std::string build;
    DWORD ubr = 0;

    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        wchar_t buf[128] = {};
        DWORD sz = sizeof(buf);
        if (RegQueryValueExW(hk, L"ProductName", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
            product = win::wide_to_utf8(buf);
        }
        sz = sizeof(buf);
        if (RegQueryValueExW(hk, L"DisplayVersion", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
            disp_ver = win::wide_to_utf8(buf);
        }
        sz = sizeof(buf);
        if (RegQueryValueExW(hk, L"CurrentBuildNumber", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
            build = win::wide_to_utf8(buf);
        }
        DWORD dsz = sizeof(ubr);
        RegQueryValueExW(hk, L"UBR", nullptr, nullptr, reinterpret_cast<LPBYTE>(&ubr), &dsz);
        RegCloseKey(hk);
    }

    int build_num = build.empty() ? 0 : std::atoi(build.c_str());
    if (build_num >= 22000 && product.find("Windows 10") != std::string::npos) {
        auto pos = product.find("Windows 10");
        product.replace(pos, 10, "Windows 11");
    }
    out_build = build + (ubr > 0 ? ("." + std::to_string(ubr)) : "");
    if (!disp_ver.empty()) product += " " + disp_ver;
    return product;
}

std::string query_active_power_scheme() {
    GUID* active = nullptr;
    if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || !active) return "Balanced";
    DWORD sz = 0;
    PowerReadFriendlyName(nullptr, active, nullptr, nullptr, nullptr, &sz);
    std::string name = "Power Scheme";
    if (sz > 0) {
        std::vector<BYTE> buf(sz);
        if (PowerReadFriendlyName(nullptr, active, nullptr, nullptr, buf.data(), &sz) == ERROR_SUCCESS) {
            name = win::wide_to_utf8(reinterpret_cast<const wchar_t*>(buf.data()));
        }
    }
    LocalFree(active);
    return name;
}

std::string get_dev_reg_prop(HDEVINFO set, SP_DEVINFO_DATA* did, DWORD prop) {
    wchar_t buf[256] = {};
    DWORD req = 0;
    if (SetupDiGetDeviceRegistryPropertyW(set, did, prop, nullptr, reinterpret_cast<PBYTE>(buf), sizeof(buf), &req)) {
        return win::wide_to_utf8(buf);
    }
    return {};
}

void enumerate_setupapi_class(const GUID* cls, const char* category, std::vector<HardwareDeviceNode>& out, size_t max_items = 64) {
    HDEVINFO set = SetupDiGetClassDevsW(cls, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;

    SP_DEVINFO_DATA did{};
    did.cbSize = sizeof(did);
    size_t added = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &did) && added < max_items; ++i) {
        std::string name = get_dev_reg_prop(set, &did, SPDRP_FRIENDLYNAME);
        if (name.empty()) name = get_dev_reg_prop(set, &did, SPDRP_DEVICEDESC);
        if (name.empty()) continue;

        HardwareDeviceNode node;
        node.category = category;
        node.name = std::move(name);
        node.manufacturer = get_dev_reg_prop(set, &did, SPDRP_MFG);
        node.hardware_id = get_dev_reg_prop(set, &did, SPDRP_HARDWAREID);
        node.location = get_dev_reg_prop(set, &did, SPDRP_LOCATION_INFORMATION);

        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, did.DevInst, 0) == CR_SUCCESS) {
            node.status = (problem == 0) ? "OK" : ("Problem #" + std::to_string(problem));
        } else {
            node.status = "Present";
        }
        out.push_back(std::move(node));
        added++;
    }
    SetupDiDestroyDeviceInfoList(set);
}

std::vector<MonitorInfo> enumerate_monitors() {
    std::vector<MonitorInfo> out;
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
        MonitorInfo m;
        m.device_name = win::wide_to_utf8(dd.DeviceName);
        m.primary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;

        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
            m.width_px = dm.dmPelsWidth;
            m.height_px = dm.dmPelsHeight;
            m.refresh_hz = dm.dmDisplayFrequency;
            m.bits_per_pixel = dm.dmBitsPerPel;
        }

        DISPLAY_DEVICEW mon{};
        mon.cb = sizeof(mon);
        if (EnumDisplayDevicesW(dd.DeviceName, 0, &mon, EDD_GET_DEVICE_INTERFACE_NAME)) {
            m.friendly_name = win::wide_to_utf8(mon.DeviceString);
        }
        if (m.friendly_name.empty()) m.friendly_name = "Display " + std::to_string(out.size() + 1);

        /* Try EDID from SetupAPI GUID_DEVCLASS_MONITOR for model & physical diagonal */
        HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_MONITOR, nullptr, nullptr, DIGCF_PRESENT);
        if (set != INVALID_HANDLE_VALUE) {
            SP_DEVINFO_DATA did{};
            did.cbSize = sizeof(did);
            if (SetupDiEnumDeviceInfo(set, static_cast<DWORD>(out.size()), &did)) {
                HKEY hKey = SetupDiOpenDevRegKey(set, &did, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
                if (hKey != INVALID_HANDLE_VALUE) {
                    BYTE edid[256] = {};
                    DWORD sz = sizeof(edid);
                    if (RegQueryValueExW(hKey, L"EDID", nullptr, nullptr, edid, &sz) == ERROR_SUCCESS && sz >= 128) {
                        uint16_t mfg = static_cast<uint16_t>((edid[8] << 8) | edid[9]);
                        char mfg_str[4] = {
                            static_cast<char>(((mfg >> 10) & 0x1F) + 'A' - 1),
                            static_cast<char>(((mfg >> 5) & 0x1F) + 'A' - 1),
                            static_cast<char>((mfg & 0x1F) + 'A' - 1),
                            '\0'
                        };
                        m.manufacturer_id = mfg_str;
                        uint8_t w_cm = edid[21];
                        uint8_t h_cm = edid[22];
                        if (w_cm > 0 && h_cm > 0) {
                            m.physical_diag_inches = std::hypot(static_cast<double>(w_cm), static_cast<double>(h_cm)) / 2.54;
                        }
                        /* Parse EDID descriptor blocks (54..125) for Monitor Name (tag 0xFC) */
                        for (int b = 54; b <= 108; b += 18) {
                            if (edid[b] == 0 && edid[b + 1] == 0 && edid[b + 3] == 0xFC) {
                                std::string name(reinterpret_cast<const char*>(&edid[b + 5]), 13);
                                auto nl = name.find('\n');
                                if (nl != std::string::npos) name.resize(nl);
                                name = win::trim_copy(name);
                                if (!name.empty()) m.friendly_name = name;
                            }
                        }
                    }
                    RegCloseKey(hKey);
                }
            }
            SetupDiDestroyDeviceInfoList(set);
        }
        out.push_back(std::move(m));
    }
    return out;
}

} // namespace

struct MotherboardAndExplorerMonitor::Impl {
    MotherboardSnapshot cached_mb;
    HardwareInventory cached_inv;
    PDH_HQUERY pdh_query = nullptr;
    PDH_HCOUNTER thermal_counter = nullptr;
    bool pdh_ok = false;

    void scan_devices() {
        cached_inv.devices.clear();
        enumerate_setupapi_class(&GUID_DEVCLASS_PROCESSOR, "Processors", cached_inv.devices, 32);
        enumerate_setupapi_class(&GUID_DEVCLASS_DISPLAY, "Display Adapters", cached_inv.devices, 16);
        enumerate_setupapi_class(&GUID_DEVCLASS_DISKDRIVE, "Storage Drives", cached_inv.devices, 32);
        enumerate_setupapi_class(&GUID_DEVCLASS_NET, "Network Adapters", cached_inv.devices, 32);
        enumerate_setupapi_class(&GUID_DEVCLASS_MEDIA, "Audio & Media", cached_inv.devices, 32);
        enumerate_setupapi_class(&GUID_DEVCLASS_USB, "USB Controllers & Hubs", cached_inv.devices, 48);
        enumerate_setupapi_class(&GUID_DEVCLASS_BLUETOOTH, "Bluetooth", cached_inv.devices, 16);
        enumerate_setupapi_class(&kGuidDevClassSecurityDevices, "TPM & Security", cached_inv.devices, 16);
        enumerate_setupapi_class(&GUID_DEVCLASS_SYSTEM, "Chipset & PCIe System", cached_inv.devices, 48);
        cached_inv.monitors = enumerate_monitors();
    }
};

MotherboardAndExplorerMonitor::MotherboardAndExplorerMonitor() : impl_(std::make_unique<Impl>()) {}

MotherboardAndExplorerMonitor::~MotherboardAndExplorerMonitor() {
    if (impl_ && impl_->pdh_query) PdhCloseQuery(impl_->pdh_query);
}

void MotherboardAndExplorerMonitor::initialize(const IsSmbiosInfo& smbios, const IsSecurityPosture& sec) {
    impl_->cached_mb.smbios = smbios;
    impl_->cached_mb.security = sec;
    impl_->cached_mb.os_name = query_os_string(impl_->cached_mb.os_build);
    impl_->cached_mb.os_arch = "x64 (AMD64)";

    wchar_t cname[128] = {};
    DWORD csz = 128;
    if (GetComputerNameW(cname, &csz)) impl_->cached_mb.computer_name = win::wide_to_utf8(cname);
    impl_->cached_mb.active_power_scheme = query_active_power_scheme();

    impl_->scan_devices();

    if (PdhOpenQueryW(nullptr, 0, &impl_->pdh_query) == ERROR_SUCCESS) {
        if (PdhAddEnglishCounterW(impl_->pdh_query, L"\\Thermal Zone Information(*)\\Temperature", 0, &impl_->thermal_counter) == ERROR_SUCCESS) {
            PdhCollectQueryData(impl_->pdh_query);
            impl_->pdh_ok = true;
        }
    }
}

void MotherboardAndExplorerMonitor::on_hardware_change() {
    impl_->scan_devices();
}

void MotherboardAndExplorerMonitor::poll(SensorEngine& engine, MotherboardSnapshot& out_mb, HardwareInventory& out_inv) {
    impl_->cached_mb.active_power_scheme = query_active_power_scheme();
    impl_->cached_mb.thermal_zones.clear();

    if (impl_->pdh_query && impl_->pdh_ok && impl_->thermal_counter &&
        PdhCollectQueryData(impl_->pdh_query) == ERROR_SUCCESS) {
        DWORD sz = 0, cnt = 0;
        if (PdhGetFormattedCounterArrayW(impl_->thermal_counter, PDH_FMT_DOUBLE, &sz, &cnt, nullptr) == PDH_MORE_DATA && sz > 0) {
            std::vector<BYTE> buf(sz);
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
            if (PdhGetFormattedCounterArrayW(impl_->thermal_counter, PDH_FMT_DOUBLE, &sz, &cnt, items) == ERROR_SUCCESS) {
                for (DWORD i = 0; i < cnt; ++i) {
                    if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                    double raw = items[i].FmtValue.doubleValue;
                    double tc = (raw > 200.0) ? (raw - 273.15) : raw;
                    if (tc > 0.0 && tc < 130.0) {
                        ThermalZoneInfo tz;
                        tz.name = win::wide_to_utf8(items[i].szName);
                        tz.temp_c = tc;
                        tz.valid = true;
                        tz.source = "ACPI Thermal Zone";
                        impl_->cached_mb.thermal_zones.push_back(tz);

                        std::string board_lbl = impl_->cached_mb.smbios.board_product[0]
                            ? impl_->cached_mb.smbios.board_product : "Motherboard";
                        engine.update_sensor("mb.thermal." + std::to_string(i), "mb0", board_lbl,
                            "Thermal Zone: " + tz.name, IS_CAT_MOTHERBOARD, IS_UNIT_CELSIUS, tc, "ACPI PDH", IS_MEAS_MEASURED);
                    }
                }
            }
        }
    }

    if (impl_->cached_mb.thermal_zones.empty()) {
        std::string board_lbl = impl_->cached_mb.smbios.board_product[0]
            ? impl_->cached_mb.smbios.board_product : "Motherboard";
        engine.register_unavailable_sensor("mb.superio.sensors", "mb0", board_lbl,
            "Super I/O VRM / Chassis Fans", IS_CAT_MOTHERBOARD, IS_UNIT_RPM,
            "Super I/O / EC", IS_MEAS_PRIVILEGED_REQ,
            "Direct Super I/O & EC polling requires a signed kernel driver; disabled in user-mode for safety");
    }

    out_mb = impl_->cached_mb;
    out_inv = impl_->cached_inv;
}

} // namespace ironsight
