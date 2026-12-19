// server.cpp
//
// Author: Midhun Lokesh
#include "server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "http.h"
#include "logger.h"
#include "net.h"

static const int MAX_EVENTS = 256;

// Small helpers around epoll_ctl
static void watch(int epoll_fd, int fd, uint32_t events) {
    epoll_event ev{};
    ev.events = events;
    ev.data.fd = fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev);
}
static void change(int epoll_fd, int fd, uint32_t events) {
    epoll_event ev{};
    ev.events = events;
    ev.data.fd = fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev);
}
static void unwatch(int epoll_fd, int fd) { epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, nullptr); }

Server::Server(const Config& config, Telemetry& telemetry)
    : config_(config), telemetry_(telemetry) {}

Server::~Server() {
    for (auto& entry : clients_) close(entry.first);
    for (auto& entry : tunnels_) close(entry.first);
    if (listen_fd_ >= 0) close(listen_fd_);
    if (epoll_fd_ >= 0) close(epoll_fd_);
    if (wake_fd_ >= 0) close(wake_fd_);
}

bool Server::start() {
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(config_.port));
    if (inet_pton(AF_INET, config_.listen_address.c_str(), &addr.sin_addr) != 1) {
        Logger::error("Bad listen_address: ", config_.listen_address);
        return false;
    }
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
        listen(listen_fd_, SOMAXCONN) < 0) {
        Logger::error("Cannot listen on port ", config_.port, ": ", std::strerror(errno));
        return false;
    }
    set_nonblocking(listen_fd_, true);

    epoll_fd_ = epoll_create1(0);
    wake_fd_ = eventfd(0, EFD_NONBLOCK);
    watch(epoll_fd_, listen_fd_, EPOLLIN);
    watch(epoll_fd_, wake_fd_, EPOLLIN);
    return true;
}

void Server::run(const std::atomic<bool>& running, const RequestCallback& on_request) {
    epoll_event events[MAX_EVENTS];

    while (running) {
        // Wait up to 1 second, so we can notice Ctrl-C and close idle connections.
        int count = epoll_wait(epoll_fd_, events, MAX_EVENTS, 1000);

        for (int i = 0; i < count; i++) {
            int fd = events[i].data.fd;
            if (fd == listen_fd_) accept_new_clients();
            else if (fd == wake_fd_) register_new_tunnels();
            else if (clients_.count(fd)) read_from_client(fd, on_request);
            else if (tunnels_.count(fd)) handle_tunnel_event(fd, events[i].events);
        }
        close_idle_connections();
    }
}

/* ---------- 1. Accepting connections ---------- */

void Server::accept_new_clients() {
    while (true) {  // accept everything waiting
        int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK);
        if (fd < 0) {
            if (errno == EMFILE || errno == ENFILE)
                Logger::error("Out of file descriptors: ", std::strerror(errno));
            return;  // EAGAIN: nobody else waiting
        }
        clients_[fd] = PendingClient{"", std::time(nullptr)};
        watch(epoll_fd_, fd, EPOLLIN);
        telemetry_.connection_opened();
    }
}

/* ---------- 2. Reading requests ---------- */

void Server::read_from_client(int fd, const RequestCallback& on_request) {
    PendingClient& client = clients_[fd];
    char buffer[16 * 1024];

    while (true) {
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n > 0) {
            client.buffer.append(buffer, static_cast<size_t>(n));
            client.last_active = std::time(nullptr);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;  // read everything for now
        close_client(fd);  // n == 0 (client hung up) or a real error
        return;
    }

    switch (check_request_complete(client.buffer)) {
        case RequestStatus::Incomplete:
            return;  // wait for more bytes
        case RequestStatus::Invalid:
            send_all(fd, make_response(400, "Bad Request", "Invalid or too large request\n"));
            close_client(fd);
            return;
        case RequestStatus::Complete: {
            // Stop watching it; a worker takes over the socket from here.
            std::string request = std::move(client.buffer);
            unwatch(epoll_fd_, fd);
            clients_.erase(fd);
            on_request(fd, std::move(request));
            return;
        }
    }
}

void Server::close_client(int fd) {
    unwatch(epoll_fd_, fd);
    close(fd);
    clients_.erase(fd);
    telemetry_.connection_closed();
}

