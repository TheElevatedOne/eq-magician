#include "io.hpp"

#include <sndfile.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <nlohmann/json.hpp>
#include <sstream>

#include "signal.hpp"
#include "textutil.hpp"

using nlohmann::json;

namespace eqm {

namespace {

const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const std::vector<uint8_t>& in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = uint32_t(in[i]) << 16 | uint32_t(in[i + 1]) << 8 | in[i + 2];
        for (int k = 3; k >= 0; k--) out += kB64[(v >> (6 * k)) & 63];
    }
    if (i < in.size()) {
        uint32_t v = uint32_t(in[i]) << 16 | (i + 1 < in.size() ? uint32_t(in[i + 1]) << 8 : 0);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += i + 1 < in.size() ? kB64[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

bool unbase64(const std::string& in, std::vector<uint8_t>& out) {
    int map[256];
    std::fill(std::begin(map), std::end(map), -1);
    for (int i = 0; i < 64; i++) map[uint8_t(kB64[i])] = i;
    out.clear();
    out.reserve(in.size() / 4 * 3);
    uint32_t v = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=' || c == '\n' || c == '\r') continue;
        int d = map[uint8_t(c)];
        if (d < 0) return false;
        v = (v << 6) | uint32_t(d);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t((v >> bits) & 0xff));
        }
    }
    return true;
}

std::string floatsToB64(const std::vector<float>& v) {
    std::vector<uint8_t> b(v.size() * 4);
    for (size_t i = 0; i < v.size(); i++) {
        uint32_t u;
        std::memcpy(&u, &v[i], 4);
        for (int k = 0; k < 4; k++) b[i * 4 + size_t(k)] = uint8_t(u >> (8 * k));  // little endian
    }
    return base64(b);
}

bool b64ToFloats(const std::string& s, std::vector<float>& v) {
    std::vector<uint8_t> b;
    if (!unbase64(s, b) || b.size() % 4) return false;
    v.resize(b.size() / 4);
    for (size_t i = 0; i < v.size(); i++) {
        uint32_t u = 0;
        for (int k = 0; k < 4; k++) u |= uint32_t(b[i * 4 + size_t(k)]) << (8 * k);
        std::memcpy(&v[i], &u, 4);
    }
    return true;
}

json calToJson(const Calibration& c) {
    if (c.empty()) return nullptr;
    json j;
    j["path"] = c.path;
    j["f"] = c.f;
    j["db"] = c.db;
    if (c.hasPhase) j["phase"] = c.phaseDeg;
    j["sensFactorDb"] = c.sensFactorDb;
    return j;
}

void calFromJson(const json& j, Calibration& c) {
    c = Calibration{};
    if (!j.is_object()) return;
    c.path = j.value("path", "");
    c.f = j.value("f", std::vector<double>{});
    c.db = j.value("db", std::vector<double>{});
    if (j.contains("phase")) {
        c.phaseDeg = j["phase"].get<std::vector<double>>();
        c.hasPhase = c.phaseDeg.size() == c.f.size();
    }
    c.sensFactorDb = j.value("sensFactorDb", 0.0);
    if (c.db.size() != c.f.size()) c = Calibration{};
}

json windowToJson(const IrWindow& w) {
    return {{"leftShape", windowShapeName(w.leftShape)},
            {"leftMs", w.leftMs},
            {"rightShape", windowShapeName(w.rightShape)},
            {"rightMs", w.rightMs},
            {"refMs", w.refMs},
            {"fdw", w.freqDependent},
            {"fdwCycles", w.fdwCycles}};
}

void windowFromJson(const json& j, IrWindow& w) {
    if (!j.is_object()) return;
    windowShapeFromName(j.value("leftShape", "hann"), w.leftShape);
    windowShapeFromName(j.value("rightShape", "tukey0.25"), w.rightShape);
    w.leftMs = j.value("leftMs", w.leftMs);
    w.rightMs = j.value("rightMs", w.rightMs);
    w.refMs = j.value("refMs", w.refMs);
    w.freqDependent = j.value("fdw", false);
    w.fdwCycles = j.value("fdwCycles", w.fdwCycles);
}

json filtersToJson(const std::vector<FilterSpec>& fl) {
    json a = json::array();
    for (const auto& f : fl)
        a.push_back({{"type", filterTypeName(f.type)}, {"enabled", f.enabled}, {"fc", f.fc}, {"gain", f.gainDb}, {"q", f.q}});
    return a;
}

