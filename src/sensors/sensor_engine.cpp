#include "ironsight/sensor.hpp"
#include "ironsight/hw_lowlevel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace ironsight {

void SensorRecord::push_sample(double val, uint64_t mono_us, uint64_t wall_ms) {
    if (!std::isfinite(val)) return;
    current = val;
    if (!has_value) {
        min_val = val;
        max_val = val;
        sum_val = val;
        sample_count = 1;
        avg_val = val;
        has_value = true;
    } else {
        if (val < min_val) min_val = val;
        if (val > max_val) max_val = val;
        sum_val += val;
        sample_count++;
        avg_val = sum_val / static_cast<double>(sample_count);
    }
    last_update_us = mono_us;
    last_update_wall_ms = wall_ms;

    history[history_head] = SensorSamplePoint{wall_ms, val};
    history_head = (history_head + 1) % kSensorHistoryCapacity;
    if (history_count < kSensorHistoryCapacity) history_count++;
}

void SensorRecord::reset_stats() {
    if (has_value) {
        min_val = current;
        max_val = current;
        avg_val = current;
        sum_val = current;
        sample_count = 1;
    } else {
        min_val = max_val = avg_val = sum_val = 0.0;
        sample_count = 0;
    }
}

std::vector<SensorSamplePoint> SensorRecord::copy_history() const {
    std::vector<SensorSamplePoint> out;
    out.reserve(history_count);
    size_t start = (history_head + kSensorHistoryCapacity - history_count) % kSensorHistoryCapacity;
    for (size_t i = 0; i < history_count; ++i) {
        out.push_back(history[(start + i) % kSensorHistoryCapacity]);
    }
    return out;
}

const SensorRecord* SensorSnapshot::find(const std::string& id) const {
    if (!index_by_id) return nullptr;
    auto it = index_by_id->find(id);
    if (it == index_by_id->end() || it->second >= sensors.size()) return nullptr;
    return &sensors[it->second];
}

SensorEngine::SensorEngine() {
    records_.reserve(96);
    shared_index_ = std::make_shared<const SensorIndexMap>();
    auto empty = std::make_shared<SensorSnapshot>();
    empty->index_by_id = shared_index_;
    snapshot_ = empty;
}

SensorEngine::~SensorEngine() {
    stop_background_polling();
}

void SensorEngine::register_provider(std::shared_ptr<ISensorProvider> provider) {
    if (!provider) return;
    try {
        provider->initialize();
    } catch (...) {
        std::lock_guard<std::mutex> mlock(metrics_mutex_);
        metrics_.provider_fault_count++;
    }
    std::lock_guard<std::mutex> lock(data_mutex_);
    providers_.push_back(std::move(provider));
}

void SensorEngine::update_sensor(
    const std::string& id,
    const std::string& hardware_id,
    const std::string& group_name,
    const std::string& name,
    IsSensorCategory category,
    IsSensorUnit unit,
    double value,
    const std::string& source,
    IsMeasurementType meas_type,
    IsSensorQuality quality,
    const std::string& error_state) {
    uint64_t mono_us = is_monotonic_time_us();
    uint64_t wall_ms = is_wall_time_ms();

    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = index_by_id_.find(id);
    if (it == index_by_id_.end()) {
        SensorRecord rec;
        rec.id = id;
        rec.hardware_id = hardware_id;
        rec.group_name = group_name;
        rec.name = name;
        rec.category = category;
        rec.unit = unit;
        rec.source = source;
        rec.measurement_type = meas_type;
        rec.quality = quality;
        rec.error_state = error_state;
        rec.polling_interval_ms = interval_ms_.load();
        rec.push_sample(value, mono_us, wall_ms);
        index_by_id_[id] = records_.size();
        index_dirty_ = true;
        records_.push_back(std::move(rec));
    } else {
        auto& rec = records_[it->second];
        rec.hardware_id = hardware_id;
        rec.group_name = group_name;
        rec.name = name;
        rec.category = category;
        rec.unit = unit;
        rec.source = source;
        rec.measurement_type = meas_type;
        rec.quality = quality;
        rec.error_state = error_state;
        rec.polling_interval_ms = interval_ms_.load();
        rec.push_sample(value, mono_us, wall_ms);
    }
}

