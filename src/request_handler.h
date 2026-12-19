// request_handler.h - What a worker thread does with one client request
//
//   CONNECT host:443  -> open a connection to the site and hand both sockets
//                        to the event loop, which relays the encrypted bytes
//   GET (cacheable)   -> memory cache -> disk cache -> website
//   anything else     -> forward to the website as-is (POST, PUT, ...)
//
// Author: Midhun Lokesh
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>

#include "adaptive_cache.h"
#include "config.h"
#include "disk_cache.h"
#include "http.h"
#include "telemetry.h"
#include "thread_pool.h"

class RequestHandler {
public:
    using TunnelCallback = std::function<void(int client_fd, int server_fd)>;

    RequestHandler(const Config& config, AdaptiveCache& cache, DiskCache& disk,
                   Telemetry& telemetry, ThreadPool& pool, TunnelCallback start_tunnel);

    // Runs on a worker thread. Takes ownership of client_fd.
    void handle(int client_fd, const std::string& raw_request);

private:
    void serve_http(int client_fd, const HttpRequest& request);
    void open_tunnel(int client_fd, const HttpRequest& request);
    void send_stats(int client_fd);

    // Fetches `request` from the website. If client_fd >= 0 the response is
    // streamed to the client while it arrives.
    struct FetchResult {
        bool connected = false;      // could we reach the website?
        bool complete = false;       // did we read the whole response?
        bool sent_anything = false;  // has the client already received bytes?
        bool too_big = false;        // bigger than element_size_bytes (not kept)
        std::string response;        // the full response, if not too big
    };
    FetchResult fetch_from_origin(const HttpRequest& request, int client_fd);

    // Can this response be stored in the cache?
    bool is_storable(const FetchResult& result) const;

    // Prefetching
    void maybe_prefetch(const HttpRequest& page, const std::string& response);
    void prefetch(const HttpRequest& request);

    const Config& config_;
    AdaptiveCache& cache_;
    DiskCache& disk_;
    Telemetry& telemetry_;
    ThreadPool& pool_;
    TunnelCallback start_tunnel_;

    // Keys being prefetched right now, so a popular page doesn't start
    // the same prefetch many times at once.
    std::mutex prefetch_mutex_;
    std::unordered_set<std::string> prefetching_;
};
