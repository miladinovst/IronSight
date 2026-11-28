#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <fstream>
#include <sstream>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

static void get_self_memory_mb(double& ws_mb, double& priv_mb) {
    ws_mb = priv_mb = 0.0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        ws_mb = pmc.WorkingSetSize / (1024.0 * 1024.0);
        priv_mb = pmc.PrivateUsage / (1024.0 * 1024.0);
    }
#else
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream is(line.substr(6));
            double kb = 0.0;
            if (is >> kb) ws_mb = kb / 1024.0;
        } else if (line.rfind("VmData:", 0) == 0) {
            std::istringstream is(line.substr(7));
            double kb = 0.0;
            if (is >> kb) priv_mb = kb / 1024.0;
        }
    }
#endif
}

static void print_usage() {
    std::cout << "IronSight CLI v" IRONSIGHT_VERSION_STRING " - Native Cross-Platform Hardware Monitor (Windows & Linux)\n\n"
              << "Usage:\n"
              << "  ironsight-cli summary                  Print CPU, GPU, Memory, Storage, Board & Security summary\n"
              << "  ironsight-cli sensors                  Print all live measured/calculated sensors\n"
              << "  ironsight-cli watch                    Live refreshing terminal dashboard (Ctrl+C to exit)\n"
              << "  ironsight-cli diagnostics              Run local hardware diagnostics & Event Log scan\n"
              << "  ironsight-cli profile                  Measure per-provider poll latency (ms) & memory footprint\n"
              << "  ironsight-cli bench [cpu|mem|disk|gpu|all]  Run native C/C++ hardware benchmarks\n"
              << "  ironsight-cli export-html <path> [--redact] Export self-contained HTML diagnostic report\n"
              << "  ironsight-cli export-json <path> [--redact] Export JSON telemetry snapshot\n"
              << "  ironsight-cli export-csv <path>        Export live sensor table to CSV\n"
              << "  ironsight-cli serve [port] [token]     Start localhost Prometheus/JSON server (default 9188)\n"
              << "  ironsight-cli version                  Show version and build platform\n";
}

