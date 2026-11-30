// Engine and graph behaviour: variable callback sizes, device/engine mismatches, sample-accurate
// loops, input monitoring, plugin delay compensation, nodes added/removed after prepare.
#include <cmath>
#include <limits>
#include <cstdio>
#include <memory>
#include <vector>

#include "audio/audio_device.h"
#include "dsp/meters.h"
#include "engine/engine.h"
#include "engine/graph.h"

using namespace wezt;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// Outputs the timeline position of every sample: proves what the engine tells processors.
class PositionRamp : public Processor {
 public:
  explicit PositionRamp(const RtContext* c) : ctx_(c) {}
  void process(const AudioBuffer&, AudioBuffer& out) override {
    for (std::size_t c = 0; c < out.channels; ++c)
      for (std::size_t i = 0; i < out.frames; ++i) out.channel(c)[i] = static_cast<float>(ctx_->chunkStart + static_cast<std::int64_t>(i));
  }
 private:
  const RtContext* ctx_;
};

// Passes device input channel 0 to every output channel (input monitoring).
class InputMonitor : public Processor {
 public:
  explicit InputMonitor(const RtContext* c) : ctx_(c) {}
  void process(const AudioBuffer&, AudioBuffer& out) override {
    const float* in = ctx_->inputChannel(0);
    for (std::size_t c = 0; c < out.channels; ++c)
      for (std::size_t i = 0; i < out.frames; ++i) out.channel(c)[i] = in[i];
  }
 private:
  const RtContext* ctx_;
};

// 1.0 on the very first sample after prepare(), silence after.
class Impulse : public Processor {
 public:
  void prepare(double, std::size_t) override { done_ = false; }
  void process(const AudioBuffer&, AudioBuffer& out) override {
    out.clearValid();
    if (!done_ && out.frames) { for (std::size_t c = 0; c < out.channels; ++c) out.channel(c)[0] = 1.f; done_ = true; }
  }
 private:
  bool done_ = false;
};

// Delays by `n` samples and says so, like a look-ahead plugin.
class Delay : public Processor {
 public:
  explicit Delay(std::size_t n) : n_(n) {}
  void prepare(double, std::size_t) override { d_.setDelay(n_, 2); }
  void process(const AudioBuffer& in, AudioBuffer& out) override {
    for (std::size_t c = 0; c < out.channels; ++c) std::copy(in.channel(c), in.channel(c) + out.frames, out.channel(c));
    d_.process(out);
  }
  std::size_t latencySamples() const override { return n_; }
 private:
  std::size_t n_;
  DelayLine d_;
};

struct Rig {
  Graph g;
  std::unique_ptr<Engine> e;
  audio::NullDevice dev;
  explicit Rig(std::size_t block = 128, std::size_t ch = 2, double rate = 48000.0) { e = std::make_unique<Engine>(g, block, ch, rate, 2); }
  bool start(unsigned devIn, unsigned devOut, unsigned devRate = 48000, unsigned inLat = 0, unsigned outLat = 0) {
    audio::AudioConfig c;
    c.sampleRate = devRate; c.inChannels = devIn; c.outChannels = devOut; c.inputLatencyFrames = inLat; c.outputLatencyFrames = outLat;
    std::string err;
    return dev.open(c, e.get(), &err) && dev.start(&err);
  }
};

// Runs callbacks of the given sizes and returns channel 0 of everything produced.
static std::vector<float> runSizes(Rig& r, unsigned devOut, const std::vector<unsigned>& sizes, float input = 0.f, unsigned devIn = 0) {
  std::vector<float> all;
  for (unsigned n : sizes) {
    std::vector<std::vector<float>> in(devIn, std::vector<float>(n, input)), out(devOut, std::vector<float>(n, -9.f));
    std::vector<const float*> ip;
    std::vector<float*> op;
    for (auto& v : in) ip.push_back(v.data());
    for (auto& v : out) op.push_back(v.data());
    r.e->process(devIn ? ip.data() : nullptr, op.data(), n);
    all.insert(all.end(), out[0].begin(), out[0].end());
  }
  return all;
}

