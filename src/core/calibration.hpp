// Microphone and sound card calibration files: text files with "frequency dB [phase]" lines, as
// shipped with measurement microphones (UMIK-1/2 "Sens Factor" headers are understood).
#pragma once

#include <string>
#include <vector>

namespace eqm {

struct Calibration {
    std::string path;               // where it was loaded from (informational)
    std::vector<double> f, db, phaseDeg;
    bool hasPhase = false;
    double sensFactorDb = 0;        // "Sens Factor" from the header, if present
    double sensitivityDbfs = 0;     // "Sensitivity -18 dBFS" style headers, informational

    bool empty() const { return f.empty(); }
    // Correction in dB at f (linear interpolation over log frequency, clamped at the ends).
    double dbAt(double freq) const;
    double phaseAt(double freq) const;
    bool load(const std::string& path, std::string& err);
    bool parse(const std::string& text, std::string& err);
};

}  // namespace eqm
