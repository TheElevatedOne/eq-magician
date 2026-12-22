#include "rta.hpp"

#include <algorithm>
#include <cmath>

#include "fft.hpp"

namespace eqm {

const char* fftWindowName(FftWindow w) {
    switch (w) {
        case FftWindow::Rectangular: return "rect";
        case FftWindow::Hann: return "hann";
        case FftWindow::Flattop: return "flattop";
        case FftWindow::BlackmanHarris: return "blackman-harris";
    }
    return "hann";
}

bool fftWindowFromName(const std::string& s, FftWindow& w) {
    for (FftWindow x : {FftWindow::Rectangular, FftWindow::Hann, FftWindow::Flattop, FftWindow::BlackmanHarris})
        if (s == fftWindowName(x)) {
            w = x;
            return true;
        }
    return false;
}

Rta::Rta(double fs, const RtaSettings& s) : fs_(fs) { configure(s); }

void Rta::configure(const RtaSettings& s) {
    s_ = s;
    s_.fftSize = std::max<size_t>(256, nextPow2(s_.fftSize));
    const size_t n = s_.fftSize;
    win_.resize(n);
    for (size_t i = 0; i < n; i++) {
        double x = 2.0 * M_PI * double(i) / double(n);
        switch (s_.window) {
            case FftWindow::Rectangular: win_[i] = 1; break;
            case FftWindow::Hann: win_[i] = 0.5 - 0.5 * std::cos(x); break;
            case FftWindow::Flattop:
                win_[i] = 0.21557895 - 0.41663158 * std::cos(x) + 0.277263158 * std::cos(2 * x) -
                          0.083578947 * std::cos(3 * x) + 0.006947368 * std::cos(4 * x);
                break;
            case FftWindow::BlackmanHarris:
                win_[i] = 0.35875 - 0.48829 * std::cos(x) + 0.14128 * std::cos(2 * x) - 0.01168 * std::cos(3 * x);
                break;
        }
    }
    double s1 = 0, s2 = 0;
    for (double w : win_) {
        s1 += w;
        s2 += w * w;
    }
    coherent_ = s1;
    enbwBins_ = double(n) * s2 / (s1 * s1);
    reset();
}

void Rta::reset() {
    fifo_.clear();
    avg_.assign(s_.fftSize / 2 + 1, 0.0);
    peak_.assign(s_.fftSize / 2 + 1, 0.0);
    frames_ = 0;
}

bool Rta::push(const float* x, size_t n, size_t stride) {
    bool any = false;
    for (size_t i = 0; i < n; i++) fifo_.push_back(x[i * stride]);
    const size_t hop = std::max<size_t>(1, size_t(double(s_.fftSize) * (1.0 - s_.overlap)));
    // Don't fall behind: drop old data if more than two blocks are queued.
    if (fifo_.size() > s_.fftSize + 2 * hop * 4) fifo_.erase(fifo_.begin(), fifo_.end() - long(s_.fftSize + hop));
    while (fifo_.size() >= s_.fftSize) {
        block_.assign(fifo_.begin(), fifo_.begin() + long(s_.fftSize));
        compute();
        any = true;
        fifo_.erase(fifo_.begin(), fifo_.begin() + long(hop));
    }
    return any;
}

void Rta::compute() {
    const size_t n = s_.fftSize;
    std::vector<double> x(n);
    for (size_t i = 0; i < n; i++) x[i] = double(block_[i]) * win_[i];
    auto X = rfft(x, n);
    const double g = 2.0 / coherent_;
    frames_++;
    for (size_t k = 0; k < X.size(); k++) {
        double p = std::norm(X[k] * g);
        if (k == 0 || k == n / 2) p *= 0.25;  // DC and Nyquist are not doubled
        switch (s_.averaging) {
            case RtaAveraging::None: avg_[k] = p; break;
            case RtaAveraging::Exponential: avg_[k] = frames_ == 1 ? p : s_.expFactor * avg_[k] + (1 - s_.expFactor) * p; break;
            case RtaAveraging::Forever: avg_[k] += (p - avg_[k]) / double(frames_); break;
        }
        peak_[k] = std::max(peak_[k], p);
    }
}

FreqResponse Rta::curve(const Smoothing& sm, bool bands, bool peak, int ppo) const {
    FreqResponse r;
    const auto& p = peak ? peak_ : avg_;
    const double df = binHz();
    r.f = logGrid(std::max(df, 2.0), fs_ * 0.5, ppo);
    r.db.resize(r.f.size());
    // Prefix sums for band averages.
    std::vector<double> pre(p.size() + 1, 0.0);
    for (size_t k = 0; k < p.size(); k++) pre[k + 1] = pre[k] + p[k];
    for (size_t i = 0; i < r.f.size(); i++) {
        double fa, fb;
        smoothingBand(sm, r.f[i], ppo, fa, fb);
        long a = std::max(1L, std::lround(fa / df)), b = std::min(long(p.size()) - 1, std::lround(fb / df));
        double v;
        if (b <= a) {
            double x = r.f[i] / df;
            size_t j = std::min(p.size() - 2, size_t(x));
            double t = x - double(j);
            v = p[j] * (1 - t) + p[j + 1] * t;
        } else {
            double sum = pre[size_t(b) + 1] - pre[size_t(a)];
            v = bands ? sum / enbwBins_ : sum / double(b - a + 1);
        }
        r.db[i] = 10.0 * std::log10(v + 1e-30) + s_.offsetDb;
    }
    return r;
}

DistortionReadout Rta::distortion() const {
    DistortionReadout d;
    const auto& p = avg_;
    if (p.size() < 16) return d;
    const double df = binHz();
    size_t k0 = std::max<size_t>(1, size_t(10.0 / df));
    size_t kmax = k0;
    for (size_t k = k0; k < p.size() - 1; k++)
        if (p[k] > p[kmax]) kmax = k;
    // Parabolic interpolation on the dB values for the fundamental frequency.
    double a = 10 * std::log10(p[kmax - 1] + 1e-30), b = 10 * std::log10(p[kmax] + 1e-30),
           c = 10 * std::log10(p[kmax + 1] + 1e-30);
    double den = a - 2 * b + c;
    double off = std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
    d.fundamentalHz = (double(kmax) + off) * df;
    const long lobe = s_.window == FftWindow::Rectangular ? 1 : s_.window == FftWindow::Hann ? 2 : 4;
    auto bandPower = [&](double f) {
        long k = std::lround(f / df);
        double s = 0;
        for (long j = k - lobe; j <= k + lobe; j++)
            if (j > 0 && j < long(p.size())) s += p[size_t(j)];
        return s / enbwBins_;
    };
    double p1 = bandPower(d.fundamentalHz);
    d.fundamentalDb = 10 * std::log10(p1 + 1e-30) + s_.offsetDb;
    double harm = 0;
    for (int h = 2; h <= 9; h++) {
        double f = d.fundamentalHz * h;
        if (f >= fs_ * 0.5) break;
        double ph = bandPower(f);
        harm += ph;
        d.harmonicDb[h] = 10 * std::log10(ph / (p1 + 1e-30) + 1e-30);
    }
    double total = 0;
    for (size_t k = k0; k < p.size(); k++) total += p[k];
    total /= enbwBins_;
    d.thdPct = p1 > 0 ? 100.0 * std::sqrt(harm / p1) : 0;
    d.thdnPct = p1 > 0 ? 100.0 * std::sqrt(std::max(0.0, total - p1) / p1) : 0;
    return d;
}

SplMeter::SplMeter(double fs) : fs_(fs) { setWeighting(Weighting::A); }

void SplMeter::setWeighting(Weighting w) {
    w_ = w;
    filt_ = weightingFilter(w, fs_);
    resetStats();
}

void SplMeter::setTimeConstant(double s) { tau_ = std::max(0.01, s); }

void SplMeter::process(const float* x, size_t n, size_t stride) {
    const double a = 1.0 - std::exp(-1.0 / (tau_ * fs_));
    for (size_t i = 0; i < n; i++) {
        double v = x[i * stride];
        peak_ = std::max(peak_, std::fabs(v));
        double y = filt_.process(v);
        double sq = y * y;
        ms_ += a * (sq - ms_);
        leqSum_ += sq;
        leqN_++;
        max_ = std::max(max_, ms_);
    }
}

void SplMeter::resetStats() {
    ms_ = 0;
    leqSum_ = 0;
    leqN_ = 0;
    max_ = 0;
    peak_ = 0;
    filt_.reset();
}

// A full scale sine has a mean square of 1/2; the meter reads its RMS level re full scale RMS.
// i.e. a 0 dBFS (peak) sine shows 0 dB + offset, matching the sweep levels.
double SplMeter::levelDb() const { return 10.0 * std::log10(2.0 * ms_ + 1e-30) + offsetDb; }
double SplMeter::leqDb() const { return leqN_ ? 10.0 * std::log10(2.0 * leqSum_ / double(leqN_) + 1e-30) + offsetDb : -300; }
double SplMeter::maxDb() const { return 10.0 * std::log10(2.0 * max_ + 1e-30) + offsetDb; }
double SplMeter::peakDb() const { return 20.0 * std::log10(peak_ + 1e-30) + offsetDb; }

}  // namespace eqm
