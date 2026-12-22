// Stepped-sine distortion: one steady tone per step, each analysed on its own. Slower than reading the
// harmonics out of a sweep, but it also gives THD+N and the noise, works at any level, and can step the
// level at one frequency instead of the frequency at one level.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace eqm {

struct SteppedSettings {
    double sampleRate = 48000;
    // Frequency steps at levelDbfs ...
    double fStart = 20, fEnd = 20000;
    int pointsPerOctave = 3;
    double levelDbfs = -12;
    // ... or level steps at one frequency: levelStartDbfs up to levelDbfs.
    bool levelSweep = false;
    double levelFreq = 1000;
    double levelStartDbfs = -60;
    double levelStepDb = 3;

    double dwellS = 0.3;    // analysed part of each tone
    double settleS = 0.15;  // played before it, for the room and the device to settle
    int minCycles = 20;     // low tones are held until the analysed part has this many cycles
    int maxOrder = 9;       // highest harmonic looked at
    int outChannel = 0, inChannel = 0;
    double inputCalDb = 0;  // added to dBFS (SPL calibration); 0 or NaN = levels in dBFS
};

struct SteppedStep {
    double freq = 0, levelDbfs = 0;
    size_t start = 0;   // first sample of the tone in the stimulus
    size_t settle = 0;  // samples skipped before the analysed part
    size_t window = 0;  // samples analysed
};

struct SteppedStimulus {
    std::vector<std::vector<double>> channels;  // [outChannel][frame]
    size_t recordFrames = 0;
    std::vector<double> marker;  // the chirp at the start that the delay is found with
    size_t markerStart = 0;
    std::vector<SteppedStep> steps;
};

struct SteppedPoint {
    double freq = 0;
    double levelDbfs = 0;             // level the tone was played at
    double fundamentalDb = 0;         // measured (dBFS + inputCalDb)
    std::vector<double> harmonicDb;   // [order-2]; only the harmonics below the Nyquist frequency
    double thdPct = 0;                // harmonics against the fundamental
    double thdnPct = 0;               // everything but the fundamental against the fundamental
    double noiseDb = 0;               // what is neither fundamental nor harmonic
};

struct SteppedResult {
    double sampleRate = 48000;
    bool levelSweep = false;
    int maxOrder = 9;
    double delayMs = 0;      // from playback to recording
    double peakDbfs = -200;  // highest sample of the recording
    bool splCalibrated = false;  // levels are dB SPL, not dBFS
    std::string warning;
    std::vector<SteppedPoint> points;
};

// The tones of a frequency run: fStart to fEnd on a logarithmic grid, limited to 0.45 of the sample rate.
std::vector<double> steppedFrequencies(const SteppedSettings& s);
// The levels of a level run, lowest first, ending exactly at levelDbfs.
std::vector<double> steppedLevels(const SteppedSettings& s);

bool checkSteppedSettings(const SteppedSettings& s, std::string& err);
SteppedStimulus buildSteppedStimulus(const SteppedSettings& s, int outChannels);
bool analyseStepped(const SteppedSettings& s, const SteppedStimulus& st, const std::vector<float>& recorded,
                    SteppedResult& out, std::string& err);

// Tab-free text for a terminal, and CSV with one row per step.
std::string steppedTable(const SteppedResult& r);
std::string steppedCsv(const SteppedResult& r);

}  // namespace eqm