static void testVariableCallbackSizes() {
  auto make = [](std::vector<unsigned> sizes) {
    Rig r(128);
    r.g.setOutput(r.g.add(std::make_unique<Sine>(997.0)));
    r.g.prepare(48000, 2, 128);
    CHECK(r.start(0, 2));
    r.e->transport().play();
    return runSizes(r, 2, sizes);
  };
  const auto whole = make({1000});
  const auto odd = make({1, 7, 128, 300, 3, 561});  // sums to 1000; some exceed the engine block
  CHECK(whole.size() == 1000 && odd.size() == 1000);
  bool same = true;
  for (std::size_t i = 0; i < 1000; ++i) same = same && whole[i] == odd[i];
  CHECK(same);  // bit-identical regardless of how the device slices time
  float peak = 0;
  for (float v : whole) peak = std::fmax(peak, std::fabs(v));
  CHECK(peak > 0.99f);
}

static void testTransportAccuracy() {
  Rig r(128);
  auto ramp = r.g.add(std::make_unique<PositionRamp>(r.e->context()));
  r.g.setOutput(ramp);
  CHECK(r.start(0, 2));
  // stopped: renders but does not advance
  auto s = runSizes(r, 2, {100});
  CHECK(r.e->transport().position() == 0 && s[50] == 50.f);
  r.e->transport().play();
  s = runSizes(r, 2, {100, 100, 37});
  CHECK(r.e->transport().position() == 237);  // exact, not rounded to the engine block size
  CHECK(s[0] == 0.f && s[236] == 236.f);

  // sample-accurate loop: 100..300 (200 long) with callbacks that do not divide it
  r.e->transport().stop();
  r.e->transport().setLoop(100, 300);
  r.e->transport().locate(250);
  r.e->transport().play();
  s = runSizes(r, 2, {128, 128, 128});
  bool ok = true;
  float expect = 250;
  for (float v : s) { ok = ok && v == expect; expect += 1; if (expect >= 300) expect = 100; }
  CHECK(ok);  // 250..299, then straight back to 100: no overshoot, no gap
  CHECK(r.e->transport().position() == 100 + (384 - 50) % 200);
}

static void testInputMonitoring() {
  Rig r(64);
  r.g.setOutput(r.g.add(std::make_unique<InputMonitor>(r.e->context())));
  CHECK(r.start(2, 2));
  auto s = runSizes(r, 2, {64}, 0.3f, 2);  // transport stopped
  CHECK(std::fabs(s[10] - 0.3f) < 1e-7f);  // you can hear what you are about to record
  CHECK(r.e->transport().position() == 0);
}

static void testDeviceMismatch() {
  {  // device has FEWER output channels than the engine: used to overflow the heap
    Rig r(64, 2);
    r.g.setOutput(r.g.add(std::make_unique<Sine>(100.0)));
    CHECK(r.start(0, 1));
    r.e->transport().play();
    auto s = runSizes(r, 1, {64, 64});
    CHECK(s.size() == 128 && std::fabs(s[25]) > 0.1f);
  }
  {  // device has MORE: extra channels are silent, not garbage
    Rig r(64, 2);
    r.g.setOutput(r.g.add(std::make_unique<Sine>(100.0)));
    CHECK(r.start(0, 8));
    r.e->transport().play();
    std::vector<std::vector<float>> out(8, std::vector<float>(64, -9.f));
    std::vector<float*> op;
    for (auto& v : out) op.push_back(v.data());
    r.e->process(nullptr, op.data(), 64);
    CHECK(out[0][25] != 0.f && out[1][25] != 0.f);
    for (int c = 2; c < 8; ++c) CHECK(out[c][0] == 0.f && out[c][63] == 0.f);
  }
  {  // device runs at another sample rate: the graph follows it
    Rig r(128, 2, 48000.0);
    r.g.setOutput(r.g.add(std::make_unique<Sine>(441.0)));
    CHECK(r.start(0, 2, 44100));
    CHECK(r.e->sampleRateChanged() && r.e->sampleRate() == 44100.0);
    r.e->transport().play();
    auto s = runSizes(r, 2, {128});
    CHECK(std::fabs(s[25] - 1.f) < 1e-3f);  // 441 Hz at 44.1 kHz: a quarter period is exactly 25 frames
  }
  {  // fewer input channels than a processor asks for: silence, never out of range
    Rig r(64);
    r.g.setOutput(r.g.add(std::make_unique<InputMonitor>(r.e->context())));
    CHECK(r.start(0, 2));
    auto s = runSizes(r, 2, {64});
    CHECK(s[5] == 0.f);
  }
  {  // device latency reaches processors for record compensation
    Rig r(64);
    r.g.setOutput(r.g.add(std::make_unique<Sine>(100.0)));
    CHECK(r.start(2, 2, 48000, 96, 160));
    CHECK(r.e->context()->recordLatencyFrames == 256);
  }
}

