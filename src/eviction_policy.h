// eviction_policy.h - The common interface for LRU and LFU
//
// A policy only tracks KEYS and their SIZES and decides which key to throw
// out next. It never stores the page data itself. That lets us use the same
// class for both:
//   - the real cache (AdaptiveCache keeps the data in a separate map), and
//   - the ghost cache (keys only, to see how the other policy would do).
//
// Author: Midhun Lokesh
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class EvictionPolicy {
public:
    explicit EvictionPolicy(size_t capacity_bytes) : capacity_(capacity_bytes) {}
    virtual ~EvictionPolicy() = default;

    virtual const char* name() const = 0;

    virtual bool contains(const std::string& key) const = 0;

    // The key was requested again (a hit). Update its position/count.
    virtual void touch(const std::string& key) = 0;

    // Add a new key, or update the size of an existing one.
    virtual void add(const std::string& key, size_t size) = 0;

    // Remove the key this policy wants to throw out, and return it.
    // Only call when count() > 0.
    virtual std::string evict() = 0;

    // All keys, from the one that would be evicted first to the one evicted last.
    // Used when switching policy, so the new policy keeps a sensible order.
    virtual std::vector<std::string> keys_coldest_first() const = 0;

    virtual size_t size_of(const std::string& key) const = 0;

    virtual size_t count() const = 0;
    size_t used_bytes() const { return used_; }
    size_t capacity() const { return capacity_; }

protected:
    size_t capacity_;
    size_t used_ = 0;
};

std::unique_ptr<EvictionPolicy> make_policy(const std::string& name, size_t capacity_bytes);
