// Unit tests for the measurement and analysis engine (no audio hardware involved).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "stepped.hpp"
#include "analysis.hpp"
#include "arith.hpp"
#include "audio.hpp"
#include "autoeq.hpp"
#include "calibration.hpp"
#include "decay.hpp"
#include "distortion.hpp"
#include "fft.hpp"
#include "headphones.hpp"
#include "filters.hpp"
#include "io.hpp"
#include "measure.hpp"
#include "roomsim.hpp"
#include "rta.hpp"
#include "sweepproc.hpp"
#include "fetch.hpp"
#include "textutil.hpp"

using namespace eqm;

namespace {

int gFailures = 0, gChecks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        gChecks++;                                                               \
        if (!(cond)) {                                                           \
            gFailures++;                                                         \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                        \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                         \
    do {                                                                                              \
        gChecks++;                                                                                    \
        double va = (a), vb = (b);                                                                    \
        if (!(std::fabs(va - vb) <= (tol))) {                                                         \
            gFailures++;                                                                              \
            std::printf("  FAIL %s:%d: %s = %g, expected %g +/- %g\n", __FILE__, __LINE__, #a, va, vb, \
                        double(tol));                                                                 \
        }                                                                                             \
    } while (0)

struct Test {
    const char* name;
    std::function<void()> fn;
};
std::vector<Test>& tests() {
    static std::vector<Test> t;
    return t;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { tests().push_back({n, std::move(f)}); }
};
#define TEST(name)                     \
    void name();                       \
    Reg reg_##name(#name, name);       \
    void name()

double dbAt(const FreqResponse& r, double f) {
    size_t best = 0;
    for (size_t i = 0; i < r.f.size(); i++)
        if (std::fabs(std::log(r.f[i] / f)) < std::fabs(std::log(r.f[best] / f))) best = i;
    return r.db[best];
}

Measurement measurementFromIr(const std::vector<double>& h, size_t t0, double fs) {
    Measurement m;
    m.sampleRate = fs;
    m.ir.assign(h.begin(), h.end());
    m.t0 = t0;
    m.window.leftMs = double(t0) * 1000.0 / fs;
    m.window.rightMs = double(h.size() - t0 - 1) * 1000.0 / fs;
    m.window.leftShape = m.window.rightShape = WindowShape::Rectangular;
    return m;
}

TEST(fftRoundTrip) {
    std::vector<double> x(1000);
    for (size_t i = 0; i < x.size(); i++) x[i] = std::sin(0.1 * double(i)) + 0.3 * std::cos(0.37 * double(i));
    auto X = rfft(x, 1024);
    auto y = irfft(X, 1024);
    double err = 0;
    for (size_t i = 0; i < x.size(); i++) err = std::max(err, std::fabs(x[i] - y[i]));
    CHECK(err < 1e-12);
    CHECK(goodFftSize(1000) == 1000);
    CHECK(goodFftSize(1001) == 1024);
    CHECK(nextPow2(1025) == 2048);
}

TEST(biquads) {
    const double fs = 48000;
    Biquad pk = designBiquad({FilterType::PK, true, 1000, 6, 2}, fs);
    CHECK_NEAR(20 * std::log10(std::abs(pk.response(1000, fs))), 6.0, 1e-6);
    CHECK_NEAR(20 * std::log10(std::abs(pk.response(20, fs))), 0.0, 0.01);
    auto bw = butterworth(false, 4, 1000, fs);
    CHECK_NEAR(20 * std::log10(std::abs(cascadeResponse(bw, 1000, fs))), -3.0103, 0.01);
    auto lr = linkwitzRiley(true, 4, 1000, fs);
    CHECK_NEAR(20 * std::log10(std::abs(cascadeResponse(lr, 1000, fs))), -6.0206, 0.01);
    Biquad ls = designBiquad({FilterType::LS, true, 100, -6, 0.707}, fs);
    CHECK_NEAR(20 * std::log10(std::abs(ls.response(10, fs))), -6.0, 0.1);
}

TEST(weighting) {
    CHECK_NEAR(weightingDb(Weighting::A, 1000), 0.0, 0.01);
    CHECK_NEAR(weightingDb(Weighting::A, 100), -19.1, 0.1);
    CHECK_NEAR(weightingDb(Weighting::A, 10000), -2.5, 0.1);
    CHECK_NEAR(weightingDb(Weighting::C, 31.5), -3.0, 0.1);
    auto a = weightingFilter(Weighting::A, 48000);
    // The bilinear filter tracks the analog curve closely below a few kHz.
    auto withGain = [&](double f) {
        auto b = weightingFilter(Weighting::A, 48000);
        std::vector<double> x(48000);
        for (size_t i = 0; i < x.size(); i++) x[i] = std::sin(2 * M_PI * f * double(i) / 48000);
        b.process(x.data(), x.size());
        double rms = 0;
        for (size_t i = 24000; i < x.size(); i++) rms += x[i] * x[i];
        return 10 * std::log10(rms / 24000 * 2);
    };
    CHECK_NEAR(withGain(100), weightingDb(Weighting::A, 100), 0.2);
    CHECK_NEAR(withGain(4000), weightingDb(Weighting::A, 4000), 0.3);
}

TEST(deconvolutionRecoversImpulse) {
    SweepParams p;
    p.sampleRate = 48000;
    p.fStart = 10;
    p.fEnd = 24000;
    p.length = 1 << 16;
    p.levelDbfs = -6;
    auto s = logSweep(p);
    std::vector<double> h(4000, 0.0);
    h[100] = 1.0;
    h[400] = -0.5;
    auto rec = convolve(s, h);
    rec.resize(s.size() + 20000, 0.0);
    std::vector<double> played(rec.size(), 0.0);
    std::copy(s.begin(), s.end(), played.begin());
    auto ir = deconvolve(rec, played, 48000, p.fStart, p.fEnd);
    CHECK_NEAR(ir[100], 1.0, 0.03);
    CHECK_NEAR(ir[400], -0.5, 0.03);
    // In band the response is flat.
    Measurement m = measurementFromIr(std::vector<double>(ir.begin(), ir.begin() + 8000), 0, 48000);
    m.window.rightMs = 3;
    m.window.leftMs = 0;
    m.window.refMs = 100 * 1000.0 / 48000;
    FrOptions o;
    o.smoothing = {SmoothingType::Fraction, 1.0 / 3};
    // A single impulse (window covers only the first arrival).
    m.window.rightMs = 4;  // up to sample ~290, before the reflection
    m.window.rightShape = WindowShape::Tukey25;
    auto r = frequencyResponse(m, o);
    CHECK_NEAR(dbAt(r, 1000), 0.0, 0.1);
    CHECK_NEAR(dbAt(r, 10000), 0.0, 0.1);
    CHECK_NEAR(dbAt(r, 20000), 0.0, 0.3);
}

TEST(smoothingFlat) {
    Spectrum s;
    s.fs = 48000;
    s.n = 65536;
    s.H.assign(s.n / 2 + 1, cplx(1.0, 0));
    s.Ht.assign(s.n / 2 + 1, cplx(0, 0));
    for (const auto& name : smoothingChoices()) {
        Smoothing sm;
        CHECK(parseSmoothing(name, sm));
        FrOptions o;
        o.smoothing = sm;
        o.f1 = 20;
        auto r = frequencyResponse(s, o);
        double worst = 0;
        for (double d : r.db) worst = std::max(worst, std::fabs(d));
        CHECK(worst < 1e-6);
    }
}

TEST(groupDelayOfDelay) {
    const double fs = 48000;
    std::vector<double> h(4800, 0.0);
    h[480] = 1.0;  // 10 ms after t0
    Measurement m = measurementFromIr(h, 0, fs);
    FrOptions o;
    o.minPhase = true;
    o.f1 = 100;
    auto r = frequencyResponse(m, o);
    CHECK_NEAR(r.gdMs[r.gdMs.size() / 2], 10.0, 0.01);
    CHECK_NEAR(r.excessGdMs[r.excessGdMs.size() / 2], 10.0, 0.05);
}

TEST(sweepMeasurementPipeline) {
    // Simulated room with a loopback timing reference: the IR peak lands at the acoustic delay.
    auto b = audio::makeSimBackend();
    audio::MeasureRequest r;
    r.outDevice = "sim-out";
    r.inDevice = "sim-in";
    r.settings.sweep.length = 1 << 17;
    r.settings.timing = TimingRef::Loopback;
    ProcessResult res;
    std::string err;
    CHECK(audio::runSweepMeasurement(*b, r, res, nullptr, err));
    CHECK(err.empty());
    CHECK(res.measurements.size() == 1);
    if (res.measurements.empty()) return;
    const Measurement& m = res.measurements[0];
    RoomSimParams p;
    double dx = p.source.x - p.listener.x, dy = p.source.y - p.listener.y, dz = p.source.z - p.listener.z;
    double expectMs = std::sqrt(dx * dx + dy * dy + dz * dz) / speedOfSound() * 1000.0;
    CHECK_NEAR(m.window.refMs, expectMs, 0.15);
    // Without a reference t0 is the peak.
    r.settings.timing = TimingRef::None;
    CHECK(audio::runSweepMeasurement(*b, r, res, nullptr, err));
    CHECK_NEAR(res.measurements[0].window.refMs, 0.0, 1e-9);
    // Acoustic reference on output 3 (the second speaker).
    r.outChannels = 3;
    r.settings.timing = TimingRef::Acoustic;
    r.settings.refOutChannel = 2;
    CHECK(audio::runSweepMeasurement(*b, r, res, nullptr, err));
    if (!res.measurements.empty()) CHECK(std::fabs(res.measurements[0].window.refMs) < 5.0);
}

TEST(harmonicDistortionLevels) {
    // y = x + k x^2: second harmonic at k*A/2 relative to the fundamental.
    SweepMeasureSettings s;
    s.sweep.length = 1 << 17;
    s.sweep.levelDbfs = -6;
    s.tailS = 0.5;
    Stimulus st = buildStimulus(s, 1);
    const double k = 0.02, A = dbToLin(-6);
    std::vector<std::vector<float>> rec(1, std::vector<float>(st.recordFrames, 0.0f));
    for (size_t i = 0; i < st.channels[0].size(); i++) {
        double x = st.channels[0][i];
        rec[0][i + 100] = float(x + k * x * x);
    }
    ProcessResult res;
    std::string err;
    CHECK(processSweepRecording(s, st, rec, res, err));
    auto d = harmonicDistortion(res.measurements[0], 5, {SmoothingType::Fraction, 1.0 / 3}, 100, 5000, 12);
    double expect = 20 * std::log10(k * A / 2);
    size_t i1k = 0;
    for (size_t i = 0; i < d.f.size(); i++)
        if (std::fabs(d.f[i] - 1000) < std::fabs(d.f[i1k] - 1000)) i1k = i;
    CHECK_NEAR(d.harmonicDb[0][i1k] - d.fundamentalDb[i1k], expect, 0.5);
    CHECK(d.harmonicDb[1][i1k] - d.fundamentalDb[i1k] < expect - 30);  // no third harmonic
    CHECK_NEAR(d.thdPct[i1k], 100 * k * A / 2, 0.02);
}

TEST(steppedSineGrid) {
    SteppedSettings s;
    auto f = steppedFrequencies(s);
    CHECK(f.size() == 31);   // 20 Hz to 20 kHz, 3 per octave: 29.9 intervals, plus the end frequency itself
    CHECK_NEAR(f.front(), 20.0, 1e-9);
    CHECK_NEAR(f[3], 40.0, 1e-9);
    CHECK_NEAR(f.back(), 20000.0, 1e-9);
    s.sampleRate = 22050;    // the top is limited to 0.45 of the sample rate
    CHECK_NEAR(steppedFrequencies(s).back(), 22050 * 0.45, 1e-9);
    s = SteppedSettings();
    s.fStart = 1000; s.fEnd = 1000;
    CHECK(steppedFrequencies(s).size() == 1);
    s.levelSweep = true; s.levelStartDbfs = -30; s.levelDbfs = -3; s.levelStepDb = 6;
    auto l = steppedLevels(s);
    CHECK(l.size() == 5);
    CHECK_NEAR(l.front(), -27.0, 1e-9);   // counted down from the top level, which is always played
    CHECK_NEAR(l.back(), -3.0, 1e-9);

    std::string err;
    CHECK(checkSteppedSettings(SteppedSettings(), err));
    SteppedSettings bad;
    bad.levelDbfs = 3; CHECK(!checkSteppedSettings(bad, err));
    bad = SteppedSettings(); bad.fEnd = 10; err.clear(); CHECK(!checkSteppedSettings(bad, err));
    bad = SteppedSettings(); bad.maxOrder = 1; err.clear(); CHECK(!checkSteppedSettings(bad, err));
    bad = SteppedSettings(); bad.levelSweep = true; bad.levelStartDbfs = 0; bad.levelDbfs = -10; err.clear();
    CHECK(!checkSteppedSettings(bad, err));

    // Low tones are held for minCycles cycles, and nothing but the asked output channel plays.
    SteppedSettings o;
    o.outChannel = 1;
    SteppedStimulus st = buildSteppedStimulus(o, 2);
    CHECK(st.steps.size() == 31 && st.channels.size() == 2);
    CHECK(st.steps[0].window == size_t(20.0 / 20 * 48000));
    CHECK(st.steps.back().window == size_t(0.3 * 48000));
    CHECK(std::all_of(st.channels[0].begin(), st.channels[0].end(), [](double v) { return v == 0; }));
    double peak = 0;
    for (double v : st.channels[1]) peak = std::max(peak, std::fabs(v));
    CHECK_NEAR(20 * std::log10(peak), -12.0, 0.01);
    CHECK(st.recordFrames > st.channels[1].size());
}

// What a device with y = x + k x^2 + c x^3, a delay and some noise makes of the stimulus.
static std::vector<float> steppedThrough(const SteppedStimulus& st, int ch, double k, double c, size_t delay, double noiseDbfs,
                                         double gain = 1.0) {
    std::vector<float> rec(st.recordFrames, 0.0f);
    std::mt19937 rng(7);
    std::normal_distribution<double> g(0.0, 1.0);
    double n = noiseDbfs > -190 ? dbToLin(noiseDbfs) : 0;
    for (size_t i = 0; i < rec.size(); i++) {
        double x = i >= delay && i - delay < st.channels[size_t(ch)].size() ? st.channels[size_t(ch)][i - delay] : 0;
        rec[i] = float(gain * (x + k * x * x + c * x * x * x) + n * g(rng));
    }
    return rec;
}

TEST(steppedSineDistortion) {
    SteppedSettings s;
    s.fStart = 50; s.fEnd = 8000; s.pointsPerOctave = 1;
    s.levelDbfs = -6;
    const double k = 0.02, c = 0.01, A = dbToLin(-6);
    SteppedStimulus st = buildSteppedStimulus(s, 1);
    SteppedResult r;
    std::string err;
    // Double precision would show the harmonics to -150 dB; the recording is float, so -120 dB is the floor.
    CHECK(analyseStepped(s, st, steppedThrough(st, 0, k, c, 1234, -200), r, err));
    CHECK(err.empty());
    CHECK_NEAR(r.delayMs, 1234 / 48.0, 0.03);
    CHECK(r.points.size() == st.steps.size());
    double fund = A + 0.75 * c * A * A * A;
    double h2 = 20 * std::log10(k * A * A / 2), h3 = 20 * std::log10(c * A * A * A / 4);
    double thd = 100 * std::sqrt(std::pow(k * A * A / 2, 2) + std::pow(c * A * A * A / 4, 2)) / fund;
    for (const auto& p : r.points) {
        CHECK_NEAR(p.fundamentalDb, 20 * std::log10(fund), 0.02);
        CHECK(!p.harmonicDb.empty());
        if (p.harmonicDb.size() < 3) continue;
        CHECK_NEAR(p.harmonicDb[0], h2, 0.05);
        CHECK_NEAR(p.harmonicDb[1], h3, 0.05);
        CHECK(p.harmonicDb[2] < -110);            // no fourth harmonic
        CHECK_NEAR(p.thdPct, thd, 0.002);
        CHECK_NEAR(p.thdnPct, thd, 0.002);        // no noise: THD+N is THD
        CHECK(p.noiseDb < -110);
    }
    // 8 kHz: harmonics above the Nyquist frequency are left out, not read as aliases.
    CHECK(r.points.back().harmonicDb.size() == 1);

    // Noise raises THD+N and the noise figure, and leaves THD alone. White noise of -70 dBFS RMS is -67 dB
    // on the scale where a full-scale sine is 0 dB.
    CHECK(analyseStepped(s, st, steppedThrough(st, 0, k, c, 300, -70), r, err));
    const auto& mid = r.points[r.points.size() / 2];
    CHECK_NEAR(mid.noiseDb, -67.0, 0.6);
    CHECK_NEAR(mid.thdPct, thd, 0.01);
    CHECK_NEAR(mid.thdnPct, 100 * std::sqrt(std::pow(thd / 100 * fund, 2) + 2 * std::pow(dbToLin(-70), 2)) / fund, 0.01);

    // Level run: second harmonic distortion grows 1 dB per dB, and the calibration offset moves the levels.
    SteppedSettings ls;
    ls.levelSweep = true; ls.levelFreq = 1000; ls.levelStartDbfs = -40; ls.levelDbfs = 0; ls.levelStepDb = 10;
    ls.inputCalDb = 100;
    SteppedStimulus lst = buildSteppedStimulus(ls, 1);
    CHECK(analyseStepped(ls, lst, steppedThrough(lst, 0, 0.01, 0, 48, -200, 0.5), r, err));
    CHECK(r.levelSweep && r.points.size() == 5);
    for (size_t i = 0; i < r.points.size(); i++) {
        double a = dbToLin(-40.0 + 10.0 * double(i));
        CHECK_NEAR(r.points[i].levelDbfs, -40.0 + 10.0 * double(i), 1e-9);
        CHECK_NEAR(r.points[i].fundamentalDb, 100 + 20 * std::log10(0.5 * a), 0.02);
        if (i >= 2) CHECK_NEAR(r.points[i].thdPct, 100 * 0.01 * a / 2, 0.0005);
    }
    CHECK(r.warning.empty());
    CHECK(r.splCalibrated && steppedTable(r).find("Fund SPL") != std::string::npos);
    CHECK(steppedTable(r).find("Level dBFS") != std::string::npos);
    // "Not calibrated" in the settings is NaN: the levels stay in dBFS instead of turning into NaN.
    ls.inputCalDb = std::nan("");
    SteppedResult un;
    CHECK(analyseStepped(ls, lst, steppedThrough(lst, 0, 0.01, 0, 48, -200, 0.5), un, err));
    CHECK(!un.splCalibrated && !un.points.empty() && std::fabs(un.points.back().fundamentalDb + 6.02) < 0.02);
    std::string csv = steppedCsv(r);
    CHECK(csv.rfind("frequency_hz,level_dbfs,", 0) == 0);
    CHECK(std::count(csv.begin(), csv.end(), '\n') == 6);

    // Clipping and silence are reported.
    CHECK(analyseStepped(ls, lst, steppedThrough(lst, 0, 0, 0, 48, -200, 1.0), r, err));
    CHECK(r.warning.find("clipped") != std::string::npos);
    CHECK(!analyseStepped(s, st, std::vector<float>(st.recordFrames, 0.0f), r, err));
    CHECK(err.find("marker") != std::string::npos);
}

TEST(steppedSineThroughSim) {
    // Output 2 of the simulator is wired to input 2: a clean path, so only its noise shows.
    auto b = audio::makeSimBackend();
    audio::SteppedRequest r;
    r.outDevice = "sim-out";
    r.inDevice = "sim-in";
    r.settings.fStart = 100; r.settings.fEnd = 6400; r.settings.pointsPerOctave = 1;
    r.settings.outChannel = 1;
    r.settings.inChannel = 1;
    SteppedResult res;
    std::string err;
    CHECK(audio::runSteppedMeasurement(*b, r, res, nullptr, err));
    CHECK(err.empty());
    CHECK(res.points.size() == 7);
    CHECK_NEAR(res.delayMs, audio::SimSettings().latencyMs, 0.1);
    for (const auto& p : res.points) {
        CHECK_NEAR(p.fundamentalDb, -12.0, 0.05);
        CHECK(p.thdPct < 0.002);
        CHECK(p.thdnPct < 0.02);
    }
    // Output 1 drives the simulated speaker, which distorts: far more THD than the loopback.
    r.settings.outChannel = 0;
    r.settings.inChannel = 0;
    CHECK(audio::runSteppedMeasurement(*b, r, res, nullptr, err));
    double worst = 0;
    for (const auto& p : res.points) worst = std::max(worst, p.thdPct);
    CHECK(worst > 0.05);
    // A channel the device does not have is refused before anything plays.
    r.settings.inChannel = 5;
    CHECK(!audio::runSteppedMeasurement(*b, r, res, nullptr, err));
    CHECK(err.find("input channel 6") != std::string::npos);
}

TEST(decayTimes) {
    const double fs = 48000, rt = 0.5;
    std::vector<double> h(size_t(fs * 1.5));
    std::mt19937 rng(3);
    std::normal_distribution<double> g(0, 1);
    for (size_t i = 0; i < h.size(); i++) h[i] = g(rng) * std::exp(-6.9078 * double(i) / fs / rt) + g(rng) * 1e-5;
    h[0] = 3;
    auto d = analyseDecay(h, 0, fs);
    CHECK_NEAR(d.t30, rt, 0.03);
    CHECK_NEAR(d.t20, rt, 0.04);
    CHECK_NEAR(d.edt, rt, 0.08);
    CHECK(d.noiseDb < -60);
    Measurement m = measurementFromIr(h, 0, fs);
    DecaySettings ds;
    auto bands = decayAnalysis(m, ds);
    CHECK(bands.size() == 9);  // broadband + 63..8k
    for (const auto& b : bands)
        if (b.fc >= 250) CHECK_NEAR(b.t30, rt, 0.06);
}

TEST(autoEqFlattensPeaks) {
    auto f = logGrid(20, 200, 48);
    std::vector<double> db(f.size());
    std::vector<FilterSpec> room = {{FilterType::PK, true, 45, 9, 6}, {FilterType::PK, true, 110, 6, 4},
                                    {FilterType::PK, true, 160, -4, 3}};
    for (size_t i = 0; i < f.size(); i++) db[i] = 80 + 20 * std::log10(std::abs(filtersResponse(room, f[i], 48000)));
    TargetSettings t;
    t.autoLevel = false;
    t.levelDb = 80;
    AutoEqSettings s;
    s.maxBoostDb = 6;
    s.maxOverallBoostDb = 6;
    auto r = autoEq(f, db, t, s);
    CHECK(r.rmsErrorBefore > 2);
    CHECK(r.rmsErrorAfter < 0.6);
    CHECK(!r.filters.empty() && r.filters.size() <= 10);
}

TEST(eqExportImport) {
    std::vector<FilterSpec> f = {{FilterType::PK, true, 63.5, -5.2, 4.0}, {FilterType::LS, true, 80, 3, 0.707},
                                 {FilterType::HP, false, 25, 0, 0.5}};
    for (EqFormat fmt : eqFormats()) CHECK(!exportEq(f, fmt, 48000, "test").empty());
    std::vector<FilterSpec> back;
    std::string err;
    double pre = 0;
    CHECK(importEq(exportEq(f, EqFormat::Generic, 48000, "t"), back, &pre, err));
    CHECK(back.size() == 3);
    if (back.size() == 3) {
        CHECK_NEAR(back[0].fc, 63.5, 0.01);
        CHECK_NEAR(back[0].gainDb, -5.2, 0.01);
        CHECK_NEAR(back[0].q, 4.0, 0.001);
        CHECK(back[1].type == FilterType::LS);
        CHECK(!back[2].enabled);
    }
    CHECK(importEq(exportEq(f, EqFormat::EqualizerApo, 48000, "t", -3), back, &pre, err));
    CHECK(back.size() == 2);  // disabled filters are left out of APO configs
    CHECK_NEAR(pre, -3, 1e-9);
}

TEST(sessionRoundTrip) {
    Measurement m;
    m.name = "Test";
    m.sampleRate = 44100;
    m.ir = {0.0f, 1.0f, -0.5f, 0.25f, 1e-7f};
    m.t0 = 1;
    m.hasSweep = true;
    m.eq = {{FilterType::PK, true, 100, -3, 2}};
    m.micCal.f = {20, 1000, 20000};
    m.micCal.db = {1, 0, -2};
    std::string path = std::string(EQM_TEST_TMP) + "/session.eqm", err;
    CHECK(saveSession(path, {m}, err));
    std::vector<Measurement> back;
    CHECK(loadSession(path, back, err));
    CHECK(back.size() == 1);
    if (back.empty()) return;
    CHECK(back[0].name == "Test");
    CHECK(back[0].ir == m.ir);
    CHECK(back[0].t0 == 1);
    CHECK(back[0].eq.size() == 1);
    CHECK_NEAR(back[0].micCal.dbAt(20000), -2, 1e-9);
    CHECK_NEAR(back[0].sampleRate, 44100, 0);
}

TEST(arithmeticDivideIsFlat) {
    auto b = audio::makeSimBackend();
    audio::MeasureRequest r;
    r.outDevice = "sim-out";
    r.inDevice = "sim-in";
    r.settings.sweep.length = 1 << 16;
    ProcessResult res;
    std::string err;
    CHECK(audio::runSweepMeasurement(*b, r, res, nullptr, err));
    Measurement out;
    CHECK(arithmetic(res.measurements[0], res.measurements[0], ArithOp::Divide, out, err));
    FrOptions o;
    o.f1 = 20;
    o.f2 = 20000;
    auto fr = frequencyResponse(out, o);
    double worst = 0;
    for (double d : fr.db) worst = std::max(worst, std::fabs(d));
    CHECK(worst < 0.01);
}

TEST(alignment) {
    const double fs = 48000;
    std::vector<double> h(9600, 0.0), h2(9600, 0.0);
    h[1000] = 1;
    h2[1048] = 1;  // 1 ms later
    Measurement a = measurementFromIr(h, 0, fs), b = measurementFromIr(h2, 0, fs);
    bool inv = false;
    double d = autoAlignDelayMs(a, b, 60, 2000, 5, true, inv);
    CHECK_NEAR(d, -1.0, 0.03);
    CHECK(!inv);
    for (auto& v : h2) v = -v;
    b = measurementFromIr(h2, 0, fs);
    d = autoAlignDelayMs(a, b, 60, 2000, 5, true, inv);
    CHECK(inv);
}

TEST(calibrationFile) {
    Calibration c;
    std::string err;
    CHECK(c.parse("\"Sens Factor =-1.378dB, SERNO: 7001234\"\n10 -3.2\n100 0.5 12\n1000 0.0\n20000 -1.5\n", err));
    CHECK_NEAR(c.sensFactorDb, -1.378, 1e-9);
    CHECK(!c.hasPhase);
    CHECK_NEAR(c.dbAt(5), -3.2, 1e-9);
    CHECK_NEAR(c.dbAt(1000), 0.0, 1e-9);
    CHECK_NEAR(c.dbAt(std::sqrt(100.0 * 1000.0)), 0.25, 1e-9);
}

TEST(rtaAndSplMeter) {
    const double fs = 48000;
    RtaSettings rs;
    rs.fftSize = 16384;
    rs.averaging = RtaAveraging::Forever;
    Rta rta(fs, rs);
    std::vector<float> x(static_cast<size_t>(fs));
    for (size_t i = 0; i < x.size(); i++) x[i] = float(0.5 * std::sin(2 * M_PI * 1000.3 * double(i) / fs));
    rta.push(x.data(), x.size());
    auto d = rta.distortion();
    CHECK_NEAR(d.fundamentalHz, 1000.3, 0.5);
    CHECK_NEAR(d.fundamentalDb, 20 * std::log10(0.5), 0.1);
    CHECK(d.thdPct < 0.001);
    SplMeter meter(fs);
    meter.setWeighting(Weighting::A);
    meter.process(x.data(), x.size());
    CHECK_NEAR(meter.leqDb(), 20 * std::log10(0.5), 0.1);
}

TEST(roomModes) {
    RoomSimParams p;
    auto modes = roomModes(p, 100);
    CHECK(!modes.empty());
    CHECK_NEAR(modes[0].f, speedOfSound() / (2 * p.length), 1e-9);
    auto h = roomImpulse(p);
    CHECK(h.size() == size_t(p.lengthS * p.sampleRate));
    Measurement m = measurementFromIr(h, 0, p.sampleRate);
    DecaySettings ds;
    auto bands = decayAnalysis(m, ds);
    CHECK(!bands.empty());
    // Specular shoebox decays run longer than Eyring's diffuse estimate.
    if (!bands.empty()) CHECK(bands[0].t30 > eyringRt60(p) * 0.8 && bands[0].t30 < eyringRt60(p) * 2.5);
}

TEST(squiglinkPhoneBook) {
    std::vector<HpPhone> p;
    std::string err;
    CHECK(parsePhoneBook(R"js([{"name":"64 Audio","phones":[{"name":"Aspire 1","price":"$350",
        "file":["64 Audio Aspire 1","64 Audio Aspire 1 deep"],"suffix":["","(insert: deep)"]}]},
        {"name":"Sony","phones":["IER-M7",{"name":"IER-Z1R","file":["Z1R S2","Z1R S3"],"prefix":"Z1R"}]}])js",
                         p, err));
    CHECK(p.size() == 5);
    if (p.size() == 5) {
        CHECK(p[0].label() == "64 Audio Aspire 1" && p[0].file == "64 Audio Aspire 1" && p[0].price == "$350");
        CHECK(p[1].name == "Aspire 1 (insert: deep)" && p[1].file == "64 Audio Aspire 1 deep");
        CHECK(p[2].name == "IER-M7" && p[2].file == "IER-M7");
        CHECK(p[3].name == "IER-Z1R S2" && p[4].file == "Z1R S3");
    }
    CHECK(!parsePhoneBook("{}", p, err));
    auto t = parseConfigTargets("const DIR = \"data/\",\n// targets = [{type:\"x\", files:[\"Old\"]}]\n"
                                "const targets = [ { type:\"Δ\", files:[\"∆ 5128DF\", \"JM-1\"] },\n"
                                "/* { type:\"Gone\", files:[\"A\"] }, */ { type:\"Reference\" , files:[\"Harman IE 2019\"] } ];");
    CHECK(t.size() == 3);
    if (t.size() == 3) CHECK(t[0].name == "∆ 5128DF" && t[1].group == "Δ" && t[2].name == "Harman IE 2019");
    CHECK(parseConfigDir("DIR = \"data_hp/\",") == "data_hp/");
    CHECK(joinLocation("https://squig.link", "data/64 Audio Aspire 1 L.txt") == "https://squig.link/data/64%20Audio%20Aspire%201%20L.txt");
}

