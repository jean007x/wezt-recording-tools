#pragma once
// Splits a stereo mix into drums, bass, vocals and other, on this computer.
//
// Two methods:
//  * `separateDsp`: signal processing only (harmonic/percussive median filtering, a bass crossover
//    and a centre-channel mask for vocals). Always available. It is a rough tool: drums and bass come
//    out usefully, vocals only when they sit in the centre, and instruments that share a band bleed
//    into each other. The four stems add back up to the input.
//  * `separateExternal`: runs a neural separator you installed yourself (Demucs, MIT licence) when it
//    is on the PATH. Much better quality. Wezt does not ship or download the model.
#include <string>

#include "engine/audio_buffer.h"

namespace wezt::music {

// `guitar` and `keys` are empty (0 frames) in a four-stem result. In a six-stem result `other` is what is
// left once guitar and keys are taken out. All stems add back up to the input.
struct StemSet { AudioBuffer drums, bass, vocals, other, guitar, keys; };

struct SeparationOptions {
  double maxSeconds = 300;        // longer input is refused (the spectrograms are held in memory)
  int medianWidth = 17;           // frames / bins in the harmonic-percussive filters
  double bassCutoffHz = 160;
  int stems = 4;                  // 4 or 6 (six adds Guitar and Keys, taken out of Other)
  bool highQuality = false;       // wider filters (slower, cleaner separation of sustained from struck sounds)
};

// The input must be 1 or 2 channels (mono is treated as dual mono).
bool separateDsp(const AudioBuffer& mix, double sampleRate, StemSet& out, std::string* error = nullptr, const SeparationOptions& opt = {});

// True when a neural separator is installed and can be run.
bool externalSeparatorAvailable(std::string* which = nullptr);
// Runs it on a WAV file and reads the four stems back. Blocking; can take minutes. POSIX only.
// `model` picks the Demucs model: "" is the default four-stem one, "htdemucs_6s" gives six stems, "htdemucs_ft" is
// the slower fine-tuned four-stem one.
bool separateExternal(const std::string& wavPath, const std::string& workDir, StemSet& out, double& sampleRate, std::string* error = nullptr, const std::string& model = "");

}  // namespace wezt::music
