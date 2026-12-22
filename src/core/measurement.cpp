#include "measurement.hpp"

#include <cmath>

namespace eqm {

const char* windowShapeName(WindowShape s) {
    switch (s) {
        case WindowShape::Rectangular: return "rect";
        case WindowShape::Hann: return "hann";
        case WindowShape::Tukey25: return "tukey0.25";
        case WindowShape::Tukey50: return "tukey0.5";
        case WindowShape::BlackmanHarris: return "blackman-harris";
    }
    return "hann";
}

bool windowShapeFromName(const std::string& s, WindowShape& out) {
    for (WindowShape w : {WindowShape::Rectangular, WindowShape::Hann, WindowShape::Tukey25, WindowShape::Tukey50,
                          WindowShape::BlackmanHarris})
        if (s == windowShapeName(w)) {
            out = w;
            return true;
        }
    return false;
}

double windowTaper(WindowShape s, double i, double n) {
    if (n <= 0) return 1.0;
    double x = std::min(std::max(i / n, 0.0), 1.0);  // 0 at the far edge, 1 at the reference
    switch (s) {
        case WindowShape::Rectangular: return 1.0;
        case WindowShape::Hann: return 0.5 - 0.5 * std::cos(M_PI * x);
        case WindowShape::Tukey25:
            if (x >= 0.25) return 1.0;
            return 0.5 - 0.5 * std::cos(M_PI * x / 0.25);
        case WindowShape::Tukey50:
            if (x >= 0.5) return 1.0;
            return 0.5 - 0.5 * std::cos(M_PI * x / 0.5);
        case WindowShape::BlackmanHarris: {
            // Half of a Blackman-Harris window, x = 1 at its centre.
            double t = M_PI * x;
            return 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        }
    }
    return 1.0;
}

size_t Measurement::peakIndex() const {
    size_t best = 0;
    float bv = -1;
    for (size_t i = 0; i < ir.size(); i++) {
        float v = std::fabs(ir[i]);
        if (v > bv) {
            bv = v;
            best = i;
        }
    }
    return best;
}

double Measurement::peakMs() const {
    if (!hasIr()) return 0;
    return (double(peakIndex()) - double(t0)) * 1000.0 / sampleRate;
}

uint32_t defaultTraceColor(int index) {
    // Hand-picked palette that reads on light and dark GTK themes.
    static const uint32_t pal[] = {0x1f77b4, 0xe8590c, 0x2f9e44, 0xd6336c, 0x7048e8, 0x0c8599,
                                   0xf59f00, 0x5c940d, 0xae3ec9, 0x868e96, 0x1971c2, 0xc92a2a};
    return pal[size_t(index) % (sizeof pal / sizeof pal[0])];
}

}  // namespace eqm
