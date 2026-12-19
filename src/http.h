// http.h - Our own small HTTP/1.x parser for requests and response headers
//
// Author: Midhun Lokesh
#pragma once

#include <string>
#include <utility>
#include <vector>

struct HttpRequest {
    std::string method;   // GET, POST, CONNECT, ...
    std::string target;   // as sent: "http://site.com/a", "site.com:443", or "/a"
    std::string version;  // HTTP/1.1
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;

    // Filled in from the target (or the Host header)
    std::string host;
    int port = 80;
    std::string path = "/";

    // Case-insensitive header lookup. Returns "" if missing.
    std::string header(const std::string& name) const;

    // "site.com:80/a?b=1" - includes the port so different ports never share an entry
    std::string cache_key() const;

    // The request to send to the website: origin-form path, all headers kept,
    // proxy-only headers removed, and "Connection: close" so it ends cleanly.
    std::string to_origin_request() const;
};

// Parses a complete request. Returns false if it is malformed.
bool parse_request(const std::string& raw, HttpRequest& request);

// Used by the event loop while bytes are still arriving.
enum class RequestStatus { Incomplete, Complete, Invalid };
RequestStatus check_request_complete(const std::string& buffer);

// The parts of a response we need to decide whether to cache it.
struct ResponseInfo {
    int status = 0;
    std::string cache_control;
    std::string content_type;
    size_t header_length = 0;  // bytes up to and including the blank line
};
bool parse_response_head(const std::string& raw, ResponseInfo& info);

// A ready-made small response, e.g. make_response(403, "Forbidden", "Blocked host")
std::string make_response(int status, const std::string& reason, const std::string& body);
