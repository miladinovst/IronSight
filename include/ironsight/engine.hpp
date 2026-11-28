#pragma once

#include "ironsight/hardware_state.hpp"
#include "ironsight/sensor.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ironsight {

/* Time-Series Storage Engine (.ists binary format) */
struct TsdbPoint {
    uint64_t timestamp_wall_ms = 0;
    double value = 0.0;
};

class TimeSeriesStore {
public:
    TimeSeriesStore();
    ~TimeSeriesStore();

    bool open(const std::string& file_path, uint64_t max_bytes = 64ULL * 1024 * 1024);
    void close();
    void append_snapshot(const SensorSnapshot& snapshot);
    std::vector<TsdbPoint> query(const std::string& sensor_id, uint64_t from_ms, uint64_t to_ms, size_t max_points = 500) const;
    void flush();
    uint64_t file_size_bytes() const;
    uint64_t record_count() const;
    std::string file_path() const;

    static bool export_csv(const SensorSnapshot& snapshot, const std::string& path);
    static void write_json(const FullSystemState& state, const SensorSnapshot& sensors, std::ostream& out, bool redact_serials = false);
    static bool export_json(const FullSystemState& state, const SensorSnapshot& sensors, const std::string& path, bool redact_serials = false);
    static bool export_html_report(const FullSystemState& state, const SensorSnapshot& sensors, const std::string& path, bool redact_serials = false);

private:
    mutable std::mutex mutex_;
    std::string path_;
    uint64_t max_bytes_ = 64ULL * 1024 * 1024;
    uint64_t record_count_ = 0;
    struct PendingRecord {
        uint64_t ts_ms;
        uint32_t id_hash;
        double value;
    };
    std::vector<PendingRecord> write_buffer_;
    void* file_handle_ = nullptr;
    void flush_locked();
    void enforce_retention_locked();
};

/* Native C/C++ Benchmark Suite */
enum class BenchmarkType {
    CpuSingleCore,
    CpuMultiCore,
    MemoryBandwidthLatency,
    StorageSequentialRandom,
    GpuCompute,
    AllSuites
};

struct BenchmarkProgress {
    bool running = false;
    std::string current_stage;
    double percent = 0.0;
};

class BenchmarkEngine {
public:
    BenchmarkEngine();
    ~BenchmarkEngine();

    bool start(BenchmarkType type, std::function<void(const BenchmarkResult&)> on_result = nullptr);
    void cancel();
    BenchmarkProgress progress() const;
    std::vector<BenchmarkResult> history() const;
    void set_telemetry_sampler(std::function<std::pair<double, double>()> temp_power_fn);

    /* Synchronous individual runners (also unit-testable) */
    BenchmarkResult run_cpu_single(std::atomic<bool>& cancel_flag);
    BenchmarkResult run_cpu_multi(std::atomic<bool>& cancel_flag);
    BenchmarkResult run_memory_bench(std::atomic<bool>& cancel_flag);
    BenchmarkResult run_storage_bench(std::atomic<bool>& cancel_flag);
    BenchmarkResult run_gpu_compute(std::atomic<bool>& cancel_flag);

private:
    mutable std::mutex mutex_;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    std::string stage_;
    double progress_pct_ = 0.0;
    std::vector<BenchmarkResult> history_;
    std::unique_ptr<std::thread> worker_;
    std::function<std::pair<double, double>()> sampler_;
};

/* Local Hardware Diagnostics & Statistical Intelligence */
class DiagnosticsEngine {
public:
    DiagnosticsEngine();
    std::vector<DiagnosticFinding> evaluate(const FullSystemState& state, const SensorSnapshot& sensors);
    std::vector<EventLogHealthEntry> scan_windows_event_logs();

private:
    std::vector<EventLogHealthEntry> cached_events_;
    uint64_t last_event_scan_us_ = 0;
};

class IntelligenceEngine {
public:
    IntelligenceEngine();
    void ingest(const FullSystemState& state, const SensorSnapshot& sensors);
    std::vector<IntelligenceInsight> current_insights() const;

    struct MetricBaseline {
        double mean = 0.0;
        double m2 = 0.0;
        double ema = 0.0;
        uint64_t count = 0;
        double slope_per_min = 0.0;
        void update(double x);
        double stddev() const;
    };

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, MetricBaseline> baselines_;
    std::unordered_map<uint32_t, std::vector<double>> proc_mem_history_;
    std::vector<IntelligenceInsight> insights_;
};

/* Alerting Engine */
class AlertEngine {
public:
    AlertEngine();
    void load_default_rules();
    std::vector<AlertRule> rules() const;
    void set_rule_enabled(const std::string& id, bool enabled);
    void set_rule_threshold(const std::string& id, double threshold);
    void add_rule(const AlertRule& rule);
    void remove_rule(const std::string& id);
    std::vector<AlertEvent> evaluate(const SensorSnapshot& snapshot);
    std::vector<AlertEvent> history() const;
    size_t active_alert_count() const;

private:
    mutable std::mutex mutex_;
    std::vector<AlertRule> rules_;
    std::vector<AlertEvent> history_;
};