static void testGraphEditing() {
  {  // a node added after prepare() is prepared and rendered (used to produce an empty buffer)
    Graph g;
    auto a = g.add(std::make_unique<Sine>(100));
    g.setOutput(a);
    g.prepare(48000, 2, 64);
    auto late = g.add(std::make_unique<Gain>(0.5f));
    CHECK(g.connect(a, late));
    g.setOutput(late);
    AudioBuffer out;
    g.render(out, 64);
    CHECK(out.frames == 64 && out.peak() > 0.1f && out.peak() <= 0.5f + 1e-6f);
  }
  {  // remove, duplicate edges, cycles
    Graph g;
    auto a = g.add(std::make_unique<Sine>(100)), b = g.add(std::make_unique<Gain>(1.f)), c = g.add(std::make_unique<Gain>(1.f));
    CHECK(g.connect(a, b) && g.connect(a, b) && g.connect(b, c));
    CHECK(!g.connect(c, a) && !g.connect(b, a) && !g.connect(a, a));
    CHECK(g.nodeCount() == 3);
    CHECK(g.remove(b) && g.nodeCount() == 2 && !g.remove(b));
    g.setOutput(c);
    g.prepare(48000, 2, 32);
    AudioBuffer out;
    g.render(out, 32);
    CHECK(out.peak() == 0.f);  // c lost its input
    CHECK(g.connect(a, c));
    g.render(out, 32);
    CHECK(out.peak() > 0.f);
  }
  {  // batched edits: one sort and one loop check at the end; a loop is refused as connect() would
    Graph g;
    auto a = g.add(std::make_unique<Sine>(100)), b = g.add(std::make_unique<Gain>(1.f)), c = g.add(std::make_unique<Gain>(1.f));
    g.beginBatch();
    CHECK(g.connect(a, b) && g.connect(b, c) && g.connect(a, b));   // a duplicate is ignored
    CHECK(g.endBatch());
    CHECK(!g.connect(c, a));                                         // the order is in place: a loop is still refused
    g.beginBatch();
    CHECK(g.connect(c, a));                                          // unchecked while batching ...
    CHECK(!g.endBatch());                                            // ... and refused at the end
    CHECK(!g.disconnect(c, a));                                      // it is not there
    g.setOutput(c);
    g.prepare(48000, 2, 32);
    AudioBuffer out;
    g.render(out, 32);
    CHECK(out.peak() > 0.f);                                         // a -> b -> c still works
    g.beginBatch();
    CHECK(g.disconnect(a, b));
    CHECK(g.endBatch());
    g.render(out, 32);
    CHECK(out.peak() == 0.f);
  }
  {  // gain changes ramp instead of stepping (no zipper clicks)
    Graph g;
    auto s = g.add(std::make_unique<Impulse>());  // placeholder source: constant 1.0 below
    (void)s;
    auto src = g.add(std::make_unique<Sine>(0.0));  // sine at 0 Hz is constant 0; use gain on a DC-like path instead
    (void)src;
    Gain gain(1.f);
    gain.setGain(0.f);
    AudioBuffer in(1, 100), out(1, 100);
    for (std::size_t i = 0; i < 100; ++i) in.channel(0)[i] = 1.f;
    gain.process(in, out);
    CHECK(out.channel(0)[0] > 0.9f && std::fabs(out.channel(0)[99]) < 1e-6f);   // not exactly 0 where the compiler fuses multiply-add (arm64)
    bool mono = true;
    for (int i = 1; i < 100; ++i) mono = mono && out.channel(0)[i] <= out.channel(0)[i - 1];
    CHECK(mono);  // smooth fade, no single-sample jump
  }
}

