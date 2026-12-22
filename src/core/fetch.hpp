// Reading text from a local path or an http(s) URL (libcurl), with an on-disk cache for URLs.
#pragma once

#include <string>

namespace eqm {

bool isUrl(const std::string& location);
// Joins a base (directory or URL, with or without a trailing slash) and a relative file name.
// File names in URLs are percent-encoded.
std::string joinLocation(const std::string& base, const std::string& file);
// maxAgeS: reuse a cached download younger than this (0 = always download, fall back to the cache
// when offline). Local paths are read directly.
bool fetchText(const std::string& location, std::string& out, std::string& err, double maxAgeS = 7 * 24 * 3600.0);
std::string cacheDir();  // created if missing

}  // namespace eqm
