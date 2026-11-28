#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

#define IS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "  [FAIL] " << msg << " (line " << __LINE__ << ")\n"; \
            return false; \
        } \
    } while (0)

void run_suite(const char* name, bool (*fn)()) {
    std::cout << "[SUITE] " << name << "... ";
    bool ok = false;
    try {
        ok = fn();
    } catch (const std::exception& e) {
        std::cerr << "Exception: " << e.what() << "\n";
        ok = false;
    }
    if (ok) {
        std::cout << "PASS\n";
        g_passed++;
    } else {
        std::cout << "FAIL\n";
        g_failed++;
    }
}

/* 1. C17 Low-Level CPUID, SMBIOS, Security, CNG SHA-256, CRC32 */
bool test_lowlevel_c17() {
    IsCpuIdentity cpu{};
    IS_TEST_CHECK(is_query_cpu_identity(&cpu) == IS_OK, "CPUID query failed");
    IS_TEST_CHECK(cpu.logical_processors >= 1, "Logical processors must be >= 1");
    IS_TEST_CHECK(cpu.physical_cores >= 1, "Physical cores must be >= 1");
    IS_TEST_CHECK(std::strlen(cpu.vendor) >= 4, "CPU vendor string empty");

    IsSmbiosInfo smbios{};
    IS_TEST_CHECK(is_query_smbios_info(&smbios) == IS_OK || !smbios.valid, "SMBIOS call safe");

    IsSecurityPosture sec{};
    IS_TEST_CHECK(is_query_security_posture(&sec) == IS_OK, "Security posture query failed");

    /* SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad */
    const uint8_t abc[] = {'a', 'b', 'c'};
    uint8_t digest[32] = {};
    char hex[65] = {};
    IS_TEST_CHECK(is_sha256_bytes(abc, 3, digest) == IS_OK, "CNG SHA-256 failed");
    is_sha256_to_hex(digest, hex);
    IS_TEST_CHECK(std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "SHA-256 vector mismatch");

    IS_TEST_CHECK(is_constant_time_equal("secret123", "secret123", 9), "constant-time equal true failed");
    IS_TEST_CHECK(!is_constant_time_equal("secret123", "secret124", 9), "constant-time equal false failed");

    const uint8_t cdata[] = {'1','2','3','4','5','6','7','8','9'};
    IS_TEST_CHECK(is_crc32(cdata, 9, 0) == 0xCBF43926u, "IEEE CRC32 check vector mismatch");

    uint64_t t0 = is_monotonic_time_us();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    uint64_t t1 = is_monotonic_time_us();
    IS_TEST_CHECK(t1 > t0, "Monotonic clock did not advance");
    return true;
}

/* 2. Sensor Engine: Ring Buffer, Stats, Unit Conversion & Fault Isolation */
class FaultyTestProvider : public ironsight::ISensorProvider {
public:
    std::string provider_name() const override { return "FaultyTest"; }
    void poll(ironsight::SensorEngine&) override { throw std::runtime_error("Simulated provider failure"); }
};

class SyntheticTestProvider : public ironsight::ISensorProvider {
public:
    double next_val = 40.0;
    std::string provider_name() const override { return "SyntheticTest"; }
    void poll(ironsight::SensorEngine& e) override {
        e.update_sensor("test.temp", "hw0", "TestHW", "Test Temp", IS_CAT_CPU, IS_UNIT_CELSIUS, next_val, "UnitTest");
        next_val += 10.0;
    }
};

bool test_sensor_engine() {
    ironsight::SensorEngine eng;
    eng.register_provider(std::make_shared<FaultyTestProvider>());
    auto synth = std::make_shared<SyntheticTestProvider>();
    eng.register_provider(synth);

    eng.poll_once(); /* 40 */
    eng.poll_once(); /* 50 */
    eng.poll_once(); /* 60 */

    auto snap = eng.latest_snapshot();
    IS_TEST_CHECK(snap != nullptr, "Snapshot null");
    const auto* r = snap->find("test.temp");
    IS_TEST_CHECK(r != nullptr && r->has_value, "Synthetic sensor missing");
    IS_TEST_CHECK(std::fabs(r->min_val - 40.0) < 0.01, "Min wrong");
    IS_TEST_CHECK(std::fabs(r->max_val - 60.0) < 0.01, "Max wrong");
    IS_TEST_CHECK(std::fabs(r->avg_val - 50.0) < 0.01, "Avg wrong");
    IS_TEST_CHECK(r->copy_history().size() == 3, "Ring buffer history count wrong");
    IS_TEST_CHECK(std::fabs(ironsight::SensorEngine::convert_value(100.0, IS_UNIT_CELSIUS, true) - 212.0) < 0.01, "C->F conversion wrong");

    /* Verify self-instrumentation metrics and steady-state index map pointer reuse */
    auto m = eng.metrics();
    IS_TEST_CHECK(m.total_polls == 3, "Poll count metric wrong");
    IS_TEST_CHECK(m.provider_fault_count == 3, "Faulty provider exceptions must be counted and isolated");
    auto idx_ptr_before = snap->index_by_id;
    eng.poll_once();
    auto snap2 = eng.latest_snapshot();
    IS_TEST_CHECK(snap2->index_by_id == idx_ptr_before, "Steady-state poll must reuse immutable index map without reallocating");

    eng.reset_all_stats();
    snap = eng.latest_snapshot();
    r = snap->find("test.temp");
    IS_TEST_CHECK(std::fabs(r->min_val - 70.0) < 0.01 && std::fabs(r->max_val - 70.0) < 0.01, "Reset stats failed");
    return true;
}

