#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <powrprof.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace ironsight {

namespace {

struct ProcessorPowerInfo {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

struct SysProcPerfInfo {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
};

using PfnNtQuerySystemInformation = NTSTATUS (NTAPI*)(ULONG, PVOID, ULONG, PULONG);

} // namespace

struct CpuMonitor::Impl {
    IsCpuIdentity identity{};
    PfnNtQuerySystemInformation pNtQSI = nullptr;
    std::vector<SysProcPerfInfo> prev_perf;
    bool has_prev_perf = false;

    PDH_HQUERY pdh_query = nullptr;
    PDH_HCOUNTER perf_pct_counter = nullptr;
    PDH_HCOUNTER freq_counter = nullptr;
    PDH_HCOUNTER thermal_counter = nullptr;
    bool pdh_primed = false;
    bool has_thermal_counter = false;

    std::vector<uint8_t> core_eff_class;
    std::vector<uint32_t> core_physical_idx;
    std::vector<uint32_t> core_numa;
};

CpuMonitor::CpuMonitor() : impl_(std::make_unique<Impl>()) {}

CpuMonitor::~CpuMonitor() {
    if (impl_ && impl_->pdh_query) {
        PdhCloseQuery(impl_->pdh_query);
        impl_->pdh_query = nullptr;
    }
}

void CpuMonitor::initialize(const IsSmbiosInfo& smbios) {
    is_query_cpu_identity(&impl_->identity);
    if (smbios.valid && smbios.cpu_socket[0] != '\0') {
        std::snprintf(impl_->identity.socket_name, sizeof(impl_->identity.socket_name), "%s", smbios.cpu_socket);
    }
    if (impl_->identity.max_mhz == 0 && smbios.cpu_max_mhz > 0) {
        impl_->identity.max_mhz = smbios.cpu_max_mhz;
    }
    if (impl_->identity.base_mhz == 0 && smbios.cpu_current_mhz > 0) {
        impl_->identity.base_mhz = smbios.cpu_current_mhz;
    }

    HMODULE hNt = GetModuleHandleW(L"ntdll.dll");
    if (hNt) {
        impl_->pNtQSI = reinterpret_cast<PfnNtQuerySystemInformation>(
            GetProcAddress(hNt, "NtQuerySystemInformation"));
    }

    uint32_t nlog = std::max<uint32_t>(1u, impl_->identity.logical_processors);
    impl_->core_eff_class.assign(nlog, 0);
    impl_->core_physical_idx.resize(nlog);
    impl_->core_numa.assign(nlog, 0);
    for (uint32_t i = 0; i < nlog; ++i) impl_->core_physical_idx[i] = i;

    /* Map logical processors to physical cores & efficiency class */
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len > 0) {
        std::vector<BYTE> buf(len);
        if (GetLogicalProcessorInformationEx(RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &len)) {
            DWORD off = 0;
            uint32_t pcore = 0;
            while (off < len) {
                auto* info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
                if (info->Relationship == RelationProcessorCore) {
                    for (WORD g = 0; g < info->Processor.GroupCount; ++g) {
                        KAFFINITY mask = info->Processor.GroupMask[g].Mask;
                        for (uint32_t bit = 0; bit < 64 && mask; ++bit) {
                            if (mask & (KAFFINITY(1) << bit)) {
                                uint32_t lidx = static_cast<uint32_t>(info->Processor.GroupMask[g].Group) * 64u + bit;
                                if (lidx < nlog) {
                                    impl_->core_physical_idx[lidx] = pcore;
                                    impl_->core_eff_class[lidx] = info->Processor.EfficiencyClass;
                                }
                            }
                        }
                    }
                    pcore++;
                }
                off += info->Size;
            }
        }
    }

