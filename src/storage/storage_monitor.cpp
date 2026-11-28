#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <nvme.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace ironsight {

namespace {

std::string bus_type_name(STORAGE_BUS_TYPE bt) {
    switch (bt) {
        case BusTypeNvme: return "NVMe";
        case BusTypeSata: return "SATA";
        case BusTypeSas: return "SAS";
        case BusTypeUsb: return "USB";
        case BusTypeRAID: return "RAID";
        case BusTypeScsi: return "SCSI";
        case BusTypeVirtual:
        case BusTypeFileBackedVirtual: return "Virtual";
        case BusTypeSpaces: return "Storage Spaces";
        default: return "Other";
    }
}

uint64_t read_u64_le(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

/* Reads low 64 bits of 128-bit NVMe counter (sufficient up to 18 exabytes of 512KB units) */
double nvme_units_to_gb(const uint8_t raw16[16]) {
    uint64_t lo = read_u64_le(raw16);
    /* Each data unit = 1000 * 512 bytes = 512,000 bytes */
    return (static_cast<double>(lo) * 512000.0) / (1024.0 * 1024.0 * 1024.0);
}

} // namespace

struct StorageMonitor::Impl {
    std::vector<StorageDriveTelemetry> static_drives;
    PDH_HQUERY pdh_query = nullptr;
    PDH_HCOUNTER read_bps = nullptr;
    PDH_HCOUNTER write_bps = nullptr;
    PDH_HCOUNTER read_lat = nullptr;
    PDH_HCOUNTER write_lat = nullptr;
    PDH_HCOUNTER read_iops = nullptr;
    PDH_HCOUNTER write_iops = nullptr;
    PDH_HCOUNTER queue_len = nullptr;
    PDH_HCOUNTER disk_time = nullptr;
    bool pdh_ok = false;

    void query_nvme_and_temp(HANDLE h, StorageDriveTelemetry& d) {
        /* 1. Native Windows Storage Temperature Property (works for NVMe & SATA without admin on Win10/11) */
        STORAGE_PROPERTY_QUERY tq{};
        tq.PropertyId = StorageDeviceTemperatureProperty;
        tq.QueryType = PropertyStandardQuery;
        BYTE tbuf[512] = {};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &tq, sizeof(tq), tbuf, sizeof(tbuf), &ret, nullptr) &&
            ret >= sizeof(STORAGE_TEMPERATURE_DATA_DESCRIPTOR)) {
            auto* desc = reinterpret_cast<const STORAGE_TEMPERATURE_DATA_DESCRIPTOR*>(tbuf);
            if (desc->InfoCount > 0 && desc->TemperatureInfo[0].Temperature != 0) {
                d.temp_c = static_cast<double>(desc->TemperatureInfo[0].Temperature);
                d.warn_temp_c = static_cast<double>(desc->WarningTemperature);
                d.crit_temp_c = static_cast<double>(desc->CriticalTemperature);
                d.temp_valid = (d.temp_c > 0.0 && d.temp_c < 125.0);
            }
        }

        /* 2. NVMe Health Information Log Page (0x02) via IOCTL_STORAGE_QUERY_PROPERTY */
        if (d.is_nvme) {
            std::vector<BYTE> buf(FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) +
                                  sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + sizeof(NVME_HEALTH_INFO_LOG));
            auto* pq = reinterpret_cast<STORAGE_PROPERTY_QUERY*>(buf.data());
            pq->PropertyId = StorageAdapterProtocolSpecificProperty;
            pq->QueryType = PropertyStandardQuery;
            auto* psd = reinterpret_cast<STORAGE_PROTOCOL_SPECIFIC_DATA*>(pq->AdditionalParameters);
            psd->ProtocolType = ProtocolTypeNvme;
            psd->DataType = NVMeDataTypeLogPage;
            psd->ProtocolDataRequestValue = NVME_LOG_PAGE_HEALTH_INFO;
            psd->ProtocolDataRequestSubValue = 0;
            psd->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
            psd->ProtocolDataLength = sizeof(NVME_HEALTH_INFO_LOG);

