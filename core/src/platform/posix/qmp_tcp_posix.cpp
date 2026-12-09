// EUM Emulator - POSIX TCP transport for QMP (CI + dev boxes).
// SPDX-License-Identifier: Apache-2.0
#ifndef _WIN32

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "eum/qmp.hpp"

namespace eum {

TcpQmpTransport::TcpQmpTransport(std::string host, int port)
    : host_(std::move(host)), port_(port) {}

TcpQmpTransport::~TcpQmpTransport() { close(); }

bool TcpQmpTransport::open(std::string* error) {
    close();

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string port_str = std::to_string(port_);
    if (::getaddrinfo(host_.c_str(), port_str.c_str(), &hints, &res) != 0 || res == nullptr) {
        if (error) *error = "cannot resolve " + host_;
        return false;
    }

    int fd = -1;
    std::string last_error = "connect failed";
    for (addrinfo* it = res; it != nullptr; it = it->ai_next) {
        fd = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) continue;

        const int flags = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(fd, it->ai_addr, it->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            pollfd pfd{fd, POLLOUT, 0};
            rc = ::poll(&pfd, 1, 3000);
            if (rc > 0) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
                rc = so_error == 0 ? 0 : -1;
                if (so_error != 0) last_error = std::strerror(so_error);
            } else {
                last_error = "connect timed out";
                rc = -1;
            }
        } else if (rc != 0) {
            last_error = std::strerror(errno);
        }

        if (rc == 0) {
            ::fcntl(fd, F_SETFL, flags);
            const int one = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            fd_ = fd;
            break;
        }
        ::close(fd);
        fd = -1;
    }
    ::freeaddrinfo(res);

    if (fd_ < 0) {
        if (error) *error = host_ + ":" + port_str + ": " + last_error;
        return false;
    }
    buffer_.clear();
    return true;
}

void TcpQmpTransport::close() {
    if (fd_ >= 0) {
        ::close(static_cast<int>(fd_));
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
        const ssize_t n = ::send(static_cast<int>(fd_), payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (error) *error = std::string("send: ") + std::strerror(errno);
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

        pollfd pfd{static_cast<int>(fd_), POLLIN, 0};
        const int rc = ::poll(&pfd, 1, timeout_ms);
        if (rc == 0) {
            if (error) *error = "timeout waiting for QMP line";
            return false;
        }
        if (rc < 0) {
            if (errno == EINTR) continue;
            if (error) *error = std::string("poll: ") + std::strerror(errno);
            return false;
        }

        char buf[4096];
        const ssize_t got = ::recv(static_cast<int>(fd_), buf, sizeof(buf), 0);
        if (got == 0) {
            if (error) *error = "QMP connection closed";
            return false;
        }
        if (got < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            if (error) *error = std::string("recv: ") + std::strerror(errno);
            return false;
        }
        buffer_.append(buf, static_cast<std::size_t>(got));
    }
}

}  // namespace eum

#endif  // !_WIN32
