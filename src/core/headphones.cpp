#include "headphones.hpp"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <regex>
#include <sstream>

#include "analysis.hpp"
#include "fetch.hpp"
#include "filters.hpp"
#include "textutil.hpp"

using nlohmann::json;

namespace eqm {

namespace {

std::string str(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key)) return "";
    const auto& v = j[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return v.dump();
    return "";
}

}  // namespace

bool parsePhoneBook(const std::string& text, std::vector<HpPhone>& out, std::string& err) {
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_array()) {
        err = "phone_book.json is not a JSON list of brands";
        return false;
    }
    out.clear();
    for (const auto& b : root) {
        if (!b.is_object() || !b.contains("phones") || !b["phones"].is_array()) continue;
        std::string brand = str(b, "name");
        for (const auto& p : b["phones"]) {
            HpPhone base;
            base.brand = brand;
            if (p.is_string()) {
                base.name = base.file = p.get<std::string>();
                out.push_back(base);
                continue;
            }
            if (!p.is_object()) continue;
            base.name = str(p, "name");
            base.price = str(p, "price");
            base.reviewScore = str(p, "reviewScore");
            base.reviewLink = str(p, "reviewLink");
            base.shopLink = str(p, "shopLink");
            std::string prefix = str(p, "prefix");
            if (!p.contains("file") || p["file"].is_string()) {
                base.file = p.contains("file") ? p["file"].get<std::string>() : base.name;
                if (base.name.empty()) base.name = base.file;
                out.push_back(base);
                continue;
            }
            if (!p["file"].is_array()) continue;
            const auto& files = p["file"];
            const json suffix = p.contains("suffix") && p["suffix"].is_array() ? p["suffix"] : json::array();
            for (size_t i = 0; i < files.size(); i++) {
                if (!files[i].is_string()) continue;
                HpPhone v = base;
                v.file = files[i].get<std::string>();
                if (i < suffix.size() && suffix[i].is_string()) {
                    std::string s = suffix[i].get<std::string>();
                    if (!s.empty()) v.name = base.name + " " + s;
                } else if (!prefix.empty() && v.file.rfind(prefix, 0) == 0) {
                    v.name = base.name + v.file.substr(prefix.size());
                } else if (files.size() > 1) {
                    v.name = v.file;
                }
                out.push_back(v);
            }
        }
    }
    if (out.empty()) {
        err = "phone_book.json lists no headphones";
        return false;
    }
    return true;
}

std::vector<HpTarget> parseConfigTargets(const std::string& js) {
    std::vector<HpTarget> out;
    // Strip // and /* */ comments so commented-out targets are ignored.
    std::string s;
    for (size_t i = 0; i < js.size(); i++) {
        if (js.compare(i, 2, "//") == 0 && (i == 0 || js[i - 1] != ':')) {
            while (i < js.size() && js[i] != '\n') i++;
        } else if (js.compare(i, 2, "/*") == 0) {
            size_t e = js.find("*/", i + 2);
            i = e == std::string::npos ? js.size() : e + 1;
        } else {
            s += js[i];
        }
    }
    size_t t = s.find("targets");
    if (t == std::string::npos) return out;
    size_t open = s.find('[', t);
    if (open == std::string::npos) return out;
    // Matching bracket of the targets list.
    int depth = 0;
    size_t close = open;
    for (; close < s.size(); close++) {
        if (s[close] == '[') depth++;
        if (s[close] == ']' && --depth == 0) break;
    }
    std::string list = s.substr(open, close - open + 1);
    std::regex group(R"(type\s*:\s*["']([^"']*)["']\s*,\s*files\s*:\s*\[([^\]]*)\])");
    std::regex item(R"(["']([^"']+)["'])");
    for (std::sregex_iterator g(list.begin(), list.end(), group), end; g != end; ++g) {
        std::string type = (*g)[1], files = (*g)[2];
        for (std::sregex_iterator f(files.begin(), files.end(), item); f != end; ++f) out.push_back({type, (*f)[1]});
    }
    return out;
}

std::string parseConfigDir(const std::string& js) {
    std::smatch m;
    std::regex dir(R"(DIR\s*=\s*["']([^"']*)["'])");
    if (std::regex_search(js, m, dir)) return m[1];
    return "";
}

bool parseFrText(const std::string& text, std::vector<double>& f, std::vector<double>& db) {
    f.clear();
    db.clear();
    std::vector<double> v;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!parseNumbers(line, v) || v.size() < 2 || !(v[0] > 0) || !std::isfinite(v[1])) continue;
        if (!f.empty() && v[0] <= f.back()) continue;
        f.push_back(v[0]);
        db.push_back(v[1]);
    }
    return f.size() >= 2;
}

