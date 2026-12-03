#include "music/note_edit.h"

#include <algorithm>
#include <cmath>

#include "music/audio_to_midi.h"
#include "music/psola.h"

namespace wezt::music {
namespace {

double toMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }
double medianOf(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

struct Frame { std::size_t at; double hz; };   // voiced pitch frames, positions in samples

std::vector<Frame> voicedFrames(const AudioBuffer& a, double sr, double& hopSamples) {
  const auto pf = trackPitch(a, sr);
  std::vector<Frame> v;
  hopSamples = 0;
  if (pf.size() > 1) hopSamples = (pf[1].time - pf[0].time) * sr;
  if (hopSamples <= 0) hopSamples = 0.01 * sr;
  for (const auto& f : pf) if (f.hz > 0 && f.confidence > 0.5) v.push_back({static_cast<std::size_t>(std::max(0.0, f.time * sr)), f.hz});
  return v;
}

}  // namespace

std::vector<PitchNote> detectPitchNotes(const AudioBuffer& audio, double sr, double minNoteMs) {
  std::vector<PitchNote> out;
  if (audio.frames < 256 || sr <= 0) return out;
  double hop = 0;
  const auto fr = voicedFrames(audio, sr, hop);
  if (fr.empty()) return out;
  const std::size_t gap = static_cast<std::size_t>(hop * 3.5);       // silence this long ends a note
  const std::size_t minLen = static_cast<std::size_t>(minNoteMs * 0.001 * sr);
  std::vector<double> cur;                                             // pitch (midi) of the frames in the open note
  std::size_t first = 0, last = 0, pending = 0;
  int away = 0;                                                        // consecutive frames far from the note's centre
  auto close = [&](std::size_t endAt) {
    if (!cur.empty()) {
      PitchNote n;
      n.start = first; n.end = std::min(audio.frames, endAt);
      n.midi = medianOf(cur);
      n.hz = 440.0 * std::pow(2.0, (n.midi - 69.0) / 12.0);
      if (n.end > n.start + minLen) out.push_back(n);
    }
    cur.clear(); away = 0;
  };
  for (std::size_t i = 0; i < fr.size(); ++i) {
    const double m = toMidi(fr[i].hz);
    if (cur.empty()) { first = fr[i].at; last = fr[i].at; cur.push_back(m); continue; }
    if (fr[i].at - last > gap) { close(last + static_cast<std::size_t>(hop)); first = fr[i].at; last = fr[i].at; cur.push_back(m); continue; }
    const double centre = medianOf(cur);
    if (std::fabs(m - centre) > 0.7) {                                 // 70 cents
      if (++away >= 3) {                                               // a real new note: it began where this run of far frames began
        const std::size_t cut = fr[i - 2].at;
        close(cut);
        first = cut; last = fr[i].at;
        cur = {toMidi(fr[i - 2].hz), toMidi(fr[i - 1].hz), m};
        continue;
      }
    } else away = 0;
    cur.push_back(m); last = fr[i].at;
  }
  close(last + static_cast<std::size_t>(hop));
  (void)pending;
  // a note ends where the next begins when they touch
  for (std::size_t i = 0; i + 1 < out.size(); ++i) if (out[i].end > out[i + 1].start) out[i].end = out[i + 1].start;
  return out;
}

void snapPitchNotes(std::vector<PitchNote>& notes, const Key& key, double strength) {
  const auto sc = scaleIntervals(key.mode);
  strength = std::clamp(strength, 0.0, 1.0);
  for (auto& n : notes) {
    double best = n.midi, bd = 1e9;
    const int base = static_cast<int>(std::floor(n.midi)) - 14;
    for (int m = base; m < base + 30; ++m) {
      const int rel = ((m - key.root) % 12 + 12) % 12;
      if (std::find(sc.begin(), sc.end(), rel) == sc.end()) continue;
      const double d = std::fabs(static_cast<double>(m) - n.midi);
      if (d < bd) { bd = d; best = m; }
    }
    n.shift = (best - n.midi) * strength;
  }
}

void snapPitchNotesChromatic(std::vector<PitchNote>& notes, double strength) {
  strength = std::clamp(strength, 0.0, 1.0);
  for (auto& n : notes) n.shift = (std::round(n.midi) - n.midi) * strength;
}

AudioBuffer applyPitchNotes(const AudioBuffer& audio, double sr, const std::vector<PitchNote>& notes) {
  AudioBuffer out(audio.channels, audio.frames);
  for (std::size_t c = 0; c < audio.channels; ++c) std::copy(audio.channel(c), audio.channel(c) + audio.frames, out.channel(c));
  if (audio.frames == 0 || sr <= 0) return out;
  const std::size_t edge = std::max<std::size_t>(16, static_cast<std::size_t>(0.008 * sr));
  double hop = 0;
  std::vector<Frame> fr;
  bool haveFrames = false;
  for (const auto& n : notes) {
    if (n.end <= n.start + 32 || n.start >= audio.frames) continue;
    if (std::fabs(n.shift) < 0.005 && n.straighten <= 0.0) continue;
    if (!haveFrames && n.straighten > 0.0) { fr = voicedFrames(audio, sr, hop); haveFrames = true; }
    const std::size_t a = n.start, b = std::min(audio.frames, n.end), len = b - a;
    const double s = std::clamp(n.straighten, 0.0, 1.0);
    const double shiftRatio = std::pow(2.0, n.shift / 12.0);
    // the note's own pitch curve (Hz at each sample of the note), so every grain can be pulled toward the centre by its own amount
    std::vector<double> curve;
    if (s > 0.0) {
      std::vector<const Frame*> in;
      for (const auto& f : fr) if (f.at + static_cast<std::size_t>(hop) >= a && f.at < b + static_cast<std::size_t>(hop)) in.push_back(&f);
      curve.assign(len, 0.0);
      if (!in.empty()) {
        std::size_t k = 0;
        for (std::size_t i = 0; i < len; ++i) {
          const std::size_t pos = a + i;
          while (k + 1 < in.size() && in[k + 1]->at <= pos) ++k;
          double h = in[k]->hz;
          if (k + 1 < in.size() && in[k]->at <= pos && in[k + 1]->at - in[k]->at < static_cast<std::size_t>(hop * 3)) {
            const double t = static_cast<double>(pos - in[k]->at) / static_cast<double>(in[k + 1]->at - in[k]->at);
            h = in[k]->hz * (1.0 - t) + in[k + 1]->hz * t;
          }
          curve[i] = h;
        }
      }
    }
    for (std::size_t c = 0; c < audio.channels; ++c) {
      const float* src = audio.channel(c);
      const std::vector<float> seg(src + a, src + b);
      const std::vector<float> proc = len < 64 ? seg : psolaVarying(seg, sr, [&](std::size_t p) {
        double r = shiftRatio;
        if (s > 0.0 && p < curve.size() && curve[p] > 0) r *= std::pow(n.hz / curve[p], s);
        return r;
      }, len);
      float* dst = out.channel(c);
      for (std::size_t i = 0; i < len; ++i) {
        float w = 1.f;
        if (i < edge) w *= static_cast<float>(i) / static_cast<float>(edge);
        if (len - i <= edge) w *= static_cast<float>(len - i) / static_cast<float>(edge);
        dst[a + i] = src[a + i] * (1.f - w) + proc[i] * w;
      }
    }
  }
  return out;
}

}  // namespace wezt::music
