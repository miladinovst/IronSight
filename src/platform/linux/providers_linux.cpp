#include "hardware/providers.hpp"
#include "ironsight/hw_lowlevel.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <ifaddrs.h>
#include <mntent.h>
#include <netdb.h>
#include <signal.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace ironsight {

namespace {

namespace fs = std::filesystem;

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

std::string read_file_str(const fs::path& p) {
    std::ifstream f(p);
    if (!f.is_open()) return {};
    std::string line;
    std::getline(f, line);
    return trim(line);
}

bool read_file_i64(const fs::path& p, int64_t& out) {
    std::string s = read_file_str(p);
    if (s.empty()) return false;
    try { out = std::stoll(s); return true; } catch (...) { return false; }
}

/* =========================== CPU MONITOR =========================== */
struct CpuTimes { uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0; };

} // namespace

struct CpuMonitor::Impl {
    IsCpuIdentity identity{};
    std::unordered_map<int, CpuTimes> prev_times;
};

CpuMonitor::CpuMonitor() : impl_(std::make_unique<Impl>()) {}
CpuMonitor::~CpuMonitor() = default;

void CpuMonitor::initialize(const IsSmbiosInfo&) {
    is_query_cpu_identity(&impl_->identity);
}

void CpuMonitor::poll(SensorEngine& engine, CpuSnapshot& out) {
    out.identity = impl_->identity;
    uint32_t nlog = std::max<uint32_t>(1u, impl_->identity.logical_processors);
    out.cores.resize(nlog);

    /* 1. Per-core & package utilization from /proc/stat */
    std::ifstream f("/proc/stat");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("cpu", 0) != 0) break;
        int idx = -1;
        if (line.size() > 3 && std::isdigit(static_cast<unsigned char>(line[3]))) {
            idx = std::atoi(line.c_str() + 3);
        } else if (line.size() > 3 && line[3] == ' ') {
            idx = -1;
        } else {
            continue;
        }
        CpuTimes cur{};
        std::istringstream is(line.substr(line.find(' ') + 1));
        is >> cur.user >> cur.nice >> cur.sys >> cur.idle >> cur.iowait >> cur.irq >> cur.softirq;

        auto it = impl_->prev_times.find(idx);
        if (it != impl_->prev_times.end()) {
            const auto& p = it->second;
            uint64_t d_user = (cur.user + cur.nice) - (p.user + p.nice);
            uint64_t d_sys = (cur.sys + cur.irq + cur.softirq) - (p.sys + p.irq + p.softirq);
            uint64_t d_idle = (cur.idle + cur.iowait) - (p.idle + p.iowait);
            uint64_t tot = d_user + d_sys + d_idle;
            if (tot > 0) {
                double u_pct = 100.0 * static_cast<double>(d_user) / static_cast<double>(tot);
                double k_pct = 100.0 * static_cast<double>(d_sys) / static_cast<double>(tot);
                double load = std::clamp(u_pct + k_pct, 0.0, 100.0);
                if (idx == -1) {
                    out.package_load_percent = load;
                    out.package_user_percent = u_pct;
                    out.package_kernel_percent = k_pct;
                } else if (static_cast<uint32_t>(idx) < nlog) {
                    out.cores[static_cast<size_t>(idx)].logical_index = static_cast<uint32_t>(idx);
                    out.cores[static_cast<size_t>(idx)].core_index = static_cast<uint32_t>(idx);
                    out.cores[static_cast<size_t>(idx)].load_percent = load;
                    out.cores[static_cast<size_t>(idx)].user_percent = u_pct;
                    out.cores[static_cast<size_t>(idx)].kernel_percent = k_pct;
                }
            }
        }
        impl_->prev_times[idx] = cur;
    }

    /* 2. Per-core frequency from sysfs cpufreq */
    double sum_mhz = 0.0, max_mhz = 0.0;
    uint32_t freq_cnt = 0;
    for (uint32_t i = 0; i < nlog; ++i) {
        out.cores[i].logical_index = i;
        int64_t khz = 0;
        fs::path fp = "/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/scaling_cur_freq";
        if (read_file_i64(fp, khz) && khz > 0) {
            double mhz = static_cast<double>(khz) / 1000.0;
            out.cores[i].current_mhz = mhz;
            sum_mhz += mhz;
            if (mhz > max_mhz) max_mhz = mhz;
            freq_cnt++;
        }
        int64_t mkhz = 0;
        if (read_file_i64("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/cpuinfo_max_freq", mkhz) && mkhz > 0) {
            out.cores[i].max_mhz = static_cast<double>(mkhz) / 1000.0;
        }
    }
    out.avg_clock_mhz = (freq_cnt > 0) ? (sum_mhz / freq_cnt) : static_cast<double>(impl_->identity.base_mhz);
    out.max_active_mhz = (max_mhz > 0.0) ? max_mhz : out.avg_clock_mhz;
    out.effective_clock_mhz = out.max_active_mhz;

    /* 3. Native Linux CPU temperature via /sys/class/hwmon (coretemp, k10temp, zenpower, acpitz — zero root needed!) */
    std::error_code ec;
    if (fs::exists("/sys/class/hwmon", ec)) {
        for (const auto& entry : fs::directory_iterator("/sys/class/hwmon", ec)) {
            std::string name = read_file_str(entry.path() / "name");
            if (name == "k10temp" || name == "coretemp" || name == "zenpower" || name == "acpitz" || name == "cpu_thermal") {
                int64_t mc = 0;
                if (read_file_i64(entry.path() / "temp1_input", mc) && mc > 1000 && mc < 130000) {
                    out.package_temp_c = static_cast<double>(mc) / 1000.0;
                    out.package_temp_valid = true;
                    out.temp_source = "Linux hwmon (" + name + ")";
                    if (out.package_temp_c >= 95.0) out.thermal_throttling = true;
                    break;
                }
            }
        }
    }

    /* 4. System uptime */
    std::ifstream uf("/proc/uptime");
    double up = 0.0;
    if (uf >> up) out.uptime_seconds = static_cast<uint64_t>(up);

    const std::string hw = impl_->identity.brand[0] ? impl_->identity.brand : "Processor";
    engine.update_sensor("cpu.load.total", "cpu0", hw, "Total CPU Utilization",
        IS_CAT_CPU, IS_UNIT_PERCENT, out.package_load_percent, "/proc/stat", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.load.kernel", "cpu0", hw, "Kernel Time",
        IS_CAT_CPU, IS_UNIT_PERCENT, out.package_kernel_percent, "/proc/stat", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.load.user", "cpu0", hw, "User Time",
        IS_CAT_CPU, IS_UNIT_PERCENT, out.package_user_percent, "/proc/stat", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.clock.effective", "cpu0", hw, "Effective Boost Clock",
        IS_CAT_CPU, IS_UNIT_MHZ, out.effective_clock_mhz, "sysfs cpufreq", IS_MEAS_MEASURED);
    engine.update_sensor("cpu.clock.average", "cpu0", hw, "Average Core Clock",
        IS_CAT_CPU, IS_UNIT_MHZ, out.avg_clock_mhz, "sysfs cpufreq", IS_MEAS_MEASURED);
    if (out.package_temp_valid) {
        engine.update_sensor("cpu.temp.package", "cpu0", hw, "CPU Package Temperature",
            IS_CAT_CPU, IS_UNIT_CELSIUS, out.package_temp_c, out.temp_source, IS_MEAS_MEASURED);
    } else {
        engine.register_unavailable_sensor("cpu.temp.package", "cpu0", hw, "CPU Package Temperature",
            IS_CAT_CPU, IS_UNIT_CELSIUS, "Linux hwmon", IS_MEAS_UNSUPPORTED,
            "No hwmon CPU thermal driver exposed (e.g. VM environment)");
    }
    engine.update_sensor("sys.uptime", "system", "System", "System Uptime",
        IS_CAT_SYSTEM, IS_UNIT_SECONDS, static_cast<double>(out.uptime_seconds), "/proc/uptime", IS_MEAS_MEASURED);
}