void filtersFromJson(const json& a, std::vector<FilterSpec>& fl) {
    fl.clear();
    if (!a.is_array()) return;
    for (const auto& j : a) {
        FilterSpec f;
        if (!filterTypeFromName(j.value("type", "PK"), f.type)) continue;
        f.enabled = j.value("enabled", true);
        f.fc = j.value("fc", 1000.0);
        f.gainDb = j.value("gain", 0.0);
        f.q = j.value("q", 0.707);
        fl.push_back(f);
    }
}

}  // namespace

bool saveSession(const std::string& path, const std::vector<Measurement>& ms, std::string& err) {
    json root;
    root["format"] = "eq-magician-session";
    root["version"] = 1;
    json arr = json::array();
    for (const auto& m : ms) {
        json j;
        j["id"] = m.id;
        j["name"] = m.name;
        j["notes"] = m.notes;
        j["date"] = m.date;
        j["color"] = m.color;
        j["visible"] = m.visible;
        j["sampleRate"] = m.sampleRate;
        j["t0"] = m.t0;
        j["levelOffsetDb"] = m.levelOffsetDb;
        j["splCalibrated"] = m.splCalibrated;
        if (m.hasSweep)
            j["sweep"] = {{"fStart", m.sweep.fStart},
                          {"fEnd", m.sweep.fEnd},
                          {"length", m.sweep.length},
                          {"levelDbfs", m.sweep.levelDbfs}};
        j["window"] = windowToJson(m.window);
        if (m.hasIr()) j["ir"] = floatsToB64(m.ir);
        if (!m.frFreq.empty()) {
            j["fr"] = {{"f", m.frFreq}, {"db", m.frDb}};
            if (m.frHasPhase) j["fr"]["phase"] = m.frPhase;
        }
        j["micCal"] = calToJson(m.micCal);
        j["cardCal"] = calToJson(m.cardCal);
        j["eq"] = filtersToJson(m.eq);
        j["eqSampleRate"] = m.eqSampleRate;
        j["inputDevice"] = m.inputDevice;
        j["outputDevice"] = m.outputDevice;
        j["backend"] = m.backend;
        j["inputChannel"] = m.inputChannel;
        j["outputChannel"] = m.outputChannel;
        arr.push_back(std::move(j));
    }
    root["measurements"] = std::move(arr);
    if (!writeFile(path, root.dump(1))) {
        err = "cannot write " + path;
        return false;
    }
    return true;
}

bool loadSession(const std::string& path, std::vector<Measurement>& ms, std::string& err) {
    std::string text;
    if (!readFile(path, text)) {
        err = "cannot open " + path;
        return false;
    }
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || root.value("format", "") != "eq-magician-session") {
        err = path + " is not an EQ Magician session";
        return false;
    }
    ms.clear();
    for (const auto& j : root["measurements"]) {
        Measurement m;
        m.id = j.value("id", int(ms.size()) + 1);
        m.name = j.value("name", "");
        m.notes = j.value("notes", "");
        m.date = j.value("date", "");
        m.color = j.value("color", 0x1f77b4u);
        m.visible = j.value("visible", true);
        m.sampleRate = j.value("sampleRate", 48000.0);
        m.t0 = j.value("t0", size_t(0));
        m.levelOffsetDb = j.value("levelOffsetDb", 0.0);
        m.splCalibrated = j.value("splCalibrated", false);
        if (j.contains("sweep") && j["sweep"].is_object()) {
            const auto& s = j["sweep"];
            m.hasSweep = true;
            m.sweep.sampleRate = m.sampleRate;
            m.sweep.fStart = s.value("fStart", 10.0);
            m.sweep.fEnd = s.value("fEnd", 24000.0);
            m.sweep.length = s.value("length", size_t(1 << 18));
            m.sweep.levelDbfs = s.value("levelDbfs", -12.0);
        }
        if (j.contains("window")) windowFromJson(j["window"], m.window);
        if (j.contains("ir") && !b64ToFloats(j["ir"].get<std::string>(), m.ir)) {
            err = "corrupt impulse response data in " + m.name;
            return false;
        }
        if (m.t0 >= m.ir.size() && !m.ir.empty()) m.t0 = 0;
        if (j.contains("fr")) {
            const auto& f = j["fr"];
            m.frFreq = f.value("f", std::vector<double>{});
            m.frDb = f.value("db", std::vector<double>{});
            if (f.contains("phase")) {
                m.frPhase = f["phase"].get<std::vector<double>>();
                m.frHasPhase = m.frPhase.size() == m.frFreq.size();
            }
            if (m.frDb.size() != m.frFreq.size()) m.frFreq.clear(), m.frDb.clear();
        }
        if (j.contains("micCal")) calFromJson(j["micCal"], m.micCal);
        if (j.contains("cardCal")) calFromJson(j["cardCal"], m.cardCal);
        if (j.contains("eq")) filtersFromJson(j["eq"], m.eq);
        m.eqSampleRate = j.value("eqSampleRate", 48000.0);
        m.inputDevice = j.value("inputDevice", "");
        m.outputDevice = j.value("outputDevice", "");
        m.backend = j.value("backend", "");
        m.inputChannel = j.value("inputChannel", 0);
        m.outputChannel = j.value("outputChannel", 0);
        ms.push_back(std::move(m));
    }
    return true;
}

