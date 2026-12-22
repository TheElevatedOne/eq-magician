// Running a sweep measurement on a backend: stimulus, play/record, impulse responses.
#pragma once

#include <string>

#include "audio.hpp"
#include "stepped.hpp"
#include "sweepproc.hpp"

namespace eqm::audio {

struct MeasureRequest {
    std::string outDevice, inDevice;
    int outChannels = 2, inChannels = 2;
    SweepMeasureSettings settings;
};

bool runSweepMeasurement(Backend& b, const MeasureRequest& r, ProcessResult& out, const ProgressFn& progress,
                         std::string& err);

struct SteppedRequest {
    std::string outDevice, inDevice;
    int outChannels = 2, inChannels = 2;
    SteppedSettings settings;
};

// Plays the tones of a stepped-sine run and analyses each one (see stepped.hpp).
bool runSteppedMeasurement(Backend& b, const SteppedRequest& r, SteppedResult& out, const ProgressFn& progress,
                           std::string& err);

}  // namespace eqm::audio
