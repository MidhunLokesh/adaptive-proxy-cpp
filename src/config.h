// config.h - Settings loaded from proxy.conf and blacklist.txt
//
// Author: Midhun Lokesh
#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct Config {
    // Network
    std::string listen_address = "127.0.0.1";  // use 0.0.0.0 to accept from other machines
    int port = 8888;
    int threads = 16;
    int idle_timeout_seconds = 30;    // close clients that send nothing for this long
    int tunnel_timeout_seconds = 300; // close HTTPS tunnels idle for this long

    // Cache
    bool cache_enabled = true;
    size_t cache_size_bytes = 250 * 1024 * 1024;   // memory cache limit
    size_t element_size_bytes = 5 * 1024 * 1024;   // largest single response we cache
    std::string disk_cache_dir = "cache";          // empty = no disk cache
    int cache_ttl_seconds = 300;                   // how long a memory copy stays fresh
    int disk_cache_ttl_seconds = 3600;             // disk copies are kept longer
    std::string initial_policy = "LRU";            // "LRU" or "LFU"
    int adaptive_window = 200;                     // requests between policy comparisons

    // Prefetching
    bool prefetch_enabled = true;
    double prefetch_min_rps = 5.0;  // only prefetch when traffic is at least this busy
    int prefetch_max_per_page = 20;

    // Monitoring
    int report_interval_seconds = 10;
    std::string log_file = "proxy.log";

    // Blocked hosts (a domain also blocks its subdomains)
    std::vector<std::string> blacklist;

    // Reads "key = value" lines. Missing file or keys keep the defaults above.
    void load(const std::string& path);
    void load_blacklist(const std::string& path);
    bool is_blacklisted(const std::string& host) const;
};
