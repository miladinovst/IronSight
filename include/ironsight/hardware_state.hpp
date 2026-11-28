#pragma once

#include "ironsight/hw_lowlevel.h"
#include "ironsight/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ironsight {

struct CpuCoreTelemetry {
    uint32_t logical_index = 0;
    uint32_t core_index = 0;
    uint32_t numa_node = 0;
    uint8_t efficiency_class = 0; /* 0 = E-core or uniform, >0 = P-core on hybrid */
    double load_percent = 0.0;
    double kernel_percent = 0.0;
    double user_percent = 0.0;
    double current_mhz = 0.0;
    double max_mhz = 0.0;
    double effective_mhz = 0.0;
};

struct CpuSnapshot {
    IsCpuIdentity identity{};
    double package_load_percent = 0.0;
    double package_kernel_percent = 0.0;
    double package_user_percent = 0.0;
    double avg_clock_mhz = 0.0;
    double max_active_mhz = 0.0;
    double effective_clock_mhz = 0.0;
    double package_temp_c = 0.0;
    bool package_temp_valid = false;
    std::string temp_source;
    double package_power_w = 0.0;
    bool package_power_valid = false;
    double core_voltage_v = 0.0;
    bool core_voltage_valid = false;
    bool thermal_throttling = false;
    bool power_throttling = false;
    uint32_t process_count = 0;
    uint32_t thread_count = 0;
    uint32_t handle_count = 0;
    uint64_t uptime_seconds = 0;
    std::vector<CpuCoreTelemetry> cores;
};

struct GpuTelemetry {
    uint32_t index = 0;
    std::string name;
    std::string vendor;
    std::string architecture;
    std::string driver_version;
    std::string driver_date;
    std::string vbios_version;
    std::string pci_location;
    std::string api_source;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    uint32_t subsys_id = 0;
    uint32_t revision = 0;
    uint64_t luid = 0;

    uint64_t dedicated_vram_total_mb = 0;
    uint64_t dedicated_vram_used_mb = 0;
    uint64_t shared_mem_total_mb = 0;
    uint64_t shared_mem_used_mb = 0;

    double gpu_util_percent = 0.0;
    double mem_ctrl_util_percent = 0.0;
    double enc_util_percent = 0.0;
    double dec_util_percent = 0.0;
    double copy_util_percent = 0.0;
    double compute_util_percent = 0.0;

    double core_clock_mhz = 0.0;
    double mem_clock_mhz = 0.0;
    double max_core_clock_mhz = 0.0;
    double max_mem_clock_mhz = 0.0;
    bool clocks_valid = false;

    double temp_c = 0.0;
    double slowdown_temp_c = 0.0;
    double shutdown_temp_c = 0.0;
    bool temp_valid = false;

    double power_w = 0.0;
    double power_limit_w = 0.0;
    bool power_valid = false;

    double fan_percent = 0.0;
    bool fan_valid = false;

    uint32_t pcie_gen = 0;
    uint32_t pcie_max_gen = 0;
    uint32_t pcie_width = 0;
    uint32_t pcie_max_width = 0;
    double pcie_tx_mb_s = 0.0;
    double pcie_rx_mb_s = 0.0;
    bool pcie_valid = false;

    int pstate = -1;
    bool thermal_throttling = false;
    bool power_throttling = false;
    bool resizable_bar = false;
    bool ray_tracing_capable = false;
    std::string throttle_reasons;
};

struct MemorySnapshot {
    uint64_t total_physical_bytes = 0;
    uint64_t used_physical_bytes = 0;
    uint64_t available_physical_bytes = 0;
    uint64_t commit_total_bytes = 0;
    uint64_t commit_limit_bytes = 0;
    uint64_t commit_peak_bytes = 0;
    uint64_t pagefile_total_bytes = 0;
    uint64_t pagefile_used_bytes = 0;
    uint64_t virtual_total_bytes = 0;
    uint64_t virtual_used_bytes = 0;
    uint64_t system_cache_bytes = 0;
    uint64_t standby_bytes = 0;
    uint64_t modified_bytes = 0;
    uint64_t kernel_paged_bytes = 0;
    uint64_t kernel_nonpaged_bytes = 0;
    double load_percent = 0.0;
    double commit_percent = 0.0;
    double page_faults_per_sec = 0.0;
    double memory_pressure_score = 0.0; /* 0-100 calculated pressure */
    double theoretical_bandwidth_gb_s = 0.0;
    uint32_t active_channels_est = 0;
    bool ecc_enabled = false;
    std::vector<IsDimmInfo> dimms;
};

struct VolumeInfo {
    std::string root_path;
    std::string label;
    std::string file_system;
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    double used_percent = 0.0;
};

struct StorageDriveTelemetry {
    uint32_t drive_index = 0;
    std::string device_path;
    std::string vendor;
    std::string model;
    std::string firmware;
    std::string serial;
    std::string bus_type;
    std::string media_type; /* NVMe SSD, SATA SSD, HDD, USB, Virtual */
    uint64_t capacity_bytes = 0;
    bool is_ssd = false;
    bool is_nvme = false;

