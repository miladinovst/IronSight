#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketFd = SOCKET;
constexpr SocketFd kInvalidSock = INVALID_SOCKET;
inline void close_sock(SocketFd s) { closesocket(s); }
inline void set_sock_timeout(SocketFd s, int ms) {
    DWORD t = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
}
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketFd = int;
constexpr SocketFd kInvalidSock = -1;
inline void close_sock(SocketFd s) { ::close(s); }
inline void set_sock_timeout(SocketFd s, int ms) {
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}
#endif

#include <cstdio>
#include <cstring>
#include <sstream>

namespace ironsight {

RemoteMonitorServer::RemoteMonitorServer() = default;
RemoteMonitorServer::~RemoteMonitorServer() { stop(); }

bool RemoteMonitorServer::start(
    const std::string& bind_addr, uint16_t port, const std::string& auth_token,
    std::function<std::string()> metrics_provider,
    std::function<std::string()> json_provider) {
    stop();

#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::lock_guard<std::mutex> lk(mutex_);
        last_error_ = "WSAStartup failed";
        return false;
    }
#endif

    SocketFd s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidSock) {
        std::lock_guard<std::mutex> lk(mutex_);
        last_error_ = "Failed to create TCP socket";
#ifdef _WIN32
        WSACleanup();
#endif
        return false;
    }

    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    std::string safe_bind = bind_addr.empty() ? "127.0.0.1" : bind_addr;
    if (inet_pton(AF_INET, safe_bind.c_str(), &addr.sin_addr) != 1) {
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        safe_bind = "127.0.0.1";
    }

    /* Security invariant: refuse non-localhost bind without an auth token */
    if (safe_bind != "127.0.0.1" && auth_token.empty()) {
        close_sock(s);
#ifdef _WIN32
        WSACleanup();
#endif
        std::lock_guard<std::mutex> lk(mutex_);
        last_error_ = "Refused: binding outside 127.0.0.1 requires an authentication token.";
        return false;
    }

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0) {
        close_sock(s);
#ifdef _WIN32
        WSACleanup();
#endif
        std::lock_guard<std::mutex> lk(mutex_);
        last_error_ = "Bind/listen failed on " + safe_bind + ":" + std::to_string(port);
        return false;
    }

    {
        std::lock_guard<std::mutex> lk(mutex_);
        bind_addr_ = safe_bind;
        port_ = port;
        auth_token_ = auth_token;
        metrics_fn_ = std::move(metrics_provider);
        json_fn_ = std::move(json_provider);
        listen_socket_ = static_cast<uintptr_t>(s);
        last_error_.clear();
    }

    running_.store(true);
    thread_ = std::make_unique<std::thread>(&RemoteMonitorServer::server_loop, this);
    return true;
}

void RemoteMonitorServer::stop() {
    if (!running_.exchange(false)) return;
    SocketFd s = static_cast<SocketFd>(listen_socket_);
    if (s != kInvalidSock) {
        close_sock(s);
        listen_socket_ = static_cast<uintptr_t>(kInvalidSock);
    }
    if (thread_ && thread_->joinable()) thread_->join();
    thread_.reset();
#ifdef _WIN32
    WSACleanup();
#endif
}

bool RemoteMonitorServer::is_running() const { return running_.load(); }

std::string RemoteMonitorServer::endpoint_url() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return "http://" + bind_addr_ + ":" + std::to_string(port_) + "/metrics";
}

uint64_t RemoteMonitorServer::request_count() const { return requests_.load(); }

std::string RemoteMonitorServer::last_error() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return last_error_;
}