/* Optional Remote Monitoring (Disabled by default; localhost-only by default) */
class RemoteMonitorServer {
public:
    RemoteMonitorServer();
    ~RemoteMonitorServer();

    bool start(const std::string& bind_addr, uint16_t port, const std::string& auth_token,
               std::function<std::string()> metrics_provider,
               std::function<std::string()> json_provider);
    void stop();
    bool is_running() const;
    std::string endpoint_url() const;
    uint64_t request_count() const;
    std::string last_error() const;

    /* Optional client fetch from another IronSight host (user-initiated) */
    static std::string fetch_remote_metrics(const std::string& host, uint16_t port, const std::string& token, std::string& err_out);

private:
    void server_loop();
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> requests_{0};
    std::string bind_addr_ = "127.0.0.1";
    uint16_t port_ = 9188;
    std::string auth_token_;
    std::string last_error_;
    uintptr_t listen_socket_ = ~uintptr_t(0);
    std::function<std::string()> metrics_fn_;
    std::function<std::string()> json_fn_;
    std::unique_ptr<std::thread> thread_;
    mutable std::mutex mutex_;
};

/* Plugin Manager (Explicit opt-in, C ABI v1) */
struct LoadedPluginInfo {
    std::string path;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string sha256;
    bool loaded = false;
    std::string status;
};

class PluginManager {
public:
    PluginManager();
    ~PluginManager();
    bool load_approved_plugin(const std::string& dll_path, std::string& error_out);
    void unload_all();
    void poll_plugins(SensorEngine& engine);
    std::vector<LoadedPluginInfo> list_plugins() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/* Configuration */
enum class AppTheme {
    Dark = 0,
    Light = 1,
    System = 2
};

struct AppConfig {
    AppTheme theme = AppTheme::Dark;
    uint32_t accent_rgb = 0x3B82F6; /* Cobalt blue */
    uint32_t polling_interval_ms = 1000;
    bool fahrenheit = false;
    bool always_on_top = false;
    bool compact_mode = false;
    bool minimize_to_tray = true;
    bool redact_serials_on_export = false;
    bool remote_enabled = false;
    std::string remote_bind = "127.0.0.1";
    uint16_t remote_port = 9188;
    std::string remote_token;
    bool connectivity_tests_enabled = false;
    std::string ping_target = "1.1.1.1";
    uint64_t tsdb_max_mb = 64;

    static AppConfig load(const std::string& path);
    bool save(const std::string& path) const;
    static std::string default_data_dir();
};

/* Top-Level Application Coordinator */
class MonitorCoordinator {
public:
    MonitorCoordinator();
    ~MonitorCoordinator();

    void initialize();
    void shutdown();
    void refresh_once();
    void start();
    void stop();
    void notify_hardware_change();

    SensorEngine& sensors() { return sensor_engine_; }
    const SensorEngine& sensors() const { return sensor_engine_; }
    FullSystemState state_copy() const;
    TimeSeriesStore& tsdb() { return tsdb_; }
    BenchmarkEngine& benchmarks() { return benchmarks_; }
    AlertEngine& alerts() { return alerts_; }
    RemoteMonitorServer& remote() { return remote_; }
    PluginManager& plugins() { return plugins_; }
    AppConfig& config() { return config_; }
    const AppConfig& config() const { return config_; }

    /* Process control (with safety checks) */
    bool terminate_process(uint32_t pid, std::string& err_out);
    bool set_process_priority(uint32_t pid, uint32_t priority_class, std::string& err_out);

    /* Gaming session controls */
    void toggle_gaming_recording();
    void set_overlay_visible(bool visible);

    /* Opt-in network connectivity probe */
    void run_connectivity_probe(const std::string& target);

    /* Format Prometheus exposition text */
    std::string build_prometheus_metrics() const;
    std::string build_json_snapshot(bool redact_serials = false) const;

private:
    class CpuProvider;
    class GpuProvider;
    class MemoryProvider;
    class StorageProvider;
    class MotherboardProvider;
    class BatteryProvider;
    class NetworkProvider;
    class ProcessProvider;
    class GamingProvider;

    void on_snapshot_published(const std::shared_ptr<const SensorSnapshot>& snap);

    AppConfig config_;
    SensorEngine sensor_engine_;
    TimeSeriesStore tsdb_;
    BenchmarkEngine benchmarks_;
    DiagnosticsEngine diagnostics_;
    IntelligenceEngine intelligence_;
    AlertEngine alerts_;
    RemoteMonitorServer remote_;
    PluginManager plugins_;

    mutable std::mutex state_mutex_;
    FullSystemState state_;
    std::shared_ptr<CpuProvider> cpu_prov_;
    std::shared_ptr<GpuProvider> gpu_prov_;
    std::shared_ptr<MemoryProvider> mem_prov_;
    std::shared_ptr<StorageProvider> storage_prov_;
    std::shared_ptr<MotherboardProvider> mb_prov_;
    std::shared_ptr<BatteryProvider> bat_prov_;
    std::shared_ptr<NetworkProvider> net_prov_;
    std::shared_ptr<ProcessProvider> proc_prov_;
    std::shared_ptr<GamingProvider> gaming_prov_;
    uint64_t tick_counter_ = 0;
};

} // namespace ironsight
