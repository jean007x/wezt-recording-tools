#include "music/note_edit.h"

#include <algorithm>
#include <numeric>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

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

// Is there a voice at about `hz` around sample `at`? Normalised correlation of the low-passed signal one period apart (a quiet voiced hiss such as z or v
// keeps this high where the pitch tracker gives up, and a plain hiss, breath or plosive does not).
bool voicedNear(const std::vector<float>& x, double sr, std::size_t at, double hz) {
  const std::size_t W = 1024, T0 = static_cast<std::size_t>(sr / hz + 0.5);
  if (T0 < 8 || at < W / 2 + 4 || at + W / 2 + T0 + 4 >= x.size()) return false;
  const std::size_t a = at - W / 2;
  double best = 0;
  for (std::size_t T = T0 - 2; T <= T0 + 2; ++T) {
    double xy = 0, xx = 0, yy = 0;
    for (std::size_t j = 0; j < W; ++j) { const double u = x[a + j], v = x[a + j + T]; xy += u * v; xx += u * u; yy += v * v; }
    if (xx > 1e-9 && yy > 1e-9) best = std::max(best, xy / std::sqrt(xx * yy));
  }
  return best > 0.6;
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

// Drift of a pitch track (semitones over its whole length) after removing a vibrato: a least-squares fit of a straight line plus a sine wave, the
// sine's rate tried from 4.5 to 7.5 Hz; the fit with the smallest residual wins. Needs at least 10 frames over 0.12 s; returns 0 otherwise.
double driftWithoutVibrato(const std::vector<std::pair<double, double>>& tp) {   // (seconds, midi)
  if (tp.size() < 10 || tp.back().first - tp.front().first < 0.12) return 0.0;
  const double t0 = tp.front().first, span = tp.back().first - t0;
  double bestRes = 1e30, bestDrift = 0.0;
  for (double rate = 4.5; rate <= 7.51; rate += 0.25) {
    double A[4][5] = {};
    for (const auto& q : tp) {
      const double t = q.first - t0, ph = 2.0 * 3.14159265358979 * rate * t;
      const double x[4] = {1.0, t, std::sin(ph), std::cos(ph)};
      for (int r = 0; r < 4; ++r) { for (int c = 0; c < 4; ++c) A[r][c] += x[r] * x[c]; A[r][4] += x[r] * q.second; }
    }
    bool ok = true;
    for (int c = 0; c < 4 && ok; ++c) {
      int piv = c; for (int r = c + 1; r < 4; ++r) if (std::fabs(A[r][c]) > std::fabs(A[piv][c])) piv = r;
      if (std::fabs(A[piv][c]) < 1e-12) { ok = false; break; }
      for (int k = 0; k < 5; ++k) std::swap(A[c][k], A[piv][k]);
      for (int r = 0; r < 4; ++r) if (r != c) { const double f = A[r][c] / A[c][c]; for (int k = c; k < 5; ++k) A[r][k] -= f * A[c][k]; }
    }
    if (!ok) continue;
    double w[4]; for (int r = 0; r < 4; ++r) w[r] = A[r][4] / A[r][r];
    double res = 0;
    for (const auto& q : tp) { const double t = q.first - t0, ph = 2.0 * 3.14159265358979 * rate * t, d = q.second - (w[0] + w[1] * t + w[2] * std::sin(ph) + w[3] * std::cos(ph)); res += d * d; }
    if (res < bestRes) { bestRes = res; bestDrift = w[1] * span; }
  }
  return bestDrift;
}

}  // namespace

