#include "distortion.hpp"

#include <algorithm>
#include <cmath>

#include "signal.hpp"

namespace eqm {

DistortionResult harmonicDistortion(const Measurement& m, int maxOrder, Smoothing smoothing, double f1, double f2,
                                    int ppo) {
    DistortionResult r;
    if (!m.hasIr() || !m.hasSweep || maxOrder < 2) return r;
    const double fs = m.sampleRate;
    f1 = std::max(f1, m.sweep.fStart);
    f2 = std::min({f2, m.sweep.fEnd, fs * 0.5});
    if (f2 <= f1) return r;
    r.maxOrder = maxOrder;
    r.f = logGrid(f1, f2, ppo);
    const size_t n = r.f.size();

    Spectrum lin = computeSpectrum(m, m.window);
    SpectrumSmoother sl(lin);
    r.fundamentalDb.resize(n);
    std::vector<double> fundMag(n), sumSq(n, 0.0);
    for (size_t i = 0; i < n; i++) {
        double fa, fb;
        smoothingBand(smoothing, r.f[i], ppo, fa, fb);
        fundMag[i] = std::sqrt(sl.power(fa, fb));
        r.fundamentalDb[i] = linToDb(fundMag[i], -400) + m.levelOffsetDb;
    }

    const double peakMs = m.window.refMs;
    // Harmonics are only valid where the sweep had full level (below its fade-out) and below 20 kHz.
    const double fMaxHarmonic = std::min(20000.0, 0.85 * std::min(m.sweep.fEnd, fs * 0.5));
    r.harmonicDb.assign(size_t(maxOrder - 1), std::vector<double>(n, std::nan("")));
    std::vector<int> orders;
    for (int k = 2; k <= maxOrder; k++) orders.push_back(k);
    parallelFor(orders.size(), [&](size_t oi) {
        int k = orders[oi];
        double lead = harmonicLead(m.sweep, k);
        double gapRight = lead - (k > 2 ? harmonicLead(m.sweep, k - 1) : 0.0);
        double gapLeft = harmonicLead(m.sweep, k + 1) - lead;
        IrWindow w;
        w.leftShape = WindowShape::Hann;
        w.rightShape = WindowShape::Hann;
        w.leftMs = std::min(10.0, 0.1 * gapLeft * 1000.0);
        w.rightMs = std::min(m.window.rightMs, 0.9 * gapRight * 1000.0);
        w.refMs = peakMs - lead * 1000.0;
        if (double(m.t0) + w.refMs * fs / 1000.0 - w.leftMs * fs / 1000.0 < 0) return;  // not recorded
        Spectrum hs = computeSpectrum(m, w, lin.n);
        SpectrumSmoother sh(hs);
        auto& out = r.harmonicDb[size_t(k - 2)];
        for (size_t i = 0; i < n; i++) {
            double fk = r.f[i] * k;
            if (fk > fMaxHarmonic) break;
            double fa, fb;
            smoothingBand(smoothing, fk, ppo, fa, fb);
            out[i] = linToDb(std::sqrt(sh.power(fa, fb)), -400) + m.levelOffsetDb;
        }
    });
    r.thdPct.resize(n);
    for (size_t i = 0; i < n; i++) {
        double s = 0;
        for (const auto& h : r.harmonicDb)
            if (!std::isnan(h[i])) s += std::pow(10.0, (h[i] - m.levelOffsetDb) / 10.0);
        r.thdPct[i] = fundMag[i] > 0 ? 100.0 * std::sqrt(s) / fundMag[i] : 0.0;
    }
    return r;
}

}  // namespace eqm
