// eqmctl: command line front end for measurements, analysis, auto EQ and file conversion.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "analysis.hpp"
#include "arith.hpp"
#include "audio.hpp"
#include "autoeq.hpp"
#include "decay.hpp"
#include "headphones.hpp"
#include "distortion.hpp"
#include "stepped.hpp"
#include "io.hpp"
#include "measure.hpp"
#include "roomsim.hpp"
#include "rta.hpp"
#include "settings.hpp"
#include "textutil.hpp"

using namespace eqm;

namespace {

std::atomic<bool> gStop{false};

const char* kUsage = R"(eqmctl - room acoustics measurement and EQ (EQ Magician)

Usage: eqmctl <command> [options]

Audio:
  backends                         list compiled-in audio backends
  devices                          list input and output devices
  measure -o SESSION               measure a log sweep, add the result(s) to SESSION
  stepped [-o FILE.csv]            stepped-sine distortion: THD, THD+N, noise and harmonics per tone
                                   (--start F --end F --ppo N, or --level-sweep --freq F --from-level DB --step DB)
  spl [--seconds S]                SPL meter on the input
  rta [--seconds S]                real time analyser on the input (prints THD, levels)
  generate [--type T] [--seconds S] play a test signal

Sessions and analysis (-m N picks measurement N, default: the last one):
  info SESSION                     list measurements
  fr SESSION [-o FILE]             frequency response (print or export text)
  rt60 SESSION [--third]           decay times, clarity
  distortion SESSION               harmonic distortion summary
  autoeq SESSION [-o FILE]         automatic parametric EQ (and --save it in the session)
  export-eq SESSION -o FILE        export the measurement's EQ filters
  import-eq SESSION FILE           import EQ filters (Equalizer APO / generic text)
  import SESSION FILE...           import frequency responses (.txt) or impulse responses (.wav)
  export-ir SESSION -o FILE.wav    impulse response as a WAV file
  arith SESSION A OP B             trace arithmetic, OP: add sub mul div magdiv inv merge
  average SESSION N N... [--mode vector|db|rms]
  align SESSION A B [--from F --to F]  time-align B to A around a crossover and add the sum
  minphase SESSION                 minimum phase version
  remove SESSION N                 delete measurement N
  roomsim -o SESSION               simulated room response (image source method)
  bench                            time the analysis on a simulated measurement

Headphones (squig.link / CrinGraph databases; LOCATION is a site URL or a local folder):
  hp-list LOCATION [--search Q]    list headphones and targets
  hp-show LOCATION QUERY           channel imbalance and response of a headphone
  hp-autoeq LOCATION QUERY --target NAME|FILE [-o FILE]   AutoEQ a headphone to a target
  hp-import LOCATION QUERY SESSION add a headphone's response to a session
  (--tilt DB/OCT --bass DB --treble DB adjust the target; --channel avg|L|R)

Common audio options:
  --backend auto|pipewire|pulse|portaudio|sim   --out-dev ID  --in-dev ID
  --rate HZ  --out-channels N  --in-channels N
Measure options:
  --start HZ --end HZ --length 256k --level DBFS --reps N --tail S
  --out-ch N  --in N[,N...] (multi-input capture)  --timing none|loopback|acoustic
  --ref-in N  --ref-out N  --mic-cal FILE  --card-cal FILE  --spl-cal DB  --name NAME
  --wav FILE  (also save the impulse response)
Analysis options:
  --smoothing none|1/48..1/1|psy|var|erb  --eq (apply the measurement's EQ)  --points N
  --from HZ --to HZ  --filters N --max-boost DB --max-cut DB --flatness DB --target DB|auto
  --bass-boost DB --tilt DB/OCT --house FILE --format generic|apo|camilladsp|easyeffects|pipewire|minidsp|graphiceq
  --eq-rate HZ  --save
Settings are read from )";

struct Args {
    std::vector<std::string> pos;
    std::map<std::string, std::string> opt;
    bool has(const std::string& k) const { return opt.count(k) > 0; }
    std::string get(const std::string& k, const std::string& def = "") const {
        auto it = opt.find(k);
        return it == opt.end() ? def : it->second;
    }
    double num(const std::string& k, double def) const {
        auto it = opt.find(k);
        return it == opt.end() ? def : std::atof(it->second.c_str());
    }
};

const char* kFlags[] = {"--eq", "--save", "--third", "--keep-pre", "--normalise", "--no-shelves", "--shelves", "--peak", "--level-sweep"};

Args parse(int argc, char** argv, int from) {
    Args a;
    for (int i = from; i < argc; i++) {
        std::string s = argv[i];
        if (s.size() > 1 && s[0] == '-' && !(std::isdigit(uint8_t(s[1])) || s[1] == '.')) {
            bool flag = std::find_if(std::begin(kFlags), std::end(kFlags), [&](const char* f) { return s == f; }) !=
                        std::end(kFlags);
            if (flag || i + 1 >= argc)
                a.opt[s] = "1";
            else
                a.opt[s] = argv[++i];
        } else {
            a.pos.push_back(s);
        }
    }
    return a;
}

size_t parseLength(const std::string& s) {
    if (s.empty()) return 0;
    double v = std::atof(s.c_str());
    char last = char(std::tolower(uint8_t(s.back())));
    if (last == 'k') return size_t(v * 1024);
    if (last == 'm') return size_t(v * 1024 * 1024);
    return size_t(v);
}

std::vector<int> parseChannels(const std::string& s) {
    std::vector<int> out;
    for (const auto& p : split(s, ',')) {
        int v = std::atoi(p.c_str());
        if (v > 0) out.push_back(v - 1);
    }
    return out;
}

int fail(const std::string& msg) {
    std::fprintf(stderr, "eqmctl: %s\n", msg.c_str());
    return 1;
}

std::unique_ptr<audio::Backend> backendFor(const Args& a, const AppSettings& s, std::string& err) {
    return audio::createBackend(a.get("--backend", s.backend), err);
}

bool loadOrEmpty(const std::string& path, std::vector<Measurement>& ms, std::string& err) {
    std::string tmp;
    if (!readFile(path, tmp)) {
        ms.clear();
        return true;
    }
    return loadSession(path, ms, err);
}

Measurement* pick(std::vector<Measurement>& ms, const Args& a, std::string& err, const char* key = "-m") {
    if (ms.empty()) {
        err = "the session has no measurements";
        return nullptr;
    }
    int n = a.has(key) ? std::atoi(a.get(key).c_str()) : int(ms.size());
    if (n < 1 || n > int(ms.size())) {
        err = "no measurement " + std::to_string(n) + " (the session has " + std::to_string(ms.size()) + ")";
        return nullptr;
    }
    return &ms[size_t(n - 1)];
}

Measurement* byIndex(std::vector<Measurement>& ms, const std::string& s, std::string& err) {
    int n = std::atoi(s.c_str());
    if (n < 1 || n > int(ms.size())) {
        err = "no measurement " + s;
        return nullptr;
    }
    return &ms[size_t(n - 1)];
}

void addMeasurement(std::vector<Measurement>& ms, Measurement m) {
    int maxId = 0;
    for (const auto& x : ms) maxId = std::max(maxId, x.id);
    m.id = maxId + 1;
    if (m.name.empty()) m.name = "Meas " + std::to_string(m.id);
    m.color = defaultTraceColor(int(ms.size()));
    ms.push_back(std::move(m));
}

Smoothing smoothingArg(const Args& a, const AppSettings& s) {
    Smoothing sm = s.smoothing;
    if (a.has("--smoothing") && !parseSmoothing(a.get("--smoothing"), sm))
        std::fprintf(stderr, "eqmctl: unknown smoothing %s, using %s\n", a.get("--smoothing").c_str(),
                     smoothingName(sm).c_str());
    return sm;
}

int cmdDevices(const Args& a, const AppSettings& s) {
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    auto devs = b->devices(err);
    if (!err.empty()) std::fprintf(stderr, "warning: %s\n", err.c_str());
    std::printf("Backend: %s\n", b->name().c_str());
    for (int input = 0; input <= 1; input++) {
        std::printf("\n%s:\n", input ? "Inputs" : "Outputs");
        for (const auto& d : devs) {
            if (d.input != bool(input)) continue;
            std::printf("  %s%-48s %2d ch  id: %s\n", d.isDefault ? "* " : "  ", d.name.c_str(), d.channels,
                        d.id.empty() ? "(default)" : d.id.c_str());
        }
    }
    return 0;
}

int channelsFor(audio::Backend& b, const std::string& dev, bool input, int fallback) {
    std::string err;
    for (const auto& d : b.devices(err))
        if (d.input == input && d.id == dev) return d.channels;
    return fallback;
}

int cmdMeasure(const Args& a, AppSettings s) {
    std::string path = a.get("-o");
    if (path.empty()) return fail("measure needs -o SESSION");
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    audio::MeasureRequest r;
    r.outDevice = a.get("--out-dev", s.outputDevice);
    r.inDevice = a.get("--in-dev", s.inputDevice);
    auto& m = r.settings;
    m = s.measure;
    m.sweep.sampleRate = a.num("--rate", s.sampleRate);
    m.sweep.fStart = a.num("--start", m.sweep.fStart);
    m.sweep.fEnd = a.num("--end", m.sweep.fEnd);
    if (a.has("--length")) m.sweep.length = parseLength(a.get("--length"));
    m.sweep.levelDbfs = a.num("--level", m.sweep.levelDbfs);
    m.repetitions = int(a.num("--reps", m.repetitions));
    m.tailS = a.num("--tail", m.tailS);
    m.outChannel = int(a.num("--out-ch", m.outChannel + 1)) - 1;
    if (a.has("--in")) m.inputs = parseChannels(a.get("--in"));
    if (a.has("--timing") && !timingRefFromName(a.get("--timing"), m.timing)) return fail("unknown --timing");
    m.refInChannel = int(a.num("--ref-in", m.refInChannel + 1)) - 1;
    m.refOutChannel = int(a.num("--ref-out", m.refOutChannel + 1)) - 1;
    m.inputCalDb = a.num("--spl-cal", s.splCalDb);
    m.window = s.window;
    std::string mic = a.get("--mic-cal", s.micCalPath), card = a.get("--card-cal", s.cardCalPath);
    if (!mic.empty() && !m.micCal.load(mic, err)) return fail("mic calibration: " + err);
    if (!card.empty() && !m.cardCal.load(card, err)) return fail("sound card calibration: " + err);
    r.outChannels = int(a.num("--out-channels", channelsFor(*b, r.outDevice, false, s.outputChannels)));
    r.inChannels = int(a.num("--in-channels", channelsFor(*b, r.inDevice, true, s.inputChannels)));
    if (m.inputs.empty()) m.inputs = {0};

    std::vector<Measurement> ms;
    if (!loadOrEmpty(path, ms, err)) return fail(err);
    double secs = double(buildStimulus(m, r.outChannels).recordFrames) / m.sweep.sampleRate;
    std::fprintf(stderr, "Measuring with %s: %.0f-%.0f Hz, %zu samples at %.1f dBFS, %d sweep(s), %.1f s\n",
                 b->name().c_str(), m.sweep.fStart, m.sweep.fEnd, m.sweep.length, m.sweep.levelDbfs, m.repetitions, secs);
    ProcessResult res;
    auto t0 = std::chrono::steady_clock::now();
    bool ok = audio::runSweepMeasurement(*b, r, res,
                                         [](double p) {
                                             std::fprintf(stderr, "\r  %3.0f%%", p * 100);
                                             return !gStop.load();
                                         },
                                         err);
    std::fprintf(stderr, "\n");
    if (!ok) return fail(err);
    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!res.warning.empty()) std::fprintf(stderr, "warning: %s\n", res.warning.c_str());
    std::string name = a.get("--name");
    for (size_t i = 0; i < res.measurements.size(); i++) {
        auto& mm = res.measurements[i];
        mm.name = name.empty() ? "" : (res.measurements.size() > 1 ? name + " in" + std::to_string(mm.inputChannel + 1) : name);
        addMeasurement(ms, mm);
        const auto& added = ms.back();
        std::printf("Added %d: %s (input %d, peak %.1f dBFS, IR peak at %.2f ms)\n", added.id, added.name.c_str(),
                    added.inputChannel + 1, res.peakDbfs[size_t(added.inputChannel)], added.window.refMs);
        if (a.has("--wav")) {
            std::string wav = a.get("--wav");
            if (res.measurements.size() > 1) wav = baseName(wav) + "-in" + std::to_string(added.inputChannel + 1) + ".wav";
            if (!exportImpulseWav(wav, added, false, false, err)) std::fprintf(stderr, "warning: %s\n", err.c_str());
        }
    }
    if (!saveSession(path, ms, err)) return fail(err);
    std::fprintf(stderr, "Done in %.2f s, saved %s\n", dt, path.c_str());
    return 0;
}

