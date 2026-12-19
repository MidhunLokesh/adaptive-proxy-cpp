// prefetch.h - Finding the assets inside an HTML page
//
// When a page comes back, a browser will soon ask for its images, scripts
// and stylesheets. These helpers find those URLs so the proxy can fetch
// them first. The decision of WHEN to prefetch (only during busy traffic)
// is made in RequestHandler using Telemetry.
//
// Author: Midhun Lokesh
#pragma once

#include <string>
#include <vector>

#include "http.h"

// Returns the src/href values of <img>, <script> and <link> tags.
std::vector<std::string> find_asset_links(const std::string& html);

// Turns a link found on `page` into a GET request for it.
// Handles "/a.png", "a.png", "//host/a.png" and "http://host/a.png".
// Returns false for links we cannot prefetch (https, data:, javascript:, ...).
bool make_prefetch_request(const HttpRequest& page, const std::string& link, HttpRequest& out);
