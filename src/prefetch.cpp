// prefetch.cpp
//
// Author: Midhun Lokesh
#include "prefetch.h"

#include "util.h"

// Reads the value of attribute `name` (e.g. src) from the text of one tag.
// Accepts double quotes, single quotes or no quotes.
static std::string attribute_value(const std::string& tag, const std::string& name) {
    size_t pos = 0;
    while ((pos = tag.find(name, pos)) != std::string::npos) {
        // Must be a whole attribute name: preceded by a space, followed by '='
        bool starts_word = pos > 0 && std::isspace(static_cast<unsigned char>(tag[pos - 1]));
        size_t eq = tag.find_first_not_of(" \t\r\n", pos + name.size());
        if (!starts_word || eq == std::string::npos || tag[eq] != '=') {
            pos += name.size();
            continue;
        }
        size_t start = tag.find_first_not_of(" \t\r\n", eq + 1);
        if (start == std::string::npos) return "";

        char quote = tag[start];
        if (quote == '"' || quote == '\'') {
            size_t end = tag.find(quote, start + 1);
            return end == std::string::npos ? "" : tag.substr(start + 1, end - start - 1);
        }
        size_t end = tag.find_first_of(" \t\r\n>", start);
        return tag.substr(start, end - start);
    }
    return "";
}

std::vector<std::string> find_asset_links(const std::string& html) {
    std::vector<std::string> links;
    std::string lower = to_lower(html);  // tag names are case-insensitive

    size_t pos = 0;
    while ((pos = lower.find('<', pos)) != std::string::npos) {
        size_t end = lower.find('>', pos);
        if (end == std::string::npos) break;
        std::string tag = lower.substr(pos, end - pos);

        std::string attr;
        if (tag.rfind("<img", 0) == 0 || tag.rfind("<script", 0) == 0) attr = "src";
        else if (tag.rfind("<link", 0) == 0) attr = "href";

        if (!attr.empty()) {
            // Read the value from the original text so the URL keeps its case.
            std::string value = attribute_value(html.substr(pos, end - pos), attr);
            if (value.empty()) value = attribute_value(tag, attr);  // e.g. SRC= in caps
            if (!value.empty()) links.push_back(value);
        }
        pos = end;
    }
    return links;
}

bool make_prefetch_request(const HttpRequest& page, const std::string& link, HttpRequest& out) {
    std::string url = trim(link);
    size_t hash = url.find('#');
    if (hash != std::string::npos) url = url.substr(0, hash);  // fragments never reach the server
    if (url.empty()) return false;

    std::string target;
    std::string lower = to_lower(url);
    std::string page_host = page.host + ":" + std::to_string(page.port);

    if (lower.rfind("http://", 0) == 0) {
        target = url;                                   // already absolute
    } else if (lower.rfind("//", 0) == 0) {
        target = "http:" + url;                         // same scheme as the page
    } else if (lower.find(':') != std::string::npos && lower.find(':') < lower.find('/')) {
        return false;                                   // https:, data:, javascript:, mailto:
    } else if (url[0] == '/') {
        target = "http://" + page_host + url;           // relative to the site root
    } else {
        std::string dir = page.path.substr(0, page.path.find('?'));
        dir = dir.substr(0, dir.rfind('/') + 1);        // "/blog/post.html" -> "/blog/"
        target = "http://" + page_host + dir + url;     // relative to the page's folder
    }

    std::string raw = "GET " + target + " HTTP/1.1\r\n"
                      "User-Agent: AdaptiveProxy-Prefetch\r\n"
                      "Accept: */*\r\n\r\n";
    if (!parse_request(raw, out)) return false;
    out.headers.emplace_back("Host", out.port == 80 ? out.host
                                                     : out.host + ":" + std::to_string(out.port));
    return true;
}
