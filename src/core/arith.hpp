// Trace arithmetic, averaging and the alignment tool. Results are new measurements; levels are
// baked into the result so it can be combined further.
#pragma once

#include <string>
#include <vector>

#include "measurement.hpp"

namespace eqm {

enum class ArithOp { Add, Subtract, Multiply, Divide, MagDivide, Invert, Merge };
const char* arithOpName(ArithOp op);  // "A + B", ...
bool arithOpFromName(const std::string& s, ArithOp& op);  // "add", "sub", "mul", "div", "magdiv", "inv", "merge"

// A op B. For Merge, mergeHz is where B (below) hands over to A (above).
bool arithmetic(const Measurement& a, const Measurement& b, ArithOp op, Measurement& out, std::string& err,
                double mergeHz = 200);

enum class AverageMode { Vector, Db, Rms };
bool average(const std::vector<const Measurement*>& in, AverageMode mode, Measurement& out, std::string& err);

// A + B with B delayed, inverted and scaled (alignment tool).
bool alignedSum(const Measurement& a, const Measurement& b, double delayBms, bool invertB, double gainBdb,
                Measurement& out, std::string& err);
// Delay (and polarity) of B that maximises the summed level between f1 and f2.
double autoAlignDelayMs(const Measurement& a, const Measurement& b, double f1, double f2, double maxDelayMs,
                        bool allowInvert, bool& invert);

bool minimumPhaseVersion(const Measurement& m, Measurement& out, std::string& err);
void invertPolarity(Measurement& m);
// Move time zero by `ms` (positive = later); integer samples.
void shiftTimeZero(Measurement& m, double ms);

}  // namespace eqm
