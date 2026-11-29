#include "edit/batch_rename.h"

#include <algorithm>
#include <cctype>

namespace wezt::edit {

namespace {
std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); }); return s; }
}

std::string renameOne(const std::string& name, const RenameSpec& spec, int index) {
  std::string s = spec.base.empty() ? name : spec.base;
  if (!spec.find.empty()) {
    const std::string hay = spec.matchCase ? s : lower(s), needle = spec.matchCase ? spec.find : lower(spec.find);
    std::string out;
    std::size_t i = 0;
    while (i < s.size()) {
      if (hay.compare(i, needle.size(), needle) == 0) { out += spec.replace; i += needle.size(); }
      else out += s[i++];
    }
    s = out;
  }
  if (spec.letters == RenameSpec::Case::Upper) std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  else if (spec.letters == RenameSpec::Case::Lower) s = lower(s);
  s = spec.prefix + s + spec.suffix;
  if (spec.numberStart >= 0) {
    std::string n = std::to_string(spec.numberStart + index);
    const std::size_t digits = static_cast<std::size_t>(std::clamp(spec.numberDigits, 1, 6));
    if (n.size() < digits) n.insert(0, digits - n.size(), '0');
    s += "_" + n;
  }
  return s;
}

std::string safeFileStem(const std::string& in) {
  std::string s;
  for (unsigned char c : in) {
    if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') s += '_';
    else s += static_cast<char>(c);
  }
  while (!s.empty() && (s.front() == '.' || s.front() == ' ')) s.erase(s.begin());
  while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
  if (s.size() > 120) {   // do not cut a UTF-8 sequence in half
    std::size_t n = 120;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
  }
  // names Windows reserves
  static const char* reserved[] = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "lpt1", "lpt2", "lpt3"};
  std::string l = lower(s);
  for (const char* r : reserved) if (l == r) s += "_";
  return s.empty() ? "untitled" : s;
}

}  // namespace wezt::edit