/* 3. Time-Series Storage Engine (.ists binary integrity, partial-write recovery, query & export) */
bool test_tsdb_storage() {
    auto tmp = std::filesystem::temp_directory_path() / "ironsight_test_tsdb.ists";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    {
        ironsight::TimeSeriesStore store;
        IS_TEST_CHECK(store.open(tmp.string(), 2ULL * 1024 * 1024), "TSDB open failed");

        ironsight::SensorSnapshot snap;
        snap.timestamp_wall_ms = 1700000000000ULL;
        ironsight::SensorRecord rec;
        rec.id = "cpu.load.total";
        rec.name = "Total CPU";
        rec.group_name = "CPU";
        rec.has_value = true;
        rec.current = 42.5;
        snap.sensors.push_back(rec);

        for (int i = 0; i < 10; ++i) {
            snap.timestamp_wall_ms += 1000ULL;
            snap.sensors[0].current = 30.0 + i * 2.0;
            store.append_snapshot(snap);
        }
        store.flush();
        IS_TEST_CHECK(store.record_count() == 10, "TSDB record count wrong");
    }

    /* Inject truncated garbage bytes to test interrupted-write recovery */
    {
        std::ofstream app(tmp, std::ios::binary | std::ios::app);
        const char junk[7] = {1, 2, 3, 4, 5, 6, 7};
        app.write(junk, sizeof(junk));
    }

    {
        ironsight::TimeSeriesStore store;
        IS_TEST_CHECK(store.open(tmp.string(), 2ULL * 1024 * 1024), "TSDB reopen after partial write failed");
        IS_TEST_CHECK(store.record_count() == 10, "TSDB recovery record count wrong");
        auto pts = store.query("cpu.load.total", 0, 1800000000000ULL, 100);
        IS_TEST_CHECK(pts.size() == 10, "TSDB query count wrong");
        IS_TEST_CHECK(std::fabs(pts.front().value - 30.0) < 0.01 && std::fabs(pts.back().value - 48.0) < 0.01, "TSDB values mismatch");
    }

    std::filesystem::remove(tmp, ec);
    return true;
}

/* 4. Alert Engine (Duration, Hysteresis, Cooldown) */
bool test_alert_engine() {
    ironsight::AlertEngine alerts;
    ironsight::AlertRule rule;
    rule.id = "test.rule";
    rule.name = "Test Temp High";
    rule.sensor_id = "gpu.0.temp";
    rule.greater_than = true;
    rule.threshold = 80.0;
    rule.hysteresis = 5.0;
    rule.duration_sec = 0;
    rule.cooldown_sec = 60;
    rule.enabled = true;
    alerts.add_rule(rule);

    ironsight::SensorSnapshot snap;
    ironsight::SensorRecord rec;
    rec.id = "gpu.0.temp";
    rec.name = "GPU Temp";
    rec.unit = IS_UNIT_CELSIUS;
    rec.has_value = true;
    rec.current = 85.0;
    snap.sensors.push_back(rec);
    auto idx_map = std::make_shared<ironsight::SensorIndexMap>();
    (*idx_map)[rec.id] = 0;
    snap.index_by_id = idx_map;

    auto fired1 = alerts.evaluate(snap);
    IS_TEST_CHECK(fired1.size() == 1, "Alert should fire on threshold breach");
    auto fired2 = alerts.evaluate(snap);
    IS_TEST_CHECK(fired2.empty(), "Alert cooldown should prevent immediate duplicate fire");
    IS_TEST_CHECK(alerts.active_alert_count() >= 1, "Alert should remain active");

    snap.sensors[0].current = 70.0; /* Below threshold - hysteresis (75) */
    alerts.evaluate(snap);
    IS_TEST_CHECK(alerts.active_alert_count() == 0, "Alert should clear below hysteresis");
    return true;
}

