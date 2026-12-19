// http.cpp
//
// Author: Midhun Lokesh
#include "http.h"

#include <sstream>

#include "util.h"

static const size_t MAX_HEADER_BYTES = 64 * 1024;
static const size_t MAX_BODY_BYTES = 10 * 1024 * 1024;

// Splits "host:port" (or "[ipv6]:port") into its parts.
static bool split_host_port(const std::string& text, std::string& host, int& port) {
    std::string port_text;
    if (!text.empty() && text[0] == '[') {  // IPv6 literal like [::1]:8080
        size_t close = text.find(']');
        if (close == std::string::npos) return false;
        host = text.substr(1, close - 1);
        if (close + 1 < text.size() && text[close + 1] == ':') port_text = text.substr(close + 2);
    } else {
        size_t colon = text.rfind(':');
        host = text.substr(0, colon);
        if (colon != std::string::npos) port_text = text.substr(colon + 1);
    }
    if (!port_text.empty()) {
        try {
            port = std::stoi(port_text);
        } catch (...) {
            return false;
        }
    }
    return !host.empty() && port > 0 && port < 65536;
}

std::string HttpRequest::header(const std::string& name) const {
    for (const auto& h : headers)
        if (iequals(h.first, name)) return h.second;
    return "";
}

std::string HttpRequest::cache_key() const {
    return to_lower(host) + ":" + std::to_string(port) + path;
}

std::string HttpRequest::to_origin_request() const {
    std::string out = method + " " + path + " " + version + "\r\n";
    for (const auto& h : headers) {
        // These headers are only meant for the proxy hop, not the website.
        if (iequals(h.first, "Proxy-Connection") || iequals(h.first, "Connection") ||
            iequals(h.first, "Keep-Alive") || iequals(h.first, "Proxy-Authorization"))
            continue;
        out += h.first + ": " + h.second + "\r\n";
    }
    out += "Connection: close\r\n\r\n";
    out += body;
    return out;
}

bool parse_request(const std::string& raw, HttpRequest& request) {
    size_t head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos) return false;

    std::istringstream lines(raw.substr(0, head_end));
    std::string line;

    // Request line: METHOD TARGET VERSION
    if (!std::getline(lines, line)) return false;
    std::istringstream first(trim(line));
    if (!(first >> request.method >> request.target >> request.version)) return false;
    if (request.version.rfind("HTTP/", 0) != 0) return false;

    // Headers: "Name: value"
    while (std::getline(lines, line)) {
        line = trim(line);
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        request.headers.emplace_back(trim(line.substr(0, colon)), trim(line.substr(colon + 1)));
    }
    request.body = raw.substr(head_end + 4);

    // CONNECT target is "host:port"
    if (request.method == "CONNECT") {
        request.port = 443;
        request.path = "";
        return split_host_port(request.target, request.host, request.port);
    }

    // Absolute target: "http://host[:port]/path" (what browsers send to a proxy)
    std::string host_part;
    const std::string scheme = "http://";
    if (to_lower(request.target.substr(0, scheme.size())) == scheme) {
        std::string rest = request.target.substr(scheme.size());
        size_t slash = rest.find('/');
        host_part = rest.substr(0, slash);
        request.path = (slash == std::string::npos) ? "/" : rest.substr(slash);
    } else if (!request.target.empty() && request.target[0] == '/') {
        // Origin-form "/path": the host comes from the Host header
        host_part = request.header("Host");
        request.path = request.target;
    } else {
        return false;  // e.g. "https://..." without CONNECT, which we don't support
    }

    request.port = 80;
    return split_host_port(host_part, request.host, request.port);
}

RequestStatus check_request_complete(const std::string& buffer) {
    size_t head_end = buffer.find("\r\n\r\n");
    if (head_end == std::string::npos) {  // headers not finished yet
        if (buffer.size() > MAX_HEADER_BYTES) return RequestStatus::Invalid;
        return RequestStatus::Incomplete;
    }

    // Find Content-Length, if any, to know how much body to wait for.
    std::string head = to_lower(buffer.substr(0, head_end));
    if (head.find("\ntransfer-encoding:") != std::string::npos)
        return RequestStatus::Invalid;  // chunked request bodies are not supported

    size_t body_length = 0;
    size_t pos = head.find("\ncontent-length:");
    if (pos != std::string::npos) {
        try {
            body_length = std::stoul(head.substr(pos + 16));
        } catch (...) {
            return RequestStatus::Invalid;
        }
        if (body_length > MAX_BODY_BYTES) return RequestStatus::Invalid;
    }

    return buffer.size() >= head_end + 4 + body_length ? RequestStatus::Complete
                                                       : RequestStatus::Incomplete;
}

bool parse_response_head(const std::string& raw, ResponseInfo& info) {
    size_t head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos) return false;
    info.header_length = head_end + 4;

    std::istringstream lines(raw.substr(0, head_end));
    std::string line;
    std::getline(lines, line);  // "HTTP/1.1 200 OK"
    std::istringstream first(line);
    std::string version;
    if (!(first >> version >> info.status)) return false;

    while (std::getline(lines, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = trim(line.substr(0, colon));
        std::string value = trim(line.substr(colon + 1));
        if (iequals(name, "Cache-Control")) info.cache_control = to_lower(value);
        if (iequals(name, "Content-Type")) info.content_type = to_lower(value);
    }
    return true;
}

std::string make_response(int status, const std::string& reason, const std::string& body) {
    return "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n" +
           "Content-Type: text/plain\r\n" +
           "Content-Length: " + std::to_string(body.size()) + "\r\n" +
           "Connection: close\r\n\r\n" + body;
}
