// logger.cpp
//
// Author: Midhun Lokesh
#include "logger.h"

#include <ctime>
#include <iostream>

std::ofstream Logger::file_;
std::mutex Logger::mutex_;

void Logger::open(const std::string& path) {
    file_.open(path, std::ios::app);
    if (!file_) std::cerr << "Could not open log file " << path << ", logging to stderr\n";
}

void Logger::write_line(const char* level, const std::string& message) {
    char time_text[32];
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M:%S", &local);

    std::lock_guard<std::mutex> lock(mutex_);
    std::ostream& out = file_.is_open() ? static_cast<std::ostream&>(file_) : std::cerr;
    out << time_text << " [" << level << "] " << message << "\n";
    out.flush();
}
