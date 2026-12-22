#include "autoeq.hpp"

#include <algorithm>
#include <cmath>

#include "textutil.hpp"

namespace eqm {

double targetShapeDb(const TargetSettings& t, double f) {
    double db = 0;
    if (t.bassBoostDb != 0 && t.bassBoostHz > 0) {
        // Gentle first order shelf centred on bassBoostHz.
        double x = f / t.bassBoostHz;
        db += t.bassBoostDb * (1.0 / (1.0 + x * x));
    }
    if (t.tiltDbPerOct != 0) db += t.tiltDbPerOct * std::log2(f / 1000.0);
    const double fs = 192000;
    if (t.lfCutoffHz > 0 && t.lfOrder > 0)
        db += 20.0 * std::log10(std::abs(cascadeResponse(butterworth(true, t.lfOrder, t.lfCutoffHz, fs), f, fs)));
    if (t.hfCutoffHz > 0 && t.hfOrder > 0)
        db += 20.0 * std::log10(std::abs(cascadeResponse(butterworth(false, t.hfOrder, t.hfCutoffHz, fs), f, fs)));
    const auto& hc = t.houseCurve;
    if (!hc.empty()) {
        if (f <= hc.front().first)
            db += hc.front().second;
        else if (f >= hc.back().first)
            db += hc.back().second;
        else {
            size_t i = 1;
            while (i < hc.size() && hc[i].first < f) i++;
            double a = std::log(hc[i - 1].first), b = std::log(hc[i].first);
            double u = (std::log(f) - a) / (b - a);
            db += hc[i - 1].second + u * (hc[i].second - hc[i - 1].second);
        }
    }
    return db;
}

double autoTargetLevel(const std::vector<double>& f, const std::vector<double>& db, const TargetSettings& t) {
    // Mean of the response relative to the target shape, ignoring the deepest quarter (dips).
    std::vector<double> d;
    for (size_t i = 0; i < f.size() && i < db.size(); i++) d.push_back(db[i] - targetShapeDb(t, f[i]));
    if (d.empty()) return t.levelDb;
    std::sort(d.begin(), d.end());
    double acc = 0;
    size_t from = d.size() / 4;
    for (size_t i = from; i < d.size(); i++) acc += d[i];
    return acc / double(d.size() - from);
}

bool loadHouseCurve(const std::string& path, std::vector<std::pair<double, double>>& out, std::string& err) {
    std::string text;
    if (!readFile(path, text)) {
        err = "cannot open " + path;
        return false;
    }
    out.clear();
    std::vector<double> v;
    for (const auto& line : split(text, '\n'))
        if (parseNumbers(line, v) && v.size() >= 2 && v[0] > 0) out.emplace_back(v[0], v[1]);
    std::sort(out.begin(), out.end());
    if (out.size() < 2) {
        err = "no house curve points (expected \"frequency dB\" lines)";
        return false;
    }
    return true;
}

namespace {

// Response of one filter in dB on the grid.
std::vector<double> filterDb(const FilterSpec& s, const std::vector<double>& f, double fs) {
    Biquad b = designBiquad(s, fs);
    std::vector<double> out(f.size());
    for (size_t i = 0; i < f.size(); i++) out[i] = 20.0 * std::log10(std::max(std::abs(b.response(f[i], fs)), 1e-12));
    return out;
}

constexpr double kDipWeight = 0.35;

struct Problem {
    const std::vector<double>& f;
    const std::vector<double>& db;
    const std::vector<double>& target;
    const AutoEqSettings& s;
};

// Parameters of the filters being optimised: log(fc), gain, log(Q) per filter.
void toParams(const std::vector<FilterSpec>& fl, const std::vector<size_t>& idx, std::vector<double>& p) {
    p.clear();
    for (size_t i : idx) {
        p.push_back(std::log(fl[i].fc));
        p.push_back(fl[i].gainDb);
        p.push_back(std::log(fl[i].q));
    }
}

void fromParams(std::vector<FilterSpec>& fl, const std::vector<size_t>& idx, const std::vector<double>& p,
                const AutoEqSettings& s) {
    for (size_t j = 0; j < idx.size(); j++) {
        FilterSpec& f = fl[idx[j]];
        f.fc = std::min(std::max(std::exp(p[3 * j]), s.fLow), std::min(s.fHigh, s.sampleRate * 0.45));
        f.gainDb = std::min(std::max(p[3 * j + 1], -s.maxCutDb), s.maxBoostDb);
        f.q = std::min(std::max(std::exp(p[3 * j + 2]), s.qMin), s.qMax);
    }
}

// Residuals: error to the target, plus a penalty where the total EQ boosts more than allowed.
void residuals(const Problem& pr, const std::vector<std::vector<double>>& resp, std::vector<double>& r) {
    size_t m = pr.f.size();
    r.assign(2 * m, 0.0);
    for (size_t i = 0; i < m; i++) {
        double eq = 0;
        for (const auto& v : resp) eq += v[i];
        double e = pr.db[i] + eq - pr.target[i];
        // Dips below the target count less: they are usually position dependent cancellations
        // that EQ cannot fill, and chasing them wastes filters (and amplifier power).
        r[i] = e >= 0 ? e : e * kDipWeight;
        double over = eq - pr.s.maxOverallBoostDb;
        r[m + i] = over > 0 ? over * 5.0 : 0.0;
    }
}

// Small penalty on each filter's gain (ridge). It keeps the fit from pairing a large boost with a
// large cut right next to it, which matches a curve detail on paper but not in practice.
void addRidge(const Problem& pr, const std::vector<FilterSpec>& fl, const std::vector<size_t>& idx, std::vector<double>& r) {
    const double k = 0.12 * std::sqrt(double(pr.f.size()) / 48.0);
    for (size_t i : idx) r.push_back(k * fl[i].gainDb);
}

double cost(const std::vector<double>& r) {
    double c = 0;
    for (double v : r) c += v * v;
    return c;
}

bool solve(std::vector<double> A, std::vector<double> b, size_t n, std::vector<double>& x) {
    // Gaussian elimination with partial pivoting on the n x n system A x = b.
    for (size_t c = 0; c < n; c++) {
        size_t piv = c;
        for (size_t r = c + 1; r < n; r++)
            if (std::fabs(A[r * n + c]) > std::fabs(A[piv * n + c])) piv = r;
        if (std::fabs(A[piv * n + c]) < 1e-15) return false;
        if (piv != c) {
            for (size_t k = 0; k < n; k++) std::swap(A[c * n + k], A[piv * n + k]);
            std::swap(b[c], b[piv]);
        }
        for (size_t r = c + 1; r < n; r++) {
            double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (size_t k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    x.assign(n, 0.0);
    for (size_t c = n; c-- > 0;) {
        double s = b[c];
        for (size_t k = c + 1; k < n; k++) s -= A[c * n + k] * x[k];
        x[c] = s / A[c * n + c];
    }
    return true;
}

// Levenberg-Marquardt over the filters listed in idx. Other filters stay fixed.
void levenbergMarquardt(const Problem& pr, std::vector<FilterSpec>& fl, const std::vector<size_t>& idx, int iters) {
    if (idx.empty()) return;
    const double fs = pr.s.sampleRate;
    std::vector<std::vector<double>> resp(fl.size());
    for (size_t i = 0; i < fl.size(); i++) resp[i] = fl[i].enabled ? filterDb(fl[i], pr.f, fs) : std::vector<double>(pr.f.size(), 0.0);
    std::vector<double> p, r;
    toParams(fl, idx, p);
    residuals(pr, resp, r);
    addRidge(pr, fl, idx, r);
    double c = cost(r);
    double lambda = 1e-2;
    const size_t np = p.size(), m = r.size();
    const double steps[3] = {1e-4, 1e-3, 1e-3};
    std::vector<double> J(m * np), rr;
    for (int it = 0; it < iters; it++) {
        // Numeric Jacobian; only the response of the perturbed filter changes.
        for (size_t k = 0; k < np; k++) {
            size_t j = k / 3;
            std::vector<double> pp = p;
            pp[k] += steps[k % 3];
            std::vector<FilterSpec> tmp = fl;
            fromParams(tmp, idx, pp, pr.s);
            auto saved = resp[idx[j]];
            resp[idx[j]] = filterDb(tmp[idx[j]], pr.f, fs);
            residuals(pr, resp, rr);
            addRidge(pr, tmp, idx, rr);
            resp[idx[j]] = std::move(saved);
            for (size_t i = 0; i < m; i++) J[i * np + k] = (rr[i] - r[i]) / steps[k % 3];
        }
        std::vector<double> JtJ(np * np, 0.0), Jtr(np, 0.0);
        for (size_t i = 0; i < m; i++) {
            if (r[i] == 0 && J[i * np] == 0) continue;
            for (size_t a = 0; a < np; a++) {
                double ja = J[i * np + a];
                if (ja == 0) continue;
                Jtr[a] += ja * r[i];
                for (size_t b = a; b < np; b++) JtJ[a * np + b] += ja * J[i * np + b];
            }
        }
        for (size_t a = 0; a < np; a++)
            for (size_t b = 0; b < a; b++) JtJ[a * np + b] = JtJ[b * np + a];
        bool improved = false;
        for (int tries = 0; tries < 8 && !improved; tries++) {
            std::vector<double> A = JtJ, g(np), d;
            for (size_t a = 0; a < np; a++) {
                A[a * np + a] += lambda * std::max(JtJ[a * np + a], 1e-9);
                g[a] = -Jtr[a];
            }
            if (!solve(A, g, np, d)) {
                lambda *= 10;
                continue;
            }
            std::vector<double> pn = p;
            for (size_t a = 0; a < np; a++) pn[a] += d[a];
            std::vector<FilterSpec> tmp = fl;
            fromParams(tmp, idx, pn, pr.s);
            auto respN = resp;
            for (size_t i : idx) respN[i] = filterDb(tmp[i], pr.f, fs);
            residuals(pr, respN, rr);
            addRidge(pr, tmp, idx, rr);
            double cn = cost(rr);
            if (cn < c) {
                toParams(tmp, idx, p);  // keep the clamped values
                fl = tmp;
                resp = std::move(respN);
                r = rr;
                double rel = (c - cn) / std::max(c, 1e-12);
                c = cn;
                lambda = std::max(lambda / 10, 1e-7);
                improved = true;
                if (rel < 1e-6) it = iters;
            } else {
                lambda *= 10;
            }
        }
        if (!improved) break;
    }
}

double rmsError(const Problem& pr, const std::vector<FilterSpec>& fl) {
    std::vector<std::vector<double>> resp;
    for (const auto& f : fl)
        if (f.enabled) resp.push_back(filterDb(f, pr.f, pr.s.sampleRate));
    std::vector<double> r;
    residuals(pr, resp, r);
    double s = 0;
    for (size_t i = 0; i < pr.f.size(); i++) s += r[i] * r[i];
    return pr.f.empty() ? 0 : std::sqrt(s / double(pr.f.size()));
}

std::vector<double> errorCurve(const Problem& pr, const std::vector<FilterSpec>& fl) {
    std::vector<double> e(pr.f.size());
    for (size_t i = 0; i < e.size(); i++) e[i] = pr.db[i] - pr.target[i];
    for (const auto& f : fl) {
        if (!f.enabled) continue;
        auto v = filterDb(f, pr.f, pr.s.sampleRate);
        for (size_t i = 0; i < e.size(); i++) e[i] += v[i];
    }
    return e;
}

std::vector<size_t> allIdx(const std::vector<FilterSpec>& fl) {
    std::vector<size_t> idx;
    for (size_t i = 0; i < fl.size(); i++)
        if (fl[i].enabled && filterTypeHasGain(fl[i].type)) idx.push_back(i);
    return idx;
}

}  // namespace

void optimiseFilters(std::vector<FilterSpec>& filters, const std::vector<double>& f, const std::vector<double>& db,
                     const std::vector<double>& target, const AutoEqSettings& s) {
    Problem pr{f, db, target, s};
    levenbergMarquardt(pr, filters, allIdx(filters), 100);
}

AutoEqResult autoEq(const std::vector<double>& f, const std::vector<double>& db, const TargetSettings& t,
                    const AutoEqSettings& s) {
    AutoEqResult res;
    for (size_t i = 0; i < f.size(); i++)
        if (f[i] >= s.fLow && f[i] <= s.fHigh) {
            res.f.push_back(f[i]);
            res.measuredDb.push_back(db[i]);
        }
    if (res.f.size() < 4) return res;
    double level = t.levelDb;
    if (t.autoLevel) level = autoTargetLevel(res.f, res.measuredDb, t);
    res.targetLevelDb = level;
    res.targetDb.resize(res.f.size());
    for (size_t i = 0; i < res.f.size(); i++) res.targetDb[i] = level + targetShapeDb(t, res.f[i]);

    Problem pr{res.f, res.measuredDb, res.targetDb, s};
    std::vector<FilterSpec> fl;
    res.rmsErrorBefore = rmsError(pr, fl);

    auto meanErr = [&](double a, double b) {
        auto e = errorCurve(pr, fl);
        double acc = 0;
        int n = 0;
        for (size_t i = 0; i < e.size(); i++)
            if (res.f[i] >= a && res.f[i] <= b) acc += e[i], n++;
        return n ? acc / n : 0.0;
    };
    if (s.allowShelves && s.maxFilters >= 2) {
        double lo = meanErr(s.fLow, s.fLow * 2), hi = meanErr(s.fHigh / 2, s.fHigh);
        if (std::fabs(lo) > s.flatnessDb) fl.push_back({FilterType::LS, true, s.fLow * 2, -lo, 0.707});
        if (std::fabs(hi) > s.flatnessDb) fl.push_back({FilterType::HS, true, s.fHigh / 2, -hi, 0.707});
        for (auto& x : fl) x.gainDb = std::min(std::max(x.gainDb, -s.maxCutDb), s.maxBoostDb);
        levenbergMarquardt(pr, fl, allIdx(fl), 40);
    }

    std::vector<size_t> rejected;  // grid points where a filter did not help
    while (int(fl.size()) < s.maxFilters) {
        auto e = errorCurve(pr, fl);
        // Largest deviation; dips count half as much and only when boost is allowed.
        size_t best = e.size();
        double bestScore = 0;
        for (size_t i = 0; i < e.size(); i++) {
            if (std::find(rejected.begin(), rejected.end(), i) != rejected.end()) continue;
            double sc = e[i] > 0 ? e[i] : (s.maxBoostDb > 0 && s.maxOverallBoostDb > 0 ? -kDipWeight * e[i] : 0.0);
            if (sc > bestScore) {
                bestScore = sc;
                best = i;
            }
        }
        if (best == e.size() || std::fabs(e[best]) <= s.flatnessDb) break;
        double peak = e[best];
        size_t a = best, b = best;
        while (a > 0 && e[a - 1] * peak > 0 && std::fabs(e[a - 1]) > std::fabs(peak) * 0.5) a--;
        while (b + 1 < e.size() && e[b + 1] * peak > 0 && std::fabs(e[b + 1]) > std::fabs(peak) * 0.5) b++;
        double fl0 = res.f[a] / std::pow(2.0, 1.0 / (2.0 * s.ppo)), fh0 = res.f[b] * std::pow(2.0, 1.0 / (2.0 * s.ppo));
        double N = std::max(std::log2(fh0 / fl0), 0.02);
        double q = std::sqrt(std::pow(2.0, N)) / (std::pow(2.0, N) - 1.0);
        FilterSpec nf{FilterType::PK, true, res.f[best], std::min(std::max(-peak, -s.maxCutDb), s.maxBoostDb),
                      std::min(std::max(q, s.qMin), s.qMax)};
        double before = rmsError(pr, fl);
        auto trial = fl;
        trial.push_back(nf);
        levenbergMarquardt(pr, trial, {trial.size() - 1}, 30);
        levenbergMarquardt(pr, trial, allIdx(trial), 30);
        double after = rmsError(pr, trial);
        if (after < before * 0.995) {
            fl = std::move(trial);
            rejected.clear();
        } else {
            rejected.push_back(best);
            if (rejected.size() > 8) break;
        }
    }
    levenbergMarquardt(pr, fl, allIdx(fl), 100);
    // Drop filters that ended up doing nothing.
    fl.erase(std::remove_if(fl.begin(), fl.end(), [](const FilterSpec& x) { return std::fabs(x.gainDb) < 0.1; }),
             fl.end());
    std::sort(fl.begin(), fl.end(), [](const FilterSpec& x, const FilterSpec& y) { return x.fc < y.fc; });
    res.filters = fl;
    res.rmsErrorAfter = rmsError(pr, fl);
    auto e = errorCurve(pr, fl);
    res.correctedDb.resize(e.size());
    for (size_t i = 0; i < e.size(); i++) res.correctedDb[i] = e[i] + res.targetDb[i];
    return res;
}

AutoEqResult autoEq(const Measurement& m, const TargetSettings& t, const AutoEqSettings& s) {
    FrOptions o;
    o.smoothing = s.smoothing;
    o.f1 = s.fLow;
    o.f2 = s.fHigh;
    o.ppo = s.ppo;
    auto r = frequencyResponse(m, o);
    return autoEq(r.f, r.db, t, s);
}

}  // namespace eqm
