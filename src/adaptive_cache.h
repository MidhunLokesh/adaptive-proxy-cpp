// adaptive_cache.h - In-memory cache that switches between LRU and LFU
//
// How it works:
//   - The REAL cache stores page data and evicts using one policy (say LRU).
//   - A GHOST cache stores only keys and sizes, using the other policy (LFU).
//     It answers: "if we had used LFU, would this request have been a hit?"
//   - Both have the SAME byte limit and see the SAME requests, so the
//     comparison is fair.
//   - Every `window` requests we compare hit counts. If the ghost policy
//     did more than 10% better, we switch. The cached data is kept; only
//     the eviction order is rebuilt under the new policy.
//
// All public methods are thread-safe (one mutex protects everything).
//
// Author: Midhun Lokesh
#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "eviction_policy.h"

using Data = std::shared_ptr<const std::string>;

class AdaptiveCache {
public:
    AdaptiveCache(size_t capacity_bytes, size_t max_item_bytes,
                  const std::string& initial_policy, int window);

    // Looks up a fresh copy. Counts toward the LRU-vs-LFU comparison.
    // If the copy was put there by the prefetcher and this is its first use,
    // *was_prefetched is set to true.
    Data get(const std::string& key, bool* was_prefetched = nullptr);

    // Checks for a fresh copy WITHOUT counting it as a request (for the prefetcher).
    bool contains_fresh(const std::string& key);

    void put(const std::string& key, Data data, int ttl_seconds, bool prefetched = false);

    struct Stats {
        std::string policy;
        size_t items = 0;
        size_t bytes = 0;
        int policy_switches = 0;
    };
    Stats stats();

private:
    using Clock = std::chrono::steady_clock;
    struct Item {
        Data data;
        Clock::time_point expires_at;
        bool prefetched = false;  // added by the prefetcher, not yet used by a client
    };

    bool is_fresh(const std::string& key) const;
    void evict_while_over_capacity();
    void maybe_switch_policy();

    std::mutex mutex_;
    size_t capacity_;
    size_t max_item_bytes_;
    int window_;

    std::unordered_map<std::string, Item> items_;  // the actual cached responses
    std::unique_ptr<EvictionPolicy> real_;         // decides what to evict from items_
    std::unique_ptr<EvictionPolicy> ghost_;        // the other policy, keys only

    // Counters for the current window
    int requests_in_window_ = 0;
    int real_hits_ = 0;
    int ghost_hits_ = 0;
    int policy_switches_ = 0;
};
