#include "measure.hpp"

#include <algorithm>

namespace eqm::audio {

bool runSweepMeasurement(Backend& b, const MeasureRequest& r, ProcessResult& out, const ProgressFn& progress,
                         std::string& err) {
    const auto& s = r.settings;
    int needOut = std::max({s.outChannel, s.timing != TimingRef::None ? s.refOutChannel : 0}) + 1;
    int needIn = 1;
    for (int ch : s.inputs) needIn = std::max(needIn, ch + 1);
    if (s.timing == TimingRef::Loopback) needIn = std::max(needIn, s.refInChannel + 1);
    if (needOut > r.outChannels) {
        err = "output channel " + std::to_string(needOut) + " is not available (the output has " +
              std::to_string(r.outChannels) + " channels)";
        return false;
    }
    if (needIn > r.inChannels) {
        err = "input channel " + std::to_string(needIn) + " is not available (the input has " +
              std::to_string(r.inChannels) + " channels)";
        return false;
    }
    Stimulus st = buildStimulus(s, r.outChannels);
    PlayRecRequest req;
    req.outDevice = r.outDevice;
    req.inDevice = r.inDevice;
    req.sampleRate = int(s.sweep.sampleRate);
    req.outChannels = r.outChannels;
    req.inChannels = r.inChannels;
    req.play = st.channels;
    req.recordFrames = st.recordFrames;
    PlayRecResult res;
    if (!b.playRecord(req, res, progress, err)) return false;
    if (!processSweepRecording(s, st, res.recorded, out, err)) return false;
    for (auto& m : out.measurements) {
        m.backend = b.name();
        m.inputDevice = r.inDevice;
        m.outputDevice = r.outDevice;
    }
    return true;
}

bool runSteppedMeasurement(Backend& b, const SteppedRequest& r, SteppedResult& out, const ProgressFn& progress,
                           std::string& err) {
    const auto& s = r.settings;
    if (!checkSteppedSettings(s, err)) return false;
    if (s.outChannel + 1 > r.outChannels) {
        err = "output channel " + std::to_string(s.outChannel + 1) + " is not available (the output has " +
              std::to_string(r.outChannels) + " channels)";
        return false;
    }
    if (s.inChannel + 1 > r.inChannels) {
        err = "input channel " + std::to_string(s.inChannel + 1) + " is not available (the input has " +
              std::to_string(r.inChannels) + " channels)";
        return false;
    }
    SteppedStimulus st = buildSteppedStimulus(s, r.outChannels);
    PlayRecRequest req;
    req.outDevice = r.outDevice;
    req.inDevice = r.inDevice;
    req.sampleRate = int(s.sampleRate);
    req.outChannels = r.outChannels;
    req.inChannels = r.inChannels;
    req.play = st.channels;
    req.recordFrames = st.recordFrames;
    PlayRecResult res;
    if (!b.playRecord(req, res, progress, err)) return false;
    if (res.recorded.size() <= size_t(s.inChannel)) {
        err = "the input delivered no channel " + std::to_string(s.inChannel + 1);
        return false;
    }
    return analyseStepped(s, st, res.recorded[size_t(s.inChannel)], out, err);
}

}  // namespace eqm::audio
