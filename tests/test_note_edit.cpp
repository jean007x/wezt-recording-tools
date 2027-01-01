#include <cmath>
#include <cstdio>
#include <vector>

#include "music/audio_to_midi.h"
#include "music/note_edit.h"

using namespace wezt;
using namespace wezt::music;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static const double SR = 48000;
// A voice-like tone: a few harmonics, optional vibrato (cents depth, 5.5 Hz).
static void tone(AudioBuffer& b, std::size_t at, std::size_t n, double hz, double vibCents = 0) {
  double ph = 0;
  for (std::size_t i = 0; i < n && at + i < b.frames; ++i) {
    const double t = static_cast<double>(i) / SR;
    const double f = hz * std::pow(2.0, vibCents / 1200.0 * std::sin(2 * M_PI * 5.5 * t));
    ph += 2 * M_PI * f / SR;
    const float env = static_cast<float>(std::min({1.0, t * 80, (static_cast<double>(n - i) / SR) * 80}));
    b.channel(0)[at + i] = env * 0.3f * static_cast<float>(std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph) + 0.15 * std::sin(4 * ph));
  }
}
// Median detected pitch (midi) in [a, b) samples.
static double pitchIn(const AudioBuffer& b, std::size_t a, std::size_t e) {
  std::vector<double> m;
  for (const auto& f : trackPitch(b, SR)) if (f.hz > 0 && f.confidence > 0.5 && f.time * SR >= a && f.time * SR < e) m.push_back(69 + 12 * std::log2(f.hz / 440.0));
  if (m.empty()) return 0;
  std::sort(m.begin(), m.end());
  return m[m.size() / 2];
}