std::vector<PitchNote> detectPitchNotes(const AudioBuffer& audio, double sr, double minNoteMs) {
  std::vector<PitchNote> out;
  if (audio.frames < 256 || sr <= 0) return out;
  double hop = 0;
  const auto fr = voicedFrames(audio, sr, hop);
  if (fr.empty()) return out;
  constexpr std::size_t reach = 16;
  const std::size_t blk = static_cast<std::size_t>(0.005 * sr);   // loudness in 5 ms blocks
  const std::size_t nb = blk ? audio.frames / blk : 0;
  std::vector<double> env(nb, 0.0);
  for (std::size_t j = 0; j < nb; ++j) {
    double e = 0;
    for (std::size_t i = j * blk; i < (j + 1) * blk; ++i) { double v = 0; for (std::size_t c = 0; c < audio.channels; ++c) v += audio.channel(c)[i]; v /= static_cast<double>(audio.channels); e += v * v; }
    env[j] = std::sqrt(e / static_cast<double>(blk));
  }
  if (nb > 20) {   // room noise fills the dips between notes in quiet passages: measure the loudness above the noise floor (the quietest tenth of the clip)
    std::vector<double> sorted(env);
    std::sort(sorted.begin(), sorted.end());
    const double floorLevel = std::min(sorted[nb / 10], 0.04 * sorted[nb * 9 / 10]);   // never more than -28 dB below the loud parts
    for (double& v : env) v = std::max(0.0, v - floorLevel);
  }
  // How far the loudness falls at time `at` below the louder of the two sides (within 40 ms, not counting the 20 ms next to the point): 1 = no dip, 0 = silence.
  auto dipRatio = [&](std::size_t at) {
    if (!blk || nb < 12) return 1.0;
    const std::size_t c = std::min(nb - 1, at / blk), w = 8;
    double L = 0, R = 0, lo = 1e9;
    for (std::size_t q = c > w ? c - w : 0; q + 4 <= c; ++q) L = std::max(L, env[q]);   // both sides measured away from the dip, so a fade-in or fade-out is not one
    for (std::size_t q = c + 4; q <= std::min(nb - 1, c + w); ++q) R = std::max(R, env[q]);
    for (std::size_t q = c > 3 ? c - 3 : 0; q <= std::min(nb - 1, c + 3); ++q) lo = std::min(lo, env[q]);
    const double m = std::min(L, R);
    return m > 1e-9 ? lo / m : 1.0;
  };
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
        // Vibrato swings past the 70-cent limit for a few frames in every cycle, but it comes back through the old centre within about
        // 90 ms. A new note does not: over the next 90 ms its pitch never gets near the old centre again.
        bool steady = false;   // a flat stretch of eight frames or more (within 10 cents) is a held pitch, not the crest of a vibrato swing
        {
          std::size_t run = 0; const double m0 = toMidi(fr[i - 2].hz);
          for (std::size_t j = i - 2; j < fr.size() && std::fabs(toMidi(fr[j].hz) - m0) <= 0.1 && fr[j].at - fr[i - 2].at < static_cast<std::size_t>(0.15 * sr); ++j) ++run;
          steady = run >= 8;
        }
        // A real note boundary also shows as a drop in loudness close by; a vibrato turning point never does.
        bool dipHere = false;
        for (long off = -30; off <= 30 && !dipHere; off += 5) {
          const long at = static_cast<long>(fr[i - 2].at) + static_cast<long>(off * 0.001 * sr);
          if (at > 0 && dipRatio(static_cast<std::size_t>(at)) < 0.4) dipHere = true;
        }
        if (!steady && !dipHere) {
          double nearest = 1e9; std::size_t cnt = 0;
          for (std::size_t j = i - 2; j < fr.size() && fr[j].at <= fr[i - 2].at + static_cast<std::size_t>(0.09 * sr); ++j, ++cnt) nearest = std::min(nearest, std::fabs(toMidi(fr[j].hz) - centre));
          if (cnt >= 5 && nearest <= 0.35) { away = 0; cur.push_back(m); last = fr[i].at; continue; }
          if (last - first >= static_cast<std::size_t>(0.09 * sr)) {   // an established note: the swing must also average out over about one vibrato cycle
            std::vector<double> ahead;
            for (std::size_t j = i - 2; j < fr.size() && fr[j].at <= fr[i - 2].at + static_cast<std::size_t>(0.22 * sr); ++j) ahead.push_back(toMidi(fr[j].hz));
            if (ahead.size() >= 5 && std::fabs(std::accumulate(ahead.begin(), ahead.end(), 0.0) / static_cast<double>(ahead.size()) - centre) <= 0.7) { away = 0; cur.push_back(m); last = fr[i].at; continue; }
          }
        }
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
  // A slow slide into a note passes through pitches in between and can be cut into short pieces. A piece that drifts (its last third is
  // well away from its first third), lies between its two neighbours' pitches and touches the next note is part of the slide into it.
  for (std::size_t i = 1; i + 1 < out.size();) {
    PitchNote& f = out[i];
    const PitchNote &a = out[i - 1], &b = out[i + 1];
    const std::size_t dur = f.end - f.start;
    const bool short_ = dur < static_cast<std::size_t>(0.3 * sr) && b.start <= f.end + static_cast<std::size_t>(hop * 3.5);
    const double lo = std::min(a.midi, b.midi), hi = std::max(a.midi, b.midi);
    bool slide = false;
    if (short_ && f.midi > lo + 0.4 && f.midi < hi - 0.4) {
      std::vector<double> head, tail;
      for (const auto& x : fr) {
        if (x.at < f.start || x.at >= f.end) continue;
        if (x.at < f.start + dur / 3) head.push_back(toMidi(x.hz)); else if (x.at >= f.end - dur / 3) tail.push_back(toMidi(x.hz));
      }
      if (head.size() >= 2 && tail.size() >= 2) {
        const double h = medianOf(head), t = medianOf(tail);   // a slide starts near the previous pitch or ends near the next one; a real in-between note does neither
        // a clear drift, or a smaller one that is steady (the pitch only moves one way, as in a glide; vibrato turns back)
        bool steadyWay = false;
        if (std::fabs(t - h) > 0.5) {
          std::vector<double> seq;
          for (const auto& x : fr) if (x.at >= f.start && x.at < f.end) seq.push_back(toMidi(x.hz));
          const double dir = (b.midi - a.midi) > 0 ? 1.0 : -1.0;
          int ok = 0, bad = 0;
          for (std::size_t q = 1; q < seq.size(); ++q) { const double d = (seq[q] - seq[q - 1]) * dir; if (d > 0.02) ++ok; else if (d < -0.1) ++bad; }
          steadyWay = seq.size() >= 6 && bad == 0 && ok >= static_cast<int>(seq.size()) * 6 / 10;
        }
        if (steadyWay) {   // loudness dips inside the piece (after its own fade-in) or at its end: a new note begins there, not a slide
          const std::size_t st = static_cast<std::size_t>(0.01 * sr);
          for (std::size_t at = f.start + 3 * st; at <= f.end + 2 * st; at += st) if (dipRatio(at) < 0.5) { steadyWay = false; break; }
        }
        bool fitted = false;   // a slow glide under a vibrato: the drift of the fitted line, with the vibrato taken out
        if (!steadyWay && std::fabs(t - h) <= 0.8) {
          std::vector<std::pair<double, double>> tp;
          for (const auto& x : fr) if (x.at >= f.start && x.at < f.end) tp.push_back({static_cast<double>(x.at) / sr, toMidi(x.hz)});
          const double dr = driftWithoutVibrato(tp);
          fitted = std::fabs(dr) > 0.8 && dr * (b.midi - a.midi) > 0;
          if (fitted) {
            const std::size_t st = static_cast<std::size_t>(0.01 * sr);
            for (std::size_t at = f.start + 3 * st; at <= f.end + 2 * st; at += st) if (dipRatio(at) < 0.5) { fitted = false; break; }
          }
        }
        slide = (std::fabs(t - h) > 0.8 || steadyWay || fitted) && (fitted || (t - h) * (b.midi - a.midi) > 0) && (std::fabs(h - a.midi) < 1.5 || std::fabs(t - b.midi) < 1.5);
      }
    }
    if (slide) { out[i + 1].start = out[i].start; out.erase(out.begin() + static_cast<long>(i)); } else ++i;
  }
  // A short piece at the edge of a note, within a semitone of it and with no drop in loudness between them, is the end (or start) of that note's
  // vibrato or glide, not a note of its own: a wide vibrato leaves its last swing outside the note's pitch range.
  for (std::size_t i = 0; i < out.size();) {
    const std::size_t dur = out[i].end - out[i].start;
    bool merged = false;
    if (dur < static_cast<std::size_t>(0.105 * sr)) {
      const std::size_t touch = static_cast<std::size_t>(hop * 3.5);
      const bool prevOk = i > 0 && out[i].start <= out[i - 1].end + touch && std::fabs(out[i].midi - out[i - 1].midi) < 1.0 && dipRatio((out[i].start + out[i - 1].end) / 2) >= 0.5;
      const bool nextOk = i + 1 < out.size() && out[i + 1].start <= out[i].end + touch && std::fabs(out[i].midi - out[i + 1].midi) < 1.0 && dipRatio((out[i].end + out[i + 1].start) / 2) >= 0.5;
      if (prevOk && (!nextOk || std::fabs(out[i].midi - out[i - 1].midi) <= std::fabs(out[i].midi - out[i + 1].midi))) { out[i - 1].end = out[i].end; merged = true; }
      else if (nextOk) { out[i + 1].start = out[i].start; merged = true; }
    }
    if (merged) out.erase(out.begin() + static_cast<long>(i)); else ++i;
  }
  // Two notes of the same or nearly the same pitch sung one after the other have a pitch track that never leaves the note. What separates them is a
  // short, deep drop in loudness (the voice nearly stops for 10 ms or more). Inside a note, a stretch of at least two 5 ms blocks more than 20 dB below the
  // loudest level within 80 ms on both sides splits it, if both halves stay at least 70 ms long. A shallower dip is ordinary phrasing or a consonant.
  {
    const std::size_t minHalf = static_cast<std::size_t>(0.07 * sr);
    for (std::size_t k = 0; k < out.size(); ++k) {
      const std::size_t j0 = out[k].start / blk + 1, j1 = std::min(nb, out[k].end / blk);
      for (std::size_t j = j0; j + 1 < j1; ++j) {
        if (j < reach || j + reach >= nb) continue;
        double L = 0, R = 0;
        for (std::size_t q = j - reach; q < j; ++q) L = std::max(L, env[q]);
        for (std::size_t q = j + 1; q <= j + reach; ++q) R = std::max(R, env[q]);
        const double m = std::min(L, R), lim = 0.15 * m, wide = 0.4 * m;
        std::size_t a = j, e = j;
        if (env[j] >= lim) {
          // A shallower drop (to 30% of the level) at a local minimum counts when the pitch is flat on one side and moving on the other (a held pitch,
          // then a glide into the next note). Vibrato is never flat, so it does not qualify.
          if (!(env[j] < 0.3 * m && env[j] <= env[j - 1] && env[j] <= env[j + 1])) continue;
          const std::size_t at = j * blk, w = static_cast<std::size_t>(0.08 * sr);
          std::vector<double> before, after;
          for (const auto& x : fr) { if (x.at + w >= at && x.at + 2 * blk < at && x.at >= out[k].start) before.push_back(toMidi(x.hz)); else if (x.at > at + 2 * blk && x.at < at + w && x.at < out[k].end) after.push_back(toMidi(x.hz)); }
          if (before.size() < 3 || after.size() < 3) continue;
          auto range = [](const std::vector<double>& v) { return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end()); };
          const double rb = range(before), ra = range(after);
          if (!((rb < 0.15 && ra > 0.3 && ra < 5.0) || (ra < 0.15 && rb > 0.3 && rb < 5.0))) continue;   // a glide, not a tracking jump
        } else {
          while (a > j0 && env[a - 1] < wide) --a;
          while (e + 1 < j1 && env[e + 1] < wide) ++e;
          if (e - a + 1 < 2) continue;   // the drop lasts under 10 ms
        }
        const std::size_t cut = ((a + e + 1) / 2) * blk;
        if (cut < out[k].start + minHalf || cut + minHalf > out[k].end) { j = e; continue; }
        std::vector<double> m1, m2;
        for (const auto& x : fr) { if (x.at >= out[k].start && x.at < cut) m1.push_back(toMidi(x.hz)); else if (x.at >= cut && x.at < out[k].end) m2.push_back(toMidi(x.hz)); }
        if (m1.size() < 3 || m2.size() < 3) { j = e; continue; }
        PitchNote second = out[k];
        out[k].end = a * blk; second.start = (e + 1) * blk;
        out[k].midi = medianOf(m1); out[k].hz = 440.0 * std::pow(2.0, (out[k].midi - 69.0) / 12.0);
        second.midi = medianOf(m2); second.hz = 440.0 * std::pow(2.0, (second.midi - 69.0) / 12.0);
        out.insert(out.begin() + static_cast<long>(k) + 1, second);
        {   // a short piece right before a note of nearly the same pitch is that note's slide-in, not a note of its own
          PitchNote& sp = out[k + 1];
          bool toward = false;   // or a piece up to 2.5 semitones away whose pitch is moving toward the next note
          if (k + 2 < out.size() && std::fabs(sp.midi - out[k + 2].midi) < 2.5) {
            std::vector<double> hd, tl;
            const std::size_t third = (sp.end - sp.start) / 3;
            for (const auto& x : fr) { if (x.at < sp.start || x.at >= sp.end) continue; if (x.at < sp.start + third) hd.push_back(toMidi(x.hz)); else if (x.at >= sp.end - third) tl.push_back(toMidi(x.hz)); }
            if (hd.size() >= 2 && tl.size() >= 2) { const double mv = medianOf(tl) - medianOf(hd); toward = std::fabs(mv) > 0.3 && mv * (out[k + 2].midi - sp.midi) > 0; }
          }
          if (k + 2 < out.size() && sp.end - sp.start < static_cast<std::size_t>(0.12 * sr) && out[k + 2].start <= sp.end + static_cast<std::size_t>(hop * 3.5) && (std::fabs(sp.midi - out[k + 2].midi) < 1.2 || toward)) {
            out[k + 2].start = sp.start;
            out.erase(out.begin() + static_cast<long>(k) + 1);
          }
        }
        break;
      }
    }
  }
  // A voiced consonant (z, v, m with a hiss over it) keeps the pitch of the vowel but the tracker loses it under the hiss. Where the pitch matches on both sides
  // of a gap, or just before / after a note, a stretch that still shows the voice at that pitch belongs to the note.
  if (!out.empty()) {
    std::vector<float> lp(audio.frames, 0.f);   // mono, low-passed at about 1.2 kHz
    {
      const double al = 1.0 - std::exp(-2.0 * M_PI * 1200.0 / sr); double y = 0;
      for (std::size_t i = 0; i < audio.frames; ++i) { double m = 0; for (std::size_t c = 0; c < audio.channels; ++c) m += audio.channel(c)[i]; y += al * (m / static_cast<double>(audio.channels) - y); lp[i] = static_cast<float>(y); }
    }
    const std::size_t step = std::max<std::size_t>(1, static_cast<std::size_t>(hop)), maxExt = static_cast<std::size_t>(0.25 * sr);
    auto voicedRun = [&](std::size_t from, std::size_t to, double hz) {   // fraction of the stretch that is voiced at hz
      std::size_t n = 0, v = 0;
      for (std::size_t p = from; p < to; p += step, ++n) if (voicedNear(lp, sr, p, hz)) ++v;
      return n ? static_cast<double>(v) / static_cast<double>(n) : 0.0;
    };
    for (std::size_t i = 0; i + 1 < out.size();) {   // across a gap
      PitchNote &a = out[i], &b = out[i + 1];
      const std::size_t gapLen = b.start > a.end ? b.start - a.end : 0;
      bool deep = false;   // a gap where the voice nearly stops is a break between two notes, not a consonant
      if (blk && nb > 2 * reach) {
        const std::size_t g0 = std::min(nb - 1, a.end / blk), g1 = std::min(nb - 1, b.start / blk);
        double L = 0, R = 0, lo = 1e9;
        for (std::size_t q = g0 > reach ? g0 - reach : 0; q < g0; ++q) L = std::max(L, env[q]);
        for (std::size_t q = g1; q <= std::min(nb - 1, g1 + reach); ++q) R = std::max(R, env[q]);
        for (std::size_t q = g0 > 3 ? g0 - 3 : 0; q <= std::min(nb - 1, g1 + 3); ++q) lo = std::min(lo, env[q]);   // the dip can lie just inside either note
        deep = lo < 0.15 * std::min(L, R);
      }
      if (!deep && gapLen >= step * 2 && gapLen <= maxExt && std::fabs(a.midi - b.midi) < 0.6 && voicedRun(a.end + step, b.start > step ? b.start - step : b.start, (a.hz + b.hz) * 0.5) >= 0.75) {
        const double la = static_cast<double>(a.end - a.start), lb = static_cast<double>(b.end - b.start);
        a.midi = (a.midi * la + b.midi * lb) / (la + lb); a.hz = 440.0 * std::pow(2.0, (a.midi - 69.0) / 12.0);
        a.end = b.end; out.erase(out.begin() + static_cast<long>(i) + 1);
      } else ++i;
    }
    for (std::size_t i = 0; i < out.size(); ++i) {   // just before and after a note
      PitchNote& n = out[i];
      const std::size_t floorAt = i == 0 ? 0 : out[i - 1].end, ceilAt = i + 1 < out.size() ? out[i + 1].start : audio.frames;
      std::size_t s0 = n.start;
      while (s0 > floorAt + step && n.start - s0 < maxExt && voicedNear(lp, sr, s0 - step, n.hz)) s0 -= step;
      if (n.start - s0 >= step * 2) n.start = s0;
      std::size_t e0 = n.end;
      while (e0 + step < ceilAt && e0 - n.end < maxExt && voicedNear(lp, sr, e0 + step, n.hz)) e0 += step;
      if (e0 - n.end >= step * 2) n.end = e0;
    }
  }
  // a note ends where the next begins when they touch
  for (std::size_t i = 0; i + 1 < out.size(); ++i) if (out[i].end > out[i + 1].start) out[i].end = out[i + 1].start;
  return out;
}

