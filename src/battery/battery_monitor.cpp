#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <batclass.h>
#include <winioctl.h>

#include <algorithm>
#include <cstring>

namespace ironsight {

struct BatteryMonitor::Impl {
    std::wstring device_interface_path;
    bool queried_path = false;

    void locate_battery() {
        device_interface_path.clear();
        HDEVINFO hdev = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (hdev == INVALID_HANDLE_VALUE) return;

        SP_DEVICE_INTERFACE_DATA did{};
        did.cbSize = sizeof(did);
        if (SetupDiEnumDeviceInterfaces(hdev, nullptr, &GUID_DEVCLASS_BATTERY, 0, &did)) {
            DWORD req = 0;
            SetupDiGetDeviceInterfaceDetailW(hdev, &did, nullptr, 0, &req, nullptr);
            if (req > 0) {
                std::vector<BYTE> buf(req);
                auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (SetupDiGetDeviceInterfaceDetailW(hdev, &did, detail, req, nullptr, nullptr)) {
                    device_interface_path = detail->DevicePath;
                }
            }
        }
        SetupDiDestroyDeviceInfoList(hdev);
        queried_path = true;
    }
};

BatteryMonitor::BatteryMonitor() : impl_(std::make_unique<Impl>()) {}
BatteryMonitor::~BatteryMonitor() = default;

void BatteryMonitor::initialize() {
    impl_->locate_battery();
}

void BatteryMonitor::poll(SensorEngine& engine, BatterySnapshot& out_bat) {
    out_bat = BatterySnapshot{};

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        out_bat.ac_online = (sps.ACLineStatus == 1);
        if (sps.BatteryFlag == 128 || sps.BatteryFlag == 255) {
            out_bat.present = false;
            return;
        }
        out_bat.present = true;
        out_bat.charging = (sps.BatteryFlag & 8) != 0;
        if (sps.BatteryLifePercent <= 100) {
            out_bat.charge_percent = static_cast<double>(sps.BatteryLifePercent);
        }
        if (sps.BatteryLifeTime != static_cast<DWORD>(-1)) {
            out_bat.estimated_runtime_min = static_cast<int32_t>(sps.BatteryLifeTime / 60u);
        }
    }

    if (!impl_->device_interface_path.empty()) {
        win::ScopedHandle h(CreateFileW(impl_->device_interface_path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (h.valid()) {
            ULONG tag = 0, wait_ms = 0, ret = 0;
            if (DeviceIoControl(h.get(), IOCTL_BATTERY_QUERY_TAG, &wait_ms, sizeof(wait_ms), &tag, sizeof(tag), &ret, nullptr) && tag != 0) {
                out_bat.present = true;

                BATTERY_QUERY_INFORMATION bqi{};
                bqi.BatteryTag = tag;
                bqi.InformationLevel = BatteryInformation;
                BATTERY_INFORMATION bi{};
                if (DeviceIoControl(h.get(), IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi), &bi, sizeof(bi), &ret, nullptr)) {
                    out_bat.design_capacity_mwh = bi.DesignedCapacity;
                    out_bat.full_charge_capacity_mwh = bi.FullChargedCapacity;
                    out_bat.cycle_count = bi.CycleCount;
                    char chem[5] = {};
                    std::memcpy(chem, bi.Chemistry, 4);
                    out_bat.chemistry = win::trim_copy(chem);
                    if (bi.DesignedCapacity > 0 && bi.FullChargedCapacity > 0) {
                        out_bat.health_percent = std::clamp(100.0 * static_cast<double>(bi.FullChargedCapacity) /
                                                            static_cast<double>(bi.DesignedCapacity), 0.0, 100.0);
                        out_bat.wear_percent = std::max(0.0, 100.0 - out_bat.health_percent);
                    }
                }

                auto query_wstr = [&](BATTERY_QUERY_INFORMATION_LEVEL lvl) -> std::string {
                    BATTERY_QUERY_INFORMATION q{};
                    q.BatteryTag = tag;
                    q.InformationLevel = lvl;
                    wchar_t wbuf[128] = {};
                    DWORD r = 0;
                    if (DeviceIoControl(h.get(), IOCTL_BATTERY_QUERY_INFORMATION, &q, sizeof(q), wbuf, sizeof(wbuf), &r, nullptr)) {
                        return win::wide_to_utf8(wbuf);
                    }
                    return {};
                };
                out_bat.device_name = query_wstr(BatteryDeviceName);
                out_bat.manufacturer = query_wstr(BatteryManufactureName);
                out_bat.serial_number = query_wstr(BatterySerialNumber);

                BATTERY_WAIT_STATUS bws{};
                bws.BatteryTag = tag;
                BATTERY_STATUS bs{};
                if (DeviceIoControl(h.get(), IOCTL_BATTERY_QUERY_STATUS, &bws, sizeof(bws), &bs, sizeof(bs), &ret, nullptr)) {
                    out_bat.remaining_capacity_mwh = bs.Capacity;
                    if (out_bat.full_charge_capacity_mwh > 0 && bs.Capacity != BATTERY_UNKNOWN_CAPACITY) {
                        out_bat.charge_percent = std::clamp(100.0 * static_cast<double>(bs.Capacity) /
                                                            static_cast<double>(out_bat.full_charge_capacity_mwh), 0.0, 100.0);
                    }
                    if (bs.Voltage != BATTERY_UNKNOWN_VOLTAGE) out_bat.voltage_mv = static_cast<double>(bs.Voltage);
                    if (bs.Rate != static_cast<LONG>(BATTERY_UNKNOWN_RATE)) out_bat.rate_mw = static_cast<double>(bs.Rate);
                    out_bat.charging = (bs.PowerState & BATTERY_CHARGING) != 0;
                    out_bat.ac_online = (bs.PowerState & BATTERY_POWER_ON_LINE) != 0;
                }
            }
        }
    }

    if (out_bat.present) {
        std::string bname = out_bat.device_name.empty() ? "System Battery" : out_bat.device_name;
        engine.update_sensor("battery.charge", "bat0", bname, "Remaining Charge",
            IS_CAT_BATTERY, IS_UNIT_PERCENT, out_bat.charge_percent, "Windows Battery API", IS_MEAS_MEASURED);
        engine.update_sensor("battery.health", "bat0", bname, "Battery Health",
            IS_CAT_BATTERY, IS_UNIT_PERCENT, out_bat.health_percent, "Windows Battery API", IS_MEAS_CALCULATED);
        engine.update_sensor("battery.wear", "bat0", bname, "Battery Wear Level",
            IS_CAT_BATTERY, IS_UNIT_PERCENT, out_bat.wear_percent, "Windows Battery API", IS_MEAS_CALCULATED);
        if (out_bat.voltage_mv > 0.0) {
            engine.update_sensor("battery.voltage", "bat0", bname, "Battery Voltage",
                IS_CAT_BATTERY, IS_UNIT_MILLIVOLT, out_bat.voltage_mv, "Windows Battery API", IS_MEAS_MEASURED);
        }
        if (out_bat.rate_mw != 0.0) {
            engine.update_sensor("battery.rate", "bat0", bname, "Charge / Discharge Rate",
                IS_CAT_POWER, IS_UNIT_WATT, out_bat.rate_mw / 1000.0, "Windows Battery API", IS_MEAS_MEASURED);
        }
    }
}

} // namespace ironsight
