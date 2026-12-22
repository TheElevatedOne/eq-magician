#include "stepped.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "fft.hpp"

namespace eqm {

namespace {

const double kPi = 3.14159265358979323846;
const double kFadeS = 0.005;    // raised-cosine fade at both ends of a tone
const double kGapS = 0.02;      // silence between tones
const double kLeadS = 0.05;     // silence before and after the marker
const double kTailS = 0.6;      // recorded after the last tone: room for the delay
const size_t kMarkerLen = 4096;

double db(double power) { return 10 * std::log10(std::max(power, 1e-30)); }

// A short log chirp, 1-8 kHz: sharp in a cross-correlation, and passed by any device worth measuring.
std::vector<double> makeMarker(double rate, double amplitude) {
    std::vector<double> m(kMarkerLen);
    double f1 = 1000, f2 = std::min(8000.0, rate * 0.4), T = double(kMarkerLen) / rate, k = std::log(f2 / f1);
    for (size_t i = 0; i < kMarkerLen; i++) {
        double t = double(i) / rate;
        double phase = 2 * kPi * f1 * T / k * (std::exp(t / T * k) - 1);
        double w = 0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(kMarkerLen - 1));
        m[i] = amplitude * w * std::sin(phase);
    }
    return m;
}

// 7-term Blackman-Harris: side lobes under -180 dB, so the leakage of the fundamental stays far below the
// noise of any real device. The price is a main lobe of 7 bins to either side.
std::vector<double> window(size_t n) {
    static const double a[] = {0.27105140069342, 0.43329793923448, 0.21812299954311, 0.06592544638803,
                               0.01081174209837, 0.00077658482522, 0.00001388721735};
    std::vector<double> w(n);
    for (size_t i = 0; i < n; i++) {
        double x = 2 * kPi * double(i) / double(n), v = a[0], sign = -1;
        for (int k = 1; k < 7; k++, sign = -sign) v += sign * a[k] * std::cos(k * x);
        w[i] = v;
    }
    return w;
}

}  // namespace

std::vector<double> steppedFrequencies(const SteppedSettings& s) {
    std::vector<double> f;
    double top = std::min(s.fEnd, s.sampleRate * 0.45);
    if (!(s.fStart > 0) || s.pointsPerOctave < 1 || top < s.fStart) return f;
    int n = int(std::floor(std::log2(top / s.fStart) * s.pointsPerOctave + 1e-9));
    for (int i = 0; i <= n; i++) f.push_back(s.fStart * std::pow(2.0, double(i) / s.pointsPerOctave));
    // The run ends on the frequency that was asked for, not on the grid point under it.
    if (f.empty() || top / f.back() > std::pow(2.0, 0.25 / s.pointsPerOctave)) f.push_back(top);
    return f;
}

std::vector<double> steppedLevels(const SteppedSettings& s) {
    std::vector<double> l;
    if (!(s.levelStepDb > 0) || s.levelStartDbfs > s.levelDbfs) return l;
    for (double v = s.levelDbfs; v >= s.levelStartDbfs - 1e-9; v -= s.levelStepDb) l.push_back(v);
    std::reverse(l.begin(), l.end());
    return l;
}

bool checkSteppedSettings(const SteppedSettings& s, std::string& err) {
    if (!(s.sampleRate >= 8000)) err = "sample rate too low";
    else if (!(s.levelDbfs <= 0 && s.levelDbfs >= -120)) err = "level must be between -120 and 0 dBFS";
    else if (!(s.dwellS >= 0.05 && s.dwellS <= 10)) err = "dwell must be between 0.05 and 10 s";
    else if (!(s.settleS >= 0 && s.settleS <= 10)) err = "settle time must be between 0 and 10 s";
    else if (s.maxOrder < 2 || s.maxOrder > 20) err = "harmonics: 2 to 20";
    else if (s.minCycles < 18) err = "at least 18 cycles are needed to tell the harmonics apart";
    else if (s.outChannel < 0 || s.inChannel < 0) err = "channels start at 1";
    else if (s.levelSweep) {
        if (!(s.levelFreq >= 5 && s.levelFreq <= s.sampleRate * 0.45)) err = "frequency out of range for this sample rate";
        else if (steppedLevels(s).empty()) err = "the level run needs a start level under --level and a step above 0 dB";
        else if (steppedLevels(s).size() > 400) err = "more than 400 level steps";
    } else {
        if (!(s.fStart >= 5)) err = "start frequency must be 5 Hz or more";
        else if (s.pointsPerOctave < 1 || s.pointsPerOctave > 48) err = "points per octave: 1 to 48";
        else if (steppedFrequencies(s).empty()) err = "the end frequency is under the start frequency";
        else if (steppedFrequencies(s).size() > 1000) err = "more than 1000 frequency steps";
    }
    return err.empty();
}