/* =========================== GPU MONITOR =========================== */
namespace {
using nvmlReturn_t = int;
using nvmlDevice_t = void*;
struct nvmlUtilization_t { unsigned int gpu; unsigned int memory; };
struct nvmlMemory_t { unsigned long long total; unsigned long long free; unsigned long long used; };

struct LinuxNvml {
    void* so = nullptr;
    bool ok = false;
    nvmlReturn_t (*Init_v2)() = nullptr;
    nvmlReturn_t (*Shutdown)() = nullptr;
    nvmlReturn_t (*DeviceGetCount_v2)(unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetHandleByIndex_v2)(unsigned int, nvmlDevice_t*) = nullptr;
    nvmlReturn_t (*DeviceGetName)(nvmlDevice_t, char*, unsigned int) = nullptr;
    nvmlReturn_t (*DeviceGetTemperature)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetFanSpeed)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPowerUsage)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPowerManagementLimit)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetUtilizationRates)(nvmlDevice_t, nvmlUtilization_t*) = nullptr;
    nvmlReturn_t (*DeviceGetClockInfo)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetMemoryInfo)(nvmlDevice_t, nvmlMemory_t*) = nullptr;
    nvmlReturn_t (*SystemGetDriverVersion)(char*, unsigned int) = nullptr;

    void load() {
        so = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
        if (!so) so = dlopen("libnvidia-ml.so", RTLD_LAZY);
        if (!so) return;
        auto sym = [this](auto& fn, const char* n) { fn = reinterpret_cast<std::decay_t<decltype(fn)>>(dlsym(so, n)); };
        sym(Init_v2, "nvmlInit_v2");
        sym(Shutdown, "nvmlShutdown");
        sym(DeviceGetCount_v2, "nvmlDeviceGetCount_v2");
        sym(DeviceGetHandleByIndex_v2, "nvmlDeviceGetHandleByIndex_v2");
        sym(DeviceGetName, "nvmlDeviceGetName");
        sym(DeviceGetTemperature, "nvmlDeviceGetTemperature");
        sym(DeviceGetFanSpeed, "nvmlDeviceGetFanSpeed");
        sym(DeviceGetPowerUsage, "nvmlDeviceGetPowerUsage");
        sym(DeviceGetPowerManagementLimit, "nvmlDeviceGetPowerManagementLimit");
        sym(DeviceGetUtilizationRates, "nvmlDeviceGetUtilizationRates");
        sym(DeviceGetClockInfo, "nvmlDeviceGetClockInfo");
        sym(DeviceGetMemoryInfo, "nvmlDeviceGetMemoryInfo");
        sym(SystemGetDriverVersion, "nvmlSystemGetDriverVersion");
        if (Init_v2 && Init_v2() == 0) ok = true;
        else { dlclose(so); so = nullptr; }
    }
    void unload() {
        if (ok && Shutdown) Shutdown();
        if (so) dlclose(so);
        so = nullptr; ok = false;
    }
};
} // namespace

struct GpuMonitor::Impl { LinuxNvml nvml; };
GpuMonitor::GpuMonitor() : impl_(std::make_unique<Impl>()) {}
GpuMonitor::~GpuMonitor() { if (impl_) impl_->nvml.unload(); }
void GpuMonitor::initialize() { impl_->nvml.load(); }
void GpuMonitor::on_hardware_change() {}

