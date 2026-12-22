#include "settings.hpp"

#include <cstdlib>
#include <filesystem>
#include <sstream>

#include "textutil.hpp"

namespace eqm {

bool IniFile::load(const std::string& path) {
    std::string text;
    if (!readFile(path, text)) return false;
    std::string section;
    for (const auto& raw : split(text, '\n')) {
        std::string line = trim(raw);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        data_[section][trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return true;
}

bool IniFile::save(const std::string& path) const {
    std::ostringstream s;
    for (const auto& [sec, kv] : data_) {
        s << "[" << sec << "]\n";
        for (const auto& [k, v] : kv) s << k << " = " << v << "\n";
        s << "\n";
    }
    return writeFile(path, s.str());
}

std::string IniFile::get(const std::string& section, const std::string& key, const std::string& def) const {
    auto a = data_.find(section);
    if (a == data_.end()) return def;
    auto b = a->second.find(key);
    return b == a->second.end() ? def : b->second;
}

double IniFile::getDouble(const std::string& section, const std::string& key, double def) const {
    std::string v = get(section, key);
    if (v.empty()) return def;
    if (v == "nan") return std::nan("");
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    return end == v.c_str() ? def : d;
}

int IniFile::getInt(const std::string& section, const std::string& key, int def) const {
    std::string v = get(section, key);
    return v.empty() ? def : std::atoi(v.c_str());
}

bool IniFile::getBool(const std::string& section, const std::string& key, bool def) const {
    std::string v = toLower(get(section, key));
    if (v.empty()) return def;
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

void IniFile::set(const std::string& section, const std::string& key, const std::string& value) {
    data_[section][key] = value;
}
void IniFile::set(const std::string& section, const std::string& key, double value) {
    set(section, key, std::isnan(value) ? std::string("nan") : formatDouble(value, 10));
}
void IniFile::set(const std::string& section, const std::string& key, int value) {
    set(section, key, std::to_string(value));
}
void IniFile::set(const std::string& section, const std::string& key, bool value) {
    set(section, key, std::string(value ? "true" : "false"));
}

namespace {

std::string joinInts(const std::vector<int>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? "," : "") + std::to_string(v[i] + 1);
    return s;
}

std::vector<int> parseInts(const std::string& s) {
    std::vector<int> out;
    for (const auto& p : split(s, ',')) {
        int v = std::atoi(trim(p).c_str());
        if (v > 0) out.push_back(v - 1);
    }
    return out;
}

}  // namespace

void AppSettings::load(const IniFile& ini) {
    backend = ini.get("audio", "backend", backend);
    outputDevice = ini.get("audio", "output", outputDevice);
    inputDevice = ini.get("audio", "input", inputDevice);
    sampleRate = ini.getInt("audio", "rate", sampleRate);
    outputChannels = ini.getInt("audio", "output_channels", outputChannels);
    inputChannels = ini.getInt("audio", "input_channels", inputChannels);

    auto& m = measure;
    m.sweep.sampleRate = sampleRate;
    m.sweep.fStart = ini.getDouble("sweep", "start_hz", m.sweep.fStart);
    m.sweep.fEnd = ini.getDouble("sweep", "end_hz", m.sweep.fEnd);
    m.sweep.length = size_t(ini.getInt("sweep", "length", int(m.sweep.length)));
    m.sweep.levelDbfs = ini.getDouble("sweep", "level_dbfs", m.sweep.levelDbfs);
    m.repetitions = ini.getInt("sweep", "repetitions", m.repetitions);
    m.tailS = ini.getDouble("sweep", "tail_s", m.tailS);
    m.outChannel = ini.getInt("sweep", "output_channel", m.outChannel + 1) - 1;
    auto ins = parseInts(ini.get("sweep", "inputs", joinInts(m.inputs)));
    if (!ins.empty()) m.inputs = ins;
    timingRefFromName(ini.get("sweep", "timing", timingRefName(m.timing)), m.timing);
    m.refInChannel = ini.getInt("sweep", "ref_input", m.refInChannel + 1) - 1;
    m.refOutChannel = ini.getInt("sweep", "ref_output", m.refOutChannel + 1) - 1;
    m.loopbackPlaysSweep = ini.getBool("sweep", "loopback_plays_sweep", m.loopbackPlaysSweep);

    micCalPath = ini.get("calibration", "mic", micCalPath);
    cardCalPath = ini.get("calibration", "soundcard", cardCalPath);
    splCalDb = ini.getDouble("calibration", "spl_offset_db", splCalDb);

    parseSmoothing(ini.get("analysis", "smoothing", smoothingName(smoothing)), smoothing);
    windowShapeFromName(ini.get("analysis", "left_window", windowShapeName(window.leftShape)), window.leftShape);
    windowShapeFromName(ini.get("analysis", "right_window", windowShapeName(window.rightShape)), window.rightShape);
    window.leftMs = ini.getDouble("analysis", "left_ms", window.leftMs);
    window.rightMs = ini.getDouble("analysis", "right_ms", window.rightMs);
    window.freqDependent = ini.getBool("analysis", "fdw", window.freqDependent);
    window.fdwCycles = ini.getDouble("analysis", "fdw_cycles", window.fdwCycles);
    m.window = window;

    rtaFftSize = ini.getInt("rta", "fft", rtaFftSize);
    rtaWindow = ini.get("rta", "window", rtaWindow);
    rtaAveraging = ini.getDouble("rta", "averaging", rtaAveraging);
    lastDir = ini.get("files", "last_dir", lastDir);
    hpLocation = ini.get("headphones", "location", hpLocation);
}

void AppSettings::store(IniFile& ini) const {
    ini.set("audio", "backend", backend);
    ini.set("audio", "output", outputDevice);
    ini.set("audio", "input", inputDevice);
    ini.set("audio", "rate", sampleRate);
    ini.set("audio", "output_channels", outputChannels);
    ini.set("audio", "input_channels", inputChannels);
    const auto& m = measure;
    ini.set("sweep", "start_hz", m.sweep.fStart);
    ini.set("sweep", "end_hz", m.sweep.fEnd);
    ini.set("sweep", "length", int(m.sweep.length));
    ini.set("sweep", "level_dbfs", m.sweep.levelDbfs);
    ini.set("sweep", "repetitions", m.repetitions);
    ini.set("sweep", "tail_s", m.tailS);
    ini.set("sweep", "output_channel", m.outChannel + 1);
    ini.set("sweep", "inputs", joinInts(m.inputs));
    ini.set("sweep", "timing", std::string(timingRefName(m.timing)));
    ini.set("sweep", "ref_input", m.refInChannel + 1);
    ini.set("sweep", "ref_output", m.refOutChannel + 1);
    ini.set("sweep", "loopback_plays_sweep", m.loopbackPlaysSweep);
    ini.set("calibration", "mic", micCalPath);
    ini.set("calibration", "soundcard", cardCalPath);
    ini.set("calibration", "spl_offset_db", splCalDb);
    ini.set("analysis", "smoothing", smoothingName(smoothing));
    ini.set("analysis", "left_window", std::string(windowShapeName(window.leftShape)));
    ini.set("analysis", "right_window", std::string(windowShapeName(window.rightShape)));
    ini.set("analysis", "left_ms", window.leftMs);
    ini.set("analysis", "right_ms", window.rightMs);
    ini.set("analysis", "fdw", window.freqDependent);
    ini.set("analysis", "fdw_cycles", window.fdwCycles);
    ini.set("rta", "fft", rtaFftSize);
    ini.set("rta", "window", rtaWindow);
    ini.set("rta", "averaging", rtaAveraging);
    ini.set("files", "last_dir", lastDir);
    ini.set("headphones", "location", hpLocation);
}

std::string configDir() {
    std::filesystem::path base;
#ifdef _WIN32
    if (const char* a = std::getenv("APPDATA")) base = a;
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) base = std::filesystem::path(h) / "Library" / "Application Support";
#else
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x)
        base = x;
    else if (const char* h = std::getenv("HOME"))
        base = std::filesystem::path(h) / ".config";
#endif
    if (base.empty()) base = ".";
    auto dir = base / "eq-magician";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.string();
}

std::string settingsPath() { return (std::filesystem::path(configDir()) / "settings.ini").string(); }

bool loadSettings(AppSettings& s) {
    IniFile ini;
    bool ok = ini.load(settingsPath());
    s.load(ini);
    return ok;
}

bool saveSettings(const AppSettings& s) {
    IniFile ini;
    ini.load(settingsPath());
    s.store(ini);
    return ini.save(settingsPath());
}

}  // namespace eqm
