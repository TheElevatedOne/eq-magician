#include "signal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "fft.hpp"

namespace eqm {

double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

double linToDb(double lin, double floorDb) {
    lin = std::fabs(lin);
    if (lin <= 0) return floorDb;
    return std::max(floorDb, 20.0 * std::log10(lin));
}

namespace {

double clampedEnd(const SweepParams& p) { return std::min(p.fEnd, p.sampleRate * 0.5); }

}  // namespace

double sweepDuration(const SweepParams& p) { return double(p.length) / p.sampleRate; }

double harmonicLead(const SweepParams& p, int order) {
    double f2 = clampedEnd(p);
    return sweepDuration(p) * std::log(double(order)) / std::log(f2 / p.fStart);
}

std::vector<double> logSweep(const SweepParams& p) {
    const double f1 = p.fStart, f2 = clampedEnd(p);
    const double T = sweepDuration(p);
    const double R = std::log(f2 / f1);
    const double L = T / R;
    const double amp = dbToLin(p.levelDbfs);
    std::vector<double> x(p.length);
    // Time at which the sweep passes a given frequency.
    auto tAt = [&](double f) { return T * std::log(f / f1) / R; };
    const double fadeIn = std::min(tAt(f1 * std::pow(2.0, 1.0 / 3.0)), T * 0.1);
    const double fadeOut = std::min(T - tAt(f2 / std::pow(2.0, 1.0 / 12.0)), T * 0.05);
    for (size_t i = 0; i < p.length; i++) {
        double t = double(i) / p.sampleRate;
        double ph = 2.0 * M_PI * f1 * L * (std::exp(t / L) - 1.0);
        double g = 1.0;
        if (t < fadeIn) g = 0.5 - 0.5 * std::cos(M_PI * t / fadeIn);
        double tr = T - t;
        if (tr < fadeOut) g *= 0.5 - 0.5 * std::cos(M_PI * std::max(0.0, tr) / fadeOut);
        x[i] = amp * g * std::sin(ph);
    }
    return x;
}

std::vector<double> periodicPinkNoise(double fs, size_t n, double f1, double f2, double rmsDbfs, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> uni(0.0, 2.0 * M_PI);
    std::vector<cplx> X(n / 2 + 1);
    for (size_t k = 1; k < X.size(); k++) {
        double f = double(k) * fs / double(n);
        if (f < f1 || f > f2) continue;
        X[k] = std::polar(1.0 / std::sqrt(f), uni(rng));
    }
    auto x = irfft(X, n);
    double rms = 0;
    for (double v : x) rms += v * v;
    rms = std::sqrt(rms / double(n));
    double g = rms > 0 ? dbToLin(rmsDbfs) / rms : 0;
    for (double& v : x) v *= g;
    return x;
}

const char* genTypeName(GenType t) {
    switch (t) {
        case GenType::Sine: return "sine";
        case GenType::Square: return "square";
        case GenType::WhiteNoise: return "white";
        case GenType::PinkNoise: return "pink";
        case GenType::PeriodicPink: return "pink-periodic";
        case GenType::Sweep: return "sweep";
        case GenType::ToneBurst: return "burst";
        case GenType::Silence: return "silence";
    }
    return "?";
}

bool genTypeFromName(const std::string& s, GenType& t) {
    for (GenType g : {GenType::Sine, GenType::Square, GenType::WhiteNoise, GenType::PinkNoise, GenType::PeriodicPink,
                      GenType::Sweep, GenType::ToneBurst, GenType::Silence})
        if (s == genTypeName(g)) {
            t = g;
            return true;
        }
    return false;
}

Generator::Generator(double sampleRate) : fs_(sampleRate) { rebuild(); }

void Generator::configure(const GeneratorSettings& s) {
    s_ = s;
    rebuild();
}

void Generator::rebuild() {
    phase_ = 0;
    loopPos_ = 0;
    burstPos_ = 0;
    std::fill(std::begin(pink_), std::end(pink_), 0.0);
    loop_.clear();
    switch (s_.type) {
        case GenType::WhiteNoise:
            amp_ = dbToLin(s_.levelDbfs);  // gaussian with unit variance -> RMS = amp
            break;
        case GenType::PinkNoise: {
            // Normalise the Kellet filter output to the requested RMS by running it once.
            amp_ = 1.0;
            double acc = 0;
            const int n = 1 << 16;
            for (int i = 0; i < n; i++) {
                double v = next();
                acc += v * v;
            }
            amp_ = dbToLin(s_.levelDbfs) / std::sqrt(acc / n);
            std::fill(std::begin(pink_), std::end(pink_), 0.0);
            break;
        }
        case GenType::PeriodicPink: {
            size_t n = fs_ >= 88200 ? (1u << 17) : (1u << 16);
            loop_ = periodicPinkNoise(fs_, n, s_.fStart, std::min(s_.fEnd, fs_ * 0.5), s_.levelDbfs, 7);
            break;
        }
        case GenType::Sweep: {
            SweepParams p;
            p.sampleRate = fs_;
            p.fStart = s_.fStart;
            p.fEnd = s_.fEnd;
            p.length = size_t(std::max(0.1, s_.sweepSeconds) * fs_);
            p.levelDbfs = s_.levelDbfs;
            loop_ = logSweep(p);
            break;
        }
        default:
            amp_ = dbToLin(s_.levelDbfs);
            break;
    }
}

double Generator::next() {
    switch (s_.type) {
        case GenType::Sine: {
            double v = amp_ * std::sin(phase_);
            phase_ += 2.0 * M_PI * s_.frequency / fs_;
            if (phase_ > 2.0 * M_PI) phase_ -= 2.0 * M_PI;
            return v;
        }
        case GenType::Square: {
            double v = phase_ < M_PI ? amp_ : -amp_;
            phase_ += 2.0 * M_PI * s_.frequency / fs_;
            if (phase_ > 2.0 * M_PI) phase_ -= 2.0 * M_PI;
            return v;
        }
        case GenType::WhiteNoise: return amp_ * gauss_(rng_);
        case GenType::PinkNoise: {
            // Paul Kellet's refined pink noise filter.
            double w = gauss_(rng_);
            double* b = pink_;
            b[0] = 0.99886 * b[0] + w * 0.0555179;
            b[1] = 0.99332 * b[1] + w * 0.0750759;
            b[2] = 0.96900 * b[2] + w * 0.1538520;
            b[3] = 0.86650 * b[3] + w * 0.3104856;
            b[4] = 0.55000 * b[4] + w * 0.5329522;
            b[5] = -0.7616 * b[5] - w * 0.0168980;
            double v = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362;
            b[6] = w * 0.115926;
            return amp_ * v;
        }
        case GenType::PeriodicPink:
        case GenType::Sweep: {
            if (loop_.empty()) return 0;
            double v = loop_[loopPos_];
            if (++loopPos_ >= loop_.size()) loopPos_ = 0;
            return v;
        }
        case GenType::ToneBurst: {
            size_t period = size_t(std::max(0.01, s_.burstPeriodS) * fs_);
            size_t on = size_t(s_.burstCycles / std::max(1.0, s_.frequency) * fs_);
            double v = 0;
            if (burstPos_ < on) {
                // Hann-shaped burst.
                double w = 0.5 - 0.5 * std::cos(2.0 * M_PI * double(burstPos_) / double(on));
                v = amp_ * w * std::sin(2.0 * M_PI * s_.frequency * double(burstPos_) / fs_);
            }
            if (++burstPos_ >= period) burstPos_ = 0;
            return v;
        }
        case GenType::Silence: return 0;
    }
    return 0;
}

void Generator::render(float* out, size_t frames, int channels) {
    for (size_t i = 0; i < frames; i++) {
        float v = float(next());
        for (int c = 0; c < channels; c++)
            out[i * size_t(channels) + size_t(c)] = (c < 32 && (s_.channelMask >> c) & 1u) ? v : 0.0f;
    }
}

}  // namespace eqm
