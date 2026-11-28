#pragma once

#include "ironsight/types.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ironsight {

/** Fixed capacity of the per-sensor in-memory ring buffer (5 min at 1 Hz). */
constexpr size_t kSensorHistoryCapacity = 300;

struct SensorSamplePoint {
    uint64_t timestamp_ms = 0;
    double value = 0.0;
};

/**
 * Single telemetry channel with running summary statistics and an inline ring
 * buffer to avoid per-sample heap allocations on the hot polling path.
 */
struct SensorRecord {
    std::string id;
    std::string hardware_id;
    std::string group_name;
    std::string name;
    std::string custom_name;
    std::string source;
    std::string error_state;

    IsSensorCategory category = IsSensorCategory::IS_CAT_SYSTEM;
    IsSensorUnit unit = IsSensorUnit::IS_UNIT_NONE;
    IsMeasurementType measurement_type = IsMeasurementType::IS_MEAS_MEASURED;
    IsSensorQuality quality = IsSensorQuality::IS_QUALITY_GOOD;

    double current = 0.0;
    double min_val = 0.0;
    double max_val = 0.0;
    double avg_val = 0.0;
    double sum_val = 0.0;
    uint64_t sample_count = 0;

    uint64_t last_update_us = 0;
    uint64_t last_update_wall_ms = 0;
    uint32_t polling_interval_ms = 1000;

    bool has_value = false;
    bool favorite = false;
    bool hidden = false;
    bool pinned = false;
    uint32_t custom_color = 0;

    std::array<SensorSamplePoint, kSensorHistoryCapacity> history{};
    size_t history_head = 0;
    size_t history_count = 0;

    void push_sample(double val, uint64_t mono_us, uint64_t wall_ms);
    void reset_stats();
    std::vector<SensorSamplePoint> copy_history() const;
};

using SensorIndexMap = std::unordered_map<std::string, size_t>;

/**
 * Immutable point-in-time view of all sensors published to UI and API readers.
 * Readers hold a shared_ptr and never contend with hardware polling locks.
 * The ID-to-index map is shared across snapshots whenever sensor topology is unchanged.
 */
struct SensorSnapshot {
    uint64_t sequence = 0;
    uint64_t timestamp_wall_ms = 0;
    uint64_t timestamp_mono_us = 0;
    std::vector<SensorRecord> sensors;
    std::shared_ptr<const SensorIndexMap> index_by_id;

    const SensorRecord* find(const std::string& id) const;
};

/** Self-instrumentation metrics for measuring engine overhead and provider latency. */
struct EngineMetrics {
    uint64_t total_polls = 0;
    uint64_t last_poll_duration_us = 0;
    uint64_t avg_poll_duration_us = 0;
    uint64_t max_poll_duration_us = 0;
    uint64_t provider_fault_count = 0;
    std::vector<std::pair<std::string, uint64_t>> provider_last_us;
};

/**
 * Hardware telemetry provider contract.
 * Implementations are invoked sequentially on the polling thread and isolated
 * by SensorEngine so provider exceptions cannot crash the host application.
 */
class ISensorProvider {
public:
    virtual ~ISensorProvider() = default;
    virtual std::string provider_name() const = 0;
    virtual uint32_t default_interval_ms() const { return 1000; }
    virtual void initialize() {}
    virtual void poll(class SensorEngine& engine) = 0;
    virtual void on_hardware_change() {}
};

class SensorEngine {
public:
    SensorEngine();
    ~SensorEngine();

    SensorEngine(const SensorEngine&) = delete;
    SensorEngine& operator=(const SensorEngine&) = delete;

    void register_provider(std::shared_ptr<ISensorProvider> provider);
    void update_sensor(
        const std::string& id,
        const std::string& hardware_id,
        const std::string& group_name,
        const std::string& name,
        IsSensorCategory category,
        IsSensorUnit unit,
        double value,
        const std::string& source,
        IsMeasurementType meas_type = IS_MEAS_MEASURED,
        IsSensorQuality quality = IS_QUALITY_GOOD,
        const std::string& error_state = "");

    void register_unavailable_sensor(
        const std::string& id,
        const std::string& hardware_id,
        const std::string& group_name,
        const std::string& name,
        IsSensorCategory category,
        IsSensorUnit unit,
        const std::string& source,
        IsMeasurementType meas_type,
        const std::string& reason);

    void poll_once();
    void start_background_polling();
    void stop_background_polling();
    void set_polling_interval_ms(uint32_t ms);
    uint32_t polling_interval_ms() const;
    void set_low_power_mode(bool enabled);
    void notify_hardware_change();
    void reset_all_stats();
    void toggle_favorite(const std::string& id);
    void toggle_hidden(const std::string& id);
    void set_custom_name(const std::string& id, const std::string& custom_name);

    std::shared_ptr<const SensorSnapshot> latest_snapshot() const;
    EngineMetrics metrics() const;

    using SnapshotCallback = std::function<void(const std::shared_ptr<const SensorSnapshot>&)>;
    void add_subscriber(SnapshotCallback cb);

    static const char* unit_to_string(IsSensorUnit unit, bool fahrenheit = false);
    static const char* category_to_string(IsSensorCategory cat);
    static const char* measurement_type_to_string(IsMeasurementType t);
    static const char* quality_to_string(IsSensorQuality q);
    static double convert_value(double val, IsSensorUnit unit, bool fahrenheit);
    static std::string format_value(double val, IsSensorUnit unit, bool fahrenheit = false);

private:
    void publish_snapshot_locked();
    void worker_loop();

    mutable std::mutex data_mutex_;
    std::vector<std::shared_ptr<ISensorProvider>> providers_;
    std::vector<SensorRecord> records_;
    SensorIndexMap index_by_id_;
    std::shared_ptr<const SensorIndexMap> shared_index_;
    bool index_dirty_ = true;
    uint64_t sequence_ = 0;

    mutable std::mutex snap_mutex_;
    std::shared_ptr<const SensorSnapshot> snapshot_;

    mutable std::mutex metrics_mutex_;
    EngineMetrics metrics_;
    uint64_t total_poll_us_accum_ = 0;

    mutable std::mutex sub_mutex_;
    std::vector<SnapshotCallback> subscribers_;

    std::atomic<bool> running_{false};
    std::atomic<uint32_t> interval_ms_{1000};
    std::atomic<bool> low_power_{false};
    std::atomic<bool> hw_change_pending_{false};
    std::unique_ptr<std::thread> worker_thread_;
};

} // namespace ironsight
