#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"
#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace ironsight {

class MonitorCoordinator::CpuProvider : public ISensorProvider {
public:
    CpuMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "CPU"; }
    void poll(SensorEngine& e) override {
        CpuSnapshot s;
        mon.poll(e, s);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.cpu = std::move(s);
    }
};

class MonitorCoordinator::GpuProvider : public ISensorProvider {
public:
    GpuMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "GPU"; }
    void on_hardware_change() override { mon.on_hardware_change(); }
    void poll(SensorEngine& e) override {
        std::vector<GpuTelemetry> g;
        mon.poll(e, g);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.gpus = std::move(g);
    }
};

class MonitorCoordinator::MemoryProvider : public ISensorProvider {
public:
    MemoryMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Memory"; }
    void poll(SensorEngine& e) override {
        MemorySnapshot m;
        mon.poll(e, m);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.memory = std::move(m);
    }
};

class MonitorCoordinator::StorageProvider : public ISensorProvider {
public:
    StorageMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Storage"; }
    void on_hardware_change() override { mon.on_hardware_change(); }
    void poll(SensorEngine& e) override {
        StorageSnapshot s;
        mon.poll(e, s);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.storage = std::move(s);
    }
};

class MonitorCoordinator::MotherboardProvider : public ISensorProvider {
public:
    MotherboardAndExplorerMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Motherboard"; }
    void on_hardware_change() override { mon.on_hardware_change(); }
    void poll(SensorEngine& e) override {
        MotherboardSnapshot mb;
        HardwareInventory inv;
        mon.poll(e, mb, inv);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.motherboard = std::move(mb);
        owner->state_.inventory = std::move(inv);
    }
};

class MonitorCoordinator::BatteryProvider : public ISensorProvider {
public:
    BatteryMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Battery"; }
    void poll(SensorEngine& e) override {
        BatterySnapshot b;
        mon.poll(e, b);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.battery = std::move(b);
    }
};

class MonitorCoordinator::ProcessProvider : public ISensorProvider {
public:
    ProcessMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Processes"; }
    void poll(SensorEngine& e) override {
        std::vector<ProcessInfo> p;
        mon.poll(e, p);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.processes = std::move(p);
    }
};

class MonitorCoordinator::NetworkProvider : public ISensorProvider {
public:
    NetworkMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Network"; }
    void on_hardware_change() override { mon.on_hardware_change(); }
    void poll(SensorEngine& e) override {
        std::vector<ProcessInfo> procs_copy;
        bool conn_en = false;
        {
            std::lock_guard<std::mutex> lk(owner->state_mutex_);
            procs_copy = owner->state_.processes;
            conn_en = owner->config_.connectivity_tests_enabled;
        }
        NetworkSnapshot n;
        n.connectivity_test_enabled = conn_en;
        mon.poll(e, n, procs_copy);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.network = std::move(n);
    }
};

class MonitorCoordinator::GamingProvider : public ISensorProvider {
public:
    GamingMonitor mon;
    MonitorCoordinator* owner = nullptr;
    std::string provider_name() const override { return "Gaming"; }
    void poll(SensorEngine& e) override {
        FullSystemState st = owner->state_copy();
        GamingSnapshot g;
        mon.poll(e, st, g);
        std::lock_guard<std::mutex> lk(owner->state_mutex_);
        owner->state_.gaming = std::move(g);
    }
};

MonitorCoordinator::MonitorCoordinator() = default;

MonitorCoordinator::~MonitorCoordinator() {
    shutdown();
}

