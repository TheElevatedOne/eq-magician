#include "filters.hpp"

#include <cmath>

namespace eqm {

const char* filterTypeName(FilterType t) {
    switch (t) {
        case FilterType::PK: return "PK";
        case FilterType::LS: return "LS";
        case FilterType::HS: return "HS";
        case FilterType::LP: return "LP";
        case FilterType::HP: return "HP";
        case FilterType::LP1: return "LP1";
        case FilterType::HP1: return "HP1";
        case FilterType::BP: return "BP";
        case FilterType::Notch: return "NO";
        case FilterType::AP: return "AP";
    }
    return "?";
}

bool filterTypeFromName(const std::string& s, FilterType& t) {
    for (FilterType f : {FilterType::PK, FilterType::LS, FilterType::HS, FilterType::LP, FilterType::HP,
                         FilterType::LP1, FilterType::HP1, FilterType::BP, FilterType::Notch, FilterType::AP})
        if (s == filterTypeName(f)) {
            t = f;
            return true;
        }
    if (s == "PEQ" || s == "PEAK") return t = FilterType::PK, true;
    if (s == "LSC" || s == "LSQ") return t = FilterType::LS, true;
    if (s == "HSC" || s == "HSQ") return t = FilterType::HS, true;
    if (s == "LPQ") return t = FilterType::LP, true;
    if (s == "HPQ") return t = FilterType::HP, true;
    return false;
}

bool filterTypeHasGain(FilterType t) { return t == FilterType::PK || t == FilterType::LS || t == FilterType::HS; }

bool filterTypeHasQ(FilterType t) { return t != FilterType::LP1 && t != FilterType::HP1; }

cplx Biquad::response(double f, double fs) const {
    cplx z1 = std::polar(1.0, -2.0 * M_PI * f / fs);
    cplx z2 = z1 * z1;
    return (b0 + b1 * z1 + b2 * z2) / (1.0 + a1 * z1 + a2 * z2);
}

Biquad designBiquad(const FilterSpec& s, double fs) {
    Biquad b;
    double fc = std::min(std::max(s.fc, 1e-3), fs * 0.4999);
    double w0 = 2.0 * M_PI * fc / fs;
    double cw = std::cos(w0), sw = std::sin(w0);
    double q = std::max(s.q, 1e-3);
    double alpha = sw / (2.0 * q);
    double A = std::pow(10.0, s.gainDb / 40.0);
    double a0 = 1, a1 = 0, a2 = 0, b0 = 1, b1 = 0, b2 = 0;
    switch (s.type) {
        case FilterType::PK:
            b0 = 1 + alpha * A;
            b1 = -2 * cw;
            b2 = 1 - alpha * A;
            a0 = 1 + alpha / A;
            a1 = -2 * cw;
            a2 = 1 - alpha / A;
            break;
        case FilterType::LS: {
            double sa = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + sa);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - sa);
            a0 = (A + 1) + (A - 1) * cw + sa;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - sa;
            break;
        }
        case FilterType::HS: {
            double sa = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + sa);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - sa);
            a0 = (A + 1) - (A - 1) * cw + sa;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - sa;
            break;
        }
        case FilterType::LP:
            b0 = (1 - cw) / 2;
            b1 = 1 - cw;
            b2 = (1 - cw) / 2;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterType::HP:
            b0 = (1 + cw) / 2;
            b1 = -(1 + cw);
            b2 = (1 + cw) / 2;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterType::LP1: {
            double k = std::tan(w0 / 2);
            b0 = k;
            b1 = k;
            a0 = k + 1;
            a1 = k - 1;
            break;
        }
        case FilterType::HP1: {
            double k = std::tan(w0 / 2);
            b0 = 1;
            b1 = -1;
            a0 = k + 1;
            a1 = k - 1;
            break;
        }
        case FilterType::BP:
            b0 = alpha;
            b1 = 0;
            b2 = -alpha;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterType::Notch:
            b0 = 1;
            b1 = -2 * cw;
            b2 = 1;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterType::AP:
            b0 = 1 - alpha;
            b1 = -2 * cw;
            b2 = 1 + alpha;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
    }
    b.b0 = b0 / a0;
    b.b1 = b1 / a0;
    b.b2 = b2 / a0;
    b.a1 = a1 / a0;
    b.a2 = a2 / a0;
    return b;
}

std::vector<Biquad> butterworth(bool highPass, int order, double fc, double fs) {
    std::vector<Biquad> out;
    if (order <= 0) return out;
    for (int k = 0; k < order / 2; k++) {
        double q = 1.0 / (2.0 * std::sin(M_PI * (2.0 * k + 1.0) / (2.0 * order)));
        out.push_back(designBiquad({highPass ? FilterType::HP : FilterType::LP, true, fc, 0, q}, fs));
    }
    if (order % 2) out.push_back(designBiquad({highPass ? FilterType::HP1 : FilterType::LP1, true, fc, 0, 0.707}, fs));
    return out;
}

