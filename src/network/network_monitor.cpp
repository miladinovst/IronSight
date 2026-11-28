#include "hardware/providers.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <wlanapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace ironsight {

namespace {

std::string format_sockaddr(const SOCKADDR* sa) {
    if (!sa) return {};
    char buf[INET6_ADDRSTRLEN] = {};
    if (sa->sa_family == AF_INET) {
        inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, buf, sizeof(buf));
    } else if (sa->sa_family == AF_INET6) {
        inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, buf, sizeof(buf));
    }
    return buf;
}

std::string ipv4_to_str(DWORD addr) {
    in_addr a{};
    a.S_un.S_addr = addr;
    char buf[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &a, buf, sizeof(buf));
    return buf;
}

const char* tcp_state_name(DWORD st) {
    switch (st) {
        case MIB_TCP_STATE_CLOSED: return "CLOSED";
        case MIB_TCP_STATE_LISTEN: return "LISTEN";
        case MIB_TCP_STATE_SYN_SENT: return "SYN_SENT";
        case MIB_TCP_STATE_SYN_RCVD: return "SYN_RCVD";
        case MIB_TCP_STATE_ESTAB: return "ESTABLISHED";
        case MIB_TCP_STATE_FIN_WAIT1: return "FIN_WAIT1";
        case MIB_TCP_STATE_FIN_WAIT2: return "FIN_WAIT2";
        case MIB_TCP_STATE_CLOSE_WAIT: return "CLOSE_WAIT";
        case MIB_TCP_STATE_CLOSING: return "CLOSING";
        case MIB_TCP_STATE_LAST_ACK: return "LAST_ACK";
        case MIB_TCP_STATE_TIME_WAIT: return "TIME_WAIT";
        default: return "OTHER";
    }
}

struct PrevIfStats {
    uint64_t rx = 0;
    uint64_t tx = 0;
    uint64_t ts_us = 0;
};

} // namespace

struct NetworkMonitor::Impl {
    std::unordered_map<uint64_t, PrevIfStats> prev_stats;
    HMODULE wlan_dll = nullptr;
    decltype(&WlanOpenHandle) pWlanOpen = nullptr;
    decltype(&WlanCloseHandle) pWlanClose = nullptr;
    decltype(&WlanEnumInterfaces) pWlanEnum = nullptr;
    decltype(&WlanQueryInterface) pWlanQuery = nullptr;
    decltype(&WlanFreeMemory) pWlanFree = nullptr;
    double last_ping_ms = -1.0;
    double last_jitter_ms = -1.0;
    double last_dns_ms = -1.0;
    std::string last_target;
    bool wsa_ready = false;
};

NetworkMonitor::NetworkMonitor() : impl_(std::make_unique<Impl>()) {}

NetworkMonitor::~NetworkMonitor() {
    if (impl_) {
        if (impl_->wlan_dll) FreeLibrary(impl_->wlan_dll);
        if (impl_->wsa_ready) WSACleanup();
    }
}

void NetworkMonitor::initialize() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) impl_->wsa_ready = true;

    impl_->wlan_dll = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (impl_->wlan_dll) {
        impl_->pWlanOpen = reinterpret_cast<decltype(&WlanOpenHandle)>(GetProcAddress(impl_->wlan_dll, "WlanOpenHandle"));
        impl_->pWlanClose = reinterpret_cast<decltype(&WlanCloseHandle)>(GetProcAddress(impl_->wlan_dll, "WlanCloseHandle"));
        impl_->pWlanEnum = reinterpret_cast<decltype(&WlanEnumInterfaces)>(GetProcAddress(impl_->wlan_dll, "WlanEnumInterfaces"));
        impl_->pWlanQuery = reinterpret_cast<decltype(&WlanQueryInterface)>(GetProcAddress(impl_->wlan_dll, "WlanQueryInterface"));
        impl_->pWlanFree = reinterpret_cast<decltype(&WlanFreeMemory)>(GetProcAddress(impl_->wlan_dll, "WlanFreeMemory"));
    }
}

void NetworkMonitor::on_hardware_change() {
    impl_->prev_stats.clear();
}

