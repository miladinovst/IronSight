#include "ironsight/engine.hpp"
#include "platform/win_helpers.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <cstdlib>
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ironsight {

std::string AppConfig::default_data_dir() {
#ifdef _WIN32
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        std::filesystem::path dir = std::filesystem::path(path) / L"IronSight";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return win::wide_to_utf8(dir.wstring());
    }
    return ".";
#else
    std::filesystem::path dir;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && xdg[0]) {
        dir = std::filesystem::path(xdg) / "ironsight";
    } else if (const char* home = std::getenv("HOME"); home && home[0]) {
        dir = std::filesystem::path(home) / ".local" / "share" / "ironsight";
    } else {
        dir = "/tmp/ironsight";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.string();
#endif
}

AppConfig AppConfig::load(const std::string& path) {
    AppConfig cfg;
    std::ifstream f(win::to_fs_path(path));
    if (!f.is_open()) return cfg;

    std::string line;
    while (std::getline(f, line)) {
        line = win::trim_copy(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = win::trim_copy(line.substr(0, eq));
        std::string val = win::trim_copy(line.substr(eq + 1));
        try {
            if (key == "theme") cfg.theme = static_cast<AppTheme>(std::clamp(std::stoi(val), 0, 2));
            else if (key == "accent_rgb") cfg.accent_rgb = static_cast<uint32_t>(std::stoul(val, nullptr, 16));
            else if (key == "polling_interval_ms") cfg.polling_interval_ms = static_cast<uint32_t>(std::clamp(std::stoi(val), 250, 10000));
            else if (key == "fahrenheit") cfg.fahrenheit = (val == "1" || val == "true");
            else if (key == "always_on_top") cfg.always_on_top = (val == "1" || val == "true");
            else if (key == "compact_mode") cfg.compact_mode = (val == "1" || val == "true");
            else if (key == "minimize_to_tray") cfg.minimize_to_tray = (val == "1" || val == "true");
            else if (key == "redact_serials_on_export") cfg.redact_serials_on_export = (val == "1" || val == "true");
            else if (key == "remote_enabled") cfg.remote_enabled = (val == "1" || val == "true");
            else if (key == "remote_bind") cfg.remote_bind = val.empty() ? "127.0.0.1" : val;
            else if (key == "remote_port") cfg.remote_port = static_cast<uint16_t>(std::clamp(std::stoi(val), 1024, 65535));
            else if (key == "remote_token") cfg.remote_token = val;
            else if (key == "connectivity_tests_enabled") cfg.connectivity_tests_enabled = (val == "1" || val == "true");
            else if (key == "ping_target") cfg.ping_target = val.empty() ? "1.1.1.1" : val;
            else if (key == "tsdb_max_mb") cfg.tsdb_max_mb = static_cast<uint64_t>(std::clamp(std::stoi(val), 4, 2048));
        } catch (...) {
            // Safely ignore malformed individual config lines
        }
    }
    return cfg;
}

bool AppConfig::save(const std::string& path) const {
    std::error_code ec;
    auto p = win::to_fs_path(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    if (!f.is_open()) return false;

    char hex[16];
    std::snprintf(hex, sizeof(hex), "%06X", accent_rgb & 0xFFFFFFu);
    f << "# IronSight Configuration\n";
    f << "theme=" << static_cast<int>(theme) << "\n";
    f << "accent_rgb=" << hex << "\n";
    f << "polling_interval_ms=" << polling_interval_ms << "\n";
    f << "fahrenheit=" << (fahrenheit ? 1 : 0) << "\n";
    f << "always_on_top=" << (always_on_top ? 1 : 0) << "\n";
    f << "compact_mode=" << (compact_mode ? 1 : 0) << "\n";
    f << "minimize_to_tray=" << (minimize_to_tray ? 1 : 0) << "\n";
    f << "redact_serials_on_export=" << (redact_serials_on_export ? 1 : 0) << "\n";
    f << "remote_enabled=" << (remote_enabled ? 1 : 0) << "\n";
    f << "remote_bind=" << remote_bind << "\n";
    f << "remote_port=" << remote_port << "\n";
    f << "remote_token=" << remote_token << "\n";
    f << "connectivity_tests_enabled=" << (connectivity_tests_enabled ? 1 : 0) << "\n";
    f << "ping_target=" << ping_target << "\n";
    f << "tsdb_max_mb=" << tsdb_max_mb << "\n";
    return f.good();
}

} // namespace ironsight