const std::vector<double>& hpGrid() {
    static const std::vector<double> g = logGrid(20, 20000, 48);
    return g;
}

std::vector<double> resampleTo(const std::vector<double>& f, const std::vector<double>& db, const std::vector<double>& grid) {
    std::vector<double> out(grid.size());
    if (f.empty()) return out;
    for (size_t i = 0; i < grid.size(); i++) {
        double x = grid[i];
        if (x <= f.front()) {
            out[i] = db.front();
            continue;
        }
        if (x >= f.back()) {
            out[i] = db.back();
            continue;
        }
        size_t k = size_t(std::upper_bound(f.begin(), f.end(), x) - f.begin());
        double t = (std::log(x) - std::log(f[k - 1])) / (std::log(f[k]) - std::log(f[k - 1]));
        out[i] = db[k - 1] + t * (db[k] - db[k - 1]);
    }
    return out;
}

std::vector<double> smoothDb(const std::vector<double>& db, double octaves, int ppo) {
    if (octaves <= 0 || db.empty()) return db;
    int half = std::max(0, int(std::lround(octaves * ppo / 2.0)));
    if (half == 0) return db;
    std::vector<double> pre(db.size() + 1, 0.0), out(db.size());
    for (size_t i = 0; i < db.size(); i++) pre[i + 1] = pre[i] + db[i];
    for (size_t i = 0; i < db.size(); i++) {
        size_t a = i >= size_t(half) ? i - size_t(half) : 0, b = std::min(db.size(), i + size_t(half) + 1);
        out[i] = (pre[b] - pre[a]) / double(b - a);
    }
    return out;
}

std::vector<double> channelCurve(const HpCurve& c, HpChannel ch) {
    if (ch == HpChannel::Left && c.hasL()) return c.l;
    if (ch == HpChannel::Right && c.hasR()) return c.r;
    if (c.hasL() && c.hasR()) {
        // Average in the power domain, so a dip in one channel does not dominate.
        std::vector<double> out(c.l.size());
        for (size_t i = 0; i < out.size(); i++)
            out[i] = 10.0 * std::log10(0.5 * (std::pow(10.0, c.l[i] / 10.0) + std::pow(10.0, c.r[i] / 10.0)));
        return out;
    }
    return c.hasL() ? c.l : c.r;
}

double channelImbalanceDb(const HpCurve& c) {
    if (!c.hasL() || !c.hasR()) return 0;
    auto l = smoothDb(c.l, 1.0 / 3.0), r = smoothDb(c.r, 1.0 / 3.0);
    // Compare shapes: remove the overall level difference first.
    double off = normalisationOffset(l, HpNorm::Level, 0, 0) - normalisationOffset(r, HpNorm::Level, 0, 0);
    const auto& g = hpGrid();
    double worst = 0;
    for (size_t i = 0; i < g.size() && i < l.size(); i++)
        if (g[i] >= 100 && g[i] <= 10000) worst = std::max(worst, std::fabs((l[i] + off) - r[i]));
    return worst;
}

double normalisationOffset(const std::vector<double>& db, HpNorm mode, double hz, double targetDb) {
    const auto& g = hpGrid();
    if (db.size() != g.size() || db.empty()) return 0;
    if (mode == HpNorm::AtFrequency) {
        size_t k = size_t(std::lower_bound(g.begin(), g.end(), hz) - g.begin());
        k = std::min(k, g.size() - 1);
        return targetDb - db[k];
    }
    double acc = 0;
    int n = 0;
    for (size_t i = 0; i < g.size(); i++)
        if (g[i] >= 100 && g[i] <= 10000) acc += db[i], n++;
    return n ? targetDb - acc / n : 0;
}

std::vector<double> adjustTarget(const std::vector<double>& db, const TargetAdjust& a) {
    const auto& g = hpGrid();
    std::vector<double> out = db;
    const double fs = 96000;
    Biquad ls = designBiquad({FilterType::LS, true, a.bassHz, a.bassDb, 0.707}, fs);
    Biquad hs = designBiquad({FilterType::HS, true, a.trebleHz, a.trebleDb, 0.707}, fs);
    for (size_t i = 0; i < out.size() && i < g.size(); i++) {
        double f = g[i];
        out[i] += a.tiltDbPerOct * std::log2(f / 1000.0);
        if (a.bassDb != 0) out[i] += 20.0 * std::log10(std::abs(ls.response(f, fs)));
        if (a.trebleDb != 0) out[i] += 20.0 * std::log10(std::abs(hs.response(f, fs)));
    }
    return out;
}