void NetworkMonitor::poll(SensorEngine& engine, NetworkSnapshot& out_net, const std::vector<ProcessInfo>& procs) {
    out_net.adapters.clear();
    out_net.connections.clear();
    out_net.total_download_mbps = 0.0;
    out_net.total_upload_mbps = 0.0;
    out_net.last_ping_ms = impl_->last_ping_ms;
    out_net.last_jitter_ms = impl_->last_jitter_ms;
    out_net.last_dns_ms = impl_->last_dns_ms;
    out_net.last_ping_target = impl_->last_target;

    /* 1. Adapter addresses & config */
    ULONG buf_sz = 32768;
    std::vector<BYTE> abuf(buf_sz);
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_INCLUDE_PREFIX;
    ULONG ret = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr,
        reinterpret_cast<PIP_ADAPTER_ADDRESSES>(abuf.data()), &buf_sz);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        abuf.resize(buf_sz);
        ret = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr,
            reinterpret_cast<PIP_ADAPTER_ADDRESSES>(abuf.data()), &buf_sz);
    }

    std::unordered_map<uint64_t, NetworkAdapterTelemetry> by_luid;
    if (ret == NO_ERROR) {
        for (auto* aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(abuf.data()); aa != nullptr; aa = aa->Next) {
            if (aa->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            NetworkAdapterTelemetry na;
            na.luid = aa->Luid.Value;
            na.name = win::wide_to_utf8(aa->FriendlyName);
            na.description = win::wide_to_utf8(aa->Description);
            na.up = (aa->OperStatus == IfOperStatusUp);
            na.dhcp_enabled = (aa->Flags & IP_ADAPTER_DHCP_ENABLED) != 0;
            na.is_wifi = (aa->IfType == IF_TYPE_IEEE80211);
            if (aa->IfType == IF_TYPE_ETHERNET_CSMACD) na.type = "Ethernet";
            else if (aa->IfType == IF_TYPE_IEEE80211) na.type = "Wi-Fi";
            else if (aa->IfType == IF_TYPE_TUNNEL) na.type = "Tunnel";
            else na.type = "Other";
            na.link_speed_mbps = aa->TransmitLinkSpeed / 1000000ULL;

            if (aa->PhysicalAddressLength == 6) {
                char mac[24];
                std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                    aa->PhysicalAddress[0], aa->PhysicalAddress[1], aa->PhysicalAddress[2],
                    aa->PhysicalAddress[3], aa->PhysicalAddress[4], aa->PhysicalAddress[5]);
                na.mac_address = mac;
            }
            for (auto* ua = aa->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
                if (ua->Address.lpSockaddr->sa_family == AF_INET && na.ipv4_address.empty()) {
                    na.ipv4_address = format_sockaddr(ua->Address.lpSockaddr);
                } else if (ua->Address.lpSockaddr->sa_family == AF_INET6 && na.ipv6_address.empty()) {
                    na.ipv6_address = format_sockaddr(ua->Address.lpSockaddr);
                }
            }
            if (aa->FirstGatewayAddress && aa->FirstGatewayAddress->Address.lpSockaddr) {
                na.gateway = format_sockaddr(aa->FirstGatewayAddress->Address.lpSockaddr);
            }
            for (auto* dns = aa->FirstDnsServerAddress; dns != nullptr; dns = dns->Next) {
                std::string s = format_sockaddr(dns->Address.lpSockaddr);
                if (!s.empty()) {
                    if (!na.dns_servers.empty()) na.dns_servers += ", ";
                    na.dns_servers += s;
                }
            }
            by_luid[na.luid] = std::move(na);
        }
    }

    /* 2. 64-bit interface byte & error counters via GetIfTable2 */
    PMIB_IF_TABLE2 if_table = nullptr;
    uint64_t now_us = is_monotonic_time_us();
    if (GetIfTable2(&if_table) == NO_ERROR && if_table) {
        for (ULONG i = 0; i < if_table->NumEntries; ++i) {
            const auto& row = if_table->Table[i];
            auto it = by_luid.find(row.InterfaceLuid.Value);
            if (it == by_luid.end()) continue;
            auto& na = it->second;
            na.total_rx_bytes = row.InOctets;
            na.total_tx_bytes = row.OutOctets;
            na.rx_errors = row.InErrors;
            na.tx_errors = row.OutErrors;
            na.rx_discards = row.InDiscards;
            na.tx_discards = row.OutDiscards;
            if (na.link_speed_mbps == 0 && row.TransmitLinkSpeed > 0 && row.TransmitLinkSpeed < 1000000000000ULL) {
                na.link_speed_mbps = row.TransmitLinkSpeed / 1000000ULL;
            }

            auto pit = impl_->prev_stats.find(na.luid);
            if (pit != impl_->prev_stats.end() && now_us > pit->second.ts_us) {
                double dt = static_cast<double>(now_us - pit->second.ts_us) / 1e6;
                if (dt > 0.05 && na.total_rx_bytes >= pit->second.rx && na.total_tx_bytes >= pit->second.tx) {
                    na.download_mbps = (static_cast<double>(na.total_rx_bytes - pit->second.rx) * 8.0) / (dt * 1e6);
                    na.upload_mbps = (static_cast<double>(na.total_tx_bytes - pit->second.tx) * 8.0) / (dt * 1e6);
                }
            }
            impl_->prev_stats[na.luid] = PrevIfStats{na.total_rx_bytes, na.total_tx_bytes, now_us};
        }
        FreeMibTable(if_table);
    }

    /* 3. Optional Wi-Fi SSID & signal strength via wlanapi.dll */
    if (impl_->pWlanOpen && impl_->pWlanEnum && impl_->pWlanQuery && impl_->pWlanFree && impl_->pWlanClose) {
        DWORD neg_ver = 0;
        HANDLE hWlan = nullptr;
        if (impl_->pWlanOpen(2, nullptr, &neg_ver, &hWlan) == ERROR_SUCCESS && hWlan) {
            PWLAN_INTERFACE_INFO_LIST list = nullptr;
            if (impl_->pWlanEnum(hWlan, nullptr, &list) == ERROR_SUCCESS && list) {
                for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                    DWORD dsz = 0;
                    PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
                    WLAN_OPCODE_VALUE_TYPE op{};
                    if (impl_->pWlanQuery(hWlan, &list->InterfaceInfo[i].InterfaceGuid,
                            wlan_intf_opcode_current_connection, nullptr, &dsz,
                            reinterpret_cast<PVOID*>(&attr), &op) == ERROR_SUCCESS && attr) {
                        std::string ssid(reinterpret_cast<const char*>(attr->wlanAssociationAttributes.dot11Ssid.ucSSID),
                                         attr->wlanAssociationAttributes.dot11Ssid.uSSIDLength);
                        int sig = static_cast<int>(attr->wlanAssociationAttributes.wlanSignalQuality);
                        for (auto& [k, na] : by_luid) {
                            if (na.is_wifi && na.up) {
                                na.wifi_ssid = ssid;
                                na.wifi_signal_percent = sig;
                            }
                        }
                        impl_->pWlanFree(attr);
                    }
                }
                impl_->pWlanFree(list);
            }
            impl_->pWlanClose(hWlan, nullptr);
        }
    }

    for (auto& [k, na] : by_luid) {
        if (na.up && na.type != "Tunnel") {
            out_net.total_download_mbps += na.download_mbps;
            out_net.total_upload_mbps += na.upload_mbps;
        }
        out_net.adapters.push_back(std::move(na));
    }
    std::sort(out_net.adapters.begin(), out_net.adapters.end(), [](const auto& a, const auto& b) {
        if (a.up != b.up) return a.up > b.up;
        return a.link_speed_mbps > b.link_speed_mbps;
    });

    /* 4. Active TCP connections (top 120) mapped to process names */
    std::unordered_map<uint32_t, std::string> pid_names;
    for (const auto& p : procs) pid_names[p.pid] = p.name;

    DWORD tcp_sz = 0;
    if (GetExtendedTcpTable(nullptr, &tcp_sz, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == ERROR_INSUFFICIENT_BUFFER && tcp_sz > 0) {
        std::vector<BYTE> tbuf(tcp_sz);
        if (GetExtendedTcpTable(tbuf.data(), &tcp_sz, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR) {
            auto* tbl = reinterpret_cast<PMIB_TCPTABLE_OWNER_PID>(tbuf.data());
            DWORD limit = std::min<DWORD>(tbl->dwNumEntries, 120u);
            for (DWORD i = 0; i < limit; ++i) {
                const auto& r = tbl->table[i];
                NetworkConnectionInfo ci;
                ci.protocol = "TCP";
                ci.local_addr = ipv4_to_str(r.dwLocalAddr);
                ci.local_port = ntohs(static_cast<u_short>(r.dwLocalPort));
                ci.remote_addr = ipv4_to_str(r.dwRemoteAddr);
                ci.remote_port = ntohs(static_cast<u_short>(r.dwRemotePort));
                ci.state = tcp_state_name(r.dwState);
                ci.pid = r.dwOwningPid;
                auto it = pid_names.find(ci.pid);
                ci.process_name = (it != pid_names.end()) ? it->second : ("PID " + std::to_string(ci.pid));
                out_net.connections.push_back(std::move(ci));
            }
        }
    }

    /* 5. Publish network sensors */
    engine.update_sensor("net.total.down", "net0", "Network Total", "Download Speed",
        IS_CAT_NETWORK, IS_UNIT_MBPS, out_net.total_download_mbps, "IP Helper API", IS_MEAS_MEASURED);
    engine.update_sensor("net.total.up", "net0", "Network Total", "Upload Speed",
        IS_CAT_NETWORK, IS_UNIT_MBPS, out_net.total_upload_mbps, "IP Helper API", IS_MEAS_MEASURED);
    for (size_t i = 0; i < out_net.adapters.size(); ++i) {
        const auto& a = out_net.adapters[i];
        if (!a.up) continue;
        std::string pfx = "net.if." + std::to_string(i);
        engine.update_sensor(pfx + ".down", pfx, a.name, "Download Speed",
            IS_CAT_NETWORK, IS_UNIT_MBPS, a.download_mbps, "GetIfTable2", IS_MEAS_MEASURED);
        engine.update_sensor(pfx + ".up", pfx, a.name, "Upload Speed",
            IS_CAT_NETWORK, IS_UNIT_MBPS, a.upload_mbps, "GetIfTable2", IS_MEAS_MEASURED);
        if (a.wifi_signal_percent >= 0) {
            engine.update_sensor(pfx + ".wifi", pfx, a.name, "Wi-Fi Signal Quality",
                IS_CAT_NETWORK, IS_UNIT_PERCENT, static_cast<double>(a.wifi_signal_percent), "WLAN API", IS_MEAS_MEASURED);
        }
    }
}

void NetworkMonitor::run_connectivity_probe(const std::string& target, NetworkSnapshot& out_net) {
    if (target.empty()) return;
    impl_->last_target = target;

    /* DNS Resolution timing */
    uint64_t t0 = is_monotonic_time_us();
    ADDRINFOA hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    ADDRINFOA* res = nullptr;
    DWORD ip_addr = 0;
    if (getaddrinfo(target.c_str(), nullptr, &hints, &res) == 0 && res) {
        impl_->last_dns_ms = static_cast<double>(is_monotonic_time_us() - t0) / 1000.0;
        ip_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.S_un.S_addr;
        freeaddrinfo(res);
    }

    /* 4x ICMP Echo for Latency & Jitter */
    if (ip_addr != 0) {
        HANDLE hIcmp = IcmpCreateFile();
        if (hIcmp != INVALID_HANDLE_VALUE) {
            char payload[32] = "IronSightPing";
            BYTE reply_buf[sizeof(ICMP_ECHO_REPLY) + 64] = {};
            std::vector<double> rtts;
            for (int i = 0; i < 4; ++i) {
                DWORD rc = IcmpSendEcho(hIcmp, ip_addr, payload, sizeof(payload), nullptr, reply_buf, sizeof(reply_buf), 1500);
                if (rc > 0) {
                    auto* rep = reinterpret_cast<PICMP_ECHO_REPLY>(reply_buf);
                    if (rep->Status == IP_SUCCESS) rtts.push_back(static_cast<double>(rep->RoundTripTime));
                }
            }
            IcmpCloseHandle(hIcmp);
            if (!rtts.empty()) {
                double sum = 0.0;
                for (double r : rtts) sum += r;
                impl_->last_ping_ms = sum / static_cast<double>(rtts.size());
                double jit = 0.0;
                for (size_t i = 1; i < rtts.size(); ++i) jit += std::fabs(rtts[i] - rtts[i - 1]);
                impl_->last_jitter_ms = (rtts.size() > 1) ? (jit / static_cast<double>(rtts.size() - 1)) : 0.0;
            }
        }
    }
    out_net.last_ping_ms = impl_->last_ping_ms;
    out_net.last_jitter_ms = impl_->last_jitter_ms;
    out_net.last_dns_ms = impl_->last_dns_ms;
    out_net.last_ping_target = impl_->last_target;
}

} // namespace ironsight
