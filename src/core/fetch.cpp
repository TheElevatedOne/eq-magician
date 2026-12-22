#include "fetch.hpp"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>

#ifdef EQM_HAVE_CURL
#include <curl/curl.h>
#endif

#include "textutil.hpp"

namespace eqm {

namespace fs = std::filesystem;

bool isUrl(const std::string& l) { return l.rfind("http://", 0) == 0 || l.rfind("https://", 0) == 0; }

namespace {

std::string percentEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            o += char(c);
        } else {
            o += '%';
            o += hex[c >> 4];
            o += hex[c & 15];
        }
    }
    return o;
}

}  // namespace

std::string joinLocation(const std::string& base, const std::string& file) {
    std::string b = base;
    if (!b.empty() && b.back() != '/' && b.back() != '\\') b += '/';
    return b + (isUrl(base) ? percentEncode(file) : file);
}

std::string cacheDir() {
    fs::path base;
#ifdef _WIN32
    if (const char* a = std::getenv("LOCALAPPDATA")) base = a;
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) base = fs::path(h) / "Library" / "Caches";
#else
    if (const char* x = std::getenv("XDG_CACHE_HOME"); x && *x)
        base = x;
    else if (const char* h = std::getenv("HOME"))
        base = fs::path(h) / ".cache";
#endif
    if (base.empty()) base = fs::temp_directory_path();
    fs::path dir = base / "eq-magician";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.string();
}

namespace {

fs::path cachePathFor(const std::string& url) {
    // Cache key: FNV-1a hash of the URL (the readable name alone could collide across sites).
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : url) h = (h ^ c) * 1099511628211ull;
    char name[32];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(h));
    return fs::path(cacheDir()) / "web" / name;
}

#ifdef EQM_HAVE_CURL
size_t writeCb(char* p, size_t size, size_t n, void* user) {
    static_cast<std::string*>(user)->append(p, size * n);
    return size * n;
}

bool download(const std::string& url, std::string& out, std::string& err) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    CURL* c = curl_easy_init();
    if (!c) {
        err = "cannot initialise libcurl";
        return false;
    }
    out.clear();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "eq-magician/" EQM_CORE_VERSION);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    CURLcode r = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (r != CURLE_OK) {
        err = std::string("download failed: ") + curl_easy_strerror(r);
        return false;
    }
    if (code >= 400) {
        err = "HTTP " + std::to_string(code) + " for " + url;
        return false;
    }
    return true;
}
#endif

}  // namespace

bool fetchText(const std::string& location, std::string& out, std::string& err, double maxAgeS) {
    if (!isUrl(location)) {
        if (!readFile(location, out)) {
            err = "cannot read " + location;
            return false;
        }
        return true;
    }
    fs::path cp = cachePathFor(location);
    std::error_code ec;
    if (maxAgeS > 0 && fs::exists(cp, ec)) {
        auto age = fs::file_time_type::clock::now() - fs::last_write_time(cp, ec);
        if (!ec && std::chrono::duration<double>(age).count() < maxAgeS && readFile(cp.string(), out)) return true;
    }
#ifdef EQM_HAVE_CURL
    if (download(location, out, err)) {
        fs::create_directories(cp.parent_path(), ec);
        writeFile(cp.string(), out);
        return true;
    }
    // Offline: use an old copy if there is one.
    if (readFile(cp.string(), out)) return true;
    return false;
#else
    err = "this build cannot download (built without libcurl): " + location;
    return readFile(cp.string(), out);
#endif
}

}  // namespace eqm