            if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, buf.data(), static_cast<DWORD>(buf.size()),
                                buf.data(), static_cast<DWORD>(buf.size()), &ret, nullptr)) {
                auto* out_desc = reinterpret_cast<const STORAGE_PROTOCOL_DATA_DESCRIPTOR*>(buf.data());
                if (out_desc->ProtocolSpecificData.ProtocolDataLength >= sizeof(NVME_HEALTH_INFO_LOG)) {
                    const BYTE* log_ptr = reinterpret_cast<const BYTE*>(&out_desc->ProtocolSpecificData) +
                                          out_desc->ProtocolSpecificData.ProtocolDataOffset;
                    const auto* health = reinterpret_cast<const NVME_HEALTH_INFO_LOG*>(log_ptr);
                    d.smart_valid = true;
                    d.critical_warning = health->CriticalWarning.AsUchar;
                    uint16_t ktemp = static_cast<uint16_t>(health->Temperature[0]) |
                                     (static_cast<uint16_t>(health->Temperature[1]) << 8);
                    if (ktemp > 200 && ktemp < 450) {
                        d.temp_c = static_cast<double>(ktemp) - 273.15;
                        d.temp_valid = true;
                    }
                    d.available_spare_pct = health->AvailableSpare;
                    d.available_spare_threshold_pct = health->AvailableSpareThreshold;
                    d.percentage_used = health->PercentageUsed;
                    d.total_host_reads_gb = nvme_units_to_gb(health->DataUnitRead);
                    d.total_host_writes_gb = nvme_units_to_gb(health->DataUnitWritten);
                    d.controller_busy_mins = read_u64_le(health->ControllerBusyTime);
                    d.power_cycles = read_u64_le(health->PowerCycle);
                    d.power_on_hours = read_u64_le(health->PowerOnHours);
                    d.unsafe_shutdowns = read_u64_le(health->UnsafeShutdowns);
                    d.media_errors = read_u64_le(health->MediaErrors);

                    if (d.critical_warning != 0 || d.media_errors > 0 || d.available_spare_pct < d.available_spare_threshold_pct) {
                        d.health_status = "Caution";
                    } else if (d.percentage_used >= 95) {
                        d.health_status = "Caution";
                    } else {
                        d.health_status = "Healthy";
                    }
                }
            }
        }
    }

    void enumerate_drives() {
        static_drives.clear();
        for (uint32_t idx = 0; idx < 16; ++idx) {
            wchar_t path[64];
            swprintf_s(path, L"\\\\.\\PhysicalDrive%u", idx);
            /* Access = 0 allows metadata/SMART IOCTLs without requiring admin! */
            win::ScopedHandle h(CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            if (!h.valid()) continue;

            StorageDriveTelemetry d;
            d.drive_index = idx;
            d.device_path = win::wide_to_utf8(path);
            d.health_status = "Healthy";

            STORAGE_PROPERTY_QUERY q{};
            q.PropertyId = StorageDeviceProperty;
            q.QueryType = PropertyStandardQuery;
            BYTE buf[1024] = {};
            DWORD ret = 0;
            if (DeviceIoControl(h.get(), IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, sizeof(buf), &ret, nullptr) &&
                ret >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
                auto* desc = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buf);
                auto read_str = [&](DWORD off) -> std::string {
                    if (off == 0 || off >= ret) return {};
                    return win::trim_copy(std::string(reinterpret_cast<const char*>(buf + off)));
                };
                d.vendor = read_str(desc->VendorIdOffset);
                d.model = read_str(desc->ProductIdOffset);
                d.firmware = read_str(desc->ProductRevisionOffset);
                d.serial = read_str(desc->SerialNumberOffset);
                d.bus_type = bus_type_name(desc->BusType);
                d.is_nvme = (desc->BusType == BusTypeNvme);
                if (d.model.empty()) d.model = "Physical Drive " + std::to_string(idx);
            }

            /* Seek penalty (SSD vs HDD) */
            STORAGE_PROPERTY_QUERY spq{};
            spq.PropertyId = StorageDeviceSeekPenaltyProperty;
            spq.QueryType = PropertyStandardQuery;
            DEVICE_SEEK_PENALTY_DESCRIPTOR spd{};
            if (DeviceIoControl(h.get(), IOCTL_STORAGE_QUERY_PROPERTY, &spq, sizeof(spq), &spd, sizeof(spd), &ret, nullptr)) {
                d.is_ssd = !spd.IncursSeekPenalty;
            }
            if (d.is_nvme) { d.is_ssd = true; d.media_type = "NVMe SSD"; }
            else if (d.bus_type == "USB") d.media_type = d.is_ssd ? "USB SSD" : "USB Storage";
            else if (d.bus_type == "Virtual") d.media_type = "Virtual Disk";
            else d.media_type = d.is_ssd ? "SATA SSD" : "HDD";

            /* Capacity via IOCTL_DISK_GET_LENGTH_INFO or geometry */
            GET_LENGTH_INFORMATION len_info{};
            if (DeviceIoControl(h.get(), IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &len_info, sizeof(len_info), &ret, nullptr)) {
                d.capacity_bytes = static_cast<uint64_t>(len_info.Length.QuadPart);
            } else {
                DISK_GEOMETRY_EX geo{};
                if (DeviceIoControl(h.get(), IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geo, sizeof(geo), &ret, nullptr)) {
                    d.capacity_bytes = static_cast<uint64_t>(geo.DiskSize.QuadPart);
                }
            }

            query_nvme_and_temp(h.get(), d);
            static_drives.push_back(std::move(d));
        }

        /* Map logical volumes to physical drives */
        wchar_t drives_str[512] = {};
        DWORD len = GetLogicalDriveStringsW(512, drives_str);
        for (const wchar_t* p = drives_str; p < drives_str + len && *p; p += wcslen(p) + 1) {
            if (GetDriveTypeW(p) != DRIVE_FIXED && GetDriveTypeW(p) != DRIVE_REMOVABLE) continue;
            wchar_t vol_path[16];
            swprintf_s(vol_path, L"\\\\.\\%c:", p[0]);
            win::ScopedHandle vh(CreateFileW(vol_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            if (!vh.valid()) continue;
            VOLUME_DISK_EXTENTS vde{};
            DWORD ret = 0;
            if (DeviceIoControl(vh.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &vde, sizeof(vde), &ret, nullptr) &&
                vde.NumberOfDiskExtents > 0) {
                uint32_t dnum = vde.Extents[0].DiskNumber;
                for (auto& d : static_drives) {
                    if (d.drive_index == dnum) {
                        d.volumes.push_back(win::wide_to_utf8(p));
                    }
                }
            }
        }
    }
};

StorageMonitor::StorageMonitor() : impl_(std::make_unique<Impl>()) {}

StorageMonitor::~StorageMonitor() {
    if (impl_ && impl_->pdh_query) PdhCloseQuery(impl_->pdh_query);
}

void StorageMonitor::initialize() {
    impl_->enumerate_drives();
    if (PdhOpenQueryW(nullptr, 0, &impl_->pdh_query) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Disk Read Bytes/sec", 0, &impl_->read_bps);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Disk Write Bytes/sec", 0, &impl_->write_bps);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Avg. Disk sec/Read", 0, &impl_->read_lat);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Avg. Disk sec/Write", 0, &impl_->write_lat);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Disk Reads/sec", 0, &impl_->read_iops);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Disk Writes/sec", 0, &impl_->write_iops);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\Current Disk Queue Length", 0, &impl_->queue_len);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\PhysicalDisk(*)\\% Disk Time", 0, &impl_->disk_time);
        PdhCollectQueryData(impl_->pdh_query);
        impl_->pdh_ok = true;
    }
}