SteppedStimulus buildSteppedStimulus(const SteppedSettings& s, int outChannels) {
    SteppedStimulus st;
    double rate = s.sampleRate;
    std::vector<std::pair<double, double>> plan;  // frequency, level
    if (s.levelSweep)
        for (double l : steppedLevels(s)) plan.emplace_back(s.levelFreq, l);
    else
        for (double f : steppedFrequencies(s)) plan.emplace_back(f, s.levelDbfs);

    std::vector<double> x;
    auto silence = [&](double secs) { x.insert(x.end(), size_t(std::lround(secs * rate)), 0.0); };
    silence(kLeadS);
    // The marker is played at the run's highest level, never above -6 dBFS.
    st.marker = makeMarker(rate, std::pow(10.0, std::min(s.levelDbfs, -6.0) / 20));
    st.markerStart = x.size();
    x.insert(x.end(), st.marker.begin(), st.marker.end());
    silence(kLeadS);
    size_t fade = size_t(std::lround(kFadeS * rate));
    for (const auto& [f, level] : plan) {
        SteppedStep step;
        step.freq = f;
        step.levelDbfs = level;
        step.start = x.size();
        step.settle = size_t(std::lround(s.settleS * rate)) + fade;
        step.window = size_t(std::lround(std::max(s.dwellS, s.minCycles / f) * rate));
        size_t len = step.settle + step.window + fade;
        double a = std::pow(10.0, level / 20);
        for (size_t i = 0; i < len; i++) {
            double g = 1;
            if (i < fade) g = 0.5 - 0.5 * std::cos(kPi * double(i) / double(fade));
            else if (i >= len - fade) g = 0.5 - 0.5 * std::cos(kPi * double(len - 1 - i) / double(fade));
            x.push_back(a * g * std::sin(2 * kPi * f * double(i) / rate));
        }
        silence(kGapS);
        st.steps.push_back(step);
    }
    st.recordFrames = x.size() + size_t(std::lround(kTailS * rate));
    st.channels.assign(size_t(std::max(outChannels, s.outChannel + 1)), std::vector<double>(x.size(), 0.0));
    st.channels[size_t(s.outChannel)] = std::move(x);
    return st;
}

bool analyseStepped(const SteppedSettings& s, const SteppedStimulus& st, const std::vector<float>& recorded,
                    SteppedResult& out, std::string& err) {
    out = SteppedResult();
    out.sampleRate = s.sampleRate;
    out.levelSweep = s.levelSweep;
    out.maxOrder = s.maxOrder;
    if (st.steps.empty() || recorded.size() < st.marker.size() * 2) {
        err = "nothing was recorded";
        return false;
    }
    double peak = 0;
    for (float v : recorded) peak = std::max(peak, double(std::fabs(v)));
    out.peakDbfs = 20 * std::log10(std::max(peak, 1e-10));

    // Where the marker sits in the recording tells the delay. It is looked for only where it can be: from
    // its place in the stimulus up to the tail that was recorded for this.
    size_t maxDelay = size_t(std::lround(kTailS * s.sampleRate)) - 16;
    size_t span = std::min(recorded.size() - st.markerStart, st.marker.size() + maxDelay);
    size_t n = nextPow2(span + st.marker.size());
    std::vector<double> seg(span);
    for (size_t i = 0; i < span; i++) seg[i] = recorded[st.markerStart + i];
    std::vector<cplx> A = rfft(seg, n), B = rfft(st.marker, n);
    for (size_t i = 0; i < A.size(); i++) A[i] *= std::conj(B[i]);
    std::vector<double> xc = irfft(A, n);
    size_t best = 0;
    double bestV = 0, sum = 0;
    for (size_t i = 0; i <= maxDelay && i < xc.size(); i++) {
        double v = std::fabs(xc[i]);
        sum += v;
        if (v > bestV) {
            bestV = v;
            best = i;
        }
    }
    double mean = sum / double(std::min(maxDelay + 1, xc.size()));
    if (!(bestV > 8 * mean) || bestV < 1e-9) {
        err = "the start marker was not found in the recording: check the connection, the channels and the levels";
        return false;
    }
    out.delayMs = double(best) / s.sampleRate * 1000;

    // NaN is how the settings say "not calibrated": the levels then stay in dBFS.
    const double cal = std::isnan(s.inputCalDb) ? 0.0 : s.inputCalDb;
    out.splCalibrated = !std::isnan(s.inputCalDb) && s.inputCalDb != 0;
    for (const SteppedStep& step : st.steps) {
        size_t from = step.start + best + step.settle;
        if (from + step.window > recorded.size()) {
            err = "the recording ended before the last tone";
            return false;
        }
        size_t nfft = nextPow2(step.window) * 2;
        std::vector<double> w = window(step.window), x(step.window);
        double mean0 = 0, wsum2 = 0;
        for (size_t i = 0; i < step.window; i++) mean0 += recorded[from + i];
        mean0 /= double(step.window);
        for (size_t i = 0; i < step.window; i++) {
            x[i] = (recorded[from + i] - mean0) * w[i];
            wsum2 += w[i] * w[i];
        }
        std::vector<cplx> X = rfft(x, nfft);
        std::vector<double> P(X.size());
        for (size_t k = 0; k < X.size(); k++) P[k] = std::norm(X[k]);
        // Mean-square power of what lies in bins a..b (one-sided), compensated for the window.
        double scale = 2.0 / (double(nfft) * wsum2);
        double binHz = s.sampleRate / double(nfft);
        // The main lobe of the window is 7 bins of the analysed length to either side; one more for drift
        // between the clocks of the output and the input. With 20 cycles in the window the lobes of the
        // fundamental, of its neighbours and of DC stay apart.
        size_t lobe = size_t(std::ceil(8.0 * double(nfft) / double(step.window)));
        auto band = [&](double hz) {
            size_t c = size_t(std::lround(hz / binHz));
            // Follow the peak if the clocks disagree by a little.
            size_t lo = c > lobe / 2 ? c - lobe / 2 : 1, hi = std::min(c + lobe / 2, P.size() - 1);
            size_t pk = c;
            for (size_t k = lo; k <= hi; k++)
                if (P[k] > P[pk]) pk = k;
            size_t a = pk > lobe ? pk - lobe : 1, b = std::min(pk + lobe, P.size() - 1);
            double p = 0;
            for (size_t k = a; k <= b; k++) p += P[k];
            return p * scale;
        };
        double total = 0;
        for (size_t k = lobe + 1; k < P.size(); k++) total += P[k];
        total *= scale;

        SteppedPoint pt;
        pt.freq = step.freq;
        pt.levelDbfs = step.levelDbfs;
        double pf = band(step.freq);
        pt.fundamentalDb = db(2 * pf) + cal;
        double harm = 0;
        for (int order = 2; order <= s.maxOrder; order++) {
            double hz = step.freq * order;
            if (hz > s.sampleRate * 0.47) break;
            double ph = band(hz);
            harm += ph;
            pt.harmonicDb.push_back(db(2 * ph) + cal);
        }
        double rest = std::max(total - pf, 0.0);
        double noise = std::max(rest - harm, 0.0);
        pt.thdPct = pf > 0 ? 100 * std::sqrt(harm / pf) : 0;
        pt.thdnPct = pf > 0 ? 100 * std::sqrt(rest / pf) : 0;
        pt.noiseDb = db(2 * noise) + cal;
        out.points.push_back(std::move(pt));
    }
    if (out.peakDbfs > -0.2) out.warning = "the input clipped: lower the level or the input gain";
    else {
        double weakest = 0;
        for (const auto& p : out.points) weakest = std::min(weakest, p.fundamentalDb - cal);
        if (weakest < -90) out.warning = "some tones arrived under -90 dBFS: the distortion figures there are mostly noise";
    }
    return true;
}