static void testDelayCompensation() {
  Graph g;
  auto imp = g.add(std::make_unique<Impulse>());
  auto del = g.add(std::make_unique<Delay>(64));
  auto mix = g.add(std::make_unique<Gain>(1.f));
  CHECK(g.connect(imp, del) && g.connect(del, mix) && g.connect(imp, mix));
  g.setOutput(mix);
  g.prepare(48000, 2, 100);
  CHECK(g.outputLatency() == 64);
  AudioBuffer out;
  std::vector<float> all;
  for (std::size_t n : {37u, 91u, 72u}) {  // odd chunk sizes across the delay boundary
    g.render(out, n);
    all.insert(all.end(), out.channel(0), out.channel(0) + n);
  }
  CHECK(all.size() == 200);
  CHECK(all[0] == 0.f);       // the direct path no longer arrives early
  CHECK(all[64] == 2.f);      // both paths land on the same sample
  float rest = 0;
  for (std::size_t i = 0; i < all.size(); ++i) if (i != 64) rest += std::fabs(all[i]);
  CHECK(rest == 0.f);
}

// A plugin that emits NaN/Inf must not reach the hardware.
class Poison : public Processor {
 public:
  void process(const AudioBuffer&, AudioBuffer& out) override {
    for (std::size_t c = 0; c < out.channels; ++c)
      for (std::size_t i = 0; i < out.frames; ++i) out.channel(c)[i] = i % 3 == 0 ? std::nanf("") : (i % 3 == 1 ? INFINITY : 0.5f);
  }
};
static void testNonFiniteOutput() {
  Rig r(64);
  r.g.setOutput(r.g.add(std::make_unique<Poison>()));
  r.g.prepare(48000, 2, 64);
  CHECK(r.start(0, 2));
  r.e->transport().play();
  const auto v = runSizes(r, 2, {64});
  bool ok = true;
  for (std::size_t i = 0; i < v.size(); ++i) ok = ok && std::isfinite(v[i]) && (i % 3 == 2 ? v[i] == 0.5f : v[i] == 0.f);
  CHECK(ok);
}

class Constant : public Processor {
 public:
  explicit Constant(float v) : v_(v) {}
  void process(const AudioBuffer&, AudioBuffer& out) override { for (std::size_t c = 0; c < out.channels; ++c) for (std::size_t i = 0; i < out.frames; ++i) out.channel(c)[i] = v_; }
 private:
  float v_;
};

// A misbehaving plug-in: passes its input but, when `broken`, writes NaN and infinity into it.
class BrokenPlugin : public Processor {
 public:
  bool broken = true;
  void process(const AudioBuffer& in, AudioBuffer& out) override {
    for (std::size_t c = 0; c < out.channels; ++c)
      for (std::size_t i = 0; i < out.frames; ++i) {
        float v = in.channel(c)[i];
        if (broken && i % 7 == 3) v = (i % 2) ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
        out.channel(c)[i] = v;
      }
  }
};

void testFaultContainment() {
  Graph g;
  const auto src = g.add(std::make_unique<Constant>(0.5f));
  auto poison = std::make_unique<BrokenPlugin>(); BrokenPlugin* pz = poison.get();
  const auto bad = g.add(std::move(poison));
  const auto after = g.add(std::make_unique<Gain>(1.0f));
  CHECK(g.connect(src, bad)); CHECK(g.connect(bad, after));
  g.setOutput(after);
  g.prepare(48000, 2, 64);
  AudioBuffer out(2, 64);
  auto finiteAll = [&] { for (std::size_t c = 0; c < 2; ++c) for (std::size_t i = 0; i < 64; ++i) if (!std::isfinite(out.channel(c)[i])) return false; return true; };
  g.render(out);
  CHECK(finiteAll());                                          // nothing non-finite reaches the next node or the output
  CHECK(out.channel(0)[3] == 0.f && out.channel(0)[4] == 0.5f); // the bad samples became 0, the good ones are untouched
  CHECK(g.nonFiniteBlocks(bad) == 1 && !g.quarantined(bad));
  for (int i = 0; i < 5; ++i) { g.render(out); CHECK(finiteAll()); }
  CHECK(g.quarantined(bad));                                    // muted after 4 blocks in a row
  CHECK(out.channel(0)[4] == 0.f);
  pz->broken = false; g.resetFault(bad);
  g.render(out);
  CHECK(!g.quarantined(bad) && out.channel(0)[3] == 0.5f);      // a repaired node runs again
  g.render(out);
  CHECK(g.nonFiniteBlocks(bad) == 4);                           // only the four bad blocks before the mute count; muted and healthy blocks do not
}