void StorageMonitor::on_hardware_change() {
    impl_->enumerate_drives();
}

void StorageMonitor::poll(SensorEngine& engine, StorageSnapshot& out_storage) {
    out_storage.drives = impl_->static_drives;
    out_storage.volumes.clear();
    out_storage.total_read_mb_s = 0.0;
    out_storage.total_write_mb_s = 0.0;

    /* Refresh temperatures & SMART on each drive */
    for (auto& d : out_storage.drives) {
        win::ScopedHandle h(CreateFileW(win::utf8_to_wide(d.device_path).c_str(), 0,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        if (h.valid()) {
            impl_->query_nvme_and_temp(h.get(), d);
        }
    }

    /* Logical volumes */
    wchar_t drives_str[512] = {};
    DWORD len = GetLogicalDriveStringsW(512, drives_str);
    for (const wchar_t* p = drives_str; p < drives_str + len && *p; p += wcslen(p) + 1) {
        UINT dtype = GetDriveTypeW(p);
        if (dtype != DRIVE_FIXED && dtype != DRIVE_REMOVABLE) continue;
        ULARGE_INTEGER avail{}, total{}, free_b{};
        if (!GetDiskFreeSpaceExW(p, &avail, &total, &free_b) || total.QuadPart == 0) continue;
        wchar_t label[64] = {}, fs[32] = {};
        GetVolumeInformationW(p, label, 64, nullptr, nullptr, nullptr, fs, 32);
        VolumeInfo v;
        v.root_path = win::wide_to_utf8(p);
        v.label = win::wide_to_utf8(label);
        v.file_system = win::wide_to_utf8(fs);
        v.total_bytes = total.QuadPart;
        v.free_bytes = free_b.QuadPart;
        v.used_percent = 100.0 * static_cast<double>(total.QuadPart - free_b.QuadPart) / static_cast<double>(total.QuadPart);
        out_storage.volumes.push_back(std::move(v));
    }

    /* PDH PhysicalDisk live performance metrics */
    if (impl_->pdh_query && impl_->pdh_ok && PdhCollectQueryData(impl_->pdh_query) == ERROR_SUCCESS) {
        auto read_disk_array = [&](PDH_HCOUNTER c, auto apply_fn) {
            if (!c) return;
            DWORD sz = 0, cnt = 0;
            if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &cnt, nullptr) == PDH_MORE_DATA && sz > 0) {
                std::vector<BYTE> buf(sz);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
                if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &cnt, items) == ERROR_SUCCESS) {
                    for (DWORD i = 0; i < cnt; ++i) {
                        if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                        if (wcscmp(items[i].szName, L"_Total") == 0) continue;
                        unsigned int idx = 9999;
                        if (swscanf_s(items[i].szName, L"%u", &idx) == 1) {
                            for (auto& d : out_storage.drives) {
                                if (d.drive_index == idx) {
                                    apply_fn(d, std::max(0.0, items[i].FmtValue.doubleValue));
                                }
                            }
                        }
                    }
                }
            }
        };

        constexpr double kMB = 1024.0 * 1024.0;
        read_disk_array(impl_->read_bps, [&](StorageDriveTelemetry& d, double v) { d.read_mb_s = v / kMB; });
        read_disk_array(impl_->write_bps, [&](StorageDriveTelemetry& d, double v) { d.write_mb_s = v / kMB; });
        read_disk_array(impl_->read_lat, [&](StorageDriveTelemetry& d, double v) { d.read_latency_ms = v * 1000.0; });
        read_disk_array(impl_->write_lat, [&](StorageDriveTelemetry& d, double v) { d.write_latency_ms = v * 1000.0; });
        read_disk_array(impl_->read_iops, [&](StorageDriveTelemetry& d, double v) { d.read_iops = v; });
        read_disk_array(impl_->write_iops, [&](StorageDriveTelemetry& d, double v) { d.write_iops = v; });
        read_disk_array(impl_->queue_len, [&](StorageDriveTelemetry& d, double v) { d.queue_depth = v; });
        read_disk_array(impl_->disk_time, [&](StorageDriveTelemetry& d, double v) { d.active_percent = std::min(100.0, v); });
    }

    for (const auto& d : out_storage.drives) {
        out_storage.total_read_mb_s += d.read_mb_s;
        out_storage.total_write_mb_s += d.write_mb_s;
        std::string pfx = "disk." + std::to_string(d.drive_index);
        std::string hwid = "disk" + std::to_string(d.drive_index);
        engine.update_sensor(pfx + ".read", hwid, d.model, "Read Throughput",
            IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, d.read_mb_s, "PDH PhysicalDisk", IS_MEAS_MEASURED);
        engine.update_sensor(pfx + ".write", hwid, d.model, "Write Throughput",
            IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, d.write_mb_s, "PDH PhysicalDisk", IS_MEAS_MEASURED);
        engine.update_sensor(pfx + ".active", hwid, d.model, "Active Time",
            IS_CAT_STORAGE, IS_UNIT_PERCENT, d.active_percent, "PDH PhysicalDisk", IS_MEAS_MEASURED);
        engine.update_sensor(pfx + ".lat.read", hwid, d.model, "Read Latency",
            IS_CAT_STORAGE, IS_UNIT_MILLISECONDS, d.read_latency_ms, "PDH PhysicalDisk", IS_MEAS_MEASURED);
        if (d.temp_valid) {
            engine.update_sensor(pfx + ".temp", hwid, d.model, "Drive Temperature",
                IS_CAT_STORAGE, IS_UNIT_CELSIUS, d.temp_c, d.is_nvme ? "NVMe SMART" : "Storage API", IS_MEAS_MEASURED);
        }
        if (d.smart_valid) {
            engine.update_sensor(pfx + ".wear", hwid, d.model, "Endurance Used",
                IS_CAT_STORAGE, IS_UNIT_PERCENT, static_cast<double>(d.percentage_used), "NVMe Health Log", IS_MEAS_MEASURED);
            engine.update_sensor(pfx + ".tbw", hwid, d.model, "Total Host Writes",
                IS_CAT_STORAGE, IS_UNIT_GIGABYTES, d.total_host_writes_gb, "NVMe Health Log", IS_MEAS_MEASURED);
        }
    }
    engine.update_sensor("disk.total.read", "storage", "Storage Total", "Aggregate Read Speed",
        IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, out_storage.total_read_mb_s, "Calculated", IS_MEAS_CALCULATED);
    engine.update_sensor("disk.total.write", "storage", "Storage Total", "Aggregate Write Speed",
        IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, out_storage.total_write_mb_s, "Calculated", IS_MEAS_CALCULATED);
}

} // namespace ironsight