/* 5. Diagnostics & Intelligence Engine */
bool test_diagnostics_and_intelligence() {
    ironsight::FullSystemState st;
    std::snprintf(st.cpu.identity.brand, sizeof(st.cpu.identity.brand), "Test CPU");
    st.memory.load_percent = 92.0;
    st.memory.commit_percent = 94.0;
    st.memory.memory_pressure_score = 92.7;

    ironsight::SensorSnapshot snap;
    ironsight::DiagnosticsEngine diag;
    auto findings = diag.evaluate(st, snap);
    bool found_mem = false;
    for (const auto& f : findings) {
        if (f.id == "diag.mem.pressure") found_mem = true;
    }
    IS_TEST_CHECK(found_mem, "Diagnostics failed to detect high memory pressure");

    ironsight::IntelligenceEngine::MetricBaseline mb;
    mb.update(10.0);
    mb.update(20.0);
    mb.update(30.0);
    IS_TEST_CHECK(std::fabs(mb.mean - 20.0) < 0.01, "Welford mean wrong");
    IS_TEST_CHECK(std::fabs(mb.stddev() - 10.0) < 0.01, "Welford stddev wrong");
    return true;
}

/* 6. Configuration Persistence */
bool test_config_persistence() {
    auto tmp = std::filesystem::temp_directory_path() / "ironsight_test_cfg.ini";
    ironsight::AppConfig cfg;
    cfg.theme = ironsight::AppTheme::Light;
    cfg.accent_rgb = 0x10B981;
    cfg.polling_interval_ms = 500;
    cfg.fahrenheit = true;
    cfg.redact_serials_on_export = true;
    IS_TEST_CHECK(cfg.save(tmp.string()), "Config save failed");

    auto loaded = ironsight::AppConfig::load(tmp.string());
    IS_TEST_CHECK(loaded.theme == ironsight::AppTheme::Light, "Theme mismatch");
    IS_TEST_CHECK(loaded.accent_rgb == 0x10B981, "Accent mismatch");
    IS_TEST_CHECK(loaded.polling_interval_ms == 500, "Polling interval mismatch");
    IS_TEST_CHECK(loaded.fahrenheit && loaded.redact_serials_on_export, "Boolean flags mismatch");

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return true;
}

