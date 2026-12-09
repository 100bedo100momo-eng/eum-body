// EUM Emulator - Windows TCP transport for QMP.
// Winsock, IPv4 loopback only: QEMU is started with
// -qmp tcp:127.0.0.1:<port>,server,nowait so the control channel never leaves
// the machine.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32

#include <winsock2.h>
#include <ws2tcpip.h>

#include <string>

#include "eum/qmp.hpp"

namespace eum {
namespace {

struct WinsockInit {
    WinsockInit() {
        WSADATA data{};
        started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WinsockInit() {
        if (started) WSACleanup();
    }
    bool started = false;
};

WinsockInit& winsock() {
    static WinsockInit init;
    return init;
}

}  // namespace

TcpQmpTransport::TcpQmpTransport(std::string host, int port)
    : host_(std::move(host)), port_(port) {}

TcpQmpTransport::~TcpQmpTransport() { close(); }

bool TcpQmpTransport::open(std::string* error) {
    close();
    if (!winsock().started) {
        if (error) *error = "WSAStartup failed";
        return false;
    }

    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        if (error) *error = "socket() failed: " + std::to_string(WSAGetLastError());
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(port_));
    if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
        ::closesocket(s);
        if (error) *error = "bad host: " + host_;
        return false;
    }

    // Non-blocking connect + select for a bounded wait.
    u_long nonblocking = 1;
    ::ioctlsocket(s, FIONBIO, &nonblocking);
    const int rc = ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            ::closesocket(s);
            if (error) *error = "connect failed: " + std::to_string(err);
            return false;
        }
        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(s, &writefds);
        timeval tv{3, 0};
        const int sel = ::select(0, nullptr, &writefds, nullptr, &tv);
        if (sel <= 0) {
            ::closesocket(s);
            if (error) *error = "connect timed out";
            return false;
        }
        int so_error = 0;
        int len = sizeof(so_error);
        ::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len);
        if (so_error != 0) {
            ::closesocket(s);
            if (error) *error = "connect failed: " + std::to_string(so_error);
            return false;
        }
    }

    nonblocking = 0;
    ::ioctlsocket(s, FIONBIO, &nonblocking);
    const BOOL nodelay = TRUE;
    ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    fd_ = static_cast<long long>(s);
    buffer_.clear();
    return true;
}

void TcpQmpTransport::close() {
    if (fd_ >= 0) {
        ::closesocket(static_cast<SOCKET>(fd_));
        fd_ = -1;
    }
    buffer_.clear();
}

bool TcpQmpTransport::send_line(const std::string& line, std::string* error) {
    if (fd_ < 0) {
        if (error) *error = "not connected";
        return false;
    }
    std::string payload = line;
    payload += "\r\n";
    std::size_t sent = 0;
    while (sent < payload.size()) {
        const int n = ::send(static_cast<SOCKET>(fd_), payload.data() + sent,
                             static_cast<int>(payload.size() - sent), 0);
        if (n <= 0) {
            if (error) *error = "send failed: " + std::to_string(WSAGetLastError());
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

bool TcpQmpTransport::read_line(std::string* line, int timeout_ms, std::string* error) {
    if (fd_ < 0) {
        if (error) *error = "not connected";
        return false;
    }
    for (;;) {
        const auto nl = buffer_.find('\n');
        if (nl != std::string::npos) {
            std::string out = buffer_.substr(0, nl);
            buffer_.erase(0, nl + 1);
            if (!out.empty() && out.back() == '\r') out.pop_back();
            *line = out;
            return true;
        }

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(static_cast<SOCKET>(fd_), &readfds);
        timeval tv{};
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        const int sel = ::select(0, &readfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            if (error) *error = "timeout waiting for QMP line";
            return false;
        }
        if (sel == SOCKET_ERROR) {
            if (error) *error = "select failed: " + std::to_string(WSAGetLastError());
            return false;
        }

        char buf[4096];
        const int got = ::recv(static_cast<SOCKET>(fd_), buf, static_cast<int>(sizeof(buf)), 0);
        if (got == 0) {
            if (error) *error = "QMP connection closed";
            return false;
        }
        if (got == SOCKET_ERROR) {
            if (error) *error = "recv failed: " + std::to_string(WSAGetLastError());
            return false;
        }
        buffer_.append(buf, static_cast<std::size_t>(got));
    }
}

}  // namespace eum

#endif  // _WIN32
