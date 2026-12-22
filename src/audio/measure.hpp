// Running a sweep measurement on a backend: stimulus, play/record, impulse responses.
#pragma once

#include <string>

#include "audio.hpp"
#include "sweepproc.hpp"

namespace eqm::audio {

struct MeasureRequest {
    std::string outDevice, inDevice;
    int outChannels = 2, inChannels = 2;
    SweepMeasureSettings settings;
};

bool runSweepMeasurement(Backend& b, const MeasureRequest& r, ProcessResult& out, const ProgressFn& progress,
                         std::string& err);

}  // namespace eqm::audio