bool exportFrequencyResponse(const std::string& path, const Measurement& m, const FrOptions& o, std::string& err) {
    auto r = frequencyResponse(m, o);
    std::ostringstream s;
    s << "* Measurement data measured by EQ Magician\n";
    s << "* Source: " << m.name << "\n";
    s << "* Date: " << m.date << "\n";
    s << "* Smoothing: " << smoothingName(o.smoothing) << (o.applyEq ? ", EQ applied" : "") << "\n";
    s << "* Units: " << (m.splCalibrated ? "dB SPL" : "dBFS") << "\n";
    s << "* Freq(Hz) SPL(dB) Phase(degrees)\n";
    char buf[96];
    for (size_t i = 0; i < r.f.size(); i++) {
        std::snprintf(buf, sizeof buf, "%.6f %.3f %.4f\n", r.f[i], r.db[i], r.phaseDeg[i]);
        s << buf;
    }
    if (!writeFile(path, s.str())) {
        err = "cannot write " + path;
        return false;
    }
    return true;
}

bool importFrequencyResponse(const std::string& path, Measurement& m, std::string& err) {
    std::string text;
    if (!readFile(path, text)) {
        err = "cannot open " + path;
        return false;
    }
    m = Measurement{};
    m.name = baseName(path);
    m.date = nowIso();
    m.frHasPhase = true;
    std::vector<double> v;
    for (const auto& line : split(text, '\n')) {
        if (!parseNumbers(line, v) || v.size() < 2 || v[0] <= 0) continue;
        if (!m.frFreq.empty() && v[0] <= m.frFreq.back()) continue;  // keep it strictly increasing
        m.frFreq.push_back(v[0]);
        m.frDb.push_back(v[1]);
        if (v.size() >= 3)
            m.frPhase.push_back(v[2]);
        else
            m.frHasPhase = false;
    }
    if (m.frFreq.size() < 2) {
        err = "no frequency response data in " + path + " (expected \"frequency dB [phase]\" lines)";
        return false;
    }
    if (!m.frHasPhase) m.frPhase.clear();
    m.sampleRate = m.frFreq.back() > 24000 ? 96000 : 48000;
    m.notes = "Imported from " + path;
    return true;
}

bool readAudioFile(const std::string& path, std::vector<std::vector<float>>& channels, double& fs, std::string& err) {
    SF_INFO info{};
    SNDFILE* f = sf_open(path.c_str(), SFM_READ, &info);
    if (!f) {
        err = std::string("cannot read ") + path + ": " + sf_strerror(nullptr);
        return false;
    }
    std::vector<float> buf(size_t(info.frames) * size_t(info.channels));
    sf_count_t got = sf_readf_float(f, buf.data(), info.frames);
    sf_close(f);
    channels.assign(size_t(info.channels), std::vector<float>(size_t(got)));
    for (sf_count_t i = 0; i < got; i++)
        for (int c = 0; c < info.channels; c++)
            channels[size_t(c)][size_t(i)] = buf[size_t(i) * size_t(info.channels) + size_t(c)];
    fs = info.samplerate;
    return true;
}