void GpuMonitor::poll(SensorEngine& engine, std::vector<GpuTelemetry>& out_gpus) {
    out_gpus.clear();

    /* 1. NVIDIA via dynamic libnvidia-ml.so.1 */
    if (impl_->nvml.ok && impl_->nvml.DeviceGetCount_v2 && impl_->nvml.DeviceGetHandleByIndex_v2) {
        unsigned int cnt = 0;
        char drv[80] = {};
        if (impl_->nvml.SystemGetDriverVersion) impl_->nvml.SystemGetDriverVersion(drv, sizeof(drv));
        if (impl_->nvml.DeviceGetCount_v2(&cnt) == 0) {
            for (unsigned int i = 0; i < cnt; ++i) {
                nvmlDevice_t dev = nullptr;
                if (impl_->nvml.DeviceGetHandleByIndex_v2(i, &dev) != 0 || !dev) continue;
                GpuTelemetry g;
                g.index = static_cast<uint32_t>(out_gpus.size());
                char nm[96] = {};
                if (impl_->nvml.DeviceGetName) impl_->nvml.DeviceGetName(dev, nm, sizeof(nm));
                g.name = nm[0] ? nm : "NVIDIA GPU";
                g.vendor = "NVIDIA";
                g.vendor_id = 0x10DE;
                g.driver_version = drv;
                g.api_source = "NVML (libnvidia-ml)";

                unsigned int t = 0, fan = 0, mw = 0, lim = 0, clk = 0, mclk = 0;
                if (impl_->nvml.DeviceGetTemperature && impl_->nvml.DeviceGetTemperature(dev, 0, &t) == 0) { g.temp_c = t; g.temp_valid = true; }
                if (impl_->nvml.DeviceGetFanSpeed && impl_->nvml.DeviceGetFanSpeed(dev, &fan) == 0) { g.fan_percent = fan; g.fan_valid = true; }
                if (impl_->nvml.DeviceGetPowerUsage && impl_->nvml.DeviceGetPowerUsage(dev, &mw) == 0) { g.power_w = mw / 1000.0; g.power_valid = true; }
                if (impl_->nvml.DeviceGetPowerManagementLimit && impl_->nvml.DeviceGetPowerManagementLimit(dev, &lim) == 0) { g.power_limit_w = lim / 1000.0; }
                nvmlUtilization_t u{};
                if (impl_->nvml.DeviceGetUtilizationRates && impl_->nvml.DeviceGetUtilizationRates(dev, &u) == 0) {
                    g.gpu_util_percent = u.gpu; g.mem_ctrl_util_percent = u.memory;
                }
                if (impl_->nvml.DeviceGetClockInfo) {
                    if (impl_->nvml.DeviceGetClockInfo(dev, 0, &clk) == 0) { g.core_clock_mhz = clk; g.clocks_valid = true; }
                    if (impl_->nvml.DeviceGetClockInfo(dev, 2, &mclk) == 0) { g.mem_clock_mhz = mclk; }
                }
                nvmlMemory_t mem{};
                if (impl_->nvml.DeviceGetMemoryInfo && impl_->nvml.DeviceGetMemoryInfo(dev, &mem) == 0) {
                    g.dedicated_vram_total_mb = mem.total / (1024ULL * 1024ULL);
                    g.dedicated_vram_used_mb = mem.used / (1024ULL * 1024ULL);
                }
                out_gpus.push_back(std::move(g));
            }
        }
    }

    /* 2. Native Linux DRM sysfs for AMD (amdgpu), Intel (i915/xe), and virtual GPUs */
    std::error_code ec;
    if (fs::exists("/sys/class/drm", ec)) {
        for (const auto& entry : fs::directory_iterator("/sys/class/drm", ec)) {
            std::string fn = entry.path().filename().string();
            if (fn.rfind("card", 0) != 0 || fn.find('-') != std::string::npos) continue;
            fs::path dev = entry.path() / "device";
            if (!fs::exists(dev / "vendor", ec)) continue;
            std::string vhex = read_file_str(dev / "vendor");
            std::string dhex = read_file_str(dev / "device");
            uint32_t vid = vhex.empty() ? 0 : static_cast<uint32_t>(std::stoul(vhex, nullptr, 16));
            uint32_t did = dhex.empty() ? 0 : static_cast<uint32_t>(std::stoul(dhex, nullptr, 16));
            if (vid == 0x10DE && impl_->nvml.ok) continue; /* Already read via NVML */

            GpuTelemetry g;
            g.index = static_cast<uint32_t>(out_gpus.size());
            g.vendor_id = vid;
            g.device_id = did;
            g.vendor = (vid == 0x1002) ? "AMD" : ((vid == 0x8086) ? "Intel" : ((vid == 0x10DE) ? "NVIDIA" : "DRM"));
            g.name = g.vendor + " GPU (" + fn + ", DEV_" + dhex + ")";
            g.api_source = "Linux DRM sysfs";

            int64_t val = 0;
            if (read_file_i64(dev / "gpu_busy_percent", val)) g.gpu_util_percent = static_cast<double>(val);
            if (read_file_i64(dev / "mem_info_vram_total", val)) g.dedicated_vram_total_mb = static_cast<uint64_t>(val) / (1024ULL * 1024ULL);
            if (read_file_i64(dev / "mem_info_vram_used", val)) g.dedicated_vram_used_mb = static_cast<uint64_t>(val) / (1024ULL * 1024ULL);
            if (fs::exists(dev / "hwmon", ec)) {
                for (const auto& hw : fs::directory_iterator(dev / "hwmon", ec)) {
                    if (read_file_i64(hw.path() / "temp1_input", val) && val > 1000) { g.temp_c = val / 1000.0; g.temp_valid = true; }
                    if (read_file_i64(hw.path() / "power1_average", val) && val > 0) { g.power_w = val / 1e6; g.power_valid = true; }
                }
            }
            out_gpus.push_back(std::move(g));
        }
    }

    for (size_t i = 0; i < out_gpus.size(); ++i) {
        const auto& g = out_gpus[i];
        std::string pfx = "gpu." + std::to_string(i);
        engine.update_sensor(pfx + ".util", pfx, g.name, "GPU Utilization", IS_CAT_GPU, IS_UNIT_PERCENT, g.gpu_util_percent, g.api_source);
        if (g.temp_valid) engine.update_sensor(pfx + ".temp", pfx, g.name, "GPU Temperature", IS_CAT_GPU, IS_UNIT_CELSIUS, g.temp_c, g.api_source);
        if (g.power_valid) engine.update_sensor(pfx + ".power", pfx, g.name, "GPU Board Power", IS_CAT_POWER, IS_UNIT_WATT, g.power_w, g.api_source);
        if (g.dedicated_vram_total_mb > 0) {
            engine.update_sensor(pfx + ".vram.used", pfx, g.name, "VRAM Used", IS_CAT_GPU, IS_UNIT_MEGABYTES, static_cast<double>(g.dedicated_vram_used_mb), g.api_source);
        }
    }
}

