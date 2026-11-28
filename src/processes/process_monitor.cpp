#include "hardware/providers.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <wintrust.h>
#include <softpub.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace ironsight {

namespace {

std::string to_lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_critical_process_name(const std::string& name, uint32_t pid) {
    if (pid <= 4) return true;
    static const std::unordered_set<std::string> kProtected = {
        "system", "registry", "memory compression", "smss.exe", "csrss.exe",
        "wininit.exe", "services.exe", "lsass.exe", "winlogon.exe", "dwm.exe",
        "fontdrvhost.exe", "svchost.exe", "ntoskrnl.exe", "secure system"
    };
    return kProtected.count(to_lower_copy(name)) > 0;
}

const char* priority_name_from_class(DWORD cls) {
    switch (cls) {
        case REALTIME_PRIORITY_CLASS: return "Realtime";
        case HIGH_PRIORITY_CLASS: return "High";
        case ABOVE_NORMAL_PRIORITY_CLASS: return "Above Normal";
        case NORMAL_PRIORITY_CLASS: return "Normal";
        case BELOW_NORMAL_PRIORITY_CLASS: return "Below Normal";
        case IDLE_PRIORITY_CLASS: return "Idle";
        default: return "Normal";
    }
}

uint64_t filetime_to_u64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

struct PrevProcCounters {
    uint64_t cpu_100ns = 0;
    uint64_t io_read = 0;
    uint64_t io_write = 0;
    uint64_t ts_us = 0;
};

} // namespace

struct ProcessMonitor::Impl {
    uint32_t logical_cpus = 1;
    std::unordered_map<uint32_t, PrevProcCounters> prev;
    std::unordered_map<std::string, std::string> sig_cache;

    std::string verify_signature_cached(const std::string& exe_path) {
        if (exe_path.empty()) return "System";
        auto it = sig_cache.find(exe_path);
        if (it != sig_cache.end()) return it->second;
        /* Keep signature verification bounded so polling stays ultra-fast */
        if (sig_cache.size() > 512) return "Not Checked";

        std::wstring wpath = win::utf8_to_wide(exe_path);
        WINTRUST_FILE_INFO fi{};
        fi.cbStruct = sizeof(fi);
        fi.pcwszFilePath = wpath.c_str();

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        WINTRUST_DATA wd{};
        wd.cbStruct = sizeof(wd);
        wd.dwUIChoice = WTD_UI_NONE;
        wd.fdwRevocationChecks = WTD_REVOKE_NONE; /* Never trigger network calls! */
        wd.dwUnionChoice = WTD_CHOICE_FILE;
        wd.pFile = &fi;
        wd.dwStateAction = WTD_STATEACTION_VERIFY;
        wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;

        LONG res = WinVerifyTrust(nullptr, &action, &wd);
        wd.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &wd);

        std::string status = (res == ERROR_SUCCESS) ? "Signed" : "Unsigned";
        sig_cache[exe_path] = status;
        return status;
    }
};

ProcessMonitor::ProcessMonitor() : impl_(std::make_unique<Impl>()) {}
ProcessMonitor::~ProcessMonitor() = default;

void ProcessMonitor::initialize() {
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    impl_->logical_cpus = std::max<uint32_t>(1u, si.dwNumberOfProcessors);
}