int main(int argc, char** argv) {
    std::string cmd = (argc >= 2) ? argv[1] : "summary";
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        print_usage();
        return 0;
    }
    if (cmd == "version" || cmd == "--version") {
#ifdef _WIN32
        std::cout << "IronSight v" IRONSIGHT_VERSION_STRING " (C17 + C++23 Native Windows x64)\n";
#else
        std::cout << "IronSight v" IRONSIGHT_VERSION_STRING " (C17 + C++23 Native Linux)\n";
#endif
        return 0;
    }

    ironsight::MonitorCoordinator coord;
    coord.initialize();
    coord.refresh_once();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    coord.refresh_once();

    auto st = coord.state_copy();
    auto snap = coord.sensors().latest_snapshot();

    if (cmd == "summary") {
        std::cout << "=== IronSight v" IRONSIGHT_VERSION_STRING " System Summary ===\n";
        std::cout << "Host:        " << st.motherboard.computer_name << " (" << st.motherboard.os_name << " " << st.motherboard.os_build << ")\n";
        std::cout << "Processor:   " << st.cpu.identity.brand << "\n";
        std::cout << "             " << st.cpu.identity.codename << " (" << st.cpu.identity.process_node << ") | "
                  << st.cpu.identity.physical_cores << "C/" << st.cpu.identity.logical_processors << "T | "
                  << "Load: " << static_cast<int>(st.cpu.package_load_percent) << "% | Effective: "
                  << static_cast<int>(st.cpu.effective_clock_mhz) << " MHz";
        if (st.cpu.package_temp_valid) std::cout << " | Temp: " << static_cast<int>(st.cpu.package_temp_c) << " C";
        std::cout << "\n";
        for (const auto& g : st.gpus) {
            std::cout << "Graphics:    " << g.name << " (" << g.dedicated_vram_total_mb << " MB VRAM)\n";
            std::cout << "             Load: " << static_cast<int>(g.gpu_util_percent) << "% | VRAM: "
                      << g.dedicated_vram_used_mb << " MB";
            if (g.temp_valid) std::cout << " | Temp: " << static_cast<int>(g.temp_c) << " C";
            if (g.power_valid) std::cout << " | Power: " << g.power_w << " W";
            if (g.fan_valid) std::cout << " | Fan: " << static_cast<int>(g.fan_percent) << "%";
            std::cout << " [" << g.api_source << "]\n";
        }
        std::printf("Memory:      %.1f / %.1f GB (%.1f%% used)\n",
                    static_cast<double>(st.memory.used_physical_bytes) / (1024.0 * 1024.0 * 1024.0),
                    static_cast<double>(st.memory.total_physical_bytes) / (1024.0 * 1024.0 * 1024.0),
                    st.memory.load_percent);
        std::cout << "Motherboard: " << st.motherboard.smbios.board_manufacturer << " " << st.motherboard.smbios.board_product
                  << " | BIOS " << st.motherboard.smbios.bios_version << "\n";
        std::cout << "Security:    " << (st.motherboard.security.uefi_boot ? "UEFI" : "Legacy BIOS")
                  << " | Secure Boot: " << (st.motherboard.security.secure_boot_enabled ? "Enabled" : "Disabled")
                  << " | " << st.motherboard.security.tpm_version << "\n";
        for (const auto& d : st.storage.drives) {
            std::printf("Storage %u:   %s (%s, %.0f GB, %s",
                        d.drive_index, d.model.c_str(), d.media_type.c_str(),
                        static_cast<double>(d.capacity_bytes) / (1024.0 * 1024.0 * 1024.0),
                        d.health_status.c_str());
            if (d.temp_valid) std::printf(", %.0f C", d.temp_c);
            if (d.smart_valid) std::printf(", %u%% wear, %.1f TBW", d.percentage_used, d.total_host_writes_gb / 1024.0);
            std::printf(")\n");
        }
        std::cout << "Sensors:     " << (snap ? snap->sensors.size() : 0) << " active sensors | "
                  << st.inventory.devices.size() << " hardware devices\n";
    } else if (cmd == "watch") {
        /* Simple classic live-refreshing terminal monitor for Linux/Windows servers & desktops */
        while (true) {
            coord.refresh_once();
            st = coord.state_copy();
            snap = coord.sensors().latest_snapshot();
            std::cout << "\x1b[2J\x1b[H";
            std::printf("IronSight v%s Live Monitor  |  %s (%s)  |  Ctrl+C to exit\n",
                        IRONSIGHT_VERSION_STRING, st.motherboard.computer_name.c_str(), st.motherboard.os_name.c_str());
            std::printf("-------------------------------------------------------------------------------\n");
            std::printf("CPU:  %-42s  Load: %5.1f%%  Clock: %4.0f MHz",
                        st.cpu.identity.brand, st.cpu.package_load_percent, st.cpu.effective_clock_mhz);
            if (st.cpu.package_temp_valid) std::printf("  Temp: %.1f C", st.cpu.package_temp_c);
            std::printf("\n");
            std::printf("RAM:  %.1f / %.1f GB (%.1f%%)   Commit: %.1f%%   Pressure: %.0f%%\n",
                        st.memory.used_physical_bytes / (1024.0 * 1024.0 * 1024.0),
                        st.memory.total_physical_bytes / (1024.0 * 1024.0 * 1024.0),
                        st.memory.load_percent, st.memory.commit_percent, st.memory.memory_pressure_score);
            for (const auto& g : st.gpus) {
                std::printf("GPU:  %-36s  Load: %3.0f%%  Temp: %4.1f C  Power: %5.1f W  VRAM: %llu/%llu MB\n",
                            g.name.c_str(), g.gpu_util_percent, g.temp_c, g.power_w,
                            (unsigned long long)g.dedicated_vram_used_mb, (unsigned long long)g.dedicated_vram_total_mb);
            }
            std::printf("DISK: Read %5.1f MB/s   Write %5.1f MB/s   |   NET: Down %5.2f Mbps   Up %5.2f Mbps\n",
                        st.storage.total_read_mb_s, st.storage.total_write_mb_s,
                        st.network.total_download_mbps, st.network.total_upload_mbps);
            std::printf("\nTop Processes:\n%-28s %7s %7s %10s\n", "Name", "PID", "CPU %", "RSS (MB)");
            for (size_t i = 0; i < std::min<size_t>(st.processes.size(), 8); ++i) {
                const auto& p = st.processes[i];
                std::printf("%-28.28s %7u %6.1f%% %10.1f\n",
                            p.name.c_str(), p.pid, p.cpu_percent, p.working_set_bytes / (1024.0 * 1024.0));
            }
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    } else if (cmd == "sensors" && snap) {
        std::printf("%-26s %-34s %10s %10s %10s %-6s %-14s %s\n",
                    "ID", "Sensor", "Current", "Min", "Max", "Unit", "Type", "Source");
        for (const auto& s : snap->sensors) {
            if (s.id.rfind("cpu.core.", 0) == 0) continue;
            if (s.has_value) {
                std::printf("%-26s %-34s %10s %10s %10s %-6s %-14s %s\n",
                            s.id.c_str(), s.name.c_str(),
                            ironsight::SensorEngine::format_value(s.current, s.unit).c_str(),
                            ironsight::SensorEngine::format_value(s.min_val, s.unit).c_str(),
                            ironsight::SensorEngine::format_value(s.max_val, s.unit).c_str(),
                            ironsight::SensorEngine::unit_to_string(s.unit),
                            ironsight::SensorEngine::measurement_type_to_string(s.measurement_type),
                            s.source.c_str());
            } else {
                std::printf("%-26s %-34s %10s %10s %10s %-6s %-14s %s\n",
                            s.id.c_str(), s.name.c_str(), "N/A", "-", "-",
                            ironsight::SensorEngine::unit_to_string(s.unit),
                            ironsight::SensorEngine::measurement_type_to_string(s.measurement_type),
                            s.error_state.c_str());
            }
        }
    } else if (cmd == "diagnostics") {
        for (const auto& f : st.diagnostics) {
            const char* sev = f.severity == IS_SEV_CRITICAL ? "CRITICAL" : (f.severity == IS_SEV_WARNING ? "WARNING" : "INFO");
            std::cout << "[" << sev << "] " << f.title << "\n"
                      << "  Hardware: " << f.affected_hardware << "\n"
                      << "  Evidence: " << f.supporting_measurements << "\n"
                      << "  Action:   " << f.recommended_actions << "\n\n";
        }
    } else if (cmd == "profile") {
        for (int i = 0; i < 4; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            coord.refresh_once();
        }
        auto m = coord.sensors().metrics();
        double ws_mb = 0.0, priv_mb = 0.0;
        get_self_memory_mb(ws_mb, priv_mb);
        std::printf("=== IronSight Self-Instrumentation Profile ===\n");
        std::printf("Polls: %llu | Last: %.2f ms | Avg: %.2f ms | Max: %.2f ms | Faults: %llu\n",
                    (unsigned long long)m.total_polls,
                    m.last_poll_duration_us / 1000.0,
                    m.avg_poll_duration_us / 1000.0,
                    m.max_poll_duration_us / 1000.0,
                    (unsigned long long)m.provider_fault_count);
        std::printf("Working Set / RSS: %.1f MB | Private / Data: %.1f MB | Active Sensors: %zu\n\n",
                    ws_mb, priv_mb, snap ? snap->sensors.size() : 0);
        std::printf("%-16s %10s\n", "Provider", "Last (ms)");
        for (const auto& [name, us] : m.provider_last_us) {
            std::printf("%-16s %10.2f\n", name.c_str(), us / 1000.0);
        }
    } else if (cmd == "bench") {
        std::string sub = (argc >= 3) ? argv[2] : "cpu";
        std::atomic<bool> cancel{false};
        auto show_res = [](const ironsight::BenchmarkResult& r) {
            std::printf("%-28s %10.1f %-10s | %10.1f %-12s (%.2fs)\n  Method: %s\n",
                        r.suite_name.c_str(), r.primary_score, r.primary_unit.c_str(),
                        r.secondary_score, r.secondary_unit.c_str(), r.duration_sec, r.methodology.c_str());
        };
        if (sub == "cpu" || sub == "all") {
            show_res(coord.benchmarks().run_cpu_single(cancel));
            show_res(coord.benchmarks().run_cpu_multi(cancel));
        }
        if (sub == "mem" || sub == "all") show_res(coord.benchmarks().run_memory_bench(cancel));
        if (sub == "disk" || sub == "all") show_res(coord.benchmarks().run_storage_bench(cancel));
        if (sub == "gpu" || sub == "all") show_res(coord.benchmarks().run_gpu_compute(cancel));
    } else if ((cmd == "export-html" || cmd == "export-json" || cmd == "export-csv") && argc >= 3 && snap) {
        std::string path = argv[2];
        bool redact = (argc >= 4 && std::strcmp(argv[3], "--redact") == 0);
        bool ok = false;
        if (cmd == "export-html") ok = ironsight::TimeSeriesStore::export_html_report(st, *snap, path, redact);
        else if (cmd == "export-json") ok = ironsight::TimeSeriesStore::export_json(st, *snap, path, redact);
        else ok = ironsight::TimeSeriesStore::export_csv(*snap, path);
        std::cout << (ok ? "Exported successfully: " : "Export failed: ") << path << "\n";
        coord.shutdown();
        return ok ? 0 : 1;
    } else if (cmd == "serve") {
        uint16_t port = (argc >= 3) ? static_cast<uint16_t>(std::atoi(argv[2])) : 9188;
        std::string tok = (argc >= 4) ? argv[3] : "";
        coord.start();
        if (!coord.remote().start("127.0.0.1", port, tok,
                [&]() { return coord.build_prometheus_metrics(); },
                [&]() { return coord.build_json_snapshot(false); })) {
            std::cerr << "Failed to start server: " << coord.remote().last_error() << "\n";
            coord.shutdown();
            return 1;
        }
        std::cout << "IronSight read-only metrics server listening on " << coord.remote().endpoint_url() << "\n"
                  << "Press Ctrl+C to stop.\n";
        while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    } else {
        print_usage();
    }

    coord.shutdown();
    return 0;
}
