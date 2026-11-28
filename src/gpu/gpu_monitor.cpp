#include "hardware/providers.hpp"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_6.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace ironsight {

namespace {

/* Minimal NVML C ABI definitions (loaded dynamically from nvml.dll if present) */
using nvmlReturn_t = int;
using nvmlDevice_t = void*;
constexpr nvmlReturn_t NVML_SUCCESS = 0;

struct nvmlUtilization_t {
    unsigned int gpu;
    unsigned int memory;
};

struct nvmlMemory_t {
    unsigned long long total;
    unsigned long long free;
    unsigned long long used;
};

struct NvmlApi {
    HMODULE dll = nullptr;
    bool initialized = false;

    nvmlReturn_t (*Init_v2)() = nullptr;
    nvmlReturn_t (*Shutdown)() = nullptr;
    nvmlReturn_t (*DeviceGetCount_v2)(unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetHandleByIndex_v2)(unsigned int, nvmlDevice_t*) = nullptr;
    nvmlReturn_t (*DeviceGetName)(nvmlDevice_t, char*, unsigned int) = nullptr;
    nvmlReturn_t (*DeviceGetTemperature)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetTemperatureThreshold)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetFanSpeed)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPowerUsage)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPowerManagementLimit)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetUtilizationRates)(nvmlDevice_t, nvmlUtilization_t*) = nullptr;
    nvmlReturn_t (*DeviceGetEncoderUtilization)(nvmlDevice_t, unsigned int*, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetDecoderUtilization)(nvmlDevice_t, unsigned int*, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetClockInfo)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetMaxClockInfo)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetMemoryInfo)(nvmlDevice_t, nvmlMemory_t*) = nullptr;
    nvmlReturn_t (*DeviceGetCurrPcieLinkGeneration)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetMaxPcieLinkGeneration)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetCurrPcieLinkWidth)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetMaxPcieLinkWidth)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPcieThroughput)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*DeviceGetPerformanceState)(nvmlDevice_t, int*) = nullptr;
    nvmlReturn_t (*DeviceGetCurrentClocksThrottleReasons)(nvmlDevice_t, unsigned long long*) = nullptr;
    nvmlReturn_t (*SystemGetDriverVersion)(char*, unsigned int) = nullptr;
    nvmlReturn_t (*DeviceGetVbiosVersion)(nvmlDevice_t, char*, unsigned int) = nullptr;
    nvmlReturn_t (*DeviceGetPciInfo_v3)(nvmlDevice_t, void*) = nullptr;

    struct nvmlPciInfo_t {
        char busIdLegacy[16];
        unsigned int domain;
        unsigned int bus;
        unsigned int device;
        unsigned int pciDeviceId;
        unsigned int pciSubSystemId;
        char busId[32];
    };

    bool load() {
        dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) {
            dll = LoadLibraryExW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll", nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
        if (!dll) return false;

        auto sym = [this](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(dll, name));
        };
        sym(Init_v2, "nvmlInit_v2");
        if (!Init_v2) sym(Init_v2, "nvmlInit");
        sym(Shutdown, "nvmlShutdown");
        sym(DeviceGetCount_v2, "nvmlDeviceGetCount_v2");
        sym(DeviceGetHandleByIndex_v2, "nvmlDeviceGetHandleByIndex_v2");
        sym(DeviceGetName, "nvmlDeviceGetName");
        sym(DeviceGetTemperature, "nvmlDeviceGetTemperature");
        sym(DeviceGetTemperatureThreshold, "nvmlDeviceGetTemperatureThreshold");
        sym(DeviceGetFanSpeed, "nvmlDeviceGetFanSpeed");
        sym(DeviceGetPowerUsage, "nvmlDeviceGetPowerUsage");
        sym(DeviceGetPowerManagementLimit, "nvmlDeviceGetPowerManagementLimit");
        sym(DeviceGetUtilizationRates, "nvmlDeviceGetUtilizationRates");
        sym(DeviceGetEncoderUtilization, "nvmlDeviceGetEncoderUtilization");
        sym(DeviceGetDecoderUtilization, "nvmlDeviceGetDecoderUtilization");
        sym(DeviceGetClockInfo, "nvmlDeviceGetClockInfo");
        sym(DeviceGetMaxClockInfo, "nvmlDeviceGetMaxClockInfo");
        sym(DeviceGetMemoryInfo, "nvmlDeviceGetMemoryInfo");
        sym(DeviceGetCurrPcieLinkGeneration, "nvmlDeviceGetCurrPcieLinkGeneration");
        sym(DeviceGetMaxPcieLinkGeneration, "nvmlDeviceGetMaxPcieLinkGeneration");
        sym(DeviceGetCurrPcieLinkWidth, "nvmlDeviceGetCurrPcieLinkWidth");
        sym(DeviceGetMaxPcieLinkWidth, "nvmlDeviceGetMaxPcieLinkWidth");
        sym(DeviceGetPcieThroughput, "nvmlDeviceGetPcieThroughput");
        sym(DeviceGetPerformanceState, "nvmlDeviceGetPerformanceState");
        sym(DeviceGetCurrentClocksThrottleReasons, "nvmlDeviceGetCurrentClocksThrottleReasons");
        sym(SystemGetDriverVersion, "nvmlSystemGetDriverVersion");
        sym(DeviceGetVbiosVersion, "nvmlDeviceGetVbiosVersion");
        sym(DeviceGetPciInfo_v3, "nvmlDeviceGetPciInfo_v3");

        if (Init_v2 && Init_v2() == NVML_SUCCESS) {
            initialized = true;
            return true;
        }
        FreeLibrary(dll);
        dll = nullptr;
        return false;
    }

    void unload() {
        if (initialized && Shutdown) Shutdown();
        if (dll) FreeLibrary(dll);
        dll = nullptr;
        initialized = false;
    }
};