int cmdInfo(const Args& a) {
    if (a.pos.empty()) return fail("info needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    std::printf("%-3s %-32s %-8s %-10s %-9s %-6s %s\n", "#", "Name", "Rate", "Type", "Length", "EQ", "Date");
    for (size_t i = 0; i < ms.size(); i++) {
        const auto& m = ms[i];
        char len[32];
        if (m.hasIr())
            std::snprintf(len, sizeof len, "%.2f s", m.durationS());
        else
            std::snprintf(len, sizeof len, "%zu pts", m.frFreq.size());
        std::printf("%-3zu %-32s %-8.0f %-10s %-9s %-6zu %s\n", i + 1, m.name.c_str(), m.sampleRate,
                    m.hasIr() ? (m.hasSweep ? "sweep" : "IR") : "FR", len, m.eq.size(), m.date.c_str());
    }
    return 0;
}

int cmdFr(const Args& a, const AppSettings& s) {
    if (a.pos.empty()) return fail("fr needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    FrOptions o;
    o.smoothing = smoothingArg(a, s);
    o.applyEq = a.has("--eq");
    o.f1 = a.num("--from", 2);
    o.f2 = a.num("--to", 0);
    o.ppo = int(a.num("--points", 0));
    if (a.has("-o")) {
        if (!exportFrequencyResponse(a.get("-o"), *m, o, err)) return fail(err);
        std::fprintf(stderr, "Saved %s\n", a.get("-o").c_str());
        return 0;
    }
    if (!a.has("--points")) o.ppo = 6;
    auto r = frequencyResponse(*m, o);
    std::printf("# %s, %s smoothing%s, %s\n# Hz        dB       phase    GD ms\n", m->name.c_str(),
                smoothingName(o.smoothing).c_str(), o.applyEq ? ", with EQ" : "", m->splCalibrated ? "dB SPL" : "dBFS");
    for (size_t i = 0; i < r.f.size(); i++)
        std::printf("%-10.2f %7.2f %8.1f %8.3f\n", r.f[i], r.db[i], r.phaseDeg[i], r.gdMs[i]);
    return 0;
}

int cmdRt60(const Args& a) {
    if (a.pos.empty()) return fail("rt60 needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    DecaySettings ds;
    ds.thirdOctave = a.has("--third");
    ds.fMin = a.num("--from", ds.thirdOctave ? 50 : 63);
    ds.fMax = a.num("--to", ds.thirdOctave ? 10000 : 8000);
    auto bands = decayAnalysis(*m, ds);
    if (bands.empty()) return fail("no impulse response to analyse");
    std::printf("%-9s %7s %7s %7s %7s %7s %7s %6s %8s %8s\n", "Band", "EDT", "T20", "T30", "Topt", "C50", "C80", "D50",
                "Ts ms", "Noise");
    for (const auto& b : bands) {
        std::string nm = b.fc == 0 ? "Broad" : nominalBandName(b.fc);
        const char* name = nm.c_str();
        auto t = [](double v) {
            static char buf[8][16];
            static int i = 0;
            char* p = buf[i++ % 8];
            if (v <= 0)
                std::snprintf(p, 16, "-");
            else
                std::snprintf(p, 16, "%.3f", v);
            return p;
        };
        std::printf("%-9s %7s %7s %7s %7s %7.1f %7.1f %5.0f%% %8.1f %7.1fdB\n", name, t(b.edt), t(b.t20), t(b.t30),
                    t(b.topt), b.c50, b.c80, b.d50 * 100, b.tsMs, b.noiseDb);
    }
    return 0;
}

int cmdDistortion(const Args& a) {
    if (a.pos.empty()) return fail("distortion needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    auto d = harmonicDistortion(*m, 9, {SmoothingType::Fraction, 1.0 / 6.0}, a.num("--from", 20), a.num("--to", 20000), 3);
    if (d.f.empty()) return fail("distortion needs a sweep measurement");
    std::printf("%-9s %8s %7s %7s %7s %7s\n", "Hz", "Fund dB", "THD %", "H2 dB", "H3 dB", "H4 dB");
    for (size_t i = 0; i < d.f.size(); i++) {
        auto rel = [&](int k) { return d.harmonicDb[size_t(k - 2)][i] - d.fundamentalDb[i]; };
        std::printf("%-9.1f %8.1f %7.3f %7.1f %7.1f %7.1f\n", d.f[i], d.fundamentalDb[i], d.thdPct[i], rel(2), rel(3), rel(4));
    }
    return 0;
}

int cmdStepped(const Args& a, const AppSettings& s) {
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    audio::SteppedRequest r;
    r.outDevice = a.get("--out-dev", s.outputDevice);
    r.inDevice = a.get("--in-dev", s.inputDevice);
    auto& m = r.settings;
    m.sampleRate = a.num("--rate", s.sampleRate);
    m.fStart = a.num("--start", m.fStart);
    m.fEnd = a.num("--end", m.fEnd);
    m.pointsPerOctave = int(a.num("--ppo", m.pointsPerOctave));
    m.levelDbfs = a.num("--level", m.levelDbfs);
    m.levelSweep = a.has("--level-sweep");
    m.levelFreq = a.num("--freq", m.levelFreq);
    m.levelStartDbfs = a.num("--from-level", m.levelStartDbfs);
    m.levelStepDb = a.num("--step", m.levelStepDb);
    m.dwellS = a.num("--dwell", m.dwellS);
    m.settleS = a.num("--settle", m.settleS);
    m.maxOrder = int(a.num("--harmonics", m.maxOrder));
    m.outChannel = int(a.num("--out-ch", 1)) - 1;
    if (a.has("--in")) {
        auto in = parseChannels(a.get("--in"));
        if (in.size() != 1) return fail("stepped measures one input: --in N");
        m.inChannel = in[0];
    }
    m.inputCalDb = a.num("--spl-cal", s.splCalDb);
    r.outChannels = int(a.num("--out-channels", channelsFor(*b, r.outDevice, false, s.outputChannels)));
    r.inChannels = int(a.num("--in-channels", channelsFor(*b, r.inDevice, true, s.inputChannels)));
    if (!checkSteppedSettings(m, err)) return fail(err);
    SteppedStimulus st = buildSteppedStimulus(m, r.outChannels);
    if (m.levelSweep)
        std::fprintf(stderr, "Stepped sine with %s: %.0f Hz, %.1f to %.1f dBFS in %zu steps, %.1f s\n", b->name().c_str(),
                     m.levelFreq, m.levelStartDbfs, m.levelDbfs, st.steps.size(), double(st.recordFrames) / m.sampleRate);
    else
        std::fprintf(stderr, "Stepped sine with %s: %.0f-%.0f Hz in %zu steps at %.1f dBFS, %.1f s\n", b->name().c_str(),
                     st.steps.front().freq, st.steps.back().freq, st.steps.size(), m.levelDbfs,
                     double(st.recordFrames) / m.sampleRate);
    SteppedResult res;
    bool ok = audio::runSteppedMeasurement(*b, r, res,
                                           [](double p) {
                                               std::fprintf(stderr, "\r  %3.0f%%", p * 100);
                                               return !gStop.load();
                                           },
                                           err);
    std::fprintf(stderr, "\n");
    if (!ok) return fail(err);
    if (!res.warning.empty()) std::fprintf(stderr, "warning: %s\n", res.warning.c_str());
    std::fprintf(stderr, "Delay %.1f ms, input peak %.1f dBFS\n", res.delayMs, res.peakDbfs);
    std::string out = a.get("-o");
    if (out.empty() || out == "-") {
        std::fputs(out.empty() ? steppedTable(res).c_str() : steppedCsv(res).c_str(), stdout);
        return 0;
    }
    FILE* f = std::fopen(out.c_str(), "w");
    if (!f) return fail("cannot write " + out);
    std::fputs(steppedCsv(res).c_str(), f);
    std::fclose(f);
    std::fprintf(stderr, "Saved %s\n", out.c_str());
    return 0;
}

bool targetFromArgs(const Args& a, TargetSettings& t, std::string& err) {
    std::string tl = a.get("--target", "auto");
    t.autoLevel = tl == "auto";
    if (!t.autoLevel) t.levelDb = std::atof(tl.c_str());
    t.bassBoostDb = a.num("--bass-boost", 0);
    t.bassBoostHz = a.num("--bass-boost-hz", 100);
    t.tiltDbPerOct = a.num("--tilt", 0);
    if (a.has("--house") && !loadHouseCurve(a.get("--house"), t.houseCurve, err)) return false;
    return true;
}

int cmdAutoEq(const Args& a, const AppSettings& s) {
    if (a.pos.empty()) return fail("autoeq needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    TargetSettings t;
    if (!targetFromArgs(a, t, err)) return fail(err);
    AutoEqSettings e;
    e.fLow = a.num("--from", 20);
    e.fHigh = a.num("--to", 200);
    e.maxFilters = int(a.num("--filters", 10));
    e.maxBoostDb = a.num("--max-boost", 3);
    e.maxOverallBoostDb = a.num("--max-overall-boost", 0);
    e.maxCutDb = a.num("--max-cut", 30);
    e.flatnessDb = a.num("--flatness", 1);
    e.allowShelves = a.has("--shelves");
    e.sampleRate = a.num("--eq-rate", 48000);
    e.smoothing = a.has("--smoothing") ? smoothingArg(a, s) : Smoothing{SmoothingType::Variable, 0};
    auto t0 = std::chrono::steady_clock::now();
    auto res = autoEq(*m, t, e);
    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "Target %.1f dB, RMS error %.2f dB -> %.2f dB with %zu filters (%.0f ms)\n", res.targetLevelDb,
                 res.rmsErrorBefore, res.rmsErrorAfter, res.filters.size(), dt * 1000);
    EqFormat fmt = EqFormat::Generic;
    if (a.has("--format") && !eqFormatFromName(a.get("--format"), fmt)) return fail("unknown --format");
    std::string text = exportEq(res.filters, fmt, e.sampleRate, m->name);
    if (a.has("-o")) {
        if (!writeFile(a.get("-o"), text)) return fail("cannot write " + a.get("-o"));
        std::fprintf(stderr, "Saved %s\n", a.get("-o").c_str());
    } else {
        std::fputs(text.c_str(), stdout);
    }
    if (a.has("--save")) {
        m->eq = res.filters;
        m->eqSampleRate = e.sampleRate;
        if (!saveSession(a.pos[0], ms, err)) return fail(err);
        std::fprintf(stderr, "Filters stored with %s in %s\n", m->name.c_str(), a.pos[0].c_str());
    }
    return 0;
}

int cmdExportEq(const Args& a) {
    if (a.pos.empty()) return fail("export-eq needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    EqFormat fmt = EqFormat::Generic;
    if (a.has("--format") && !eqFormatFromName(a.get("--format"), fmt)) return fail("unknown --format");
    std::string text = exportEq(m->eq, fmt, a.num("--eq-rate", m->eqSampleRate), m->name, a.num("--preamp", 0));
    if (!a.has("-o")) {
        std::fputs(text.c_str(), stdout);
        return 0;
    }
    if (!writeFile(a.get("-o"), text)) return fail("cannot write " + a.get("-o"));
    return 0;
}

int cmdImportEq(const Args& a) {
    if (a.pos.size() < 2) return fail("import-eq needs SESSION FILE");
    std::vector<Measurement> ms;
    std::string err, text;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    if (!readFile(a.pos[1], text)) return fail("cannot open " + a.pos[1]);
    if (!importEq(text, m->eq, nullptr, err)) return fail(err);
    if (!saveSession(a.pos[0], ms, err)) return fail(err);
    std::printf("%zu filters assigned to %s\n", m->eq.size(), m->name.c_str());
    return 0;
}

int cmdImport(const Args& a) {
    if (a.pos.size() < 2) return fail("import needs SESSION FILE...");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadOrEmpty(a.pos[0], ms, err)) return fail(err);
    for (size_t i = 1; i < a.pos.size(); i++) {
        const std::string& f = a.pos[i];
        std::string ext = toLower(f.substr(f.find_last_of('.') == std::string::npos ? f.size() : f.find_last_of('.')));
        if (ext == ".txt" || ext == ".frd" || ext == ".csv") {
            Measurement m;
            if (!importFrequencyResponse(f, m, err)) return fail(err);
            addMeasurement(ms, m);
        } else {
            std::vector<Measurement> v;
            if (!importImpulseWav(f, v, err)) return fail(err);
            for (auto& m : v) addMeasurement(ms, m);
        }
        std::printf("Imported %s\n", f.c_str());
    }
    if (!saveSession(a.pos[0], ms, err)) return fail(err);
    return 0;
}

int cmdExportIr(const Args& a) {
    if (a.pos.empty() || !a.has("-o")) return fail("export-ir needs SESSION -o FILE.wav");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    if (!exportImpulseWav(a.get("-o"), *m, a.has("--normalise"), a.has("--keep-pre"), err)) return fail(err);
    return 0;
}

int saveWith(const std::string& path, std::vector<Measurement>& ms, Measurement m) {
    std::string err;
    addMeasurement(ms, std::move(m));
    if (!saveSession(path, ms, err)) return fail(err);
    std::printf("Added %zu: %s\n", ms.size(), ms.back().name.c_str());
    return 0;
}

int cmdArith(const Args& a) {
    if (a.pos.size() < 3) return fail("arith needs SESSION A OP [B]");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    ArithOp op;
    if (!arithOpFromName(a.pos[2], op)) return fail("unknown operation " + a.pos[2]);
    Measurement* A = byIndex(ms, a.pos[1], err);
    if (!A) return fail(err);
    Measurement* B = A;
    if (op != ArithOp::Invert) {
        if (a.pos.size() < 4) return fail("this operation needs B");
        B = byIndex(ms, a.pos[3], err);
        if (!B) return fail(err);
    }
    Measurement out;
    if (!arithmetic(*A, *B, op, out, err, a.num("--merge-hz", 200))) return fail(err);
    return saveWith(a.pos[0], ms, std::move(out));
}

int cmdAverage(const Args& a) {
    if (a.pos.size() < 3) return fail("average needs SESSION N N...");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    std::vector<const Measurement*> in;
    for (size_t i = 1; i < a.pos.size(); i++) {
        Measurement* m = byIndex(ms, a.pos[i], err);
        if (!m) return fail(err);
        in.push_back(m);
    }
    std::string mode = a.get("--mode", "vector");
    AverageMode am = mode == "db" ? AverageMode::Db : mode == "rms" ? AverageMode::Rms : AverageMode::Vector;
    Measurement out;
    if (!average(in, am, out, err)) return fail(err);
    return saveWith(a.pos[0], ms, std::move(out));
}

int cmdAlign(const Args& a) {
    if (a.pos.size() < 3) return fail("align needs SESSION A B");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* A = byIndex(ms, a.pos[1], err);
    Measurement* B = A ? byIndex(ms, a.pos[2], err) : nullptr;
    if (!A || !B) return fail(err);
    bool inv = false;
    double d = a.has("--delay") ? a.num("--delay", 0)
                                : autoAlignDelayMs(*A, *B, a.num("--from", 60), a.num("--to", 120), a.num("--max-delay", 20),
                                                   !a.has("--no-invert"), inv);
    if (a.has("--invert")) inv = true;
    std::printf("Delay B by %.3f ms%s\n", d, inv ? ", inverted" : "");
    Measurement out;
    if (!alignedSum(*A, *B, d, inv, a.num("--gain", 0), out, err)) return fail(err);
    return saveWith(a.pos[0], ms, std::move(out));
}

int cmdMinPhase(const Args& a) {
    if (a.pos.empty()) return fail("minphase needs SESSION");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    Measurement* m = pick(ms, a, err);
    if (!m) return fail(err);
    Measurement out;
    if (!minimumPhaseVersion(*m, out, err)) return fail(err);
    return saveWith(a.pos[0], ms, std::move(out));
}

int cmdRemove(const Args& a) {
    if (a.pos.size() < 2) return fail("remove needs SESSION N");
    std::vector<Measurement> ms;
    std::string err;
    if (!loadSession(a.pos[0], ms, err)) return fail(err);
    if (!byIndex(ms, a.pos[1], err)) return fail(err);
    ms.erase(ms.begin() + (std::atoi(a.pos[1].c_str()) - 1));
    if (!saveSession(a.pos[0], ms, err)) return fail(err);
    return 0;
}

bool parseVec(const std::string& s, Vec3& v) {
    std::vector<double> n;
    std::string t = s;
    std::replace(t.begin(), t.end(), 'x', ',');
    if (!parseNumbers(t, n) || n.size() != 3) return false;
    v = {n[0], n[1], n[2]};
    return true;
}

int cmdRoomSim(const Args& a) {
    if (!a.has("-o")) return fail("roomsim needs -o SESSION");
    RoomSimParams p;
    Vec3 dims{p.length, p.width, p.height};
    if (a.has("--room") && !parseVec(a.get("--room"), dims)) return fail("--room LxWxH");
    p.length = dims.x;
    p.width = dims.y;
    p.height = dims.z;
    if (a.has("--src") && !parseVec(a.get("--src"), p.source)) return fail("--src x,y,z");
    if (a.has("--lis") && !parseVec(a.get("--lis"), p.listener)) return fail("--lis x,y,z");
    p.absorption = a.num("--absorb", p.absorption);
    p.sampleRate = a.num("--rate", p.sampleRate);
    p.lengthS = a.num("--seconds", 1.0);
    std::vector<Measurement> ms;
    std::string err;
    if (!loadOrEmpty(a.get("-o"), ms, err)) return fail(err);
    auto h = roomImpulse(p);
    Measurement m;
    m.name = a.get("--name", "Room sim");
    m.date = nowIso();
    m.sampleRate = p.sampleRate;
    m.ir.assign(h.begin(), h.end());
    m.t0 = 0;
    m.window.leftMs = 0;
    m.window.refMs = m.peakMs();
    m.notes = "Simulated " + formatDouble(p.length, 3) + " x " + formatDouble(p.width, 3) + " x " + formatDouble(p.height, 3) +
              " m room, RT60 " + formatDouble(eyringRt60(p), 3) + " s";
    std::printf("%s\n", m.notes.c_str());
    auto modes = roomModes(p, 120);
    std::printf("Modes below 120 Hz:");
    for (size_t i = 0; i < modes.size() && i < 24; i++) std::printf(" %.1f(%d%d%d)", modes[i].f, modes[i].nx, modes[i].ny, modes[i].nz);
    std::printf("\n");
    return saveWith(a.get("-o"), ms, std::move(m));
}

int cmdSpl(const Args& a, const AppSettings& s) {
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    double fs = a.num("--rate", s.sampleRate);
    std::string dev = a.get("--in-dev", s.inputDevice);
    int ch = int(a.num("--in-channels", channelsFor(*b, dev, true, s.inputChannels)));
    int use = int(a.num("--in", 1)) - 1;
    SplMeter meter(fs);
    std::string w = a.get("--weighting", "A");
    meter.setWeighting(w == "C" ? Weighting::C : w == "Z" ? Weighting::Z : Weighting::A);
    meter.setTimeConstant(a.get("--speed", "fast") == "slow" ? 1.0 : 0.125);
    double cal = a.num("--spl-cal", s.splCalDb);
    meter.offsetDb = std::isnan(cal) ? 0 : cal;
    std::mutex mu;
    auto st = b->openCapture(dev, int(fs), ch,
                             [&](const float* d, size_t n, int c) {
                                 std::lock_guard<std::mutex> lock(mu);
                                 if (use < c) meter.process(d + use, n, size_t(c));
                             },
                             err);
    if (!st) return fail(err);
    double secs = a.num("--seconds", 5);
    auto t0 = std::chrono::steady_clock::now();
    const char* unit = std::isnan(cal) ? "dBFS" : "dB SPL";
    while (!gStop && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < secs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        std::lock_guard<std::mutex> lock(mu);
        std::fprintf(stderr, "\r%s-weighted: %6.1f %s   Leq %6.1f   Max %6.1f   Peak(Z) %6.1f   ", weightingName(meter.weighting()),
                     meter.levelDb(), unit, meter.leqDb(), meter.maxDb(), meter.peakDb());
    }
    st->stop();
    std::lock_guard<std::mutex> lock(mu);
    std::printf("\nLeq %.1f %s, max %.1f, peak %.1f\n", meter.leqDb(), unit, meter.maxDb(), meter.peakDb());
    return 0;
}

int cmdRta(const Args& a, const AppSettings& s) {
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    double fs = a.num("--rate", s.sampleRate);
    std::string dev = a.get("--in-dev", s.inputDevice);
    int ch = int(a.num("--in-channels", channelsFor(*b, dev, true, s.inputChannels)));
    int use = int(a.num("--in", 1)) - 1;
    RtaSettings rs;
    rs.fftSize = size_t(a.num("--fft", s.rtaFftSize));
    fftWindowFromName(a.get("--window", s.rtaWindow), rs.window);
    rs.averaging = RtaAveraging::Forever;
    Rta rta(fs, rs);
    std::mutex mu;
    std::vector<float> pending;
    auto st = b->openCapture(dev, int(fs), ch,
                             [&](const float* d, size_t n, int c) {
                                 std::lock_guard<std::mutex> lock(mu);
                                 for (size_t i = 0; i < n && use < c; i++) pending.push_back(d[i * size_t(c) + size_t(use)]);
                             },
                             err);
    if (!st) return fail(err);
    // Optional generator on the output (e.g. a sine for THD).
    std::unique_ptr<audio::Stream> out;
    Generator gen(fs);
    std::mutex gm;
    if (a.has("--type")) {
        GeneratorSettings gs;
        if (!genTypeFromName(a.get("--type"), gs.type)) return fail("unknown --type");
        gs.frequency = a.num("--freq", 1000);
        gs.levelDbfs = a.num("--level", -20);
        gs.channelMask = 1u << (int(a.num("--out-ch", 1)) - 1);
        gen.configure(gs);
        std::string od = a.get("--out-dev", s.outputDevice);
        out = b->openPlayback(od, int(fs), int(a.num("--out-channels", channelsFor(*b, od, false, s.outputChannels))),
                              [&](float* d, size_t n, int c) {
                                  std::lock_guard<std::mutex> lock(gm);
                                  gen.render(d, n, c);
                              },
                              err);
        if (!out) return fail(err);
    }
    double secs = a.num("--seconds", 5);
    auto t0 = std::chrono::steady_clock::now();
    while (!gStop && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < secs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::vector<float> x;
        {
            std::lock_guard<std::mutex> lock(mu);
            x.swap(pending);
        }
        rta.push(x.data(), x.size());
    }
    if (out) out->stop();
    st->stop();
    if (rta.frames() == 0) return fail("no input data");
    auto d = rta.distortion();
    std::printf("Averaged %zu spectra (%zu-point FFT)\n", rta.frames(), rs.fftSize);
    std::printf("Peak: %.2f Hz at %.1f dBFS, THD %.4f%%, THD+N %.4f%%\n", d.fundamentalHz, d.fundamentalDb, d.thdPct, d.thdnPct);
    auto c = rta.curve({SmoothingType::Fraction, 1.0 / 3.0}, true, false, 3);
    std::printf("1/3 octave bands (dBFS):\n");
    for (size_t i = 0; i < c.f.size(); i++)
        if (c.f[i] >= 20 && c.f[i] <= 20000) std::printf("  %8.1f Hz %7.1f\n", c.f[i], c.db[i]);
    return 0;
}

int cmdGenerate(const Args& a, const AppSettings& s) {
    std::string err;
    auto b = backendFor(a, s, err);
    if (!b) return fail(err);
    double fs = a.num("--rate", s.sampleRate);
    GeneratorSettings gs;
    if (a.has("--type") && !genTypeFromName(a.get("--type"), gs.type)) return fail("unknown --type");
    gs.frequency = a.num("--freq", gs.frequency);
    gs.levelDbfs = a.num("--level", gs.levelDbfs);
    gs.fStart = a.num("--start", gs.fStart);
    gs.fEnd = a.num("--end", gs.fEnd);
    gs.channelMask = 0;
    for (int c : parseChannels(a.get("--out-ch", "1"))) gs.channelMask |= 1u << c;
    Generator gen(fs);
    gen.configure(gs);
    std::string dev = a.get("--out-dev", s.outputDevice);
    auto st = b->openPlayback(dev, int(fs), int(a.num("--out-channels", channelsFor(*b, dev, false, s.outputChannels))),
                              [&](float* d, size_t n, int c) { gen.render(d, n, c); }, err);
    if (!st) return fail(err);
    double secs = a.num("--seconds", 5);
    std::fprintf(stderr, "Playing %s at %.1f dBFS for %.1f s (Ctrl+C stops)\n", genTypeName(gs.type), gs.levelDbfs, secs);
    auto t0 = std::chrono::steady_clock::now();
    while (!gStop && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < secs)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    st->stop();
    return 0;
}

bool hpOpen(const Args& a, HpDatabase& db) {
    std::string err;
    if (a.pos.empty()) {
        std::fprintf(stderr, "eqmctl: needs a database LOCATION\n");
        return false;
    }
    if (!db.load(a.pos[0], err)) {
        std::fprintf(stderr, "eqmctl: %s\n", err.c_str());
        return false;
    }
    return true;
}

const HpPhone* hpFind(const HpDatabase& db, const std::string& q) {
    auto hits = db.search(q);
    if (hits.empty()) return nullptr;
    for (size_t i : hits)
        if (toLower(db.phones()[i].label()) == toLower(q) || toLower(db.phones()[i].name) == toLower(q)) return &db.phones()[i];
    if (hits.size() > 1)
        std::fprintf(stderr, "note: %zu matches for \"%s\", using %s\n", hits.size(), q.c_str(), db.phones()[hits[0]].label().c_str());
    return &db.phones()[hits[0]];
}

HpChannel hpChannelArg(const Args& a) {
    std::string c = a.get("--channel", "avg");
    return c == "L" || c == "l" ? HpChannel::Left : c == "R" || c == "r" ? HpChannel::Right : HpChannel::Average;
}

int cmdHpList(const Args& a) {
    HpDatabase db;
    if (!hpOpen(a, db)) return 1;
    auto hits = db.search(a.get("--search"));
    for (size_t i : hits) {
        const auto& p = db.phones()[i];
        std::printf("%-60s %s\n", p.label().c_str(), p.price.c_str());
    }
    std::printf("%zu of %zu headphones\n", hits.size(), db.phones().size());
    if (!db.targets().empty()) {
        std::printf("Targets:\n");
        for (const auto& t : db.targets()) std::printf("  %s  [%s]\n", t.name.c_str(), t.group.c_str());
    }
    return 0;
}

bool hpTarget(const Args& a, const HpDatabase& db, std::vector<double>& target, std::string& name) {
    std::string t = a.get("--target");
    std::string err;
    name = t;
    if (t.empty() || t == "flat") {
        target.assign(hpGrid().size(), 0.0);
        name = "flat";
    } else {
        bool found = false;
        for (const auto& x : db.targets())
            if (toLower(x.name) == toLower(t)) found = db.loadTarget(x, target, err);
        if (!found && !loadTargetFile(t, target, err)) {
            std::fprintf(stderr, "eqmctl: target %s: %s\n", t.c_str(), err.c_str());
            return false;
        }
    }
    TargetAdjust adj;
    adj.tiltDbPerOct = a.num("--tilt", 0);
    adj.bassDb = a.num("--bass", 0);
    adj.trebleDb = a.num("--treble", 0);
    target = adjustTarget(target, adj);
    return true;
}

int cmdHpShow(const Args& a) {
    HpDatabase db;
    if (!hpOpen(a, db)) return 1;
    if (a.pos.size() < 2) return fail("hp-show needs LOCATION QUERY");
    const HpPhone* p = hpFind(db, a.pos[1]);
    if (!p) return fail("no headphone matches " + a.pos[1]);
    HpCurve c;
    std::string err;
    if (!db.loadCurve(*p, c, err)) return fail(err);
    std::printf("%s: %s%s, channel imbalance %.1f dB\n", c.name.c_str(), c.hasL() ? "L " : "", c.hasR() ? "R" : "",
                channelImbalanceDb(c));
    auto d = smoothDb(channelCurve(c, hpChannelArg(a)), 1.0 / 6.0);
    double off = normalisationOffset(d, HpNorm::AtFrequency, 500, 60);
    const auto& g = hpGrid();
    for (size_t i = 0; i < g.size(); i += 16) std::printf("%9.1f Hz %7.2f dB\n", g[i], d[i] + off);
    return 0;
}

int cmdHpAutoEq(const Args& a) {
    HpDatabase db;
    if (!hpOpen(a, db)) return 1;
    if (a.pos.size() < 2) return fail("hp-autoeq needs LOCATION QUERY");
    const HpPhone* p = hpFind(db, a.pos[1]);
    if (!p) return fail("no headphone matches " + a.pos[1]);
    HpCurve c;
    std::string err, tname;
    if (!db.loadCurve(*p, c, err)) return fail(err);
    std::vector<double> target;
    if (!hpTarget(a, db, target, tname)) return 1;
    AutoEqSettings s = headphoneEqSettings();
    s.fLow = a.num("--from", s.fLow);
    s.fHigh = a.num("--to", s.fHigh);
    s.maxFilters = int(a.num("--filters", s.maxFilters));
    s.maxBoostDb = a.num("--max-boost", s.maxBoostDb);
    s.maxOverallBoostDb = a.num("--max-overall-boost", s.maxOverallBoostDb);
    s.sampleRate = a.num("--eq-rate", s.sampleRate);
    auto d = smoothDb(channelCurve(c, hpChannelArg(a)), 1.0 / 12.0);
    auto r = headphoneAutoEq(d, target, s);
    std::fprintf(stderr, "%s to %s: RMS error %.2f dB -> %.2f dB with %zu filters\n", c.name.c_str(), tname.c_str(),
                 r.rmsErrorBefore, r.rmsErrorAfter, r.filters.size());
    double boost = 0;
    for (double f : hpGrid()) boost = std::max(boost, 20 * std::log10(std::abs(filtersResponse(r.filters, f, s.sampleRate))));
    EqFormat fmt = EqFormat::EqualizerApo;
    if (a.has("--format") && !eqFormatFromName(a.get("--format"), fmt)) return fail("unknown --format");
    std::string text = exportEq(r.filters, fmt, s.sampleRate, c.name + " -> " + tname, -boost);
    if (a.has("-o")) {
        if (!writeFile(a.get("-o"), text)) return fail("cannot write " + a.get("-o"));
    } else {
        std::fputs(text.c_str(), stdout);
    }
    return 0;
}

int cmdHpImport(const Args& a) {
    HpDatabase db;
    if (!hpOpen(a, db)) return 1;
    if (a.pos.size() < 3) return fail("hp-import needs LOCATION QUERY SESSION");
    const HpPhone* p = hpFind(db, a.pos[1]);
    if (!p) return fail("no headphone matches " + a.pos[1]);
    HpCurve c;
    std::string err;
    if (!db.loadCurve(*p, c, err)) return fail(err);
    std::vector<Measurement> ms;
    if (!loadOrEmpty(a.pos[2], ms, err)) return fail(err);
    Measurement m;
    m.name = c.name;
    m.date = nowIso();
    m.frFreq = hpGrid();
    m.frDb = channelCurve(c, hpChannelArg(a));
    m.notes = "From " + db.dataLocation() + p->file;
    return saveWith(a.pos[2], ms, std::move(m));
}

int cmdBench(const Args& a) {
    auto b = audio::makeSimBackend();
    audio::MeasureRequest r;
    r.outDevice = "sim-out";
    r.inDevice = "sim-in";
    r.outChannels = 2;
    r.inChannels = 2;
    r.settings.sweep.length = parseLength(a.get("--length", "256k"));
    r.settings.timing = TimingRef::Loopback;
    using clock = std::chrono::steady_clock;
    auto ms = [](clock::time_point t) { return std::chrono::duration<double, std::milli>(clock::now() - t).count(); };
    std::string err;
    ProcessResult res;
    auto t = clock::now();
    if (!audio::runSweepMeasurement(*b, r, res, nullptr, err)) return fail(err);
    std::printf("Sweep (%zu samples) simulate + deconvolve: %8.1f ms\n", r.settings.sweep.length, ms(t));
    const Measurement& m = res.measurements[0];
    FrOptions o;
    t = clock::now();
    auto fr = frequencyResponse(m, o);
    std::printf("Frequency response (%zu points, unsmoothed):  %8.1f ms\n", fr.f.size(), ms(t));
    o.smoothing = {SmoothingType::Psychoacoustic, 0};
    o.minPhase = true;
    t = clock::now();
    fr = frequencyResponse(m, o);
    std::printf("Psy-smoothed + minimum/excess phase:     %8.1f ms\n", ms(t));
    Measurement fdw = m;
    fdw.window.freqDependent = true;
    t = clock::now();
    frequencyResponse(fdw, FrOptions{});
    std::printf("Frequency dependent window (15 cycles):  %8.1f ms\n", ms(t));
    t = clock::now();
    auto wf = waterfall(m, WaterfallSettings{});
    std::printf("Waterfall (%zu slices):                   %8.1f ms\n", wf.db.size(), ms(t));
    t = clock::now();
    auto sg = spectrogram(m, SpectrogramSettings{});
    std::printf("Spectrogram (%zu columns):               %8.1f ms\n", sg.timesMs.size(), ms(t));
    t = clock::now();
    DecaySettings ds;
    ds.thirdOctave = true;
    auto dec = decayAnalysis(m, ds);
    std::printf("RT60, %zu third-octave bands:             %8.1f ms\n", dec.size(), ms(t));
    t = clock::now();
    auto dist = harmonicDistortion(m);
    std::printf("Harmonic distortion H2-H9:               %8.1f ms\n", ms(t));
    t = clock::now();
    auto eq = autoEq(m, TargetSettings{}, AutoEqSettings{});
    std::printf("Auto EQ 20-200 Hz (%zu filters):          %8.1f ms\n", eq.filters.size(), ms(t));
    (void)dist;
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || !std::strcmp(argv[1], "-h") || !std::strcmp(argv[1], "--help") || !std::strcmp(argv[1], "help")) {
        std::printf("%s%s\n", kUsage, settingsPath().c_str());
        return argc < 2 ? 1 : 0;
    }
    if (!std::strcmp(argv[1], "--version")) {
        std::printf("eqmctl %s\n", EQM_VERSION);
        return 0;
    }
    std::signal(SIGINT, [](int) { gStop = true; });
    AppSettings s;
    loadSettings(s);
    std::string cmd = argv[1];
    Args a = parse(argc, argv, 2);
    if (cmd == "backends") {
        for (const auto& n : audio::backendNames()) std::printf("%s\n", n.c_str());
        return 0;
    }
    if (cmd == "devices") return cmdDevices(a, s);
    if (cmd == "measure") return cmdMeasure(a, s);
    if (cmd == "info") return cmdInfo(a);
    if (cmd == "fr") return cmdFr(a, s);
    if (cmd == "rt60") return cmdRt60(a);
    if (cmd == "distortion") return cmdDistortion(a);
    if (cmd == "autoeq") return cmdAutoEq(a, s);
    if (cmd == "export-eq") return cmdExportEq(a);
    if (cmd == "import-eq") return cmdImportEq(a);
    if (cmd == "import") return cmdImport(a);
    if (cmd == "export-ir") return cmdExportIr(a);
    if (cmd == "arith") return cmdArith(a);
    if (cmd == "average") return cmdAverage(a);
    if (cmd == "align") return cmdAlign(a);
    if (cmd == "minphase") return cmdMinPhase(a);
    if (cmd == "remove") return cmdRemove(a);
    if (cmd == "roomsim") return cmdRoomSim(a);
    if (cmd == "stepped") return cmdStepped(a, s);
    if (cmd == "spl") return cmdSpl(a, s);
    if (cmd == "rta") return cmdRta(a, s);
    if (cmd == "generate") return cmdGenerate(a, s);
    if (cmd == "bench") return cmdBench(a);
    if (cmd == "hp-list") return cmdHpList(a);
    if (cmd == "hp-show") return cmdHpShow(a);
    if (cmd == "hp-autoeq") return cmdHpAutoEq(a);
    if (cmd == "hp-import") return cmdHpImport(a);
    return fail("unknown command " + cmd + " (see eqmctl --help)");
}
