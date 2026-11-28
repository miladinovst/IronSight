#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace ironsight {

namespace {

#pragma pack(push, 1)
struct IstsFileHeader {
    char magic[4];      /* "ISTS" */
    uint32_t version;   /* 1 */
    uint64_t created_ms;
    uint32_t reserved;
};

struct IstsRecord {
    uint64_t ts_ms;
    uint32_t id_hash;
    double value;
    uint32_t crc32;
};
#pragma pack(pop)

static_assert(sizeof(IstsFileHeader) == 20, "ISTS header size mismatch");
static_assert(sizeof(IstsRecord) == 24, "ISTS record size mismatch");

uint32_t compute_record_crc(const IstsRecord& r) {
    return is_crc32(reinterpret_cast<const uint8_t*>(&r), sizeof(IstsRecord) - sizeof(uint32_t), 0);
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
                break;
        }
    }
    return out;
}

std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out.push_back(c);
    }
    return out;
}

std::string maybe_redact(const std::string& s, bool redact) {
    if (!redact || s.empty()) return s;
    return "[REDACTED]";
}

/* Thin cross-platform file I/O wrappers for .ists binary storage */
void* ists_open_file(const std::filesystem::path& p) {
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return (h == INVALID_HANDLE_VALUE) ? nullptr : static_cast<void*>(h);
#else
    int fd = ::open(p.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd < 0) return nullptr;
    return reinterpret_cast<void*>(static_cast<intptr_t>(fd + 1));
#endif
}

void ists_close_file(void* fh) {
    if (!fh) return;
#ifdef _WIN32
    CloseHandle(static_cast<HANDLE>(fh));
#else
    ::close(static_cast<int>(reinterpret_cast<intptr_t>(fh) - 1));
#endif
}

uint64_t ists_file_size(void* fh) {
    if (!fh) return 0;
#ifdef _WIN32
    LARGE_INTEGER sz{};
    return GetFileSizeEx(static_cast<HANDLE>(fh), &sz) ? static_cast<uint64_t>(sz.QuadPart) : 0;
#else
    struct stat st{};
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(fh) - 1);
    return (::fstat(fd, &st) == 0 && st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0;
#endif
}

void ists_truncate(void* fh, uint64_t new_size) {
    if (!fh) return;
#ifdef _WIN32
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(new_size);
    SetFilePointerEx(static_cast<HANDLE>(fh), li, nullptr, FILE_BEGIN);
    SetEndOfFile(static_cast<HANDLE>(fh));
#else
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(fh) - 1);
    (void)::ftruncate(fd, static_cast<off_t>(new_size));
#endif
}

size_t ists_read_at(void* fh, uint64_t off, void* buf, size_t len) {
    if (!fh) return 0;
#ifdef _WIN32
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(off);
    SetFilePointerEx(static_cast<HANDLE>(fh), li, nullptr, FILE_BEGIN);
    DWORD rd = 0;
    return ReadFile(static_cast<HANDLE>(fh), buf, static_cast<DWORD>(len), &rd, nullptr) ? static_cast<size_t>(rd) : 0;
#else
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(fh) - 1);
    ssize_t n = ::pread(fd, buf, len, static_cast<off_t>(off));
    return (n > 0) ? static_cast<size_t>(n) : 0;
#endif
}

size_t ists_write_at(void* fh, uint64_t off, const void* buf, size_t len) {
    if (!fh) return 0;
#ifdef _WIN32
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(off);
    SetFilePointerEx(static_cast<HANDLE>(fh), li, nullptr, FILE_BEGIN);
    DWORD wr = 0;
    return WriteFile(static_cast<HANDLE>(fh), buf, static_cast<DWORD>(len), &wr, nullptr) ? static_cast<size_t>(wr) : 0;
#else
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(fh) - 1);
    ssize_t n = ::pwrite(fd, buf, len, static_cast<off_t>(off));
    return (n > 0) ? static_cast<size_t>(n) : 0;
#endif
}

} // namespace

TimeSeriesStore::TimeSeriesStore() = default;
TimeSeriesStore::~TimeSeriesStore() { close(); }