AutoEqSettings headphoneEqSettings() {
    AutoEqSettings s;
    s.fLow = 20;
    s.fHigh = 12000;
    s.maxFilters = 8;
    s.maxBoostDb = 6;
    s.maxOverallBoostDb = 6;
    s.maxCutDb = 15;
    s.qMin = 0.4;
    s.qMax = 4;
    s.flatnessDb = 0.5;
    s.allowShelves = true;
    s.sampleRate = 48000;
    s.ppo = 48;
    return s;
}

AutoEqResult headphoneAutoEq(const std::vector<double>& db, const std::vector<double>& target, const AutoEqSettings& s) {
    TargetSettings t;
    t.autoLevel = true;
    const auto& g = hpGrid();
    for (size_t i = 0; i < g.size() && i < target.size(); i++) t.houseCurve.emplace_back(g[i], target[i]);
    return autoEq(g, db, t, s);
}

bool loadTargetFile(const std::string& path, std::vector<double>& db, std::string& err) {
    std::string text;
    std::vector<double> f, d;
    if (!fetchText(path, text, err) || !parseFrText(text, f, d)) {
        if (err.empty()) err = "no frequency response data in " + path;
        return false;
    }
    db = resampleTo(f, d, hpGrid());
    return true;
}

bool HpDatabase::load(const std::string& location, std::string& err) {
    phones_.clear();
    targets_.clear();
    std::string loc = trim(location);
    if (loc.empty()) {
        err = "no database location";
        return false;
    }
    std::string text;
    std::string e1;
    // A phone_book.json given directly.
    if (loc.size() > 15 && loc.substr(loc.size() - 15) == "phone_book.json") {
        if (!fetchText(loc, text, err, 3600)) return false;
        data_ = loc.substr(0, loc.size() - 15);
    } else {
        // A site root with config.js telling where the data lives, or the data directory itself.
        std::string config;
        std::string dir = "data/";
        if (fetchText(joinLocation(loc, "config.js"), config, e1, 3600)) {
            std::string d = parseConfigDir(config);
            if (!d.empty()) dir = d;
            targets_ = parseConfigTargets(config);
        }
        std::string tryData = joinLocation(loc, dir);
        if (fetchText(joinLocation(tryData, "phone_book.json"), text, e1, 3600)) {
            data_ = tryData;
        } else if (fetchText(joinLocation(loc, "phone_book.json"), text, err, 3600)) {
            data_ = loc;
        } else {
            err = "no phone_book.json at " + loc + " (" + err + ")";
            return false;
        }
    }
    if (!data_.empty() && data_.back() != '/' && data_.back() != '\\') data_ += '/';
    return parsePhoneBook(text, phones_, err);
}

bool HpDatabase::loadCurve(const HpPhone& p, HpCurve& out, std::string& err) const {
    out = HpCurve{};
    out.name = p.label();
    std::string text, e;
    std::vector<double> f, db;
    if (fetchText(joinLocation(data_, p.file + " L.txt"), text, e) && parseFrText(text, f, db)) out.l = resampleTo(f, db, hpGrid());
    if (fetchText(joinLocation(data_, p.file + " R.txt"), text, e) && parseFrText(text, f, db)) out.r = resampleTo(f, db, hpGrid());
    if (!out.hasL() && !out.hasR() && fetchText(joinLocation(data_, p.file + ".txt"), text, e) && parseFrText(text, f, db))
        out.l = resampleTo(f, db, hpGrid());
    if (!out.hasL() && !out.hasR()) {
        err = "no measurement found for " + p.label() + " (" + e + ")";
        return false;
    }
    return true;
}

bool HpDatabase::loadTarget(const HpTarget& t, std::vector<double>& db, std::string& err) const {
    std::string text;
    std::vector<double> f, d;
    if (!fetchText(joinLocation(data_, t.name + " Target.txt"), text, err) || !parseFrText(text, f, d)) {
        if (err.empty()) err = "cannot read target " + t.name;
        return false;
    }
    db = resampleTo(f, d, hpGrid());
    return true;
}

std::vector<size_t> HpDatabase::search(const std::string& query) const {
    std::vector<std::string> words;
    std::istringstream in(toLower(query));
    for (std::string w; in >> w;) words.push_back(w);
    std::vector<size_t> out;
    for (size_t i = 0; i < phones_.size(); i++) {
        std::string hay = toLower(phones_[i].label());
        bool ok = true;
        for (const auto& w : words) ok = ok && hay.find(w) != std::string::npos;
        if (ok) out.push_back(i);
    }
    return out;
}

}  // namespace eqm
