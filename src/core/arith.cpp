#include "arith.hpp"

#include <algorithm>
#include <cmath>

#include "analysis.hpp"
#include "signal.hpp"
#include "textutil.hpp"

namespace eqm {

const char* arithOpName(ArithOp op) {
    switch (op) {
        case ArithOp::Add: return "A + B";
        case ArithOp::Subtract: return "A - B";
        case ArithOp::Multiply: return "A * B";
        case ArithOp::Divide: return "A / B";
        case ArithOp::MagDivide: return "|A| / |B|";
        case ArithOp::Invert: return "1 / A";
        case ArithOp::Merge: return "Merge B to A";
    }
    return "?";
}

bool arithOpFromName(const std::string& s, ArithOp& op) {
    static const std::pair<const char*, ArithOp> map[] = {
        {"add", ArithOp::Add},          {"sub", ArithOp::Subtract}, {"mul", ArithOp::Multiply},
        {"div", ArithOp::Divide},       {"magdiv", ArithOp::MagDivide}, {"inv", ArithOp::Invert},
        {"merge", ArithOp::Merge}};
    for (const auto& p : map)
        if (s == p.first) {
            op = p.second;
            return true;
        }
    return false;
}

namespace {

// Spectrum with the level offset multiplied in.
Spectrum baked(const Measurement& m, size_t minN) {
    Spectrum s = computeSpectrum(m, m.window, minN);
    double g = dbToLin(s.levelOffsetDb);
    for (auto& h : s.H) h *= g;
    for (auto& h : s.Ht) h *= g;
    s.levelOffsetDb = 0;
    return s;
}

// Measurement holding an already windowed spectrum: the IR is rebuilt with t0 a quarter in and the
// window covers everything (rectangular), so it is not windowed again.
Measurement fromSpectrum(const Spectrum& s, const std::string& name) {
    Measurement m;
    m.name = name;
    m.date = nowIso();
    m.sampleRate = s.fs;
    auto h = impulseOf(s);
    size_t n = h.size();
    size_t t0 = n / 4;
    m.ir.resize(n);
    for (size_t i = 0; i < n; i++) m.ir[i] = float(h[(i + n - t0) % n]);
    m.t0 = t0;
    m.levelOffsetDb = 0;
    m.window.leftShape = m.window.rightShape = WindowShape::Rectangular;
    m.window.leftMs = double(t0) * 1000.0 / s.fs;
    m.window.rightMs = double(n - t0 - 1) * 1000.0 / s.fs;
    m.window.refMs = 0;
    return m;
}

size_t commonSize(const Measurement& a, const Measurement& b) {
    return std::max(computeSpectrum(a).n, computeSpectrum(b).n);
}

}  // namespace

bool arithmetic(const Measurement& a, const Measurement& b, ArithOp op, Measurement& out, std::string& err,
                double mergeHz) {
    if (op != ArithOp::Invert && a.sampleRate != b.sampleRate) {
        err = "both measurements need the same sample rate";
        return false;
    }
    size_t n = op == ArithOp::Invert ? computeSpectrum(a).n : commonSize(a, b);
    Spectrum A = baked(a, n);
    Spectrum B = op == ArithOp::Invert ? Spectrum{} : baked(b, n);
    Spectrum R = A;
    double maxB = 0;
    for (const auto& h : B.H) maxB = std::max(maxB, std::abs(h));
    double maxA = 0;
    for (const auto& h : A.H) maxA = std::max(maxA, std::abs(h));
    const double floorB = maxB * 1e-5, floorA = maxA * 1e-5;
    double df = A.df();
    for (size_t k = 0; k < R.H.size(); k++) {
        cplx x = A.H[k], y = op == ArithOp::Invert ? cplx(0) : B.H[k];
        switch (op) {
            case ArithOp::Add: R.H[k] = x + y; break;
            case ArithOp::Subtract: R.H[k] = x - y; break;
            case ArithOp::Multiply: R.H[k] = x * y; break;
            case ArithOp::Divide: R.H[k] = std::abs(y) > floorB ? x / y : x / std::polar(floorB, std::arg(y)); break;
            case ArithOp::MagDivide: R.H[k] = std::abs(x) / std::max(std::abs(y), floorB); break;
            case ArithOp::Invert: R.H[k] = std::abs(x) > floorA ? 1.0 / x : 1.0 / std::polar(floorA, std::arg(x)); break;
            case ArithOp::Merge: {
                // Complementary crossfade over half an octave around mergeHz.
                double f = double(k) * df;
                double t = f <= 0 ? 0 : std::log2(f / mergeHz) / 0.5 + 0.5;
                t = std::min(std::max(t, 0.0), 1.0);
                double w = 0.5 - 0.5 * std::cos(M_PI * t);
                R.H[k] = y * (1 - w) + x * w;
                break;
            }
        }
    }
    std::string name;
    switch (op) {
        case ArithOp::Add: name = a.name + " + " + b.name; break;
        case ArithOp::Subtract: name = a.name + " - " + b.name; break;
        case ArithOp::Multiply: name = a.name + " * " + b.name; break;
        case ArithOp::Divide: name = a.name + " / " + b.name; break;
        case ArithOp::MagDivide: name = "|" + a.name + "| / |" + b.name + "|"; break;
        case ArithOp::Invert: name = "1 / " + a.name; break;
        case ArithOp::Merge: name = a.name + " merged with " + b.name; break;
    }
    out = fromSpectrum(R, name);
    out.notes = std::string("Result of ") + arithOpName(op);
    return true;
}

bool average(const std::vector<const Measurement*>& in, AverageMode mode, Measurement& out, std::string& err) {
    if (in.size() < 2) {
        err = "select at least two measurements";
        return false;
    }
    for (auto* m : in)
        if (m->sampleRate != in[0]->sampleRate) {
            err = "all measurements need the same sample rate";
            return false;
        }
    size_t n = 0;
    for (auto* m : in) n = std::max(n, computeSpectrum(*m).n);
    Spectrum R;
    std::vector<double> pw;
    std::vector<double> ldb;
    for (size_t i = 0; i < in.size(); i++) {
        Spectrum s = baked(*in[i], n);
        if (i == 0) {
            R = s;
            for (auto& h : R.H) h = 0;
            pw.assign(s.H.size(), 0.0);
            ldb.assign(s.H.size(), 0.0);
        }
        for (size_t k = 0; k < s.H.size(); k++) {
            R.H[k] += s.H[k];
            pw[k] += std::norm(s.H[k]);
            ldb[k] += std::log(std::max(std::abs(s.H[k]), 1e-30));
        }
    }
    double inv = 1.0 / double(in.size());
    for (size_t k = 0; k < R.H.size(); k++) {
        cplx v = R.H[k] * inv;
        double ph = std::arg(v);
        switch (mode) {
            case AverageMode::Vector: R.H[k] = v; break;
            case AverageMode::Rms: R.H[k] = std::polar(std::sqrt(pw[k] * inv), ph); break;
            case AverageMode::Db: R.H[k] = std::polar(std::exp(ldb[k] * inv), ph); break;
        }
    }
    const char* mn = mode == AverageMode::Vector ? "Vector average" : mode == AverageMode::Rms ? "RMS average" : "dB average";
    out = fromSpectrum(R, std::string(mn) + " of " + std::to_string(in.size()));
    if (mode != AverageMode::Vector)
        out.notes = "Magnitude average; the phase is the vector average phase.";
    return true;
}

bool alignedSum(const Measurement& a, const Measurement& b, double delayBms, bool invertB, double gainBdb,
                Measurement& out, std::string& err) {
    if (a.sampleRate != b.sampleRate) {
        err = "both measurements need the same sample rate";
        return false;
    }
    size_t n = commonSize(a, b);
    Spectrum A = baked(a, n), B = baked(b, n);
    double g = dbToLin(gainBdb) * (invertB ? -1.0 : 1.0);
    double df = A.df();
    for (size_t k = 0; k < A.H.size(); k++) {
        double f = double(k) * df;
        A.H[k] += B.H[k] * g * std::polar(1.0, -2.0 * M_PI * f * delayBms / 1000.0);
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, " (%+.3f ms%s)", delayBms, invertB ? ", inv" : "");
    out = fromSpectrum(A, a.name + " + " + b.name + buf);
    return true;
}

double autoAlignDelayMs(const Measurement& a, const Measurement& b, double f1, double f2, double maxDelayMs,
                        bool allowInvert, bool& invert) {
    invert = false;
    if (a.sampleRate != b.sampleRate) return 0;
    size_t n = commonSize(a, b);
    Spectrum A = baked(a, n), B = baked(b, n);
    SpectrumSmoother sa(A), sb(B);
    auto grid = logGrid(std::max(f1, A.df()), std::min(f2, A.fs / 2), 48);
    std::vector<cplx> ga(grid.size()), gb(grid.size());
    for (size_t i = 0; i < grid.size(); i++) {
        double fa, fb;
        smoothingBand({SmoothingType::Fraction, 1.0 / 48.0}, grid[i], 48, fa, fb);
        ga[i] = sa.mean(fa, fb);
        gb[i] = sb.mean(fa, fb);
    }
    double best = -1, bestD = 0;
    double step = std::max(0.005, 1000.0 / A.fs / 4.0);
    for (double d = -maxDelayMs; d <= maxDelayMs; d += step)
        for (int inv = 0; inv <= (allowInvert ? 1 : 0); inv++) {
            double s = 0;
            double sg = inv ? -1.0 : 1.0;
            for (size_t i = 0; i < grid.size(); i++)
                s += std::norm(ga[i] + gb[i] * sg * std::polar(1.0, -2.0 * M_PI * grid[i] * d / 1000.0));
            if (s > best) {
                best = s;
                bestD = d;
                invert = inv != 0;
            }
        }
    return bestD;
}

bool minimumPhaseVersion(const Measurement& m, Measurement& out, std::string& err) {
    Spectrum s = baked(m, 0);
    if (s.H.empty()) {
        err = "measurement has no data";
        return false;
    }
    out = fromSpectrum(minimumPhaseSpectrum(s), m.name + " min phase");
    return true;
}

void invertPolarity(Measurement& m) {
    for (auto& v : m.ir) v = -v;
    for (auto& p : m.frPhase) p = wrapDeg(p + 180.0);
}

void shiftTimeZero(Measurement& m, double ms) {
    if (!m.hasIr()) return;
    long d = std::lround(ms * m.sampleRate / 1000.0);
    long t = std::min(std::max(long(m.t0) + d, 0L), long(m.ir.size()) - 1);
    // Keep the window on the same samples.
    m.window.refMs -= double(t - long(m.t0)) * 1000.0 / m.sampleRate;
    m.t0 = size_t(t);
}

}  // namespace eqm