void SensorEngine::register_unavailable_sensor(
    const std::string& id,
    const std::string& hardware_id,
    const std::string& group_name,
    const std::string& name,
    IsSensorCategory category,
    IsSensorUnit unit,
    const std::string& source,
    IsMeasurementType meas_type,
    const std::string& reason) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = index_by_id_.find(id);
    if (it == index_by_id_.end()) {
        SensorRecord rec;
        rec.id = id;
        rec.hardware_id = hardware_id;
        rec.group_name = group_name;
        rec.name = name;
        rec.category = category;
        rec.unit = unit;
        rec.source = source;
        rec.measurement_type = meas_type;
        rec.quality = IS_QUALITY_UNAVAILABLE;
        rec.error_state = reason;
        rec.has_value = false;
        index_by_id_[id] = records_.size();
        index_dirty_ = true;
        records_.push_back(std::move(rec));
    } else {
        auto& rec = records_[it->second];
        rec.quality = IS_QUALITY_UNAVAILABLE;
        rec.measurement_type = meas_type;
        rec.error_state = reason;
    }
}

void SensorEngine::poll_once() {
    uint64_t poll_start_us = is_monotonic_time_us();

    std::vector<std::shared_ptr<ISensorProvider>> prov_copy;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        prov_copy = providers_;
    }

    if (hw_change_pending_.exchange(false)) {
        for (auto& p : prov_copy) {
            try { p->on_hardware_change(); } catch (...) {}
        }
    }

    std::vector<std::pair<std::string, uint64_t>> timings;
    timings.reserve(prov_copy.size());
    uint64_t faults_this_cycle = 0;

    for (auto& p : prov_copy) {
        uint64_t pt0 = is_monotonic_time_us();
        try {
            p->poll(*this);
        } catch (...) {
            // Fault isolation: one misbehaving provider/driver must never terminate monitoring.
            faults_this_cycle++;
        }
        uint64_t pt_us = is_monotonic_time_us() - pt0;
        timings.emplace_back(p->provider_name(), pt_us);
    }

    uint64_t now_us = is_monotonic_time_us();
    uint64_t stale_limit_us = static_cast<uint64_t>(std::max<uint32_t>(interval_ms_.load(), 1000u)) * 5000ULL;

    std::shared_ptr<const SensorSnapshot> published;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        for (auto& rec : records_) {
            if (rec.has_value && rec.quality == IS_QUALITY_GOOD && (now_us - rec.last_update_us) > stale_limit_us) {
                rec.quality = IS_QUALITY_STALE;
            }
        }
        publish_snapshot_locked();
        published = latest_snapshot();
    }

    uint64_t total_us = is_monotonic_time_us() - poll_start_us;
    {
        std::lock_guard<std::mutex> mlock(metrics_mutex_);
        metrics_.total_polls++;
        metrics_.last_poll_duration_us = total_us;
        total_poll_us_accum_ += total_us;
        metrics_.avg_poll_duration_us = total_poll_us_accum_ / metrics_.total_polls;
        if (total_us > metrics_.max_poll_duration_us) metrics_.max_poll_duration_us = total_us;
        metrics_.provider_fault_count += faults_this_cycle;
        metrics_.provider_last_us = std::move(timings);
    }

    std::vector<SnapshotCallback> subs;
    {
        std::lock_guard<std::mutex> lock(sub_mutex_);
        subs = subscribers_;
    }
    for (auto& cb : subs) {
        try { cb(published); } catch (...) {}
    }
}

void SensorEngine::publish_snapshot_locked() {
    // Rebuild the immutable index map only when new sensors are added (zero hash-map
    // allocations in the steady-state polling hot path).
    if (index_dirty_) {
        shared_index_ = std::make_shared<const SensorIndexMap>(index_by_id_);
        index_dirty_ = false;
    }
    auto snap = std::make_shared<SensorSnapshot>();
    snap->sequence = ++sequence_;
    snap->timestamp_mono_us = is_monotonic_time_us();
    snap->timestamp_wall_ms = is_wall_time_ms();
    snap->sensors = records_;
    snap->index_by_id = shared_index_;
    std::lock_guard<std::mutex> slock(snap_mutex_);
    snapshot_ = std::move(snap);
}

