// Room decay analysis (ISO 3382 style): octave / third-octave band Schroeder decay curves with
// noise compensation, EDT, T20, T30, Topt, clarity C50/C80, definition D50 and centre time.
#pragma once

#include <string>
#include <vector>

#include "measurement.hpp"

namespace eqm {

struct DecayBand {
    double fc = 0;  // 0 = broadband
    double edt = 0, t20 = 0, t30 = 0, topt = 0;  // seconds, 0 = could not be determined
    double c50 = 0, c80 = 0, d50 = 0, tsMs = 0;
    double noiseDb = 0;       // noise floor relative to the peak
    double crossMs = 0;       // where the decay meets the noise (Lundeby truncation point)
    double r2T30 = 0;         // correlation of the T30 fit
    // Curves for plotting, in dB re peak, sampled every `dtMs` from t0:
    double dtMs = 1;
    std::vector<double> energyDb;    // smoothed band energy (ETC)
    std::vector<double> schroederDb; // backward integrated decay
};

struct DecaySettings {
    bool thirdOctave = false;
    double fMin = 63, fMax = 8000;
    bool broadband = true;  // add a broadband (unfiltered) result first
};

std::vector<DecayBand> decayAnalysis(const Measurement& m, const DecaySettings& s);
// Analysis of a single band-filtered impulse response (t = 0 at index t0).
DecayBand analyseDecay(const std::vector<double>& h, size_t t0, double fs);
// Nominal octave / third-octave centre frequencies in [fMin, fMax].
std::vector<double> bandCentres(bool thirdOctave, double fMin, double fMax);
// Nominal label of a band centre ("125", "1k", "3.15k").
std::string nominalBandName(double fc);

}  // namespace eqm
