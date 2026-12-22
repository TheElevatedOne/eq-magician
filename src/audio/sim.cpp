// Simulated audio devices: a loudspeaker in a simulated room picked up by a microphone, plus an
// electrical loopback. Sweeps (playRecord) are computed offline in one go; streams run in real time
// through a partitioned convolver so the RTA, SPL meter and generator can be tried without hardware.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <tuple>

#include "audio.hpp"
#include "fft.hpp"
#include "roomsim.hpp"
#include "signal.hpp"

namespace eqm::audio {

namespace {

const char* kSimOut = "sim-out";
const char* kSimIn = "sim-in";

RoomSimParams roomFor(double fs, int speaker, double scale, double lengthS) {
    RoomSimParams p;
    p.sampleRate = fs;
    p.lengthS = lengthS;
    p.source.x *= scale;
    if (speaker == 1) {  // second speaker on the other side of the front wall
        p.source.y = p.width - p.source.y;
    }
    p.seed = uint32_t(7 + speaker);
    return p;
}

double shape(double x, double k) { return x + k * x * x + 0.5 * k * x * x * x; }

// Uniformly partitioned overlap-save convolver.
class Convolver {
public:
    Convolver(const std::vector<double>& ir, size_t block) : b_(block), n_(2 * block) {
        size_t parts = (ir.size() + b_ - 1) / b_;
        for (size_t p = 0; p < parts; p++) {
            std::vector<double> seg(n_, 0.0);
            for (size_t i = 0; i < b_ && p * b_ + i < ir.size(); i++) seg[i] = ir[p * b_ + i];
            H_.push_back(rfft(seg, n_));
        }
        X_.assign(parts, std::vector<cplx>(n_ / 2 + 1));
        prev_.assign(b_, 0.0);
    }
    // x and y hold one block.
    void process(const double* x, double* y) {
        std::vector<double> in(n_);
        std::copy(prev_.begin(), prev_.end(), in.begin());
        std::copy(x, x + b_, in.begin() + long(b_));
        std::copy(x, x + b_, prev_.begin());
        pos_ = (pos_ + X_.size() - 1) % X_.size();
        X_[pos_] = rfft(in, n_);
        std::vector<cplx> acc(n_ / 2 + 1);
        for (size_t p = 0; p < H_.size(); p++) {
            const auto& X = X_[(pos_ + p) % X_.size()];
            const auto& H = H_[p];
            for (size_t k = 0; k < acc.size(); k++) acc[k] += X[k] * H[k];
        }
        auto out = irfft(acc, n_);
        std::copy(out.begin() + long(b_), out.end(), y);
    }

private:
    size_t b_, n_;
    std::vector<std::vector<cplx>> H_, X_;
    std::vector<double> prev_;
    size_t pos_ = 0;
};

// What the virtual cable carries between the playback and the capture stream.
struct Bus {
    std::mutex m;
    std::deque<float> frames;  // interleaved, busChannels per frame
    int channels = 0;
    bool active = false;
};

class SimBackend;

class SimStream : public Stream {
public:
    SimStream(int rate, int ch) : rate_(rate), ch_(ch) {}
    ~SimStream() override { stop(); }
    void startThread(std::function<void()> body) { th_ = std::thread([this, body] { run(body); }); }
    void stop() override {
        stop_ = true;
        if (th_.joinable()) th_.join();
    }
    int channels() const override { return ch_; }
    double sampleRate() const override { return rate_; }
    bool stopping() const { return stop_; }

private:
    void run(const std::function<void()>& body) {
        const auto period = std::chrono::duration<double>(1024.0 / rate_);
        auto next = std::chrono::steady_clock::now();
        while (!stop_) {
            body();
            next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
            std::this_thread::sleep_until(next);
        }
    }
    int rate_, ch_;
    std::atomic<bool> stop_{false};
    std::thread th_;
};

class SimBackend : public Backend {
public:
    explicit SimBackend(const SimSettings& s) : s_(s) {}
    std::string name() const override { return "sim"; }

    std::vector<Device> devices(std::string&) override {
        return {{kSimOut, "Simulated output (1: speaker L, 2: loopback, 3: speaker R)", 3, false, true, false},
                {kSimIn, "Simulated input (1: measurement mic, 2: loopback)", 2, true, true, false}};
    }