bool TimeSeriesStore::open(const std::string& file_path, uint64_t max_bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_handle_) {
        flush_locked();
        ists_close_file(file_handle_);
        file_handle_ = nullptr;
    }
    path_ = file_path;
    max_bytes_ = std::max<uint64_t>(max_bytes, 1024ULL * 1024ULL);
    record_count_ = 0;

    std::error_code ec;
    auto p = win::to_fs_path(path_);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);

    void* fh = ists_open_file(p);
    if (!fh) return false;

    uint64_t sz = ists_file_size(fh);
    auto write_fresh_hdr = [&]() {
        ists_truncate(fh, 0);
        IstsFileHeader hdr{};
        std::memcpy(hdr.magic, "ISTS", 4);
        hdr.version = 1;
        hdr.created_ms = is_wall_time_ms();
        ists_write_at(fh, 0, &hdr, sizeof(hdr));
    };

    if (sz < sizeof(IstsFileHeader)) {
        write_fresh_hdr();
    } else {
        IstsFileHeader hdr{};
        if (ists_read_at(fh, 0, &hdr, sizeof(hdr)) != sizeof(hdr) ||
            std::memcmp(hdr.magic, "ISTS", 4) != 0 || hdr.version != 1) {
            write_fresh_hdr();
        } else {
            /* Truncate any trailing partial record left by an interrupted write */
            uint64_t payload = sz - sizeof(IstsFileHeader);
            uint64_t valid_recs = payload / sizeof(IstsRecord);
            uint64_t aligned_sz = sizeof(IstsFileHeader) + valid_recs * sizeof(IstsRecord);
            if (aligned_sz < sz) ists_truncate(fh, aligned_sz);
            record_count_ = valid_recs;
        }
    }
    file_handle_ = fh;
    return true;
}

void TimeSeriesStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_handle_) {
        flush_locked();
        ists_close_file(file_handle_);
        file_handle_ = nullptr;
    }
}

void TimeSeriesStore::append_snapshot(const SensorSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!file_handle_) return;
    for (const auto& s : snapshot.sensors) {
        if (!s.has_value || s.quality == IS_QUALITY_UNAVAILABLE) continue;
        if (s.id.rfind("cpu.core.", 0) == 0) continue;
        write_buffer_.push_back(PendingRecord{snapshot.timestamp_wall_ms, win::fnv1a_32(s.id), s.current});
    }
    if (write_buffer_.size() >= 120) {
        flush_locked();
    }
}

void TimeSeriesStore::flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    flush_locked();
}

void TimeSeriesStore::flush_locked() {
    if (!file_handle_ || write_buffer_.empty()) return;
    std::vector<IstsRecord> recs;
    recs.reserve(write_buffer_.size());
    for (const auto& p : write_buffer_) {
        IstsRecord r{};
        r.ts_ms = p.ts_ms;
        r.id_hash = p.id_hash;
        r.value = p.value;
        r.crc32 = compute_record_crc(r);
        recs.push_back(r);
    }
    uint64_t end_off = ists_file_size(file_handle_);
    size_t wr = ists_write_at(file_handle_, end_off, recs.data(), recs.size() * sizeof(IstsRecord));
    record_count_ += wr / sizeof(IstsRecord);
    write_buffer_.clear();
    enforce_retention_locked();
}

void TimeSeriesStore::enforce_retention_locked() {
    if (!file_handle_) return;
    uint64_t sz = ists_file_size(file_handle_);
    if (sz <= max_bytes_) return;

    /* Compact file: retain the newest 70% of records */
    uint64_t total_recs = (sz - sizeof(IstsFileHeader)) / sizeof(IstsRecord);
    uint64_t keep_recs = (total_recs * 7) / 10;
    uint64_t skip_recs = total_recs - keep_recs;
    std::vector<IstsRecord> tail(keep_recs);
    size_t rd = ists_read_at(file_handle_, sizeof(IstsFileHeader) + skip_recs * sizeof(IstsRecord),
                             tail.data(), static_cast<size_t>(keep_recs * sizeof(IstsRecord)));
    if (rd > 0) {
        size_t wr = ists_write_at(file_handle_, sizeof(IstsFileHeader), tail.data(), rd);
        ists_truncate(file_handle_, sizeof(IstsFileHeader) + wr);
        record_count_ = wr / sizeof(IstsRecord);
    }
}

