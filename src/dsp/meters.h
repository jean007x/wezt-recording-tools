#pragma once
// Level meters with proper ballistics, read from the UI thread while the audio thread feeds them.
//
//  * VU: a rectified average with the classic 300 ms rise (99 % of a steady tone's level after 300 ms, one-pole with a time
//    constant of 65 ms), calibrated so that a steady sine whose RMS equals the reference level reads 0 VU. The reference is
//    where 0 VU sits in dBFS (default -18, a common digital alignment).
//  * K-System (Bob Katz): an RMS meter calibrated so a full-scale sine reads 0 dBFS (that is, 3 dB above its true RMS), with a
//    window of about 600 ms (an exponential average with tau 300 ms), shown relative to a reference of K-20, K-14 or K-12:
//    0 on the scale is 20, 14 or 12 dB below full scale. A peak reading (instant attack, held 1 s, then 12 dB/s) goes with it.
// Both are measured per block from the block's mean and the one-pole coefficient for the block length, which is exact for
// steady signals and a close approximation for changing ones.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace wezt::dsp {

class LevelMeters {
 public:
  static constexpr std::size_t kMaxChannels = 8;
  static constexpr float kFloorDb = -120.f;

  void prepare(double sampleRate) { rate_ = sampleRate > 0 ? sampleRate : 48000.0; reset(); }
  void reset() {
    for (auto& c : ch_) c = State{};
    for (std::size_t i = 0; i < kMaxChannels; ++i) { vuLin_[i].store(0.f, std::memory_order_relaxed); rmsPow_[i].store(0.f, std::memory_order_relaxed); peak_[i].store(0.f, std::memory_order_relaxed); }
  }

  void feed(std::size_t c, const float* x, std::size_t n) {   // audio thread
    if (c >= kMaxChannels || n == 0) return;
    State& s = ch_[c];
    double sumAbs = 0, sumSq = 0;
    float pk = 0.f;
    for (std::size_t i = 0; i < n; ++i) { const float a = std::fabs(x[i]); sumAbs += a; sumSq += static_cast<double>(x[i]) * x[i]; pk = std::max(pk, a); }
    const double len = static_cast<double>(n) / rate_;
    const float aVu = static_cast<float>(1.0 - std::exp(-len / kVuTau)), aK = static_cast<float>(1.0 - std::exp(-len / kKTau));
    const float absMean = static_cast<float>(sumAbs / static_cast<double>(n)) * kSineAvgToRms, sqMean = static_cast<float>(sumSq / static_cast<double>(n));
    s.vu += (absMean - s.vu) * aVu;
    s.pow += (sqMean - s.pow) * aK;
    // peak: instant attack, hold 1 s, then fall 12 dB per second
    if (pk >= s.peak) { s.peak = pk; s.hold = 1.0; }
    else if (s.hold > 0) s.hold -= len;
    else s.peak *= static_cast<float>(std::pow(10.0, -12.0 * len / 20.0));
    vuLin_[c].store(s.vu, std::memory_order_relaxed);
    rmsPow_[c].store(s.pow, std::memory_order_relaxed);
    peak_[c].store(s.peak, std::memory_order_relaxed);
  }

  // dB relative to the reference level (0 = on the mark).
  float vuDb(std::size_t c, float referenceDbfs = -18.f) const { return c < kMaxChannels ? toDb(vuLin_[c].load(std::memory_order_relaxed)) - referenceDbfs : kFloorDb; }
  // The K-System RMS reading in dBFS with the sine calibration (a full-scale sine reads 0).
  float rmsDbfs(std::size_t c) const { return c < kMaxChannels ? 10.f * std::log10(std::max(2.f * rmsPow_[c].load(std::memory_order_relaxed), 1e-12f)) : kFloorDb; }
  float kDb(std::size_t c, int kType) const { return rmsDbfs(c) + static_cast<float>(kType); }   // kType 20, 14 or 12
  float peakDbfs(std::size_t c) const { return c < kMaxChannels ? toDb(peak_[c].load(std::memory_order_relaxed)) : kFloorDb; }
  float peakK(std::size_t c, int kType) const { return peakDbfs(c) + static_cast<float>(kType); }

 private:
  static float toDb(float lin) { return lin > 1e-6f ? 20.f * std::log10(lin) : kFloorDb; }
  static constexpr double kVuTau = 0.065, kKTau = 0.300;
  static constexpr float kSineAvgToRms = 1.1107207f;   // pi / (2 * sqrt 2): the average of a rectified sine to its RMS
  struct State { float vu = 0.f, pow = 0.f, peak = 0.f; double hold = 0.0; };
  double rate_ = 48000.0;
  std::array<State, kMaxChannels> ch_{};
  std::array<std::atomic<float>, kMaxChannels> vuLin_{}, rmsPow_{}, peak_{};
};

}  // namespace wezt::dsp