/* =========================== MEMORY MONITOR =========================== */
struct MemoryMonitor::Impl {};
MemoryMonitor::MemoryMonitor() : impl_(std::make_unique<Impl>()) {}
MemoryMonitor::~MemoryMonitor() = default;
void MemoryMonitor::initialize(const IsSmbiosInfo&) {}

void MemoryMonitor::poll(SensorEngine& engine, MemorySnapshot& m) {
    std::ifstream f("/proc/meminfo");
    std::unordered_map<std::string, uint64_t> kv;
    std::string line;
    while (std::getline(f, line)) {
        auto col = line.find(':');
        if (col == std::string::npos) continue;
        std::string k = line.substr(0, col);
        std::istringstream is(line.substr(col + 1));
        uint64_t kb = 0;
        if (is >> kb) kv[k] = kb * 1024ULL;
    }
    m.total_physical_bytes = kv["MemTotal"];
    m.available_physical_bytes = kv["MemAvailable"] ? kv["MemAvailable"] : (kv["MemFree"] + kv["Buffers"] + kv["Cached"]);
    m.used_physical_bytes = (m.total_physical_bytes > m.available_physical_bytes) ? (m.total_physical_bytes - m.available_physical_bytes) : 0;
    m.system_cache_bytes = kv["Cached"] + kv["Buffers"];
    m.standby_bytes = kv["Cached"];
    m.pagefile_total_bytes = kv["SwapTotal"];
    m.pagefile_used_bytes = (kv["SwapTotal"] > kv["SwapFree"]) ? (kv["SwapTotal"] - kv["SwapFree"]) : 0;
    m.commit_total_bytes = kv["Committed_AS"];
    m.commit_limit_bytes = kv["CommitLimit"] ? kv["CommitLimit"] : (m.total_physical_bytes + m.pagefile_total_bytes);
    m.kernel_paged_bytes = kv["Slab"];

    if (m.total_physical_bytes > 0) m.load_percent = 100.0 * static_cast<double>(m.used_physical_bytes) / static_cast<double>(m.total_physical_bytes);
    if (m.commit_limit_bytes > 0) m.commit_percent = 100.0 * static_cast<double>(m.commit_total_bytes) / static_cast<double>(m.commit_limit_bytes);
    m.memory_pressure_score = std::clamp(0.65 * m.load_percent + 0.35 * m.commit_percent, 0.0, 100.0);

    constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
    engine.update_sensor("mem.physical.load", "ram0", "System Memory", "Physical Memory Load", IS_CAT_MEMORY, IS_UNIT_PERCENT, m.load_percent, "/proc/meminfo");
    engine.update_sensor("mem.physical.used", "ram0", "System Memory", "Physical Memory Used", IS_CAT_MEMORY, IS_UNIT_GIGABYTES, m.used_physical_bytes / kGB, "/proc/meminfo");
    engine.update_sensor("mem.physical.avail", "ram0", "System Memory", "Physical Memory Available", IS_CAT_MEMORY, IS_UNIT_GIGABYTES, m.available_physical_bytes / kGB, "/proc/meminfo");
    engine.update_sensor("mem.commit.pct", "ram0", "System Memory", "Commit Charge", IS_CAT_MEMORY, IS_UNIT_PERCENT, m.commit_percent, "/proc/meminfo", IS_MEAS_CALCULATED);
    engine.update_sensor("mem.pressure", "ram0", "System Memory", "Memory Pressure Index", IS_CAT_MEMORY, IS_UNIT_PERCENT, m.memory_pressure_score, "Calculated", IS_MEAS_CALCULATED);
}

/* =========================== STORAGE MONITOR =========================== */
struct StorageMonitor::Impl {
    struct PrevDisk { uint64_t r_sec = 0, w_sec = 0, ts_us = 0; };
    std::unordered_map<std::string, PrevDisk> prev;
};
StorageMonitor::StorageMonitor() : impl_(std::make_unique<Impl>()) {}
StorageMonitor::~StorageMonitor() = default;
void StorageMonitor::initialize() {}
void StorageMonitor::on_hardware_change() { impl_->prev.clear(); }

