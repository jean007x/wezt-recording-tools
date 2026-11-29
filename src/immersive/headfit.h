#pragma once
// Wezt HeadFit: a head profile for headphone monitoring, and a stereo headphone monitor built on it.
//
// What is personal here is a small head model, not a measured HRTF: head width (sets the interaural time
// difference), how strongly the far ear is shadowed, the frequency of the pinna notch that gives height
// cues, and a high-frequency tilt that compensates your headphones. You can enter your head width, derive it
// from a tape-measure circumference, or match it by ear with `profileFromItd` (the delay at which a click
// panned hard to one side seems to sit at that ear). Everything is computed on this computer and nothing is
// sent anywhere. No measured data from any company's database is used.
#include <cstddef>
#include <string>
#include <vector>

#include "engine/audio_buffer.h"

namespace wezt::immersive {

struct HeadProfile {
  std::string name = "Default";
  double headWidthMm = 175.0;    // ear to ear, 140..210
  double shadowDb = 6.0;         // far-ear level drop at 90 degrees, 0..14
  double pinnaNotchHz = 8000.0;  // notch for sounds at ear height, 5000..11000; raised with elevation
  double tiltDb = 0.0;           // high-frequency (above ~4 kHz) compensation for the headphones, -6..6
  double radiusM() const { return headWidthMm / 2000.0; }
};

HeadProfile clampProfile(HeadProfile p);
// ITD (ms) of a hard-left or hard-right source for this head: (r / c) * (pi / 2 + 1).
double maxItdMs(const HeadProfile& p);
// Fits the head width to an interaural delay you matched by ear (0.3 .. 0.9 ms).
HeadProfile profileFromItd(double itdMs, HeadProfile base = {});
// Head circumference around the brow, in mm (500..650): width is about 0.3 of it.
HeadProfile profileFromCircumference(double mm, HeadProfile base = {});

bool saveProfile(const std::string& path, const HeadProfile& p);
bool loadProfile(const std::string& path, HeadProfile& p);
std::string headProfilePath();   // next to the app settings file ("" if unknown)

// Stereo in, stereo out: two virtual speakers 30 degrees left and right, heard through the head model. Works in
// place on a block. Created and configured while audio is stopped; process() allocates nothing.
class HeadphoneMonitor {
 public:
  HeadphoneMonitor();
  ~HeadphoneMonitor();
  HeadphoneMonitor(const HeadphoneMonitor&) = delete;
  HeadphoneMonitor& operator=(const HeadphoneMonitor&) = delete;
  void setProfile(const HeadProfile& p) { profile_ = clampProfile(p); }
  const HeadProfile& profile() const { return profile_; }
  void prepare(double sampleRate, std::size_t maxFrames);
  void process(float* left, float* right, std::size_t frames);

 private:
  struct Impl;
  HeadProfile profile_;
  Impl* impl_ = nullptr;
};

}  // namespace wezt::immersive
