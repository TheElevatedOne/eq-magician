// PortAudio backend: WASAPI/ASIO/MME on Windows, CoreAudio on macOS (and ALSA/JACK on Linux).
#include <portaudio.h>

#include <mutex>

#include "audio.hpp"

namespace eqm::audio {

namespace {

std::mutex gPaMutex;
int gPaUsers = 0;

bool paAcquire(std::string& err) {
    std::lock_guard<std::mutex> lock(gPaMutex);
    if (gPaUsers == 0) {
        PaError e = Pa_Initialize();
        if (e != paNoError) {
            err = std::string("PortAudio: ") + Pa_GetErrorText(e);
            return false;
        }
    }
    gPaUsers++;
    return true;
}

void paRelease() {
    std::lock_guard<std::mutex> lock(gPaMutex);
    if (--gPaUsers == 0) Pa_Terminate();
}

std::string deviceId(PaDeviceIndex i) {
    const PaDeviceInfo* d = Pa_GetDeviceInfo(i);
    const PaHostApiInfo* h = d ? Pa_GetHostApiInfo(d->hostApi) : nullptr;
    return std::string(h ? h->name : "?") + ": " + (d ? d->name : "?");
}

PaDeviceIndex findDevice(const std::string& id, bool input) {
    if (id.empty()) return input ? Pa_GetDefaultInputDevice() : Pa_GetDefaultOutputDevice();
    for (PaDeviceIndex i = 0; i < Pa_GetDeviceCount(); i++)
        if (deviceId(i) == id) return i;
    return paNoDevice;
}

class PaStreamImpl : public Stream {
public:
    PaStreamImpl(bool playback, int rate, int ch) : playback_(playback), rate_(rate), ch_(ch) {}
    ~PaStreamImpl() override { stop(); }

    bool start(const std::string& device, CaptureFn cap, RenderFn ren, std::string& err) {
        cap_ = std::move(cap);
        ren_ = std::move(ren);
        if (!paAcquire(err)) return false;
        acquired_ = true;
        PaDeviceIndex dev = findDevice(device, !playback_);
        if (dev == paNoDevice) {
            err = "PortAudio: device not found: " + (device.empty() ? std::string("default") : device);
            return false;
        }
        const PaDeviceInfo* info = Pa_GetDeviceInfo(dev);
        PaStreamParameters p{};
        p.device = dev;
        p.channelCount = ch_;
        p.sampleFormat = paFloat32;
        p.suggestedLatency = playback_ ? info->defaultLowOutputLatency : info->defaultLowInputLatency;
        PaError e = Pa_OpenStream(&s_, playback_ ? nullptr : &p, playback_ ? &p : nullptr, rate_,
                                  paFramesPerBufferUnspecified, paNoFlag, &PaStreamImpl::callback, this);
        if (e != paNoError) {
            err = std::string("PortAudio: ") + Pa_GetErrorText(e);
            s_ = nullptr;
            return false;
        }
        e = Pa_StartStream(s_);
        if (e != paNoError) {
            err = std::string("PortAudio: ") + Pa_GetErrorText(e);
            return false;
        }
        return true;
    }

    void stop() override {
        if (s_) {
            Pa_StopStream(s_);
            Pa_CloseStream(s_);
            s_ = nullptr;
        }
        if (acquired_) {
            paRelease();
            acquired_ = false;
        }
    }

    int channels() const override { return ch_; }
    double sampleRate() const override { return rate_; }

private:
    static int callback(const void* in, void* out, unsigned long frames, const PaStreamCallbackTimeInfo*,
                        PaStreamCallbackFlags, void* user) {
        auto* s = static_cast<PaStreamImpl*>(user);
        if (s->playback_ && out) {
            if (s->ren_) s->ren_(static_cast<float*>(out), frames, s->ch_);
        } else if (in && s->cap_) {
            s->cap_(static_cast<const float*>(in), frames, s->ch_);
        }
        return paContinue;
    }

    bool playback_;
    int rate_, ch_;
    PaStream* s_ = nullptr;
    bool acquired_ = false;
    CaptureFn cap_;
    RenderFn ren_;
};

class PortAudioBackend : public Backend {
public:
    PortAudioBackend() = default;
    ~PortAudioBackend() override = default;
    std::string name() const override { return "portaudio"; }

    std::vector<Device> devices(std::string& err) override {
        std::vector<Device> out;
        if (!paAcquire(err)) return out;
        out.push_back({"", "Default output", 2, false, false, false});
        out.push_back({"", "Default input", 2, true, false, false});
        PaDeviceIndex di = Pa_GetDefaultInputDevice(), dout = Pa_GetDefaultOutputDevice();
        for (PaDeviceIndex i = 0; i < Pa_GetDeviceCount(); i++) {
            const PaDeviceInfo* d = Pa_GetDeviceInfo(i);
            if (!d) continue;
            if (d->maxOutputChannels > 0) {
                out.push_back({deviceId(i), deviceId(i), d->maxOutputChannels, false, i == dout, false});
                if (i == dout) out[0].channels = d->maxOutputChannels;
            }
            if (d->maxInputChannels > 0) {
                out.push_back({deviceId(i), deviceId(i), d->maxInputChannels, true, i == di, false});
                if (i == di) out[1].channels = d->maxInputChannels;
            }
        }
        paRelease();
        return out;
    }

    std::unique_ptr<Stream> openCapture(const std::string& device, int rate, int channels, CaptureFn fn,
                                        std::string& err) override {
        auto s = std::make_unique<PaStreamImpl>(false, rate, channels);
        if (!s->start(device, std::move(fn), nullptr, err)) return nullptr;
        return s;
    }

    std::unique_ptr<Stream> openPlayback(const std::string& device, int rate, int channels, RenderFn fn,
                                         std::string& err) override {
        auto s = std::make_unique<PaStreamImpl>(true, rate, channels);
        if (!s->start(device, nullptr, std::move(fn), err)) return nullptr;
        return s;
    }
};

}  // namespace

std::unique_ptr<Backend> makePortAudioBackend(std::string& err) {
    if (!paAcquire(err)) return nullptr;
    paRelease();
    return std::make_unique<PortAudioBackend>();
}

}  // namespace eqm::audio