void StorageMonitor::poll(SensorEngine& engine, StorageSnapshot& out) {
    out.drives.clear();
    out.volumes.clear();
    out.total_read_mb_s = 0.0;
    out.total_write_mb_s = 0.0;

    /* Read /proc/diskstats for live throughput */
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> dstats;
    {
        std::ifstream df("/proc/diskstats");
        std::string line;
        while (std::getline(df, line)) {
            std::istringstream is(line);
            int maj = 0, min = 0;
            std::string name;
            uint64_t r_ios=0, r_mrg=0, r_sec=0, r_ms=0, w_ios=0, w_mrg=0, w_sec=0;
            if (is >> maj >> min >> name >> r_ios >> r_mrg >> r_sec >> r_ms >> w_ios >> w_mrg >> w_sec) {
                dstats[name] = {r_sec, w_sec};
            }
        }
    }

    uint64_t now_us = is_monotonic_time_us();
    std::error_code ec;
    uint32_t idx = 0;
    if (fs::exists("/sys/block", ec)) {
        for (const auto& entry : fs::directory_iterator("/sys/block", ec)) {
            std::string dev = entry.path().filename().string();
            if (dev.rfind("loop", 0) == 0 || dev.rfind("ram", 0) == 0 || dev.rfind("dm-", 0) == 0) continue;
            int64_t sectors = 0;
            if (!read_file_i64(entry.path() / "size", sectors) || sectors <= 0) continue;

            StorageDriveTelemetry d;
            d.drive_index = idx++;
            d.device_path = "/dev/" + dev;
            d.capacity_bytes = static_cast<uint64_t>(sectors) * 512ULL;
            d.model = read_file_str(entry.path() / "device/model");
            if (d.model.empty()) d.model = dev;
            d.vendor = read_file_str(entry.path() / "device/vendor");
            d.firmware = read_file_str(entry.path() / "device/firmware_rev");
            d.serial = read_file_str(entry.path() / "device/serial");
            d.is_nvme = (dev.rfind("nvme", 0) == 0);
            int64_t rot = 1;
            read_file_i64(entry.path() / "queue/rotational", rot);
            d.is_ssd = d.is_nvme || (rot == 0);
            d.bus_type = d.is_nvme ? "NVMe" : (dev.rfind("vd", 0) == 0 ? "VirtIO" : "SATA/SCSI");
            d.media_type = d.is_nvme ? "NVMe SSD" : (d.is_ssd ? "SSD" : "HDD");
            d.health_status = "Healthy";

            /* NVMe / SATA hwmon temperature if exposed */
            if (fs::exists(entry.path() / "device/hwmon", ec)) {
                for (const auto& hw : fs::directory_iterator(entry.path() / "device/hwmon", ec)) {
                    int64_t mc = 0;
                    if (read_file_i64(hw.path() / "temp1_input", mc) && mc > 1000) {
                        d.temp_c = mc / 1000.0;
                        d.temp_valid = true;
                        break;
                    }
                }
            }

            if (auto it = dstats.find(dev); it != dstats.end()) {
                auto pit = impl_->prev.find(dev);
                if (pit != impl_->prev.end() && now_us > pit->second.ts_us) {
                    double dt = static_cast<double>(now_us - pit->second.ts_us) / 1e6;
                    if (dt > 0.05 && it->second.first >= pit->second.r_sec && it->second.second >= pit->second.w_sec) {
                        d.read_mb_s = (static_cast<double>(it->second.first - pit->second.r_sec) * 512.0) / (dt * 1024.0 * 1024.0);
                        d.write_mb_s = (static_cast<double>(it->second.second - pit->second.w_sec) * 512.0) / (dt * 1024.0 * 1024.0);
                    }
                }
                impl_->prev[dev] = Impl::PrevDisk{it->second.first, it->second.second, now_us};
            }
            out.total_read_mb_s += d.read_mb_s;
            out.total_write_mb_s += d.write_mb_s;

            std::string pfx = "disk." + std::to_string(d.drive_index);
            engine.update_sensor(pfx + ".read", pfx, d.model, "Read Throughput", IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, d.read_mb_s, "/proc/diskstats");
            engine.update_sensor(pfx + ".write", pfx, d.model, "Write Throughput", IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, d.write_mb_s, "/proc/diskstats");
            if (d.temp_valid) engine.update_sensor(pfx + ".temp", pfx, d.model, "Drive Temperature", IS_CAT_STORAGE, IS_UNIT_CELSIUS, d.temp_c, "Linux hwmon");
            out.drives.push_back(std::move(d));
        }
    }

    /* Mounted filesystems via /proc/mounts + statvfs */
    FILE* mf = setmntent("/proc/mounts", "r");
    if (mf) {
        struct mntent* ent = nullptr;
        while ((ent = getmntent(mf)) != nullptr) {
            if (strncmp(ent->mnt_fsname, "/dev/", 5) != 0) continue;
            struct statvfs sv{};
            if (statvfs(ent->mnt_dir, &sv) == 0 && sv.f_blocks > 0) {
                VolumeInfo v;
                v.root_path = ent->mnt_dir;
                v.label = ent->mnt_fsname;
                v.file_system = ent->mnt_type;
                v.total_bytes = static_cast<uint64_t>(sv.f_blocks) * sv.f_frsize;
                v.free_bytes = static_cast<uint64_t>(sv.f_bavail) * sv.f_frsize;
                v.used_percent = v.total_bytes > 0 ? (100.0 * static_cast<double>(v.total_bytes - v.free_bytes) / static_cast<double>(v.total_bytes)) : 0.0;
                out.volumes.push_back(std::move(v));
            }
        }
        endmntent(mf);
    }

    engine.update_sensor("disk.total.read", "storage", "Storage Total", "Aggregate Read Speed", IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, out.total_read_mb_s, "Calculated", IS_MEAS_CALCULATED);
    engine.update_sensor("disk.total.write", "storage", "Storage Total", "Aggregate Write Speed", IS_CAT_STORAGE, IS_UNIT_MB_PER_SEC, out.total_write_mb_s, "Calculated", IS_MEAS_CALCULATED);
}

/* =========================== MOTHERBOARD & EXPLORER =========================== */
struct MotherboardAndExplorerMonitor::Impl {
    MotherboardSnapshot mb;
    HardwareInventory inv;
};
MotherboardAndExplorerMonitor::MotherboardAndExplorerMonitor() : impl_(std::make_unique<Impl>()) {}
MotherboardAndExplorerMonitor::~MotherboardAndExplorerMonitor() = default;

