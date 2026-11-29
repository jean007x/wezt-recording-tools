#pragma once
// Headphone monitoring for a speaker layout: every speaker feed is placed at its direction with a
// spherical-head model (interaural time and level difference, head-shadow low-pass on the far ear).
// This is a simple model, good for checking a mix; it is not a measured-HRTF renderer.
#include <vector>

#include "dsp/biquad.h"
#include "immersive/headfit.h"

#include "engine/graph.h"
#include "immersive/layout.h"

namespace wezt::immersive {

class BinauralMonitor : public Processor {
 public:
  explicit BinauralMonitor(const SpeakerLayout& layout);
  void setProfile(const HeadProfile& p) { profile_ = clampProfile(p); }   // before prepare(); the default is an average head
  void prepare(double sampleRate, std::size_t maxFrames) override;
  void process(const AudioBuffer& in, AudioBuffer& out) override;  // in: one channel per speaker; out: 2 channels (L, R)
  std::size_t latencySamples() const override { return 0; }

 private:
  struct Path {
    float delay = 0.f;      // samples, far ear only
    bool farIsLeft = false;
    float farGain = 1.f, lpCoef = 1.f;
    bool lfe = false, center = false;  // centre-plane speakers go to both ears unfiltered
    std::vector<float> ring;  // delay line for the far ear
    std::size_t pos = 0;
    float lpState = 0.f;
    bool notched = false;          // raised or lowered speakers get the pinna notch on the near ear
    dsp::Biquad notch;
  };
  SpeakerLayout layout_;
  std::vector<Path> paths_;
  HeadProfile profile_;
  double rate_ = 48000.0;
};

}  // namespace wezt::immersive
