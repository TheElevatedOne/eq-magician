// Frequency and time domain analysis of measurements: windowed spectra, smoothing, frequency and
// phase response, group delay, minimum/excess phase, impulse/step/ETC curves, waterfall (CSD) and
// spectrogram.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "fft.hpp"
#include "measurement.hpp"

namespace eqm {

enum class SmoothingType { None, Fraction, Psychoacoustic, ERB, Variable };

struct Smoothing {
    SmoothingType type = SmoothingType::None;
    double octaves = 1.0 / 6.0;  // width for SmoothingType::Fraction
};
std::string smoothingName(const Smoothing& s);        // "none", "1/6", "psy", "erb", "var"
bool parseSmoothing(const std::string& s, Smoothing& out);
const std::vector<std::string>& smoothingChoices();   // for menus

std::vector<double> logGrid(double f1, double f2, int pointsPerOctave);

// Windowed, calibrated spectrum of a measurement with time zero at t0. Bin k is at k*fs/n.
// Ht is the spectrum of t*h(t) (t in seconds), used for group delay: GD = Re(Ht / H).
struct Spectrum {
    double fs = 48000;
    size_t n = 0;
    std::vector<cplx> H, Ht;
    double levelOffsetDb = 0;
    double df() const { return fs / double(n); }
};
Spectrum computeSpectrum(const Measurement& m, const IrWindow& w, size_t minN = 0);
inline Spectrum computeSpectrum(const Measurement& m) { return computeSpectrum(m, m.window); }
// Spectrum of a plain time signal (t = 0 at index t0, no window).
Spectrum spectrumOf(const std::vector<double>& x, size_t t0, double fs, size_t minN = 0);
// Impulse response (t0 at index 0, negative times wrapped to the end) back from a spectrum.
std::vector<double> impulseOf(const Spectrum& s);

// O(1) band averages over a spectrum using prefix sums.
class SpectrumSmoother {
public:
    explicit SpectrumSmoother(const Spectrum& s);
    double power(double fa, double fb) const;      // mean |H|^2
    double cubicMean(double fa, double fb) const;  // (mean |H|^3)^(1/3), peak biased
    cplx mean(double fa, double fb) const;         // complex mean
    double groupDelay(double fa, double fb) const; // power weighted mean group delay in seconds

private:
    template <class T>
    T avg(const std::vector<T>& pre, const std::vector<T>& val, double fa, double fb) const;
    double df_;
    std::vector<double> p_, pPre_, q_, qPre_, g_, gPre_;
    std::vector<cplx> c_, cPre_;
};

// Band edges of the smoothing window at f (grid spacing given by ppo is used for "none").
void smoothingBand(const Smoothing& s, double f, int ppo, double& fa, double& fb);

struct FrOptions {
    Smoothing smoothing;
    double f1 = 2;
    double f2 = 0;      // 0 = Nyquist
    int ppo = 0;        // 0 = automatic (384 unsmoothed, 96 smoothed)
    bool applyEq = false;
    bool useWindow = true;  // false = whole IR, rectangular
    bool minPhase = false;  // also compute minimum and excess phase / group delay
};

struct FreqResponse {
    std::vector<double> f, db;
    std::vector<double> phaseDeg;        // wrapped to (-180, 180]
    std::vector<double> gdMs;            // group delay
    std::vector<double> minPhaseDeg;     // filled when FrOptions::minPhase
    std::vector<double> excessPhaseDeg;  //   "
    std::vector<double> excessGdMs;      //   "
};

FreqResponse frequencyResponse(const Measurement& m, const FrOptions& o);
// Same, from an already computed spectrum (no frequency dependent window). EQ filters are taken
// from `eqFrom` when o.applyEq is set.
FreqResponse frequencyResponse(const Spectrum& s, const FrOptions& o, const Measurement* eqFrom = nullptr);

// Minimum phase version of a spectrum (cepstral method), same bins.
Spectrum minimumPhaseSpectrum(const Spectrum& s);

std::vector<double> unwrapDeg(const std::vector<double>& phaseDeg);
double wrapDeg(double d);

enum class ImpulseMode { Linear, LogMag, Etc, Step };
struct TimeCurve {
    double startMs = 0, dtMs = 0;
    std::vector<double> y;
};
// Impulse curve between fromMs and toMs relative to t0. Linear and step are in percent of full
// scale, LogMag and ETC in dB (with the measurement level offset).
TimeCurve impulseCurve(const Measurement& m, double fromMs, double toMs, ImpulseMode mode);

struct WaterfallSettings {
    double timeRangeMs = 300;
    int slices = 30;
    double windowMs = 300;  // right window of each slice
    double riseMs = 5;      // left window rise time
    Smoothing smoothing{SmoothingType::Fraction, 1.0 / 12.0};
    double f1 = 15, f2 = 20000;
    int ppo = 48;
};
struct Waterfall {
    std::vector<double> f;
    std::vector<double> timesMs;
    std::vector<std::vector<double>> db;  // [slice][freq]
};
Waterfall waterfall(const Measurement& m, const WaterfallSettings& s);

struct SpectrogramSettings {
    double startMs = -20, endMs = 500;
    double windowMs = 100;  // Hann window length
    int columns = 260;
    double f1 = 15, f2 = 20000;
    int ppo = 48;
};
struct Spectrogram {
    std::vector<double> f, timesMs;
    std::vector<float> db;  // [column * f.size() + k]
    double maxDb = 0;
};
Spectrogram spectrogram(const Measurement& m, const SpectrogramSettings& s);

// Runs fn(i) for i in [0, n) on all CPU cores.
void parallelFor(size_t n, const std::function<void(size_t)>& fn);

}  // namespace eqm
