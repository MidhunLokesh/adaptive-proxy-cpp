// request_handler.cpp
//
// Author: Midhun Lokesh
#include "request_handler.h"

#include <sys/socket.h>
#include <unistd.h>

#include <chrono>

#include "logger.h"
#include "net.h"
#include "prefetch.h"

static const int ORIGIN_TIMEOUT_SECONDS = 15;
static const int CLIENT_TIMEOUT_SECONDS = 30;

using Clock = std::chrono::steady_clock;

static double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

RequestHandler::RequestHandler(const Config& config, AdaptiveCache& cache, DiskCache& disk,
                               Telemetry& telemetry, ThreadPool& pool, TunnelCallback start_tunnel)
    : config_(config), cache_(cache), disk_(disk), telemetry_(telemetry), pool_(pool),
      start_tunnel_(std::move(start_tunnel)) {}

void RequestHandler::handle(int client_fd, const std::string& raw_request) {
    // The event loop used a non-blocking socket. A worker uses simple
    // blocking calls, with timeouts so a slow client can't hold it forever.
    set_nonblocking(client_fd, false);
    set_socket_timeouts(client_fd, CLIENT_TIMEOUT_SECONDS);

    HttpRequest request;
    if (!parse_request(raw_request, request)) {
        send_all(client_fd, make_response(400, "Bad Request", "Could not parse request\n"));
    } else if (request.host == "proxy.stats") {
        send_stats(client_fd);  // curl -x localhost:8888 http://proxy.stats/
    } else if (config_.is_blacklisted(request.host)) {
        Logger::warn("Blocked ", request.method, " to blacklisted host ", request.host);
        send_all(client_fd, make_response(403, "Forbidden", "This site is blocked by the proxy\n"));
    } else if (request.method == "CONNECT") {
        open_tunnel(client_fd, request);
        return;  // the event loop now owns client_fd (or open_tunnel closed it)
    } else {
        serve_http(client_fd, request);
    }

    close(client_fd);
    telemetry_.connection_closed();
}

void RequestHandler::serve_http(int client_fd, const HttpRequest& request) {
    Clock::time_point start = Clock::now();

    // Only plain GETs without login details are shared through the cache.
    bool cacheable = config_.cache_enabled && request.method == "GET" &&
                     request.header("Authorization").empty();
    std::string key = request.cache_key();

    if (cacheable) {
        // 1. Memory cache
        bool was_prefetched = false;
        if (Data data = cache_.get(key, &was_prefetched)) {
            send_all(client_fd, *data);
            if (was_prefetched) telemetry_.record_prefetch_hit();
            telemetry_.record_request(Outcome::MemoryHit, ms_since(start));
            return;
        }
        // 2. Disk cache (and copy it back into memory for next time)
        if (Data data = disk_.load(key)) {
            send_all(client_fd, *data);
            cache_.put(key, data, config_.cache_ttl_seconds);
            telemetry_.record_request(Outcome::DiskHit, ms_since(start));
            return;
        }
    }

    // 3. The website
    FetchResult result = fetch_from_origin(request, client_fd);

    if (!result.connected) {
        Logger::warn("Cannot reach ", request.host, ":", request.port);
        std::string message = "Cannot reach " + request.host + "\n";
        send_all(client_fd, make_response(502, "Bad Gateway", message));
        telemetry_.record_request(Outcome::Error, ms_since(start));
        return;
    }
    if (!result.sent_anything) {
        send_all(client_fd, make_response(504, "Gateway Timeout", "No response from website\n"));
        telemetry_.record_request(Outcome::Error, ms_since(start));
        return;
    }

    if (cacheable && is_storable(result)) {
        auto data = std::make_shared<const std::string>(std::move(result.response));
        cache_.put(key, data, config_.cache_ttl_seconds);
        disk_.save(key, *data);
        maybe_prefetch(request, *data);
        telemetry_.record_request(Outcome::Miss, ms_since(start));
    } else {
        telemetry_.record_request(cacheable ? Outcome::Miss : Outcome::NotCacheable,
                                  ms_since(start));
    }
}