    std::unique_ptr<Stream> openCapture(const std::string&, int rate, int channels, CaptureFn fn,
                                        std::string&) override {
        auto st = std::make_unique<SimStream>(rate, channels);
        auto ir = roomIr(rate, 0, 0.6);
        auto conv = std::make_shared<Convolver>(ir, 1024);
        auto delay = std::make_shared<std::deque<double>>(size_t(s_.latencyMs * rate / 1000.0), 0.0);
        auto rng = std::make_shared<std::mt19937>(99);
        double noise = dbToLin(s_.noiseDbfs), gain = dbToLin(s_.gainDb), k = s_.distortion;
        {
            std::lock_guard<std::mutex> lock(bus_.m);
            bus_.active = true;
            bus_.frames.clear();
        }
        st->startThread([this, fn, channels, conv, delay, rng, noise, gain, k] {
            const size_t B = 1024;
            std::vector<double> spk(B, 0.0), loop(B, 0.0), mic(B);
            {
                std::lock_guard<std::mutex> lock(bus_.m);
                int bc = bus_.channels;
                for (size_t i = 0; i < B && bc > 0 && bus_.frames.size() >= size_t(bc); i++) {
                    spk[i] = bus_.frames[0];
                    if (bc > 1) loop[i] = bus_.frames[1];
                    if (bc > 2) spk[i] += bus_.frames[2];
                    bus_.frames.erase(bus_.frames.begin(), bus_.frames.begin() + bc);
                }
            }
            for (auto& v : spk) v = shape(v, k);
            conv->process(spk.data(), mic.data());
            std::normal_distribution<double> g(0.0, 1.0);
            std::vector<float> out(B * size_t(channels), 0.0f);
            for (size_t i = 0; i < B; i++) {
                delay->push_back(mic[i] * gain + g(*rng) * noise);
                double m = delay->front();
                delay->pop_front();
                out[i * size_t(channels)] = float(m);
                if (channels > 1) out[i * size_t(channels) + 1] = float(loop[i]);
            }
            fn(out.data(), B, channels);
        });
        return st;
    }

    std::unique_ptr<Stream> openPlayback(const std::string&, int rate, int channels, RenderFn fn,
                                         std::string&) override {
        auto st = std::make_unique<SimStream>(rate, channels);
        {
            std::lock_guard<std::mutex> lock(bus_.m);
            bus_.channels = channels;
            bus_.frames.clear();
        }
        st->startThread([this, fn, channels] {
            const size_t B = 1024;
            std::vector<float> buf(B * size_t(channels));
            fn(buf.data(), B, channels);
            std::lock_guard<std::mutex> lock(bus_.m);
            if (!bus_.active) return;
            bus_.frames.insert(bus_.frames.end(), buf.begin(), buf.end());
            // Keep at most a second queued.
            size_t maxF = size_t(48000) * size_t(channels);
            if (bus_.frames.size() > maxF) bus_.frames.erase(bus_.frames.begin(), bus_.frames.end() - long(maxF));
        });
        return st;
    }

    // Offline: the whole sweep is played through the room at once.
    bool playRecord(const PlayRecRequest& req, PlayRecResult& res, const ProgressFn& progress, std::string& err) override {
        const double fs = req.sampleRate;
        const size_t len = std::max(req.recordFrames, req.play.empty() ? 0 : req.play[0].size());
        const size_t lat = size_t(s_.latencyMs * fs / 1000.0);
        std::vector<double> mic(len, 0.0), loop(len, 0.0);
        for (size_t c = 0; c < req.play.size(); c++) {
            if (c == 1) {
                for (size_t i = 0; i < req.play[c].size() && i + lat < len; i++) loop[i + lat] = req.play[c][i];
                continue;
            }
            if (c != 0 && c != 2) continue;
            bool silent = std::all_of(req.play[c].begin(), req.play[c].end(), [](double v) { return v == 0; });
            if (silent) continue;
            std::vector<double> x(req.play[c]);
            for (auto& v : x) v = shape(v, s_.distortion);
            auto y = convolve(x, roomIr(fs, c == 0 ? 0 : 1, 1.0));
            double g = dbToLin(s_.gainDb);
            for (size_t i = 0; i < y.size() && i + lat < len; i++) mic[i + lat] += y[i] * g;
        }
        std::mt19937 rng(1234);
        std::normal_distribution<double> g(0.0, 1.0);
        double noise = dbToLin(s_.noiseDbfs);
        int inCh = std::max(1, req.inChannels);
        res.recorded.assign(size_t(inCh), std::vector<float>(len, 0.0f));
        for (size_t i = 0; i < len; i++) {
            res.recorded[0][i] = float(mic[i] + g(rng) * noise);
            if (inCh > 1) res.recorded[1][i] = float(loop[i] + g(rng) * noise * 0.1);
        }
        if (progress && !progress(1.0)) {
            err = "cancelled";
            return false;
        }
        return true;
    }

private:
    std::vector<double> roomIr(double fs, int speaker, double lengthS) {
        std::lock_guard<std::mutex> lock(irMutex_);
        auto key = std::make_tuple(fs, speaker, lengthS);
        auto it = irs_.find(key);
        if (it != irs_.end()) return it->second;
        auto ir = roomImpulse(roomFor(fs, speaker, s_.distanceScale, lengthS));
        irs_[key] = ir;
        return ir;
    }

    SimSettings s_;
    Bus bus_;
    std::mutex irMutex_;
    std::map<std::tuple<double, int, double>, std::vector<double>> irs_;
};

}  // namespace

std::unique_ptr<Backend> makeSimBackend(const SimSettings& s) { return std::make_unique<SimBackend>(s); }

}  // namespace eqm::audio
