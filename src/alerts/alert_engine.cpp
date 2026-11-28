#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <cstdio>

namespace ironsight {

AlertEngine::AlertEngine() {
    load_default_rules();
}

void AlertEngine::load_default_rules() {
    std::lock_guard<std::mutex> lock(mutex_);
    rules_.clear();
    rules_.push_back(AlertRule{"rule.cpu.util", "High Sustained CPU Load", "cpu.load.total", true, 95.0, 5.0, 10, 120, IS_SEV_WARNING, true, false, true});
    rules_.push_back(AlertRule{"rule.cpu.temp", "High CPU Temperature", "cpu.temp.package", true, 90.0, 3.0, 5, 120, IS_SEV_CRITICAL, true, false, true});
    rules_.push_back(AlertRule{"rule.gpu.temp", "High GPU Temperature", "gpu.0.temp", true, 85.0, 3.0, 5, 120, IS_SEV_WARNING, true, false, true});
    rules_.push_back(AlertRule{"rule.mem.load", "High Memory Pressure", "mem.pressure", true, 90.0, 4.0, 10, 180, IS_SEV_WARNING, true, false, true});
    rules_.push_back(AlertRule{"rule.disk.temp", "High NVMe/Disk Temperature", "disk.0.temp", true, 70.0, 3.0, 10, 300, IS_SEV_WARNING, true, false, true});
    rules_.push_back(AlertRule{"rule.bat.low", "Low Battery Charge", "battery.charge", false, 15.0, 3.0, 5, 300, IS_SEV_WARNING, true, false, true});
}

std::vector<AlertRule> AlertEngine::rules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return rules_;
}

void AlertEngine::set_rule_enabled(const std::string& id, bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& r : rules_) {
        if (r.id == id) {
            r.enabled = enabled;
            if (!enabled) { r.active = false; r.condition_start_us = 0; }
        }
    }
}

void AlertEngine::set_rule_threshold(const std::string& id, double threshold) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& r : rules_) {
        if (r.id == id) r.threshold = threshold;
    }
}

void AlertEngine::add_rule(const AlertRule& rule) {
    std::lock_guard<std::mutex> lock(mutex_);
    rules_.push_back(rule);
}

void AlertEngine::remove_rule(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::erase_if(rules_, [&](const AlertRule& r) { return r.id == id; });
}

std::vector<AlertEvent> AlertEngine::evaluate(const SensorSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AlertEvent> newly_fired;
    uint64_t now_us = is_monotonic_time_us();
    uint64_t now_ms = is_wall_time_ms();

    for (auto& r : rules_) {
        if (!r.enabled) continue;
        const SensorRecord* s = snapshot.find(r.sensor_id);
        if (!s || !s->has_value || s->quality == IS_QUALITY_UNAVAILABLE) continue;

        bool breached = r.greater_than ? (s->current >= r.threshold) : (s->current <= r.threshold);
        bool cleared = r.greater_than ? (s->current <= (r.threshold - r.hysteresis))
                                      : (s->current >= (r.threshold + r.hysteresis));

        if (breached) {
            if (r.condition_start_us == 0) r.condition_start_us = now_us;
            uint64_t held_sec = (now_us - r.condition_start_us) / 1000000ULL;
            uint64_t since_last_sec = (r.last_triggered_us == 0) ? 999999ULL : ((now_us - r.last_triggered_us) / 1000000ULL);
            if (held_sec >= r.duration_sec && since_last_sec >= r.cooldown_sec) {
                r.active = true;
                r.last_triggered_us = now_us;
                char msg[192];
                std::snprintf(msg, sizeof(msg), "%s: %s is %.1f %s (threshold %.1f %s)",
                              r.name.c_str(), s->name.c_str(), s->current, SensorEngine::unit_to_string(s->unit),
                              r.threshold, SensorEngine::unit_to_string(s->unit));
                AlertEvent ev{now_ms, r.name, r.sensor_id, s->current, r.threshold, r.severity, msg};
                history_.insert(history_.begin(), ev);
                if (history_.size() > 100) history_.pop_back();
                newly_fired.push_back(ev);
#ifdef _WIN32
                if (r.sound_enabled) MessageBeep(MB_ICONWARNING);
#endif
            }
        } else if (cleared) {
            r.active = false;
            r.condition_start_us = 0;
        }
    }
    return newly_fired;
}

std::vector<AlertEvent> AlertEngine::history() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return history_;
}

size_t AlertEngine::active_alert_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t c = 0;
    for (const auto& r : rules_) if (r.active) c++;
    return c;
}

} // namespace ironsight