/* 7. Real Hardware Integration + Report Exporters + Process Safety */
bool test_coordinator_integration() {
    ironsight::MonitorCoordinator coord;
    coord.initialize();
    coord.refresh_once();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    coord.refresh_once();

    auto st = coord.state_copy();
    auto snap = coord.sensors().latest_snapshot();
    IS_TEST_CHECK(snap != nullptr && snap->sensors.size() >= 8, "Too few live sensors collected");
    IS_TEST_CHECK(st.memory.total_physical_bytes > 512ULL * 1024 * 1024, "Physical memory query invalid");
    IS_TEST_CHECK(!st.processes.empty(), "Process enumeration empty");

    /* Verify critical system process protection */
    std::string err;
    IS_TEST_CHECK(!coord.terminate_process(4, err), "Must refuse to terminate PID 4 System");

    /* Verify zero-disk in-memory JSON snapshot + serial redaction */
    std::string in_mem_json = coord.build_json_snapshot(true);
    IS_TEST_CHECK(in_mem_json.find("\"application\": \"IronSight\"") != std::string::npos, "In-memory JSON snapshot invalid");
    if (st.motherboard.smbios.board_serial[0] != '\0') {
        IS_TEST_CHECK(in_mem_json.find("[REDACTED]") != std::string::npos, "Serial redaction missing in in-memory JSON");
    }

    /* Verify CSV, JSON, HTML exports */
    auto dir = std::filesystem::temp_directory_path();
    auto p_csv = dir / "is_test.csv";
    auto p_json = dir / "is_test.json";
    auto p_html = dir / "is_test.html";
    IS_TEST_CHECK(ironsight::TimeSeriesStore::export_csv(*snap, p_csv.string()), "CSV export failed");
    IS_TEST_CHECK(ironsight::TimeSeriesStore::export_json(st, *snap, p_json.string(), true), "JSON export failed");
    IS_TEST_CHECK(ironsight::TimeSeriesStore::export_html_report(st, *snap, p_html.string(), true), "HTML export failed");

    /* Verify serial redaction in JSON */
    if (st.motherboard.smbios.board_serial[0] != '\0') {
        std::ifstream jf(p_json);
        std::string content((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
        IS_TEST_CHECK(content.find("[REDACTED]") != std::string::npos, "Serial redaction missing in JSON");
    }

    std::error_code ec;
    std::filesystem::remove(p_csv, ec);
    std::filesystem::remove(p_json, ec);
    std::filesystem::remove(p_html, ec);

    coord.shutdown();
    return true;
}

/* 8. Benchmark Engine Correctness */
bool test_benchmarks() {
    ironsight::BenchmarkEngine bench;
    std::atomic<bool> cancel{false};
    auto cpu_r = bench.run_cpu_single(cancel);
    IS_TEST_CHECK(cpu_r.primary_score > 1.0 && cpu_r.duration_sec > 0.001, "CPU single-core benchmark invalid");
    auto mem_r = bench.run_memory_bench(cancel);
    IS_TEST_CHECK(mem_r.primary_score > 0.5 && mem_r.secondary_score > 0.5, "Memory benchmark invalid");
    return true;
}

/* 9. Remote Server Security Policy & Localhost Prometheus Scrape */
bool test_remote_server() {
    ironsight::RemoteMonitorServer srv;
    /* Security check: non-localhost bind without token must be rejected */
    bool unsafe_ok = srv.start("0.0.0.0", 19188, "", []() { return "ok"; }, []() { return "{}"; });
    IS_TEST_CHECK(!unsafe_ok, "Must refuse non-localhost bind without authentication token");

    /* Localhost authenticated scrape */
    bool ok = srv.start("127.0.0.1", 19189, "test-token-42",
                        []() { return "ironsight_test_metric 123.4\n"; },
                        []() { return "{\"ok\":true}"; });
    IS_TEST_CHECK(ok, "Localhost remote server failed to start");

    std::string err;
    std::string body = ironsight::RemoteMonitorServer::fetch_remote_metrics("127.0.0.1", 19189, "test-token-42", err);
    IS_TEST_CHECK(body.find("ironsight_test_metric 123.4") != std::string::npos, "Authenticated Prometheus scrape failed");

    std::string unauth = ironsight::RemoteMonitorServer::fetch_remote_metrics("127.0.0.1", 19189, "wrong-token", err);
    IS_TEST_CHECK(unauth.find("Unauthorized") != std::string::npos, "Wrong bearer token should return Unauthorized");

    srv.stop();
    return true;
}

/* 10. Plugin C ABI Loader */
bool test_plugin_loader() {
    std::filesystem::path dll;
#ifdef _WIN32
    wchar_t exe_path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    dll = std::filesystem::path(exe_path).parent_path() / "sample_plugin.dll";
#else
    char exe_path[1024] = {};
    ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (n > 0) {
        exe_path[n] = '\0';
        dll = std::filesystem::path(exe_path).parent_path() / "libsample_plugin.so";
    }
#endif
    if (dll.empty() || !std::filesystem::exists(dll)) {
        std::cout << "(sample_plugin binary not adjacent, skipping load) ";
        return true;
    }
    ironsight::PluginManager pm;
    std::string err;
    IS_TEST_CHECK(pm.load_approved_plugin(dll.string(), err), "Failed to load sample_plugin.dll: " + err);
    auto list = pm.list_plugins();
    IS_TEST_CHECK(list.size() == 1 && list[0].sha256.size() == 64, "Plugin metadata or SHA-256 missing");

    ironsight::SensorEngine eng;
    pm.poll_plugins(eng);
    eng.poll_once();
    auto snap = eng.latest_snapshot();
    IS_TEST_CHECK(snap && snap->find("plugin.sample.uptime_min") != nullptr, "Plugin sensor not published");
    pm.unload_all();
    return true;
}

} // namespace

int main() {
    std::cout << "=== IronSight v" IRONSIGHT_VERSION_STRING " Automated Verification Suite ===\n";
    run_suite("C17 Low-Level Hardware, Security & CNG Crypto", test_lowlevel_c17);
    run_suite("Sensor Engine, Ring Buffers & Fault Isolation", test_sensor_engine);
    run_suite("Binary TSDB (.ists), Integrity & Crash Recovery", test_tsdb_storage);
    run_suite("Alerting Engine (Hysteresis & Cooldown)", test_alert_engine);
    run_suite("Diagnostics & Statistical Intelligence Engine", test_diagnostics_and_intelligence);
    run_suite("Configuration Persistence", test_config_persistence);
    run_suite("Coordinator Hardware Integration & Report Exports", test_coordinator_integration);
    run_suite("Native C/C++ Benchmarking Engine", test_benchmarks);
    run_suite("Remote Monitoring Security & Prometheus Endpoint", test_remote_server);
    run_suite("Versioned C ABI v1 Plugin Architecture", test_plugin_loader);

    std::cout << "\nResult: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}
