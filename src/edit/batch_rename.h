#pragma once
// Batch rename: the naming rules used for clips and for the audio files behind them.
#include <string>
#include <vector>

namespace wezt::edit {

struct RenameSpec {
  std::string base;               // when not empty, replaces the whole name
  std::string find, replace;      // replace every occurrence of `find` (empty = nothing to find)
  bool matchCase = false;
  enum class Case { Keep, Upper, Lower } letters = Case::Keep;
  std::string prefix, suffix;
  int numberStart = -1;           // >= 0: append "_NN" counting from this number, one per item in order
  int numberDigits = 2;           // 1..6 zero padding
};

// The new name of the item at `index` (0-based position in the batch).
std::string renameOne(const std::string& name, const RenameSpec& spec, int index);
// Makes a string usable as a file name stem: no path separators or characters Windows refuses, no leading dots or spaces,
// no trailing dots or spaces, at most 120 bytes, never empty.
std::string safeFileStem(const std::string& s);

}  // namespace wezt::edit
