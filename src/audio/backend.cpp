#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "audio.hpp"

namespace eqm::audio {

std::vector<std::string> backendNames() {
    std::vector<std::string> n;
#ifdef EQM_HAVE_PIPEWIRE
    n.push_back("pipewire");
#endif
#ifdef EQM_HAVE_PULSE
    n.push_back("pulse");
#endif
#ifdef EQM_HAVE_PORTAUDIO
    n.push_back("portaudio");
#endif
    n.push_back("sim");
    return n;
}

std::unique_ptr<Backend> createBackend(const std::string& name, std::string& err) {
    std::string e;
    if (name == "sim") return makeSimBackend();
#ifdef EQM_HAVE_PIPEWIRE
    if (name == "pipewire" || name == "auto") {
        auto b = makePipeWireBackend(e);
        if (b || name != "auto") {
            err = e;
            return b;
        }
    }
#endif
#ifdef EQM_HAVE_PULSE
    if (name == "pulse" || name == "auto") {
        auto b = makePulseBackend(e);
        if (b || name != "auto") {
            err = e;
            return b;
        }
    }
#endif
#ifdef EQM_HAVE_PORTAUDIO
    if (name == "portaudio" || name == "auto") {
        auto b = makePortAudioBackend(e);
        if (b || name != "auto") {
            err = e;
            return b;
        }
    }
#endif
    err = name == "auto" ? "no audio backend could connect" + (e.empty() ? std::string() : ": " + e)
                         : "audio backend \"" + name + "\" is not available in this build";
    return nullptr;
}

bool Backend::playRecord(const PlayRecRequest& req, PlayRecResult& res, const ProgressFn& progress, std::string& err) {
    err.clear();
    const int inCh = std::max(1, req.inChannels), outCh = std::max(1, req.outChannels);
    const size_t playLen = req.play.empty() ? 0 : req.play[0].size();
    const size_t recordFrames = std::max(req.recordFrames, playLen);
    const size_t capacity = recordFrames + size_t(req.sampleRate) * 10;

    struct Shared {
        std::vector<float> rec;
        std::atomic<size_t> recFrames{0};
        std::atomic<long> playStart{-1};
        std::atomic<bool> playDone{false};
        size_t playPos = 0;
    } sh;
    sh.rec.resize(capacity * size_t(inCh));

    auto cap = openCapture(
        req.inDevice, req.sampleRate, inCh,
        [&sh, capacity, inCh](const float* d, size_t frames, int ch) {
            size_t have = sh.recFrames.load(std::memory_order_relaxed);
            size_t n = std::min(frames, capacity - have);
            for (size_t i = 0; i < n; i++)
                for (int c = 0; c < inCh; c++)
                    sh.rec[(have + i) * size_t(inCh) + size_t(c)] = c < ch ? d[i * size_t(ch) + size_t(c)] : 0.0f;
            sh.recFrames.store(have + n, std::memory_order_release);
        },
        err);
    if (!cap) return false;

    // Wait for the capture stream to deliver data before starting playback.
    auto t0 = std::chrono::steady_clock::now();
    while (sh.recFrames.load() == 0) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) {
            err = "the input device delivers no audio";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    auto play = openPlayback(
        req.outDevice, req.sampleRate, outCh,
        [&sh, &req, playLen, outCh](float* d, size_t frames, int ch) {
            if (sh.playStart.load(std::memory_order_relaxed) < 0)
                sh.playStart.store(long(sh.recFrames.load(std::memory_order_acquire)));
            for (size_t i = 0; i < frames; i++) {
                size_t p = sh.playPos + i;
                for (int c = 0; c < ch; c++) {
                    float v = 0;
                    if (c < outCh && size_t(c) < req.play.size() && p < playLen) v = float(req.play[size_t(c)][p]);
                    d[i * size_t(ch) + size_t(c)] = v;
                }
            }
            sh.playPos += frames;
            if (sh.playPos >= playLen) sh.playDone.store(true);
        },
        err);
    if (!play) {
        cap->stop();
        return false;
    }

    size_t lastFrames = 0;
    auto lastChange = std::chrono::steady_clock::now();
    bool cancelled = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        long ps = sh.playStart.load();
        size_t have = sh.recFrames.load();
        size_t target = ps < 0 ? capacity : size_t(ps) + recordFrames;
        if (have != lastFrames) {
            lastFrames = have;
            lastChange = std::chrono::steady_clock::now();
        } else if (std::chrono::steady_clock::now() - lastChange > std::chrono::seconds(3)) {
            err = "the audio device stalled";
            break;
        }
        if (progress && ps >= 0 && !progress(std::min(1.0, double(have - size_t(ps)) / double(recordFrames)))) {
            cancelled = true;
            err = "cancelled";
            break;
        }
        if (ps >= 0 && have >= target && sh.playDone.load()) break;
        if (have >= capacity) {
            err = "recording buffer overflow";
            break;
        }
    }
    play->stop();
    cap->stop();
    if (!err.empty() || cancelled) return false;
    size_t start = size_t(sh.playStart.load());
    res.recorded.assign(size_t(inCh), std::vector<float>(recordFrames));
    for (size_t i = 0; i < recordFrames; i++)
        for (int c = 0; c < inCh; c++) res.recorded[size_t(c)][i] = sh.rec[(start + i) * size_t(inCh) + size_t(c)];
    return true;
}

}  // namespace eqm::audio