std::string steppedTable(const SteppedResult& r) {
    std::string out;
    char buf[160];
    int shown = std::min(r.maxOrder, 5);
    std::snprintf(buf, sizeof buf, "%10s %9s %9s %9s %9s", r.levelSweep ? "Level dBFS" : "Freq Hz", r.splCalibrated ? "Fund SPL" : "Fund dBFS",
                  "THD %", "THD+N %", "Noise dB");
    out += buf;
    for (int o = 2; o <= shown; o++) {
        std::snprintf(buf, sizeof buf, " %8s", ("H" + std::to_string(o) + " dB").c_str());
        out += buf;
    }
    out += "\n";
    for (const auto& p : r.points) {
        std::snprintf(buf, sizeof buf, "%10.1f %9.2f %9.4f %9.4f %9.1f", r.levelSweep ? p.levelDbfs : p.freq, p.fundamentalDb, p.thdPct,
                      p.thdnPct, p.noiseDb);
        out += buf;
        for (int o = 2; o <= shown; o++) {
            if (size_t(o - 2) < p.harmonicDb.size())
                std::snprintf(buf, sizeof buf, " %8.1f", p.harmonicDb[size_t(o - 2)]);
            else
                std::snprintf(buf, sizeof buf, " %8s", "-");
            out += buf;
        }
        out += "\n";
    }
    return out;
}

std::string steppedCsv(const SteppedResult& r) {
    std::string out = "frequency_hz,level_dbfs,fundamental_db,thd_percent,thdn_percent,noise_db";
    for (int o = 2; o <= r.maxOrder; o++) out += ",h" + std::to_string(o) + "_db";
    out += "\n";
    char buf[96];
    for (const auto& p : r.points) {
        std::snprintf(buf, sizeof buf, "%.3f,%.2f,%.3f,%.5f,%.5f,%.2f", p.freq, p.levelDbfs, p.fundamentalDb, p.thdPct, p.thdnPct, p.noiseDb);
        out += buf;
        for (int o = 2; o <= r.maxOrder; o++) {
            if (size_t(o - 2) < p.harmonicDb.size()) {
                std::snprintf(buf, sizeof buf, ",%.2f", p.harmonicDb[size_t(o - 2)]);
                out += buf;
            } else {
                out += ",";
            }
        }
        out += "\n";
    }
    return out;
}

}  // namespace eqm