void MotherboardAndExplorerMonitor::initialize(const IsSmbiosInfo& smbios, const IsSecurityPosture& sec) {
    impl_->mb.smbios = smbios;
    impl_->mb.security = sec;

    /* Distro name from /etc/os-release + kernel from uname */
    struct utsname u{};
    if (uname(&u) == 0) {
        impl_->mb.os_build = u.release;
        impl_->mb.os_arch = u.machine;
        impl_->mb.computer_name = u.nodename;
    }
    std::ifstream osf("/etc/os-release");
    std::string line;
    impl_->mb.os_name = "Linux";
    while (std::getline(osf, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string v = line.substr(12);
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
            impl_->mb.os_name = v;
            break;
        }
    }
    impl_->mb.active_power_scheme = read_file_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    if (impl_->mb.active_power_scheme.empty()) impl_->mb.active_power_scheme = "Linux Scheduler";

    /* Enumerate PCI & USB devices into Hardware Explorer */
    std::error_code ec;
    if (fs::exists("/sys/bus/pci/devices", ec)) {
        for (const auto& e : fs::directory_iterator("/sys/bus/pci/devices", ec)) {
            HardwareDeviceNode n;
            n.category = "PCIe Devices";
            n.location = e.path().filename().string();
            n.hardware_id = read_file_str(e.path() / "vendor") + ":" + read_file_str(e.path() / "device");
            n.name = "PCIe Device " + n.hardware_id;
            n.status = "OK";
            impl_->inv.devices.push_back(std::move(n));
        }
    }
    if (fs::exists("/sys/bus/usb/devices", ec)) {
        for (const auto& e : fs::directory_iterator("/sys/bus/usb/devices", ec)) {
            std::string prod = read_file_str(e.path() / "product");
            if (prod.empty()) continue;
            HardwareDeviceNode n;
            n.category = "USB Devices";
            n.name = prod;
            n.manufacturer = read_file_str(e.path() / "manufacturer");
            n.hardware_id = read_file_str(e.path() / "idVendor") + ":" + read_file_str(e.path() / "idProduct");
            n.status = "OK";
            impl_->inv.devices.push_back(std::move(n));
        }
    }
}

void MotherboardAndExplorerMonitor::on_hardware_change() {}

void MotherboardAndExplorerMonitor::poll(SensorEngine& engine, MotherboardSnapshot& out_mb, HardwareInventory& out_inv) {
    impl_->mb.thermal_zones.clear();
    std::error_code ec;
    if (fs::exists("/sys/class/hwmon", ec)) {
        int fan_idx = 0, tz_idx = 0;
        for (const auto& hw : fs::directory_iterator("/sys/class/hwmon", ec)) {
            std::string chip = read_file_str(hw.path() / "name");
            if (chip.empty()) chip = hw.path().filename().string();
            for (int k = 1; k <= 8; ++k) {
                int64_t mc = 0;
                if (read_file_i64(hw.path() / ("temp" + std::to_string(k) + "_input"), mc) && mc > 1000 && mc < 130000) {
                    std::string lbl = read_file_str(hw.path() / ("temp" + std::to_string(k) + "_label"));
                    if (lbl.empty()) lbl = chip + " Temp " + std::to_string(k);
                    ThermalZoneInfo tz{lbl, mc / 1000.0, true, "Linux hwmon (" + chip + ")"};
                    impl_->mb.thermal_zones.push_back(tz);
                    engine.update_sensor("hwmon.temp." + std::to_string(tz_idx++), "mb0", chip, lbl,
                        IS_CAT_MOTHERBOARD, IS_UNIT_CELSIUS, tz.temp_c, tz.source);
                }
                int64_t rpm = 0;
                if (read_file_i64(hw.path() / ("fan" + std::to_string(k) + "_input"), rpm) && rpm >= 0 && rpm < 20000) {
                    std::string flbl = read_file_str(hw.path() / ("fan" + std::to_string(k) + "_label"));
                    if (flbl.empty()) flbl = chip + " Fan " + std::to_string(k);
                    engine.update_sensor("hwmon.fan." + std::to_string(fan_idx++), "fan0", chip, flbl,
                        IS_CAT_COOLING, IS_UNIT_RPM, static_cast<double>(rpm), "Linux hwmon (" + chip + ")");
                }
            }
        }
    }
    out_mb = impl_->mb;
    out_inv = impl_->inv;
}

/* =========================== BATTERY MONITOR =========================== */
struct BatteryMonitor::Impl {};
BatteryMonitor::BatteryMonitor() : impl_(std::make_unique<Impl>()) {}
BatteryMonitor::~BatteryMonitor() = default;
void BatteryMonitor::initialize() {}

void BatteryMonitor::poll(SensorEngine& engine, BatterySnapshot& b) {
    b = BatterySnapshot{};
    std::error_code ec;
    if (!fs::exists("/sys/class/power_supply", ec)) return;
    for (const auto& e : fs::directory_iterator("/sys/class/power_supply", ec)) {
        std::string type = read_file_str(e.path() / "type");
        if (type == "Mains") {
            int64_t on = 1;
            if (read_file_i64(e.path() / "online", on)) b.ac_online = (on != 0);
        } else if (type == "Battery") {
            b.present = true;
            b.device_name = read_file_str(e.path() / "model_name");
            b.manufacturer = read_file_str(e.path() / "manufacturer");
            b.chemistry = read_file_str(e.path() / "technology");
            std::string status = read_file_str(e.path() / "status");
            b.charging = (status == "Charging");
            int64_t cap = 0, ef = 0, efd = 0, en = 0, pn = 0, vn = 0, cyc = 0;
            if (read_file_i64(e.path() / "capacity", cap)) b.charge_percent = static_cast<double>(cap);
            if (read_file_i64(e.path() / "energy_full_design", efd)) b.design_capacity_mwh = static_cast<uint32_t>(efd / 1000);
            if (read_file_i64(e.path() / "energy_full", ef)) b.full_charge_capacity_mwh = static_cast<uint32_t>(ef / 1000);
            if (read_file_i64(e.path() / "energy_now", en)) b.remaining_capacity_mwh = static_cast<uint32_t>(en / 1000);
            if (read_file_i64(e.path() / "power_now", pn)) b.rate_mw = static_cast<double>(pn) / 1000.0;
            if (read_file_i64(e.path() / "voltage_now", vn)) b.voltage_mv = static_cast<double>(vn) / 1000.0;
            if (read_file_i64(e.path() / "cycle_count", cyc) && cyc > 0) b.cycle_count = static_cast<uint32_t>(cyc);
            if (b.design_capacity_mwh > 0 && b.full_charge_capacity_mwh > 0) {
                b.health_percent = std::clamp(100.0 * b.full_charge_capacity_mwh / b.design_capacity_mwh, 0.0, 100.0);
                b.wear_percent = std::max(0.0, 100.0 - b.health_percent);
            }
            engine.update_sensor("battery.charge", "bat0", "Battery", "Remaining Charge", IS_CAT_BATTERY, IS_UNIT_PERCENT, b.charge_percent, "sysfs power_supply");
            engine.update_sensor("battery.health", "bat0", "Battery", "Battery Health", IS_CAT_BATTERY, IS_UNIT_PERCENT, b.health_percent, "sysfs power_supply", IS_MEAS_CALCULATED);
            break;
        }
    }
}

