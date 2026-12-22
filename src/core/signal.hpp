// Test signals: logarithmic sweeps, noise and a streaming signal generator.
#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace eqm {

double dbToLin(double db);
double linToDb(double lin, double floorDb = -300.0);

struct SweepParams {
    double sampleRate = 48000;
    double fStart = 10;      // Hz
    double fEnd = 24000;     // Hz, clamped to the Nyquist frequency
    size_t length = 1 << 18; // samples (REW style "256k")
    double levelDbfs = -12;  // peak level of the sweep
};

// Exponential (log) sweep, `length` samples, faded in over its first third of an octave and out over
// the last twelfth of an octave so the edges do not splatter.
std::vector<double> logSweep(const SweepParams& p);
// Duration of the sweep in seconds and the time a harmonic of order k leads the linear response
// in the deconvolved impulse response.
double sweepDuration(const SweepParams& p);
double harmonicLead(const SweepParams& p, int order);

// Periodic pink noise: one period of `length` samples whose spectrum is exactly 1/f (pink) between
// f1 and f2, with random phases. Repeating it gives a steady signal ideal for an RTA with a
// rectangular window. Normalised to the given RMS level.
std::vector<double> periodicPinkNoise(double sampleRate, size_t length, double f1, double f2,
                                      double rmsDbfs, uint32_t seed = 1);

enum class GenType { Sine, Square, WhiteNoise, PinkNoise, PeriodicPink, Sweep, ToneBurst, Silence };
const char* genTypeName(GenType t);
bool genTypeFromName(const std::string& s, GenType& t);

struct GeneratorSettings {
    GenType type = GenType::Sine;
    double frequency = 1000;  // sine, square, tone burst
    double levelDbfs = -20;   // RMS level for noise, peak level otherwise
    double fStart = 20, fEnd = 20000;  // band of the noise and sweep
    double sweepSeconds = 5;
    double burstCycles = 6;   // tone burst: cycles on
    double burstPeriodS = 0.5;
    uint32_t channelMask = 1; // which output channels carry the signal (bit per channel)
};

// Streaming generator used by the GUI and the CLI. render() is called from an audio thread; call
// configure() from anywhere (it swaps the settings under a lock-free flag on the next block).
class Generator {
public:
    explicit Generator(double sampleRate);
    void configure(const GeneratorSettings& s);
    // Fill `frames` interleaved frames of `channels` channels.
    void render(float* out, size_t frames, int channels);

private:
    void rebuild();
    double next();

    double fs_;
    GeneratorSettings s_;
    double phase_ = 0;
    double amp_ = 0;
    std::mt19937 rng_{12345};
    std::normal_distribution<double> gauss_{0.0, 1.0};
    double pink_[7] = {0, 0, 0, 0, 0, 0, 0};
    std::vector<double> loop_;  // periodic pink noise / sweep
    size_t loopPos_ = 0;
    size_t burstPos_ = 0;
};

}  // namespace eqm
