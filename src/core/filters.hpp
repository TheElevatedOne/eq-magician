// Biquad filters: parametric EQ filter design (RBJ cookbook), Butterworth/Linkwitz-Riley sections,
// A/C frequency weighting and streaming cascades.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "fft.hpp"

namespace eqm {

enum class FilterType {
    PK,     // peaking
    LS,     // low shelf (Q sets the slope, 0.707 = maximally flat)
    HS,     // high shelf
    LP,     // 2nd order low pass with Q
    HP,     // 2nd order high pass with Q
    LP1,    // 1st order low pass
    HP1,    // 1st order high pass
    BP,     // band pass (0 dB peak)
    Notch,
    AP,     // all pass
};
const char* filterTypeName(FilterType t);  // "PK", "LS", ...
bool filterTypeFromName(const std::string& s, FilterType& t);
bool filterTypeHasGain(FilterType t);
bool filterTypeHasQ(FilterType t);

struct FilterSpec {
    FilterType type = FilterType::PK;
    bool enabled = true;
    double fc = 1000;
    double gainDb = 0;
    double q = 0.707;
};

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;  // a0 normalised to 1
    cplx response(double f, double fs) const;
};

Biquad designBiquad(const FilterSpec& s, double fs);
// Butterworth low/high pass of the given order as biquad sections (odd orders get a 1st order section).
std::vector<Biquad> butterworth(bool highPass, int order, double fc, double fs);
// Linkwitz-Riley (squared Butterworth) of an even order.
std::vector<Biquad> linkwitzRiley(bool highPass, int order, double fc, double fs);

cplx cascadeResponse(const std::vector<Biquad>& c, double f, double fs);
cplx filtersResponse(const std::vector<FilterSpec>& filters, double f, double fs);

// Streaming biquad cascade (transposed direct form II).
class BiquadCascade {
public:
    BiquadCascade() = default;
    explicit BiquadCascade(std::vector<Biquad> sections, double gain = 1.0);
    double process(double x);
    void process(double* x, size_t n);
    void reset();
    const std::vector<Biquad>& sections() const { return s_; }

private:
    std::vector<Biquad> s_;
    std::vector<std::array<double, 2>> z_;
    double gain_ = 1.0;
};

enum class Weighting { Z, A, C };
const char* weightingName(Weighting w);
// Time-domain A or C weighting filter at fs (normalised to 0 dB at 1 kHz). Z is a pass-through.
BiquadCascade weightingFilter(Weighting w, double fs);
// Exact analog weighting curve in dB (IEC 61672), for frequency-domain use.
double weightingDb(Weighting w, double f);

// Band filter for octave / fractional-octave analysis: 4th order Butterworth high pass at the lower
// band edge and low pass at the upper edge.
BiquadCascade bandFilter(double fCenter, double fraction, double fs);

}  // namespace eqm
