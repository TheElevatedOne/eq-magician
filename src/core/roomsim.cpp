#include "roomsim.hpp"

#include <algorithm>
#include <cmath>
#include <random>

#include "filters.hpp"

namespace eqm {

double speedOfSound() { return 343.0; }

double eyringRt60(const RoomSimParams& p) {
    double V = p.length * p.width * p.height;
    double S = 2.0 * (p.length * p.width + p.length * p.height + p.width * p.height);
    double a = std::min(std::max(p.absorption, 0.01), 0.99);
    return 0.161 * V / (-S * std::log(1.0 - a));
}

std::vector<double> roomImpulse(const RoomSimParams& p) {
    const double fs = p.sampleRate, c = speedOfSound();
    const size_t len = size_t(p.lengthS * fs);
    std::vector<double> h(len, 0.0);
    const double beta = std::sqrt(1.0 - std::min(std::max(p.absorption, 0.0), 0.99));
    const double tIsm = std::min(p.imageSourceS, p.lengthS);
    const double rMax = c * tIsm;
    const double L[3] = {p.length, p.width, p.height};
    const double s[3] = {p.source.x, p.source.y, p.source.z};
    const double r[3] = {p.listener.x, p.listener.y, p.listener.z};
    int K[3];
    for (int d = 0; d < 3; d++) K[d] = int(std::ceil(rMax / (2.0 * L[d]))) + 1;
    const int taps = 16;
    // Image sources: position (1-2q) s + 2 m L along each axis, |m - q| + |m| reflections.
    for (int mx = -K[0]; mx <= K[0]; mx++)
        for (int my = -K[1]; my <= K[1]; my++)
            for (int mz = -K[2]; mz <= K[2]; mz++)
                for (int q = 0; q < 8; q++) {
                    int qx = q & 1, qy = (q >> 1) & 1, qz = (q >> 2) & 1;
                    double ix = (1 - 2 * qx) * s[0] + 2.0 * mx * L[0];
                    double iy = (1 - 2 * qy) * s[1] + 2.0 * my * L[1];
                    double iz = (1 - 2 * qz) * s[2] + 2.0 * mz * L[2];
                    double dx = ix - r[0], dy = iy - r[1], dz = iz - r[2];
                    double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dist > rMax || dist < 1e-3) continue;
                    int refl = std::abs(mx - qx) + std::abs(mx) + std::abs(my - qy) + std::abs(my) + std::abs(mz - qz) +
                               std::abs(mz);
                    double amp = std::pow(beta, refl) / dist;
                    double t = dist / c * fs;
                    long i0 = long(std::floor(t));
                    double fr = t - double(i0);
                    // Hann-windowed sinc fractional delay.
                    for (int k = -taps / 2 + 1; k <= taps / 2; k++) {
                        long idx = i0 + k;
                        if (idx < 0 || size_t(idx) >= len) continue;
                        double x = double(k) - fr;
                        double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
                        double w = 0.5 + 0.5 * std::cos(M_PI * x / (taps / 2.0));
                        h[size_t(idx)] += amp * sinc * w;
                    }
                }

    // Diffuse tail: Gaussian noise with the Eyring decay, matched to the image source energy just
    // before tIsm and cross-faded in over 20 ms.
    if (p.lengthS > tIsm + 0.01) {
        const double rt = eyringRt60(p);
        const double k = 6.9078 / rt;  // amplitude decay rate (60 dB / rt)
        size_t fadeLen = size_t(0.02 * fs);
        size_t tEnd = size_t(tIsm * fs);
        size_t tFade = tEnd > fadeLen ? tEnd - fadeLen : 0;
        size_t mStart = tFade > size_t(0.03 * fs) ? tFade - size_t(0.03 * fs) : 0;
        double e = 0, env = 0;
        for (size_t i = mStart; i < tFade; i++) {
            e += h[i] * h[i];
            double g = std::exp(-k * double(i) / fs);
            env += g * g;
        }
        double A = env > 0 ? std::sqrt(e / env) : 0;
        std::mt19937 rng(p.seed);
        std::normal_distribution<double> g(0.0, 1.0);
        BiquadCascade air(butterworth(false, 2, std::min(8000.0, fs * 0.4), fs));
        for (size_t i = tFade; i < len; i++) {
            double w = i < tEnd ? double(i - tFade) / double(fadeLen) : 1.0;
            double noise = air.process(g(rng)) * 1.6;  // ~unit RMS after the low pass
            double v = A * std::exp(-k * double(i) / fs) * noise;
            h[i] = h[i] * (1.0 - w) + v * w;
        }
    }

    // Loudspeaker band limits.
    std::vector<Biquad> spk;
    if (p.speakerLowHz > 0) {
        auto hp = butterworth(true, 2, p.speakerLowHz, fs);
        spk.insert(spk.end(), hp.begin(), hp.end());
    }
    if (p.speakerHighHz > 0 && p.speakerHighHz < fs * 0.45) {
        auto lp = butterworth(false, 2, p.speakerHighHz, fs);
        spk.insert(spk.end(), lp.begin(), lp.end());
    }
    if (!spk.empty()) {
        BiquadCascade f(spk);
        f.process(h.data(), h.size());
    }
    return h;
}

std::vector<RoomMode> roomModes(const RoomSimParams& p, double fMax) {
    std::vector<RoomMode> out;
    const double c = speedOfSound();
    for (int nx = 0; nx < 40; nx++)
        for (int ny = 0; ny < 40; ny++)
            for (int nz = 0; nz < 40; nz++) {
                if (!nx && !ny && !nz) continue;
                double a = nx / p.length, b = ny / p.width, d = nz / p.height;
                double f = c / 2.0 * std::sqrt(a * a + b * b + d * d);
                if (f <= fMax) out.push_back({f, nx, ny, nz});
            }
    std::sort(out.begin(), out.end(), [](const RoomMode& x, const RoomMode& y) { return x.f < y.f; });
    return out;
}

}  // namespace eqm
