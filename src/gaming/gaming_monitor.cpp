#include "hardware/providers.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <numeric>
#include <vector>

namespace ironsight {

struct GamingMonitor::Impl {
    std::deque<double> recent_ft_ms;
    static constexpr size_t kMaxWindow = 240;

    uint64_t prev_frames = 0;
    uint64_t prev_qpc = 0;
    uint64_t qpc_freq = 1;
    bool has_prev = false;

    bool recording = false;
    bool overlay_visible = false;
    uint64_t rec_start_ms = 0;
    std::string rec_title;
    std::vector<double> rec_frametimes_ms;
    double rec_cpu_sum = 0.0, rec_gpu_sum = 0.0, rec_temp_sum = 0.0, rec_pwr_sum = 0.0;
    uint64_t rec_samples = 0;
    uint32_t rec_stutters = 0;
    std::vector<GamingSessionSummary> past_sessions;

    std::string query_foreground_app() {
        HWND fg = GetForegroundWindow();
        if (!fg) return "Desktop";
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid == 0) return "Desktop";
        win::ScopedHandle hp(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!hp.valid()) {
            wchar_t title[128] = {};
            if (GetWindowTextW(fg, title, 128) > 0) return win::wide_to_utf8(title);
            return "PID " + std::to_string(pid);
        }
        wchar_t path[MAX_PATH] = {};
        DWORD len = MAX_PATH;
        if (QueryFullProcessImageNameW(hp.get(), 0, path, &len)) {
            std::string full = win::wide_to_utf8(path, static_cast<int>(len));
            auto pos = full.find_last_of("\\/");
            return (pos == std::string::npos) ? full : full.substr(pos + 1);
        }
        return "Application";
    }

    static double percentile(std::vector<double> sorted, double pct) {
        if (sorted.empty()) return 0.0;
        std::sort(sorted.begin(), sorted.end());
        double idx = (pct / 100.0) * static_cast<double>(sorted.size() - 1);
        size_t lo = static_cast<size_t>(std::floor(idx));
        size_t hi = std::min(sorted.size() - 1, lo + 1);
        double frac = idx - static_cast<double>(lo);
        return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
    }
};

GamingMonitor::GamingMonitor() : impl_(std::make_unique<Impl>()) {}
GamingMonitor::~GamingMonitor() = default;

void GamingMonitor::initialize() {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    impl_->qpc_freq = static_cast<uint64_t>(std::max<LONGLONG>(1, f.QuadPart));
}

void GamingMonitor::shutdown() {}

void GamingMonitor::poll(SensorEngine& engine, const FullSystemState& sys_state, GamingSnapshot& out_gaming) {
    out_gaming.capture_method = "DWM Composition Timing (Zero-Injection / Anti-Cheat Safe)";
    out_gaming.foreground_app = impl_->query_foreground_app();
    out_gaming.recording = impl_->recording;
    out_gaming.overlay_visible = impl_->overlay_visible;
    out_gaming.past_sessions = impl_->past_sessions;

    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof(ti);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti))) {
        out_gaming.active = true;
        double frame_ms = 0.0;
        if (impl_->has_prev && ti.qpcVBlank > impl_->prev_qpc && ti.cFramesDisplayed > impl_->prev_frames) {
            double dt_ms = static_cast<double>(ti.qpcVBlank - impl_->prev_qpc) * 1000.0 / static_cast<double>(impl_->qpc_freq);
            uint64_t df = ti.cFramesDisplayed - impl_->prev_frames;
            if (df > 0 && dt_ms > 0.5) {
                frame_ms = std::clamp(dt_ms / static_cast<double>(df), 1.0, 250.0);
            }
        } else if (ti.qpcRefreshPeriod > 0) {
            frame_ms = static_cast<double>(ti.qpcRefreshPeriod) * 1000.0 / static_cast<double>(impl_->qpc_freq);
        }
        impl_->prev_frames = ti.cFramesDisplayed;
        impl_->prev_qpc = ti.qpcVBlank;
        impl_->has_prev = true;

        if (frame_ms > 0.5) {
            impl_->recent_ft_ms.push_back(frame_ms);
            while (impl_->recent_ft_ms.size() > Impl::kMaxWindow) impl_->recent_ft_ms.pop_front();

            out_gaming.current_frametime_ms = frame_ms;
            out_gaming.current_fps = 1000.0 / frame_ms;

            std::vector<double> vals(impl_->recent_ft_ms.begin(), impl_->recent_ft_ms.end());
            double avg_ft = std::accumulate(vals.begin(), vals.end(), 0.0) / static_cast<double>(vals.size());
            double p95 = Impl::percentile(vals, 95.0);
            double p99 = Impl::percentile(vals, 99.0);
            double p999 = Impl::percentile(vals, 99.9);
            double min_ft = *std::min_element(vals.begin(), vals.end());
            double max_ft = *std::max_element(vals.begin(), vals.end());

            out_gaming.avg_fps = (avg_ft > 0.1) ? (1000.0 / avg_ft) : 0.0;
            out_gaming.max_fps = (min_ft > 0.1) ? (1000.0 / min_ft) : 0.0;
            out_gaming.min_fps = (max_ft > 0.1) ? (1000.0 / max_ft) : 0.0;
            out_gaming.low_1pct_fps = (p99 > 0.1) ? (1000.0 / p99) : 0.0;
            out_gaming.low_01pct_fps = (p999 > 0.1) ? (1000.0 / p999) : 0.0;
            out_gaming.p95_frametime_ms = p95;
            out_gaming.p99_frametime_ms = p99;

            uint32_t stutters = 0;
            for (double v : vals) {
                if (v > avg_ft * 1.8 && v > 25.0) stutters++;
            }
            out_gaming.stutter_spikes = stutters;
            out_gaming.recent_frametimes_ms = std::move(vals);

            double gpu_pwr = (!sys_state.gpus.empty() && sys_state.gpus[0].power_valid) ? sys_state.gpus[0].power_w : 0.0;
            if (gpu_pwr > 1.0) out_gaming.fps_per_watt = out_gaming.current_fps / gpu_pwr;

            if (impl_->recording) {
                impl_->rec_frametimes_ms.push_back(frame_ms);
                impl_->rec_cpu_sum += sys_state.cpu.package_load_percent;
                if (!sys_state.gpus.empty()) {
                    impl_->rec_gpu_sum += sys_state.gpus[0].gpu_util_percent;
                    if (sys_state.gpus[0].temp_valid) impl_->rec_temp_sum += sys_state.gpus[0].temp_c;
                    if (sys_state.gpus[0].power_valid) impl_->rec_pwr_sum += sys_state.gpus[0].power_w;
                }
                if (frame_ms > avg_ft * 1.8 && frame_ms > 25.0) impl_->rec_stutters++;
                impl_->rec_samples++;
            }

            engine.update_sensor("gaming.fps", "gaming0", "Frame Presentation", "Present Rate (FPS)",
                IS_CAT_GAMING, IS_UNIT_FPS, out_gaming.current_fps, "DWM Timing API", IS_MEAS_MEASURED);
            engine.update_sensor("gaming.frametime", "gaming0", "Frame Presentation", "Frame Time",
                IS_CAT_GAMING, IS_UNIT_MILLISECONDS, out_gaming.current_frametime_ms, "DWM Timing API", IS_MEAS_MEASURED);
        }
    }
}

