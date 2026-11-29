#include "immersive/headfit.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#include "dsp/biquad.h"
#include "immersive/binaural.h"
#include "immersive/layout.h"
#include "util/prefs.h"

namespace wezt::immersive {
namespace {
constexpr double kPi = 3.14159265358979323846, kSpeedOfSound = 343.0;
}

HeadProfile clampProfile(HeadProfile p) {
  p.headWidthMm = std::clamp(p.headWidthMm, 140.0, 210.0);
  p.shadowDb = std::clamp(p.shadowDb, 0.0, 14.0);
  p.pinnaNotchHz = std::clamp(p.pinnaNotchHz, 5000.0, 11000.0);
  p.tiltDb = std::clamp(p.tiltDb, -6.0, 6.0);
  for (char& c : p.name) if (c == '\n' || c == '\r') c = ' ';
  if (p.name.size() > 60) p.name.resize(60);
  return p;
}

double maxItdMs(const HeadProfile& p) { return 1000.0 * (p.radiusM() / kSpeedOfSound) * (kPi / 2.0 + 1.0); }

HeadProfile profileFromItd(double itdMs, HeadProfile base) {
  itdMs = std::clamp(itdMs, 0.3, 0.9);
  const double r = (itdMs / 1000.0) * kSpeedOfSound / (kPi / 2.0 + 1.0);
  base.headWidthMm = r * 2000.0;
  return clampProfile(base);
}

HeadProfile profileFromCircumference(double mm, HeadProfile base) {
  base.headWidthMm = std::clamp(mm, 500.0, 650.0) * 0.3;
  return clampProfile(base);
}

bool saveProfile(const std::string& path, const HeadProfile& pIn) {
  const HeadProfile p = clampProfile(pIn);
  std::error_code ec;
  const auto parent = std::filesystem::path(path).parent_path();
  if (!parent.empty()) std::filesystem::create_directories(parent, ec);
  std::ofstream f(path, std::ios::trunc);
  if (!f) return false;
  f << "name=" << p.name << "\nheadWidthMm=" << p.headWidthMm << "\nshadowDb=" << p.shadowDb << "\npinnaNotchHz=" << p.pinnaNotchHz << "\ntiltDb=" << p.tiltDb << "\n";
  return static_cast<bool>(f);
}

bool loadProfile(const std::string& path, HeadProfile& out) {
  std::ifstream f(path);
  if (!f) return false;
  HeadProfile p;
  std::string line;
  while (std::getline(f, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    const bool num = end != v.c_str() && std::isfinite(d);
    if (k == "name") p.name = v;
    else if (k == "headWidthMm" && num) p.headWidthMm = d;
    else if (k == "shadowDb" && num) p.shadowDb = d;
    else if (k == "pinnaNotchHz" && num) p.pinnaNotchHz = d;
    else if (k == "tiltDb" && num) p.tiltDb = d;
  }
  out = clampProfile(p);
  return true;
}

std::string headProfilePath() {
  const std::string pp = prefsPath();
  if (pp.empty()) return {};
  return (std::filesystem::path(pp).parent_path() / "headfit.txt").string();
}

struct HeadphoneMonitor::Impl {
  std::unique_ptr<BinauralMonitor> bin;
  AudioBuffer in{2, 0}, out{2, 0};
  dsp::Biquad tilt[2];
};

HeadphoneMonitor::HeadphoneMonitor() = default;
HeadphoneMonitor::~HeadphoneMonitor() { delete impl_; }

void HeadphoneMonitor::prepare(double sr, std::size_t maxFrames) {
  delete impl_;
  impl_ = new Impl();
  impl_->bin = std::make_unique<BinauralMonitor>(makeLayout("2.0"));
  impl_->bin->setProfile(profile_);
  impl_->bin->prepare(sr, maxFrames);
  impl_->in = AudioBuffer(2, maxFrames);
  impl_->out = AudioBuffer(2, maxFrames);
  for (auto& t : impl_->tilt) { t.c = dsp::BiquadCoeffs::design(dsp::FilterType::HighShelf, sr, 4000.0, profile_.tiltDb, 0.7); t.reset(); }
}

void HeadphoneMonitor::process(float* l, float* r, std::size_t n) {
  if (!impl_) return;
  while (n > 0) {
    const std::size_t c = std::min(n, impl_->in.capacity());
    std::copy(l, l + c, impl_->in.channel(0));
    std::copy(r, r + c, impl_->in.channel(1));
    impl_->in.setFrames(c); impl_->out.setFrames(c);
    impl_->bin->process(impl_->in, impl_->out);
    const float trim = 0.7f;   // two speakers heard by two ears add up louder than the source
    for (std::size_t i = 0; i < c; ++i) {
      l[i] = impl_->tilt[0].run(impl_->out.channel(0)[i] * trim);
      r[i] = impl_->tilt[1].run(impl_->out.channel(1)[i] * trim);
    }
    l += c; r += c; n -= c;
  }
}

}  // namespace wezt::immersive
