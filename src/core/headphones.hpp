// Headphone / IEM frequency response comparison in the style of squig.link (CrinGraph): reading
// squig.link-compatible databases (phone_book.json, "<file> L.txt" / "<file> R.txt", "<name>
// Target.txt", targets listed in config.js), resampling to a common 1/48 octave grid, smoothing,
// normalisation, channel imbalance and target adjustment (tilt, bass, treble).
#pragma once

#include <string>
#include <vector>

#include "autoeq.hpp"

namespace eqm {

struct HpPhone {
    std::string brand;
    std::string name;  // display name including the variant suffix
    std::string file;  // base file name in the database
    std::string price, reviewScore, reviewLink, shopLink;
    std::string label() const { return brand.empty() ? name : brand + " " + name; }
};

struct HpTarget {
    std::string group;  // e.g. "Neutral", "Reference"
    std::string name;   // file is "<name> Target.txt"
};

// Frequency response of one headphone on hpGrid(); empty vectors for missing channels.
struct HpCurve {
    std::string name;
    std::vector<double> l, r;
    bool hasL() const { return !l.empty(); }
    bool hasR() const { return !r.empty(); }
};

class HpDatabase {
public:
    // location: a squig.link site ("https://squig.link/"), its data directory, a phone_book.json
    // URL or a local folder laid out the same way.
    bool load(const std::string& location, std::string& err);
    bool loadCurve(const HpPhone& p, HpCurve& out, std::string& err) const;
    bool loadTarget(const HpTarget& t, std::vector<double>& db, std::string& err) const;  // on hpGrid()
    const std::vector<HpPhone>& phones() const { return phones_; }
    const std::vector<HpTarget>& targets() const { return targets_; }
    const std::string& dataLocation() const { return data_; }
    // Case-insensitive search over brand and name (all words must match).
    std::vector<size_t> search(const std::string& query) const;

private:
    std::string data_;
    std::vector<HpPhone> phones_;
    std::vector<HpTarget> targets_;
};

bool parsePhoneBook(const std::string& json, std::vector<HpPhone>& out, std::string& err);
std::vector<HpTarget> parseConfigTargets(const std::string& configJs);
std::string parseConfigDir(const std::string& configJs);  // DIR = "data/" -> "data/"
// Frequency response text: "freq dB [phase]" lines, separated by tabs, spaces or commas; comment and
// header lines are skipped.
bool parseFrText(const std::string& text, std::vector<double>& f, std::vector<double>& db);

// 20 Hz – 20 kHz at 1/48 octave.
const std::vector<double>& hpGrid();
std::vector<double> resampleTo(const std::vector<double>& f, const std::vector<double>& db, const std::vector<double>& grid);
// Moving average over `octaves` on a log grid with `ppo` points per octave (0 = none).
std::vector<double> smoothDb(const std::vector<double>& db, double octaves, int ppo = 48);

enum class HpChannel { Average, Left, Right };
std::vector<double> channelCurve(const HpCurve& c, HpChannel ch);
// Largest |L - R| between 100 Hz and 10 kHz (1/3 octave smoothed), 0 if one channel is missing.
double channelImbalanceDb(const HpCurve& c);

enum class HpNorm { Level, AtFrequency };
// Offset (dB) to add so the curve has `targetDb` at `hz`, or as its mean level from 100 Hz to 10 kHz.
double normalisationOffset(const std::vector<double>& db, HpNorm mode, double hz, double targetDb);

struct TargetAdjust {
    double tiltDbPerOct = 0;  // around 1 kHz
    double bassDb = 0;        // low shelf at bassHz
    double bassHz = 105;
    double trebleDb = 0;      // high shelf at trebleHz
    double trebleHz = 2500;
};
std::vector<double> adjustTarget(const std::vector<double>& db, const TargetAdjust& a);

// AutoEQ defaults that suit headphones: 20 Hz – 12 kHz, Q up to 4, 8 filters, shelves allowed, ±6 dB boost.
AutoEqSettings headphoneEqSettings();
// EQ a curve (on hpGrid()) towards a target (on hpGrid()); the target level follows the curve.
AutoEqResult headphoneAutoEq(const std::vector<double>& db, const std::vector<double>& target, const AutoEqSettings& s);
// A target loaded from a "freq dB" text file, on hpGrid().
bool loadTargetFile(const std::string& path, std::vector<double>& db, std::string& err);

}  // namespace eqm
