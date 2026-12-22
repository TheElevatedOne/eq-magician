#include "calibration.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "textutil.hpp"

namespace eqm {

namespace {

double interpLog(const std::vector<double>& f, const std::vector<double>& y, double freq) {
    if (f.empty()) return 0;
    if (freq <= f.front()) return y.front();
    if (freq >= f.back()) return y.back();
    auto it = std::upper_bound(f.begin(), f.end(), freq);
    size_t i = size_t(it - f.begin());
    double f0 = f[i - 1], f1 = f[i];
    double t = (std::log(freq) - std::log(f0)) / (std::log(f1) - std::log(f0));
    return y[i - 1] + t * (y[i] - y[i - 1]);
}

}  // namespace

double Calibration::dbAt(double freq) const { return interpLog(f, db, freq); }

double Calibration::phaseAt(double freq) const { return hasPhase ? interpLog(f, phaseDeg, freq) : 0.0; }

bool Calibration::load(const std::string& p, std::string& err) {
    std::ifstream in(p);
    if (!in) {
        err = "cannot open " + p;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    if (!parse(ss.str(), err)) return false;
    path = p;
    return true;
}

bool Calibration::parse(const std::string& text, std::string& err) {
    f.clear();
    db.clear();
    phaseDeg.clear();
    hasPhase = true;
    sensFactorDb = 0;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        std::string lower = toLower(line);
        auto sf = lower.find("sens factor");
        if (sf != std::string::npos) {
            auto eq = lower.find('=', sf);
            if (eq != std::string::npos) sensFactorDb = std::atof(lower.c_str() + eq + 1);
        }
        auto se = lower.find("sensitivity");
        if (se != std::string::npos) {
            const char* s = lower.c_str() + se + 11;
            while (*s && !(std::isdigit(uint8_t(*s)) || *s == '-')) s++;
            sensitivityDbfs = std::atof(s);
        }
        std::vector<double> v;
        if (!parseNumbers(line, v) || v.size() < 2 || v[0] <= 0) continue;
        f.push_back(v[0]);
        db.push_back(v[1]);
        if (v.size() >= 3)
            phaseDeg.push_back(v[2]);
        else
            hasPhase = false;
    }
    if (f.size() < 2) {
        err = "no calibration data found (expected lines of \"frequency dB [phase]\")";
        f.clear();
        db.clear();
        phaseDeg.clear();
        return false;
    }
    // Sort by frequency in case the file is not ordered.
    std::vector<size_t> idx(f.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
    std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return f[a] < f[b]; });
    std::vector<double> f2, d2, p2;
    for (size_t i : idx) {
        f2.push_back(f[i]);
        d2.push_back(db[i]);
        if (hasPhase) p2.push_back(phaseDeg[i]);
    }
    f = std::move(f2);
    db = std::move(d2);
    phaseDeg = std::move(p2);
    if (!hasPhase) phaseDeg.clear();
    return true;
}

}  // namespace eqm