namespace {
// Fills n.midi and n.hz from the median voiced pitch over [n.start, n.end); keeps the old values when nothing there is voiced.
void remeasure(PitchNote& n, const std::vector<Frame>& fr) {
  std::vector<double> m;
  for (const auto& f : fr) if (f.at >= n.start && f.at < n.end) m.push_back(toMidi(f.hz));
  if (m.empty()) return;
  n.midi = medianOf(m);
  n.hz = 440.0 * std::pow(2.0, (n.midi - 69.0) / 12.0);
}
void clearEdits(PitchNote& n) { n.shift = 0; n.straighten = 0; n.gainDb = 0; n.moveFrames = 0; n.lengthRatio = 1.0; }
}  // namespace

bool splitPitchNote(std::vector<PitchNote>& notes, std::size_t i, std::size_t at, const AudioBuffer& audio, double sr) {
  if (i >= notes.size() || sr <= 0) return false;
  const std::size_t margin = static_cast<std::size_t>(0.02 * sr);
  if (at < notes[i].start + margin || at + margin > notes[i].end) return false;
  double hop = 0;
  const auto fr = voicedFrames(audio, sr, hop);
  PitchNote a = notes[i], b = notes[i];
  a.end = at; b.start = at;
  clearEdits(a); clearEdits(b);
  remeasure(a, fr); remeasure(b, fr);
  notes[i] = a;
  notes.insert(notes.begin() + static_cast<long>(i) + 1, b);
  return true;
}