static double energy(const std::vector<float>& v, std::size_t a, std::size_t b) { double e = 0; for (std::size_t i = a; i < b && i < v.size(); ++i) e += static_cast<double>(v[i]) * v[i]; return e; }

static void testQuickPunch() {
  Rig r(128); CHECK(r.start(0, 2));
  r.e->transport().punchIn();
  CHECK(!r.e->transport().recording());                    // not rolling: nothing to punch into
  r.e->transport().play();
  runSizes(r, 2, std::vector<unsigned>(10, 128));
  r.e->transport().punchIn();
  runSizes(r, 2, std::vector<unsigned>(10, 128));
  CHECK(r.e->transport().playing() && r.e->transport().recording());
  const auto at = r.e->transport().position();
  r.e->transport().punchOut();
  runSizes(r, 2, std::vector<unsigned>(10, 128));
  CHECK(r.e->transport().playing() && !r.e->transport().recording() && r.e->transport().position() > at);   // the song never stopped
}

static void testHalfSpeed() {
  Rig r(128); CHECK(r.start(0, 2));
  r.e->transport().locate(1000);
  runSizes(r, 2, std::vector<unsigned>(1, 128));
  const auto p0 = r.e->transport().position();
  r.e->playHalfSpeed();
  runSizes(r, 2, std::vector<unsigned>(100, 128));             // 12800 output frames
  const auto moved = r.e->transport().position() - p0;
  CHECK(moved >= 6400 - 128 && moved <= 6400 + 128);           // the song advanced half as far
  r.e->transport().stop();
  runSizes(r, 2, std::vector<unsigned>(2, 128));
  r.e->transport().play();
  const auto p1 = r.e->transport().position();
  runSizes(r, 2, std::vector<unsigned>(10, 128));
  CHECK(r.e->transport().position() - p1 >= 1280 - 128);        // back to normal speed after the stop
  // odd chunk sizes keep the count exact
  Rig q(128); CHECK(q.start(0, 2));
  q.e->playHalfSpeed();
  runSizes(q, 2, std::vector<unsigned>(40, 101));
  const auto got = q.e->transport().position();
  CHECK(got >= 2020 - 101 && got <= 2020 + 101);
}

static void testPunchRange() {
  Rig r(128); CHECK(r.start(0, 2));
  r.e->setPreRollFrames(4800);
  r.e->startPunch(20000, 30000);
  std::int64_t recOn = -1, recOff = -1, stopped = -1;
  bool wasRec = false;
  for (int i = 0; i < 600 && stopped < 0; ++i) {
    runSizes(r, 2, std::vector<unsigned>(1, 128));
    const bool rec = r.e->transport().recording();
    if (rec && !wasRec && recOn < 0) recOn = r.e->transport().position();
    if (!rec && wasRec && recOff < 0) recOff = r.e->transport().position();
    wasRec = rec;
    if (!r.e->transport().playing()) stopped = r.e->transport().position();
  }
  CHECK(recOn >= 20000 && recOn <= 20000 + 128);       // on at the start of the range
  CHECK(recOff >= 30000 && recOff <= 30000 + 128);     // off at its end
  CHECK(stopped >= 34800 && stopped <= 34800 + 256);   // stops after the 100 ms post-roll
  CHECK(!r.e->preRolling());
  r.e->startPunch(5, 5);                                // an empty range does nothing
  CHECK(!r.e->transport().playing());
}

