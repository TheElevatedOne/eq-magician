#include "decay.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "analysis.hpp"
#include "filters.hpp"

namespace eqm {

std::vector<double> bandCentres(bool third, double fMin, double fMax) {
    std::vector<double> out;
    int step = third ? 1 : 3;
    for (int k = -21; k <= 13; k += step) {
        double f = 1000.0 * std::pow(10.0, k / 10.0);
        if (f >= fMin / 1.06 && f <= fMax * 1.06) out.push_back(f);
    }
    return out;
}

std::string nominalBandName(double fc) {
    static const double nominal[] = {10,  12.5, 16,  20,   25,   31.5, 40,   50,   63,   80,    100,   125,   160,
                                     200, 250,  315, 400,  500,  630,  800,  1000, 1250, 1600,  2000,  2500,  3150,
                                     4000, 5000, 6300, 8000, 10000, 12500, 16000, 20000};
    double best = nominal[0];
    for (double n : nominal)
        if (std::fabs(std::log(n / fc)) < std::fabs(std::log(best / fc))) best = n;
    char b[16];
    if (best >= 1000)
        std::snprintf(b, sizeof b, "%gk", best / 1000);
    else
        std::snprintf(b, sizeof b, "%g", best);
    return b;
}

namespace {

struct Line {
    double slope = 0, intercept = 0, r2 = 0;
    bool ok = false;
};

// Least squares fit of y over x for indices [a, b).
Line fit(const std::vector<double>& x, const std::vector<double>& y, size_t a, size_t b) {
    Line l;
    if (b <= a + 2 || b > y.size()) return l;
    double n = double(b - a), sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0;
    for (size_t i = a; i < b; i++) {
        sx += x[i];
        sy += y[i];
        sxx += x[i] * x[i];
        sxy += x[i] * y[i];
        syy += y[i] * y[i];
    }
    double d = n * sxx - sx * sx;
    if (std::fabs(d) < 1e-30) return l;
    l.slope = (n * sxy - sx * sy) / d;
    l.intercept = (sy - l.slope * sx) / n;
    double vy = n * syy - sy * sy;
    l.r2 = vy > 0 ? (n * sxy - sx * sy) * (n * sxy - sx * sy) / (d * vy) : 0;
    l.ok = true;
    return l;
}

// Reverberation time from the Schroeder curve fitted between two levels (dB, negative).
double rtFrom(const std::vector<double>& t, const std::vector<double>& sdb, double hi, double lo, double* r2 = nullptr) {
    size_t a = 0;
    while (a < sdb.size() && sdb[a] > hi) a++;
    size_t b = a;
    while (b < sdb.size() && sdb[b] > lo) b++;
    if (b >= sdb.size()) return 0;  // never reached the lower level
    Line l = fit(t, sdb, a, b + 1);
    if (!l.ok || l.slope >= 0) return 0;
    if (r2) *r2 = l.r2;
    return -60.0 / l.slope;
}

}  // namespace

DecayBand analyseDecay(const std::vector<double>& h, size_t t0, double fs) {
    DecayBand d;
    if (h.size() < size_t(fs * 0.05)) return d;
    // Onset: first sample within 20 dB of the energy peak (ISO 3382 start of the impulse response).
    std::vector<double> e(h.size());
    for (size_t i = 0; i < h.size(); i++) e[i] = h[i] * h[i];
    size_t from = t0 > size_t(fs * 0.005) ? t0 - size_t(fs * 0.005) : 0;
    size_t pk = size_t(std::max_element(e.begin() + long(from), e.end()) - e.begin());
    size_t start = pk;
    while (start > from && e[start - 1] >= e[pk] * 0.01) start--;
    const size_t len = h.size() - start;

    // Energy in 10 ms blocks (for the Lundeby iteration).
    size_t blk = std::max<size_t>(1, size_t(fs * 0.01));
    std::vector<double> bt, bdb;
    for (size_t i = start; i + blk <= h.size(); i += blk) {
        double s = 0;
        for (size_t j = i; j < i + blk; j++) s += e[j];
        bt.push_back(double(i - start + blk / 2) / fs);
        bdb.push_back(10.0 * std::log10(s / double(blk) + 1e-300));
    }
    if (bdb.size() < 4) return d;
    double peakDb = *std::max_element(bdb.begin(), bdb.end());

    auto meanDb = [&](size_t a) {
        double s = 0;
        size_t n = 0;
        for (size_t i = std::max(a, start); i < h.size(); i++, n++) s += e[i];
        return n ? 10.0 * std::log10(s / double(n) + 1e-300) : -300.0;
    };
    double noise = meanDb(h.size() - len / 10);
    double cross = bt.back();
    Line line;
    for (int it = 0; it < 6; it++) {
        size_t pkb = size_t(std::max_element(bdb.begin(), bdb.end()) - bdb.begin());
        size_t endb = pkb;
        while (endb < bdb.size() && bdb[endb] > noise + 10.0) endb++;
        if (endb < pkb + 3) endb = std::min(bdb.size(), pkb + 3);
        Line l = fit(bt, bdb, pkb, endb);
        if (!l.ok || l.slope >= 0) break;
        line = l;
        double c = (noise - l.intercept) / l.slope;
        cross = std::min(std::max(c, bt[pkb]), double(len) / fs);
        // Re-estimate the noise from 10 dB of decay past the cross point onwards.
        double tn = cross + 10.0 / -l.slope;
        size_t ni = start + size_t(tn * fs);
        if (ni + len / 10 > h.size()) ni = h.size() - len / 10;
        double nn = meanDb(ni);
        if (std::fabs(nn - noise) < 0.1) {
            noise = nn;
            break;
        }
        noise = nn;
    }
    d.noiseDb = noise - peakDb;
    d.crossMs = cross * 1000.0;

    // Schroeder integration up to the cross point plus the compensation for the truncated tail.
    size_t end = std::min(h.size(), start + size_t(cross * fs));
    if (end <= start + 2) return d;
    double tail = 0;
    if (line.ok && line.slope < 0) {
        double eCross = std::pow(10.0, (line.slope * cross + line.intercept) / 10.0);
        tail = eCross * (10.0 / (-line.slope * std::log(10.0))) * fs;
    }
    std::vector<double> sch(end - start);
    double acc = tail;
    for (size_t i = end; i-- > start;) {
        acc += e[i];
        sch[i - start] = acc;
    }
    double total = sch[0];
    std::vector<double> st(sch.size()), sdb(sch.size());
    for (size_t i = 0; i < sch.size(); i++) {
        st[i] = double(i) / fs;
        sdb[i] = 10.0 * std::log10(sch[i] / total + 1e-300);
    }
    d.edt = rtFrom(st, sdb, -0.0001, -10.0);
    d.t20 = rtFrom(st, sdb, -5.0, -25.0);
    d.t30 = rtFrom(st, sdb, -5.0, -35.0, &d.r2T30);
    double range = std::min(-15.0, std::max(-45.0, d.noiseDb + 10.0));
    d.topt = rtFrom(st, sdb, -5.0, range);

    // Energy ratios.
    auto energy = [&](size_t a, size_t b) {
        double s = 0;
        for (size_t i = a; i < std::min(b, end); i++) s += e[i];
        return s;
    };
    size_t i50 = start + size_t(0.05 * fs), i80 = start + size_t(0.08 * fs);
    double eAll = energy(start, end), e50 = energy(start, i50), e80 = energy(start, i80);
    if (eAll > e50 && e50 > 0) d.c50 = 10.0 * std::log10(e50 / (eAll - e50));
    if (eAll > e80 && e80 > 0) d.c80 = 10.0 * std::log10(e80 / (eAll - e80));
    if (eAll > 0) d.d50 = e50 / eAll;
    double ts = 0;
    for (size_t i = start; i < end; i++) ts += e[i] * double(i - start);
    if (eAll > 0) d.tsMs = ts / eAll / fs * 1000.0;

    // Plot curves, 1 ms resolution.
    size_t step = std::max<size_t>(1, size_t(fs / 1000.0));
    d.dtMs = double(step) * 1000.0 / fs;
    double ePeak = std::pow(10.0, peakDb / 10.0);
    for (size_t i = start; i + step <= h.size(); i += step) {
        double s = 0;
        for (size_t j = i; j < i + step; j++) s += e[j];
        d.energyDb.push_back(10.0 * std::log10(s / double(step) / ePeak + 1e-300));
        size_t k = i - start;
        d.schroederDb.push_back(k < sdb.size() ? sdb[k] : std::nan(""));
    }
    return d;
}

std::vector<DecayBand> decayAnalysis(const Measurement& m, const DecaySettings& s) {
    std::vector<DecayBand> out;
    if (!m.hasIr()) return out;
    const double fs = m.sampleRate;
    // From just before t0 (skipping the harmonic distortion responses) to the end.
    size_t pre = std::min(m.t0, size_t(fs * 0.02));
    size_t a = m.t0 - pre;
    size_t peak = m.peakIndex();
    if (peak < a) peak = m.t0;
    std::vector<double> h(m.ir.begin() + long(a), m.ir.end());
    size_t t0 = peak - a;

    std::vector<double> centres = bandCentres(s.thirdOctave, s.fMin, std::min(s.fMax, fs * 0.4));
    if (s.broadband) centres.insert(centres.begin(), 0.0);
    out.resize(centres.size());
    parallelFor(centres.size(), [&](size_t i) {
        std::vector<double> x = h;
        if (centres[i] > 0) {
            BiquadCascade f = bandFilter(centres[i], s.thirdOctave ? 1.0 / 3.0 : 1.0, fs);
            f.process(x.data(), x.size());
        }
        out[i] = analyseDecay(x, t0, fs);
        out[i].fc = centres[i];
    });
    return out;
}

}  // namespace eqm
