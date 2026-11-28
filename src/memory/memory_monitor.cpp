#include "hardware/providers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <pdh.h>

#include <algorithm>
#include <vector>

namespace ironsight {

struct MemoryMonitor::Impl {
    std::vector<IsDimmInfo> dimms;
    bool ecc = false;
    double theoretical_bw_gb_s = 0.0;
    uint32_t channels = 1;

    PDH_HQUERY pdh_query = nullptr;
    PDH_HCOUNTER standby_counter = nullptr;
    PDH_HCOUNTER modified_counter = nullptr;
    PDH_HCOUNTER faults_counter = nullptr;
    bool pdh_ok = false;
};

MemoryMonitor::MemoryMonitor() : impl_(std::make_unique<Impl>()) {}

MemoryMonitor::~MemoryMonitor() {
    if (impl_ && impl_->pdh_query) {
        PdhCloseQuery(impl_->pdh_query);
        impl_->pdh_query = nullptr;
    }
}

void MemoryMonitor::initialize(const IsSmbiosInfo& smbios) {
    impl_->dimms.clear();
    uint32_t pop = 0;
    uint32_t max_mts = 0;
    bool any_ecc = false;
    for (uint32_t i = 0; i < smbios.dimm_slot_count; ++i) {
        impl_->dimms.push_back(smbios.dimms[i]);
        if (smbios.dimms[i].populated) {
            pop++;
            if (smbios.dimms[i].configured_speed_mts > max_mts) {
                max_mts = smbios.dimms[i].configured_speed_mts;
            }
            if (smbios.dimms[i].is_ecc) any_ecc = true;
        }
    }
    impl_->ecc = any_ecc;
    impl_->channels = (pop >= 4) ? 2u : ((pop >= 2) ? 2u : 1u);
    if (max_mts > 0) {
        /* 8 bytes per 64-bit channel * MT/s / 1000 = GB/s */
        impl_->theoretical_bw_gb_s = (static_cast<double>(max_mts) * 8.0 * static_cast<double>(impl_->channels)) / 1000.0;
    }

    if (PdhOpenQueryW(nullptr, 0, &impl_->pdh_query) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\Memory\\Standby Cache Normal Priority Bytes", 0, &impl_->standby_counter);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\Memory\\Modified Page List Bytes", 0, &impl_->modified_counter);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\Memory\\Page Faults/sec", 0, &impl_->faults_counter);
        PdhCollectQueryData(impl_->pdh_query);
        impl_->pdh_ok = true;
    }
}

