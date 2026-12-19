// server.h - The event loop: one thread watching every open connection
//
// Why an event loop? A thread can only wait on one blocking socket at a
// time, so 16 workers could only hold 16 connections. Instead, this one
// thread asks Linux (epoll) "which of my sockets have data?" and only
// touches those. Watching 1,000+ mostly idle connections this way is cheap.
//
// The loop does three cheap jobs:
//   1. accept new connections
//   2. read each request until it is complete, then hand it to a worker
//   3. relay HTTPS tunnels (copy encrypted bytes between browser and site)
//
// Slow work (cache lookups, DNS, talking to websites) happens on the
// worker threads, never here.
//
// Author: Midhun Lokesh
#pragma once

#include <atomic>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "config.h"
#include "telemetry.h"

class Server {
public:
    // Called (on the event loop thread) when a full request has arrived.
    // The callback takes ownership of the socket.
    using RequestCallback = std::function<void(int client_fd, std::string request)>;

    Server(const Config& config, Telemetry& telemetry);
    ~Server();

    bool start();  // bind and listen; false on failure
    void run(const std::atomic<bool>& running, const RequestCallback& on_request);

    // Thread-safe. A worker calls this after setting up a CONNECT tunnel.
    void add_tunnel(int client_fd, int server_fd);

private:
    // A connection still sending us its request
    struct PendingClient {
        std::string buffer;
        std::time_t last_active;
    };

    // An HTTPS tunnel joins two sockets. side[0] is the browser, side[1] the website.
    // to_send[i] holds bytes waiting to be written to side[i].
    struct Tunnel {
        int side[2];
        std::string to_send[2];
        std::time_t last_active;
    };

    void accept_new_clients();
    void read_from_client(int fd, const RequestCallback& on_request);
    void close_client(int fd);

    void register_new_tunnels();
    void handle_tunnel_event(int fd, uint32_t events);
    bool flush(Tunnel& t, int i);
    void update_tunnel_interest(Tunnel& t);
    void close_tunnel(const std::shared_ptr<Tunnel>& t);

    void close_idle_connections();

    const Config& config_;
    Telemetry& telemetry_;
    int listen_fd_ = -1;
    int epoll_fd_ = -1;
    int wake_fd_ = -1;  // workers write here to wake the loop for new tunnels

    std::unordered_map<int, PendingClient> clients_;
    std::unordered_map<int, std::shared_ptr<Tunnel>> tunnels_;  // both sides map to the tunnel

    std::mutex new_tunnels_mutex_;
    std::vector<std::pair<int, int>> new_tunnels_;
};