bool mergePitchNotes(std::vector<PitchNote>& notes, std::size_t i, const AudioBuffer& audio, double sr) {
  if (i + 1 >= notes.size() || sr <= 0) return false;
  double hop = 0;
  const auto fr = voicedFrames(audio, sr, hop);
  PitchNote m = notes[i];
  m.end = notes[i + 1].end;
  clearEdits(m);
  remeasure(m, fr);
  notes[i] = m;
  notes.erase(notes.begin() + static_cast<long>(i) + 1);
  return true;
}

bool pitchInKey(const Key& key, int m) {
  const auto sc = scaleIntervals(key.mode);
  return std::find(sc.begin(), sc.end(), ((m - key.root) % 12 + 12) % 12) != sc.end();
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
  struct Placed { std::size_t dest; std::vector<std::vector<float>> ch; float gain; };   // a rendered note waiting to be mixed in
  std::vector<Placed> placed;
  struct Lift { std::size_t a, b; };                                                    // the original place of a note that moved or changed length
  std::vector<Lift> lifts;
  for (const auto& n : notes) {
    if (n.end <= n.start + 32 || n.start >= audio.frames) continue;
    const bool timing = n.moveFrames != 0 || std::fabs(n.lengthRatio - 1.0) > 1e-3;
    if (std::fabs(n.shift) < 0.005 && n.straighten <= 0.0 && std::fabs(n.gainDb) < 0.005 && !timing) continue;
    if (!haveFrames && n.straighten > 0.0) { fr = voicedFrames(audio, sr, hop); haveFrames = true; }
    const std::size_t a = n.start, b = std::min(audio.frames, n.end), len = b - a;
    const std::size_t outLen = std::max<std::size_t>(64, static_cast<std::size_t>(std::llround(static_cast<double>(len) * std::clamp(n.lengthRatio, 0.25, 4.0))));
    const double s = std::clamp(n.straighten, 0.0, 1.0);
    const double shiftRatio = std::pow(2.0, n.shift / 12.0);
    const float gain = static_cast<float>(std::pow(10.0, n.gainDb / 20.0));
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
    Placed pl;
    pl.gain = gain;
    const bool pitched = std::fabs(n.shift) >= 0.005 || s > 0.0 || outLen != len;
    for (std::size_t c = 0; c < audio.channels; ++c) {
      const float* src = audio.channel(c);
      const std::vector<float> seg(src + a, src + b);
      std::vector<float> proc = (len < 64 || !pitched) ? seg : psolaVarying(seg, sr, [&](std::size_t p) {
        double r = shiftRatio;
        if (s > 0.0 && p < curve.size() && curve[p] > 0) r *= std::pow(n.hz / curve[p], s);
        return r;
      }, outLen);
      if (proc.size() != outLen) proc.resize(outLen, 0.f);     // (a note too short to process is only moved, not stretched)
      pl.ch.push_back(std::move(proc));
    }
    const long long dest = static_cast<long long>(a) + n.moveFrames;
    pl.dest = static_cast<std::size_t>(std::max<long long>(0, dest));
    if (!timing) {                                            // in place: blend over the original, which stays outside the note
      for (std::size_t c = 0; c < audio.channels; ++c) {
        const float* src = audio.channel(c);
        float* dst = out.channel(c);
        for (std::size_t i = 0; i < len; ++i) {
          float w = 1.f;
          if (i < edge) w *= static_cast<float>(i) / static_cast<float>(edge);
          if (len - i <= edge) w *= static_cast<float>(len - i) / static_cast<float>(edge);
          dst[a + i] = src[a + i] * (1.f - w) + pl.ch[c][i] * gain * w;
        }
      }
    } else {
      lifts.push_back({a, b});
      placed.push_back(std::move(pl));
    }
  }
  for (const auto& l : lifts) {                               // the original place of a moved note falls silent (a short fade each side)
    const std::size_t len = l.b - l.a;
    for (std::size_t c = 0; c < out.channels; ++c) {
      float* dst = out.channel(c);
      for (std::size_t i = 0; i < len; ++i) {
        float w = 1.f;
        if (i < edge) w = static_cast<float>(i) / static_cast<float>(edge);
        if (len - i <= edge) w = std::min(w, static_cast<float>(len - i) / static_cast<float>(edge));
        dst[l.a + i] *= 1.f - w;
      }
    }
  }
  for (const auto& p : placed) {
    for (std::size_t c = 0; c < out.channels; ++c) {
      const auto& y = p.ch[c];
      float* dst = out.channel(c);
      for (std::size_t i = 0; i < y.size() && p.dest + i < out.frames; ++i) {
        float w = 1.f;
        if (i < edge) w = static_cast<float>(i) / static_cast<float>(edge);
        if (y.size() - i <= edge) w = std::min(w, static_cast<float>(y.size() - i) / static_cast<float>(edge));
        dst[p.dest + i] += y[i] * p.gain * w;
      }
    }
  }
  return out;
}