void MemoryMonitor::poll(SensorEngine& engine, MemorySnapshot& out_mem) {
    out_mem.dimms = impl_->dimms;
    out_mem.ecc_enabled = impl_->ecc;
    out_mem.theoretical_bandwidth_gb_s = impl_->theoretical_bw_gb_s;
    out_mem.active_channels_est = impl_->channels;

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        out_mem.total_physical_bytes = ms.ullTotalPhys;
        out_mem.available_physical_bytes = ms.ullAvailPhys;
        out_mem.used_physical_bytes = ms.ullTotalPhys - ms.ullAvailPhys;
        out_mem.pagefile_total_bytes = ms.ullTotalPageFile;
        out_mem.pagefile_used_bytes = ms.ullTotalPageFile - ms.ullAvailPageFile;
        out_mem.virtual_total_bytes = ms.ullTotalVirtual;
        out_mem.virtual_used_bytes = ms.ullTotalVirtual - ms.ullAvailVirtual;
        if (ms.ullTotalPhys > 0) {
            out_mem.load_percent = 100.0 * static_cast<double>(out_mem.used_physical_bytes) / static_cast<double>(ms.ullTotalPhys);
        }
    }

    PERFORMANCE_INFORMATION pi{};
    pi.cb = sizeof(pi);
    if (GetPerformanceInfo(&pi, sizeof(pi))) {
        uint64_t ps = pi.PageSize;
        out_mem.commit_total_bytes = pi.CommitTotal * ps;
        out_mem.commit_limit_bytes = pi.CommitLimit * ps;
        out_mem.commit_peak_bytes = pi.CommitPeak * ps;
        out_mem.system_cache_bytes = pi.SystemCache * ps;
        out_mem.kernel_paged_bytes = pi.KernelPaged * ps;
        out_mem.kernel_nonpaged_bytes = pi.KernelNonpaged * ps;
        if (out_mem.commit_limit_bytes > 0) {
            out_mem.commit_percent = 100.0 * static_cast<double>(out_mem.commit_total_bytes) / static_cast<double>(out_mem.commit_limit_bytes);
        }
    }

    if (impl_->pdh_query && impl_->pdh_ok && PdhCollectQueryData(impl_->pdh_query) == ERROR_SUCCESS) {
        PDH_FMT_COUNTERVALUE cv{};
        if (impl_->standby_counter && PdhGetFormattedCounterValue(impl_->standby_counter, PDH_FMT_LARGE, nullptr, &cv) == ERROR_SUCCESS) {
            out_mem.standby_bytes = static_cast<uint64_t>(std::max<LONGLONG>(0, cv.largeValue));
        }
        if (impl_->modified_counter && PdhGetFormattedCounterValue(impl_->modified_counter, PDH_FMT_LARGE, nullptr, &cv) == ERROR_SUCCESS) {
            out_mem.modified_bytes = static_cast<uint64_t>(std::max<LONGLONG>(0, cv.largeValue));
        }
        if (impl_->faults_counter && PdhGetFormattedCounterValue(impl_->faults_counter, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS) {
            out_mem.page_faults_per_sec = std::max(0.0, cv.doubleValue);
        }
    }

    /* Composite memory pressure score (0-100) combining physical load & commit ratio */
    out_mem.memory_pressure_score = std::clamp(0.65 * out_mem.load_percent + 0.35 * out_mem.commit_percent, 0.0, 100.0);

    constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
    engine.update_sensor("mem.physical.load", "ram0", "System Memory", "Physical Memory Load",
        IS_CAT_MEMORY, IS_UNIT_PERCENT, out_mem.load_percent, "GlobalMemoryStatusEx", IS_MEAS_MEASURED);
    engine.update_sensor("mem.physical.used", "ram0", "System Memory", "Physical Memory Used",
        IS_CAT_MEMORY, IS_UNIT_GIGABYTES, static_cast<double>(out_mem.used_physical_bytes) / kGB, "GlobalMemoryStatusEx", IS_MEAS_MEASURED);
    engine.update_sensor("mem.physical.avail", "ram0", "System Memory", "Physical Memory Available",
        IS_CAT_MEMORY, IS_UNIT_GIGABYTES, static_cast<double>(out_mem.available_physical_bytes) / kGB, "GlobalMemoryStatusEx", IS_MEAS_MEASURED);
    engine.update_sensor("mem.commit.used", "ram0", "System Memory", "Committed Memory",
        IS_CAT_MEMORY, IS_UNIT_GIGABYTES, static_cast<double>(out_mem.commit_total_bytes) / kGB, "GetPerformanceInfo", IS_MEAS_MEASURED);
    engine.update_sensor("mem.commit.pct", "ram0", "System Memory", "Commit Charge",
        IS_CAT_MEMORY, IS_UNIT_PERCENT, out_mem.commit_percent, "GetPerformanceInfo", IS_MEAS_CALCULATED);
    engine.update_sensor("mem.cache.standby", "ram0", "System Memory", "Standby Cache",
        IS_CAT_MEMORY, IS_UNIT_GIGABYTES, static_cast<double>(out_mem.standby_bytes) / kGB, "PDH Memory", IS_MEAS_MEASURED);
    engine.update_sensor("mem.pressure", "ram0", "System Memory", "Memory Pressure Index",
        IS_CAT_MEMORY, IS_UNIT_PERCENT, out_mem.memory_pressure_score, "Calculated", IS_MEAS_CALCULATED);
}

} // namespace ironsight