bool writeAudioFile(const std::string& path, const std::vector<std::vector<float>>& channels, double fs, std::string& err) {
    if (channels.empty()) {
        err = "nothing to write";
        return false;
    }
    SF_INFO info{};
    info.samplerate = int(fs);
    info.channels = int(channels.size());
    info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    SNDFILE* f = sf_open(path.c_str(), SFM_WRITE, &info);
    if (!f) {
        err = std::string("cannot write ") + path + ": " + sf_strerror(nullptr);
        return false;
    }
    size_t n = channels[0].size();
    std::vector<float> buf(n * channels.size());
    for (size_t i = 0; i < n; i++)
        for (size_t c = 0; c < channels.size(); c++) buf[i * channels.size() + c] = i < channels[c].size() ? channels[c][i] : 0.0f;
    sf_writef_float(f, buf.data(), sf_count_t(n));
    sf_close(f);
    return true;
}

bool exportImpulseWav(const std::string& path, const Measurement& m, bool normalise, bool keepPre, std::string& err) {
    if (!m.hasIr()) {
        err = m.name + " has no impulse response (imported frequency response)";
        return false;
    }
    std::vector<float> x(keepPre ? m.ir.begin() : m.ir.begin() + long(m.t0), m.ir.end());
    if (normalise) {
        float pk = 0;
        for (float v : x) pk = std::max(pk, std::fabs(v));
        if (pk > 0)
            for (float& v : x) v /= pk;
    }
    return writeAudioFile(path, {x}, m.sampleRate, err);
}

bool importImpulseWav(const std::string& path, std::vector<Measurement>& out, std::string& err) {
    std::vector<std::vector<float>> ch;
    double fs = 0;
    if (!readAudioFile(path, ch, fs, err)) return false;
    out.clear();
    for (size_t c = 0; c < ch.size(); c++) {
        Measurement m;
        m.name = baseName(path) + (ch.size() > 1 ? " ch" + std::to_string(c + 1) : "");
        m.date = nowIso();
        m.sampleRate = fs;
        m.ir = ch[c];
        if (m.ir.empty()) continue;
        m.t0 = m.peakIndex();
        // Keep the windows within the data.
        m.window.leftMs = std::min(m.window.leftMs, double(m.t0) * 1000.0 / fs);
        m.notes = "Imported from " + path;
        out.push_back(std::move(m));
    }
    if (out.empty()) {
        err = path + " holds no samples";
        return false;
    }
    return true;
}

const std::vector<EqFormat>& eqFormats() {
    static const std::vector<EqFormat> f = {EqFormat::Generic,  EqFormat::EqualizerApo, EqFormat::CamillaDsp,
                                            EqFormat::EasyEffects, EqFormat::PipeWireFilterChain, EqFormat::MiniDsp,
                                            EqFormat::Wavelet};
    return f;
}

const char* eqFormatName(EqFormat f) {
    switch (f) {
        case EqFormat::Generic: return "generic";
        case EqFormat::EqualizerApo: return "apo";
        case EqFormat::CamillaDsp: return "camilladsp";
        case EqFormat::EasyEffects: return "easyeffects";
        case EqFormat::PipeWireFilterChain: return "pipewire";
        case EqFormat::MiniDsp: return "minidsp";
        case EqFormat::Wavelet: return "graphiceq";
    }
    return "generic";
}

const char* eqFormatDescription(EqFormat f) {
    switch (f) {
        case EqFormat::Generic: return "Filter settings text (generic)";
        case EqFormat::EqualizerApo: return "Equalizer APO config";
        case EqFormat::CamillaDsp: return "CamillaDSP YAML";
        case EqFormat::EasyEffects: return "EasyEffects output preset";
        case EqFormat::PipeWireFilterChain: return "PipeWire filter-chain module";
        case EqFormat::MiniDsp: return "miniDSP biquad coefficients";
        case EqFormat::Wavelet: return "GraphicEQ (Wavelet, Equalizer APO)";
    }
    return "";
}

const char* eqFormatExtension(EqFormat f) {
    switch (f) {
        case EqFormat::CamillaDsp: return ".yml";
        case EqFormat::EasyEffects: return ".json";
        case EqFormat::PipeWireFilterChain: return ".conf";
        default: return ".txt";
    }
}

bool eqFormatFromName(const std::string& s, EqFormat& f) {
    for (EqFormat e : eqFormats())
        if (s == eqFormatName(e)) {
            f = e;
            return true;
        }
    return false;
}