std::vector<TsdbPoint> TimeSeriesStore::query(const std::string& sensor_id, uint64_t from_ms, uint64_t to_ms, size_t max_points) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TsdbPoint> raw;
    uint32_t target_hash = win::fnv1a_32(sensor_id);

    if (file_handle_) {
        uint64_t sz = ists_file_size(file_handle_);
        uint64_t off = sizeof(IstsFileHeader);
        std::vector<IstsRecord> chunk(2048);
        while (off < sz) {
            size_t rd = ists_read_at(file_handle_, off, chunk.data(), chunk.size() * sizeof(IstsRecord));
            if (rd < sizeof(IstsRecord)) break;
            size_t n = rd / sizeof(IstsRecord);
            for (size_t i = 0; i < n; ++i) {
                const auto& r = chunk[i];
                if (r.id_hash == target_hash && r.ts_ms >= from_ms && r.ts_ms <= to_ms && compute_record_crc(r) == r.crc32) {
                    raw.push_back(TsdbPoint{r.ts_ms, r.value});
                }
            }
            off += n * sizeof(IstsRecord);
        }
    }
    for (const auto& p : write_buffer_) {
        if (p.id_hash == target_hash && p.ts_ms >= from_ms && p.ts_ms <= to_ms) {
            raw.push_back(TsdbPoint{p.ts_ms, p.value});
        }
    }

    if (raw.size() <= max_points || max_points < 2) return raw;

    std::vector<TsdbPoint> ds;
    ds.reserve(max_points);
    double step = static_cast<double>(raw.size()) / static_cast<double>(max_points);
    for (size_t b = 0; b < max_points; ++b) {
        size_t i0 = static_cast<size_t>(b * step);
        size_t i1 = std::min(raw.size(), static_cast<size_t>((b + 1) * step));
        if (i0 >= i1) continue;
        double sum = 0.0;
        for (size_t i = i0; i < i1; ++i) sum += raw[i].value;
        ds.push_back(TsdbPoint{raw[(i0 + i1) / 2].timestamp_wall_ms, sum / static_cast<double>(i1 - i0)});
    }
    return ds;
}

uint64_t TimeSeriesStore::file_size_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ists_file_size(file_handle_);
}

uint64_t TimeSeriesStore::record_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return record_count_ + write_buffer_.size();
}

std::string TimeSeriesStore::file_path() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return path_;
}

bool TimeSeriesStore::export_csv(const SensorSnapshot& snapshot, const std::string& path) {
    std::ofstream f(win::to_fs_path(path), std::ios::trunc);
    if (!f.is_open()) return false;
    f << "SensorID,Category,Hardware,Name,Current,Min,Max,Average,Unit,Quality,MeasurementType,Source\n";
    for (const auto& s : snapshot.sensors) {
        f << "\"" << s.id << "\","
          << "\"" << SensorEngine::category_to_string(s.category) << "\","
          << "\"" << s.group_name << "\","
          << "\"" << s.name << "\",";
        if (s.has_value) {
            f << std::fixed << std::setprecision(2) << s.current << "," << s.min_val << "," << s.max_val << "," << s.avg_val << ",";
        } else {
            f << ",,,,";
        }
        f << "\"" << SensorEngine::unit_to_string(s.unit) << "\","
          << "\"" << SensorEngine::quality_to_string(s.quality) << "\","
          << "\"" << SensorEngine::measurement_type_to_string(s.measurement_type) << "\","
          << "\"" << s.source << "\"\n";
    }
    return f.good();
}