void GamingMonitor::toggle_recording(const FullSystemState& /*sys_state*/, GamingSnapshot& out_gaming) {
    if (!impl_->recording) {
        impl_->recording = true;
        impl_->rec_start_ms = is_wall_time_ms();
        impl_->rec_title = impl_->query_foreground_app();
        impl_->rec_frametimes_ms.clear();
        impl_->rec_cpu_sum = impl_->rec_gpu_sum = impl_->rec_temp_sum = impl_->rec_pwr_sum = 0.0;
        impl_->rec_samples = 0;
        impl_->rec_stutters = 0;
    } else {
        impl_->recording = false;
        if (!impl_->rec_frametimes_ms.empty()) {
            GamingSessionSummary s;
            s.title = impl_->rec_title;
            s.start_wall_ms = impl_->rec_start_ms;
            s.duration_sec = (is_wall_time_ms() - impl_->rec_start_ms) / 1000ULL;
            double avg_ft = std::accumulate(impl_->rec_frametimes_ms.begin(), impl_->rec_frametimes_ms.end(), 0.0) /
                            static_cast<double>(impl_->rec_frametimes_ms.size());
            double p99 = Impl::percentile(impl_->rec_frametimes_ms, 99.0);
            double p999 = Impl::percentile(impl_->rec_frametimes_ms, 99.9);
            double min_ft = *std::min_element(impl_->rec_frametimes_ms.begin(), impl_->rec_frametimes_ms.end());
            double max_ft = *std::max_element(impl_->rec_frametimes_ms.begin(), impl_->rec_frametimes_ms.end());
            s.avg_frametime_ms = avg_ft;
            s.p99_frametime_ms = p99;
            s.avg_fps = 1000.0 / std::max(avg_ft, 0.1);
            s.max_fps = 1000.0 / std::max(min_ft, 0.1);
            s.min_fps = 1000.0 / std::max(max_ft, 0.1);
            s.low_1pct_fps = 1000.0 / std::max(p99, 0.1);
            s.low_01pct_fps = 1000.0 / std::max(p999, 0.1);
            s.stutter_count = impl_->rec_stutters;
            double n = static_cast<double>(std::max<uint64_t>(1, impl_->rec_samples));
            s.avg_cpu_util = impl_->rec_cpu_sum / n;
            s.avg_gpu_util = impl_->rec_gpu_sum / n;
            s.avg_gpu_temp_c = impl_->rec_temp_sum / n;
            s.avg_power_w = impl_->rec_pwr_sum / n;
            s.fps_per_watt = (s.avg_power_w > 1.0) ? (s.avg_fps / s.avg_power_w) : 0.0;
            if (s.avg_gpu_util > 92.0 && s.avg_cpu_util < 65.0) s.bottleneck_note = "GPU-bound (healthy GPU utilization)";
            else if (s.avg_cpu_util > 85.0 && s.avg_gpu_util < 80.0) s.bottleneck_note = "Potential CPU bottleneck";
            else s.bottleneck_note = "Balanced / V-Sync limited";
            impl_->past_sessions.insert(impl_->past_sessions.begin(), std::move(s));
            if (impl_->past_sessions.size() > 12) impl_->past_sessions.pop_back();
        }
    }
    out_gaming.recording = impl_->recording;
    out_gaming.past_sessions = impl_->past_sessions;
}

void GamingMonitor::set_overlay_visible(bool visible, GamingSnapshot& out_gaming) {
    impl_->overlay_visible = visible;
    out_gaming.overlay_visible = visible;
}

} // namespace ironsight