static void testPreRoll() {
  {  // record from 3 s with a 1 s pre-roll: the song rolls in from 2 s, recording switches on exactly at 3 s
    Rig r(128); CHECK(r.start(0, 2));
    r.e->setPreRollFrames(48000);
    r.e->transport().locate(144000);
    runSizes(r, 2, std::vector<unsigned>(2, 128));
    CHECK(r.e->transport().position() == 144000);
    r.e->startWithCountOff(true);
    runSizes(r, 2, std::vector<unsigned>(1, 128));
    CHECK(r.e->transport().playing() && !r.e->transport().recording() && r.e->preRolling());
    CHECK(r.e->transport().position() < 100000 + 128);                    // rolled in from 2 s, not from 3 s
    runSizes(r, 2, std::vector<unsigned>(300, 128));                      // 38400 frames: still short of the punch-in
    CHECK(!r.e->transport().recording());
    std::int64_t rec = -1;
    for (int i = 0; i < 200 && rec < 0; ++i) {
      runSizes(r, 2, std::vector<unsigned>(1, 128));
      if (r.e->transport().recording()) rec = r.e->transport().position();
    }
    CHECK(rec >= 144000 && rec <= 144000 + 128);                          // on from the record point
    CHECK(!r.e->preRolling());
  }
  {  // from the start of the song there is nothing before it to play: it records at once
    Rig r(128); CHECK(r.start(0, 2));
    r.e->setPreRollFrames(48000);
    r.e->startWithCountOff(true);
    CHECK(r.e->transport().recording());
  }
  {  // stopping during the lead-in must not leave a trap: the next plain play does not record
    Rig r(128); CHECK(r.start(0, 2));
    r.e->setPreRollFrames(48000);
    r.e->transport().locate(144000);
    runSizes(r, 2, std::vector<unsigned>(2, 128));
    r.e->startWithCountOff(true);
    runSizes(r, 2, std::vector<unsigned>(10, 128));
    r.e->transport().stop();
    runSizes(r, 2, std::vector<unsigned>(2, 128));
    r.e->transport().play();
    runSizes(r, 2, std::vector<unsigned>(1500, 128));
    CHECK(!r.e->transport().recording());
  }
}

static void testMetronomeAndCountOff() {
  {  // a click on every beat while playing (120 bpm at 48 kHz = a beat every 24000 frames), louder on the bar's first beat
    Rig r(128); CHECK(r.start(0, 2));
    r.e->metronome().setEnabled(true); r.e->metronome().setTempo(120.0);
    r.e->transport().play();
    const auto o = runSizes(r, 2, std::vector<unsigned>(800, 128));
    CHECK(energy(o, 0, 2000) > 1e-3);                              // beat 1 (the accent)
    CHECK(energy(o, 8000, 20000) < 1e-9);                          // quiet between beats
    CHECK(energy(o, 24000, 26000) > 1e-3 && energy(o, 48000, 50000) > 1e-3);
    CHECK(energy(o, 0, 2000) > energy(o, 24000, 26000));           // the accent is louder
    r.e->metronome().setEnabled(false);
    r.e->transport().locate(0);
    const auto q = runSizes(r, 2, std::vector<unsigned>(100, 128));
    CHECK(energy(q, 0, q.size()) == 0.0);                          // off: silent
  }
  {  // a one-bar count-off before recording: four clicks, the song waits, then it rolls and records
    Rig r(128); CHECK(r.start(0, 2));
    r.e->metronome().setTempo(120.0); r.e->metronome().setCountOffBars(1);
    r.e->startWithCountOff(true);
    CHECK(r.e->countingOff() && !r.e->transport().playing());
    const auto o = runSizes(r, 2, std::vector<unsigned>(500, 128));   // 64000 frames: still counting (the bar is 96000)
    CHECK(r.e->countingOff() && !r.e->transport().playing() && r.e->transport().position() == 0);
    CHECK(energy(o, 0, 2000) > 1e-3 && energy(o, 24000, 26000) > 1e-3 && energy(o, 48000, 50000) > 1e-3);
    CHECK(energy(o, 8000, 20000) < 1e-9);
    runSizes(r, 2, std::vector<unsigned>(300, 128));                   // past the end of the bar
    CHECK(!r.e->countingOff() && r.e->transport().playing() && r.e->transport().recording());
    CHECK(r.e->transport().position() < 20000);                        // the song started at the end of the count, not before
  }
  {  // 3 beats to the bar: the accent comes every third beat and a one-bar count-off is three beats long
    Rig r(128); CHECK(r.start(0, 2));
    r.e->metronome().setTempo(120.0); r.e->metronome().setBeatsPerBar(3); r.e->metronome().setEnabled(true);
    CHECK(r.e->metronome().countOffFrames(48000.0) == 0);
    r.e->metronome().setCountOffBars(1);
    CHECK(r.e->metronome().countOffFrames(48000.0) == 72000);
    r.e->metronome().setCountOffBars(0);
    r.e->transport().play();
    const auto o = runSizes(r, 2, std::vector<unsigned>(1200, 128));   // 153600 frames: beats at 0, 24000, 48000, 72000 ...
    CHECK(energy(o, 0, 2000) > energy(o, 24000, 26000) && energy(o, 0, 2000) > energy(o, 48000, 50000));
    CHECK(energy(o, 72000, 74000) > energy(o, 48000, 50000) * 1.2);    // beat 4 = the next bar's first beat
  }
  {  // cancelling stops the count without starting; no count-off set means an immediate start
    Rig r(128); CHECK(r.start(0, 2));
    r.e->metronome().setCountOffBars(2);
    r.e->startWithCountOff(false);
    runSizes(r, 2, std::vector<unsigned>(10, 128));
    r.e->cancelCountOff();
    runSizes(r, 2, std::vector<unsigned>(10, 128));
    CHECK(!r.e->countingOff() && !r.e->transport().playing());
    r.e->metronome().setCountOffBars(0);
    r.e->startWithCountOff(false);
    CHECK(r.e->transport().playing() && !r.e->countingOff());
  }
}