void TimeSeriesStore::write_json(const FullSystemState& state, const SensorSnapshot& sensors, std::ostream& f, bool redact_serials) {
    f << "{\n";
    f << "  \"application\": \"IronSight\",\n";
    f << "  \"version\": \"" << IRONSIGHT_VERSION_STRING << "\",\n";
    f << "  \"timestamp_ms\": " << sensors.timestamp_wall_ms << ",\n";
    f << "  \"system\": {\n";
    f << "    \"os\": \"" << json_escape(state.motherboard.os_name) << "\",\n";
    f << "    \"build\": \"" << json_escape(state.motherboard.os_build) << "\",\n";
    f << "    \"motherboard\": \"" << json_escape(std::string(state.motherboard.smbios.board_manufacturer) + " " + state.motherboard.smbios.board_product) << "\",\n";
    f << "    \"bios\": \"" << json_escape(state.motherboard.smbios.bios_version) << "\",\n";
    f << "    \"board_serial\": \"" << json_escape(maybe_redact(state.motherboard.smbios.board_serial, redact_serials)) << "\",\n";
    f << "    \"uefi\": " << (state.motherboard.security.uefi_boot ? "true" : "false") << ",\n";
    f << "    \"secure_boot\": " << (state.motherboard.security.secure_boot_enabled ? "true" : "false") << ",\n";
    f << "    \"tpm\": \"" << json_escape(state.motherboard.security.tpm_version) << "\"\n";
    f << "  },\n";
    f << "  \"cpu\": {\n";
    f << "    \"brand\": \"" << json_escape(state.cpu.identity.brand) << "\",\n";
    f << "    \"codename\": \"" << json_escape(state.cpu.identity.codename) << "\",\n";
    f << "    \"cores\": " << state.cpu.identity.physical_cores << ",\n";
    f << "    \"threads\": " << state.cpu.identity.logical_processors << ",\n";
    f << "    \"load_percent\": " << std::fixed << std::setprecision(2) << state.cpu.package_load_percent << ",\n";
    f << "    \"effective_mhz\": " << state.cpu.effective_clock_mhz << "\n";
    f << "  },\n";
    f << "  \"gpus\": [\n";
    for (size_t i = 0; i < state.gpus.size(); ++i) {
        const auto& g = state.gpus[i];
        f << "    {\"name\":\"" << json_escape(g.name) << "\",\"vram_mb\":" << g.dedicated_vram_total_mb
          << ",\"util\":" << g.gpu_util_percent << ",\"temp_c\":" << g.temp_c << ",\"power_w\":" << g.power_w << "}"
          << (i + 1 < state.gpus.size() ? "," : "") << "\n";
    }
    f << "  ],\n";
    f << "  \"storage\": [\n";
    for (size_t i = 0; i < state.storage.drives.size(); ++i) {
        const auto& d = state.storage.drives[i];
        f << "    {\"model\":\"" << json_escape(d.model) << "\",\"serial\":\""
          << json_escape(maybe_redact(d.serial, redact_serials)) << "\",\"bus\":\"" << json_escape(d.bus_type)
          << "\",\"health\":\"" << json_escape(d.health_status) << "\",\"temp_c\":" << d.temp_c
          << ",\"wear_pct\":" << static_cast<int>(d.percentage_used) << "}"
          << (i + 1 < state.storage.drives.size() ? "," : "") << "\n";
    }
    f << "  ],\n";
    f << "  \"sensors\": [\n";
    for (size_t i = 0; i < sensors.sensors.size(); ++i) {
        const auto& s = sensors.sensors[i];
        f << "    {\"id\":\"" << json_escape(s.id) << "\",\"name\":\"" << json_escape(s.name)
          << "\",\"value\":" << s.current << ",\"min\":" << s.min_val << ",\"max\":" << s.max_val
          << ",\"avg\":" << s.avg_val << ",\"unit\":\"" << json_escape(SensorEngine::unit_to_string(s.unit))
          << "\",\"source\":\"" << json_escape(s.source) << "\",\"valid\":" << (s.has_value ? "true" : "false") << "}"
          << (i + 1 < sensors.sensors.size() ? "," : "") << "\n";
    }
    f << "  ]\n}\n";
}

bool TimeSeriesStore::export_json(const FullSystemState& state, const SensorSnapshot& sensors, const std::string& path, bool redact_serials) {
    std::ofstream f(win::to_fs_path(path), std::ios::trunc);
    if (!f.is_open()) return false;
    write_json(state, sensors, f, redact_serials);
    return f.good();
}

