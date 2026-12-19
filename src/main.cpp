// main.cpp - Adaptive multi-threaded HTTP/HTTPS proxy server
//
// Starts all the parts and wires them together:
//
//   Server (event loop) --full request--> ThreadPool --> RequestHandler
//                                                           |
//                         AdaptiveCache (memory) <----------+
//                         DiskCache                         |
//                         Telemetry <-----------------------+
//
// Author: Midhun Lokesh
#include <sys/resource.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

#include "adaptive_cache.h"
#include "config.h"
#include "disk_cache.h"
#include "logger.h"
#include "request_handler.h"
#include "server.h"
#include "telemetry.h"
#include "thread_pool.h"

static std::atomic<bool> g_running{true};

static void on_signal(int) { g_running = false; }  // Ctrl-C or kill

// Each connection uses one file descriptor. The default limit is often
// 1024, which is too low for 1,000+ connections, so raise it to the maximum.
static void raise_file_limit() {
    rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) == 0) {
        limit.rlim_cur = limit.rlim_max;
        setrlimit(RLIMIT_NOFILE, &limit);
    }
}

int main(int argc, char* argv[]) {
    std::string config_path = argc > 1 ? argv[1] : "proxy.conf";

    Config config;
    config.load(config_path);
    config.load_blacklist("blacklist.txt");

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);  // a closed socket should give an error, not kill us
    raise_file_limit();
    Logger::open(config.log_file);

    Telemetry telemetry;
    AdaptiveCache cache(config.cache_size_bytes, config.element_size_bytes,
                        config.initial_policy, config.adaptive_window);
    std::string disk_folder = config.cache_enabled ? config.disk_cache_dir : "";  // "" = off
    DiskCache disk(disk_folder, config.disk_cache_ttl_seconds);
    ThreadPool pool(config.threads, /*max_background_jobs=*/500);

    Server server(config, telemetry);
    if (!server.start()) {
        std::cerr << "Could not start the server, see " << config.log_file << "\n";
        return 1;
    }

    RequestHandler handler(config, cache, disk, telemetry, pool,
                           [&server](int client_fd, int server_fd) {
                               server.add_tunnel(client_fd, server_fd);
                           });

    // Monitor thread: writes a summary line to the log every few seconds.
    std::thread monitor([&] {
        auto next_report = std::chrono::steady_clock::now();
        while (g_running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (std::chrono::steady_clock::now() < next_report) continue;
            next_report += std::chrono::seconds(config.report_interval_seconds);
            Logger::info("MONITOR ", telemetry.one_line_summary());
        }
    });

    std::cout << "Proxy listening on " << config.listen_address << ":" << config.port << " with "
              << config.threads << " worker threads. Stats: curl -x " << config.listen_address
              << ":" << config.port << " http://proxy.stats/\n";
    Logger::info("Proxy started on port ", config.port, " with ", config.threads, " workers");

    // Runs until Ctrl-C. Every complete request becomes a job for a worker.
    server.run(g_running, [&](int client_fd, std::string request) {
        pool.submit([&handler, client_fd, request = std::move(request)] {
            handler.handle(client_fd, request);
        });
    });

    std::cout << "\nShutting down...\n";
    pool.stop();  // finish the requests already being served
    monitor.join();
    Logger::info("Proxy stopped. Final stats: ", telemetry.one_line_summary());
    return 0;
}