static void testMonitorStage() {
  Rig r(128);
  r.g.setOutput(r.g.add(std::make_unique<Sine>(997.0)));
  r.g.prepare(48000, 2, 128);
  int prepared = 0; double rateSeen = 0; std::size_t seen = 0;
  r.e->setMonitorStage([&](float* l, float* rr, std::size_t n) { seen += n; for (std::size_t i = 0; i < n; ++i) { l[i] = 0.f; rr[i] = 0.25f; } }, [&](double rate) { ++prepared; rateSeen = rate; });
  CHECK(r.start(0, 2));
  CHECK(prepared == 1 && rateSeen == 48000.0);                   // told the device rate when it starts
  r.e->transport().play();
  auto off = runSizes(r, 2, {300});
  CHECK(seen == 0 && energy(off, 0, 300) > 1e-3);               // off by default: the mix passes untouched
  r.e->setMonitorStageOn(true);
  CHECK(r.e->monitorStageOn());
  auto on = runSizes(r, 2, {300, 77});
  CHECK(seen == 377 && energy(on, 0, 377) == 0.0);              // on: it replaced left (it sees every frame, odd sizes included)
  r.e->setMonitorStageOn(false);
  seen = 0;
  CHECK(energy(runSizes(r, 2, {200}), 0, 200) > 1e-3 && seen == 0);
}

static void feedSine(dsp::LevelMeters& m, double peakDbfs, double hz, double seconds, double rate = 48000.0, std::size_t block = 480) {
  const double A = std::pow(10.0, peakDbfs / 20.0);
  std::vector<float> x(block);
  const std::size_t total = static_cast<std::size_t>(seconds * rate);
  std::size_t k = 0;
  while (k < total) {
    for (std::size_t i = 0; i < block; ++i) x[i] = static_cast<float>(A * std::sin(2.0 * 3.14159265358979 * hz * static_cast<double>(k + i) / rate));
    m.feed(0, x.data(), block);
    k += block;
  }
}