namespace {
std::string noteName(double midi) {
  static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  const int m = static_cast<int>(std::lround(midi));
  return std::string(names[((m % 12) + 12) % 12]) + std::to_string(m / 12 - 1);
}
}  // namespace

std::vector<std::pair<std::string, std::vector<NoteSpan>>> selectionsFromCsv(const std::string& csv, const std::vector<PitchNote>& notes, std::int64_t shiftFrames) {
  std::vector<std::pair<std::string, std::vector<NoteSpan>>> out;
  std::istringstream in(csv);
  std::string line;
  std::getline(in, line);   // header
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::vector<std::string> f;
    std::stringstream ls(line);
    for (std::string c; std::getline(ls, c, ',');) f.push_back(c);
    if (f.size() < 13 || f[12].empty()) continue;
    char* e = nullptr;
    const long idx = std::strtol(f[0].c_str(), &e, 10);
    if (*e || idx < 1 || idx > static_cast<long>(notes.size())) continue;
    const PitchNote& n = notes[static_cast<std::size_t>(idx - 1)];
    std::stringstream names(f[12]);
    for (std::string nm; std::getline(names, nm, '|');) {
      if (nm.empty()) continue;
      auto it = std::find_if(out.begin(), out.end(), [&](const auto& x) { return x.first == nm; });
      if (it == out.end()) { out.emplace_back(nm, std::vector<NoteSpan>{}); it = out.end() - 1; }
      it->second.emplace_back(static_cast<std::int64_t>(n.start) + shiftFrames, static_cast<std::int64_t>(n.end) + shiftFrames);
    }
  }
  return out;
}