TEST(headphoneCurves) {
    const auto& g = hpGrid();
    CHECK(g.size() == 479 || g.size() == 480);
    CHECK_NEAR(g.front(), 20, 1e-9);
    std::vector<double> f = {10, 1000, 30000}, db = {0, 10, 20};
    auto r = resampleTo(f, db, {100, 1000, 10000});
    CHECK_NEAR(r[0], 5, 1e-9);  // halfway in log frequency
    CHECK_NEAR(r[1], 10, 1e-9);
    HpCurve c;
    c.l.assign(g.size(), 70.0);
    c.r.assign(g.size(), 70.0);
    for (size_t i = 0; i < g.size(); i++)
        if (g[i] > 3000 && g[i] < 4000) c.r[i] = 76;
    CHECK(channelImbalanceDb(c) > 3);
    auto avg = channelCurve(c, HpChannel::Average);
    CHECK_NEAR(avg[0], 70, 1e-9);
    CHECK_NEAR(normalisationOffset(c.l, HpNorm::AtFrequency, 500, 60), -10, 1e-9);
    CHECK_NEAR(normalisationOffset(c.l, HpNorm::Level, 0, 75), 5, 1e-9);
    auto sm = smoothDb(std::vector<double>(100, 3.0), 1.0 / 3.0);
    CHECK_NEAR(sm[50], 3.0, 1e-12);
    TargetAdjust a;
    a.tiltDbPerOct = -1;
    a.bassDb = 6;
    auto t = adjustTarget(std::vector<double>(g.size(), 0.0), a);
    CHECK_NEAR(t[0], 6 + std::log2(1000.0 / 20.0), 0.3);  // shelf fully on at 20 Hz plus the tilt
    // AutoEQ a curve with a +6 dB bump back to flat.
    std::vector<FilterSpec> bump = {{FilterType::PK, true, 3000, 6, 2}};
    std::vector<double> d(g.size());
    for (size_t i = 0; i < g.size(); i++) d[i] = 70 + 20 * std::log10(std::abs(filtersResponse(bump, g[i], 48000)));
    auto res = headphoneAutoEq(d, std::vector<double>(g.size(), 0.0), headphoneEqSettings());
    CHECK(res.rmsErrorAfter < 0.3);
}

}  // namespace

int main() {
    for (const auto& t : tests()) {
        int before = gFailures;
        t.fn();
        std::printf("%-32s %s\n", t.name, gFailures == before ? "ok" : "FAILED");
    }
    std::printf("\n%d checks, %d failures\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