void MonitorCoordinator::initialize() {
    std::filesystem::path data_dir = win::to_fs_path(AppConfig::default_data_dir());
    config_ = AppConfig::load((data_dir / "config.ini").string());
    sensor_engine_.set_polling_interval_ms(config_.polling_interval_ms);
    tsdb_.open((data_dir / "telemetry.ists").string(), config_.tsdb_max_mb * 1024ULL * 1024ULL);

    /* Query low-level SMBIOS & Security Posture once (static hardware metadata) */
    IsSmbiosInfo smbios{};
    is_query_smbios_info(&smbios);
    IsSecurityPosture sec{};
    is_query_security_posture(&sec);

    cpu_prov_ = std::make_shared<CpuProvider>();
    cpu_prov_->owner = this;
    cpu_prov_->mon.initialize(smbios);

    gpu_prov_ = std::make_shared<GpuProvider>();
    gpu_prov_->owner = this;
    gpu_prov_->mon.initialize();

    mem_prov_ = std::make_shared<MemoryProvider>();
    mem_prov_->owner = this;
    mem_prov_->mon.initialize(smbios);

    storage_prov_ = std::make_shared<StorageProvider>();
    storage_prov_->owner = this;
    storage_prov_->mon.initialize();

    mb_prov_ = std::make_shared<MotherboardProvider>();
    mb_prov_->owner = this;
    mb_prov_->mon.initialize(smbios, sec);

    bat_prov_ = std::make_shared<BatteryProvider>();
    bat_prov_->owner = this;
    bat_prov_->mon.initialize();

    proc_prov_ = std::make_shared<ProcessProvider>();
    proc_prov_->owner = this;
    proc_prov_->mon.initialize();

    net_prov_ = std::make_shared<NetworkProvider>();
    net_prov_->owner = this;
    net_prov_->mon.initialize();

    gaming_prov_ = std::make_shared<GamingProvider>();
    gaming_prov_->owner = this;
    gaming_prov_->mon.initialize();

    sensor_engine_.register_provider(cpu_prov_);
    sensor_engine_.register_provider(gpu_prov_);
    sensor_engine_.register_provider(mem_prov_);
    sensor_engine_.register_provider(storage_prov_);
    sensor_engine_.register_provider(mb_prov_);
    sensor_engine_.register_provider(bat_prov_);
    sensor_engine_.register_provider(proc_prov_);
    sensor_engine_.register_provider(net_prov_);
    sensor_engine_.register_provider(gaming_prov_);

    benchmarks_.set_telemetry_sampler([this]() -> std::pair<double, double> {
        auto st = state_copy();
        double temp = st.cpu.package_temp_valid ? st.cpu.package_temp_c
                    : ((!st.gpus.empty() && st.gpus[0].temp_valid) ? st.gpus[0].temp_c : 0.0);
        double pwr = (!st.gpus.empty() && st.gpus[0].power_valid) ? st.gpus[0].power_w : 0.0;
        return {temp, pwr};
    });

    sensor_engine_.add_subscriber([this](const std::shared_ptr<const SensorSnapshot>& snap) {
        on_snapshot_published(snap);
    });

    if (config_.remote_enabled) {
        remote_.start(config_.remote_bind, config_.remote_port, config_.remote_token,
            [this]() { return build_prometheus_metrics(); },
            [this]() { return build_json_snapshot(config_.redact_serials_on_export); });
    }
}

void MonitorCoordinator::shutdown() {
    remote_.stop();
    sensor_engine_.stop_background_polling();
    benchmarks_.cancel();
    plugins_.unload_all();
    tsdb_.close();
    config_.save((win::to_fs_path(AppConfig::default_data_dir()) / "config.ini").string());
}

void MonitorCoordinator::refresh_once() {
    plugins_.poll_plugins(sensor_engine_);
    sensor_engine_.poll_once();
}

void MonitorCoordinator::start() {
    sensor_engine_.start_background_polling();
}

void MonitorCoordinator::stop() {
    sensor_engine_.stop_background_polling();
}

void MonitorCoordinator::notify_hardware_change() {
    sensor_engine_.notify_hardware_change();
}