std::vector<std::string> selectionLabels(const std::vector<PitchNote>& notes, const std::vector<std::pair<std::string, std::vector<NoteSpan>>>& sets, std::int64_t shiftFrames) {
  std::vector<std::string> r(notes.size());
  for (const auto& [name, spans] : sets) {
    std::string clean = name;
    for (char& c : clean) if (c == ',' || c == '"' || c == '|' || static_cast<unsigned char>(c) < 0x20) c = ' ';
    for (std::size_t i : notesInSpans(notes, spans, shiftFrames)) r[i] += (r[i].empty() ? "" : "|") + clean;
  }
  return r;
}

std::string pitchEditsToCsv(const std::vector<PitchNote>& notes, double sampleRate, bool onlyEdited, const std::vector<std::string>* selections) {
  std::string out = "note,start_s,end_s,detected_note,detected_hz,shift_semitones,target_note,straighten,gain_db,move_ms,length_ratio,edited,selection\n";
  const double sr = sampleRate > 0 ? sampleRate : 1.0;
  for (std::size_t i = 0; i < notes.size(); ++i) {
    const PitchNote& n = notes[i];
    const bool edited = isNoteEdited(n);
    if (onlyEdited && !edited) continue;
    char b[256];
    std::snprintf(b, sizeof b, "%zu,%.4f,%.4f,%s,%.2f,%.2f,%s,%.2f,%.2f,%.1f,%.3f,%s,", i + 1, n.start / sr, n.end / sr, noteName(n.midi).c_str(), n.hz,
                  n.shift, noteName(n.midi + n.shift).c_str(), n.straighten, n.gainDb, n.moveFrames * 1000.0 / sr, n.lengthRatio, edited ? "yes" : "no");
    out += b;
    if (selections && i < selections->size()) out += (*selections)[i];
    out += '\n';
  }
  return out;
}

