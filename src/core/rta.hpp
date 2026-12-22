// Real time analyser (averaged FFT with THD readout) and SPL meter.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "analysis.hpp"
#include "filters.hpp"

namespace eqm {

enum class FftWindow { Rectangular, Hann, Flattop, BlackmanHarris };
const char* fftWindowName(FftWindow w);
bool fftWindowFromName(const std::string& s, FftWindow& w);

enum class RtaAveraging { None, Exponential, Forever };

struct RtaSettings {
    size_t fftSize = 32768;
    FftWindow window = FftWindow::BlackmanHarris;
    double overlap = 0.5;
    RtaAveraging averaging = RtaAveraging::Exponential;
    double expFactor = 0.8;  // weight of the previous average
    double offsetDb = 0;     // dBFS -> display units (SPL calibration)
};

struct DistortionReadout {
    double fundamentalHz = 0, fundamentalDb = -300;
    double thdPct = 0, thdnPct = 0;
    double harmonicDb[10] = {};  // [2..9] relative to the fundamental, dB
};

class Rta {
public:
    Rta(double fs, const RtaSettings& s);
    void configure(const RtaSettings& s);
    void reset();
    // Feed samples (one channel); returns true when at least one new spectrum was computed.
    bool push(const float* x, size_t n, size_t stride = 1);
    // Averaged power per bin, amplitude-correct for sines (a full scale sine is 0 dBFS).
    const std::vector<double>& power() const { return avg_; }
    const std::vector<double>& peakHold() const { return peak_; }
    double binHz() const { return fs_ / double(s_.fftSize); }
    size_t frames() const { return frames_; }
    // Display curve: bins (smoothing None) or band levels (power summed over the smoothing band,
    // corrected for the window's noise bandwidth, so noise reads the same at any FFT size).
    FreqResponse curve(const Smoothing& sm, bool bands, bool peak, int ppo = 96) const;
    DistortionReadout distortion() const;
    const std::vector<float>& lastBlock() const { return block_; }  // for the scope view

private:
    void compute();
    double fs_;
    RtaSettings s_;
    std::vector<double> win_;
    double coherent_ = 1, enbwBins_ = 1;
    std::vector<float> fifo_, block_;
    std::vector<double> avg_, peak_;
    size_t frames_ = 0;
};

class SplMeter {
public:
    explicit SplMeter(double fs);
    void setWeighting(Weighting w);
    void setTimeConstant(double seconds);  // 0.125 fast, 1 slow
    void process(const float* x, size_t n, size_t stride = 1);
    void resetStats();
    double offsetDb = 0;  // dBFS -> dB SPL
    double levelDb() const;  // time weighted
    double leqDb() const;
    double maxDb() const;
    double peakDb() const;   // unweighted (Z) peak
    Weighting weighting() const { return w_; }

private:
    double fs_;
    Weighting w_ = Weighting::A;
    BiquadCascade filt_;
    double tau_ = 0.125;
    double ms_ = 0;       // time weighted mean square
    double leqSum_ = 0;
    size_t leqN_ = 0;
    double max_ = 0, peak_ = 0;
};

}  // namespace eqm