    double read_mb_s = 0.0;
    double write_mb_s = 0.0;
    double read_latency_ms = 0.0;
    double write_latency_ms = 0.0;
    double read_iops = 0.0;
    double write_iops = 0.0;
    double queue_depth = 0.0;
    double active_percent = 0.0;

    bool temp_valid = false;
    double temp_c = 0.0;
    double warn_temp_c = 0.0;
    double crit_temp_c = 0.0;

    bool smart_valid = false;
    uint8_t critical_warning = 0;
    uint8_t available_spare_pct = 0;
    uint8_t available_spare_threshold_pct = 0;
    uint8_t percentage_used = 0;
    double total_host_reads_gb = 0.0;
    double total_host_writes_gb = 0.0;
    uint64_t power_cycles = 0;
    uint64_t power_on_hours = 0;
    uint64_t unsafe_shutdowns = 0;
    uint64_t media_errors = 0;
    uint64_t controller_busy_mins = 0;
    std::string health_status; /* Healthy, Caution, Critical, Unknown */
    std::vector<std::string> volumes;
};

struct StorageSnapshot {
    std::vector<StorageDriveTelemetry> drives;
    std::vector<VolumeInfo> volumes;
    double total_read_mb_s = 0.0;
    double total_write_mb_s = 0.0;
};

struct ThermalZoneInfo {
    std::string name;
    double temp_c = 0.0;
    bool valid = false;
    std::string source;
};

struct MotherboardSnapshot {
    IsSmbiosInfo smbios{};
    IsSecurityPosture security{};
    std::string os_name;
    std::string os_build;
    std::string os_arch;
    std::string computer_name;
    std::string active_power_scheme;
    std::vector<ThermalZoneInfo> thermal_zones;
};

struct BatterySnapshot {
    bool present = false;
    bool ac_online = true;
    bool charging = false;
    std::string manufacturer;
    std::string device_name;
    std::string serial_number;
    std::string chemistry;
    uint32_t design_capacity_mwh = 0;
    uint32_t full_charge_capacity_mwh = 0;
    uint32_t remaining_capacity_mwh = 0;
    uint32_t cycle_count = 0;
    double charge_percent = 0.0;
    double health_percent = 100.0;
    double wear_percent = 0.0;
    double rate_mw = 0.0; /* +charging, -discharging */
    double voltage_mv = 0.0;
    int32_t estimated_runtime_min = -1;
};

struct NetworkConnectionInfo {
    std::string protocol; /* TCP / UDP */
    std::string local_addr;
    uint16_t local_port = 0;
    std::string remote_addr;
    uint16_t remote_port = 0;
    std::string state;
    uint32_t pid = 0;
    std::string process_name;
};

struct NetworkAdapterTelemetry {
    uint64_t luid = 0;
    std::string name;
    std::string description;
    std::string type; /* Ethernet, Wi-Fi, Loopback, Other */
    std::string mac_address;
    std::string ipv4_address;
    std::string ipv6_address;
    std::string gateway;
    std::string dns_servers;
    bool up = false;
    bool dhcp_enabled = false;
    uint64_t link_speed_mbps = 0;
    double download_mbps = 0.0;
    double upload_mbps = 0.0;
    uint64_t total_rx_bytes = 0;
    uint64_t total_tx_bytes = 0;
    uint64_t rx_errors = 0;
    uint64_t tx_errors = 0;
    uint64_t rx_discards = 0;
    uint64_t tx_discards = 0;
    bool is_wifi = false;
    std::string wifi_ssid;
    int32_t wifi_signal_percent = -1;
};

struct NetworkSnapshot {
    std::vector<NetworkAdapterTelemetry> adapters;
    std::vector<NetworkConnectionInfo> connections;
    double total_download_mbps = 0.0;
    double total_upload_mbps = 0.0;
    double last_ping_ms = -1.0;
    double last_jitter_ms = -1.0;
    double last_dns_ms = -1.0;
    std::string last_ping_target;
    bool connectivity_test_enabled = false;
};

struct ProcessInfo {
    uint32_t pid = 0;
    uint32_t parent_pid = 0;
    std::string name;
    std::string exe_path;
    std::string arch;
    std::string priority_name;
    std::string signature_status; /* Signed, Unsigned, System, Unknown */
    double cpu_percent = 0.0;
    double cpu_time_sec = 0.0;
    uint64_t working_set_bytes = 0;
    uint64_t private_bytes = 0;
    double disk_read_kb_s = 0.0;
    double disk_write_kb_s = 0.0;
    uint32_t thread_count = 0;
    uint32_t handle_count = 0;
    uint64_t uptime_sec = 0;
    bool is_critical_system = false;
};

