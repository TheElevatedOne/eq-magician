#include "analysis.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "signal.hpp"

namespace eqm {

std::string smoothingName(const Smoothing& s) {
    switch (s.type) {
        case SmoothingType::None: return "none";
        case SmoothingType::Psychoacoustic: return "psy";
        case SmoothingType::ERB: return "erb";
        case SmoothingType::Variable: return "var";
        case SmoothingType::Fraction: {
            int d = int(std::lround(1.0 / s.octaves));
            return "1/" + std::to_string(d);
        }
    }
    return "none";
}

bool parseSmoothing(const std::string& str, Smoothing& out) {
    if (str == "none" || str.empty()) return out = {SmoothingType::None, 0}, true;
    if (str == "psy") return out = {SmoothingType::Psychoacoustic, 0}, true;
    if (str == "erb") return out = {SmoothingType::ERB, 0}, true;
    if (str == "var") return out = {SmoothingType::Variable, 0}, true;
    if (str.rfind("1/", 0) == 0) {
        int d = std::atoi(str.c_str() + 2);
        if (d <= 0 || d > 96) return false;
        out = {SmoothingType::Fraction, 1.0 / d};
        return true;
    }
    return false;
}

const std::vector<std::string>& smoothingChoices() {
    static const std::vector<std::string> c = {"none", "1/48", "1/24", "1/12", "1/6", "1/3",
                                               "1/2",  "1/1",  "psy",  "var",  "erb"};
    return c;
}

std::vector<double> logGrid(double f1, double f2, int ppo) {
    std::vector<double> g;
    if (f1 <= 0 || f2 <= f1 || ppo <= 0) return g;
    double step = std::pow(2.0, 1.0 / ppo);
    size_t n = size_t(std::floor(std::log2(f2 / f1) * ppo)) + 1;
    g.reserve(n);
    double f = f1;
    for (size_t i = 0; i < n; i++, f *= step) g.push_back(f);
    return g;
}

namespace {

// Unwrapped-phase interpolation helper for imported responses.
double interpLin(const std::vector<double>& x, const std::vector<double>& y, double v, bool logX) {
    if (x.empty()) return 0;
    if (v <= x.front()) return y.front();
    if (v >= x.back()) return y.back();
    size_t i = size_t(std::upper_bound(x.begin(), x.end(), v) - x.begin());
    double x0 = x[i - 1], x1 = x[i];
    double t = logX ? (std::log(v) - std::log(x0)) / (std::log(x1) - std::log(x0)) : (v - x0) / (x1 - x0);
    return y[i - 1] + t * (y[i] - y[i - 1]);
}

size_t minSpectrumSize(double fs) { return nextPow2(size_t(fs)); }

Spectrum frSpectrum(const Measurement& m, size_t minN) {
    Spectrum s;
    s.fs = m.sampleRate;
    s.n = std::max(minN, minSpectrumSize(s.fs));
    size_t nb = s.n / 2 + 1;
    s.H.resize(nb);
    s.Ht.resize(nb);
    if (m.frFreq.empty()) return s;
    std::vector<double> ph = m.frHasPhase ? unwrapDeg(m.frPhase) : std::vector<double>(m.frFreq.size(), 0.0);
    std::vector<double> phase(nb);
    double df = s.df();
    for (size_t k = 0; k < nb; k++) {
        double f = std::max(double(k) * df, m.frFreq.front());
        double db = interpLin(m.frFreq, m.frDb, f, true);
        phase[k] = interpLin(m.frFreq, ph, f, false) * M_PI / 180.0;
        s.H[k] = std::polar(dbToLin(db), phase[k]);
    }
    for (size_t k = 0; k < nb; k++) {
        size_t a = k ? k - 1 : 0, b = std::min(nb - 1, k + 1);
        double gd = b > a ? -(phase[b] - phase[a]) / (2.0 * M_PI * df * double(b - a)) : 0.0;
        s.Ht[k] = s.H[k] * gd;
    }
    return s;
}

void applyCalibration(const Measurement& m, Spectrum& s) {
    if (m.micCal.empty() && m.cardCal.empty()) return;
    double df = s.df();
    for (size_t k = 0; k < s.H.size(); k++) {
        double f = std::max(double(k) * df, 1.0);
        double db = 0, ph = 0;
        if (!m.micCal.empty()) {
            db += m.micCal.dbAt(f);
            ph += m.micCal.phaseAt(f);
        }
        if (!m.cardCal.empty()) {
            db += m.cardCal.dbAt(f);
            ph += m.cardCal.phaseAt(f);
        }
        cplx c = std::polar(dbToLin(-db), -ph * M_PI / 180.0);
        s.H[k] *= c;
        s.Ht[k] *= c;
    }
}

// Multiply the spectrum by the response of the EQ filters (group delay included).
void applyEq(const std::vector<FilterSpec>& eq, double eqFs, Spectrum& s) {
    bool any = false;
    for (const auto& f : eq) any = any || f.enabled;
    if (!any) return;
    std::vector<Biquad> bq;
    for (const auto& f : eq)
        if (f.enabled) bq.push_back(designBiquad(f, eqFs));
    double df = s.df();
    for (size_t k = 0; k < s.H.size(); k++) {
        double f = double(k) * df;
        if (f >= eqFs * 0.5) f = eqFs * 0.4999;
        cplx e = cascadeResponse(bq, f, eqFs);
        double d = std::max(f * 1e-4, 1e-3);
        double gd = -(std::arg(cascadeResponse(bq, f + d, eqFs) / cascadeResponse(bq, std::max(0.0, f - d), eqFs))) /
                    (2.0 * M_PI * (f + d - std::max(0.0, f - d)));
        cplx h = s.H[k];
        s.H[k] = h * e;
        s.Ht[k] = s.Ht[k] * e + h * e * gd;
    }
}

}  // namespace

Spectrum computeSpectrum(const Measurement& m, const IrWindow& w, size_t minN) {
    if (!m.hasIr()) return frSpectrum(m, minN);
    Spectrum s;
    s.fs = m.sampleRate;
    s.levelOffsetDb = m.levelOffsetDb;
    const long size = long(m.ir.size());
    long ref = long(m.t0) + std::lround(w.refMs * s.fs / 1000.0);
    ref = std::min(std::max(ref, 0L), size - 1);
    long L = std::min(std::lround(w.leftMs * s.fs / 1000.0), ref);
    long R = std::min(std::lround(w.rightMs * s.fs / 1000.0), size - 1 - ref);
    L = std::max(L, 0L);
    R = std::max(R, 0L);
    // Callers that pass minN pick the resolution themselves (waterfall, spectrogram).
    s.n = std::max({nextPow2(size_t(L + R + 1)), minN, minN ? size_t(0) : minSpectrumSize(s.fs)});
    std::vector<double> x(s.n, 0.0), xt(s.n, 0.0);
    const long n = long(s.n);
    for (long i = -L; i <= R; i++) {
        double g = i < 0 ? windowTaper(w.leftShape, double(L + i), double(L))
                         : windowTaper(w.rightShape, double(R - i), double(R));
        double v = double(m.ir[size_t(ref + i)]) * g;
        long pos = ref - long(m.t0) + i;  // time relative to t0 in samples
        long idx = ((pos % n) + n) % n;
        x[size_t(idx)] = v;
        xt[size_t(idx)] = v * double(pos) / s.fs;
    }
    s.H = rfft(x, s.n);
    s.Ht = rfft(xt, s.n);
    applyCalibration(m, s);
    return s;
}

Spectrum spectrumOf(const std::vector<double>& x, size_t t0, double fs, size_t minN) {
    Spectrum s;
    s.fs = fs;
    s.n = std::max({nextPow2(x.size()), minN, minSpectrumSize(fs)});
    std::vector<double> a(s.n, 0.0), at(s.n, 0.0);
    long n = long(s.n);
    for (size_t i = 0; i < x.size(); i++) {
        long pos = long(i) - long(t0);
        long idx = ((pos % n) + n) % n;
        a[size_t(idx)] = x[i];
        at[size_t(idx)] = x[i] * double(pos) / fs;
    }
    s.H = rfft(a, s.n);
    s.Ht = rfft(at, s.n);
    return s;
}

std::vector<double> impulseOf(const Spectrum& s) { return irfft(s.H, s.n); }

SpectrumSmoother::SpectrumSmoother(const Spectrum& s) : df_(s.df()) {
    size_t nb = s.H.size();
    p_.resize(nb);
    q_.resize(nb);
    g_.resize(nb);
    c_.resize(nb);
    for (size_t k = 0; k < nb; k++) {
        double a = std::norm(s.H[k]);
        p_[k] = a;
        q_[k] = a * std::sqrt(a);
        g_[k] = k < s.Ht.size() ? std::real(s.Ht[k] * std::conj(s.H[k])) : 0.0;
        c_[k] = s.H[k];
    }
    auto prefix = [](const auto& v, auto& pre) {
        pre.assign(v.size() + 1, {});
        for (size_t i = 0; i < v.size(); i++) pre[i + 1] = pre[i] + v[i];
    };
    prefix(p_, pPre_);
    prefix(q_, qPre_);
    prefix(g_, gPre_);
    prefix(c_, cPre_);
}

template <class T>
T SpectrumSmoother::avg(const std::vector<T>& pre, const std::vector<T>& val, double fa, double fb) const {
    const double nb = double(val.size());
    if (val.empty()) return T{};
    double xa = std::max(fa / df_, -0.5), xb = std::min(fb / df_, nb - 0.5);
    if (xb - xa < 1.0) {
        double xc = std::min(std::max(0.5 * (xa + xb), 0.0), nb - 1.0);
        size_t j = size_t(xc);
        if (j + 1 >= val.size()) return val.back();
        double t = xc - double(j);
        return val[j] * (1.0 - t) + val[j + 1] * t;
    }
    auto cum = [&](double x) -> T {
        if (x <= -0.5) return T{};
        if (x >= nb - 0.5) return pre.back();
        size_t j = size_t(std::floor(x + 0.5));
        return pre[j] + val[j] * (x - (double(j) - 0.5));
    };
    return (cum(xb) - cum(xa)) / (xb - xa);
}

double SpectrumSmoother::power(double fa, double fb) const { return avg(pPre_, p_, fa, fb); }

double SpectrumSmoother::cubicMean(double fa, double fb) const {
    return std::cbrt(std::max(0.0, avg(qPre_, q_, fa, fb)));
}

cplx SpectrumSmoother::mean(double fa, double fb) const { return avg(cPre_, c_, fa, fb); }

double SpectrumSmoother::groupDelay(double fa, double fb) const {
    double p = power(fa, fb);
    return p > 0 ? avg(gPre_, g_, fa, fb) / p : 0.0;
}

void smoothingBand(const Smoothing& s, double f, int ppo, double& fa, double& fb) {
    double oct = 0;
    switch (s.type) {
        case SmoothingType::None: oct = 1.0 / std::max(1, ppo); break;
        case SmoothingType::Fraction: oct = s.octaves; break;
        case SmoothingType::Psychoacoustic:
            if (f <= 100)
                oct = 1.0 / 3.0;
            else if (f >= 1000)
                oct = 1.0 / 6.0;
            else
                oct = 1.0 / 3.0 + (1.0 / 6.0 - 1.0 / 3.0) * (std::log10(f) - 2.0);
            break;
        case SmoothingType::Variable:
            if (f <= 100)
                oct = 1.0 / 48.0;
            else if (f >= 10000)
                oct = 1.0 / 3.0;
            else
                oct = 1.0 / 48.0 + (1.0 / 3.0 - 1.0 / 48.0) * (std::log10(f) - 2.0) / 2.0;
            break;
        case SmoothingType::ERB: {
            double b = 24.7 * (4.37e-3 * f + 1.0);
            fa = std::max(0.0, f - 0.5 * b);
            fb = f + 0.5 * b;
            return;
        }
    }
    double h = std::pow(2.0, 0.5 * oct);
    fa = f / h;
    fb = f * h;
}

double wrapDeg(double d) {
    d = std::fmod(d + 180.0, 360.0);
    if (d < 0) d += 360.0;
    return d - 180.0;
}

std::vector<double> unwrapDeg(const std::vector<double>& p) {
    std::vector<double> out(p.size());
    double off = 0;
    for (size_t i = 0; i < p.size(); i++) {
        if (i) {
            double d = p[i] + off - out[i - 1];
            while (d > 180) {
                off -= 360;
                d -= 360;
            }
            while (d < -180) {
                off += 360;
                d += 360;
            }
        }
        out[i] = p[i] + off;
    }
    return out;
}

Spectrum minimumPhaseSpectrum(const Spectrum& s) {
    Spectrum r;
    r.fs = s.fs;
    r.n = s.n;
    r.levelOffsetDb = s.levelOffsetDb;
    double mx = 0;
    for (const auto& h : s.H) mx = std::max(mx, std::abs(h));
    double floor = std::max(mx * 1e-8, 1e-300);
    std::vector<cplx> L(s.H.size());
    for (size_t k = 0; k < s.H.size(); k++) L[k] = std::log(std::max(std::abs(s.H[k]), floor));
    auto c = irfft(L, s.n);
    std::vector<double> w(s.n, 0.0);
    w[0] = c[0];
    for (size_t i = 1; i < s.n / 2; i++) w[i] = 2.0 * c[i];
    w[s.n / 2] = c[s.n / 2];
    auto C = rfft(w, s.n);
    r.H.resize(C.size());
    for (size_t k = 0; k < C.size(); k++) r.H[k] = std::exp(C[k]);
    auto h = irfft(r.H, s.n);
    std::vector<double> ht(s.n);
    long n = long(s.n);
    for (long i = 0; i < n; i++) {
        long t = i < n / 2 ? i : i - n;
        ht[size_t(i)] = h[size_t(i)] * double(t) / s.fs;
    }
    r.Ht = rfft(ht, s.n);
    return r;
}

FreqResponse frequencyResponse(const Spectrum& in, const FrOptions& o, const Measurement* eqFrom) {
    const Spectrum* sp = &in;
    Spectrum eqd;
    if (o.applyEq && eqFrom && !eqFrom->eq.empty()) {
        eqd = in;
        applyEq(eqFrom->eq, eqFrom->eqSampleRate, eqd);
        sp = &eqd;
    }
    const Spectrum& s = *sp;
    FreqResponse r;
    int ppo = o.ppo > 0 ? o.ppo : (o.smoothing.type == SmoothingType::None ? 384 : 96);
    double f2 = o.f2 > 0 ? std::min(o.f2, s.fs * 0.5) : s.fs * 0.5;
    r.f = logGrid(std::max(o.f1, s.df()), f2, ppo);
    SpectrumSmoother sm(s);
    const size_t n = r.f.size();
    r.db.resize(n);
    r.phaseDeg.resize(n);
    r.gdMs.resize(n);
    const bool cubic = o.smoothing.type == SmoothingType::Psychoacoustic;
    for (size_t i = 0; i < n; i++) {
        double fa, fb;
        smoothingBand(o.smoothing, r.f[i], ppo, fa, fb);
        double mag = cubic ? sm.cubicMean(fa, fb) : std::sqrt(sm.power(fa, fb));
        r.db[i] = linToDb(mag, -400.0) + s.levelOffsetDb;
        r.phaseDeg[i] = std::arg(sm.mean(fa, fb)) * 180.0 / M_PI;
        r.gdMs[i] = sm.groupDelay(fa, fb) * 1000.0;
    }
    if (o.minPhase) {
        Spectrum mp = minimumPhaseSpectrum(s);
        Spectrum ex = s;
        for (size_t k = 0; k < ex.H.size(); k++) {
            double a = std::abs(mp.H[k]);
            ex.H[k] = a > 0 ? s.H[k] * std::conj(mp.H[k]) / a : 0.0;
        }
        SpectrumSmoother smm(mp), sme(ex);
        r.minPhaseDeg.resize(n);
        r.excessPhaseDeg.resize(n);
        r.excessGdMs.resize(n);
        for (size_t i = 0; i < n; i++) {
            double fa, fb;
            smoothingBand(o.smoothing, r.f[i], ppo, fa, fb);
            r.minPhaseDeg[i] = std::arg(smm.mean(fa, fb)) * 180.0 / M_PI;
            r.excessPhaseDeg[i] = std::arg(sme.mean(fa, fb)) * 180.0 / M_PI;
            r.excessGdMs[i] = r.gdMs[i] - smm.groupDelay(fa, fb) * 1000.0;
        }
    }
    return r;
}

FreqResponse frequencyResponse(const Measurement& m, const FrOptions& o) {
    IrWindow w = m.window;
    if (!o.useWindow && m.hasIr()) {
        w = IrWindow{};
        w.leftShape = w.rightShape = WindowShape::Rectangular;
        w.refMs = 0;
        w.leftMs = double(m.t0) * 1000.0 / m.sampleRate;
        w.rightMs = double(m.ir.size() - m.t0) * 1000.0 / m.sampleRate;
        w.freqDependent = false;
    }
    Spectrum s = computeSpectrum(m, w);
    FreqResponse base = frequencyResponse(s, o, &m);
    if (!w.freqDependent || !m.hasIr() || base.f.empty()) return base;

    // Frequency dependent window: spectra for windows `fdwCycles` periods wide at third-octave
    // centres, blended over log frequency.
    std::vector<double> centres;
    for (double f = std::max(5.0, base.f.front()); f < base.f.back() * 1.26; f *= std::pow(2.0, 1.0 / 3.0))
        centres.push_back(f);
    if (centres.size() < 2) return base;
    std::vector<FreqResponse> bands(centres.size());
    FrOptions bo = o;
    bo.minPhase = false;
    parallelFor(centres.size(), [&](size_t b) {
        IrWindow bw = w;
        double halfMs = 0.5 * w.fdwCycles / centres[b] * 1000.0;
        bw.leftShape = bw.rightShape = WindowShape::Hann;
        bw.leftMs = std::min(w.leftMs, halfMs);
        bw.rightMs = std::min(w.rightMs, halfMs);
        bands[b] = frequencyResponse(computeSpectrum(m, bw, s.n), bo, &m);
    });
    for (size_t i = 0; i < base.f.size(); i++) {
        double f = base.f[i];
        size_t b = size_t(std::upper_bound(centres.begin(), centres.end(), f) - centres.begin());
        size_t b0 = b ? b - 1 : 0, b1 = std::min(b, centres.size() - 1);
        double t = b1 > b0 ? (std::log(f) - std::log(centres[b0])) / (std::log(centres[b1]) - std::log(centres[b0])) : 0.0;
        t = std::min(std::max(t, 0.0), 1.0);
        base.db[i] = bands[b0].db[i] * (1 - t) + bands[b1].db[i] * t;
        cplx p0 = std::polar(1.0, bands[b0].phaseDeg[i] * M_PI / 180.0);
        cplx p1 = std::polar(1.0, bands[b1].phaseDeg[i] * M_PI / 180.0);
        base.phaseDeg[i] = std::arg(p0 * (1 - t) + p1 * t) * 180.0 / M_PI;
    }
    return base;
}

namespace {

struct IrView {
    std::vector<double> ir;
    size_t t0 = 0;
    double fs = 48000;
    double levelOffsetDb = 0;
};

IrView irView(const Measurement& m) {
    IrView v;
    v.fs = m.sampleRate;
    v.levelOffsetDb = m.levelOffsetDb;
    if (m.hasIr()) {
        v.ir.assign(m.ir.begin(), m.ir.end());
        v.t0 = m.t0;
    } else {
        // Imported response: rebuild an impulse response with time zero in the middle.
        auto h = impulseOf(computeSpectrum(m));
        size_t n = h.size();
        v.ir.resize(n);
        for (size_t i = 0; i < n; i++) v.ir[i] = h[(i + n / 2) % n];
        v.t0 = n / 2;
        v.levelOffsetDb = 0;
    }
    return v;
}

}  // namespace

TimeCurve impulseCurve(const Measurement& m, double fromMs, double toMs, ImpulseMode mode) {
    TimeCurve c;
    IrView v = irView(m);
    if (v.ir.empty()) return c;
    long size = long(v.ir.size());
    long i0 = long(v.t0) + std::lround(fromMs * v.fs / 1000.0);
    long i1 = long(v.t0) + std::lround(toMs * v.fs / 1000.0);
    i0 = std::min(std::max(i0, 0L), size - 1);
    i1 = std::min(std::max(i1, i0 + 1), size);
    c.dtMs = 1000.0 / v.fs;
    c.startMs = double(i0 - long(v.t0)) * c.dtMs;
    c.y.resize(size_t(i1 - i0));
    switch (mode) {
        case ImpulseMode::Linear:
            for (long i = i0; i < i1; i++) c.y[size_t(i - i0)] = v.ir[size_t(i)] * 100.0;
            break;
        case ImpulseMode::LogMag:
            for (long i = i0; i < i1; i++) c.y[size_t(i - i0)] = linToDb(v.ir[size_t(i)], -200) + v.levelOffsetDb;
            break;
        case ImpulseMode::Etc: {
            long margin = std::lround(0.02 * v.fs);
            long a = std::max(0L, i0 - margin), b = std::min(size, i1 + margin);
            std::vector<double> seg(v.ir.begin() + a, v.ir.begin() + b);
            auto e = envelope(seg);
            for (long i = i0; i < i1; i++) c.y[size_t(i - i0)] = linToDb(e[size_t(i - a)], -200) + v.levelOffsetDb;
            break;
        }
        case ImpulseMode::Step: {
            long start = std::max(0L, long(v.t0) - std::lround(m.window.leftMs * v.fs / 1000.0));
            double acc = 0;
            for (long i = start; i < i0; i++) acc += v.ir[size_t(i)];
            for (long i = i0; i < i1; i++) {
                if (i >= start) acc += v.ir[size_t(i)];
                c.y[size_t(i - i0)] = acc * 100.0;
            }
            break;
        }
    }
    return c;
}

Waterfall waterfall(const Measurement& m, const WaterfallSettings& s) {
    Waterfall w;
    int slices = std::max(2, s.slices);
    w.timesMs.resize(size_t(slices));
    w.db.resize(size_t(slices));
    FrOptions fo;
    fo.smoothing = s.smoothing;
    fo.f1 = s.f1;
    fo.f2 = s.f2;
    fo.ppo = s.ppo;
    Measurement mm = m;
    if (!mm.hasIr()) {
        IrView v = irView(m);
        mm.ir.assign(v.ir.begin(), v.ir.end());
        mm.t0 = v.t0;
        mm.levelOffsetDb = 0;
    }
    size_t n = nextPow2(size_t((s.windowMs + s.riseMs) * mm.sampleRate / 1000.0) + 1);
    parallelFor(size_t(slices), [&](size_t k) {
        double t = s.timeRangeMs * double(k) / double(slices - 1);
        IrWindow win;
        win.leftShape = WindowShape::Hann;
        win.leftMs = s.riseMs;
        win.rightShape = WindowShape::Tukey25;
        win.rightMs = s.windowMs;
        win.refMs = m.window.refMs + t;
        auto r = frequencyResponse(computeSpectrum(mm, win, n), fo, nullptr);
        w.timesMs[k] = t;
        w.db[k] = std::move(r.db);
        if (k == 0) w.f = r.f;
    });
    if (w.f.empty() && !w.db.empty()) w.f = logGrid(std::max(s.f1, 1.0), std::min(s.f2, mm.sampleRate / 2), s.ppo);
    return w;
}

Spectrogram spectrogram(const Measurement& m, const SpectrogramSettings& s) {
    Spectrogram sg;
    int cols = std::max(2, s.columns);
    Measurement mm = m;
    if (!mm.hasIr()) {
        IrView v = irView(m);
        mm.ir.assign(v.ir.begin(), v.ir.end());
        mm.t0 = v.t0;
        mm.levelOffsetDb = 0;
    }
    sg.f = logGrid(std::max(s.f1, 1.0), std::min(s.f2, mm.sampleRate / 2), s.ppo);
    sg.timesMs.resize(size_t(cols));
    sg.db.assign(size_t(cols) * sg.f.size(), -200.0f);
    FrOptions fo;
    fo.smoothing = {SmoothingType::None, 0};
    fo.f1 = sg.f.empty() ? s.f1 : sg.f.front();
    fo.f2 = sg.f.empty() ? s.f2 : sg.f.back() * 1.0001;
    fo.ppo = s.ppo;
    size_t n = nextPow2(size_t(s.windowMs * mm.sampleRate / 1000.0) * 2);
    std::vector<double> colMax(size_t(cols), -400.0);
    parallelFor(size_t(cols), [&](size_t c) {
        double t = s.startMs + (s.endMs - s.startMs) * double(c) / double(cols - 1);
        sg.timesMs[c] = t;
        IrWindow win;
        win.leftShape = win.rightShape = WindowShape::Hann;
        win.leftMs = win.rightMs = s.windowMs * 0.5;
        win.refMs = t;
        auto r = frequencyResponse(computeSpectrum(mm, win, n), fo, nullptr);
        size_t nf = std::min(r.db.size(), sg.f.size());
        for (size_t k = 0; k < nf; k++) {
            sg.db[c * sg.f.size() + k] = float(r.db[k]);
            colMax[c] = std::max(colMax[c], r.db[k]);
        }
    });
    sg.maxDb = *std::max_element(colMax.begin(), colMax.end());
    return sg;
}

void parallelFor(size_t n, const std::function<void(size_t)>& fn) {
    if (n == 0) return;
    size_t threads = std::min<size_t>(n, std::max(1u, std::thread::hardware_concurrency()));
    if (threads <= 1) {
        for (size_t i = 0; i < n; i++) fn(i);
        return;
    }
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (size_t t = 0; t < threads; t++)
        pool.emplace_back([&] {
            for (size_t i; (i = next.fetch_add(1)) < n;) fn(i);
        });
    for (auto& th : pool) th.join();
}

}  // namespace eqm