void SensorEngine::start_background_polling() {
    if (running_.exchange(true)) return;
    worker_thread_ = std::make_unique<std::thread>(&SensorEngine::worker_loop, this);
}

void SensorEngine::stop_background_polling() {
    if (!running_.exchange(false)) return;
    if (worker_thread_ && worker_thread_->joinable()) {
        worker_thread_->join();
    }
    worker_thread_.reset();
}

void SensorEngine::worker_loop() {
    while (running_.load()) {
        uint64_t t0 = is_monotonic_time_us();
        poll_once();
        uint32_t target_ms = interval_ms_.load();
        if (low_power_.load()) {
            target_ms = std::max<uint32_t>(target_ms * 3u, 3000u);
        }
        uint64_t elapsed_ms = (is_monotonic_time_us() - t0) / 1000ULL;
        uint64_t sleep_ms = (elapsed_ms < target_ms) ? (target_ms - elapsed_ms) : 50ULL;
        uint64_t slept = 0;
        // Interruptible sleep in 50 ms quanta so shutdown completes promptly without spinning.
        while (running_.load() && slept < sleep_ms) {
            uint64_t chunk = std::min<uint64_t>(50, sleep_ms - slept);
            std::this_thread::sleep_for(std::chrono::milliseconds(chunk));
            slept += chunk;
        }
    }
}

void SensorEngine::set_polling_interval_ms(uint32_t ms) {
    interval_ms_.store(std::clamp<uint32_t>(ms, 250u, 10000u));
}

uint32_t SensorEngine::polling_interval_ms() const {
    return interval_ms_.load();
}

void SensorEngine::set_low_power_mode(bool enabled) {
    low_power_.store(enabled);
}

void SensorEngine::notify_hardware_change() {
    hw_change_pending_.store(true);
}

void SensorEngine::reset_all_stats() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (auto& r : records_) r.reset_stats();
    publish_snapshot_locked();
}

void SensorEngine::toggle_favorite(const std::string& id) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = index_by_id_.find(id);
    if (it != index_by_id_.end()) {
        records_[it->second].favorite = !records_[it->second].favorite;
        publish_snapshot_locked();
    }
}

void SensorEngine::toggle_hidden(const std::string& id) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = index_by_id_.find(id);
    if (it != index_by_id_.end()) {
        records_[it->second].hidden = !records_[it->second].hidden;
        publish_snapshot_locked();
    }
}

void SensorEngine::set_custom_name(const std::string& id, const std::string& custom_name) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = index_by_id_.find(id);
    if (it != index_by_id_.end()) {
        records_[it->second].custom_name = custom_name;
        publish_snapshot_locked();
    }
}

std::shared_ptr<const SensorSnapshot> SensorEngine::latest_snapshot() const {
    std::lock_guard<std::mutex> lock(snap_mutex_);
    return snapshot_;
}

EngineMetrics SensorEngine::metrics() const {
    std::lock_guard<std::mutex> lock(metrics_mutex_);
    return metrics_;
}

void SensorEngine::add_subscriber(SnapshotCallback cb) {
    std::lock_guard<std::mutex> lock(sub_mutex_);
    subscribers_.push_back(std::move(cb));
}

