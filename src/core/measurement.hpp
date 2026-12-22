// A measurement: an impulse response (from a sweep, an imported WAV or arithmetic) or an imported
// frequency response, together with the settings it was taken with.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "calibration.hpp"
#include "filters.hpp"
#include "signal.hpp"

namespace eqm {

enum class WindowShape { Rectangular, Hann, Tukey25, Tukey50, BlackmanHarris };
const char* windowShapeName(WindowShape s);
bool windowShapeFromName(const std::string& s, WindowShape& out);

// Impulse response window around the window reference (usually the IR peak). The left part rises
// from 0 to 1 over leftMs before the reference, the right part falls to 0 over rightMs after it.
struct IrWindow {
    WindowShape leftShape = WindowShape::Hann;
    double leftMs = 125;
    WindowShape rightShape = WindowShape::Tukey25;
    double rightMs = 500;
    double refMs = 0;  // window reference relative to t = 0 (the timing reference)
    // Frequency dependent window, `fdwCycles` cycles wide at each frequency (applied on top).
    bool freqDependent = false;
    double fdwCycles = 15;
};

// Weight of the window at offset `i` samples from the edge into a taper of `n` samples
// (0 at the far edge, 1 where the taper meets the flat part).
double windowTaper(WindowShape s, double i, double n);

struct Measurement {
    int id = 0;
    std::string name;
    std::string notes;
    std::string date;
    uint32_t color = 0x1f77b4;
    bool visible = true;

    double sampleRate = 48000;
    // Impulse response. Index t0 is time zero (timing reference or IR peak). Samples before t0 hold
    // the harmonic distortion responses of a log sweep.
    std::vector<float> ir;
    size_t t0 = 0;
    // dB added to 20*log10|H| for display: stimulus level in dBFS plus the input calibration
    // (dBFS -> dB SPL) when the input is calibrated.
    double levelOffsetDb = 0;
    bool splCalibrated = false;

    bool hasSweep = false;
    SweepParams sweep;
    IrWindow window;

    // Frequency response only measurements (imported text files).
    std::vector<double> frFreq, frDb, frPhase;
    bool frHasPhase = false;

    Calibration micCal, cardCal;
    std::vector<FilterSpec> eq;  // EQ filters assigned to this measurement
    double eqSampleRate = 48000; // sample rate the EQ filters are designed for

    std::string inputDevice, outputDevice, backend;
    int inputChannel = 0, outputChannel = 0;

    bool hasIr() const { return !ir.empty(); }
    double durationS() const { return hasIr() ? double(ir.size()) / sampleRate : 0.0; }
    // Index of the largest absolute sample.
    size_t peakIndex() const;
    // Default window reference: the IR peak relative to t0, in ms.
    double peakMs() const;
};

// Default trace colours, cycled through as measurements are added.
uint32_t defaultTraceColor(int index);

}  // namespace eqm
