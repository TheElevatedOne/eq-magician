// Rectangular room simulation: image source method for the early part (exact room modes and
// reflections) and an exponentially decaying diffuse tail with the Eyring reverberation time.
// Used by the room simulator window and by the simulated audio device (tests, demos).
#pragma once

#include <cstdint>
#include <vector>

namespace eqm {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};

struct RoomSimParams {
    double length = 5.2, width = 4.1, height = 2.6;  // metres (x, y, z)
    Vec3 source{0.6, 1.0, 1.0};
    Vec3 listener{3.2, 2.35, 1.2};
    double absorption = 0.25;     // average energy absorption coefficient of the surfaces
    double sampleRate = 48000;
    double lengthS = 1.0;         // length of the impulse response
    double imageSourceS = 0.25;   // the image source part covers this much, the rest is diffuse
    double speakerLowHz = 40;     // 2nd order high pass of the loudspeaker (0 = none)
    double speakerHighHz = 20000; // 2nd order low pass (0 = none)
    uint32_t seed = 1;
};

double speedOfSound();
double eyringRt60(const RoomSimParams& p);
// Impulse response, direct sound at sample index round(distance / c * fs). Amplitude 1/distance.
std::vector<double> roomImpulse(const RoomSimParams& p);
// Axial, tangential and oblique mode frequencies below fMax (sorted).
struct RoomMode {
    double f;
    int nx, ny, nz;
};
std::vector<RoomMode> roomModes(const RoomSimParams& p, double fMax);

}  // namespace eqm
