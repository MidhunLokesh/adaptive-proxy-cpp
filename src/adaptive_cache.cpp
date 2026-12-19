// adaptive_cache.cpp
//
// Author: Midhun Lokesh
#include "adaptive_cache.h"

#include "lfu_policy.h"
#include "logger.h"
#include "lru_policy.h"

// The ghost must beat the real cache by more than 10% to cause a switch.
// This stops the cache flipping back and forth on small random differences.
static const double SWITCH_MARGIN = 1.10;
// Ignore windows with too few hits to say anything meaningful.
static const int MIN_HITS_TO_SWITCH = 5;

std::unique_ptr<EvictionPolicy> make_policy(const std::string& name, size_t capacity_bytes) {
    if (name == "LFU") return std::make_unique<LfuPolicy>(capacity_bytes);
    return std::make_unique<LruPolicy>(capacity_bytes);
}

AdaptiveCache::AdaptiveCache(size_t capacity_bytes, size_t max_item_bytes,
                             const std::string& initial_policy, int window)
    : capacity_(capacity_bytes), max_item_bytes_(max_item_bytes), window_(window) {
    std::string other = (initial_policy == "LFU") ? "LRU" : "LFU";
    real_ = make_policy(initial_policy, capacity_);
    ghost_ = make_policy(other, capacity_);
    Logger::info("Cache started: real=", real_->name(), " ghost=", ghost_->name(),
                 " capacity=", capacity_ / (1024 * 1024), "MB window=", window_);
}

bool AdaptiveCache::is_fresh(const std::string& key) const {
    auto it = items_.find(key);
    return it != items_.end() && Clock::now() < it->second.expires_at;
}

Data AdaptiveCache::get(const std::string& key, bool* was_prefetched) {
    std::lock_guard<std::mutex> lock(mutex_);
    requests_in_window_++;

    bool fresh = is_fresh(key);
    bool expired = !fresh && items_.count(key) > 0;

    // 1. Would the ghost policy have had it? (An expired copy is a miss for both.)
    if (ghost_->contains(key) && !expired) {
        ghost_hits_++;
        ghost_->touch(key);
    }

    // 2. Does the real cache have it?
    Data result;
    if (fresh) {
        real_hits_++;
        real_->touch(key);
        Item& item = items_[key];
        result = item.data;

        if (item.prefetched) {
            item.prefetched = false;
            if (was_prefetched) *was_prefetched = true;
        }
        // Keep the ghost in step: under its policy this key would now be cached too.
        if (!ghost_->contains(key)) {
            ghost_->add(key, result->size());
            while (ghost_->used_bytes() > ghost_->capacity()) ghost_->evict();
        }
    }

    maybe_switch_policy();
    return result;
}

bool AdaptiveCache::contains_fresh(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    return is_fresh(key);
}

void AdaptiveCache::put(const std::string& key, Data data, int ttl_seconds, bool prefetched) {
    size_t size = data->size();
    if (size > max_item_bytes_ || size > capacity_) return;

    std::lock_guard<std::mutex> lock(mutex_);

    // Real cache: store the data, then evict until we are within the limit.
    real_->add(key, size);
    Clock::time_point expires_at = Clock::now() + std::chrono::seconds(ttl_seconds);
    items_[key] = Item{std::move(data), expires_at, prefetched};
    evict_while_over_capacity();

    // Ghost cache: same key and size, but no data.
    ghost_->add(key, size);
    while (ghost_->used_bytes() > ghost_->capacity()) ghost_->evict();
}

void AdaptiveCache::evict_while_over_capacity() {
    while (real_->used_bytes() > real_->capacity()) {
        std::string victim = real_->evict();
        items_.erase(victim);  // free the data too
    }
}

void AdaptiveCache::maybe_switch_policy() {
    if (requests_in_window_ < window_) return;

    Logger::info("Window done: ", real_->name(), " (real) hits=", real_hits_, ", ",
                 ghost_->name(), " (ghost) hits=", ghost_hits_, " out of ", requests_in_window_);

    if (ghost_hits_ >= MIN_HITS_TO_SWITCH && ghost_hits_ > real_hits_ * SWITCH_MARGIN) {
        // Build the new real policy from the keys we already have, coldest
        // first, so the data stays cached and the eviction order stays sensible.
        std::unique_ptr<EvictionPolicy> new_real = make_policy(ghost_->name(), capacity_);
        for (const std::string& key : real_->keys_coldest_first())
            new_real->add(key, real_->size_of(key));

        // The old real policy becomes the new ghost: it already tracks exactly
        // these keys under the old rules.
        ghost_ = std::move(real_);
        real_ = std::move(new_real);
        policy_switches_++;
        Logger::info("POLICY SWITCH: now using ", real_->name(), " (", items_.size(),
                     " items kept)");
    }

    requests_in_window_ = 0;
    real_hits_ = 0;
    ghost_hits_ = 0;
}

AdaptiveCache::Stats AdaptiveCache::stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats s;
    s.policy = real_->name();
    s.items = items_.size();
    s.bytes = real_->used_bytes();
    s.policy_switches = policy_switches_;
    return s;
}
