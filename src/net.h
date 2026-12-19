// net.h - Small wrappers around Linux sockets
//
// Author: Midhun Lokesh
#pragma once

#include <cstddef>
#include <string>

// Resolves host with getaddrinfo (thread-safe) and connects.
// Returns a connected, blocking socket, or -1 on failure.
int connect_to_host(const std::string& host, int port, int timeout_seconds);

// Keeps calling send() until every byte is sent. Returns false on error.
bool send_all(int fd, const char* data, size_t length);
inline bool send_all(int fd, const std::string& data) {
    return send_all(fd, data.data(), data.size());
}

void set_nonblocking(int fd, bool nonblocking);

// Makes recv()/send() on a blocking socket give up after this many seconds.
void set_socket_timeouts(int fd, int seconds);
