// Target curves and automatic parametric EQ: places peaking/shelf filters to bring a measured
// response to a target, then refines all of them together (Levenberg-Marquardt).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "analysis.hpp"
#include "filters.hpp"

namespace eqm {

struct TargetSettings {
    double levelDb = 75;      // target level (ignored with autoLevel)
    bool autoLevel = true;    // match the mean level of the response over the match range
    // Optional bass rise and treble fall (house curve shaping).
    double bassBoostDb = 0;   // shelf level below bassBoostHz
    double bassBoostHz = 100;
    double tiltDbPerOct = 0;  // slope around 1 kHz, e.g. -0.5
    // Speaker roll-offs (Butterworth high/low pass, order 0 = none).
    double lfCutoffHz = 0;
    int lfOrder = 2;
    double hfCutoffHz = 0;
    int hfOrder = 2;
    // House curve file points (frequency, dB), added on top. Empty = none.
    std::vector<std::pair<double, double>> houseCurve;
};

// Target shape in dB (without the level) at f.
double targetShapeDb(const TargetSettings& t, double f);
// Automatic target level: mean of the response over the given points, ignoring the deepest dips.
double autoTargetLevel(const std::vector<double>& f, const std::vector<double>& db, const TargetSettings& t);
bool loadHouseCurve(const std::string& path, std::vector<std::pair<double, double>>& out, std::string& err);

struct AutoEqSettings {
    double fLow = 20, fHigh = 200;  // match range
    int maxFilters = 10;
    double maxBoostDb = 6;          // per filter
    double maxOverallBoostDb = 0;   // total EQ boost anywhere in the range
    double maxCutDb = 30;
    double qMin = 0.5, qMax = 15;
    double flatnessDb = 1.0;        // stop when the error is within +/- this
    bool allowShelves = false;      // let the first filters be low/high shelves
    double sampleRate = 48000;      // filters are designed for this rate
    Smoothing smoothing{SmoothingType::Variable, 0};
    int ppo = 48;
};

struct AutoEqResult {
    std::vector<FilterSpec> filters;
    double targetLevelDb = 0;
    double rmsErrorBefore = 0, rmsErrorAfter = 0;
    std::vector<double> f, measuredDb, targetDb, correctedDb;  // on the match grid
};

AutoEqResult autoEq(const Measurement& m, const TargetSettings& t, const AutoEqSettings& s);
// Same on an already computed response (f, dB).
AutoEqResult autoEq(const std::vector<double>& f, const std::vector<double>& db, const TargetSettings& t,
                    const AutoEqSettings& s);

// Refine existing filters to the target (keeps types; used by the EQ window's "optimise" button).
void optimiseFilters(std::vector<FilterSpec>& filters, const std::vector<double>& f, const std::vector<double>& db,
                     const std::vector<double>& target, const AutoEqSettings& s);

}  // namespace eqm
