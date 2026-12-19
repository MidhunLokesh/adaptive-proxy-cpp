// config.cpp - Reads proxy.conf and blacklist.txt
//
// Author: Midhun Lokesh
#include "config.h"

#include <algorithm>
#include <fstream>
#include <iostream>

#include "util.h"

void Config::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        std::cerr << "No " << path << " found, using default settings\n";
        return;
    }

    std::string line;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string value = line.substr(eq + 1);
        value = trim(value.substr(0, value.find('#')));  // drop "# comments" after the value

        const size_t MB = 1024 * 1024;
        if (key == "listen_address") listen_address = value;
        else if (key == "port") port = std::stoi(value);
        else if (key == "threads") threads = std::stoi(value);
        else if (key == "idle_timeout_seconds") idle_timeout_seconds = std::stoi(value);
        else if (key == "tunnel_timeout_seconds") tunnel_timeout_seconds = std::stoi(value);
        else if (key == "cache_enabled") cache_enabled = (value == "true" || value == "1");
        else if (key == "cache_size_mb") cache_size_bytes = std::stoul(value) * MB;
        else if (key == "element_size_mb") element_size_bytes = std::stoul(value) * MB;
        else if (key == "disk_cache_dir") disk_cache_dir = value;
        else if (key == "cache_ttl_seconds") cache_ttl_seconds = std::stoi(value);
        else if (key == "disk_cache_ttl_seconds") disk_cache_ttl_seconds = std::stoi(value);
        else if (key == "initial_policy") initial_policy = value;
        else if (key == "adaptive_window") adaptive_window = std::stoi(value);
        else if (key == "prefetch_enabled") prefetch_enabled = (value == "true" || value == "1");
        else if (key == "prefetch_min_rps") prefetch_min_rps = std::stod(value);
        else if (key == "prefetch_max_per_page") prefetch_max_per_page = std::stoi(value);
        else if (key == "report_interval_seconds") report_interval_seconds = std::stoi(value);
        else if (key == "log_file") log_file = value;
        else std::cerr << "Unknown setting in " << path << ": " << key << "\n";
    }
}

void Config::load_blacklist(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        line = to_lower(trim(line));
        if (!line.empty() && line[0] != '#') blacklist.push_back(line);
    }
}

bool Config::is_blacklisted(const std::string& host) const {
    std::string h = to_lower(host);
    for (const std::string& blocked : blacklist) {
        if (h == blocked) return true;
        // "www.facebook.com" ends with ".facebook.com"
        if (h.size() > blocked.size() &&
            h.compare(h.size() - blocked.size() - 1, std::string::npos, "." + blocked) == 0)
            return true;
    }
    return false;
}
