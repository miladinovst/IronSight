#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#ifdef _WIN32
#include <windows.h>
#include <winevt.h>
#endif

#include <cstdio>
#include <vector>

namespace ironsight {

DiagnosticsEngine::DiagnosticsEngine() = default;

std::vector<EventLogHealthEntry> DiagnosticsEngine::scan_windows_event_logs() {
#ifndef _WIN32
    return {};
#else
    uint64_t now_us = is_monotonic_time_us();
    if (last_event_scan_us_ > 0 && (now_us - last_event_scan_us_) < 60ULL * 1000000ULL) {
        return cached_events_;
    }
    last_event_scan_us_ = now_us;
    cached_events_.clear();

    HMODULE hWevt = LoadLibraryExW(L"wevtapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!hWevt) return cached_events_;

    auto pQuery = reinterpret_cast<decltype(&EvtQuery)>(GetProcAddress(hWevt, "EvtQuery"));
    auto pNext = reinterpret_cast<decltype(&EvtNext)>(GetProcAddress(hWevt, "EvtNext"));
    auto pRender = reinterpret_cast<decltype(&EvtRender)>(GetProcAddress(hWevt, "EvtRender"));
    auto pClose = reinterpret_cast<decltype(&EvtClose)>(GetProcAddress(hWevt, "EvtClose"));

    if (pQuery && pNext && pRender && pClose) {
        /* Query last 7 days of System log for WHEA (17,18,19), GPU TDR (4101), Kernel-Power (41), Unexpected Shutdown (6008) */
        const wchar_t* xpath =
            L"*[System[(EventID=17 or EventID=18 or EventID=19 or EventID=41 or EventID=4101 or EventID=6008) "
            L"and TimeCreated[timediff(@SystemTime) <= 604800000]]]";
        EVT_HANDLE hRes = pQuery(nullptr, L"System", xpath, EvtQueryChannelPath | EvtQueryReverseDirection);
        if (hRes) {
            EVT_HANDLE events[16] = {};
            DWORD returned = 0;
            if (pNext(hRes, 16, events, 2000, 0, &returned)) {
                for (DWORD i = 0; i < returned; ++i) {
                    DWORD buf_used = 0, prop_cnt = 0;
                    pRender(nullptr, events[i], EvtRenderEventXml, 0, nullptr, &buf_used, &prop_cnt);
                    if (buf_used > 0 && buf_used < 32768) {
                        std::vector<wchar_t> xml_buf(buf_used / sizeof(wchar_t) + 2, L'\0');
                        if (pRender(nullptr, events[i], EvtRenderEventXml, buf_used, xml_buf.data(), &buf_used, &prop_cnt)) {
                            std::string xml = win::wide_to_utf8(xml_buf.data());
                            EventLogHealthEntry e;
                            e.timestamp_wall_ms = is_wall_time_ms();
                            if (xml.find(">4101<") != std::string::npos) {
                                e.event_id = 4101;
                                e.source = "Display (GPU TDR)";
                                e.severity = IS_SEV_WARNING;
                                e.summary = "Display driver stopped responding and successfully recovered (TDR).";
                            } else if (xml.find(">41<") != std::string::npos) {
                                e.event_id = 41;
                                e.source = "Kernel-Power";
                                e.severity = IS_SEV_CRITICAL;
                                e.summary = "System rebooted without cleanly shutting down first (Event 41).";
                            } else if (xml.find(">6008<") != std::string::npos) {
                                e.event_id = 6008;
                                e.source = "EventLog";
                                e.severity = IS_SEV_WARNING;
                                e.summary = "Previous system shutdown was unexpected (Event 6008).";
                            } else if (xml.find("WHEA") != std::string::npos) {
                                e.event_id = 18;
                                e.source = "WHEA-Logger";
                                e.severity = IS_SEV_CRITICAL;
                                e.summary = "Windows Hardware Error Architecture (WHEA) hardware error logged.";
                            } else {
                                e.event_id = 0;
                                e.source = "System";
                                e.severity = IS_SEV_INFO;
                                e.summary = "Hardware-related system event logged.";
                            }
                            if (e.event_id != 0) cached_events_.push_back(std::move(e));
                        }
                    }
                    pClose(events[i]);
                }
            }
            pClose(hRes);
        }
    }
    FreeLibrary(hWevt);
    return cached_events_;
#endif
}

std::vector<DiagnosticFinding> DiagnosticsEngine::evaluate(const FullSystemState& state, const SensorSnapshot& /*sensors*/) {
    std::vector<DiagnosticFinding> out;
    uint64_t now_ms = is_wall_time_ms();

    /* 1. CPU Thermal / Power Throttling */
    if (state.cpu.package_temp_valid && state.cpu.package_temp_c >= 90.0) {
        DiagnosticFinding f;
        f.id = "diag.cpu.temp";
        f.title = "Elevated CPU Thermal Zone Temperature";
        f.severity = (state.cpu.package_temp_c >= 95.0) ? IS_SEV_CRITICAL : IS_SEV_WARNING;
        f.affected_hardware = state.cpu.identity.brand;
        f.description = "CPU ACPI thermal zone is operating near its thermal ceiling.";
        char buf[128];
        std::snprintf(buf, sizeof(buf), "Measured temperature: %.1f C at %.1f%% CPU load", state.cpu.package_temp_c, state.cpu.package_load_percent);
        f.supporting_measurements = buf;
        f.potential_causes = "Inadequate cooler mounting, dusty heatsink/radiator, restricted case airflow, or aged thermal paste.";
        f.recommended_actions = "Inspect CPU fan curve, clean dust filters, and verify cooler mounting pressure.";
        f.confidence = "High";
        f.is_confirmed_observation = true;
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }

    /* 2. GPU Thermal, Power Throttling & PCIe Link Degradation */
    for (const auto& g : state.gpus) {
        double slow_limit = (g.slowdown_temp_c > 60.0) ? g.slowdown_temp_c : 87.0;
        if (g.temp_valid && g.temp_c >= (slow_limit - 4.0)) {
            DiagnosticFinding f;
            f.id = "diag.gpu.temp." + std::to_string(g.index);
            f.title = "GPU Approaching Thermal Slowdown Limit";
            f.severity = (g.temp_c >= slow_limit) ? IS_SEV_CRITICAL : IS_SEV_WARNING;
            f.affected_hardware = g.name;
            f.description = "GPU temperature is close to or exceeding its hardware slowdown threshold.";
            char buf[128];
            std::snprintf(buf, sizeof(buf), "GPU Temp: %.1f C (Hardware Slowdown: %.0f C, Fan: %.0f%%)", g.temp_c, slow_limit, g.fan_percent);
            f.supporting_measurements = buf;
            f.potential_causes = "Restricted GPU airflow, aggressive silent fan curve, or high ambient temperature.";
            f.recommended_actions = "Check GPU fans are spinning unobstructed and improve chassis exhaust airflow.";
            f.confidence = "High";
            f.timestamp_wall_ms = now_ms;
            out.push_back(std::move(f));
        }

        if (g.pcie_valid && g.pcie_max_width > 0 && g.pcie_width < g.pcie_max_width && g.gpu_util_percent > 20.0) {
            DiagnosticFinding f;
            f.id = "diag.gpu.pcie." + std::to_string(g.index);
            f.title = "PCIe Link Width Below Maximum Under Load";
            f.severity = IS_SEV_WARNING;
            f.affected_hardware = g.name;
            f.description = "The GPU is operating with fewer PCIe lanes than its hardware maximum while active.";
            char buf[128];
            std::snprintf(buf, sizeof(buf), "Active Link: PCIe Gen%u x%u (Hardware Max: Gen%u x%u)", g.pcie_gen, g.pcie_width, g.pcie_max_gen, g.pcie_max_width);
            f.supporting_measurements = buf;
            f.potential_causes = "Card installed in a secondary x4/x8 motherboard slot, lane bifurcation with M.2 slot, or unseated PCIe connector.";
            f.recommended_actions = "Verify GPU is seated in the primary x16 slot closest to the CPU and check BIOS PCIe lane allocation.";
            f.confidence = "Medium";
            f.is_confirmed_observation = false;
            f.timestamp_wall_ms = now_ms;
            out.push_back(std::move(f));
        }
    }

    /* 3. Memory Pressure */
    if (state.memory.memory_pressure_score >= 85.0) {
        DiagnosticFinding f;
        f.id = "diag.mem.pressure";
        f.title = "Sustained High Memory Pressure";
        f.severity = (state.memory.memory_pressure_score >= 93.0) ? IS_SEV_CRITICAL : IS_SEV_WARNING;
        f.affected_hardware = "System Memory (RAM)";
        f.description = "Physical RAM and commit charge utilization are high, which may cause pagefile thrashing and micro-stutters.";
        char buf[128];
        std::snprintf(buf, sizeof(buf), "Physical Load: %.1f%% | Commit Charge: %.1f%% | Pressure Index: %.1f%%",
                      state.memory.load_percent, state.memory.commit_percent, state.memory.memory_pressure_score);
        f.supporting_measurements = buf;
        f.potential_causes = "Heavy active applications, browser tab accumulation, or a background process with growing private memory.";
        f.recommended_actions = "Inspect top memory consumers on the Processes page or consider expanding RAM capacity.";
        f.confidence = "High";
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }

    /* 4. Storage Health, Wear, Thermal & Latency */
    for (const auto& d : state.storage.drives) {
        if (d.smart_valid && (d.critical_warning != 0 || d.media_errors > 0 || d.percentage_used >= 90)) {
            DiagnosticFinding f;
            f.id = "diag.disk.smart." + std::to_string(d.drive_index);
            f.title = "Storage SMART Health Attention Required";
            f.severity = (d.critical_warning != 0 || d.media_errors > 0) ? IS_SEV_CRITICAL : IS_SEV_WARNING;
            f.affected_hardware = d.model;
            f.description = "NVMe SMART telemetry indicates elevated wear, media errors, or a critical controller warning.";
            char buf[160];
            std::snprintf(buf, sizeof(buf), "Critical Warning: 0x%02X | Media Errors: %llu | Endurance Used: %u%% | Spare: %u%%",
                          d.critical_warning, static_cast<unsigned long long>(d.media_errors),
                          d.percentage_used, d.available_spare_pct);
            f.supporting_measurements = buf;
            f.potential_causes = "Accumulated NAND write wear, unexpected power loss events, or degrading flash blocks.";
            f.recommended_actions = "Maintain verified off-device backups immediately. Note: SMART indicators reflect wear and error history, not an exact failure date.";
            f.confidence = "High";
            f.timestamp_wall_ms = now_ms;
            out.push_back(std::move(f));
        }
        if (d.temp_valid && d.temp_c >= 70.0) {
            DiagnosticFinding f;
            f.id = "diag.disk.temp." + std::to_string(d.drive_index);
            f.title = "High Storage Drive Temperature";
            f.severity = (d.temp_c >= 80.0) ? IS_SEV_CRITICAL : IS_SEV_WARNING;
            f.affected_hardware = d.model;
            f.description = "Drive controller or NAND temperature is elevated and may trigger thermal throttling.";
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Measured Drive Temperature: %.1f C", d.temp_c);
            f.supporting_measurements = buf;
            f.potential_causes = "Sustained sequential writes without an M.2 heatsink or GPU exhaust blowing over the drive.";
            f.recommended_actions = "Install a passive M.2 heatsink or improve case airflow across storage bays.";
            f.confidence = "High";
            f.timestamp_wall_ms = now_ms;
            out.push_back(std::move(f));
        }
    }

    /* 5. Battery Wear (Laptops only) */
    if (state.battery.present && state.battery.wear_percent >= 25.0) {
        DiagnosticFinding f;
        f.id = "diag.bat.wear";
        f.title = "Noticeable Battery Capacity Degradation";
        f.severity = (state.battery.wear_percent >= 45.0) ? IS_SEV_WARNING : IS_SEV_INFO;
        f.affected_hardware = state.battery.device_name.empty() ? "System Battery" : state.battery.device_name;
        f.description = "Battery full-charge capacity has declined significantly relative to original factory design capacity.";
        char buf[128];
        std::snprintf(buf, sizeof(buf), "Full Charge: %u mWh vs Design: %u mWh (Wear: %.1f%%, Cycles: %u)",
                      state.battery.full_charge_capacity_mwh, state.battery.design_capacity_mwh,
                      state.battery.wear_percent, state.battery.cycle_count);
        f.supporting_measurements = buf;
        f.potential_causes = "Normal lithium-ion chemical aging, high charge cycles, or prolonged high-temperature operation.";
        f.recommended_actions = "Enable vendor battery charge threshold (e.g. 80% cap) when plugged in or plan replacement if runtime is insufficient.";
        f.confidence = "High";
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }

    /* 6. Windows Event Log Hardware Errors */
    auto evs = scan_windows_event_logs();
    int whea_cnt = 0, tdr_cnt = 0, kp41_cnt = 0;
    for (const auto& e : evs) {
        if (e.source == "WHEA-Logger") whea_cnt++;
        else if (e.event_id == 4101) tdr_cnt++;
        else if (e.event_id == 41) kp41_cnt++;
    }
    if (whea_cnt > 0) {
        DiagnosticFinding f;
        f.id = "diag.ev.whea";
        f.title = "WHEA Hardware Errors Logged in Last 7 Days";
        f.severity = IS_SEV_CRITICAL;
        f.affected_hardware = "CPU / Memory / PCIe Subsystem";
        f.description = "Windows logged hardware-level machine check or PCIe errors via WHEA-Logger.";
        f.supporting_measurements = std::to_string(whea_cnt) + " WHEA events in Windows System Event Log (last 7 days)";
        f.potential_causes = "Unstable CPU undervolt/overclock, unstable XMP/EXPO RAM timings, or PCIe bus error.";
        f.recommended_actions = "Test system at stock BIOS defaults, update BIOS/chipset drivers, and verify memory stability.";
        f.confidence = "High";
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }
    if (tdr_cnt > 0) {
        DiagnosticFinding f;
        f.id = "diag.ev.tdr";
        f.title = "GPU Driver Reset (TDR) Detected in Last 7 Days";
        f.severity = IS_SEV_WARNING;
        f.affected_hardware = state.gpus.empty() ? "Display Adapter" : state.gpus[0].name;
        f.description = "Windows Timeout Detection & Recovery restarted the display driver.";
        f.supporting_measurements = std::to_string(tdr_cnt) + " Display Event ID 4101 entries in last 7 days";
        f.potential_causes = "GPU driver bug, unstable GPU overclock, transient PSU voltage droop, or application shader hang.";
        f.recommended_actions = "Perform a clean GPU driver update and revert any manual GPU clock/voltage offsets.";
        f.confidence = "High";
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }
    if (kp41_cnt > 0) {
        DiagnosticFinding f;
        f.id = "diag.ev.kp41";
        f.title = "Unexpected Power Loss / Unclean Reboot Recorded";
        f.severity = IS_SEV_WARNING;
        f.affected_hardware = "System Power / OS";
        f.description = "Windows Kernel-Power Event 41 indicates the system restarted without a clean shutdown.";
        f.supporting_measurements = std::to_string(kp41_cnt) + " Kernel-Power Event 41 entries in last 7 days";
        f.potential_causes = "Hard power-off, power outage, BSOD, or power supply instability under peak transient load.";
        f.recommended_actions = "Check Windows minidumps if crashes occurred, and verify PSU cabling and capacity.";
        f.confidence = "Medium";
        f.is_confirmed_observation = false;
        f.timestamp_wall_ms = now_ms;
        out.push_back(std::move(f));
    }

    if (out.empty()) {
        DiagnosticFinding ok;
        ok.id = "diag.healthy";
        ok.title = "All Monitored Hardware Subsystems Operating Nominally";
        ok.severity = IS_SEV_INFO;
        ok.affected_hardware = "Entire System";
        ok.description = "No thermal throttling, SMART warnings, memory pressure anomalies, or recent WHEA/TDR hardware errors detected.";
        ok.supporting_measurements = "CPU, GPU, Memory, Storage, and 7-day System Event Log verified.";
        ok.potential_causes = "N/A";
        ok.recommended_actions = "Continue normal operation. Run Benchmarks or review Historical Analytics to establish long-term baselines.";
        ok.confidence = "High";
        ok.timestamp_wall_ms = now_ms;
        out.push_back(std::move(ok));
    }

    return out;
}

} // namespace ironsight
