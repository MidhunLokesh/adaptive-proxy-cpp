// lru_policy.h - Least Recently Used
//
// Idea: keep keys in a line ordered by last use.
//   front of the list = used most recently
//   back of the list  = not used for the longest time -> evicted first
//
// std::list is a doubly linked list, so moving a key to the front is O(1).
// The unordered_map (a hash table) finds a key's spot in the list in O(1).
//
// Author: Midhun Lokesh
#pragma once

#include <list>
#include <unordered_map>

#include "eviction_policy.h"

class LruPolicy : public EvictionPolicy {
public:
    using EvictionPolicy::EvictionPolicy;

    const char* name() const override { return "LRU"; }

    bool contains(const std::string& key) const override { return entries_.count(key) > 0; }

    void touch(const std::string& key) override {
        auto it = entries_.find(key);
        if (it == entries_.end()) return;
        // splice moves the existing list node to the front without copying it
        order_.splice(order_.begin(), order_, it->second.position);
    }

    void add(const std::string& key, size_t size) override {
        auto it = entries_.find(key);
        if (it != entries_.end()) {  // already here: just update its size
            used_ = used_ - it->second.size + size;
            it->second.size = size;
            return;
        }
        order_.push_front(key);
        entries_[key] = Entry{order_.begin(), size};
        used_ += size;
    }

    std::string evict() override {
        std::string victim = order_.back();  // least recently used
        order_.pop_back();
        used_ -= entries_[victim].size;
        entries_.erase(victim);
        return victim;
    }

    std::vector<std::string> keys_coldest_first() const override {
        return std::vector<std::string>(order_.rbegin(), order_.rend());
    }

    size_t size_of(const std::string& key) const override {
        auto it = entries_.find(key);
        return it == entries_.end() ? 0 : it->second.size;
    }

    size_t count() const override { return entries_.size(); }

private:
    struct Entry {
        std::list<std::string>::iterator position;  // where the key sits in order_
        size_t size;
    };
    std::list<std::string> order_;                    // most recent at the front
    std::unordered_map<std::string, Entry> entries_;  // key -> its list position and size
};
