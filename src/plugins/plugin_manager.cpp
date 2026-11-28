#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"
#include "ironsight/plugin_api.h"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

namespace ironsight {

struct PluginEntry {
    LoadedPluginInfo info;
    HMODULE module = nullptr;
    IsPluginExports exports{};
};

struct PluginManager::Impl {
    mutable std::mutex mutex;
    std::vector<PluginEntry> entries;
};

PluginManager::PluginManager() : impl_(std::make_unique<Impl>()) {}

PluginManager::~PluginManager() {
    unload_all();
}

bool PluginManager::load_approved_plugin(const std::string& dll_path, std::string& error_out) {
    std::filesystem::path p(win::utf8_to_wide(dll_path));
    if (!std::filesystem::exists(p)) {
        error_out = "Plugin file not found: " + dll_path;
        return false;
    }

    /* Compute SHA-256 fingerprint using Windows CNG before loading */
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    uint8_t digest[32] = {};
    char hex[65] = {};
    if (is_sha256_bytes(bytes.data(), bytes.size(), digest) == IS_OK) {
        is_sha256_to_hex(digest, hex);
    }

    HMODULE mod = LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        error_out = "LoadLibraryExW failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    auto entry_fn = reinterpret_cast<IsPluginEntryFn>(GetProcAddress(mod, "ironsight_plugin_entry"));
    if (!entry_fn) {
        FreeLibrary(mod);
        error_out = "Missing ironsight_plugin_entry C ABI export";
        return false;
    }

    IsPluginExports exp{};
    if (entry_fn(IRONSIGHT_PLUGIN_API_VERSION, &exp) != IS_OK || !exp.get_info || !exp.poll_sensors) {
        FreeLibrary(mod);
        error_out = "Plugin rejected ABI version or returned incomplete export table";
        return false;
    }

    IsPluginInfo pinfo{};
    if (exp.get_info(&pinfo) != IS_OK || pinfo.api_version != IRONSIGHT_PLUGIN_API_VERSION) {
        FreeLibrary(mod);
        error_out = "Plugin ABI version mismatch";
        return false;
    }

    if (exp.initialize && exp.initialize() != IS_OK) {
        FreeLibrary(mod);
        error_out = "Plugin initialize() failed";
        return false;
    }

    PluginEntry pe;
    pe.module = mod;
    pe.exports = exp;
    pe.info.path = dll_path;
    pe.info.name = pinfo.name ? pinfo.name : "Unnamed Plugin";
    pe.info.version = pinfo.version ? pinfo.version : "1.0";
    pe.info.author = pinfo.author ? pinfo.author : "Unknown";
    pe.info.description = pinfo.description ? pinfo.description : "";
    pe.info.sha256 = hex;
    pe.info.loaded = true;
    pe.info.status = "Loaded (In-Process Native C ABI v1)";

    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->entries.push_back(std::move(pe));
    return true;
}

void PluginManager::unload_all() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (auto& e : impl_->entries) {
        if (e.exports.shutdown) {
            try { e.exports.shutdown(); } catch (...) {}
        }
        if (e.module) FreeLibrary(e.module);
    }
    impl_->entries.clear();
}

void PluginManager::poll_plugins(SensorEngine& engine) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto publish_cb = [](void* ctx, const IsPluginSensorSample* s) {
        if (!ctx || !s || !s->id || !s->name || !s->valid) return;
        auto* eng = static_cast<SensorEngine*>(ctx);
        eng->update_sensor(
            s->id,
            s->hardware_id ? s->hardware_id : "plugin",
            "Plugin Sensors",
            s->name,
            s->category,
            s->unit,
            s->value,
            "Native Plugin",
            s->measurement_type);
    };

    for (auto& e : impl_->entries) {
        if (e.info.loaded && e.exports.poll_sensors) {
            try {
                e.exports.poll_sensors(publish_cb, &engine);
            } catch (...) {
                e.info.status = "Error during poll";
            }
        }
    }
}

std::vector<LoadedPluginInfo> PluginManager::list_plugins() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<LoadedPluginInfo> out;
    for (const auto& e : impl_->entries) out.push_back(e.info);
    return out;
}

} // namespace ironsight