std::string vendor_name_from_id(uint32_t vid) {
    switch (vid) {
        case 0x10DE: return "NVIDIA";
        case 0x1002: case 0x1022: return "AMD";
        case 0x8086: return "Intel";
        case 0x1414: return "Microsoft";
        default: return "Unknown";
    }
}

std::string decode_gpu_arch(uint32_t vid, const std::string& name) {
    if (vid == 0x10DE) {
        if (name.find("5090") != std::string::npos || name.find("5080") != std::string::npos ||
            name.find("5070") != std::string::npos || name.find("5060") != std::string::npos) return "Blackwell";
        if (name.find("4090") != std::string::npos || name.find("4080") != std::string::npos ||
            name.find("4070") != std::string::npos || name.find("4060") != std::string::npos ||
            name.find("4050") != std::string::npos) return "Ada Lovelace";
        if (name.find("3090") != std::string::npos || name.find("3080") != std::string::npos ||
            name.find("3070") != std::string::npos || name.find("3060") != std::string::npos ||
            name.find("3050") != std::string::npos) return "Ampere";
        if (name.find("2080") != std::string::npos || name.find("2070") != std::string::npos ||
            name.find("2060") != std::string::npos || name.find("1660") != std::string::npos ||
            name.find("1650") != std::string::npos) return "Turing";
        return "NVIDIA GeForce / RTX";
    }
    if (vid == 0x1002) {
        if (name.find("9070") != std::string::npos) return "RDNA 4";
        if (name.find("7900") != std::string::npos || name.find("7800") != std::string::npos ||
            name.find("7700") != std::string::npos || name.find("7600") != std::string::npos) return "RDNA 3";
        if (name.find("6950") != std::string::npos || name.find("6900") != std::string::npos ||
            name.find("6800") != std::string::npos || name.find("6700") != std::string::npos ||
            name.find("6600") != std::string::npos) return "RDNA 2";
        return "AMD Radeon";
    }
    if (vid == 0x8086) {
        if (name.find("Arc B") != std::string::npos) return "Xe2 Battlemage";
        if (name.find("Arc A") != std::string::npos) return "Xe-HPG Alchemist";
        return "Intel Graphics";
    }
    return "Standard GPU";
}