namespace {

std::string fmt(const char* f, double a) {
    char b[64];
    std::snprintf(b, sizeof b, f, a);
    return b;
}

const char* apoType(FilterType t) {
    switch (t) {
        case FilterType::PK: return "PK";
        case FilterType::LS: return "LSC";
        case FilterType::HS: return "HSC";
        case FilterType::LP: return "LPQ";
        case FilterType::HP: return "HPQ";
        case FilterType::LP1: return nullptr;
        case FilterType::HP1: return nullptr;
        case FilterType::BP: return "BP";
        case FilterType::Notch: return "NO";
        case FilterType::AP: return "AP";
    }
    return nullptr;
}

std::string apoLine(int n, const FilterSpec& f, bool generic) {
    std::ostringstream s;
    const char* t = generic ? filterTypeName(f.type) : apoType(f.type);
    char head[48];
    std::snprintf(head, sizeof head, generic ? "Filter %2d: " : "Filter %d: ", n);
    if (!t) {
        s << "# " << head << filterTypeName(f.type) << " " << fmt("%.1f", f.fc) << " Hz (1st order filters are not supported)";
        return s.str();
    }
    s << head << (f.enabled ? "ON" : "OFF") << (generic ? "  " : " ") << t << (generic ? "\t" : " ") << "Fc "
      << fmt(generic ? "%8.2f" : "%.2f", f.fc) << " Hz";
    if (filterTypeHasGain(f.type)) s << " Gain " << fmt(generic ? "%6.2f" : "%.2f", f.gainDb) << " dB";
    if (filterTypeHasQ(f.type)) s << " Q " << fmt(generic ? "%6.3f" : "%.3f", f.q);
    return s.str();
}

const char* camillaType(FilterType t) {
    switch (t) {
        case FilterType::PK: return "Peaking";
        case FilterType::LS: return "Lowshelf";
        case FilterType::HS: return "Highshelf";
        case FilterType::LP: return "Lowpass";
        case FilterType::HP: return "Highpass";
        case FilterType::LP1: return "LowpassFO";
        case FilterType::HP1: return "HighpassFO";
        case FilterType::BP: return "Bandpass";
        case FilterType::Notch: return "Notch";
        case FilterType::AP: return "Allpass";
    }
    return "Peaking";
}

const char* easyType(FilterType t) {
    switch (t) {
        case FilterType::PK: return "Bell";
        case FilterType::LS: return "Lo-shelf";
        case FilterType::HS: return "Hi-shelf";
        case FilterType::LP:
        case FilterType::LP1: return "Lo-pass";
        case FilterType::HP:
        case FilterType::HP1: return "Hi-pass";
        case FilterType::BP: return "Bandpass";
        case FilterType::Notch: return "Notch";
        case FilterType::AP: return "Allpass";
    }
    return "Bell";
}

const char* pwLabel(FilterType t) {
    switch (t) {
        case FilterType::PK: return "bq_peaking";
        case FilterType::LS: return "bq_lowshelf";
        case FilterType::HS: return "bq_highshelf";
        case FilterType::LP: return "bq_lowpass";
        case FilterType::HP: return "bq_highpass";
        case FilterType::BP: return "bq_bandpass";
        case FilterType::Notch: return "bq_notch";
        case FilterType::AP: return "bq_allpass";
        default: return "bq_raw";
    }
}

}  // namespace

