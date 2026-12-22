// Audio I/O. Backends: native PipeWire, PulseAudio (also served by pipewire-pulse), PortAudio
// (WASAPI on Windows, CoreAudio on macOS) and a simulated room for tests and demos.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace eqm::audio {

struct Device {
    std::string id;    // backend specific; "" = the default device
    std::string name;  // human readable
    int channels = 2;
    bool input = false;
    bool isDefault = false;
    bool monitor = false;  // input that captures what an output plays (PipeWire/Pulse monitors)
};

// Called from the audio thread with interleaved float frames.
using CaptureFn = std::function<void(const float* data, size_t frames, int channels)>;
using RenderFn = std::function<void(float* data, size_t frames, int channels)>;

class Stream {
public:
    virtual ~Stream() = default;
    virtual void stop() = 0;
    virtual int channels() const = 0;
    virtual double sampleRate() const = 0;
};

struct PlayRecRequest {
    std::string outDevice, inDevice;
    int sampleRate = 48000;
    int outChannels = 2, inChannels = 2;
    std::vector<std::vector<double>> play;  // [outChannel][frame], all the same length
    size_t recordFrames = 0;                // at least play length; recording starts before playback
};

struct PlayRecResult {
    std::vector<std::vector<float>> recorded;  // [inChannel][frame]
};

// Progress 0..1; return false to cancel.
using ProgressFn = std::function<bool(double)>;

class Backend {
public:
    virtual ~Backend() = default;
    virtual std::string name() const = 0;
    virtual std::vector<Device> devices(std::string& err) = 0;
    virtual std::unique_ptr<Stream> openCapture(const std::string& device, int rate, int channels, CaptureFn fn,
                                                std::string& err) = 0;
    virtual std::unique_ptr<Stream> openPlayback(const std::string& device, int rate, int channels, RenderFn fn,
                                                 std::string& err) = 0;
    // Simultaneous playback and recording. The default implementation starts a capture stream,
    // then a playback stream, and records until playback and the requested length are done.
    virtual bool playRecord(const PlayRecRequest& req, PlayRecResult& res, const ProgressFn& progress, std::string& err);
};

std::vector<std::string> backendNames();  // compiled in, preferred first; always ends with "sim"
// "auto" picks PipeWire when its daemon answers, then PulseAudio, then PortAudio.
std::unique_ptr<Backend> createBackend(const std::string& name, std::string& err);

// Backend factories (defined only when compiled in).
std::unique_ptr<Backend> makePipeWireBackend(std::string& err);
std::unique_ptr<Backend> makePulseBackend(std::string& err);
std::unique_ptr<Backend> makePortAudioBackend(std::string& err);

// Simulated devices: output 1 drives a loudspeaker in a simulated room picked up by input 1,
// output 2 is wired straight to input 2 (loopback). Outputs 3+ drive a second speaker position.
struct SimSettings {
    double latencyMs = 23.4;
    double noiseDbfs = -95;
    double distortion = 0.01;  // 2nd and 3rd harmonic coefficients of the speaker
    double gainDb = -6;
    double distanceScale = 1;
    bool realtime = false;     // pace streams in real time (always true for open* streams)
};
std::unique_ptr<Backend> makeSimBackend(const SimSettings& s = {});

}  // namespace eqm::audio