void RemoteMonitorServer::server_loop() {
    while (running_.load()) {
        SocketFd ls = static_cast<SocketFd>(listen_socket_);
        if (ls == kInvalidSock) break;

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        timeval tv{0, 200000};
        int ready = select(static_cast<int>(ls) + 1, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        SocketFd cs = accept(ls, nullptr, nullptr);
        if (cs == kInvalidSock) continue;

        set_sock_timeout(cs, 2000);

        char req_buf[4096] = {};
        int n = static_cast<int>(recv(cs, req_buf, sizeof(req_buf) - 1, 0));
        if (n > 0) {
            requests_.fetch_add(1);
            std::string req(req_buf, static_cast<size_t>(n));
            std::string path = "/";
            auto sp1 = req.find(' ');
            if (sp1 != std::string::npos) {
                auto sp2 = req.find(' ', sp1 + 1);
                if (sp2 != std::string::npos) path = req.substr(sp1 + 1, sp2 - sp1 - 1);
            }

            std::string expected_token;
            std::function<std::string()> mfn, jfn;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                expected_token = auth_token_;
                mfn = metrics_fn_;
                jfn = json_fn_;
            }

            bool authorized = true;
            if (!expected_token.empty()) {
                authorized = false;
                std::string needle = "Authorization: Bearer ";
                auto pos = req.find(needle);
                if (pos != std::string::npos) {
                    auto end = req.find("\r\n", pos);
                    std::string provided = req.substr(pos + needle.size(),
                        (end == std::string::npos ? req.size() : end) - (pos + needle.size()));
                    if (provided.size() == expected_token.size() &&
                        is_constant_time_equal(provided.data(), expected_token.data(), expected_token.size())) {
                        authorized = true;
                    }
                }
            }

            std::string status = "200 OK";
            std::string ctype = "text/plain; charset=utf-8";
            std::string body;

            if (!authorized) {
                status = "401 Unauthorized";
                body = "Unauthorized\n";
            } else if (path == "/metrics") {
                ctype = "text/plain; version=0.0.4; charset=utf-8";
                body = mfn ? mfn() : "";
            } else if (path == "/api/v1/snapshot") {
                ctype = "application/json; charset=utf-8";
                body = jfn ? jfn() : "{}";
            } else if (path == "/api/v1/health" || path == "/") {
                ctype = "application/json; charset=utf-8";
                body = "{\"status\":\"ok\",\"app\":\"IronSight\",\"version\":\"" IRONSIGHT_VERSION_STRING "\"}\n";
            } else {
                status = "404 Not Found";
                body = "Not Found\n";
            }

            std::ostringstream resp;
            resp << "HTTP/1.1 " << status << "\r\n"
                 << "Content-Type: " << ctype << "\r\n"
                 << "Content-Length: " << body.size() << "\r\n"
                 << "Cache-Control: no-store\r\n"
                 << "Connection: close\r\n\r\n"
                 << body;
            std::string wire = resp.str();
            send(cs, wire.data(), static_cast<int>(wire.size()), 0);
        }
        close_sock(cs);
    }
}

std::string RemoteMonitorServer::fetch_remote_metrics(const std::string& host, uint16_t port, const std::string& token, std::string& err_out) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        err_out = "WSAStartup failed";
        return {};
    }
#endif

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string port_s = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) {
        err_out = "Could not resolve host " + host;
#ifdef _WIN32
        WSACleanup();
#endif
        return {};
    }

    SocketFd s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == kInvalidSock) {
        freeaddrinfo(res);
#ifdef _WIN32
        WSACleanup();
#endif
        err_out = "Socket creation failed";
        return {};
    }

    set_sock_timeout(s, 2500);

    std::string out;
    if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0) {
        std::ostringstream req;
        req << "GET /metrics HTTP/1.1\r\nHost: " << host << "\r\nConnection: close\r\n";
        if (!token.empty()) req << "Authorization: Bearer " << token << "\r\n";
        req << "\r\n";
        std::string rs = req.str();
        send(s, rs.data(), static_cast<int>(rs.size()), 0);
        char buf[4096];
        int n = 0;
        while ((n = static_cast<int>(recv(s, buf, sizeof(buf), 0))) > 0) {
            out.append(buf, static_cast<size_t>(n));
            if (out.size() > 512 * 1024) break;
        }
        auto sep = out.find("\r\n\r\n");
        if (sep != std::string::npos) out = out.substr(sep + 4);
    } else {
        err_out = "Connection failed to " + host + ":" + port_s;
    }

    close_sock(s);
    freeaddrinfo(res);
#ifdef _WIN32
    WSACleanup();
#endif
    return out;
}

} // namespace ironsight
