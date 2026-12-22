// Application settings shared by the CLI and the GUI, stored as an INI file in the user's config
// directory ($XDG_CONFIG_HOME/eq-magician/settings.ini, %APPDATA%\eq-magician, ~/Library/Application Support).
#pragma once

#include <map>
#include <string>

#include "analysis.hpp"
#include "measurement.hpp"
#include "sweepproc.hpp"

namespace eqm {

class IniFile {
public:
    bool load(const std::string& path);
    bool save(const std::string& path) const;
    std::string get(const std::string& section, const std::string& key, const std::string& def = "") const;
    double getDouble(const std::string& section, const std::string& key, double def) const;
    int getInt(const std::string& section, const std::string& key, int def) const;
    bool getBool(const std::string& section, const std::string& key, bool def) const;
    void set(const std::string& section, const std::string& key, const std::string& value);
    void set(const std::string& section, const std::string& key, double value);
    void set(const std::string& section, const std::string& key, int value);
    void set(const std::string& section, const std::string& key, bool value);

private:
    std::map<std::string, std::map<std::string, std::string>> data_;
};

struct AppSettings {
    // Audio
    std::string backend = "auto";  // auto, pipewire, pulse, portaudio, sim
    std::string outputDevice;      // "" = default
    std::string inputDevice;
    int sampleRate = 48000;
    int outputChannels = 2;
    int inputChannels = 2;
    // Sweep measurement
    SweepMeasureSettings measure;
    std::string micCalPath, cardCalPath;
    double splCalDb = std::nan("");  // input dBFS -> dB SPL, NaN = not calibrated
    // Analysis defaults
    Smoothing smoothing{SmoothingType::Fraction, 1.0 / 12.0};
    IrWindow window;
    // RTA
    int rtaFftSize = 32768;
    std::string rtaWindow = "blackman-harris";
    double rtaAveraging = 0.8;  // exponential averaging factor, 0 = none
    // Headphone comparison (squig.link compatible database)
    std::string hpLocation = "https://squig.link/";
    // Files
    std::string lastDir;

    void load(const IniFile& ini);
    void store(IniFile& ini) const;
};

std::string configDir();  // created if missing
std::string settingsPath();
bool loadSettings(AppSettings& s);
bool saveSettings(const AppSettings& s);

}  // namespace eqm