const char* SensorEngine::unit_to_string(IsSensorUnit unit, bool fahrenheit) {
    switch (unit) {
        case IS_UNIT_NONE: return "";
        case IS_UNIT_PERCENT: return "%";
        case IS_UNIT_CELSIUS: return fahrenheit ? "\xC2\xB0""F" : "\xC2\xB0""C";
        case IS_UNIT_MHZ: return "MHz";
        case IS_UNIT_GHZ: return "GHz";
        case IS_UNIT_MTS: return "MT/s";
        case IS_UNIT_VOLT: return "V";
        case IS_UNIT_MILLIVOLT: return "mV";
        case IS_UNIT_WATT: return "W";
        case IS_UNIT_MILLIWATT: return "mW";
        case IS_UNIT_MILLIWATT_HOUR: return "mWh";
        case IS_UNIT_RPM: return "RPM";
        case IS_UNIT_BYTES: return "B";
        case IS_UNIT_MEGABYTES: return "MB";
        case IS_UNIT_GIGABYTES: return "GB";
        case IS_UNIT_MB_PER_SEC: return "MB/s";
        case IS_UNIT_GB_PER_SEC: return "GB/s";
        case IS_UNIT_MBPS: return "Mbps";
        case IS_UNIT_IOPS: return "IOPS";
        case IS_UNIT_MILLISECONDS: return "ms";
        case IS_UNIT_MICROSECONDS: return "us";
        case IS_UNIT_NANOSECONDS: return "ns";
        case IS_UNIT_FPS: return "FPS";
        case IS_UNIT_COUNT: return "";
        case IS_UNIT_HOURS: return "hrs";
        case IS_UNIT_SECONDS: return "s";
        case IS_UNIT_DBM: return "dBm";
        default: return "";
    }
}

const char* SensorEngine::category_to_string(IsSensorCategory cat) {
    switch (cat) {
        case IS_CAT_SYSTEM: return "System";
        case IS_CAT_CPU: return "Processor";
        case IS_CAT_GPU: return "Graphics";
        case IS_CAT_MEMORY: return "Memory";
        case IS_CAT_STORAGE: return "Storage";
        case IS_CAT_MOTHERBOARD: return "Motherboard";
        case IS_CAT_COOLING: return "Cooling";
        case IS_CAT_POWER: return "Power";
        case IS_CAT_BATTERY: return "Battery";
        case IS_CAT_NETWORK: return "Network";
        case IS_CAT_GAMING: return "Gaming";
        case IS_CAT_PLUGIN: return "Plugin";
        default: return "Other";
    }
}

const char* SensorEngine::measurement_type_to_string(IsMeasurementType t) {
    switch (t) {
        case IS_MEAS_MEASURED: return "Measured";
        case IS_MEAS_CALCULATED: return "Calculated";
        case IS_MEAS_ESTIMATED: return "Estimated";
        case IS_MEAS_PRIVILEGED_REQ: return "Privileged Req";
        case IS_MEAS_UNSUPPORTED: return "Unsupported";
        default: return "Unknown";
    }
}

const char* SensorEngine::quality_to_string(IsSensorQuality q) {
    switch (q) {
        case IS_QUALITY_GOOD: return "OK";
        case IS_QUALITY_DEGRADED: return "Degraded";
        case IS_QUALITY_STALE: return "Stale";
        case IS_QUALITY_UNAVAILABLE: return "N/A";
        default: return "Unknown";
    }
}

double SensorEngine::convert_value(double val, IsSensorUnit unit, bool fahrenheit) {
    if (unit == IS_UNIT_CELSIUS && fahrenheit) {
        return val * 9.0 / 5.0 + 32.0;
    }
    return val;
}

std::string SensorEngine::format_value(double val, IsSensorUnit unit, bool fahrenheit) {
    double v = convert_value(val, unit, fahrenheit);
    char buf[64];
    switch (unit) {
        case IS_UNIT_MHZ:
        case IS_UNIT_RPM:
        case IS_UNIT_IOPS:
        case IS_UNIT_COUNT:
        case IS_UNIT_HOURS:
        case IS_UNIT_MILLIVOLT:
        case IS_UNIT_MILLIWATT:
        case IS_UNIT_MILLIWATT_HOUR:
        case IS_UNIT_MTS:
            std::snprintf(buf, sizeof(buf), "%.0f", v);
            break;
        case IS_UNIT_VOLT:
            std::snprintf(buf, sizeof(buf), "%.3f", v);
            break;
        case IS_UNIT_GIGABYTES:
        case IS_UNIT_GB_PER_SEC:
        case IS_UNIT_MILLISECONDS:
        case IS_UNIT_NANOSECONDS:
            std::snprintf(buf, sizeof(buf), "%.2f", v);
            break;
        default:
            std::snprintf(buf, sizeof(buf), "%.1f", v);
            break;
    }
    return std::string(buf);
}

} // namespace ironsight
