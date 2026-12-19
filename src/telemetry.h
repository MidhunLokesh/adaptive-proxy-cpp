// telemetry.h - Live counters: throughput, hit ratio, latency, connections
//
// Counters are std::atomic, so any thread can update them without a lock.
// requests_per_second() is what the prefetcher uses to decide whether
// traffic is busy enough to prefetch.
//
// Author: Midhun Lokesh
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

enum class Outcome { MemoryHit, DiskHit, Miss, NotCacheable, Error };

class Telemetry {
public:
    Telemetry();

    void record_request(Outcome outcome, double latency_ms);
    void record_prefetch_started() { prefetches_started_++; }
    void record_prefetch_stored() { prefetches_stored_++; }
    void record_prefetch_hit() { prefetch_hits_++; }
    void record_tunnel() { tunnels_++; }

    void connection_opened();
    void connection_closed() { open_connections_--; }

    // Average requests per second over the last few seconds.
    double requests_per_second();

    std::string to_json(const std::string& cache_policy, size_t cache_items,
                        size_t cache_bytes, int policy_switches);
    std::string one_line_summary();

private:
    // Per-second request counts for the last WINDOW seconds (a ring buffer).
    static const int WINDOW = 5;
    std::mutex rate_mutex_;
    std::array<long, WINDOW + 1> per_second_{};
    std::array<long, WINDOW + 1> second_stamp_{};

    std::chrono::steady_clock::time_point start_time_;

    std::atomic<long> requests_{0};
    std::atomic<long> memory_hits_{0};
    std::atomic<long> disk_hits_{0};
    std::atomic<long> misses_{0};
    std::atomic<long> not_cacheable_{0};
    std::atomic<long> errors_{0};
    std::atomic<long> total_latency_us_{0};

    std::atomic<long> prefetches_started_{0};
    std::atomic<long> prefetches_stored_{0};
    std::atomic<long> prefetch_hits_{0};
    std::atomic<long> tunnels_{0};

    std::atomic<long> open_connections_{0};
    std::atomic<long> peak_connections_{0};
};
