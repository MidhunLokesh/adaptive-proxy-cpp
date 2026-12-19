// net.cpp
//
// Author: Midhun Lokesh
#include "net.h"

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>

void set_nonblocking(int fd, bool nonblocking) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (nonblocking) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    fcntl(fd, F_SETFL, flags);
}

void set_socket_timeouts(int fd, int seconds) {
    timeval tv{};
    tv.tv_sec = seconds;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

// Connects with a time limit: start a non-blocking connect, then wait with poll().
static bool connect_with_timeout(int fd, const sockaddr* addr, socklen_t len, int timeout_seconds) {
    set_nonblocking(fd, true);
    int result = connect(fd, addr, len);
    if (result != 0 && errno != EINPROGRESS) return false;

    if (result != 0) {
        pollfd p{fd, POLLOUT, 0};
        if (poll(&p, 1, timeout_seconds * 1000) <= 0) return false;  // timed out

        int error = 0;
        socklen_t error_len = sizeof(error);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_len);
        if (error != 0) return false;  // e.g. connection refused
    }
    set_nonblocking(fd, false);
    return true;
}

int connect_to_host(const std::string& host, int port, int timeout_seconds) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;      // IPv4 or IPv6
    hints.ai_socktype = SOCK_STREAM;  // TCP

    addrinfo* results = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &results) != 0)
        return -1;

    // A host can have several addresses. Try each until one works.
    int fd = -1;
    for (addrinfo* a = results; a != nullptr; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        if (connect_with_timeout(fd, a->ai_addr, a->ai_addrlen, timeout_seconds)) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(results);

    if (fd >= 0) set_socket_timeouts(fd, timeout_seconds);
    return fd;
}

bool send_all(int fd, const char* data, size_t length) {
    size_t sent = 0;
    while (sent < length) {
        ssize_t n = send(fd, data + sent, length - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}