void MonitorCoordinator::on_snapshot_published(const std::shared_ptr<const SensorSnapshot>& snap) {
    if (!snap) return;
    tick_counter_++;
    tsdb_.append_snapshot(*snap);
    alerts_.evaluate(*snap);

    /* Run local diagnostics & statistical intelligence every 3 ticks (and on first tick) */
    if (tick_counter_ <= 2 || (tick_counter_ % 3 == 0)) {
        FullSystemState st = state_copy();
        auto diags = diagnostics_.evaluate(st, *snap);
        auto evs = diagnostics_.scan_windows_event_logs();
        intelligence_.ingest(st, *snap);
        auto ins = intelligence_.current_insights();
        auto ah = alerts_.history();

        std::lock_guard<std::mutex> lk(state_mutex_);
        state_.diagnostics = std::move(diags);
        state_.event_log_entries = std::move(evs);
        state_.insights = std::move(ins);
        state_.alert_history = std::move(ah);
        state_.last_updated_wall_ms = snap->timestamp_wall_ms;
    } else {
        std::lock_guard<std::mutex> lk(state_mutex_);
        state_.last_updated_wall_ms = snap->timestamp_wall_ms;
    }
}

FullSystemState MonitorCoordinator::state_copy() const {
    std::lock_guard<std::mutex> lk(state_mutex_);
    return state_;
}

bool MonitorCoordinator::terminate_process(uint32_t pid, std::string& err_out) {
    return proc_prov_ ? proc_prov_->mon.terminate_process(pid, err_out) : false;
}

bool MonitorCoordinator::set_process_priority(uint32_t pid, uint32_t priority_class, std::string& err_out) {
    return proc_prov_ ? proc_prov_->mon.set_priority(pid, priority_class, err_out) : false;
}

void MonitorCoordinator::toggle_gaming_recording() {
    if (!gaming_prov_) return;
    FullSystemState st = state_copy();
    GamingSnapshot g;
    gaming_prov_->mon.toggle_recording(st, g);
    std::lock_guard<std::mutex> lk(state_mutex_);
    state_.gaming.recording = g.recording;
    state_.gaming.past_sessions = g.past_sessions;
}

void MonitorCoordinator::set_overlay_visible(bool visible) {
    if (!gaming_prov_) return;
    GamingSnapshot g;
    gaming_prov_->mon.set_overlay_visible(visible, g);
    std::lock_guard<std::mutex> lk(state_mutex_);
    state_.gaming.overlay_visible = visible;
}

void MonitorCoordinator::run_connectivity_probe(const std::string& target) {
    if (!net_prov_) return;
    NetworkSnapshot ns;
    net_prov_->mon.run_connectivity_probe(target, ns);
    std::lock_guard<std::mutex> lk(state_mutex_);
    state_.network.last_ping_ms = ns.last_ping_ms;
    state_.network.last_jitter_ms = ns.last_jitter_ms;
    state_.network.last_dns_ms = ns.last_dns_ms;
    state_.network.last_ping_target = ns.last_ping_target;
}

std::string MonitorCoordinator::build_prometheus_metrics() const {
    auto snap = sensor_engine_.latest_snapshot();
    std::ostringstream os;
    os << "# HELP ironsight_sensor_value Real-time hardware telemetry value\n";
    os << "# TYPE ironsight_sensor_value gauge\n";
    if (snap) {
        for (const auto& s : snap->sensors) {
            if (!s.has_value || s.quality == IS_QUALITY_UNAVAILABLE) continue;
            os << "ironsight_sensor_value{id=\"" << s.id
               << "\",category=\"" << SensorEngine::category_to_string(s.category)
               << "\",unit=\"" << SensorEngine::unit_to_string(s.unit) << "\"} "
               << std::fixed << std::setprecision(3) << s.current << "\n";
        }
    }
    return os.str();
}

std::string MonitorCoordinator::build_json_snapshot(bool redact_serials) const {
    auto snap = sensor_engine_.latest_snapshot();
    if (!snap) return "{}";
    auto st = state_copy();
    std::ostringstream ss;
    TimeSeriesStore::write_json(st, *snap, ss, redact_serials);
    return ss.str();
}

} // namespace ironsight