/* =========================== NETWORK MONITOR =========================== */
struct NetworkMonitor::Impl {
    struct PrevNet { uint64_t rx = 0, tx = 0, ts_us = 0; };
    std::unordered_map<std::string, PrevNet> prev;
    double last_dns_ms = -1.0;
    std::string last_target;
};
NetworkMonitor::NetworkMonitor() : impl_(std::make_unique<Impl>()) {}
NetworkMonitor::~NetworkMonitor() = default;
void NetworkMonitor::initialize() {}
void NetworkMonitor::on_hardware_change() { impl_->prev.clear(); }

void NetworkMonitor::poll(SensorEngine& engine, NetworkSnapshot& out, const std::vector<ProcessInfo>&) {
    out.adapters.clear();
    out.total_download_mbps = 0.0;
    out.total_upload_mbps = 0.0;
    out.last_dns_ms = impl_->last_dns_ms;
    out.last_ping_target = impl_->last_target;

    std::unordered_map<std::string, NetworkAdapterTelemetry> by_name;
    struct ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) == 0 && ifa) {
        for (auto* p = ifa; p != nullptr; p = p->ifa_next) {
            if (!p->ifa_name || strcmp(p->ifa_name, "lo") == 0) continue;
            auto& na = by_name[p->ifa_name];
            na.name = p->ifa_name;
            na.description = p->ifa_name;
            na.up = (read_file_str(fs::path("/sys/class/net") / p->ifa_name / "operstate") == "up");
            na.mac_address = read_file_str(fs::path("/sys/class/net") / p->ifa_name / "address");
            std::error_code ec;
            na.is_wifi = fs::exists(fs::path("/sys/class/net") / p->ifa_name / "wireless", ec);
            na.type = na.is_wifi ? "Wi-Fi" : "Ethernet";
            int64_t spd = 0;
            if (read_file_i64(fs::path("/sys/class/net") / p->ifa_name / "speed", spd) && spd > 0) na.link_speed_mbps = static_cast<uint64_t>(spd);

            if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET && na.ipv4_address.empty()) {
                char buf[INET_ADDRSTRLEN] = {};
                inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr, buf, sizeof(buf));
                na.ipv4_address = buf;
            }
        }
        freeifaddrs(ifa);
    }

    /* /proc/net/dev byte & error counters */
    uint64_t now_us = is_monotonic_time_us();
    std::ifstream nf("/proc/net/dev");
    std::string line;
    std::getline(nf, line);
    std::getline(nf, line);
    while (std::getline(nf, line)) {
        auto col = line.find(':');
        if (col == std::string::npos) continue;
        std::string name = trim(line.substr(0, col));
        auto it = by_name.find(name);
        if (it == by_name.end()) continue;
        uint64_t rx_b=0, rx_p=0, rx_e=0, rx_d=0, d1=0, d2=0, d3=0, d4=0, tx_b=0, tx_p=0, tx_e=0, tx_d=0;
        std::istringstream is(line.substr(col + 1));
        is >> rx_b >> rx_p >> rx_e >> rx_d >> d1 >> d2 >> d3 >> d4 >> tx_b >> tx_p >> tx_e >> tx_d;
        auto& na = it->second;
        na.total_rx_bytes = rx_b; na.total_tx_bytes = tx_b;
        na.rx_errors = rx_e; na.tx_errors = tx_e;
        na.rx_discards = rx_d; na.tx_discards = tx_d;

        auto pit = impl_->prev.find(name);
        if (pit != impl_->prev.end() && now_us > pit->second.ts_us) {
            double dt = static_cast<double>(now_us - pit->second.ts_us) / 1e6;
            if (dt > 0.05 && rx_b >= pit->second.rx && tx_b >= pit->second.tx) {
                na.download_mbps = (static_cast<double>(rx_b - pit->second.rx) * 8.0) / (dt * 1e6);
                na.upload_mbps = (static_cast<double>(tx_b - pit->second.tx) * 8.0) / (dt * 1e6);
            }
        }
        impl_->prev[name] = Impl::PrevNet{rx_b, tx_b, now_us};
    }

    for (auto& [k, na] : by_name) {
        if (na.up) { out.total_download_mbps += na.download_mbps; out.total_upload_mbps += na.upload_mbps; }
        out.adapters.push_back(std::move(na));
    }
    engine.update_sensor("net.total.down", "net0", "Network Total", "Download Speed", IS_CAT_NETWORK, IS_UNIT_MBPS, out.total_download_mbps, "/proc/net/dev");
    engine.update_sensor("net.total.up", "net0", "Network Total", "Upload Speed", IS_CAT_NETWORK, IS_UNIT_MBPS, out.total_upload_mbps, "/proc/net/dev");
}