struct HardwareDeviceNode {
    std::string category;
    std::string name;
    std::string manufacturer;
    std::string hardware_id;
    std::string driver_version;
    std::string status;
    std::string location;
};

struct MonitorInfo {
    std::string device_name;
    std::string friendly_name;
    std::string manufacturer_id;
    uint32_t width_px = 0;
    uint32_t height_px = 0;
    uint32_t refresh_hz = 0;
    uint32_t bits_per_pixel = 0;
    double physical_diag_inches = 0.0;
    bool primary = false;
};

struct HardwareInventory {
    std::vector<HardwareDeviceNode> devices;
    std::vector<MonitorInfo> monitors;
};

struct GamingSessionSummary {
    std::string title;
    uint64_t start_wall_ms = 0;
    uint64_t duration_sec = 0;
    double avg_fps = 0.0;
    double min_fps = 0.0;
    double max_fps = 0.0;
    double low_1pct_fps = 0.0;
    double low_01pct_fps = 0.0;
    double avg_frametime_ms = 0.0;
    double p99_frametime_ms = 0.0;
    uint32_t stutter_count = 0;
    double avg_cpu_util = 0.0;
    double avg_gpu_util = 0.0;
    double avg_gpu_temp_c = 0.0;
    double avg_power_w = 0.0;
    double fps_per_watt = 0.0;
    std::string bottleneck_note;
};

struct GamingSnapshot {
    bool active = false;
    bool recording = false;
    bool overlay_visible = false;
    std::string capture_method; /* ETW DXGI / DWM Composition */
    std::string foreground_app;
    double current_fps = 0.0;
    double current_frametime_ms = 0.0;
    double avg_fps = 0.0;
    double min_fps = 0.0;
    double max_fps = 0.0;
    double low_1pct_fps = 0.0;
    double low_01pct_fps = 0.0;
    double p95_frametime_ms = 0.0;
    double p99_frametime_ms = 0.0;
    uint32_t stutter_spikes = 0;
    double fps_per_watt = 0.0;
    std::vector<double> recent_frametimes_ms;
    std::vector<GamingSessionSummary> past_sessions;
};

struct DiagnosticFinding {
    std::string id;
    std::string title;
    IsSeverity severity = IS_SEV_INFO;
    std::string affected_hardware;
    std::string description;
    std::string supporting_measurements;
    std::string potential_causes;
    std::string recommended_actions;
    std::string confidence; /* High, Medium, Low */
    bool is_confirmed_observation = true;
    uint64_t timestamp_wall_ms = 0;
};

struct IntelligenceInsight {
    std::string category;
    std::string headline;
    std::string explanation;
    std::string metric_evidence;
    double confidence_score = 0.0; /* 0.0 - 1.0 */
    uint64_t timestamp_wall_ms = 0;
};

struct EventLogHealthEntry {
    uint64_t timestamp_wall_ms = 0;
    std::string source;
    uint32_t event_id = 0;
    IsSeverity severity = IS_SEV_WARNING;
    std::string summary;
};

struct AlertRule {
    std::string id;
    std::string name;
    std::string sensor_id;
    bool greater_than = true;
    double threshold = 85.0;
    double hysteresis = 3.0;
    uint32_t duration_sec = 5;
    uint32_t cooldown_sec = 60;
    IsSeverity severity = IS_SEV_WARNING;
    bool enabled = true;
    bool sound_enabled = false;
    bool tray_notify = true;
    /* Runtime state */
    bool active = false;
    uint64_t condition_start_us = 0;
    uint64_t last_triggered_us = 0;
};

struct AlertEvent {
    uint64_t timestamp_wall_ms = 0;
    std::string rule_name;
    std::string sensor_id;
    double observed_value = 0.0;
    double threshold = 0.0;
    IsSeverity severity = IS_SEV_WARNING;
    std::string message;
};

struct BenchmarkResult {
    std::string suite_name;
    std::string category;
    double primary_score = 0.0;
    std::string primary_unit;
    double secondary_score = 0.0;
    std::string secondary_unit;
    double duration_sec = 0.0;
    double peak_temp_c = 0.0;
    double avg_power_w = 0.0;
    double perf_per_watt = 0.0;
    double consistency_pct = 100.0;
    bool throttled = false;
    std::string methodology;
    uint64_t timestamp_wall_ms = 0;
};

struct FullSystemState {
    CpuSnapshot cpu;
    std::vector<GpuTelemetry> gpus;
    MemorySnapshot memory;
    StorageSnapshot storage;
    MotherboardSnapshot motherboard;
    BatterySnapshot battery;
    NetworkSnapshot network;
    std::vector<ProcessInfo> processes;
    HardwareInventory inventory;
    GamingSnapshot gaming;
    std::vector<DiagnosticFinding> diagnostics;
    std::vector<IntelligenceInsight> insights;
    std::vector<EventLogHealthEntry> event_log_entries;
    std::vector<AlertEvent> alert_history;
    uint64_t last_updated_wall_ms = 0;
};

} // namespace ironsight