void ProcessMonitor::poll(SensorEngine& /*engine*/, std::vector<ProcessInfo>& out_procs) {
    out_procs.clear();
    win::ScopedHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap.valid()) return;

    uint64_t now_us = is_monotonic_time_us();
    FILETIME now_ft{};
    GetSystemTimeAsFileTime(&now_ft);
    uint64_t now_ft_u64 = filetime_to_u64(now_ft);

    std::unordered_map<uint32_t, PrevProcCounters> next_prev;
    next_prev.reserve(256);

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    int sig_checks_this_tick = 0;

    if (Process32FirstW(snap.get(), &pe)) {
        do {
            ProcessInfo pi;
            pi.pid = pe.th32ProcessID;
            pi.parent_pid = pe.th32ParentProcessID;
            pi.name = win::wide_to_utf8(pe.szExeFile);
            pi.thread_count = pe.cntThreads;
            pi.is_critical_system = is_critical_process_name(pi.name, pi.pid);
            pi.arch = "x64";
            pi.priority_name = "Normal";
            pi.signature_status = pi.is_critical_system ? "System" : "Unknown";

            if (pi.pid > 4) {
                win::ScopedHandle hp(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pi.pid));
                if (hp.valid()) {
                    wchar_t path_buf[MAX_PATH * 2] = {};
                    DWORD plen = static_cast<DWORD>(std::size(path_buf));
                    if (QueryFullProcessImageNameW(hp.get(), 0, path_buf, &plen)) {
                        pi.exe_path = win::wide_to_utf8(path_buf, static_cast<int>(plen));
                    }

                    DWORD hc = 0;
                    if (GetProcessHandleCount(hp.get(), &hc)) pi.handle_count = hc;
                    pi.priority_name = priority_name_from_class(GetPriorityClass(hp.get()));

                    BOOL is_wow64 = FALSE;
                    if (IsWow64Process(hp.get(), &is_wow64) && is_wow64) pi.arch = "x86";

                    PROCESS_MEMORY_COUNTERS_EX pmc{};
                    pmc.cb = sizeof(pmc);
                    if (GetProcessMemoryInfo(hp.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                        pi.working_set_bytes = pmc.WorkingSetSize;
                        pi.private_bytes = pmc.PrivateUsage;
                    }

                    FILETIME ct{}, et{}, kt{}, ut{};
                    uint64_t total_cpu_100ns = 0;
                    if (GetProcessTimes(hp.get(), &ct, &et, &kt, &ut)) {
                        total_cpu_100ns = filetime_to_u64(kt) + filetime_to_u64(ut);
                        pi.cpu_time_sec = static_cast<double>(total_cpu_100ns) / 1e7;
                        uint64_t c64 = filetime_to_u64(ct);
                        if (now_ft_u64 > c64) {
                            pi.uptime_sec = (now_ft_u64 - c64) / 10000000ULL;
                        }
                    }

                    IO_COUNTERS ioc{};
                    uint64_t io_r = 0, io_w = 0;
                    if (GetProcessIoCounters(hp.get(), &ioc)) {
                        io_r = ioc.ReadTransferCount;
                        io_w = ioc.WriteTransferCount;
                    }

                    auto pit = impl_->prev.find(pi.pid);
                    if (pit != impl_->prev.end() && now_us > pit->second.ts_us) {
                        double dt_sec = static_cast<double>(now_us - pit->second.ts_us) / 1e6;
                        if (dt_sec > 0.05) {
                            if (total_cpu_100ns >= pit->second.cpu_100ns) {
                                double dcpu_sec = static_cast<double>(total_cpu_100ns - pit->second.cpu_100ns) / 1e7;
                                pi.cpu_percent = std::clamp(100.0 * dcpu_sec / (dt_sec * static_cast<double>(impl_->logical_cpus)), 0.0, 100.0);
                            }
                            if (io_r >= pit->second.io_read) {
                                pi.disk_read_kb_s = static_cast<double>(io_r - pit->second.io_read) / (dt_sec * 1024.0);
                            }
                            if (io_w >= pit->second.io_write) {
                                pi.disk_write_kb_s = static_cast<double>(io_w - pit->second.io_write) / (dt_sec * 1024.0);
                            }
                        }
                    }
                    next_prev[pi.pid] = PrevProcCounters{total_cpu_100ns, io_r, io_w, now_us};

                    if (!pi.exe_path.empty()) {
                        auto sit = impl_->sig_cache.find(pi.exe_path);
                        if (sit != impl_->sig_cache.end()) {
                            pi.signature_status = sit->second;
                        } else if (sig_checks_this_tick < 2) {
                            pi.signature_status = impl_->verify_signature_cached(pi.exe_path);
                            sig_checks_this_tick++;
                        }
                    }
                }
            }
            out_procs.push_back(std::move(pi));
        } while (Process32NextW(snap.get(), &pe));
    }

    impl_->prev = std::move(next_prev);
    std::sort(out_procs.begin(), out_procs.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
        if (std::abs(a.cpu_percent - b.cpu_percent) > 0.05) return a.cpu_percent > b.cpu_percent;
        return a.working_set_bytes > b.working_set_bytes;
    });
}

bool ProcessMonitor::terminate_process(uint32_t pid, std::string& err_out) {
    if (pid <= 4 || pid == GetCurrentProcessId()) {
        err_out = "Protected system or self process cannot be terminated.";
        return false;
    }
    win::ScopedHandle hp(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid));
    if (!hp.valid()) {
        err_out = "Access denied or process already exited (may require elevation).";
        return false;
    }
    wchar_t path_buf[MAX_PATH] = {};
    DWORD plen = MAX_PATH;
    if (QueryFullProcessImageNameW(hp.get(), 0, path_buf, &plen)) {
        std::string full = win::wide_to_utf8(path_buf, static_cast<int>(plen));
        auto slash = full.find_last_of("\\/");
        std::string base = (slash == std::string::npos) ? full : full.substr(slash + 1);
        if (is_critical_process_name(base, pid)) {
            err_out = "Refused: '" + base + "' is a critical Windows system process.";
            return false;
        }
    }
    if (!TerminateProcess(hp.get(), 1)) {
        err_out = "TerminateProcess failed with Windows error " + std::to_string(GetLastError());
        return false;
    }
    return true;
}

bool ProcessMonitor::set_priority(uint32_t pid, uint32_t priority_class, std::string& err_out) {
    if (pid <= 4) {
        err_out = "Cannot modify priority of system kernel processes.";
        return false;
    }
    win::ScopedHandle hp(OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid));
    if (!hp.valid()) {
        err_out = "Access denied opening process for priority change.";
        return false;
    }
    if (!SetPriorityClass(hp.get(), priority_class)) {
        err_out = "SetPriorityClass failed (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    return true;
}

} // namespace ironsight