bool pitchEditsFromCsv(const std::string& csv, double sampleRate, std::vector<PitchNote>& notes, std::string* err, std::vector<std::string>* warnings) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  std::istringstream in(csv);
  std::string line;
  if (!std::getline(in, line) || line.rfind("note,start_s,end_s,", 0) != 0) return fail("This is not a Pitch Editor edit list (the first line should start with note,start_s,end_s).");
  const double sr = sampleRate > 0 ? sampleRate : 1.0;
  auto out = notes;
  int lineNo = 1, rows = 0;
  auto warn = [&](const std::string& m) { if (warnings) warnings->push_back(m); };
  while (std::getline(in, line)) {
    ++lineNo;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    std::vector<std::string> f;
    std::stringstream ls(line);
    for (std::string c; std::getline(ls, c, ',');) f.push_back(c);
    if (f.size() < 11) return fail("Line " + std::to_string(lineNo) + " has too few columns.");
    char* e = nullptr;
    const long idx = std::strtol(f[0].c_str(), &e, 10);
    if (*e || idx < 1 || idx > static_cast<long>(out.size())) return fail("Line " + std::to_string(lineNo) + ": note " + f[0] + " does not exist (the clip has " + std::to_string(out.size()) + " notes).");
    double v[5];
    for (int k = 0; k < 5; ++k) {
      const std::string& t = f[k == 0 ? 5 : k + 6];   // shift_semitones(5), straighten(7), gain_db(8), move_ms(9), length_ratio(10)
      v[k] = std::strtod(t.c_str(), &e);
      if (t.empty() || *e || !std::isfinite(v[k])) return fail("Line " + std::to_string(lineNo) + ": \"" + t + "\" is not a number.");
    }
    PitchNote& n = out[static_cast<std::size_t>(idx - 1)];
    ++rows;
    {
      const double fs = std::strtod(f[1].c_str(), nullptr), fe = std::strtod(f[2].c_str(), nullptr), fh = std::strtod(f[4].c_str(), nullptr);
      const bool hzBad = n.hz > 0 && fh > 0 && std::fabs(fh / n.hz - 1.0) > 0.02;
      const bool timeBad = std::fabs(fs - n.start / sr) > 0.05 || std::fabs(fe - n.end / sr) > 0.05;
      if (hzBad || timeBad) warn("Note " + std::to_string(idx) + ": the file says " + f[4] + " Hz at " + f[1] + "-" + f[2] + " s, but this clip's note is " + std::to_string(static_cast<int>(std::lround(n.hz))) + " Hz at " + std::to_string(n.start / sr).substr(0, 6) + "-" + std::to_string(n.end / sr).substr(0, 6) + " s.");
    }
    n.shift = std::clamp(v[0], -24.0, 24.0);
    n.straighten = std::clamp(v[1], 0.0, 1.0);
    n.gainDb = std::clamp(v[2], -24.0, 12.0);
    const long long lo = -static_cast<long long>(n.start);
    n.moveFrames = std::max(lo, static_cast<long long>(std::llround(v[3] * 0.001 * sr)));
    n.lengthRatio = std::clamp(v[4], 0.25, 4.0);
  }
  (void)rows;   // a shorter list is normal ("edited notes only"), so the count is not checked
  notes = std::move(out);
  return true;
}

