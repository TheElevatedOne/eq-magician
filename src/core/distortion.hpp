// Harmonic distortion from a log sweep measurement: the harmonic impulse responses arrive before
// the linear one, each order k leading by T*ln(k)/ln(f2/f1).
#pragma once

#include <vector>

#include "analysis.hpp"
#include "measurement.hpp"

namespace eqm {

struct DistortionResult {
    std::vector<double> f;                       // fundamental frequency
    std::vector<double> fundamentalDb;           // same scale as the frequency response
    std::vector<std::vector<double>> harmonicDb; // [order-2][i], level of harmonic `order` excited at f
    std::vector<double> thdPct;                  // total harmonic distortion in percent
    int maxOrder = 0;
};

DistortionResult harmonicDistortion(const Measurement& m, int maxOrder = 9,
                                    Smoothing smoothing = {SmoothingType::Fraction, 1.0 / 12.0}, double f1 = 20,
                                    double f2 = 20000, int ppo = 48);

}  // namespace eqm
