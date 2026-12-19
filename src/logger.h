// logger.h - Thread-safe logging to a file
//
// Author: Midhun Lokesh
#pragma once

#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

class Logger {
public:
    static void open(const std::string& path);

    // Usage: Logger::info("Fetched ", url, " in ", ms, " ms");
    template <typename... Args>
    static void info(const Args&... args) { write("INFO", args...); }
    template <typename... Args>
    static void warn(const Args&... args) { write("WARN", args...); }
    template <typename... Args>
    static void error(const Args&... args) { write("ERROR", args...); }

private:
    template <typename... Args>
    static void write(const char* level, const Args&... args) {
        std::ostringstream msg;
        (msg << ... << args);  // join all arguments into one string
        write_line(level, msg.str());
    }
    static void write_line(const char* level, const std::string& message);

    static std::ofstream file_;
    static std::mutex mutex_;
};
