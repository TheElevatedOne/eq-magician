// File formats: sessions (.eqm, JSON), frequency response text files, impulse response WAV files
// and EQ filter export/import for common EQ software.
#pragma once

#include <string>
#include <vector>

#include "analysis.hpp"
#include "measurement.hpp"

namespace eqm {

bool saveSession(const std::string& path, const std::vector<Measurement>& ms, std::string& err);
bool loadSession(const std::string& path, std::vector<Measurement>& ms, std::string& err);

// "freq SPL phase" text, with a commented header (REW compatible).
bool exportFrequencyResponse(const std::string& path, const Measurement& m, const FrOptions& o, std::string& err);
bool importFrequencyResponse(const std::string& path, Measurement& m, std::string& err);

// Impulse response as a 32-bit float WAV (t0 at the first sample unless keepPre). Normalised to the
// peak when `normalise`.
bool exportImpulseWav(const std::string& path, const Measurement& m, bool normalise, bool keepPre, std::string& err);
// Every channel of the file becomes a measurement; t0 = IR peak.
bool importImpulseWav(const std::string& path, std::vector<Measurement>& out, std::string& err);
// Generic audio file loader (any format libsndfile reads), per channel.
bool readAudioFile(const std::string& path, std::vector<std::vector<float>>& channels, double& fs, std::string& err);
bool writeAudioFile(const std::string& path, const std::vector<std::vector<float>>& channels, double fs, std::string& err);

enum class EqFormat { Generic, EqualizerApo, CamillaDsp, EasyEffects, PipeWireFilterChain, MiniDsp, Wavelet };
const char* eqFormatName(EqFormat f);          // "generic", "apo", ...
const char* eqFormatDescription(EqFormat f);
const char* eqFormatExtension(EqFormat f);
bool eqFormatFromName(const std::string& s, EqFormat& f);
const std::vector<EqFormat>& eqFormats();

std::string exportEq(const std::vector<FilterSpec>& filters, EqFormat f, double sampleRate, const std::string& title,
                     double preampDb = 0);
// Equalizer APO / REW generic "Filter N: ON PK Fc 100 Hz Gain -3.0 dB Q 2.00" lines.
bool importEq(const std::string& text, std::vector<FilterSpec>& filters, double* preampDb, std::string& err);

}  // namespace eqm
