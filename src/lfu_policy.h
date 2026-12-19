// lfu_policy.h - Least Frequently Used
//
// Idea: count how many times each key is used, and group keys by that count.
//
//   buckets_:  1 -> [E, F]     <- evict from the lowest count first
//              3 -> [B, C]
//              7 -> [A]
//
// Inside one bucket, newer keys are at the front, so among keys with the
// same count the OLDEST one (at the back) is evicted. That is the usual
// LRU tie-break.
//
// std::map keeps the buckets sorted by count, so the lowest count is
// always buckets_.begin(). (That makes touch/evict O(log F), where F is the
// number of different counts - in practice a handful, so it is very fast.)
//
// Author: Midhun Lokesh
#pragma once

#include <list>
#include <map>
#include <unordered_map>

#include "eviction_policy.h"

class LfuPolicy : public EvictionPolicy {
public:
    using EvictionPolicy::EvictionPolicy;

    const char* name() const override { return "LFU"; }

    bool contains(const std::string& key) const override { return entries_.count(key) > 0; }

    void touch(const std::string& key) override {
        auto it = entries_.find(key);
        if (it == entries_.end()) return;
        Entry& e = it->second;

        remove_from_bucket(e);
        e.count++;
        insert_into_bucket(key, e);
    }

    void add(const std::string& key, size_t size) override {
        auto it = entries_.find(key);
        if (it != entries_.end()) {  // already here: just update its size
            used_ = used_ - it->second.size + size;
            it->second.size = size;
            return;
        }
        Entry e;
        e.count = 1;  // new keys start with a count of 1
        e.size = size;
        insert_into_bucket(key, e);
        entries_[key] = e;
        used_ += size;
    }

    std::string evict() override {
        auto lowest = buckets_.begin();               // the smallest count
        std::string victim = lowest->second.back();  // oldest key with that count
        remove_from_bucket(entries_[victim]);
        used_ -= entries_[victim].size;
        entries_.erase(victim);
        return victim;
    }

    std::vector<std::string> keys_coldest_first() const override {
        std::vector<std::string> keys;
        for (const auto& bucket : buckets_)  // lowest count first
            keys.insert(keys.end(), bucket.second.rbegin(), bucket.second.rend());
        return keys;
    }

    size_t size_of(const std::string& key) const override {
        auto it = entries_.find(key);
        return it == entries_.end() ? 0 : it->second.size;
    }

    size_t count() const override { return entries_.size(); }

private:
    struct Entry {
        int count = 0;
        size_t size = 0;
        std::list<std::string>::iterator position;  // where the key sits in its bucket
    };

    void insert_into_bucket(const std::string& key, Entry& e) {
        std::list<std::string>& bucket = buckets_[e.count];  // creates the bucket if needed
        bucket.push_front(key);
        e.position = bucket.begin();
    }

    void remove_from_bucket(Entry& e) {
        std::list<std::string>& bucket = buckets_[e.count];
        bucket.erase(e.position);
        if (bucket.empty()) buckets_.erase(e.count);  // drop empty buckets
    }

    std::map<int, std::list<std::string>> buckets_;  // count -> keys with that count
    std::unordered_map<std::string, Entry> entries_; // key -> its count, size, position
};
