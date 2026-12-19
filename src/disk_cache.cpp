// disk_cache.cpp
//
// Author: Midhun Lokesh
#include "disk_cache.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include "logger.h"

namespace fs = std::filesystem;

// FNV-1a: a simple, well-known hash. Unlike std::hash, it gives the same
// result on every run, so files saved earlier can be found after a restart.
static uint64_t fnv1a_hash(const std::string& text) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

DiskCache::DiskCache(const std::string& folder, int ttl_seconds)
    : folder_(folder), ttl_seconds_(ttl_seconds) {
    if (!enabled()) return;
    std::error_code ec;
    fs::create_directories(folder_, ec);
    if (ec) {
        Logger::error("Cannot create disk cache folder ", folder_, ": ", ec.message());
        folder_.clear();  // turn the disk cache off
    }
}

std::string DiskCache::path_for(const std::string& key) const {
    std::ostringstream name;
    name << folder_ << "/" << std::hex << fnv1a_hash(key) << ".cache";
    return name.str();
}

bool DiskCache::has_fresh(const std::string& key) const {
    if (!enabled()) return false;
    std::error_code ec;
    auto modified = fs::last_write_time(path_for(key), ec);
    if (ec) return false;  // no such file
    auto age = fs::file_time_type::clock::now() - modified;
    return age < std::chrono::seconds(ttl_seconds_);
}

Data DiskCache::load(const std::string& key) const {
    if (!has_fresh(key)) return nullptr;

    std::ifstream file(path_for(key), std::ios::binary);
    std::string saved_key;
    if (!std::getline(file, saved_key) || saved_key != key) return nullptr;  // collision

    std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return std::make_shared<const std::string>(std::move(data));
}

void DiskCache::save(const std::string& key, const std::string& data) const {
    if (!enabled()) return;

    // Write to a temporary file first, then rename it into place. A rename is
    // atomic, so another thread can never read a half-written file.
    static std::atomic<int> counter{0};
    std::string final_path = path_for(key);
    std::string temp_path = final_path + ".tmp" + std::to_string(counter++);

    {
        std::ofstream file(temp_path, std::ios::binary);
        file << key << '\n';
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!file) {
            Logger::warn("Disk cache write failed for ", key);
            std::error_code ec;
            fs::remove(temp_path, ec);
            return;
        }
    }
    std::error_code ec;
    fs::rename(temp_path, final_path, ec);
}
