/**
 * @file TcpPort.cpp
 * @brief Port over a local socket, for tests and for a simulator that plays
 *        the CrossPad.
 */
#include "twin/Port.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static void closeSocket(socket_t s) { closesocket(s); }
static constexpr int kShutBoth = SD_BOTH;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t INVALID_SOCKET = -1;
static void closeSocket(socket_t s) { ::close(s); }
static constexpr int kShutBoth = SHUT_RDWR;
#endif

namespace twin {
namespace {

class TcpPort final : public Port {
public:
    TcpPort(Receive receive, std::string name) : receive_(std::move(receive)), name_(std::move(name)) {
#ifdef _WIN32
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    }
    ~TcpPort() override {
        stop_ = true;
        for (socket_t s : {listen_.load(), peer_.load()})
            if (s != INVALID_SOCKET) ::shutdown(s, kShutBoth);
        if (thread_.joinable()) thread_.join();
        if (listen_ != INVALID_SOCKET) closeSocket(listen_);
    }
    bool connect(sockaddr_in at) {
        const socket_t s = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s == INVALID_SOCKET) return false;
        if (::connect(s, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0) { closeSocket(s); return false; }
        noDelay(s);
        peer_ = s;
        thread_ = std::thread([this] { read(); });
        return true;
    }
    bool listen(sockaddr_in at) {
        const socket_t s = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s == INVALID_SOCKET) return false;
        listen_ = s;
        const int on = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
        if (::bind(s, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0 || ::listen(s, 1) != 0) return false;
        thread_ = std::thread([this] {
            while (!stop_) {
                const socket_t c = ::accept(listen_, nullptr, nullptr);
                if (c == INVALID_SOCKET) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); continue; }
                noDelay(c);
                peer_ = c;
                read();
            }
        });
        return true;
    }
    void send(const uint8_t* d, size_t n) override {
        std::lock_guard<std::mutex> g(sendMutex_);
        const socket_t s = peer_;
        while (s != INVALID_SOCKET && n) {
#ifdef MSG_NOSIGNAL
            const auto w = ::send(s, reinterpret_cast<const char*>(d), n, MSG_NOSIGNAL);
#else
            const auto w = ::send(s, reinterpret_cast<const char*>(d), (int)n, 0);
#endif
            if (w <= 0) return;
            d += w; n -= (size_t)w;
        }
    }
    bool alive() override { return peer_ != INVALID_SOCKET; }
    std::string name() const override { return name_; }

private:
    static void noDelay(socket_t s) {
        const int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
#ifdef SO_NOSIGPIPE
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    }
    void read() {
        std::vector<uint8_t> msg;
        uint8_t buf[2048];
        for (;;) {
            const auto n = ::recv(peer_, reinterpret_cast<char*>(buf), sizeof buf, 0);
            if (n <= 0) break;
            for (int i = 0; i < (int)n; ++i) {
                if (buf[i] == 0xF0) msg.clear();
                msg.push_back(buf[i]);
                if (msg.size() > kMaxMessage) { msg.clear(); continue; }
                if (buf[i] == 0xF7) { receive_(msg.data(), msg.size()); msg.clear(); }
            }
        }
        std::lock_guard<std::mutex> g(sendMutex_);
        closeSocket(peer_.exchange(INVALID_SOCKET));
    }

    Receive receive_;
    const std::string name_;
    std::atomic<bool> stop_{false};
    std::atomic<socket_t> listen_{INVALID_SOCKET}, peer_{INVALID_SOCKET};
    std::mutex sendMutex_;
    std::thread thread_;
};

} // namespace

std::unique_ptr<Port> openTcpPort(const std::string& address, Port::Receive receive) {
    const size_t colon = address.rfind(':');
    sockaddr_in at{};
    at.sin_family = AF_INET;
    if (colon == std::string::npos || inet_pton(AF_INET, address.substr(0, colon).c_str(), &at.sin_addr) != 1) return nullptr;
    at.sin_port = htons((uint16_t)std::atoi(address.c_str() + colon + 1));
    auto p = std::make_unique<TcpPort>(std::move(receive), address);
    if (!p->connect(at)) return nullptr;
    return p;
}

std::unique_ptr<Port> listenTcpPort(uint16_t port, Port::Receive receive) {
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    at.sin_port = htons(port);
    auto p = std::make_unique<TcpPort>(std::move(receive), "127.0.0.1:" + std::to_string(port));
    if (!p->listen(at)) return nullptr;
    return p;
}

} // namespace twin