int main() {
  {   // guard: a held note with a loudness wobble (down to about 35% for 20 ms) and a pitch that begins to drift afterwards stays one note (this case did not fail at the looser 40% limit; the song check did)
    AudioBuffer b(1, static_cast<std::size_t>(SR * 2.0)); double ph = 0;
    const std::size_t n = static_cast<std::size_t>(SR * 1.2), a0 = static_cast<std::size_t>(SR * 0.3);
    for (std::size_t i = 0; i < n; ++i) {
      const double t = static_cast<double>(i) / SR, d = (t - 0.6) / 0.012;
      const double m = 62.0 + (t > 0.62 ? std::min(0.6, (t - 0.62) * 6.0) : 0.0);
      ph += 2 * M_PI * 440.0 * std::pow(2.0, (m - 69.0) / 12.0) / SR;
      const double env = std::min({1.0, t * 40, (1.2 - t) * 40}) * (1.0 - 0.67 * std::exp(-d * d));
      b.channel(0)[a0 + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
    }
    CHECK(detectPitchNotes(b, SR).size() == 1);
  }
  {   // 500 ms notes entered by 250 ms glides with a 50-cent vibrato on top: the vibrato hides the glide from a plain drift test, a line-plus-sine fit sees it
    const double steps[] = {0, 2, 4, 2, 5, 3, 0, 2};
    const std::size_t n = static_cast<std::size_t>(0.5 * SR);
    AudioBuffer b(1, n * 8 + 4800); double ph = 0, prev = 60;
    for (int k = 0; k < 8; ++k) for (std::size_t i = 0; i < n; ++i) {
      const double t = static_cast<double>(i) / SR, midi = 60 + steps[k], glide = t * 1000 < 250 ? (midi - prev) * (1 - t * 1000 / 250) : 0;
      const double vib = 0.5 * std::sin(2 * M_PI * 5.5 * (static_cast<double>(k) * n + i) / SR);
      ph += 2 * M_PI * 440.0 * std::pow(2.0, (midi - glide + vib - 69.0) / 12.0) / SR;
      const double env = std::min({1.0, t * 100, static_cast<double>(n - i) / SR * 100});
      b.channel(0)[static_cast<std::size_t>(k) * n + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
      if (i == n - 1) prev = midi;
    }
    CHECK(detectPitchNotes(b, SR).size() == 8);
  }
  {   // legato notes whose glides take 60% of each 200 ms note: a held pitch, then a ramp into the next note, with a loudness dip between
    const double steps[] = {0, 2, 4, 2, 5, 3, 0, 2};
    const std::size_t n = static_cast<std::size_t>(0.2 * SR);
    AudioBuffer b(1, n * 8 + 4800); double ph = 0, prev = 60;
    for (int k = 0; k < 8; ++k) for (std::size_t i = 0; i < n; ++i) {
      const double t = static_cast<double>(i) / SR, midi = 60 + steps[k], glide = t * 1000 < 120 ? (midi - prev) * (1 - t * 1000 / 120) : 0;
      ph += 2 * M_PI * 440.0 * std::pow(2.0, (midi - glide - 69.0) / 12.0) / SR;
      const double env = std::min({1.0, t * 100, static_cast<double>(n - i) / SR * 100});
      b.channel(0)[static_cast<std::size_t>(k) * n + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
      if (i == n - 1) prev = midi;
    }
    CHECK(detectPitchNotes(b, SR).size() == 8);
  }
  {   // quick legato notes with 40 ms glides between them: the pitch sweeps back through earlier notes' pitches, but each fade between notes marks a boundary
    const double steps[] = {0, 2, 4, 2, 5, 3, 0, 2};
    const std::size_t n = static_cast<std::size_t>(0.1 * SR);
    AudioBuffer b(1, n * 8 + 4800); double ph = 0, prev = 60;
    for (int k = 0; k < 8; ++k) for (std::size_t i = 0; i < n; ++i) {
      const double t = static_cast<double>(i) / SR, midi = 60 + steps[k], glide = t * 1000 < 40 ? (midi - prev) * (1 - t * 1000 / 40) : 0;
      ph += 2 * M_PI * 440.0 * std::pow(2.0, (midi - glide - 69.0) / 12.0) / SR;
      const double env = std::min({1.0, t * 100, static_cast<double>(n - i) / SR * 100});
      b.channel(0)[static_cast<std::size_t>(k) * n + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
      if (i == n - 1) prev = midi;
    }
    CHECK(detectPitchNotes(b, SR).size() == 8);
  }
  {   // quiet notes in room noise after a loud passage: the noise fills the drop between two notes of the same pitch, but it is still two notes (the noise floor is not counted as loudness)
    auto quiet = [&](double gapMs) {
      AudioBuffer b(1, static_cast<std::size_t>(SR * 4.0));
      unsigned rs = 4242u; auto rnd = [&] { rs = rs * 1664525u + 1013904223u; return static_cast<double>(rs >> 8) / 8388608.0 - 1.0; };
      const std::size_t n1 = static_cast<std::size_t>(SR * 0.6), g = static_cast<std::size_t>(SR * gapMs / 1000.0), a0 = static_cast<std::size_t>(SR * 2.4);
      tone(b, static_cast<std::size_t>(SR * 0.4), static_cast<std::size_t>(SR * 1.2), 330.0, 0.0);   // loud
      AudioBuffer t1(1, n1), t2(1, n1); tone(t1, 0, n1, 440.0, 0.0); tone(t2, 0, n1, 449.0, 0.0);
      for (std::size_t i = 0; i < n1; ++i) { b.channel(0)[a0 + i] = 0.07f * t1.channel(0)[i]; b.channel(0)[a0 + n1 + g + i] = 0.07f * t2.channel(0)[i]; }
      for (std::size_t i = 0; i < b.frames; ++i) b.channel(0)[i] += static_cast<float>(0.007 * rnd());
      return detectPitchNotes(b, SR);
    };
    CHECK(quiet(8.0).size() == 3);   // the loud note and the two quiet ones
  }
  {   // a wide vibrato (about a semitone each way) that ends in a trough: the last swing is part of the note, not a short note of its own
    for (double phase : {0.0, 0.7, 1.4, 1.9, 2.5, 3.1, 3.8, 4.4, 5.2}) {
      AudioBuffer b(1, static_cast<std::size_t>(SR * 1.6));
      double ph = 0; const std::size_t n = static_cast<std::size_t>(SR * 0.9), a = static_cast<std::size_t>(SR * 0.3);
      for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / SR, m = 72.0 + 1.05 * std::min(1.0, t / 0.2) * std::sin(2 * M_PI * 5.0 * t + phase);
        ph += 2 * M_PI * 440.0 * std::pow(2.0, (m - 69.0) / 12.0) / SR;
        const double env = std::min({1.0, t * 40, (0.9 - t) * 40});
        b.channel(0)[a + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
      }
      CHECK(detectPitchNotes(b, SR).size() == 1);
    }
  }
  {   // a note that starts with a steady 100 ms glide down from the previous note's pitch (after a short silence) is one note, not a note plus a fragment
    AudioBuffer b(1, static_cast<std::size_t>(SR * 2.0));
    auto put = [&](double t0, double dur, double fromMidi, double toMidi, double glideS) {
      double ph = 0; const std::size_t n = static_cast<std::size_t>(dur * SR), a = static_cast<std::size_t>(t0 * SR);
      for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / SR, m = t < glideS ? toMidi + (fromMidi - toMidi) * (1 - t / glideS) : toMidi;
        ph += 2 * M_PI * 440.0 * std::pow(2.0, (m - 69.0) / 12.0) / SR;
        const double env = std::min({1.0, t * 40, (dur - t) * 40});
        b.channel(0)[a + i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
      }
    };
    put(0.2, 0.6, 83.0, 83.0, 0.0);
    put(0.88, 0.7, 82.8, 81.35, 0.11);
    const auto d = detectPitchNotes(b, SR);
    CHECK(d.size() == 2);
    if (d.size() == 2) CHECK(std::fabs(d[1].midi - 81.35) < 0.4 && d[1].start < static_cast<std::size_t>(SR * 0.95));
  }
  {   // two sung notes of nearly the same pitch with a short deep drop in loudness between them are two notes; the same without the drop is one note
    auto two = [&](double gapMs, double hz2) {
      AudioBuffer b(1, static_cast<std::size_t>(SR * 2.0));
      const std::size_t n1 = static_cast<std::size_t>(SR * 0.6), g = static_cast<std::size_t>(SR * gapMs / 1000.0), a0 = static_cast<std::size_t>(SR * 0.2);
      tone(b, a0, n1, 440.0, 0.0);
      for (std::size_t i = 0; i < n1 && a0 + n1 + g + i < b.frames; ++i) b.channel(0)[a0 + n1 + g + i] = 0.f;
      AudioBuffer t2(1, b.frames); tone(t2, 0, n1, hz2, 0.0);
      for (std::size_t i = 0; i < n1 && a0 + n1 + g + i < b.frames; ++i) b.channel(0)[a0 + n1 + g + i] = t2.channel(0)[i];
      return detectPitchNotes(b, SR);
    };
    // the tone's own 12 ms fade-out and fade-in leave a short deep gap; 440 Hz and 449 Hz are 35 cents apart
    CHECK(two(12.0, 449.0).size() == 2);
    CHECK(two(6.0, 449.0).size() == 2);   // a gap under 10 ms: the fades on either side still make a drop of more than 10 ms
  }
  {   // an edited high note lands on the target pitch (periods are not whole samples; truncating them made it ~15 cents sharp)
    for (double hz : {587.3, 698.5, 783.99, 880.0}) {
      AudioBuffer hi(1, static_cast<std::size_t>(SR * 1.0));
      tone(hi, static_cast<std::size_t>(SR * 0.1), static_cast<std::size_t>(SR * 0.8), hz, 0.0);
      auto hn = detectPitchNotes(hi, SR);
      CHECK(hn.size() == 1);
      if (hn.size() != 1) continue;
      hn[0].shift = 2.0;
      const AudioBuffer o = applyPitchNotes(hi, SR, hn);
      const double want = 69 + 12 * std::log2(hz / 440.0) + 2.0;
      CHECK(std::fabs(pitchIn(o, static_cast<std::size_t>(SR * 0.3), static_cast<std::size_t>(SR * 0.7)) - want) < 0.06);   // within 6 cents
    }
  }
  {   // a voiced fricative (voice under a hiss) joins the note of the vowel after it, and bridges two vowels of the same pitch; a silent gap does not
    unsigned rs = 777u; auto rnd = [&] { rs = rs * 1664525u + 1013904223u; return static_cast<double>(rs >> 8) / 8388608.0 - 1.0; };
    auto zish = [&](AudioBuffer& b, std::size_t at, std::size_t n, double hz) {
      double ph = 0, prevx = 0;
      for (std::size_t i = 0; i < n; ++i) {
        ph += 2 * M_PI * hz / SR; const double x = rnd(), y = x - prevx; prevx = x;
        b.channel(0)[at + i] = static_cast<float>(0.1 * (std::sin(ph) + 0.4 * std::sin(2 * ph)) + 0.05 * y);
      }
    };
    const std::size_t C = static_cast<std::size_t>(SR * 0.12), V = static_cast<std::size_t>(SR * 0.5), at0 = static_cast<std::size_t>(SR * 0.1);
    AudioBuffer cv(1, static_cast<std::size_t>(SR * 1.0));
    zish(cv, at0, C, 293.66); tone(cv, at0 + C, V, 293.66, 0.0);
    const auto n1 = detectPitchNotes(cv, SR);
    CHECK(n1.size() == 1 && n1[0].start < at0 + static_cast<std::size_t>(SR * 0.04) && std::fabs(n1[0].midi - 62.0) < 0.3);
    AudioBuffer vcv(1, static_cast<std::size_t>(SR * 1.8));
    tone(vcv, at0, V, 293.66, 0.0); zish(vcv, at0 + V, C, 293.66); tone(vcv, at0 + V + C, V, 293.66, 0.0);
    CHECK(detectPitchNotes(vcv, SR).size() == 1);
    AudioBuffer gap2(1, static_cast<std::size_t>(SR * 1.8));   // the same with real silence between: two notes
    tone(gap2, at0, V, 293.66, 0.0); tone(gap2, at0 + V + C, V, 293.66, 0.0);
    CHECK(detectPitchNotes(gap2, SR).size() == 2);
  }
  {   // a sung syllable with a sibilant before it and a breathy onset: one note at the vowel's pitch, the hiss is left out and untouched by an edit
    AudioBuffer sy(1, static_cast<std::size_t>(SR * 1.2));
    unsigned rs = 12345u; auto rnd = [&] { rs = rs * 1664525u + 1013904223u; return static_cast<double>(rs >> 8) / 8388608.0 - 1.0; };
    const std::size_t sib = static_cast<std::size_t>(SR * 0.15), vow0 = static_cast<std::size_t>(SR * 0.25), vowN = static_cast<std::size_t>(SR * 0.6);
    double prevx = 0;
    for (std::size_t i = 0; i < sib; ++i) { const double x = rnd(); sy.channel(0)[static_cast<std::size_t>(SR * 0.05) + i] = static_cast<float>(0.12 * (x - prevx) * std::sin(M_PI * static_cast<double>(i) / static_cast<double>(sib))); prevx = x; }
    tone(sy, vow0, vowN, 261.63, 30.0);
    for (std::size_t i = 0; i < static_cast<std::size_t>(SR * 0.06); ++i) sy.channel(0)[vow0 + i] += static_cast<float>(0.08 * rnd() * (1.0 - static_cast<double>(i) / (SR * 0.06)));   // breathy onset
    auto sn = detectPitchNotes(sy, SR);
    CHECK(sn.size() == 1 && std::fabs(sn[0].midi - 60.0) < 0.3 && sn[0].start >= static_cast<std::size_t>(SR * 0.2) && sn[0].start < static_cast<std::size_t>(SR * 0.35));
    if (sn.size() == 1) {
      sn[0].shift = 2.0;
      const AudioBuffer o = applyPitchNotes(sy, SR, sn);
      double dmax = 0; for (std::size_t i = 0; i < static_cast<std::size_t>(SR * 0.2); ++i) dmax = std::max(dmax, static_cast<double>(std::fabs(o.channel(0)[i] - sy.channel(0)[i])));
      CHECK(dmax < 1e-4);   // the sibilant lies outside the note, so it comes out unchanged
    }
  }
  {   // a quick run (150 ms notes, steps of 2 and 1 semitones, vibrato) stays eight notes; a 250 ms slide into a note does not leave a stray piece
    const double steps[] = {0, 2, 4, 2, 5, 3, 0, 2};
    const std::size_t n = static_cast<std::size_t>(SR * 0.15);
    AudioBuffer r(1, n * 8 + 4800);
    for (int k = 0; k < 8; ++k) tone(r, k * n, n, 261.63 * std::pow(2.0, steps[k] / 12.0), 50.0);
    CHECK(detectPitchNotes(r, SR).size() == 8);
    {   // 100 ms notes with no gap, steps of 1 to 2 semitones, going back to an earlier pitch: still eight
      const std::size_t n1 = static_cast<std::size_t>(SR * 0.1);
      AudioBuffer fast(1, n1 * 8 + 4800);
      for (int k = 0; k < 8; ++k) tone(fast, k * n1, n1, 261.63 * std::pow(2.0, steps[k] / 12.0), 0.0);
      CHECK(detectPitchNotes(fast, SR).size() == 8);
    }
    AudioBuffer sl(1, static_cast<std::size_t>(SR * 1.6));
    double ph = 0;
    for (std::size_t i = 0; i < sl.frames; ++i) {
      const double t = static_cast<double>(i) / SR;
      const double midi = t < 0.6 ? 60.0 : (t < 0.85 ? 60.0 + 5.0 * (t - 0.6) / 0.25 : 65.0);   // hold C4, slide up 5 semitones in 250 ms, hold F4
      ph += 2 * M_PI * 440.0 * std::pow(2.0, (midi - 69.0) / 12.0) / SR;
      const double env = std::min({1.0, t * 40, (static_cast<double>(sl.frames - i) / SR) * 40});
      sl.channel(0)[i] = static_cast<float>(0.25 * env * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph)));
    }
    const auto sn = detectPitchNotes(sl, SR);
    CHECK(sn.size() == 2 && std::fabs(sn[0].midi - 60.0) < 0.3 && std::fabs(sn[1].midi - 65.0) < 0.3);
  }
  {   // wide vibrato must not chop a held note, while a real one-semitone step under vibrato still splits
    AudioBuffer w(1, static_cast<std::size_t>(SR * 1.4));
    tone(w, static_cast<std::size_t>(SR * 0.1), static_cast<std::size_t>(SR * 1.2), 220.0, 80.0);
    const auto held = detectPitchNotes(w, SR);
    CHECK(held.size() == 1 && std::fabs(held[0].midi - 57.0) < 0.3);
    AudioBuffer w2(1, static_cast<std::size_t>(SR * 2.0));
    tone(w2, static_cast<std::size_t>(SR * 0.1), static_cast<std::size_t>(SR * 0.8), 220.0, 60.0);
    tone(w2, static_cast<std::size_t>(SR * 0.95), static_cast<std::size_t>(SR * 0.8), 220.0 * std::pow(2.0, 1.0 / 12), 60.0);
    const auto step = detectPitchNotes(w2, SR);
    CHECK(step.size() == 2 && step[1].midi - step[0].midi > 0.8 && step[1].midi - step[0].midi < 1.2);
  }
  AudioBuffer a(1, static_cast<std::size_t>(SR * 2.4));
  const std::size_t N = static_cast<std::size_t>(SR * 0.6);
  tone(a, static_cast<std::size_t>(SR * 0.1), N, 220.0);                       // A3
  tone(a, static_cast<std::size_t>(SR * 0.8), N, 261.63 * std::pow(2.0, 0.3 / 12));   // C4, 30 cents sharp
  tone(a, static_cast<std::size_t>(SR * 1.5), N, 329.63, 40.0);                // E4 with vibrato
  auto notes = detectPitchNotes(a, SR);
  CHECK(notes.size() == 3);
  if (notes.size() == 3) {
    CHECK(std::fabs(notes[0].midi - 57.0) < 0.25 && std::fabs(notes[1].midi - 60.3) < 0.25 && std::fabs(notes[2].midi - 64.0) < 0.3);
    CHECK(notes[0].start < notes[1].start && notes[0].end <= notes[1].start && notes[1].end <= notes[2].start);
    CHECK(std::llabs(static_cast<long long>(notes[1].start) - static_cast<long long>(SR * 0.8)) < static_cast<long long>(SR * 0.05));

    // no edits: bit-exact copy
    auto same = applyPitchNotes(a, SR, notes);
    bool exact = same.frames == a.frames;
    for (std::size_t i = 0; exact && i < a.frames; ++i) exact = same.channel(0)[i] == a.channel(0)[i];
    CHECK(exact);

    // move the middle note up two semitones; neighbours and the gaps stay
    auto edited = notes; edited[1].shift = 2.0;
    auto r = applyPitchNotes(a, SR, edited);
    CHECK(r.frames == a.frames && r.channels == 1);
    const std::size_t m0 = notes[1].start + static_cast<std::size_t>(SR * 0.1), m1 = notes[1].end - static_cast<std::size_t>(SR * 0.1);
    std::printf("mid note pitch %.3f (want 62.3)\n", pitchIn(r, m0, m1));
    CHECK(std::fabs(pitchIn(r, m0, m1) - (60.3 + 2.0)) < 0.35);
    CHECK(std::fabs(pitchIn(r, notes[0].start + 4000, notes[0].end - 4000) - 57.0) < 0.25);
    bool outsideSame = true;
    for (std::size_t i = 0; i < notes[1].start; ++i) if (r.channel(0)[i] != a.channel(0)[i]) { outsideSame = false; break; }
    for (std::size_t i = notes[1].end; i < a.frames; ++i) if (r.channel(0)[i] != a.channel(0)[i]) { outsideSame = false; break; }
    CHECK(outsideSame);
    double peak = 0; for (std::size_t i = 0; i < r.frames; ++i) peak = std::max(peak, static_cast<double>(std::fabs(r.channel(0)[i])));
    CHECK(peak > 0.2 && peak < 1.0);

    // snap to C major: 60.3 -> 60, 57 stays A (in key), 64 stays
    auto snapped = notes; snapPitchNotes(snapped, Key{0, Mode::Major});
    CHECK(std::fabs(snapped[1].targetMidi() - 60.0) < 1e-9 && std::fabs(snapped[0].shift) < 0.26 && std::fabs(snapped[2].shift) < 0.3);
    auto half = notes; snapPitchNotes(half, Key{0, Mode::Major}, 0.5);
    CHECK(std::fabs(half[1].shift - (60.0 - notes[1].midi) * 0.5) < 1e-9);
    // C# is out of C major: a note at 61.2 goes to 62 (D) or 60 (C) -- the nearer, 62? 61.2 is 1.2 from C and 0.8 from D
    std::vector<PitchNote> one(1); one[0].midi = 61.2; snapPitchNotes(one, Key{0, Mode::Major}); CHECK(std::fabs(one[0].targetMidi() - 62.0) < 1e-9);
    snapPitchNotesChromatic(one); CHECK(std::fabs(one[0].targetMidi() - 61.0) < 1e-9);

    // straighten: vibrato of the third note shrinks
    auto spread = [&](const AudioBuffer& b) {
      std::vector<double> m;
      for (const auto& f : trackPitch(b, SR)) if (f.hz > 0 && f.confidence > 0.5 && f.time * SR >= notes[2].start + 3000 && f.time * SR < notes[2].end - 3000) m.push_back(69 + 12 * std::log2(f.hz / 440.0));
      if (m.size() < 5) return 99.0;
      std::sort(m.begin(), m.end());
      return m[m.size() * 9 / 10] - m[m.size() / 10];
    };
    auto st = notes; st[2].straighten = 1.0;
    auto rs = applyPitchNotes(a, SR, st);
    const double before = spread(a), after = spread(rs);
    CHECK(before > 0.4);
    CHECK(after < before * 0.6);
    std::printf("vibrato spread %.2f -> %.2f semitones\n", before, after);
  }

  {  // level, timing and length
    auto notes2 = detectPitchNotes(a, SR);
    CHECK(notes2.size() == 3);
    auto rms = [&](const AudioBuffer& b, std::size_t x, std::size_t y) { double e = 0; for (std::size_t i = x; i < y && i < b.frames; ++i) e += b.channel(0)[i] * b.channel(0)[i]; return std::sqrt(e / static_cast<double>(std::max<std::size_t>(1, y - x))); };
    auto g = notes2; g[0].gainDb = -6.0;
    auto rg = applyPitchNotes(a, SR, g);
    const std::size_t x0 = notes2[0].start + 4000, x1 = notes2[0].end - 4000;
    CHECK(std::fabs(rms(rg, x0, x1) / rms(a, x0, x1) - 0.5) < 0.02);
    CHECK(std::fabs(rms(rg, notes2[1].start, notes2[1].end) - rms(a, notes2[1].start, notes2[1].end)) < 1e-6);
    // move the middle note 0.08 s later: its old start falls silent, the new place sounds, the pitch is unchanged
    auto mv = notes2; mv[1].moveFrames = static_cast<long long>(SR * 0.08);
    auto rm = applyPitchNotes(a, SR, mv);
    CHECK(rms(rm, notes2[1].start + 600, notes2[1].start + 2400) < 0.02 * rms(a, notes2[1].start + 600, notes2[1].start + 2400) + 1e-4);
    const std::size_t after = notes2[1].end + 1000;
    CHECK(rms(rm, after, after + 2000) > 0.05);
    CHECK(std::fabs(pitchIn(rm, notes2[1].start + 8000, notes2[1].end - 2000) - notes2[1].midi) < 0.3);
    // longer: the note stays at its start and now runs 1.1x as long; the pitch is unchanged
    auto lg = notes2; lg[1].lengthRatio = 1.1;
    auto rl = applyPitchNotes(a, SR, lg);
    const std::size_t endNew = notes2[1].start + static_cast<std::size_t>(static_cast<double>(notes2[1].end - notes2[1].start) * 1.1);
    CHECK(rms(rl, notes2[1].end + 300, notes2[1].end + 2000) > 0.05);
    CHECK(rms(rl, endNew + 300, endNew + 900) < 0.02);
    CHECK(std::fabs(pitchIn(rl, notes2[1].start + 6000, notes2[1].end + 2000) - notes2[1].midi) < 0.3);
    // a move past the end of the recording is cut off, not wrapped
    auto far = notes2; far[2].moveFrames = static_cast<long long>(SR * 5);
    auto rf = applyPitchNotes(a, SR, far);
    CHECK(rf.frames == a.frames);
  }
  {  // split and merge
    auto nn = detectPitchNotes(a, SR);
    CHECK(nn.size() == 3);
    nn[1].shift = 1.0;
    const std::size_t mid = (nn[1].start + nn[1].end) / 2;
    CHECK(splitPitchNote(nn, 1, mid, a, SR));
    CHECK(nn.size() == 4 && nn[1].end == mid && nn[2].start == mid && nn[2].end > mid);
    CHECK(nn[1].shift == 0 && nn[2].shift == 0);                                   // edits cleared
    CHECK(std::fabs(nn[1].midi - 60.3) < 0.3 && std::fabs(nn[2].midi - 60.3) < 0.3);
    CHECK(!splitPitchNote(nn, 1, nn[1].start + 100, a, SR));                       // too close to the edge
    CHECK(!splitPitchNote(nn, 1, nn[1].end + 5000, a, SR));                        // outside the note
    CHECK(!splitPitchNote(nn, 9, mid, a, SR));
    CHECK(mergePitchNotes(nn, 1, a, SR));
    CHECK(nn.size() == 3 && nn[1].end > mid && std::fabs(nn[1].midi - 60.3) < 0.3);
    CHECK(!mergePitchNotes(nn, 2, a, SR));                                         // no next note
    // edits made after a split still render: move the second half up an octave-fifth and look at the pitch
    CHECK(splitPitchNote(nn, 1, mid, a, SR));
    nn[2].shift = 3.0;
    auto rr = applyPitchNotes(a, SR, nn);
    CHECK(std::fabs(pitchIn(rr, mid + 4000, nn[2].end - 3000) - (60.3 + 3.0)) < 0.4);
    CHECK(std::fabs(pitchIn(rr, nn[1].start + 3000, mid - 3000) - 60.3) < 0.3);
  }

  {  // scale membership (the note view's guide rows)
    const Key cmaj{0, Mode::Major}, amin{9, Mode::Minor};
    CHECK(pitchInKey(cmaj, 60) && pitchInKey(cmaj, 64) && !pitchInKey(cmaj, 61) && pitchInKey(cmaj, 72) && pitchInKey(cmaj, -12));
    CHECK(pitchInKey(amin, 57) && pitchInKey(amin, 60) && !pitchInKey(amin, 58));
  }

  // edge cases: silence, tiny buffer, stereo keeps channels, out-of-range notes ignored
  AudioBuffer sil(1, 48000);
  CHECK(detectPitchNotes(sil, SR).empty());
  AudioBuffer tiny(1, 10);
  CHECK(detectPitchNotes(tiny, SR).empty());
  AudioBuffer st(2, 48000);
  tone(st, 0, 48000, 200.0);
  std::copy(st.channel(0), st.channel(0) + 48000, st.channel(1));
  std::vector<PitchNote> bogus(2);
  bogus[0].start = 40000; bogus[0].end = 90000; bogus[0].shift = 1; bogus[0].hz = 200;       // runs past the end
  bogus[1].start = 100000; bogus[1].end = 200000; bogus[1].shift = 1;                         // wholly outside
  auto rb = applyPitchNotes(st, SR, bogus);
  CHECK(rb.channels == 2 && rb.frames == 48000);
  {  // edit-list CSV
    std::vector<PitchNote> n(2);
    n[0].start = 0; n[0].end = 24000; n[0].midi = 60.0; n[0].hz = 261.63;
    n[1].start = 24000; n[1].end = 48000; n[1].midi = 62.0; n[1].hz = 293.66; n[1].shift = 2; n[1].gainDb = -3; n[1].moveFrames = 480;
    const std::string all = pitchEditsToCsv(n, SR), some = pitchEditsToCsv(n, SR, true);
    CHECK(all.find("note,start_s") == 0);
    CHECK(all.find("1,0.0000,0.5000,C4,261.63,0.00,C4,0.00,0.00,0.0,1.000,no") != std::string::npos);
    CHECK(all.find("2,0.5000,1.0000,D4,293.66,2.00,E4,0.00,-3.00,10.0,1.000,yes") != std::string::npos);
    CHECK(some.find("C4,261") == std::string::npos && some.find("E4") != std::string::npos);
    CHECK(pitchEditsToCsv({}, SR).find('\n') == pitchEditsToCsv({}, SR).size() - 1);   // header only
  }
  {  // CSV round trip
    std::vector<PitchNote> n(2);
    n[0].start = 0; n[0].end = 24000; n[0].midi = 60; n[0].hz = 261.63;
    n[1].start = 24000; n[1].end = 48000; n[1].midi = 62; n[1].hz = 293.66; n[1].shift = -1.5; n[1].straighten = 0.5; n[1].gainDb = 4; n[1].moveFrames = 480; n[1].lengthRatio = 1.25;
    const std::string csv = pitchEditsToCsv(n, SR);
    std::vector<PitchNote> m(2); m[0].start = 0; m[1].start = 24000; m[0].shift = 3;
    std::string e;
    CHECK(pitchEditsFromCsv(csv, SR, m, &e));
    CHECK(m[0].shift == 0 && std::fabs(m[1].shift + 1.5) < 1e-9 && std::fabs(m[1].straighten - 0.5) < 1e-9 && std::fabs(m[1].gainDb - 4) < 1e-9);
    CHECK(m[1].moveFrames == 480 && std::fabs(m[1].lengthRatio - 1.25) < 1e-9);
    auto keep = m;
    CHECK(!pitchEditsFromCsv("hello\n", SR, m, &e) && !e.empty());
    CHECK(!pitchEditsFromCsv(csv + "9,0,0,C4,1,1,C4,0,0,0,1,yes\n", SR, m, &e));      // note 9 does not exist
    CHECK(!pitchEditsFromCsv(csv + "1,0,0,C4,1,abc,C4,0,0,0,1,yes\n", SR, m, &e));    // not a number
    CHECK(m[1].shift == keep[1].shift && m[0].shift == keep[0].shift);                  // unchanged on failure
    CHECK(pitchEditsFromCsv("note,start_s,end_s,a,b,c,d,e,f,g,h,i\n2,0,0,D4,1,99,E4,5,50,0,9,yes\r\n", SR, m, &e));
    {  // mismatch warnings
      std::vector<PitchNote> same(2); same[0].start = 0; same[0].end = 24000; same[0].hz = 261.63; same[1].start = 24000; same[1].end = 48000; same[1].hz = 293.66;
      std::vector<std::string> w;
      CHECK(pitchEditsFromCsv(csv, SR, same, &e, &w) && w.empty());                       // the file's own clip: no warning
      auto other = same; other[1].hz = 350; other[0].start = 5000;                        // another clip: pitch and time differ
      w.clear(); CHECK(pitchEditsFromCsv(csv, SR, other, &e, &w) && w.size() == 2 && w[0].find("Note 1") == 0);
      std::vector<PitchNote> three(3); three[0] = same[0]; three[1] = same[1]; three[2].start = 48000; three[2].end = 60000; w.clear();
      CHECK(pitchEditsFromCsv(csv, SR, three, &e, &w) && w.empty());   // a shorter list is not a mismatch
    }
    CHECK(m[1].shift == 24 && m[1].straighten == 1 && m[1].gainDb == 12 && m[1].lengthRatio == 4);   // clamped
  }
  {  // picking by time and pitch, note names
    std::vector<PitchNote> n(3);
    n[0].start = 0; n[0].end = 24000; n[0].midi = 60.2;
    n[1].start = 24000; n[1].end = 48000; n[1].midi = 72.0;
    n[2].start = 48000; n[2].end = 72000; n[2].midi = 71.6;     // rounds to 72
    const double inf = 1e18;
    CHECK(notesInTimeRange(n, SR, 0.6, inf).size() == 2 && notesInTimeRange(n, SR, 0.6, inf)[0] == 1);
    CHECK(notesInTimeRange(n, SR, -inf, 0.4).size() == 1);
    CHECK(notesInTimeRange(n, SR, 0.5, 0.5).size() == 0 || notesInTimeRange(n, SR, 0.5, 0.5).size() == 1);   // a point on a boundary: no crash
    CHECK(notesInTimeRange(n, SR, 5, 6).empty());
    CHECK(notesInPitchRange(n, 72, inf).size() == 2 && notesInPitchRange(n, -inf, 60).size() == 1 && notesInPitchRange(n, 61, 71).empty());
    double m = 0;
    CHECK(parseNoteName("C5", m) && m == 72 && parseNoteName("c#4", m) && m == 61 && parseNoteName("Bb3", m) && m == 58 && parseNoteName("A4", m) && m == 69);
    CHECK(parseNoteName("60", m) && m == 60 && parseNoteName("-1", m) && m == -1);
    CHECK(!parseNoteName("", m) && !parseNoteName("H4", m) && !parseNoteName("C", m) && !parseNoteName("C#x", m) && !parseNoteName("C99", m) && !parseNoteName("nan", m));
  }
  {  // edit state
    std::vector<PitchNote> n(3);
    n[1].shift = 1; n[2].lengthRatio = 1.5;
    CHECK(!isNoteEdited(n[0]) && isNoteEdited(n[1]) && isNoteEdited(n[2]));
    CHECK(notesByEditState(n, true).size() == 2 && notesByEditState(n, false).size() == 1 && notesByEditState(n, false)[0] == 0);
    n[0].gainDb = 0.004; n[0].moveFrames = 0; CHECK(!isNoteEdited(n[0]));                    // below the threshold: untouched
    n[0].moveFrames = 1; CHECK(isNoteEdited(n[0]));
  }
  {  // saved selections as spans
    std::vector<PitchNote> n(3);
    n[0].start = 0; n[0].end = 1000; n[1].start = 1000; n[1].end = 2000; n[2].start = 2000; n[2].end = 3000;
    const auto spans = spansOfNotes(n, {0, 2, 9}, 500);      // the clip starts 500 frames into its file; index 9 does not exist
    CHECK(spans.size() == 2 && spans[0].first == 500 && spans[0].second == 1500 && spans[1].first == 2500);
    auto hit = notesInSpans(n, spans, 500);
    CHECK(hit.size() == 2 && hit[0] == 0 && hit[1] == 2);
    // the notes change (a split in the middle of note 1, so 4 notes now): the saved span still finds both halves, and not the others
    std::vector<PitchNote> m(4);
    m[0] = n[0]; m[1].start = 1000; m[1].end = 1500; m[2].start = 1500; m[2].end = 2000; m[3] = n[2];
    hit = notesInSpans(m, spansOfNotes(n, {1}, 0), 0);
    CHECK(hit.size() == 2 && hit[0] == 1 && hit[1] == 2);
    CHECK(notesInSpans(n, {}, 0).empty());
  }
  {  // selection column
    std::vector<PitchNote> n(3);
    n[0].start = 0; n[0].end = 1000; n[1].start = 1000; n[1].end = 2000; n[2].start = 2000; n[2].end = 3000;
    n[0].midi = n[1].midi = n[2].midi = 60; n[0].hz = n[1].hz = n[2].hz = 261.63;
    const std::vector<std::pair<std::string, std::vector<NoteSpan>>> sets = {{"chorus, \"big\"", {{0, 2000}}}, {"high", {{1000, 3000}}}};
    const auto lab = selectionLabels(n, sets);
    CHECK(lab.size() == 3 && lab[0] == "chorus   big " && lab[1] == "chorus   big |high" && lab[2] == "high");   // commas and quotes cleaned, order kept
    const std::string csv = pitchEditsToCsv(n, SR, false, &lab);
    CHECK(csv.find(",edited,selection\n") != std::string::npos);
    CHECK(csv.find("1.000,no,chorus   big \n") != std::string::npos && csv.find(",high\n") != std::string::npos);
    std::vector<PitchNote> back(3); std::string e; std::vector<std::string> w;
    CHECK(pitchEditsFromCsv(csv, SR, back, &e, &w));                         // the extra column does not disturb the import
    CHECK(pitchEditsToCsv(n, SR).find("1.000,no,\n") != std::string::npos);     // without labels the column is empty
    {  // selections from the column: back to spans, the same notes
      const auto got = selectionsFromCsv(csv, n, 0);
      CHECK(got.size() == 2 && got[0].first == "chorus   big " && got[1].first == "high");   // order of first appearance
      CHECK(got[0].second.size() == 2 && got[1].second.size() == 2 && got[1].second[0].first == 1000 && got[1].second[1].second == 3000);
      CHECK(notesInSpans(n, got[1].second, 0).size() == 2);
      CHECK(selectionsFromCsv(csv, n, 500)[1].second[0].first == 1500);                        // a clip offset is added
      CHECK(selectionsFromCsv(pitchEditsToCsv(n, SR), n).empty());                             // no names: nothing
      CHECK(selectionsFromCsv("note,start_s,end_s,a,b,c,d,e,f,g,h,i,j\n9,0,0,C4,1,0,C4,0,0,0,1,no,x\nzz,0,0,C4,1,0,C4,0,0,0,1,no,x\n1,0,0,C4,1,0,C4,0,0,0,1,no,a||b\n", n).size() == 2);   // bad rows skipped, empty names ignored
      CHECK(selectionsFromCsv("", n).empty());
    }
    CHECK(selectionLabels(n, {}).size() == 3 && selectionLabels(n, {})[0].empty());
  }
  if (g_fail == 0) std::puts("note edit tests passed");
  return g_fail ? 1 : 0;
}