std::string exportEq(const std::vector<FilterSpec>& filters, EqFormat format, double fs, const std::string& title,
                     double preampDb) {
    std::ostringstream s;
    std::vector<FilterSpec> on;
    for (const auto& f : filters)
        if (f.enabled) on.push_back(f);
    switch (format) {
        case EqFormat::Generic: {
            s << "Filter Settings file\n\nEQ Magician\nDated: " << nowIso() << "\n\nNotes: " << title
              << "\n\nEqualiser: Generic\n";
            for (size_t i = 0; i < filters.size(); i++) s << apoLine(int(i + 1), filters[i], true) << "\n";
            break;
        }
        case EqFormat::EqualizerApo: {
            s << "# " << title << " (EQ Magician)\n";
            s << "Preamp: " << fmt("%.2f", preampDb) << " dB\n";
            for (size_t i = 0; i < on.size(); i++) s << apoLine(int(i + 1), on[i], false) << "\n";
            break;
        }
        case EqFormat::CamillaDsp: {
            s << "# " << title << " (EQ Magician)\nfilters:\n";
            if (preampDb != 0)
                s << "  preamp:\n    type: Gain\n    parameters:\n      gain: " << fmt("%.2f", preampDb) << "\n";
            for (size_t i = 0; i < on.size(); i++) {
                const auto& f = on[i];
                s << "  peq" << i + 1 << ":\n    type: Biquad\n    parameters:\n      type: " << camillaType(f.type)
                  << "\n      freq: " << fmt("%.2f", f.fc) << "\n";
                if (filterTypeHasGain(f.type)) s << "      gain: " << fmt("%.2f", f.gainDb) << "\n";
                if (filterTypeHasQ(f.type)) s << "      q: " << fmt("%.4f", f.q) << "\n";
            }
            s << "pipeline:\n  - type: Filter\n    channels: [0, 1]\n    names:\n";
            if (preampDb != 0) s << "      - preamp\n";
            for (size_t i = 0; i < on.size(); i++) s << "      - peq" << i + 1 << "\n";
            break;
        }
        case EqFormat::EasyEffects: {
            json bands = json::object();
            for (size_t i = 0; i < on.size(); i++) {
                const auto& f = on[i];
                bool first = f.type == FilterType::LP1 || f.type == FilterType::HP1;
                bands["band" + std::to_string(i)] = {{"frequency", f.fc},
                                                    {"gain", filterTypeHasGain(f.type) ? f.gainDb : 0.0},
                                                    {"mode", "RLC (BT)"},
                                                    {"mute", false},
                                                    {"q", first ? 0.707 : f.q},
                                                    {"slope", "x1"},
                                                    {"solo", false},
                                                    {"type", easyType(f.type)},
                                                    {"width", 4.0}};
            }
            json eq = {{"balance", 0.0},    {"bypass", false},       {"input-gain", preampDb},
                       {"output-gain", 0.0}, {"mode", "IIR"},         {"num-bands", std::max<size_t>(1, on.size())},
                       {"split-channels", false}, {"pitch-left", 0.0}, {"pitch-right", 0.0},
                       {"left", bands},     {"right", bands}};
            json root = {{"output", {{"blocklist", json::array()}, {"equalizer#0", eq}, {"plugins_order", {"equalizer#0"}}}}};
            s << root.dump(4) << "\n";
            break;
        }
        case EqFormat::PipeWireFilterChain: {
            s << "# " << title << " (EQ Magician)\n# Save to ~/.config/pipewire/pipewire.conf.d/ and restart PipeWire.\n";
            s << "context.modules = [\n  { name = libpipewire-module-filter-chain\n    args = {\n";
            s << "      node.description = \"EQ Magician: " << title << "\"\n      media.name = \"EQ Magician: " << title << "\"\n";
            s << "      filter.graph = {\n        nodes = [\n";
            std::vector<std::string> names;
            if (preampDb != 0) {
                s << "          { type = builtin name = preamp label = bq_highshelf control = { \"Freq\" = 0 \"Q\" = 1.0 \"Gain\" = "
                  << fmt("%.2f", preampDb) << " } }\n";
                names.push_back("preamp");
            }
            for (size_t i = 0; i < on.size(); i++) {
                const auto& f = on[i];
                std::string n = "eq_band_" + std::to_string(i + 1);
                names.push_back(n);
                const char* label = pwLabel(f.type);
                if (std::string(label) == "bq_raw") {
                    Biquad b = designBiquad(f, fs);
                    s << "          { type = builtin name = " << n << " label = bq_raw config = { coefficients = [ { rate = "
                      << int(fs) << " b0 = " << fmt("%.12g", b.b0) << " b1 = " << fmt("%.12g", b.b1)
                      << " b2 = " << fmt("%.12g", b.b2) << " a0 = 1.0 a1 = " << fmt("%.12g", b.a1)
                      << " a2 = " << fmt("%.12g", b.a2) << " } ] } }\n";
                } else {
                    s << "          { type = builtin name = " << n << " label = " << label << " control = { \"Freq\" = "
                      << fmt("%.2f", f.fc) << " \"Q\" = " << fmt("%.4f", f.q) << " \"Gain\" = "
                      << fmt("%.2f", filterTypeHasGain(f.type) ? f.gainDb : 0.0) << " } }\n";
                }
            }
            s << "        ]\n";
            if (names.size() > 1) {
                s << "        links = [\n";
                for (size_t i = 0; i + 1 < names.size(); i++)
                    s << "          { output = \"" << names[i] << ":Out\" input = \"" << names[i + 1] << ":In\" }\n";
                s << "        ]\n";
            }
            s << "      }\n      audio.channels = 2\n      audio.position = [ FL FR ]\n";
            s << "      capture.props = {\n        node.name = \"effect_input.eq_magician\"\n        media.class = Audio/Sink\n      }\n";
            s << "      playback.props = {\n        node.name = \"effect_output.eq_magician\"\n        node.passive = true\n      }\n";
            s << "    }\n  }\n]\n";
            break;
        }
        case EqFormat::MiniDsp: {
            // miniDSP expects the feedback coefficients negated.
            for (size_t i = 0; i < on.size(); i++) {
                Biquad b = designBiquad(on[i], fs);
                s << "biquad" << i + 1 << ",\nb0=" << fmt("%.15g", b.b0) << ",\nb1=" << fmt("%.15g", b.b1)
                  << ",\nb2=" << fmt("%.15g", b.b2) << ",\na1=" << fmt("%.15g", -b.a1) << ",\na2=" << fmt("%.15g", -b.a2)
                  << (i + 1 < on.size() ? ",\n" : "\n");
            }
            break;
        }
        case EqFormat::Wavelet: {
            s << "GraphicEQ: ";
            auto grid = logGrid(20, 20000, 12);
            for (size_t i = 0; i < grid.size(); i++) {
                double db = 20.0 * std::log10(std::abs(filtersResponse(on, grid[i], fs))) + preampDb;
                s << fmt("%.0f", grid[i]) << " " << fmt("%.1f", db) << (i + 1 < grid.size() ? "; " : "\n");
            }
            break;
        }
    }
    return s.str();
}