/* ---------- 3. HTTPS tunnels ---------- */

void Server::add_tunnel(int client_fd, int server_fd) {
    {
        std::lock_guard<std::mutex> lock(new_tunnels_mutex_);
        new_tunnels_.emplace_back(client_fd, server_fd);
    }
    uint64_t one = 1;
    ssize_t ignored = write(wake_fd_, &one, sizeof(one));  // wake up epoll_wait
    (void)ignored;
}

void Server::register_new_tunnels() {
    uint64_t value;
    ssize_t ignored = read(wake_fd_, &value, sizeof(value));  // reset the wake-up signal
    (void)ignored;

    std::vector<std::pair<int, int>> pending;
    {
        std::lock_guard<std::mutex> lock(new_tunnels_mutex_);
        pending.swap(new_tunnels_);
    }
    for (auto& fds : pending) {
        auto t = std::make_shared<Tunnel>();
        t->side[0] = fds.first;
        t->side[1] = fds.second;
        t->last_active = std::time(nullptr);
        for (int fd : t->side) {
            set_nonblocking(fd, true);
            tunnels_[fd] = t;
            watch(epoll_fd_, fd, EPOLLIN);
        }
    }
}

void Server::handle_tunnel_event(int fd, uint32_t events) {
    std::shared_ptr<Tunnel> t = tunnels_[fd];
    int i = (fd == t->side[0]) ? 0 : 1;  // which side had the event
    int other = 1 - i;
    t->last_active = std::time(nullptr);

    // Side i can take more bytes: send what was waiting for it.
    if (events & EPOLLOUT) {
        if (!flush(*t, i)) return close_tunnel(t);
    }

    // Side i sent us bytes: pass them to the other side.
    if (events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
        char buffer[64 * 1024];
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
            flush(*t, other);  // best effort: deliver what's left, then close
            return close_tunnel(t);
        }
        if (n > 0) {
            t->to_send[other].append(buffer, static_cast<size_t>(n));
            if (!flush(*t, other)) return close_tunnel(t);
        }
    }
    update_tunnel_interest(*t);
}

// Writes as much of to_send[i] to side[i] as the socket will take right now.
bool Server::flush(Tunnel& t, int i) {
    std::string& data = t.to_send[i];
    while (!data.empty()) {
        ssize_t n = send(t.side[i], data.data(), data.size(), MSG_NOSIGNAL);
        if (n > 0) {
            data.erase(0, static_cast<size_t>(n));
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;  // socket is full; EPOLLOUT will tell us when to continue
        } else {
            return false;  // real error
        }
    }
    return true;
}

// Back-pressure: while bytes are still waiting to go to one side, stop
// reading from the other side. This keeps memory use per tunnel small.
void Server::update_tunnel_interest(Tunnel& t) {
    for (int i = 0; i < 2; i++) {
        uint32_t events = 0;
        if (t.to_send[1 - i].empty()) events |= EPOLLIN;  // read only if the other side is drained
        if (!t.to_send[i].empty()) events |= EPOLLOUT;    // wait for room to write
        change(epoll_fd_, t.side[i], events);
    }
}

void Server::close_tunnel(const std::shared_ptr<Tunnel>& t) {
    for (int fd : t->side) {
        unwatch(epoll_fd_, fd);
        close(fd);
        tunnels_.erase(fd);
    }
    telemetry_.connection_closed();  // the browser's connection is now closed
}

/* ---------- Timeouts ---------- */

void Server::close_idle_connections() {
    std::time_t now = std::time(nullptr);

    std::vector<int> idle_clients;
    for (auto& entry : clients_)
        if (now - entry.second.last_active > config_.idle_timeout_seconds)
            idle_clients.push_back(entry.first);
    for (int fd : idle_clients) close_client(fd);

    std::vector<std::shared_ptr<Tunnel>> idle_tunnels;
    for (auto& entry : tunnels_)
        if (entry.first == entry.second->side[0] &&
            now - entry.second->last_active > config_.tunnel_timeout_seconds)
            idle_tunnels.push_back(entry.second);
    for (auto& t : idle_tunnels) close_tunnel(t);
}