static void testLevelMeters() {
  using dsp::LevelMeters;
  {  // VU: a sine whose RMS is -18 dBFS reads 0 VU at the default reference; +6 dB reads +6; the reference can move
    LevelMeters m; m.prepare(48000.0);
    feedSine(m, -18.0 + 3.0103, 1000.0, 2.0);
    CHECK(std::fabs(m.vuDb(0)) < 0.15f);
    CHECK(std::fabs(m.vuDb(0, -20.f) - 2.f) < 0.15f);
    feedSine(m, -12.0 + 3.0103, 1000.0, 2.0);
    CHECK(std::fabs(m.vuDb(0) - 6.f) < 0.15f);
  }
  {  // VU ballistics: 99 % of the final level (about -0.09 dB) after 300 ms, but not after 100 ms; and it falls back slowly
    LevelMeters a, b; a.prepare(48000.0); b.prepare(48000.0);
    feedSine(a, -15.0, 1000.0, 0.3); feedSine(b, -15.0, 1000.0, 0.1);
    const float full = -15.f - 3.0103f + 18.f;
    CHECK(a.vuDb(0) > full - 0.4f && a.vuDb(0) <= full + 0.1f);
    CHECK(b.vuDb(0) < full - 1.f);
    feedSine(a, -80.0, 1000.0, 0.1);
    CHECK(a.vuDb(0) < full - 3.f && a.vuDb(0) > -40.f);          // 100 ms after the tone stops it is still audible on the needle
    feedSine(a, -80.0, 1000.0, 1.0);
    CHECK(a.vuDb(0) < -40.f);
  }
  {  // K-System: a full-scale sine reads 0 dBFS, K-20 shows it at +20; a -20 dBFS sine is on the mark of K-20
    LevelMeters m; m.prepare(48000.0);
    feedSine(m, 0.0, 997.0, 3.0);
    CHECK(std::fabs(m.rmsDbfs(0)) < 0.1f && std::fabs(m.kDb(0, 20) - 20.f) < 0.1f && std::fabs(m.kDb(0, 12) - 12.f) < 0.1f);
    LevelMeters n; n.prepare(48000.0);
    feedSine(n, -20.0, 997.0, 3.0);
    CHECK(std::fabs(n.kDb(0, 20)) < 0.1f && std::fabs(n.kDb(0, 14) + 6.f) < 0.1f);
    CHECK(std::fabs(n.peakDbfs(0) + 20.f) < 0.1f && std::fabs(n.peakK(0, 14) + 6.f) < 0.1f);
  }
  {  // a full-scale square reads +3 on the sine-calibrated scale; silence reads the floor; blocks of any size agree
    LevelMeters m; m.prepare(48000.0);
    std::vector<float> sq(4800);
    for (std::size_t i = 0; i < sq.size(); ++i) sq[i] = (i / 24) % 2 ? 1.f : -1.f;
    for (int i = 0; i < 40; ++i) m.feed(0, sq.data(), sq.size());
    CHECK(std::fabs(m.rmsDbfs(0) - 3.0103f) < 0.1f);
    LevelMeters s; s.prepare(48000.0);
    std::vector<float> z(480, 0.f);
    s.feed(0, z.data(), z.size());
    CHECK(s.vuDb(0) < -90.f && s.rmsDbfs(0) < -90.f && s.peakDbfs(0) < -90.f);
    LevelMeters p, q; p.prepare(48000.0); q.prepare(48000.0);
    feedSine(p, -10.0, 440.0, 1.0, 48000.0, 480); feedSine(q, -10.0, 440.0, 1.0, 48000.0, 64);
    CHECK(std::fabs(p.rmsDbfs(0) - q.rmsDbfs(0)) < 0.1f && std::fabs(p.vuDb(0) - q.vuDb(0)) < 0.1f);
    CHECK(m.vuDb(99) < -90.f && m.peakDbfs(99) < -90.f);          // a channel that does not exist
  }
  {  // peak: instant attack, held for a second, then falls 12 dB per second
    LevelMeters m; m.prepare(48000.0);
    feedSine(m, -6.0, 1000.0, 0.1);
    feedSine(m, -80.0, 1000.0, 0.5);
    CHECK(m.peakDbfs(0) > -6.5f);                                 // still held
    feedSine(m, -80.0, 1000.0, 1.5);
    CHECK(m.peakDbfs(0) < -6.f - 10.f && m.peakDbfs(0) > -6.f - 14.f);   // 2 s after the peak: 1 s held, then 1 s of fall at 12 dB/s
  }
}

int main() {
  testLevelMeters();
  testMonitorStage();
  testMetronomeAndCountOff();
  testPreRoll();
  testPunchRange();
  testHalfSpeed();
  testQuickPunch();
  testFaultContainment();
  testNonFiniteOutput();
  testVariableCallbackSizes();
  testTransportAccuracy();
  testInputMonitoring();
  testDeviceMismatch();
  testGraphEditing();
  testDelayCompensation();
  std::printf(failures ? "FAILED\n" : "engine tests passed\n");
  return failures;
}
