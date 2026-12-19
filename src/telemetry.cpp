// telemetry.cpp
//
// Author: Midhun Lokesh
#include "telemetry.h"

#include <cstdio>

using Clock = std::chrono::steady_clock;

Telemetry::Telemetry() : start_time_(Clock::now()) {}

// part / whole * 100, or 0 when there is nothing to divide by.
static double percent(long part, long whole) {
    if (whole <= 0) return 0.0;
    return 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

static long seconds_since(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start).count();
}

void Telemetry::record_request(Outcome outcome, double latency_ms) {
    requests_++;
    total_latency_us_ += static_cast<long>(latency_ms * 1000);
    switch (outcome) {
        case Outcome::MemoryHit: memory_hits_++; break;
        case Outcome::DiskHit: disk_hits_++; break;
        case Outcome::Miss: misses_++; break;
        case Outcome::NotCacheable: not_cacheable_++; break;
        case Outcome::Error: errors_++; break;
    }

    // Count this request in the slot for the current second.
    long now = seconds_since(start_time_);
    std::lock_guard<std::mutex> lock(rate_mutex_);
    size_t slot = now % per_second_.size();
    if (second_stamp_[slot] != now) {  // slot holds an old second: reuse it
        second_stamp_[slot] = now;
        per_second_[slot] = 0;
    }
    per_second_[slot]++;
}

double Telemetry::requests_per_second() {
    long now = seconds_since(start_time_);
    long total = 0;
    std::lock_guard<std::mutex> lock(rate_mutex_);
    // Add up the last WINDOW seconds, including the current one.
    for (size_t i = 0; i < per_second_.size(); i++)
        if (now - second_stamp_[i] < WINDOW) total += per_second_[i];
    return static_cast<double>(total) / WINDOW;
}

void Telemetry::connection_opened() {
    long now_open = ++open_connections_;
    long peak = peak_connections_.load();
    while (now_open > peak && !peak_connections_.compare_exchange_weak(peak, now_open)) {
        // another thread changed peak; loop re-checks with its value
    }
}

std::string Telemetry::to_json(const std::string& cache_policy, size_t cache_items,
                               size_t cache_bytes, int policy_switches) {
    long req = requests_.load();
    long hits = memory_hits_.load() + disk_hits_.load();
    long cacheable = hits + misses_.load();
    double hit_ratio = percent(hits, cacheable);
    double avg_latency = 0.0;
    if (req > 0) {
        double total_ms = static_cast<double>(total_latency_us_.load()) / 1000.0;
        avg_latency = total_ms / static_cast<double>(req);
    }

    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "{\n"
                  "  \"requests\": %ld,\n"
                  "  \"memory_hits\": %ld,\n"
                  "  \"disk_hits\": %ld,\n"
                  "  \"misses\": %ld,\n"
                  "  \"not_cacheable\": %ld,\n"
                  "  \"errors\": %ld,\n"
                  "  \"hit_ratio_percent\": %.2f,\n"
                  "  \"avg_latency_ms\": %.3f,\n"
                  "  \"requests_per_second\": %.2f,\n"
                  "  \"prefetches_started\": %ld,\n"
                  "  \"prefetches_stored\": %ld,\n"
                  "  \"prefetch_hits\": %ld,\n"
                  "  \"https_tunnels\": %ld,\n"
                  "  \"open_connections\": %ld,\n"
                  "  \"peak_connections\": %ld,\n"
                  "  \"cache_policy\": \"%s\",\n"
                  "  \"cache_items\": %zu,\n"
                  "  \"cache_bytes\": %zu,\n"
                  "  \"policy_switches\": %d\n"
                  "}\n",
                  req, memory_hits_.load(), disk_hits_.load(), misses_.load(),
                  not_cacheable_.load(), errors_.load(), hit_ratio, avg_latency,
                  requests_per_second(), prefetches_started_.load(), prefetches_stored_.load(),
                  prefetch_hits_.load(), tunnels_.load(), open_connections_.load(),
                  peak_connections_.load(), cache_policy.c_str(), cache_items, cache_bytes,
                  policy_switches);
    return buf;
}

std::string Telemetry::one_line_summary() {
    long hits = memory_hits_.load() + disk_hits_.load();
    long cacheable = hits + misses_.load();
    double hit_ratio = percent(hits, cacheable);

    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "rps=%.1f requests=%ld hit_ratio=%.1f%% prefetch_hits=%ld "
                  "open_conns=%ld peak=%ld",
                  requests_per_second(), requests_.load(), hit_ratio, prefetch_hits_.load(),
                  open_connections_.load(), peak_connections_.load());
    return buf;
}