bool TimeSeriesStore::export_html_report(const FullSystemState& state, const SensorSnapshot& sensors, const std::string& path, bool redact_serials) {
    std::ofstream f(win::to_fs_path(path), std::ios::trunc);
    if (!f.is_open()) return false;
    f << "<!DOCTYPE html><html lang='en'><head><meta charset='UTF-8'><title>IronSight Hardware Diagnostic Report</title>"
      << "<style>body{font-family:-apple-system,Segoe UI,sans-serif;background:#ffffff;color:#1f2328;margin:0;padding:28px;}"
      << "h1{margin:0 0 4px;font-size:22px;}h2{margin:24px 0 8px;font-size:15px;border-bottom:1px solid #d0d7de;padding-bottom:4px;color:#0969da;}"
      << ".sub{color:#57606a;margin-bottom:18px;}table{width:100%;border-collapse:collapse;font-size:13px;border:1px solid #d0d7de;}"
      << "th,td{padding:7px 10px;border-bottom:1px solid #e5e8ec;text-align:left;}th{background:#f6f8fa;}"
      << ".num{font-family:Consolas,monospace;text-align:right;}</style></head><body>";
    f << "<h1>IronSight Hardware Diagnostic Report</h1><div class='sub'>Generated by IronSight v" IRONSIGHT_VERSION_STRING
      << " &middot; " << html_escape(state.motherboard.os_name) << " (" << html_escape(state.motherboard.os_build) << ")</div>";

    f << "<h2>System Summary</h2><table><tr><th>Component</th><th>Details</th></tr>"
      << "<tr><td>Processor</td><td>" << html_escape(state.cpu.identity.brand) << " (" << state.cpu.identity.physical_cores
      << "C / " << state.cpu.identity.logical_processors << "T, " << html_escape(state.cpu.identity.codename) << ")</td></tr>"
      << "<tr><td>Motherboard</td><td>" << html_escape(state.motherboard.smbios.board_manufacturer) << " "
      << html_escape(state.motherboard.smbios.board_product) << " &middot; BIOS " << html_escape(state.motherboard.smbios.bios_version)
      << " &middot; Serial: " << html_escape(maybe_redact(state.motherboard.smbios.board_serial, redact_serials)) << "</td></tr>"
      << "<tr><td>Security</td><td>" << (state.motherboard.security.uefi_boot ? "UEFI" : "Legacy BIOS")
      << " &middot; Secure Boot: " << (state.motherboard.security.secure_boot_enabled ? "Enabled" : "Disabled")
      << " &middot; " << html_escape(state.motherboard.security.tpm_version) << "</td></tr>"
      << "<tr><td>Memory</td><td>" << std::fixed << std::setprecision(1)
      << (static_cast<double>(state.memory.total_physical_bytes) / (1024.0 * 1024.0 * 1024.0)) << " GB Total ("
      << state.memory.load_percent << "% used)</td></tr></table>";

    if (!state.diagnostics.empty()) {
        f << "<h2>Diagnostics Findings</h2><table><tr><th>Severity</th><th>Title</th><th>Evidence</th><th>Recommended Action</th></tr>";
        for (const auto& d : state.diagnostics) {
            const char* sev = d.severity == IS_SEV_CRITICAL ? "CRITICAL" : (d.severity == IS_SEV_WARNING ? "WARNING" : "INFO");
            f << "<tr><td>" << sev << "</td><td>" << html_escape(d.title) << "</td><td>"
              << html_escape(d.supporting_measurements) << "</td><td>" << html_escape(d.recommended_actions) << "</td></tr>";
        }
        f << "</table>";
    }

    f << "<h2>Live Sensor Telemetry</h2><table><tr><th>Category</th><th>Hardware</th><th>Sensor</th><th class='num'>Current</th><th class='num'>Min</th><th class='num'>Max</th><th class='num'>Avg</th><th>Source</th></tr>";
    for (const auto& s : sensors.sensors) {
        if (s.id.rfind("cpu.core.", 0) == 0) continue;
        f << "<tr><td>" << SensorEngine::category_to_string(s.category) << "</td><td>" << html_escape(s.group_name)
          << "</td><td>" << html_escape(s.name) << "</td>";
        if (s.has_value) {
            const char* u = SensorEngine::unit_to_string(s.unit);
            f << "<td class='num'>" << SensorEngine::format_value(s.current, s.unit) << " " << u << "</td>"
              << "<td class='num'>" << SensorEngine::format_value(s.min_val, s.unit) << "</td>"
              << "<td class='num'>" << SensorEngine::format_value(s.max_val, s.unit) << "</td>"
              << "<td class='num'>" << SensorEngine::format_value(s.avg_val, s.unit) << "</td>";
        } else {
            f << "<td colspan='4'>" << html_escape(s.error_state) << "</td>";
        }
        f << "<td>" << html_escape(s.source) << "</td></tr>";
    }
    f << "</table></body></html>";
    return f.good();
}

} // namespace ironsight