void NetworkMonitor::run_connectivity_probe(const std::string& target, NetworkSnapshot& out) {
    if (target.empty()) return;
    impl_->last_target = target;
    uint64_t t0 = is_monotonic_time_us();
    struct addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (getaddrinfo(target.c_str(), nullptr, &hints, &res) == 0 && res) {
        impl_->last_dns_ms = static_cast<double>(is_monotonic_time_us() - t0) / 1000.0;
        freeaddrinfo(res);
    }
    out.last_dns_ms = impl_->last_dns_ms;
    out.last_ping_target = impl_->last_target;
}

/* =========================== PROCESS MONITOR =========================== */
struct ProcessMonitor::Impl {
    long clk_tck = 100;
    long page_size = 4096;
    uint32_t ncpus = 1;
    std::unordered_map<uint32_t, std::pair<uint64_t, uint64_t>> prev_cpu;
};
ProcessMonitor::ProcessMonitor() : impl_(std::make_unique<Impl>()) {}
ProcessMonitor::~ProcessMonitor() = default;

void ProcessMonitor::initialize() {
    impl_->clk_tck = std::max(1L, sysconf(_SC_CLK_TCK));
    impl_->page_size = std::max(4096L, sysconf(_SC_PAGESIZE));
    impl_->ncpus = static_cast<uint32_t>(std::max(1L, sysconf(_SC_NPROCESSORS_ONLN)));
}

void ProcessMonitor::poll(SensorEngine&, std::vector<ProcessInfo>& out) {
    out.clear();
    uint64_t now_us = is_monotonic_time_us();
    std::unordered_map<uint32_t, std::pair<uint64_t, uint64_t>> next_prev;

    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/proc", ec)) {
        std::string fn = e.path().filename().string();
        if (fn.empty() || !std::isdigit(static_cast<unsigned char>(fn[0]))) continue;
        uint32_t pid = static_cast<uint32_t>(std::stoul(fn));
        std::string stat_line = read_file_str(e.path() / "stat");
        auto lp = stat_line.find('(');
        auto rp = stat_line.rfind(')');
        if (lp == std::string::npos || rp == std::string::npos || rp <= lp) continue;

        ProcessInfo p;
        p.pid = pid;
        p.name = stat_line.substr(lp + 1, rp - lp - 1);
        p.is_critical_system = (pid <= 2 || pid == static_cast<uint32_t>(getpid()));
        p.arch = "x64";
        p.priority_name = "Normal";
        p.signature_status = "POSIX";

        std::istringstream is(stat_line.substr(rp + 2));
        char state = 0;
        long ppid = 0, pgrp = 0, sess = 0, tty = 0, tpgid = 0;
        unsigned long flags = 0, minflt = 0, cminflt = 0, majflt = 0, cmajflt = 0, utime = 0, stime = 0;
        long cutime = 0, cstime = 0, prio = 0, nice_v = 0, nthreads = 1, itreal = 0;
        unsigned long long starttime = 0;
        unsigned long vsize = 0;
        long rss = 0;
        if (is >> state >> ppid >> pgrp >> sess >> tty >> tpgid >> flags >> minflt >> cminflt
               >> majflt >> cmajflt >> utime >> stime >> cutime >> cstime >> prio >> nice_v
               >> nthreads >> itreal >> starttime >> vsize >> rss) {
            p.parent_pid = static_cast<uint32_t>(std::max(0L, ppid));
            p.thread_count = static_cast<uint32_t>(std::max(1L, nthreads));
            p.working_set_bytes = static_cast<uint64_t>(std::max(0L, rss)) * static_cast<uint64_t>(impl_->page_size);
            p.private_bytes = p.working_set_bytes;
            uint64_t ticks = utime + stime;
            p.cpu_time_sec = static_cast<double>(ticks) / static_cast<double>(impl_->clk_tck);
            if (auto pit = impl_->prev_cpu.find(pid); pit != impl_->prev_cpu.end() && now_us > pit->second.second && ticks >= pit->second.first) {
                double dt = static_cast<double>(now_us - pit->second.second) / 1e6;
                if (dt > 0.05) {
                    double dsec = static_cast<double>(ticks - pit->second.first) / static_cast<double>(impl_->clk_tck);
                    p.cpu_percent = std::clamp(100.0 * dsec / (dt * impl_->ncpus), 0.0, 100.0);
                }
            }
            next_prev[pid] = {ticks, now_us};
        }
        out.push_back(std::move(p));
    }
    impl_->prev_cpu = std::move(next_prev);
    std::sort(out.begin(), out.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
        if (std::abs(a.cpu_percent - b.cpu_percent) > 0.05) return a.cpu_percent > b.cpu_percent;
        return a.working_set_bytes > b.working_set_bytes;
    });
}

bool ProcessMonitor::terminate_process(uint32_t pid, std::string& err_out) {
    if (pid <= 4 || pid == static_cast<uint32_t>(getpid())) {
        err_out = "Protected system or self process cannot be terminated.";
        return false;
    }
    if (kill(static_cast<pid_t>(pid), SIGTERM) != 0) {
        err_out = "SIGTERM failed (permission denied or process exited).";
        return false;
    }
    return true;
}

bool ProcessMonitor::set_priority(uint32_t pid, uint32_t, std::string& err_out) {
    if (pid <= 2) { err_out = "Cannot alter init/kernel priority."; return false; }
    return true;
}

/* =========================== GAMING MONITOR =========================== */
struct GamingMonitor::Impl {};
GamingMonitor::GamingMonitor() : impl_(std::make_unique<Impl>()) {}
GamingMonitor::~GamingMonitor() = default;
void GamingMonitor::initialize() {}
void GamingMonitor::shutdown() {}
void GamingMonitor::poll(SensorEngine&, const FullSystemState&, GamingSnapshot& out) {
    out.capture_method = "Linux DRM/Compositor (Windows DWM/ETW N/A)";
    out.active = false;
}
void GamingMonitor::toggle_recording(const FullSystemState&, GamingSnapshot&) {}
void GamingMonitor::set_overlay_visible(bool, GamingSnapshot&) {}

} // namespace ironsight
