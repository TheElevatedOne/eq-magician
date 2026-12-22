// Small text helpers shared by the file parsers.
#pragma once

#include <string>
#include <vector>

namespace eqm {

std::string toLower(std::string s);
std::string trim(const std::string& s);
// Parse a line of numbers separated by spaces, tabs, commas or semicolons. Returns false if the line
// holds anything that is not a number (comments, headers).
bool parseNumbers(const std::string& line, std::vector<double>& out);
std::string formatDouble(double v, int precision = 6);
std::vector<std::string> split(const std::string& s, char sep);
bool readFile(const std::string& path, std::string& out);
bool writeFile(const std::string& path, const std::string& data);
std::string baseName(const std::string& path);  // file name without directory and extension
std::string nowIso();                           // local time, "2026-10-26 22:54:01"

}  // namespace eqm