std::vector<Biquad> linkwitzRiley(bool highPass, int order, double fc, double fs) {
    auto half = butterworth(highPass, std::max(1, order / 2), fc, fs);
    auto out = half;
    out.insert(out.end(), half.begin(), half.end());
    return out;
}

cplx cascadeResponse(const std::vector<Biquad>& c, double f, double fs) {
    cplx h = 1.0;
    for (const auto& b : c) h *= b.response(f, fs);
    return h;
}

cplx filtersResponse(const std::vector<FilterSpec>& filters, double f, double fs) {
    cplx h = 1.0;
    for (const auto& s : filters)
        if (s.enabled) h *= designBiquad(s, fs).response(f, fs);
    return h;
}

BiquadCascade::BiquadCascade(std::vector<Biquad> sections, double gain)
    : s_(std::move(sections)), z_(s_.size(), {0.0, 0.0}), gain_(gain) {}

double BiquadCascade::process(double x) {
    x *= gain_;
    for (size_t i = 0; i < s_.size(); i++) {
        const Biquad& b = s_[i];
        auto& z = z_[i];
        double y = b.b0 * x + z[0];
        z[0] = b.b1 * x - b.a1 * y + z[1];
        z[1] = b.b2 * x - b.a2 * y;
        x = y;
    }
    return x;
}

void BiquadCascade::process(double* x, size_t n) {
    for (size_t i = 0; i < n; i++) x[i] = process(x[i]);
}

void BiquadCascade::reset() {
    for (auto& z : z_) z = {0.0, 0.0};
}

const char* weightingName(Weighting w) {
    switch (w) {
        case Weighting::A: return "A";
        case Weighting::C: return "C";
        case Weighting::Z: return "Z";
    }
    return "Z";
}

namespace {

// Bilinear transform of a real analog pole/zero at s = -2*pi*f (f = 0 gives a zero at DC).
double bilinearRoot(double f, double fs) {
    double w = 2.0 * M_PI * f;
    return (2.0 * fs - w) / (2.0 * fs + w);
}

Biquad fromRoots(double z1, double z2, double p1, double p2) {
    Biquad b;
    b.b0 = 1;
    b.b1 = -(z1 + z2);
    b.b2 = z1 * z2;
    b.a1 = -(p1 + p2);
    b.a2 = p1 * p2;
    return b;
}

constexpr double kF1 = 20.598997, kF2 = 107.65265, kF3 = 737.86223, kF4 = 12194.217;

}  // namespace

BiquadCascade weightingFilter(Weighting w, double fs) {
    std::vector<Biquad> s;
    double p1 = bilinearRoot(kF1, fs), p4 = bilinearRoot(kF4, fs);
    if (w == Weighting::A) {
        s.push_back(fromRoots(1, 1, p1, p1));
        s.push_back(fromRoots(-1, -1, p4, p4));
        s.push_back(fromRoots(1, 1, bilinearRoot(kF2, fs), bilinearRoot(kF3, fs)));
    } else if (w == Weighting::C) {
        s.push_back(fromRoots(1, 1, p1, p1));
        s.push_back(fromRoots(-1, -1, p4, p4));
    } else {
        return BiquadCascade({}, 1.0);
    }
    double g = std::abs(cascadeResponse(s, 1000.0, fs));
    return BiquadCascade(s, 1.0 / g);
}

double weightingDb(Weighting w, double f) {
    double f2 = f * f;
    if (w == Weighting::A) {
        double num = kF4 * kF4 * f2 * f2;
        double den = (f2 + kF1 * kF1) * std::sqrt((f2 + kF2 * kF2) * (f2 + kF3 * kF3)) * (f2 + kF4 * kF4);
        return 20.0 * std::log10(num / den) + 2.0;
    }
    if (w == Weighting::C) {
        double num = kF4 * kF4 * f2;
        double den = (f2 + kF1 * kF1) * (f2 + kF4 * kF4);
        return 20.0 * std::log10(num / den) + 0.062;
    }
    return 0.0;
}

BiquadCascade bandFilter(double fc, double fraction, double fs) {
    double half = std::pow(2.0, 0.5 * fraction);
    double lo = fc / half, hi = std::min(fc * half, fs * 0.45);
    auto s = butterworth(true, 4, lo, fs);
    auto l = butterworth(false, 4, hi, fs);
    s.insert(s.end(), l.begin(), l.end());
    return BiquadCascade(s, 1.0);
}

}  // namespace eqm