RequestHandler::FetchResult RequestHandler::fetch_from_origin(const HttpRequest& request,
                                                              int client_fd) {
    FetchResult result;
    int origin_fd = connect_to_host(request.host, request.port, ORIGIN_TIMEOUT_SECONDS);
    if (origin_fd < 0) return result;
    result.connected = true;

    if (!send_all(origin_fd, request.to_origin_request())) {
        close(origin_fd);
        return result;
    }

    // Read the response in chunks. Each chunk goes straight to the client
    // (so big downloads start immediately) and is also kept for the cache,
    // unless the response turns out to be too big to cache.
    char buffer[64 * 1024];
    while (true) {
        ssize_t n = recv(origin_fd, buffer, sizeof(buffer), 0);
        if (n == 0) {
            result.complete = true;  // website closed the connection: response done
            break;
        }
        if (n < 0) break;  // error or timeout: incomplete, so it won't be cached
        size_t bytes = static_cast<size_t>(n);

        if (client_fd >= 0) {
            if (!send_all(client_fd, buffer, bytes)) break;  // client left: stop
            result.sent_anything = true;
        }

        if (result.too_big) continue;
        if (result.response.size() + bytes > config_.element_size_bytes) {
            result.too_big = true;  // keep streaming to the client, but stop keeping a copy
            std::string().swap(result.response);
        } else {
            result.response.append(buffer, bytes);
        }
    }
    close(origin_fd);
    return result;
}

bool RequestHandler::is_storable(const FetchResult& result) const {
    if (!result.complete || result.too_big || result.response.empty()) return false;

    ResponseInfo info;
    if (!parse_response_head(result.response, info)) return false;
    if (info.status != 200) return false;  // don't cache errors or redirects

    const std::string& cc = info.cache_control;
    if (cc.find("no-store") != std::string::npos || cc.find("private") != std::string::npos ||
        cc.find("no-cache") != std::string::npos)
        return false;
    return true;
}

void RequestHandler::maybe_prefetch(const HttpRequest& page, const std::string& response) {
    if (!config_.prefetch_enabled) return;

    ResponseInfo info;
    if (!parse_response_head(response, info)) return;
    if (info.content_type.find("text/html") == std::string::npos) return;

    // Telemetry-driven trigger: only prefetch when traffic is busy. During
    // quiet periods a prefetch would mostly fetch pages nobody asks for.
    double rps = telemetry_.requests_per_second();
    if (rps < config_.prefetch_min_rps) return;

    int started = 0;
    for (const std::string& link : find_asset_links(response.substr(info.header_length))) {
        if (started >= config_.prefetch_max_per_page) break;

        HttpRequest asset;
        if (!make_prefetch_request(page, link, asset)) continue;
        if (config_.is_blacklisted(asset.host)) continue;

        std::string key = asset.cache_key();
        if (cache_.contains_fresh(key) || disk_.has_fresh(key)) continue;
        {
            std::lock_guard<std::mutex> lock(prefetch_mutex_);
            if (!prefetching_.insert(key).second) continue;  // already being fetched
        }

        if (pool_.try_submit_background([this, asset] { prefetch(asset); })) {
            telemetry_.record_prefetch_started();
            started++;
        } else {
            std::lock_guard<std::mutex> lock(prefetch_mutex_);
            prefetching_.erase(key);  // queue full: skip
        }
    }
    if (started > 0)
        Logger::info("Prefetching ", started, " assets of ", page.host, page.path,
                     " (rps=", rps, ")");
}

void RequestHandler::prefetch(const HttpRequest& request) {
    std::string key = request.cache_key();
    if (!cache_.contains_fresh(key)) {
        FetchResult result = fetch_from_origin(request, -1);
        if (is_storable(result)) {
            auto data = std::make_shared<const std::string>(std::move(result.response));
            cache_.put(key, data, config_.cache_ttl_seconds, /*prefetched=*/true);
            disk_.save(key, *data);
            telemetry_.record_prefetch_stored();
        }
    }
    std::lock_guard<std::mutex> lock(prefetch_mutex_);
    prefetching_.erase(key);
}

void RequestHandler::open_tunnel(int client_fd, const HttpRequest& request) {
    int server_fd = connect_to_host(request.host, request.port, ORIGIN_TIMEOUT_SECONDS);
    if (server_fd < 0) {
        Logger::warn("CONNECT failed to ", request.host, ":", request.port);
        std::string message = "Cannot reach " + request.host + "\n";
        send_all(client_fd, make_response(502, "Bad Gateway", message));
        close(client_fd);
        telemetry_.connection_closed();
        return;
    }
    if (!send_all(client_fd, std::string("HTTP/1.1 200 Connection established\r\n\r\n"))) {
        close(server_fd);
        close(client_fd);
        telemetry_.connection_closed();
        return;
    }
    telemetry_.record_tunnel();
    // From here the event loop copies bytes both ways. The proxy never sees
    // inside: the browser and the website do the TLS encryption themselves.
    start_tunnel_(client_fd, server_fd);
}

void RequestHandler::send_stats(int client_fd) {
    AdaptiveCache::Stats s = cache_.stats();
    std::string json = telemetry_.to_json(s.policy, s.items, s.bytes, s.policy_switches);
    std::string response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                           "Content-Length: " + std::to_string(json.size()) +
                           "\r\nConnection: close\r\n\r\n" + json;
    send_all(client_fd, response);
}