    /* Setup PDH query for Turbo Boost (% Processor Performance), Frequency, and ACPI Thermal Zone */
    if (PdhOpenQueryW(nullptr, 0, &impl_->pdh_query) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &impl_->perf_pct_counter);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\Processor Information(_Total)\\Processor Frequency", 0, &impl_->freq_counter);
        if (PdhAddEnglishCounterW(impl_->pdh_query, L"\\Thermal Zone Information(*)\\Temperature", 0, &impl_->thermal_counter) == ERROR_SUCCESS) {
            impl_->has_thermal_counter = true;
        }
        PdhCollectQueryData(impl_->pdh_query);
        impl_->pdh_primed = true;
    }
}

void CpuMonitor::poll(SensorEngine& engine, CpuSnapshot& out_state) {
    out_state.identity = impl_->identity;
    const uint32_t nlog = std::max<uint32_t>(1u, impl_->identity.logical_processors);
    out_state.cores.resize(nlog);

    /* 1. Per-core utilization via NtQuerySystemInformation(SystemProcessorPerformanceInformation = 8) */
    if (impl_->pNtQSI) {
        std::vector<SysProcPerfInfo> cur(nlog);
        ULONG ret_len = 0;
        NTSTATUS st = impl_->pNtQSI(8, cur.data(), static_cast<ULONG>(cur.size() * sizeof(SysProcPerfInfo)), &ret_len);
        if (st >= 0 && ret_len >= sizeof(SysProcPerfInfo)) {
            uint32_t count = std::min<uint32_t>(nlog, ret_len / static_cast<ULONG>(sizeof(SysProcPerfInfo)));
            if (impl_->has_prev_perf && impl_->prev_perf.size() >= count) {
                double tot_load = 0.0, tot_kern = 0.0, tot_user = 0.0;
                for (uint32_t i = 0; i < count; ++i) {
                    int64_t d_idle = cur[i].IdleTime.QuadPart - impl_->prev_perf[i].IdleTime.QuadPart;
                    int64_t d_kern = cur[i].KernelTime.QuadPart - impl_->prev_perf[i].KernelTime.QuadPart;
                    int64_t d_user = cur[i].UserTime.QuadPart - impl_->prev_perf[i].UserTime.QuadPart;
                    int64_t total = d_kern + d_user; /* KernelTime includes IdleTime on Windows */
                    double load = 0.0, kern = 0.0, user = 0.0;
                    if (total > 0) {
                        int64_t busy = total - d_idle;
                        if (busy < 0) busy = 0;
                        load = std::clamp(100.0 * static_cast<double>(busy) / static_cast<double>(total), 0.0, 100.0);
                        int64_t pure_kern = d_kern - d_idle;
                        if (pure_kern < 0) pure_kern = 0;
                        kern = std::clamp(100.0 * static_cast<double>(pure_kern) / static_cast<double>(total), 0.0, 100.0);
                        user = std::clamp(100.0 * static_cast<double>(d_user) / static_cast<double>(total), 0.0, 100.0);
                    }
                    auto& c = out_state.cores[i];
                    c.logical_index = i;
                    c.core_index = (i < impl_->core_physical_idx.size()) ? impl_->core_physical_idx[i] : i;
                    c.efficiency_class = (i < impl_->core_eff_class.size()) ? impl_->core_eff_class[i] : 0;
                    c.load_percent = load;
                    c.kernel_percent = kern;
                    c.user_percent = user;
                    tot_load += load;
                    tot_kern += kern;
                    tot_user += user;
                }
                out_state.package_load_percent = tot_load / static_cast<double>(count);
                out_state.package_kernel_percent = tot_kern / static_cast<double>(count);
                out_state.package_user_percent = tot_user / static_cast<double>(count);
            }
            impl_->prev_perf = std::move(cur);
            impl_->has_prev_perf = true;
        }
    }

    /* 2. Per-core frequencies via CallNtPowerInformation(ProcessorInformation) */
    std::vector<ProcessorPowerInfo> ppi(nlog);
    double sum_cur_mhz = 0.0, max_mhz_obs = 0.0;
    double nominal_mhz = static_cast<double>(impl_->identity.base_mhz);
    if (CallNtPowerInformation(ProcessorInformation, nullptr, 0,
            ppi.data(), static_cast<ULONG>(ppi.size() * sizeof(ProcessorPowerInfo))) == 0) {
        for (uint32_t i = 0; i < nlog; ++i) {
            out_state.cores[i].current_mhz = static_cast<double>(ppi[i].CurrentMhz);
            out_state.cores[i].max_mhz = static_cast<double>(ppi[i].MaxMhz);
            if (nominal_mhz <= 0.0) nominal_mhz = static_cast<double>(ppi[i].MaxMhz);
            sum_cur_mhz += out_state.cores[i].current_mhz;
            if (out_state.cores[i].current_mhz > max_mhz_obs) max_mhz_obs = out_state.cores[i].current_mhz;
            if (ppi[i].MhzLimit > 0 && ppi[i].MhzLimit < ppi[i].MaxMhz) {
                out_state.power_throttling = true;
            }
        }
        out_state.avg_clock_mhz = sum_cur_mhz / static_cast<double>(nlog);
        out_state.max_active_mhz = max_mhz_obs;
    }

    /* 3. PDH Turbo Boost (% Processor Performance) & ACPI Thermal Zones */
    if (impl_->pdh_query && impl_->pdh_primed) {
        if (PdhCollectQueryData(impl_->pdh_query) == ERROR_SUCCESS) {
            PDH_FMT_COUNTERVALUE cv{};
            double base_freq = nominal_mhz;
            if (impl_->freq_counter && PdhGetFormattedCounterValue(impl_->freq_counter, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS && cv.doubleValue > 100.0) {
                base_freq = cv.doubleValue;
            }
            if (impl_->perf_pct_counter && PdhGetFormattedCounterValue(impl_->perf_pct_counter, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS && cv.doubleValue > 1.0) {
                double boost_mhz = base_freq * (cv.doubleValue / 100.0);
                out_state.effective_clock_mhz = boost_mhz;
                if (boost_mhz > out_state.max_active_mhz) out_state.max_active_mhz = boost_mhz;
                for (auto& c : out_state.cores) {
                    c.effective_mhz = boost_mhz * (0.25 + 0.75 * (c.load_percent / 100.0));
                }
            } else {
                out_state.effective_clock_mhz = out_state.avg_clock_mhz;
            }

            /* ACPI Thermal Zone (Kelvin -> Celsius) */
            if (impl_->has_thermal_counter && impl_->thermal_counter) {
                DWORD buf_sz = 0, item_cnt = 0;
                if (PdhGetFormattedCounterArrayW(impl_->thermal_counter, PDH_FMT_DOUBLE, &buf_sz, &item_cnt, nullptr) == PDH_MORE_DATA && buf_sz > 0) {
                    std::vector<BYTE> abuf(buf_sz);
                    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(abuf.data());
                    if (PdhGetFormattedCounterArrayW(impl_->thermal_counter, PDH_FMT_DOUBLE, &buf_sz, &item_cnt, items) == ERROR_SUCCESS) {
                        double max_t = -100.0;
                        for (DWORD k = 0; k < item_cnt; ++k) {
                            if (items[k].FmtValue.CStatus == ERROR_SUCCESS) {
                                double raw = items[k].FmtValue.doubleValue;
                                double tc = (raw > 200.0) ? (raw - 273.15) : raw;
                                if (tc > 5.0 && tc < 125.0 && tc > max_t) {
                                    max_t = tc;
                                }
                            }
                        }
                        if (max_t > 5.0) {
                            out_state.package_temp_c = max_t;
                            out_state.package_temp_valid = true;
                            out_state.temp_source = "ACPI Thermal Zone (PDH)";
                            if (max_t >= 95.0) out_state.thermal_throttling = true;
                        }
                    }
                }
            }
        }
    }

    /* 4. OS Process/Thread/Handle counts & Uptime */
    PERFORMANCE_INFORMATION pi{};
    pi.cb = sizeof(pi);
    if (GetPerformanceInfo(&pi, sizeof(pi))) {
        out_state.process_count = pi.ProcessCount;
        out_state.thread_count = pi.ThreadCount;
        out_state.handle_count = pi.HandleCount;
    }
    out_state.uptime_seconds = GetTickCount64() / 1000ULL;

    /* 5. Publish real sensors into SensorEngine */
    const std::string hw = impl_->identity.brand[0] ? impl_->identity.brand : "Processor";
    engine.update_sensor("cpu.load.total", "cpu0", hw, "Total CPU Utilization",
        IS_CAT_CPU, IS_UNIT_PERCENT, out_state.package_load_percent, "NtQuerySystemInformation", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.load.kernel", "cpu0", hw, "Kernel Time",
        IS_CAT_CPU, IS_UNIT_PERCENT, out_state.package_kernel_percent, "NtQuerySystemInformation", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.load.user", "cpu0", hw, "User Time",
        IS_CAT_CPU, IS_UNIT_PERCENT, out_state.package_user_percent, "NtQuerySystemInformation", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.clock.effective", "cpu0", hw, "Effective Boost Clock",
        IS_CAT_CPU, IS_UNIT_MHZ, out_state.effective_clock_mhz, "PDH Processor Performance", IS_MEAS_CALCULATED);
    engine.update_sensor("cpu.clock.average", "cpu0", hw, "Average Core Clock",
        IS_CAT_CPU, IS_UNIT_MHZ, out_state.avg_clock_mhz, "CallNtPowerInformation", IS_MEAS_MEASURED);

    if (out_state.package_temp_valid) {
        engine.update_sensor("cpu.temp.package", "cpu0", hw, "Package / ACPI Thermal Zone",
            IS_CAT_CPU, IS_UNIT_CELSIUS, out_state.package_temp_c, out_state.temp_source, IS_MEAS_MEASURED);
    } else {
        engine.register_unavailable_sensor("cpu.temp.package", "cpu0", hw, "CPU Die Temperature (MSR/SMU)",
            IS_CAT_CPU, IS_UNIT_CELSIUS, "Kernel MSR / SMU", IS_MEAS_PRIVILEGED_REQ,
            "Requires signed kernel driver for direct MSR/SMU die thermal readout");
    }

    engine.register_unavailable_sensor("cpu.power.package", "cpu0", hw, "CPU Package Power (RAPL/SMU)",
        IS_CAT_CPU, IS_UNIT_WATT, "Kernel RAPL / SMU", IS_MEAS_PRIVILEGED_REQ,
        "Requires signed kernel driver for RAPL/SMU MSR readout");

    /* Per-core load sensors */
    for (uint32_t i = 0; i < std::min<uint32_t>(nlog, 64u); ++i) {
        char id_buf[48], name_buf[48];
        std::snprintf(id_buf, sizeof(id_buf), "cpu.core.%u.load", i);
        std::snprintf(name_buf, sizeof(name_buf), "Thread #%u Utilization", i);
        engine.update_sensor(id_buf, "cpu0", hw, name_buf,
            IS_CAT_CPU, IS_UNIT_PERCENT, out_state.cores[i].load_percent, "NtQuerySystemInformation", IS_MEAS_MEASURED);
    }

    engine.update_sensor("sys.processes", "system", "System", "Active Processes",
        IS_CAT_SYSTEM, IS_UNIT_COUNT, static_cast<double>(out_state.process_count), "GetPerformanceInfo", IS_MEAS_MEASURED);
    engine.update_sensor("sys.threads", "system", "System", "Active Threads",
        IS_CAT_SYSTEM, IS_UNIT_COUNT, static_cast<double>(out_state.thread_count), "GetPerformanceInfo", IS_MEAS_MEASURED);
    engine.update_sensor("sys.handles", "system", "System", "Open Handles",
        IS_CAT_SYSTEM, IS_UNIT_COUNT, static_cast<double>(out_state.handle_count), "GetPerformanceInfo", IS_MEAS_MEASURED);
    engine.update_sensor("sys.uptime", "system", "System", "System Uptime",
        IS_CAT_SYSTEM, IS_UNIT_SECONDS, static_cast<double>(out_state.uptime_seconds), "GetTickCount64", IS_MEAS_MEASURED);
}

} // namespace ironsight