std::string decode_nvml_throttle(unsigned long long reasons) {
    if (reasons == 0) return "None";
    std::string s;
    auto add = [&](unsigned long long bit, const char* label) {
        if (reasons & bit) {
            if (!s.empty()) s += ", ";
            s += label;
        }
    };
    add(0x0000000000000001ULL, "Idle");
    add(0x0000000000000004ULL, "Power Cap");
    add(0x0000000000000008ULL, "HW Slowdown");
    add(0x0000000000000020ULL, "SW Thermal");
    add(0x0000000000000040ULL, "HW Thermal");
    add(0x0000000000000080ULL, "HW Power Brake");
    return s.empty() ? "Active" : s;
}

} // namespace

struct GpuMonitor::Impl {
    NvmlApi nvml;
    std::vector<GpuTelemetry> base_gpus;
    uint64_t poll_tick = 0;
    double cached_pcie_tx[8] = {};
    double cached_pcie_rx[8] = {};

    PDH_HQUERY pdh_query = nullptr;
    PDH_HCOUNTER gpu_eng_counter = nullptr;
    PDH_HCOUNTER gpu_ded_counter = nullptr;
    PDH_HCOUNTER gpu_shr_counter = nullptr;
    bool pdh_ok = false;

    void enumerate_dxgi() {
        base_gpus.clear();
        IDXGIFactory1* factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
            return;
        }
        UINT idx = 0;
        IDXGIAdapter1* adapter = nullptr;
        while (factory->EnumAdapters1(idx, &adapter) != DXGI_ERROR_NOT_FOUND) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                    GpuTelemetry g;
                    g.index = static_cast<uint32_t>(base_gpus.size());
                    g.name = win::wide_to_utf8(desc.Description);
                    g.vendor_id = desc.VendorId;
                    g.device_id = desc.DeviceId;
                    g.subsys_id = desc.SubSysId;
                    g.revision = desc.Revision;
                    g.vendor = vendor_name_from_id(desc.VendorId);
                    g.architecture = decode_gpu_arch(desc.VendorId, g.name);
                    g.luid = (static_cast<uint64_t>(static_cast<uint32_t>(desc.AdapterLuid.HighPart)) << 32) |
                             static_cast<uint32_t>(desc.AdapterLuid.LowPart);
                    g.dedicated_vram_total_mb = desc.DedicatedVideoMemory / (1024ULL * 1024ULL);
                    g.shared_mem_total_mb = desc.SharedSystemMemory / (1024ULL * 1024ULL);
                    g.ray_tracing_capable = (g.name.find("RTX") != std::string::npos ||
                                             g.name.find("RX 6") != std::string::npos ||
                                             g.name.find("RX 7") != std::string::npos ||
                                             g.name.find("RX 9") != std::string::npos ||
                                             g.name.find("Arc") != std::string::npos);
                    g.api_source = "DXGI + PDH";
                    base_gpus.push_back(std::move(g));
                }
            }
            adapter->Release();
            ++idx;
        }
        factory->Release();
    }
};

GpuMonitor::GpuMonitor() : impl_(std::make_unique<Impl>()) {}

GpuMonitor::~GpuMonitor() {
    if (impl_) {
        if (impl_->pdh_query) PdhCloseQuery(impl_->pdh_query);
        impl_->nvml.unload();
    }
}

void GpuMonitor::initialize() {
    impl_->enumerate_dxgi();
    impl_->nvml.load();

    bool all_nvidia = impl_->nvml.initialized && !impl_->base_gpus.empty();
    for (const auto& g : impl_->base_gpus) {
        if (g.vendor_id != 0x10DE) { all_nvidia = false; break; }
    }

    if (!all_nvidia && PdhOpenQueryW(nullptr, 0, &impl_->pdh_query) == ERROR_SUCCESS) {
        bool ok1 = (PdhAddEnglishCounterW(impl_->pdh_query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &impl_->gpu_eng_counter) == ERROR_SUCCESS);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &impl_->gpu_ded_counter);
        PdhAddEnglishCounterW(impl_->pdh_query, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &impl_->gpu_shr_counter);
        if (ok1) {
            PdhCollectQueryData(impl_->pdh_query);
            impl_->pdh_ok = true;
        }
    }
}

void GpuMonitor::on_hardware_change() {
    impl_->enumerate_dxgi();
}

