// disk_cache.h - Second cache layer: responses saved as files
//
// The memory cache is fast but small and is lost on restart. The disk cache
// is slower but bigger and survives restarts.
//
// Each response is one file in the cache folder. The file name is a hash of
// the key; the first line of the file holds the full key, so a hash
// collision can never return the wrong page.
//
// Author: Midhun Lokesh
#pragma once

#include <memory>
#include <string>

using Data = std::shared_ptr<const std::string>;

class DiskCache {
public:
    // An empty folder name turns the disk cache off.
    DiskCache(const std::string& folder, int ttl_seconds);

    bool enabled() const { return !folder_.empty(); }

    // Returns the saved response, or nullptr if missing or older than the TTL.
    Data load(const std::string& key) const;
    bool has_fresh(const std::string& key) const;

    void save(const std::string& key, const std::string& data) const;

private:
    std::string path_for(const std::string& key) const;

    std::string folder_;
    int ttl_seconds_;
};
