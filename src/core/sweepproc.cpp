#include "sweepproc.hpp"

#include <algorithm>
#include <cmath>

#include "fft.hpp"
#include "textutil.hpp"

namespace eqm {

const char* timingRefName(TimingRef t) {
    switch (t) {
        case TimingRef::None: return "none";
        case TimingRef::Loopback: return "loopback";
        case TimingRef::Acoustic: return "acoustic";
    }
    return "none";
}

bool timingRefFromName(const std::string& s, TimingRef& t) {
    for (TimingRef r : {TimingRef::None, TimingRef::Loopback, TimingRef::Acoustic})
        if (s == timingRefName(r)) {
            t = r;
            return true;
        }
    return false;
}

namespace {

constexpr double kLatencyMarginS = 0.5;  // recorded beyond the last sweep for output/input latency
constexpr size_t kChirpLen = 1 << 14;

SweepParams chirpParams(const SweepMeasureSettings& s) {
    SweepParams c = s.sweep;
    c.fStart = 2000;
    c.fEnd = std::min(20000.0, s.sweep.sampleRate * 0.45);
    c.length = kChirpLen;
    return c;
}

}  // namespace

Stimulus buildStimulus(const SweepMeasureSettings& s, int outChannels) {
    Stimulus st;
    const double fs = s.sweep.sampleRate;
    st.sweep = logSweep(s.sweep);
    const size_t S = st.sweep.size();
    const size_t tail = size_t(s.tailS * fs);
    const size_t pre = size_t(s.preRollS * fs);
    st.period = S + tail;
    const int reps = std::max(1, s.repetitions);
    if (s.timing == TimingRef::Acoustic) {
        st.refChirp = logSweep(chirpParams(s));
        st.refStart = pre;
        st.sweepStart = pre + st.refChirp.size() + size_t(0.5 * fs);
    } else {
        st.sweepStart = pre;
    }
    const size_t total = st.sweepStart + size_t(reps) * st.period;
    st.recordFrames = total + size_t(kLatencyMarginS * fs);
    st.channels.assign(size_t(std::max(1, outChannels)), std::vector<double>(total, 0.0));
    auto put = [&](int ch, const std::vector<double>& sig, size_t at) {
        if (ch < 0 || ch >= int(st.channels.size())) return;
        auto& c = st.channels[size_t(ch)];
        for (size_t i = 0; i < sig.size() && at + i < c.size(); i++) c[at + i] += sig[i];
    };
    for (int r = 0; r < reps; r++) {
        size_t at = st.sweepStart + size_t(r) * st.period;
        put(s.outChannel, st.sweep, at);
        if (s.timing == TimingRef::Loopback && s.loopbackPlaysSweep && s.refOutChannel != s.outChannel)
            put(s.refOutChannel, st.sweep, at);
    }
    if (s.timing == TimingRef::Acoustic) put(s.refOutChannel, st.refChirp, st.refStart);
    return st;
}

std::vector<double> deconvolve(const std::vector<double>& rec, const std::vector<double>& played, double fs,
                               double f1, double f2) {
    size_t n = nextPow2(std::max(rec.size(), played.size()));
    auto R = rfft(rec, n);
    auto S = rfft(played, n);
    double maxS2 = 0;
    for (const auto& v : S) maxS2 = std::max(maxS2, std::norm(v));
    const double df = fs / double(n);
    for (size_t k = 0; k < R.size(); k++) {
        double f = double(k) * df;
        double outside = 0;  // octaves outside the band
        if (f < f1) outside = f > 0 ? std::log2(f1 / f) : 10.0;
        if (f > f2) outside = std::log2(f / f2);
        double ramp = std::min(1.0, std::pow(outside / 0.5, 2.0));
        double eps = maxS2 * (1e-9 + ramp);
        R[k] = R[k] * std::conj(S[k]) / (std::norm(S[k]) + eps);
    }
    return irfft(R, n);
}

namespace {

size_t argMaxAbs(const std::vector<double>& h) {
    size_t b = 0;
    double v = -1;
    for (size_t i = 0; i < h.size(); i++)
        if (std::fabs(h[i]) > v) {
            v = std::fabs(h[i]);
            b = i;
        }
    return b;
}

// Average the repetitions: one sweep period starting at 0 plus the latency margin.
std::vector<double> syncAverage(const std::vector<float>& rec, const Stimulus& st, int reps, double fs) {
    size_t len = st.sweepStart + st.period + size_t(kLatencyMarginS * fs);
    std::vector<double> out(len, 0.0);
    std::vector<int> count(len, 0);
    for (int r = 0; r < reps; r++) {
        size_t off = size_t(r) * st.period;
        for (size_t i = 0; i < len && off + i < rec.size(); i++) {
            out[i] += rec[off + i];
            count[i]++;
        }
    }
    for (size_t i = 0; i < len; i++)
        if (count[i]) out[i] /= count[i];
    return out;
}

}  // namespace

bool processSweepRecording(const SweepMeasureSettings& s, const Stimulus& st,
                           const std::vector<std::vector<float>>& recorded, ProcessResult& out, std::string& err) {
    const double fs = s.sweep.sampleRate;
    const int reps = std::max(1, s.repetitions);
    out = ProcessResult{};
    out.peakDbfs.resize(recorded.size(), -300.0);
    for (size_t c = 0; c < recorded.size(); c++) {
        float pk = 0;
        for (float v : recorded[c]) pk = std::max(pk, std::fabs(v));
        out.peakDbfs[c] = linToDb(pk, -300.0);
        if (pk >= 0.999f) out.clipped = true;
    }
    auto channelOk = [&](int ch) { return ch >= 0 && ch < int(recorded.size()) && !recorded[size_t(ch)].empty(); };
    for (int ch : s.inputs)
        if (!channelOk(ch)) {
            err = "input channel " + std::to_string(ch + 1) + " was not recorded";
            return false;
        }

    // What was played on the measurement channel, one period, at the same position as in the averaged recording.
    std::vector<double> played(st.sweepStart + st.period + size_t(kLatencyMarginS * fs), 0.0);
    std::copy(st.sweep.begin(), st.sweep.end(), played.begin() + long(st.sweepStart));
    const double f1 = s.sweep.fStart, f2 = std::min(s.sweep.fEnd, fs * 0.5);

    long refT0 = -1;
    if (s.timing == TimingRef::Loopback) {
        if (!channelOk(s.refInChannel)) {
            err = "loopback timing reference: input channel " + std::to_string(s.refInChannel + 1) + " was not recorded";
            return false;
        }
        auto hr = deconvolve(syncAverage(recorded[size_t(s.refInChannel)], st, reps, fs), played, fs, f1, f2);
        refT0 = long(argMaxAbs(hr));
        double pk = std::fabs(hr[size_t(refT0)]);
        if (pk < 1e-3) out.warning = "the loopback reference channel carries almost no signal; check the loopback cable";
    }

    const size_t lead = size_t((harmonicLead(s.sweep, std::max(2, s.harmonics + 1)) + 0.05) * fs);
    const size_t post = size_t(s.tailS * fs) + size_t(0.05 * fs);
    for (size_t ii = 0; ii < s.inputs.size(); ii++) {
        int ch = s.inputs[ii];
        auto avg = syncAverage(recorded[size_t(ch)], st, reps, fs);
        auto h = deconvolve(avg, played, fs, f1, f2);
        const long n = long(h.size());
        long peak = long(argMaxAbs(h));
        long t0 = peak;
        if (s.timing == TimingRef::Loopback) t0 = refT0;
        if (s.timing == TimingRef::Acoustic) {
            // Arrival of the reference chirp at this microphone, from the recording before the sweep.
            const auto& rec = recorded[size_t(ch)];
            size_t len = std::min(rec.size(), st.sweepStart);
            std::vector<double> r(rec.begin(), rec.begin() + long(len));
            std::vector<double> pc(len, 0.0);
            for (size_t i = 0; i < st.refChirp.size() && st.refStart + i < len; i++) pc[st.refStart + i] = st.refChirp[i];
            SweepParams cp = chirpParams(s);
            auto hc = deconvolve(r, pc, fs, cp.fStart, cp.fEnd);
            long p = long(argMaxAbs(hc));
            // Indices beyond the half of the buffer are negative times.
            if (p > long(hc.size()) / 2) p -= long(hc.size());
            t0 = p;
            if (std::fabs(hc[size_t((p + long(hc.size())) % long(hc.size()))]) < 1e-4 && out.warning.empty())
                out.warning = "the acoustic timing reference was not heard; check the reference output channel";
        }
        long dPeak = peak - t0;
        if (dPeak > n / 2) dPeak -= n;
        if (dPeak < -n / 2) dPeak += n;
        size_t pre = std::min(lead, size_t(n / 2));
        size_t total = std::min(size_t(n), pre + post + size_t(std::labs(dPeak)));
        Measurement m;
        m.date = nowIso();
        m.sampleRate = fs;
        m.ir.resize(total);
        for (size_t i = 0; i < total; i++) {
            long idx = ((t0 - long(pre) + long(i)) % n + n) % n;
            m.ir[i] = float(h[size_t(idx)]);
        }
        m.t0 = pre;
        m.hasSweep = true;
        m.sweep = s.sweep;
        m.splCalibrated = !std::isnan(s.inputCalDb);
        m.levelOffsetDb = s.sweep.levelDbfs + (m.splCalibrated ? s.inputCalDb : 0.0);
        m.window = s.window;
        m.window.refMs = double(dPeak) * 1000.0 / fs;
        m.micCal = s.micCal;
        m.cardCal = s.cardCal;
        m.inputChannel = ch;
        m.outputChannel = s.outChannel;
        out.measurements.push_back(std::move(m));
        if (out.peakDbfs[size_t(ch)] < -60 && out.warning.empty())
            out.warning = "input " + std::to_string(ch + 1) + " peaked at " +
                          formatDouble(out.peakDbfs[size_t(ch)], 3) + " dBFS; is the microphone connected?";
    }
    if (out.clipped && out.warning.empty()) out.warning = "the input clipped; lower the output level or input gain";
    return true;
}

}  // namespace eqm
