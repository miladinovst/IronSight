#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ironsight {

void IntelligenceEngine::MetricBaseline::update(double x) {
    if (!std::isfinite(x)) return;
    count++;
    if (count == 1) {
        mean = x;
        ema = x;
        m2 = 0.0;
    } else {
        double delta = x - mean;
        mean += delta / static_cast<double>(count);
        double delta2 = x - mean;
        m2 += delta * delta2;
        double prev_ema = ema;
        ema = 0.15 * x + 0.85 * ema;
        slope_per_min = (ema - prev_ema) * 60.0;
    }
}

double IntelligenceEngine::MetricBaseline::stddev() const {
    if (count < 2) return 0.0;
    return std::sqrt(m2 / static_cast<double>(count - 1));
}

IntelligenceEngine::IntelligenceEngine() = default;

void IntelligenceEngine::ingest(const FullSystemState& state, const SensorSnapshot& sensors) {
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t now_ms = is_wall_time_ms();

    for (const auto& s : sensors.sensors) {
        if (!s.has_value || s.id.rfind("cpu.core.", 0) == 0) continue;
        baselines_[s.id].update(s.current);
    }

    /* Track top process memory growth for local leak heuristic */
    for (size_t i = 0; i < std::min<size_t>(state.processes.size(), 24); ++i) {
        const auto& p = state.processes[i];
        if (p.private_bytes < 100ULL * 1024 * 1024) continue;
        auto& hist = proc_mem_history_[p.pid];
        hist.push_back(static_cast<double>(p.private_bytes) / (1024.0 * 1024.0));
        if (hist.size() > 60) hist.erase(hist.begin());
    }

    insights_.clear();

    /* 1. GPU Power-Limited vs Thermal-Limited Workload Correlation */
    for (const auto& g : state.gpus) {
        if (g.power_valid && g.power_limit_w > 10.0) {
            double pwr_ratio = 100.0 * g.power_w / g.power_limit_w;
            if (pwr_ratio >= 92.0 || g.power_throttling) {
                char ev[128];
                std::snprintf(ev, sizeof(ev), "%.1f W / %.0f W (%.0f%% of board power limit) at %.0f%% GPU load",
                              g.power_w, g.power_limit_w, pwr_ratio, g.gpu_util_percent);
                insights_.push_back(IntelligenceInsight{
                    "Power Efficiency",
                    g.name + " is operating at its power budget ceiling",
                    "GPU clock scaling is constrained primarily by board power limit rather than temperature.",
                    ev, 0.90, now_ms
                });
            }
        }
        if (g.temp_valid && g.fan_valid && g.gpu_util_percent < 15.0 && g.temp_c > 55.0) {
            char ev[128];
            std::snprintf(ev, sizeof(ev), "Idle Temp: %.1f C | Fan: %.0f%% | GPU Load: %.0f%%",
                          g.temp_c, g.fan_percent, g.gpu_util_percent);
            insights_.push_back(IntelligenceInsight{
                "Cooling Efficiency",
                "Elevated idle GPU temperature detected",
                "GPU is idling above 55 C; this is often normal for zero-RPM fan modes or multi-monitor high memory clock states.",
                ev, 0.72, now_ms
            });
        }
    }

    /* 2. CPU Statistical Anomaly (Z-Score) */
    auto it_cpu = baselines_.find("cpu.load.total");
    if (it_cpu != baselines_.end() && it_cpu->second.count >= 20) {
        double sd = it_cpu->second.stddev();
        double cur = state.cpu.package_load_percent;
        if (sd > 2.0 && (cur - it_cpu->second.mean) > 2.5 * sd && cur > 40.0) {
            char ev[128];
            std::snprintf(ev, sizeof(ev), "Current: %.1f%% vs Session Baseline: %.1f%% +/- %.1f%%",
                          cur, it_cpu->second.mean, sd);
            insights_.push_back(IntelligenceInsight{
                "Workload Anomaly",
                "CPU utilization spiked significantly above session baseline",
                "Detected a >2.5 sigma surge in processor activity compared to the observed rolling baseline.",
                ev, 0.84, now_ms
            });
        }
    }

    /* 3. Memory Leak Slope Detection (monotonic growth over >=25 samples) */
    for (const auto& p : state.processes) {
        auto it = proc_mem_history_.find(p.pid);
        if (it == proc_mem_history_.end() || it->second.size() < 25) continue;
        const auto& v = it->second;
        double delta_mb = v.back() - v.front();
        int rising = 0;
        for (size_t k = 1; k < v.size(); ++k) {
            if (v[k] >= v[k - 1] - 0.1) rising++;
        }
        double rise_ratio = static_cast<double>(rising) / static_cast<double>(v.size() - 1);
        if (delta_mb > 64.0 && rise_ratio > 0.85) {
            char ev[128];
            std::snprintf(ev, sizeof(ev), "PID %u (%s) grew +%.1f MB over %zu samples (now %.0f MB)",
                          p.pid, p.name.c_str(), delta_mb, v.size(), v.back());
            insights_.push_back(IntelligenceInsight{
                "Memory Trend",
                "Monotonic memory growth observed in " + p.name,
                "Private working set increased consistently across recent samples; monitor for potential memory leak.",
                ev, 0.78, now_ms
            });
            break;
        }
    }

    /* 4. Storage Endurance Context */
    for (const auto& d : state.storage.drives) {
        if (d.smart_valid && d.power_on_hours > 100 && d.total_host_writes_gb > 100.0) {
            double gb_per_day = (d.total_host_writes_gb / static_cast<double>(d.power_on_hours)) * 24.0;
            char ev[144];
            std::snprintf(ev, sizeof(ev), "%.1f TB written over %llu power-on hrs (~%.1f GB/day) | Endurance used: %u%%",
                          d.total_host_writes_gb / 1024.0, static_cast<unsigned long long>(d.power_on_hours),
                          gb_per_day, d.percentage_used);
            insights_.push_back(IntelligenceInsight{
                "Storage Endurance",
                d.model + " write workload profile",
                "Calculated average daily write rate from NVMe SMART cumulative host writes and power-on hours.",
                ev, 0.95, now_ms
            });
        }
    }

    /* 5. Baseline summary insight so user always sees explainable statistical context */
    if (it_cpu != baselines_.end() && it_cpu->second.count >= 2) {
        char ev[160];
        std::snprintf(ev, sizeof(ev), "Samples: %llu | CPU Mean: %.1f%% (EMA %.1f%%) | RAM Load: %.1f%% | Effective Boost: %.0f MHz",
                      static_cast<unsigned long long>(it_cpu->second.count),
                      it_cpu->second.mean, it_cpu->second.ema,
                      state.memory.load_percent, state.cpu.effective_clock_mhz);
        insights_.push_back(IntelligenceInsight{
            "Session Baseline",
            "Local statistical baseline active (100% offline)",
            "IronSight continuously models Welford mean/variance, EMA trends, and workload correlations locally without cloud services.",
            ev, 1.0, now_ms
        });
    }
}

std::vector<IntelligenceInsight> IntelligenceEngine::current_insights() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return insights_;
}

} // namespace ironsight