std::vector<NoteSpan> spansOfNotes(const std::vector<PitchNote>& notes, const std::vector<std::size_t>& chosen, std::int64_t shiftFrames) {
  std::vector<NoteSpan> r;
  for (std::size_t i : chosen) if (i < notes.size()) r.emplace_back(static_cast<std::int64_t>(notes[i].start) + shiftFrames, static_cast<std::int64_t>(notes[i].end) + shiftFrames);
  return r;
}

std::vector<std::size_t> notesInSpans(const std::vector<PitchNote>& notes, const std::vector<NoteSpan>& spans, std::int64_t shiftFrames) {
  std::vector<std::size_t> r;
  for (std::size_t i = 0; i < notes.size(); ++i) {
    const std::int64_t mid = static_cast<std::int64_t>((notes[i].start + notes[i].end) / 2) + shiftFrames;
    for (const auto& sp : spans) if (mid >= sp.first && mid < sp.second) { r.push_back(i); break; }
  }
  return r;
}

bool isNoteEdited(const PitchNote& n) {
  return std::fabs(n.shift) >= 0.005 || n.straighten > 0 || std::fabs(n.gainDb) >= 0.005 || n.moveFrames != 0 || std::fabs(n.lengthRatio - 1.0) > 1e-3;
}

std::vector<std::size_t> notesByEditState(const std::vector<PitchNote>& notes, bool edited) {
  std::vector<std::size_t> r;
  for (std::size_t i = 0; i < notes.size(); ++i) if (isNoteEdited(notes[i]) == edited) r.push_back(i);
  return r;
}

std::vector<std::size_t> notesInTimeRange(const std::vector<PitchNote>& notes, double sampleRate, double fromS, double toS) {
  std::vector<std::size_t> r;
  const double sr = sampleRate > 0 ? sampleRate : 1.0;
  for (std::size_t i = 0; i < notes.size(); ++i) if (notes[i].end / sr > fromS && notes[i].start / sr < toS) r.push_back(i);
  return r;
}

std::vector<std::size_t> notesInPitchRange(const std::vector<PitchNote>& notes, double loMidi, double hiMidi) {
  std::vector<std::size_t> r;
  for (std::size_t i = 0; i < notes.size(); ++i) { const double m = std::round(notes[i].midi); if (m >= loMidi && m <= hiMidi) r.push_back(i); }
  return r;
}

bool parseNoteName(const std::string& text, double& midi) {
  if (text.empty()) return false;
  char* e = nullptr;
  const double num = std::strtod(text.c_str(), &e);
  if (!*e) { if (!std::isfinite(num)) return false; midi = num; return true; }
  static const int base[] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
  const char c = text[0];
  const char up = static_cast<char>(c >= 'a' && c <= 'g' ? c - 32 : c);
  if (up < 'A' || up > 'G') return false;
  int pc = base[up - 'A'];
  std::size_t k = 1;
  if (k < text.size() && (text[k] == '#' || text[k] == 'b')) { pc += text[k] == '#' ? 1 : -1; ++k; }
  if (k >= text.size()) return false;
  char* e2 = nullptr;
  const long oct = std::strtol(text.c_str() + k, &e2, 10);
  if (*e2 || oct < -1 || oct > 9) return false;
  midi = static_cast<double>((oct + 1) * 12 + pc);
  return true;
}

}  // namespace wezt::music