bool importEq(const std::string& text, std::vector<FilterSpec>& filters, double* preampDb, std::string& err) {
    filters.clear();
    if (preampDb) *preampDb = 0;
    for (const auto& raw : split(text, '\n')) {
        std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line);
        std::vector<std::string> tok;
        for (std::string t; is >> t;) tok.push_back(t);
        if (tok.empty()) continue;
        std::string t0 = toLower(tok[0]);
        if (t0 == "preamp:" && tok.size() >= 2) {
            if (preampDb) *preampDb = std::atof(tok[1].c_str());
            continue;
        }
        if (t0 != "filter" && t0.rfind("filter", 0) != 0) continue;
        // Find ON/OFF then the type.
        size_t i = 0;
        while (i < tok.size() && tok[i] != "ON" && tok[i] != "OFF") i++;
        if (i + 1 >= tok.size()) continue;
        FilterSpec f;
        f.enabled = tok[i] == "ON";
        std::string type = tok[i + 1];
        if (type == "None") continue;
        if (type == "LP" || type == "HP") {
            f.type = type == "LP" ? FilterType::LP : FilterType::HP;
            f.q = 0.707;
        } else if (type == "LS" || type == "HS") {
            f.type = type == "LS" ? FilterType::LS : FilterType::HS;
            f.q = 0.707;
        } else if (!filterTypeFromName(type, f.type)) {
            continue;
        }
        for (size_t k = i + 2; k + 1 < tok.size(); k++) {
            if (tok[k] == "Fc") f.fc = std::atof(tok[k + 1].c_str());
            if (tok[k] == "Gain") f.gainDb = std::atof(tok[k + 1].c_str());
            if (tok[k] == "Q") f.q = std::atof(tok[k + 1].c_str());
            if (tok[k] == "BW" && k + 2 < tok.size() && tok[k + 1] == "Oct") {
                double n = std::atof(tok[k + 2].c_str());
                if (n > 0) f.q = std::sqrt(std::pow(2.0, n)) / (std::pow(2.0, n) - 1.0);
            }
        }
        if (f.fc <= 0) continue;
        filters.push_back(f);
    }
    if (filters.empty()) {
        err = "no filters found (expected \"Filter 1: ON PK Fc 100 Hz Gain -3 dB Q 2\" lines)";
        return false;
    }
    return true;
}

}  // namespace eqm