void GpuMonitor::poll(SensorEngine& engine, std::vector<GpuTelemetry>& out_gpus) {
    out_gpus = impl_->base_gpus;

    /* 1. Universal Windows PDH GPU Engine & Adapter Memory fallback.
       Only needed when at least one non-NVML GPU (AMD, Intel, etc.) is present —
       skipping PDH wildcard GPU Engine enumeration when NVML covers all GPUs cuts
       poll latency by ~40 ms on multi-hundred-process systems. */
    bool all_nvidia_with_nvml = impl_->nvml.initialized && !out_gpus.empty();
    for (const auto& g : out_gpus) {
        if (g.vendor_id != 0x10DE) { all_nvidia_with_nvml = false; break; }
    }

    std::unordered_map<uint64_t, double> luid_3d, luid_copy, luid_enc, luid_dec, luid_comp;
    std::unordered_map<uint64_t, uint64_t> luid_ded_mb, luid_shr_mb;

    if (!all_nvidia_with_nvml && impl_->pdh_query && impl_->pdh_ok && PdhCollectQueryData(impl_->pdh_query) == ERROR_SUCCESS) {
        auto parse_luid = [](const wchar_t* inst) -> uint64_t {
            const wchar_t* p = wcsstr(inst, L"luid_0x");
            if (!p) return 0;
            unsigned long hi = 0, lo = 0;
            if (swscanf_s(p, L"luid_0x%lx_0x%lx", &hi, &lo) == 2) {
                return (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
            }
            return 0;
        };

        if (impl_->gpu_eng_counter) {
            DWORD sz = 0, cnt = 0;
            if (PdhGetFormattedCounterArrayW(impl_->gpu_eng_counter, PDH_FMT_DOUBLE, &sz, &cnt, nullptr) == PDH_MORE_DATA && sz > 0) {
                std::vector<BYTE> buf(sz);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
                if (PdhGetFormattedCounterArrayW(impl_->gpu_eng_counter, PDH_FMT_DOUBLE, &sz, &cnt, items) == ERROR_SUCCESS) {
                    for (DWORD i = 0; i < cnt; ++i) {
                        if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                        double v = items[i].FmtValue.doubleValue;
                        if (v <= 0.0) continue;
                        uint64_t luid = parse_luid(items[i].szName);
                        if (wcsstr(items[i].szName, L"engtype_3D")) luid_3d[luid] += v;
                        else if (wcsstr(items[i].szName, L"engtype_Copy")) luid_copy[luid] += v;
                        else if (wcsstr(items[i].szName, L"engtype_VideoEncode")) luid_enc[luid] += v;
                        else if (wcsstr(items[i].szName, L"engtype_VideoDecode")) luid_dec[luid] += v;
                        else if (wcsstr(items[i].szName, L"engtype_Compute")) luid_comp[luid] += v;
                    }
                }
            }
        }
        auto read_mem_counter = [&](PDH_HCOUNTER counter, std::unordered_map<uint64_t, uint64_t>& dst) {
            if (!counter) return;
            DWORD sz = 0, cnt = 0;
            if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &sz, &cnt, nullptr) == PDH_MORE_DATA && sz > 0) {
                std::vector<BYTE> buf(sz);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
                if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &sz, &cnt, items) == ERROR_SUCCESS) {
                    for (DWORD i = 0; i < cnt; ++i) {
                        if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                        uint64_t luid = parse_luid(items[i].szName);
                        dst[luid] = static_cast<uint64_t>(items[i].FmtValue.largeValue) / (1024ULL * 1024ULL);
                    }
                }
            }
        };
        read_mem_counter(impl_->gpu_ded_counter, luid_ded_mb);
        read_mem_counter(impl_->gpu_shr_counter, luid_shr_mb);
    }

    for (auto& g : out_gpus) {
        g.gpu_util_percent = std::clamp(luid_3d[g.luid], 0.0, 100.0);
        g.copy_util_percent = std::clamp(luid_copy[g.luid], 0.0, 100.0);
        g.enc_util_percent = std::clamp(luid_enc[g.luid], 0.0, 100.0);
        g.dec_util_percent = std::clamp(luid_dec[g.luid], 0.0, 100.0);
        g.compute_util_percent = std::clamp(luid_comp[g.luid], 0.0, 100.0);
        if (luid_ded_mb.count(g.luid)) g.dedicated_vram_used_mb = luid_ded_mb[g.luid];
        if (luid_shr_mb.count(g.luid)) g.shared_mem_used_mb = luid_shr_mb[g.luid];
    }

    /* 2. Enrich NVIDIA GPUs via dynamic NVML (zero bundled proprietary binaries!) */
    if (impl_->nvml.initialized && impl_->nvml.DeviceGetCount_v2 && impl_->nvml.DeviceGetHandleByIndex_v2) {
        unsigned int nv_cnt = 0;
        char drv_ver[80] = {};
        if (impl_->nvml.SystemGetDriverVersion) {
            impl_->nvml.SystemGetDriverVersion(drv_ver, sizeof(drv_ver));
        }
        if (impl_->nvml.DeviceGetCount_v2(&nv_cnt) == NVML_SUCCESS) {
            for (unsigned int i = 0; i < nv_cnt; ++i) {
                nvmlDevice_t dev = nullptr;
                if (impl_->nvml.DeviceGetHandleByIndex_v2(i, &dev) != NVML_SUCCESS || !dev) continue;

                char nv_name[96] = {};
                if (impl_->nvml.DeviceGetName) impl_->nvml.DeviceGetName(dev, nv_name, sizeof(nv_name));

                /* Match DXGI GPU by vendor NVIDIA and name/index */
                GpuTelemetry* target = nullptr;
                for (auto& g : out_gpus) {
                    if (g.vendor_id == 0x10DE && (g.name.find(nv_name) != std::string::npos ||
                        std::string(nv_name).find(g.name) != std::string::npos)) {
                        target = &g;
                        break;
                    }
                }
                if (!target) {
                    for (auto& g : out_gpus) {
                        if (g.vendor_id == 0x10DE && g.api_source.find("NVML") == std::string::npos) {
                            target = &g;
                            break;
                        }
                    }
                }
                if (!target) continue;

                target->api_source = "NVML + DXGI + PDH";
                if (drv_ver[0]) target->driver_version = drv_ver;

                if (impl_->nvml.DeviceGetVbiosVersion) {
                    char vb[64] = {};
                    if (impl_->nvml.DeviceGetVbiosVersion(dev, vb, sizeof(vb)) == NVML_SUCCESS) {
                        target->vbios_version = vb;
                    }
                }
                if (impl_->nvml.DeviceGetPciInfo_v3) {
                    NvmlApi::nvmlPciInfo_t pci{};
                    if (impl_->nvml.DeviceGetPciInfo_v3(dev, &pci) == NVML_SUCCESS) {
                        target->pci_location = pci.busId;
                    }
                }

                unsigned int temp = 0;
                if (impl_->nvml.DeviceGetTemperature && impl_->nvml.DeviceGetTemperature(dev, 0, &temp) == NVML_SUCCESS) {
                    target->temp_c = static_cast<double>(temp);
                    target->temp_valid = true;
                }
                if (impl_->nvml.DeviceGetTemperatureThreshold) {
                    unsigned int t_slow = 0, t_shut = 0;
                    if (impl_->nvml.DeviceGetTemperatureThreshold(dev, 1, &t_slow) == NVML_SUCCESS) target->slowdown_temp_c = t_slow;
                    if (impl_->nvml.DeviceGetTemperatureThreshold(dev, 0, &t_shut) == NVML_SUCCESS) target->shutdown_temp_c = t_shut;
                }

                unsigned int fan = 0;
                if (impl_->nvml.DeviceGetFanSpeed && impl_->nvml.DeviceGetFanSpeed(dev, &fan) == NVML_SUCCESS) {
                    target->fan_percent = static_cast<double>(fan);
                    target->fan_valid = true;
                }

                unsigned int mw = 0, limit_mw = 0;
                if (impl_->nvml.DeviceGetPowerUsage && impl_->nvml.DeviceGetPowerUsage(dev, &mw) == NVML_SUCCESS) {
                    target->power_w = static_cast<double>(mw) / 1000.0;
                    target->power_valid = true;
                }
                if (impl_->nvml.DeviceGetPowerManagementLimit && impl_->nvml.DeviceGetPowerManagementLimit(dev, &limit_mw) == NVML_SUCCESS) {
                    target->power_limit_w = static_cast<double>(limit_mw) / 1000.0;
                }

                nvmlUtilization_t util{};
                if (impl_->nvml.DeviceGetUtilizationRates && impl_->nvml.DeviceGetUtilizationRates(dev, &util) == NVML_SUCCESS) {
                    target->gpu_util_percent = static_cast<double>(util.gpu);
                    target->mem_ctrl_util_percent = static_cast<double>(util.memory);
                }

                unsigned int enc = 0, dec = 0, sample_us = 0;
                if (impl_->nvml.DeviceGetEncoderUtilization && impl_->nvml.DeviceGetEncoderUtilization(dev, &enc, &sample_us) == NVML_SUCCESS) {
                    target->enc_util_percent = static_cast<double>(enc);
                }
                if (impl_->nvml.DeviceGetDecoderUtilization && impl_->nvml.DeviceGetDecoderUtilization(dev, &dec, &sample_us) == NVML_SUCCESS) {
                    target->dec_util_percent = static_cast<double>(dec);
                }

                unsigned int clk_gfx = 0, clk_mem = 0, max_gfx = 0, max_mem = 0;
                if (impl_->nvml.DeviceGetClockInfo) {
                    if (impl_->nvml.DeviceGetClockInfo(dev, 0, &clk_gfx) == NVML_SUCCESS) {
                        target->core_clock_mhz = static_cast<double>(clk_gfx);
                        target->clocks_valid = true;
                    }
                    if (impl_->nvml.DeviceGetClockInfo(dev, 2, &clk_mem) == NVML_SUCCESS) {
                        target->mem_clock_mhz = static_cast<double>(clk_mem);
                    }
                }
                if (impl_->nvml.DeviceGetMaxClockInfo) {
                    if (impl_->nvml.DeviceGetMaxClockInfo(dev, 0, &max_gfx) == NVML_SUCCESS) target->max_core_clock_mhz = max_gfx;
                    if (impl_->nvml.DeviceGetMaxClockInfo(dev, 2, &max_mem) == NVML_SUCCESS) target->max_mem_clock_mhz = max_mem;
                }

                nvmlMemory_t mem{};
                if (impl_->nvml.DeviceGetMemoryInfo && impl_->nvml.DeviceGetMemoryInfo(dev, &mem) == NVML_SUCCESS) {
                    target->dedicated_vram_total_mb = mem.total / (1024ULL * 1024ULL);
                    target->dedicated_vram_used_mb = mem.used / (1024ULL * 1024ULL);
                }

                unsigned int pgen = 0, pmaxgen = 0, pw = 0, pmaxw = 0;
                if (impl_->nvml.DeviceGetCurrPcieLinkGeneration && impl_->nvml.DeviceGetCurrPcieLinkGeneration(dev, &pgen) == NVML_SUCCESS) {
                    target->pcie_gen = pgen;
                    target->pcie_valid = true;
                }
                if (impl_->nvml.DeviceGetMaxPcieLinkGeneration && impl_->nvml.DeviceGetMaxPcieLinkGeneration(dev, &pmaxgen) == NVML_SUCCESS) target->pcie_max_gen = pmaxgen;
                if (impl_->nvml.DeviceGetCurrPcieLinkWidth && impl_->nvml.DeviceGetCurrPcieLinkWidth(dev, &pw) == NVML_SUCCESS) target->pcie_width = pw;
                if (impl_->nvml.DeviceGetMaxPcieLinkWidth && impl_->nvml.DeviceGetMaxPcieLinkWidth(dev, &pmaxw) == NVML_SUCCESS) target->pcie_max_width = pmaxw;

                /* nvmlDeviceGetPcieThroughput blocks internally for ~20 ms per direction to
                   sample hardware counters; sample every 5th tick to keep 1 Hz polling snappy. */
                if (impl_->nvml.DeviceGetPcieThroughput && i < 8) {
                    if ((impl_->poll_tick % 5) == 0) {
                        unsigned int tx_kb = 0, rx_kb = 0;
                        if (impl_->nvml.DeviceGetPcieThroughput(dev, 0, &tx_kb) == NVML_SUCCESS) impl_->cached_pcie_tx[i] = tx_kb / 1024.0;
                        if (impl_->nvml.DeviceGetPcieThroughput(dev, 1, &rx_kb) == NVML_SUCCESS) impl_->cached_pcie_rx[i] = rx_kb / 1024.0;
                    }
                    target->pcie_tx_mb_s = impl_->cached_pcie_tx[i];
                    target->pcie_rx_mb_s = impl_->cached_pcie_rx[i];
                }

                int ps = -1;
                if (impl_->nvml.DeviceGetPerformanceState && impl_->nvml.DeviceGetPerformanceState(dev, &ps) == NVML_SUCCESS) {
                    target->pstate = ps;
                }

                unsigned long long reasons = 0;
                if (impl_->nvml.DeviceGetCurrentClocksThrottleReasons && impl_->nvml.DeviceGetCurrentClocksThrottleReasons(dev, &reasons) == NVML_SUCCESS) {
                    target->throttle_reasons = decode_nvml_throttle(reasons);
                    target->power_throttling = (reasons & 0x04ULL) != 0;
                    target->thermal_throttling = (reasons & 0x60ULL) != 0;
                }
            }
        }
    }
    impl_->poll_tick++;

    /* 3. Publish sensors for each GPU */
    for (size_t i = 0; i < out_gpus.size(); ++i) {
        const auto& g = out_gpus[i];
        std::string prefix = "gpu." + std::to_string(i);
        std::string hwid = "gpu" + std::to_string(i);
        engine.update_sensor(prefix + ".util", hwid, g.name, "GPU Core Utilization",
            IS_CAT_GPU, IS_UNIT_PERCENT, g.gpu_util_percent, g.api_source, IS_MEAS_MEASURED);
        engine.update_sensor(prefix + ".vram.used", hwid, g.name, "Dedicated VRAM Used",
            IS_CAT_GPU, IS_UNIT_MEGABYTES, static_cast<double>(g.dedicated_vram_used_mb), g.api_source, IS_MEAS_MEASURED);
        if (g.dedicated_vram_total_mb > 0) {
            double pct = 100.0 * static_cast<double>(g.dedicated_vram_used_mb) / static_cast<double>(g.dedicated_vram_total_mb);
            engine.update_sensor(prefix + ".vram.pct", hwid, g.name, "VRAM Utilization",
                IS_CAT_GPU, IS_UNIT_PERCENT, pct, g.api_source, IS_MEAS_CALCULATED);
        }
        if (g.temp_valid) {
            engine.update_sensor(prefix + ".temp", hwid, g.name, "GPU Temperature",
                IS_CAT_GPU, IS_UNIT_CELSIUS, g.temp_c, "NVML", IS_MEAS_MEASURED);
        }
        if (g.power_valid) {
            engine.update_sensor(prefix + ".power", hwid, g.name, "GPU Board Power",
                IS_CAT_POWER, IS_UNIT_WATT, g.power_w, "NVML", IS_MEAS_MEASURED);
        }
        if (g.fan_valid) {
            engine.update_sensor(prefix + ".fan", hwid, g.name, "GPU Fan Speed",
                IS_CAT_COOLING, IS_UNIT_PERCENT, g.fan_percent, "NVML", IS_MEAS_MEASURED);
        }
        if (g.clocks_valid) {
            engine.update_sensor(prefix + ".clock.core", hwid, g.name, "GPU Core Clock",
                IS_CAT_GPU, IS_UNIT_MHZ, g.core_clock_mhz, "NVML", IS_MEAS_MEASURED);
            engine.update_sensor(prefix + ".clock.mem", hwid, g.name, "GPU Memory Clock",
                IS_CAT_GPU, IS_UNIT_MHZ, g.mem_clock_mhz, "NVML", IS_MEAS_MEASURED);
        }
        engine.update_sensor(prefix + ".enc", hwid, g.name, "Video Encoder Load",
            IS_CAT_GPU, IS_UNIT_PERCENT, g.enc_util_percent, g.api_source, IS_MEAS_MEASURED);
        engine.update_sensor(prefix + ".dec", hwid, g.name, "Video Decoder Load",
            IS_CAT_GPU, IS_UNIT_PERCENT, g.dec_util_percent, g.api_source, IS_MEAS_MEASURED);
    }
}

} // namespace ironsight
