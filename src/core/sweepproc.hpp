// Turning sweep recordings into impulse responses: stimulus layout (pre-roll, optional acoustic
// timing reference, repetitions), synchronous averaging, regularised deconvolution and the choice
// of time zero (IR peak, loopback channel or acoustic reference).
#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "calibration.hpp"
#include "measurement.hpp"
#include "signal.hpp"

namespace eqm {

enum class TimingRef { None, Loopback, Acoustic };
const char* timingRefName(TimingRef t);
bool timingRefFromName(const std::string& s, TimingRef& t);

struct SweepMeasureSettings {
    SweepParams sweep;
    int repetitions = 1;
    double preRollS = 0.3;   // silence before the first sweep
    double tailS = 1.0;      // silence after each sweep: the impulse response length
    int outChannel = 0;      // output channel that plays the sweep
    std::vector<int> inputs = {0};  // input channels to make measurements from (multi-input capture)
    TimingRef timing = TimingRef::None;
    int refInChannel = 1;    // loopback: input carrying the electrical reference
    int refOutChannel = 1;   // loopback: output wired to refInChannel; acoustic: output with the reference speaker
    bool loopbackPlaysSweep = true;  // loopback: also send the sweep to refOutChannel
    // dBFS -> dB SPL offset of the input; NaN when the input is not calibrated.
    double inputCalDb = std::nan("");
    Calibration micCal, cardCal;
    IrWindow window;
    int harmonics = 9;       // keep enough of the IR before t0 for harmonics up to this order
};

// Per output channel signals to play (all the same length).
struct Stimulus {
    std::vector<std::vector<double>> channels;  // [outChannel][sample]
    std::vector<double> sweep;                  // one sweep
    std::vector<double> refChirp;               // acoustic timing reference chirp (empty if unused)
    size_t sweepStart = 0;                      // where the first sweep starts
    size_t period = 0;                          // sweep + tail
    size_t refStart = 0;
    size_t recordFrames = 0;                    // how much to record
};
Stimulus buildStimulus(const SweepMeasureSettings& s, int outChannels);

// Regularised deconvolution: impulse response (circular, length n >= recording) of `recorded`
// against `played`, limited to [f1, f2].
std::vector<double> deconvolve(const std::vector<double>& recorded, const std::vector<double>& played, double fs,
                               double f1, double f2);

struct ProcessResult {
    std::vector<Measurement> measurements;  // one per entry in settings.inputs
    std::vector<double> peakDbfs;           // recorded peak per input channel
    bool clipped = false;
    std::string warning;
};
// recorded[ch] holds the whole recording of input channel ch, sample-aligned with the stimulus
// up to an unknown latency.
bool processSweepRecording(const SweepMeasureSettings& s, const Stimulus& st,
                           const std::vector<std::vector<float>>& recorded, ProcessResult& out, std::string& err);

}  // namespace eqm
