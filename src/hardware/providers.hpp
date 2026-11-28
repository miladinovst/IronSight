#pragma once

#include "ironsight/hardware_state.hpp"
#include "ironsight/sensor.hpp"
#include <mutex>
#include <string>
#include <vector>

namespace ironsight {

class CpuMonitor {
public:
    CpuMonitor();
    ~CpuMonitor();
    void initialize(const IsSmbiosInfo& smbios);
    void poll(SensorEngine& engine, CpuSnapshot& out_state);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class GpuMonitor {
public:
    GpuMonitor();
    ~GpuMonitor();
    void initialize();
    void on_hardware_change();
    void poll(SensorEngine& engine, std::vector<GpuTelemetry>& out_gpus);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class MemoryMonitor {
public:
    MemoryMonitor();
    ~MemoryMonitor();
    void initialize(const IsSmbiosInfo& smbios);
    void poll(SensorEngine& engine, MemorySnapshot& out_mem);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class StorageMonitor {
public:
    StorageMonitor();
    ~StorageMonitor();
    void initialize();
    void on_hardware_change();
    void poll(SensorEngine& engine, StorageSnapshot& out_storage);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class MotherboardAndExplorerMonitor {
public:
    MotherboardAndExplorerMonitor();
    ~MotherboardAndExplorerMonitor();
    void initialize(const IsSmbiosInfo& smbios, const IsSecurityPosture& sec);
    void on_hardware_change();
    void poll(SensorEngine& engine, MotherboardSnapshot& out_mb, HardwareInventory& out_inv);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class BatteryMonitor {
public:
    BatteryMonitor();
    ~BatteryMonitor();
    void initialize();
    void poll(SensorEngine& engine, BatterySnapshot& out_bat);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NetworkMonitor {
public:
    NetworkMonitor();
    ~NetworkMonitor();
    void initialize();
    void on_hardware_change();
    void poll(SensorEngine& engine, NetworkSnapshot& out_net, const std::vector<ProcessInfo>& procs);
    void run_connectivity_probe(const std::string& target, NetworkSnapshot& out_net);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class ProcessMonitor {
public:
    ProcessMonitor();
    ~ProcessMonitor();
    void initialize();
    void poll(SensorEngine& engine, std::vector<ProcessInfo>& out_procs);
    bool terminate_process(uint32_t pid, std::string& err_out);
    bool set_priority(uint32_t pid, uint32_t priority_class, std::string& err_out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class GamingMonitor {
public:
    GamingMonitor();
    ~GamingMonitor();
    void initialize();
    void shutdown();
    void poll(SensorEngine& engine, const FullSystemState& sys_state, GamingSnapshot& out_gaming);
    void toggle_recording(const FullSystemState& sys_state, GamingSnapshot& out_gaming);
    void set_overlay_visible(bool visible, GamingSnapshot& out_gaming);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ironsight
